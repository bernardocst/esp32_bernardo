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

## How it's organised

One firmware (`firmware/`) holds a launcher and every app.

The home screen is the **watch face**. The top button (or a swipe up from
the bottom) opens the **Orbit** launcher: apps sit on a ring you spin with
your finger like a watch bezel; the one at 12 o'clock shows large in the
centre with a live line (the time, a best score). Tap it to open.

| Control | Does |
|---|---|
| Top button (**PWR**) | Home: from an app or the launcher, the watch face; from the face, the launcher. Hold ~10 s: power off |
| Bottom button (**BOOT**) | Control panel: brightness and volume arcs, Wi-Fi, Bluetooth, mute, settings |
| Swipe down from the top edge | Control panel (swipe up on it to close) |
| Swipe right from the left edge | Back: a level up in Settings, otherwise to the launcher; from the launcher to the face |
| Swipe up from the bottom edge | The same as the top button |

The screen turns off after the time set in Settings (30 s by default); a touch
or a button wakes it without doing anything else. If it turned off at the
launcher it wakes on the face. Tilt Rush and Level keep it on.

```
firmware/              the ESP-IDF project: boot code, sdkconfig, partitions
apps/<name>/           one folder per app, each a small component
components/
  app_core/            the app contract, open/close, buttons, gestures,
                       screen sleep, control panel
  launcher/            the app ring (Orbit)
  sysconf/             settings saved in flash, time zones, system time
  storage/             microSD card (mounted at /sdcard, never formatted)
  ui_kit/              shared list/row widgets and the zoom keyboard for app pages
  net/                 Wi-Fi and internet time (SNTP)
  ble_link/            Bluetooth LE: name and battery service
  board_extras/        RTC, battery gauge, IMU, power off (not in the Waveshare BSP)
  sfx/                 speaker: synthesiser, WAV playback from flash or SD, volume
assets/                startup sound (tools/convert-sound.py makes the WAV)
```

| App | What it shows |
|---|---|
| Tilt Rush | Tilt game: roll the ball onto targets against the clock |
| Clock | Analog clock from the RTC, date, battery level |
| Paint | Finger painting on a full-screen canvas in PSRAM |
| Level | Bubble level from the accelerometer |
| Sounds | Note pads and a tune through the speaker |
| Recorder | Records from the microphones to the SD card (WAV) and plays recordings back |
| Files | Browses the SD card: play WAV files, read text files, delete files |
| Hello | Tap counter and an edge ring that sets brightness |
| Settings | Wi-Fi, Bluetooth, sound, display, time zone and clock, device info, restart / power off |

### Writing an app

An app is a `const app_t` with a name, an icon, a colour and a `start(screen)`
function that builds its UI on the screen it's given. Look at `apps/hello`.

- Everything created on that screen is deleted when the app closes.
- Use `app_timer_create()` instead of `lv_timer_create()`, so the timer stops
  when the app closes.
- Add a `stop()` only for things like memory you allocated (see `apps/paint`).
- `board_imu_read_tilt()` gives "which way is down" in screen coordinates;
  `SFX_PLAY()` plays a sound.
- Optional fields: `glance()` for the launcher's live line, `back()` to handle
  the back swipe inside your app, `keep_awake` to keep the screen on.
- Text entry: `ui_keyboard_create()` gives a zoom-then-tap keyboard: tap a
  letter to zoom that part of the keyboard, tap again to type (wide keys like
  space and OK act on the first tap).
- Read and change settings through `sysconf.h`; time is kept in UTC and
  `localtime()` applies the chosen time zone.

Then add the app to the `APPS` list in `firmware/main/main.c` and to the
`PRIV_REQUIRES` line in `firmware/main/CMakeLists.txt`.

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
bonus, the level table) are at the top of `apps/tiltrush/tiltrush.c`.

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

The board ships with Waveshare's Brookesia demo firmware. Flashing this
firmware overwrites it. To save a full 16 MB image to `backups/`, run:

```bash
./tools/backup-flash.sh
```

## Build, flash, monitor

```bash
./run.sh
```

`run.sh` builds, flashes and opens the log, using the first `/dev/cu.usbmodem*`
port. Set `PORT=...` to pick another one, or pass your own `idf.py` actions:
`./run.sh build`. Press `Ctrl+]` to leave the log.

To check that every app opens and closes cleanly, flash the self-test build. It
cycles through all apps twice and logs free memory:

```bash
./run.sh -B build-selftest -DAPP_SELFTEST=1 build flash monitor
```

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
  `IMU_SIGN_Y` or `IMU_SWAP_XY` in `components/board_extras/board_extras.c`.
  Both the level and the game use them.
- The clock app sets the RTC to the build time when the RTC has no valid
  time. Build and flash in one go so the clock is close.
