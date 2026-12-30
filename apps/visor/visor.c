// Visor: mapa, velocidade (GPS do iPhone via GPS2IP), limite e radares.
// Só mostra dados reais: sem GPS ou sem cadastro, aparece "--".
// Ruas e limites: baixados do OpenStreetMap conforme você anda (nada no SD).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app_core.h"
#include "net.h"
#include "esp_netif.h"
#include "lwip/sockets.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define PORTA 11123          // porta do GPS2IP
#define MAX_RASTRO 300
#define M_POR_PX 1.5f
#define RAD 0.0174533f

typedef struct { float lat1, lon1, lat2, lon2; short limite; } rua_t;
typedef struct { float lat, lon; short limite, sentido; } ponto_t;

#include "dados.h"

#define BLOCO 0.02      // lado do bloco de mapa, em graus (~2 km)
#define N_BLOCOS 8      // blocos guardados na memoria (PSRAM)
#define MAX_SEG 9000
#define MAX_JSON (2 * 1024 * 1024)
typedef struct {
    long i, j;
    int n;
    uint32_t uso;
    volatile int estado;   // 0 vazio, 1 baixando, 2 pronto
    rua_t *ruas;
} bloco_t;
static bloco_t blocos[N_BLOCOS];
static bloco_t *volatile pedido;
static volatile int novidade;

static int n_rastro;
static float rastro[MAX_RASTRO][2];
static float lat, lon, rumo = -1;
static int vel, limite, radar_dist, radar_lim;
static uint32_t ultimo_fix, ultima_tentativa, ultimo_byte;
static int sock = -1, n_linha;
static char linha[120];
static lv_obj_t *mapa, *borda, *l_vel, *l_lim, *l_info;

static void metros(float la, float lo, float *x, float *y) {
    *x = (lo - lon) * 111320.0f * cosf(lat * RAD);
    *y = (la - lat) * 110540.0f;
}

static float dif(float a, float b) {
    float d = fabsf(fmodf(a - b, 360));
    return d > 180 ? 360 - d : d;
}

static int extrair(char *json, rua_t *v) {
    int n = 0;
    char *via = strstr(json, "\"way\"");
    while (via && n < MAX_SEG) {
        char *prox = strstr(via + 5, "\"way\"");
        if (prox) prox[-1] = 0;   // isola esta via
        int lim = 0;
        char *p = strstr(via, "\"maxspeed\":");
        if (p) { p += 11; while (*p == ' ' || *p == '"') p++; lim = atoi(p); }
        float la0 = 0, lo0 = 0;
        for (p = strstr(via, "\"lat\":"); p && n < MAX_SEG; p = strstr(p + 6, "\"lat\":")) {
            char *q = strstr(p, "\"lon\":");
            if (!q) break;
            float la = atof(p + 6), lo = atof(q + 6);
            if (la0 != 0) v[n++] = (rua_t){ la0, lo0, la, lo, lim };
            la0 = la; lo0 = lo;
        }
        via = prox;
    }
    return n;
}

static bool baixar(bloco_t *b, char *json) {
    char q[360], corpo[800] = "data=";
    snprintf(q, sizeof q, "[out:json][timeout:25];way[highway~\"^(motorway|trunk|primary|secondary|"
             "tertiary|unclassified|residential|living_street)(_link)?$\"](%.4f,%.4f,%.4f,%.4f);out tags geom qt;",
             b->i * BLOCO, b->j * BLOCO, (b->i + 1) * BLOCO, (b->j + 1) * BLOCO);
    int k = 5;
    for (const char *c = q; *c && k < (int)sizeof corpo - 4; c++) {
        if (*c == '&' || *c == '+' || *c == '%' || *c == '=' || *c == ' ')
            k += sprintf(corpo + k, "%%%02X", (unsigned char)*c);
        else corpo[k++] = *c;
    }
    corpo[k] = 0;
    esp_http_client_config_t cfg = {
        .url = "https://overpass-api.de/api/interpreter",
        .method = HTTP_METHOD_POST,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .user_agent = "visor-veicular/1.0",
        .timeout_ms = 30000,
    };
    esp_http_client_handle_t h = esp_http_client_init(&cfg);
    if (!h) return false;
    esp_http_client_set_header(h, "Content-Type", "application/x-www-form-urlencoded");
    bool ok = false;
    if (esp_http_client_open(h, k) == ESP_OK && esp_http_client_write(h, corpo, k) == k) {
        esp_http_client_fetch_headers(h);
        if (esp_http_client_get_status_code(h) == 200) {
            int total = 0, r = 0;
            while (total < MAX_JSON - 1 && (r = esp_http_client_read(h, json + total, MAX_JSON - 1 - total)) > 0)
                total += r;
            json[total] = 0;
            ok = r == 0 && esp_http_client_is_complete_data_received(h);
        }
    }
    esp_http_client_cleanup(h);
    return ok;
}

// roda separada da tela, para o download nao travar nada
static void tarefa_mapa(void *arg) {
    for (;;) {
        bloco_t *b = pedido;
        if (!b) { vTaskDelay(pdMS_TO_TICKS(300)); continue; }
        char *json = heap_caps_malloc(MAX_JSON, MALLOC_CAP_SPIRAM);
        bool ok = json && baixar(b, json);
        if (ok) b->n = extrair(json, b->ruas);
        free(json);
        b->estado = ok ? 2 : 0;
        novidade++;
        if (!ok) vTaskDelay(pdMS_TO_TICKS(30000));   // nao insiste no servidor
        pedido = NULL;
    }
}

// garante os blocos num raio de ~400 m; um download por vez
static void pedir_blocos(void) {
    static const float D[5][2] = {{0, 0}, {.0036f, .0036f}, {.0036f, -.0036f}, {-.0036f, .0036f}, {-.0036f, -.0036f}};
    for (int c = 0; c < 5; c++) {
        long i = floor((lat + D[c][0]) / BLOCO), j = floor((lon + D[c][1]) / BLOCO);
        bloco_t *achado = NULL, *velho = NULL;
        for (int k = 0; k < N_BLOCOS; k++) {
            bloco_t *b = &blocos[k];
            if (b->estado && b->i == i && b->j == j) achado = b;
            else if (b->ruas && b->estado != 1 && (!velho || b->uso < velho->uso)) velho = b;
        }
        if (achado) achado->uso = lv_tick_get();
        else if (!pedido && velho) {
            velho->i = i; velho->j = j; velho->uso = lv_tick_get();
            velho->estado = 1;
            pedido = velho;
        }
    }
}

static bool perto(const rua_t *r, float m) {
    return fminf(r->lat1, r->lat2) - m <= lat && fmaxf(r->lat1, r->lat2) + m >= lat &&
           fminf(r->lon1, r->lon2) - m <= lon && fmaxf(r->lon1, r->lon2) + m >= lon;
}

static void procurar(void) {
    float x, y, menor = 25;
    limite = 0;
    for (int b = 0; b < N_BLOCOS; b++) {
        if (blocos[b].estado != 2) continue;
        for (int k = 0; k < blocos[b].n; k++) {
            const rua_t *r = &blocos[b].ruas[k];
            if (!perto(r, 0.0005f)) continue;
            float ax, ay, bx, by;
            metros(r->lat1, r->lon1, &ax, &ay);
            metros(r->lat2, r->lon2, &bx, &by);
            float dx = bx - ax, dy = by - ay, c2 = dx * dx + dy * dy;
            float p = c2 > 0 ? fminf(1, fmaxf(0, -(ax * dx + ay * dy) / c2)) : 0;
            float d = hypotf(ax + p * dx, ay + p * dy);
            if (d >= menor) continue;
            if (rumo >= 0) {   // ignora ruas transversais
                float a = dif(rumo, atan2f(dx, dy) / RAD);
                if (a > 35 && a < 145) continue;
            }
            menor = d;
            limite = r->limite;
        }
    }
    radar_dist = -1;
    menor = 500;
    for (int k = 0; k < N_RADARES && rumo >= 0; k++) {
        const ponto_t *p = &RADARES[k];
        if (fabsf(p->lat - lat) > 0.01f || fabsf(p->lon - lon) > 0.01f) continue;
        if (p->sentido >= 0 && dif(rumo, p->sentido) > 60) continue;
        metros(p->lat, p->lon, &x, &y);
        float d = hypotf(x, y);
        if (d < menor && dif(rumo, atan2f(x, y) / RAD) < 35) {
            menor = d; radar_dist = d; radar_lim = p->limite;
        }
    }
}

static float graus(const char *s, char h) {
    float v = atof(s), g = floorf(v / 100);
    g += (v - g * 100) / 60;
    return (h == 'S' || h == 'W') ? -g : g;
}

// $--RMC,hora,status,lat,N,lon,E,nos,rumo,...*soma
static void nmea(char *s) {
    char *fim = strchr(s, '*');
    if (s[0] != '$' || !fim) return;
    unsigned char soma = 0;
    for (char *p = s + 1; p < fim; p++) soma ^= *p;
    if (soma != strtoul(fim + 1, NULL, 16)) return;
    *fim = 0;
    char *c[10];
    for (int k = 0; k < 10; k++)
        if (!(c[k] = strsep(&s, ","))) return;
    if (strlen(c[0]) < 6 || strcmp(c[0] + 3, "RMC") || c[2][0] != 'A' || !*c[3] || !*c[5]) return;

    lat = graus(c[3], c[4][0]);
    lon = graus(c[5], c[6][0]);
    vel = lroundf(atof(c[7]) * 1.852);
    if (*c[8] && vel > 5) rumo = atof(c[8]);   // parado o rumo nao vale
    ultimo_fix = lv_tick_get();

    float x = 99, y = 99;
    if (n_rastro) metros(rastro[n_rastro - 1][0], rastro[n_rastro - 1][1], &x, &y);
    if (hypotf(x, y) > 10) {
        if (n_rastro == MAX_RASTRO)
            memmove(rastro, rastro + 1, sizeof rastro[0] * --n_rastro);
        rastro[n_rastro][0] = lat;
        rastro[n_rastro++][1] = lon;
    }
}

static void fechar(void) {
    if (sock >= 0) close(sock);
    sock = -1;
    n_linha = 0;
}

// no Acesso Pessoal, o iPhone e o gateway da rede. Nada aqui bloqueia a tela.
static void ler_gps(void) {
    uint32_t agora = lv_tick_get();
    if (net_state() != NET_CONNECTED) { fechar(); return; }
    if (sock < 0) {
        if (agora - ultima_tentativa < 3000) return;
        ultima_tentativa = ultimo_byte = agora;
        esp_netif_ip_info_t ip;
        esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        if (!sta || esp_netif_get_ip_info(sta, &ip) != ESP_OK) return;
        sock = socket(AF_INET, SOCK_STREAM, 0);
        if (sock < 0) return;
        fcntl(sock, F_SETFL, O_NONBLOCK);
        struct sockaddr_in end = { .sin_family = AF_INET, .sin_port = htons(PORTA),
                                   .sin_addr.s_addr = ip.gw.addr };
        connect(sock, (struct sockaddr *)&end, sizeof end);
    }
    char buf[256];
    int n;
    while ((n = recv(sock, buf, sizeof buf, MSG_DONTWAIT)) > 0) {
        ultimo_byte = agora;
        for (int k = 0; k < n; k++) {
            if (buf[k] == '\n') { linha[n_linha] = 0; nmea(linha); n_linha = 0; }
            else if (n_linha < (int)sizeof linha - 1) linha[n_linha++] = buf[k];
        }
    }
    if (n == 0 || agora - ultimo_byte > 5000) fechar();
}

static void risco(lv_layer_t *layer, const lv_area_t *a, float la1, float lo1,
                  float la2, float lo2, uint32_t cor, int larg) {
    float x1, y1, x2, y2;
    metros(la1, lo1, &x1, &y1);
    metros(la2, lo2, &x2, &y2);
    x1 = 233 + x1 / M_POR_PX; y1 = 233 - y1 / M_POR_PX;
    x2 = 233 + x2 / M_POR_PX; y2 = 233 - y2 / M_POR_PX;
    if ((x1 < 0 && x2 < 0) || (x1 > 466 && x2 > 466) ||
        (y1 < 0 && y2 < 0) || (y1 > 466 && y2 > 466)) return;
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_color_hex(cor);
    d.width = larg;
    d.round_start = d.round_end = 1;
    d.p1.x = a->x1 + x1; d.p1.y = a->y1 + y1;
    d.p2.x = a->x1 + x2; d.p2.y = a->y1 + y2;
    lv_draw_line(layer, &d);
}

// mapa com o norte para cima e voce no centro
static void desenhar(lv_event_t *e) {
    if (!ultimo_fix) return;
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    for (int b = 0; b < N_BLOCOS; b++) {
        if (blocos[b].estado != 2) continue;
        for (int k = 0; k < blocos[b].n; k++) {
            const rua_t *r = &blocos[b].ruas[k];
            // descarta logo o que esta longe da tela (~450 m)
            if (perto(r, 0.004f))
                risco(layer, &a, r->lat1, r->lon1, r->lat2, r->lon2, 0x555555, 4);
        }
    }
    for (int k = 1; k < n_rastro; k++)
        risco(layer, &a, rastro[k - 1][0], rastro[k - 1][1], rastro[k][0], rastro[k][1], 0x2196F3, 8);
    for (int k = 0; k < N_RADARES; k++)   // radar: ponto amarelo
        if (fabsf(RADARES[k].lat - lat) < 0.004f && fabsf(RADARES[k].lon - lon) < 0.004f)
            risco(layer, &a, RADARES[k].lat, RADARES[k].lon, RADARES[k].lat + 0.00001f, RADARES[k].lon, 0xFFCC00, 18);
    risco(layer, &a, lat, lon, lat + 0.00001f, lon, 0x00E5FF, 24);   // voce
}

static void atualizar(lv_timer_t *t) {
    ler_gps();
    bool ok = ultimo_fix && lv_tick_elaps(ultimo_fix) < 3000;
    if (ok) { pedir_blocos(); procurar(); }
    else { limite = 0; radar_dist = -1; }

    if (ok) lv_label_set_text_fmt(l_vel, "%d km/h", vel);
    else lv_label_set_text(l_vel, "-- km/h");
    if (limite) lv_label_set_text_fmt(l_lim, "%d", limite);
    else lv_label_set_text(l_lim, "--");

    if (net_state() != NET_CONNECTED) lv_label_set_text(l_info, "Conecte o Wi-Fi");
    else if (!ok) lv_label_set_text(l_info, "Sem GPS");
    else if (radar_dist >= 0 && radar_lim)
        lv_label_set_text_fmt(l_info, "Radar %d a %d m", radar_lim, radar_dist);
    else if (radar_dist >= 0) lv_label_set_text_fmt(l_info, "Radar a %d m", radar_dist);
    else lv_label_set_text(l_info, pedido ? "Baixando mapa..." : "");

    int max = limite;
    if (radar_dist >= 0 && radar_lim && (!max || radar_lim < max)) max = radar_lim;
    bool pisca = ok && max && vel > max && (lv_tick_get() / 400) % 2 == 0;
    lv_obj_set_flag(borda, LV_OBJ_FLAG_HIDDEN, !pisca);
    static uint32_t desenhado;   // so redesenha com posicao ou mapa novo
    static int mapa_visto;
    if (desenhado != ultimo_fix || mapa_visto != novidade) {
        desenhado = ultimo_fix; mapa_visto = novidade; lv_obj_invalidate(mapa);
    }
}

static lv_obj_t *caixa(lv_obj_t *pai, int w, int h, int y) {
    lv_obj_t *o = lv_obj_create(pai);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_align(o, LV_ALIGN_CENTER, 0, y);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *texto(lv_obj_t *pai, const lv_font_t *fonte, uint32_t cor, uint32_t fundo, int y) {
    lv_obj_t *l = lv_label_create(pai);
    lv_obj_set_style_text_font(l, fonte, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(cor), 0);
    lv_obj_set_style_bg_color(l, lv_color_hex(fundo), 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_80, 0);
    lv_obj_set_style_pad_hor(l, 12, 0);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, y);
    return l;
}

static void start(lv_obj_t *scr) {
    ultimo_fix = 0; n_rastro = 0; rumo = -1;
    static bool iniciado;   // o mapa baixado fica guardado ate desligar
    if (!iniciado) {
        for (int k = 0; k < N_BLOCOS; k++)
            blocos[k].ruas = heap_caps_malloc(MAX_SEG * sizeof(rua_t), MALLOC_CAP_SPIRAM);
        iniciado = xTaskCreate(tarefa_mapa, "mapa", 10240, NULL, 3, NULL) == pdPASS;
    }
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    mapa = caixa(scr, 466, 466, 0);
    lv_obj_add_event_cb(mapa, desenhar, LV_EVENT_DRAW_MAIN, NULL);
    l_info = texto(scr, &lv_font_montserrat_20, 0xFFCC00, 0x000000, 100);
    l_vel = texto(scr, &lv_font_montserrat_48, 0xFFFFFF, 0x000000, 155);
    l_lim = texto(scr, &lv_font_montserrat_48, 0x000000, 0xFFFFFF, -150);
    lv_obj_set_style_radius(l_lim, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(l_lim, 0, 0);      // circulo de tamanho fixo
    lv_obj_set_size(l_lim, 116, 116);
    lv_obj_set_style_pad_top(l_lim, 22, 0);
    lv_obj_set_style_text_align(l_lim, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_opa(l_lim, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(l_lim, 8, 0);
    lv_obj_set_style_border_color(l_lim, lv_color_hex(0xD00000), 0);
    borda = caixa(scr, 466, 466, 0);
    lv_obj_set_style_radius(borda, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(borda, 20, 0);
    lv_obj_set_style_border_color(borda, lv_color_hex(0xFF0000), 0);
    lv_obj_add_flag(borda, LV_OBJ_FLAG_HIDDEN);
    app_timer_create(atualizar, 250, NULL);
}

const app_t app_visor = {
    .name = "Visor",
    .icon = LV_SYMBOL_GPS,
    .color = 0xD00000,
    .start = start,
    .stop = fechar,
    .keep_awake = true,
};
