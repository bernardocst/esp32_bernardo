#include "board_extras.h"
#include "esp_log.h"

static const char *TAG = "board_extras";

// How the IMU's axes sit relative to the screen. Calibrated on the device:
// tilt the board right and the screen-x value from board_imu_read_tilt must go positive.
// On this board the sensor is turned 90 degrees: screen x = -sensor y, screen y = +sensor x.
#define IMU_SWAP_XY 1
#define IMU_SIGN_X (-1.0f)
#define IMU_SIGN_Y (1.0f)

#define ADDR_PMU 0x34 // AXP2101
#define ADDR_RTC 0x51 // PCF85063
#define ADDR_IMU 0x6B // QMI8658

static i2c_master_dev_handle_t s_rtc, s_pmu, s_imu;

static i2c_master_dev_handle_t attach(i2c_master_bus_handle_t bus, uint8_t addr, const char *name)
{
    if (i2c_master_probe(bus, addr, 50) != ESP_OK) {
        ESP_LOGW(TAG, "%s (0x%02X) not found", name, addr);
        return NULL;
    }
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 400000,
    };
    i2c_master_dev_handle_t dev = NULL;
    if (i2c_master_bus_add_device(bus, &cfg, &dev) != ESP_OK) {
        return NULL;
    }
    return dev;
}

static esp_err_t rd(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *buf, size_t len)
{
    if (!dev) {
        return ESP_ERR_INVALID_STATE;
    }
    return i2c_master_transmit_receive(dev, &reg, 1, buf, len, 100);
}

static esp_err_t wr(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val)
{
    if (!dev) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t b[2] = {reg, val};
    return i2c_master_transmit(dev, b, sizeof(b), 100);
}

static esp_err_t imu_init(void)
{
    uint8_t id = 0;
    if (rd(s_imu, 0x00, &id, 1) != ESP_OK || id != 0x05) {
        ESP_LOGW(TAG, "QMI8658 WHO_AM_I = 0x%02X, expected 0x05", id);
        return ESP_ERR_NOT_FOUND;
    }
    esp_err_t err = wr(s_imu, 0x02, 0x40);  // CTRL1: register address auto-increment
    err |= wr(s_imu, 0x03, 0x16);           // CTRL2: accel +-4 g, ~112 Hz
    err |= wr(s_imu, 0x08, 0x01);           // CTRL7: accelerometer on
    return err == ESP_OK ? ESP_OK : ESP_FAIL;
}

esp_err_t board_extras_init(i2c_master_bus_handle_t bus)
{
    if (!bus) {
        return ESP_ERR_INVALID_ARG;
    }
    s_pmu = attach(bus, ADDR_PMU, "AXP2101");
    s_rtc = attach(bus, ADDR_RTC, "PCF85063");
    s_imu = attach(bus, ADDR_IMU, "QMI8658");
    if (s_imu && imu_init() != ESP_OK) {
        i2c_master_bus_rm_device(s_imu);
        s_imu = NULL;
    }
    return ESP_OK;
}

static uint8_t bcd2bin(uint8_t v) { return (v >> 4) * 10 + (v & 0x0F); }
static uint8_t bin2bcd(int v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

esp_err_t board_rtc_get(struct tm *out)
{
    uint8_t r[7];
    esp_err_t err = rd(s_rtc, 0x04, r, sizeof(r)); // seconds .. years
    if (err != ESP_OK) {
        return err;
    }
    if (r[0] & 0x80) { // OS flag: the oscillator stopped, so the time is not valid
        return ESP_ERR_INVALID_STATE;
    }
    *out = (struct tm) {
        .tm_sec = bcd2bin(r[0] & 0x7F),
        .tm_min = bcd2bin(r[1] & 0x7F),
        .tm_hour = bcd2bin(r[2] & 0x3F),
        .tm_mday = bcd2bin(r[3] & 0x3F),
        .tm_wday = r[4] & 0x07,
        .tm_mon = bcd2bin(r[5] & 0x1F) - 1,
        .tm_year = bcd2bin(r[6]) + 100,
        .tm_isdst = -1,
    };
    return ESP_OK;
}

esp_err_t board_rtc_set(const struct tm *in)
{
    if (!s_rtc) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t b[8] = {
        0x04,
        bin2bcd(in->tm_sec), // writing seconds also clears the OS flag
        bin2bcd(in->tm_min),
        bin2bcd(in->tm_hour),
        bin2bcd(in->tm_mday),
        (uint8_t)in->tm_wday,
        bin2bcd(in->tm_mon + 1),
        bin2bcd(in->tm_year % 100),
    };
    return i2c_master_transmit(s_rtc, b, sizeof(b), 100);
}

int board_battery_percent(void)
{
    uint8_t status = 0, pct = 0;
    if (rd(s_pmu, 0x00, &status, 1) != ESP_OK || !(status & 0x08)) { // bit 3: battery present
        return -1;
    }
    if (rd(s_pmu, 0xA4, &pct, 1) != ESP_OK || pct > 100) {
        return -1;
    }
    return pct;
}

bool board_battery_charging(void)
{
    uint8_t status = 0;
    if (rd(s_pmu, 0x01, &status, 1) != ESP_OK) {
        return false;
    }
    return ((status >> 5) & 0x03) == 0x01; // bits 6:5 = 01 while charging
}

esp_err_t board_imu_read_accel(float *x, float *y, float *z)
{
    uint8_t r[6];
    esp_err_t err = rd(s_imu, 0x35, r, sizeof(r)); // AX_L .. AZ_H, little-endian
    if (err != ESP_OK) {
        return err;
    }
    const float lsb_per_g = 8192.0f; // +-4 g range
    *x = (int16_t)(r[0] | (r[1] << 8)) / lsb_per_g;
    *y = (int16_t)(r[2] | (r[3] << 8)) / lsb_per_g;
    *z = (int16_t)(r[4] | (r[5] << 8)) / lsb_per_g;
    return ESP_OK;
}

esp_err_t board_imu_read_tilt(float *x, float *y)
{
    float ax, ay, az;
    esp_err_t err = board_imu_read_accel(&ax, &ay, &az);
    if (err != ESP_OK) {
        return err;
    }
    // At rest an accelerometer reads the reaction to gravity, so "down" is
    // the opposite of the reading; the signs above fold that in.
    const float sx = IMU_SWAP_XY ? ay : ax;
    const float sy = IMU_SWAP_XY ? ax : ay;
    *x = IMU_SIGN_X * sx;
    *y = IMU_SIGN_Y * sy;
    return ESP_OK;
}

esp_err_t board_power_off(void)
{
    uint8_t v = 0;
    esp_err_t err = rd(s_pmu, 0x10, &v, 1); // PMU common config; bit 0 = software power off
    if (err != ESP_OK) {
        return err;
    }
    return wr(s_pmu, 0x10, v | 0x01);
}
