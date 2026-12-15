// Small drivers for the parts of the board the Waveshare BSP does not expose:
// the PCF85063 RTC, the AXP2101 battery gauge and the QMI8658 accelerometer.
// All of them share the BSP's I2C bus (SDA 15, SCL 14).
#pragma once

#include <stdbool.h>
#include <time.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

#ifdef __cplusplus
extern "C" {
#endif

// Probe and attach whichever of the three chips answer. Pass bsp_i2c_get_handle().
esp_err_t board_extras_init(i2c_master_bus_handle_t bus);

// PCF85063 real-time clock (keeps time on the battery). Stores local time.
esp_err_t board_rtc_get(struct tm *out);
esp_err_t board_rtc_set(const struct tm *in);

// AXP2101 fuel gauge. Returns 0-100, or -1 if no battery or no PMIC.
int board_battery_percent(void);
bool board_battery_charging(void);

// Turns the board off through the AXP2101 (press the top button to turn it on).
esp_err_t board_power_off(void);

// QMI8658 accelerometer, raw sensor axes, in g. ESP_ERR_INVALID_STATE if the IMU was not found.
esp_err_t board_imu_read_accel(float *x, float *y, float *z);

// Which way is down, in screen coordinates and in g (-1..1):
// x > 0 when the right edge is lower, y > 0 when the bottom edge is lower.
// A ball should roll toward (x, y); a bubble floats toward (-x, -y).
esp_err_t board_imu_read_tilt(float *x, float *y);

#ifdef __cplusplus
}
#endif
