"""Baixa os dados da sua regiao e coloca o app Visor no menu.

Uso:  python3 apps/visor/preparar.py UF LATITUDE LONGITUDE [RAIO_KM]
Ex.:  python3 apps/visor/preparar.py PE -8.05 -34.90 5
Ruas: OpenStreetMap. Radares e limites: github.com/Murkiriel/pardal
"""
import csv, io, json, math, sys, urllib.parse, urllib.request
from pathlib import Path

if len(sys.argv) not in (4, 5):
    sys.exit(__doc__)
uf = sys.argv[1].upper()
lat, lon = float(sys.argv[2]), float(sys.argv[3])
raio = float(sys.argv[4]) if len(sys.argv) == 5 else 5
dlat, dlon = raio / 110.5, raio / (111.3 * math.cos(math.radians(lat)))
s, n, o, l = lat - dlat, lat + dlat, lon - dlon, lon + dlon
app = Path(__file__).resolve().parent
projeto = app.parent.parent

def baixar(url, dados=None):
    pedido = urllib.request.Request(url, data=dados, headers={"User-Agent": "visor-veicular/1.0"})
    with urllib.request.urlopen(pedido, timeout=200) as r:
        return r.read().decode("utf-8")

def pardal(arquivo, filtro, pasta=f"estados/{uf}", tudo=False):
    url = f"https://raw.githubusercontent.com/Murkiriel/pardal/main/{pasta}/{arquivo}"
    return [f'{{{r["lat"]}f,{r["lng"]}f,{r["limit_kmh"] or 0},{r["direction_deg"] or -1}}}'
            for r in csv.DictReader(io.StringIO(baixar(url)))
            if filtro(r) and (tudo or s <= float(r["lat"]) <= n and o <= float(r["lng"]) <= l)]

radares = pardal("radares.csv", lambda r: r["active"] == "1" and r["kind"] != "RED_LIGHT",
                 pasta="brasil", tudo=True)  # radares do Brasil inteiro
limites = pardal("limites.csv", lambda r: r["estimated"] == "0")  # sem estimados

tipos = "motorway|trunk|primary|secondary|tertiary|unclassified|residential|living_street"
q = f'[out:json][timeout:180];way["highway"~"^({tipos})(_link)?$"]({s},{o},{n},{l});out geom;'
vias = json.loads(baixar("https://overpass-api.de/api/interpreter",
                         urllib.parse.urlencode({"data": q}).encode()))["elements"]
ruas = [f'{{{a["lat"]:.6f}f,{a["lon"]:.6f}f,{b["lat"]:.6f}f,{b["lon"]:.6f}f}}'
        for v in vias for a, b in zip(v["geometry"], v["geometry"][1:])]

def vetor(tipo, nome, itens):
    # C nao aceita vetor vazio
    corpo = ",\n".join(itens) or "{0}"
    return f"#define N_{nome} {len(itens)}\nstatic const {tipo} {nome}[] = {{\n{corpo}\n}};\n"

(app / "dados.h").write_text(vetor("rua_t", "RUAS", ruas) + vetor("ponto_t", "RADARES", radares)
                             + vetor("ponto_t", "LIMITES", limites), encoding="ascii")

# registra o app no menu (so na primeira vez)
def editar(arquivo, antes, depois):
    texto = arquivo.read_text(encoding="utf-8")
    if depois in texto:
        return
    if antes not in texto:
        sys.exit(f"Nao consegui registrar o app em {arquivo}")
    arquivo.write_text(texto.replace(antes, depois, 1), encoding="utf-8")

main = projeto / "firmware" / "main" / "main.c"
editar(main, "static const app_t *const APPS[] = {", "extern const app_t app_visor;\nstatic const app_t *const APPS[] = {")
editar(main, "    &app_tiltrush,", "    &app_visor,\n    &app_tiltrush,")
editar(projeto / "firmware" / "main" / "CMakeLists.txt", "launcher hello", "launcher visor hello")
kb = (len(ruas) * 16 + (len(radares) + len(limites)) * 12) // 1024
print(f"{len(ruas)} trechos, {len(radares)} radares, {len(limites)} limites ({kb} KB). Agora rode ./run.sh")
