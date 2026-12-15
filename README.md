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
| `06_tiltrush` | Tilt game: roll the ball onto targets against the clock |

Each app is its own ESP-IDF project under `apps/`. They share
`common/sdkconfig.defaults`, `common/partitions.csv`, and two components in
`common/components`:

- `board_extras`: small drivers for the RTC, battery gauge and IMU, which the
  Waveshare BSP doesn't expose. `board_imu_read_tilt()` gives "which way is
  down" in screen coordinates.
- `sfx`: a tiny synthesiser for the speaker. Sounds are lists of notes (sine,
  square, triangle or noise, with pitch slides) played on a background task.

## Tilt Rush

Tap to start. Tilt the board to roll the ball onto the green target. Each
target is worth 10 × level points and adds a few seconds; the game starts with
20 s. Every 5 targets the level goes up:

| Level | What changes |
|---|---|
| 1 | Closed wall, the ball just bounces |
| 2 | Two gaps in the wall: roll out and it's game over |
| 3 | Three gaps, and the wall turns |
| 4 | A barrier splits the arena, with a door in the middle |
| 5 | Four gaps, and two portals that teleport the ball across the barrier |
| 6 | The barrier and portals spin too |
| 7+ | Five gaps, faster spin, less time per target |

The best score is kept in flash (NVS). Tuning values (speed, bounce, time
bonus, the level table) are at the top of `apps/06_tiltrush/main/main.c`.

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

If the board stops responding to flashing: with the battery attached,
unplugging USB doesn't reset it. Hold **PWR** for about 10 s until the screen
goes off, or unplug the battery. Then hold **BOOT** while plugging USB back in
to enter download mode, and flash again.

## Notes

- The panel needs even-aligned flush areas and a 6-pixel column offset. The
  BSP handles both, so just use LVGL normally.
- Don't call LVGL from your own tasks without `bsp_display_lock()` /
  `bsp_display_unlock()`. Timers created with `lv_timer_create` already run
  inside the LVGL task.
- If the ball or bubble moves the wrong way, change `IMU_SIGN_X`,
  `IMU_SIGN_Y` or `IMU_SWAP_XY` in `common/components/board_extras/board_extras.c`.
  Both the level and the game use them.
- `02_watchface` sets the RTC to the build time when the RTC has no valid
  time. Build and flash in one go so the clock is close.
