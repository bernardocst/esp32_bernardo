# AMOLED 1.75 sample apps

Small ESP-IDF + LVGL 9 apps for the **Waveshare ESP32-S3-Touch-AMOLED-1.75**.

| | |
|---|---|
| SoC | ESP32-S3R8, dual core 240 MHz, 8 MB octal PSRAM, 16 MB flash |
| Display | 1.75" round AMOLED, 466 × 466, CO5300 over QSPI |
| Touch | CST9217 (I2C 0x5A) |
| Audio | ES8311 speaker codec + NS4150B amp, ES7210 with 3 mics |
| Sensors | QMI8658 IMU (0x6B), PCF85063 RTC (0x51) |
| Power | AXP2101 PMIC (0x34), 1S LiPo connector |
| USB | Native USB Serial/JTAG (`/dev/cu.usbmodem*`) |

## Apps

| App | What it shows |
|---|---|
| `01_hello` | Tap counter and an edge ring that sets brightness |
| `02_watchface` | Analog clock from the RTC, date, battery level |
| `03_paint` | Finger painting on a full-screen canvas in PSRAM |
| `04_level` | Bubble level from the accelerometer |
| `05_soundboard` | Note pads and a tune through the speaker |

Each app is its own ESP-IDF project under `apps/`. They share
`common/sdkconfig.defaults`, `common/partitions.csv`, and
`common/components/board_extras`: small drivers for the RTC, battery gauge,
and IMU, which the Waveshare BSP doesn't expose.

## Setup

You need ESP-IDF **v5.5.5 or newer**, because the BSP
(`waveshare/esp32_s3_touch_amoled_1_75` 3.x) requires it.

```bash
mkdir -p ~/esp && git clone -b v5.5.5 --recursive --depth 1 https://github.com/espressif/esp-idf.git ~/esp/esp-idf
```

```bash
~/esp/esp-idf/install.sh esp32s3
```

```bash
. ~/esp/esp-idf/export.sh
```

## Back up the factory firmware first

The board ships with Waveshare's Brookesia demo firmware. Flashing any app
here overwrites it. To save a full 16 MB image to `backups/`, run:

```bash
./tools/backup-flash.sh
```

## Build, flash, monitor

```bash
./run.sh 01_hello
```

`run.sh` uses the first `/dev/cu.usbmodem*` port. Set `PORT=...` to pick another
one, or pass your own `idf.py` actions: `./run.sh 03_paint build`.
Press `Ctrl+]` to leave the monitor.

If the board doesn't show up for flashing, hold **BOOT**, tap **RESET**, then
release BOOT.

## Notes

- The panel needs even-aligned flush areas and a 6-pixel column offset. The
  BSP handles both, so just use LVGL normally.
- Don't call LVGL from your own tasks without `bsp_display_lock()` /
  `bsp_display_unlock()`. Timers created with `lv_timer_create` already run
  inside the LVGL task.
- `04_level`: if the bubble moves the wrong way, flip `AXIS_X` / `AXIS_Y`.
- `02_watchface` sets the RTC to the build time when the RTC has no valid
  time. Build and flash in one go so the clock is close.
