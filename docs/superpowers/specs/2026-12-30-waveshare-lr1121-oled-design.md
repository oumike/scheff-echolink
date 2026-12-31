# Waveshare ESP32-S3-LR1121-OLED-1.54 target — design

## Intent

Run Scheff EchoLink on the Waveshare ESP32-S3-LR1121-OLED-1.54 as a pocket
EchoLink box: set it up once from a phone, then pick a favorite, call it and
talk with the board's buttons. It mirrors the scheff-zello port for the same
board (branch `waveshare-lr1121-oled` there), which already solved the
hardware. Every existing board must build and behave as before.

## Hardware

Same board as the zello port; see its design doc
(`scheff-zello/docs/superpowers/specs/2026-12-30-waveshare-lr1121-oled-design.md`).
In short: ESP32-S3R8, 16 MB flash, 8 MB octal PSRAM; one I2C bus SDA 13 /
SCL 14 (SSD1309 OLED 0x3C, ES8311 0x18, ES7210 0x40, BQ27220 0x55); I2S0
MCLK 17 / BCLK 18 / WS 21 / DOUT 16 / DIN 15; amp enable GPIO 8 (high on);
mics on ES7210 MIC1+MIC2 (**never MIC3**, the speaker loopback); buttons
BOOT 0, MENU 5, PTT 6 (active low, pull-ups), PWR 4 (external pull-up,
polarity unknown); vibration motor GPIO 9 (high on); microSD SDMMC 1-bit
CLK 12 / CMD 10 / D0 11; LR1121 CS 42 held high; console on USB Serial/JTAG.

## Goals

- New build env `waveshare-lr1121` with the same release artifacts as the
  other boards (factory + OTA images, web flasher entry, CI matrix).
- EchoLink both ways: call a favorite from the buttons, talk on PTT, hear the
  other side on the speaker; incoming calls auto-accepted as today
  (`accept_incoming`).
- A button-driven OLED UI (below).
- Calling from the web page too (option C): a Connect button per station and
  a Disconnect button, on **every** board (my call: it's additive and useful
  everywhere; no on-device UI of other boards changes).
- Battery % from the BQ27220; a buzz on incoming call / start of receive,
  with a `vibrate` setting.

## Non-goals

LoRa, BLE, RTC, on-device text entry, chat display, browsing the full
directory on the device (favorites only), echo cancellation, sleep modes.

## Anti-goals

- Any other board's behaviour or settings change.
- The OLED left lit for hours (burn-in).
- PWR handling that fights the hardware power controller (≥3 s hold).
- Transmitting by accident: PTT while idle must never key up; it only calls.

## Approaches (picked: C)

- A. Favorites on device only — quick, phone-free after setup, favorites only.
- B. Web page dials, device only talks — simplest, needs a phone per call.
- **C. A + B — chosen by the user.**

For the OLED UI itself, the zello approach carries over: a dedicated
`ui_oled.c` on LVGL at 1 bpp replacing the touch UI on this board only.

## Design

### Build target

- Kconfig `EL_BOARD_WAVESHARE_LR1121`, depends on `IDF_TARGET_ESP32S3`;
  `EL_LOCATION` default "Waveshare LR1121".
- `platformio.ini` `[env:waveshare-lr1121]`, `boards/waveshare_lr1121.json`,
  `sdkconfig.waveshare-lr1121.defaults` (S3 settings as the Wio's + unscii
  fonts), 16 MB flash, `partitions.csv`, USB-Serial/JTAG reset handling as the
  Cardputer-Adv.
- Added to `.github/workflows/build.yml`/`release.yml`, the build script,
  `site/devices.json`, README hardware section.

### Board files (per-board files, as this repo does)

- `board_waveshare_lr1121.c`: one I2C bus (both `board_*_i2c_bus()` return
  it), amp GPIO 8, LR1121 CS high, BQ27220 SoC + charging flag,
  `board_vibrate(level)` (LEDC PWM on GPIO 9, one-shot esp_timer ends it).
- `audio_waveshare_lr1121.c`: I2S0 std stereo at the EchoLink 8 kHz rate
  (MCLK ×256), ES8311 DAC only, ES7210 MIC1|MIC2 averaged.
- `display_waveshare_lr1121.c`: SSD1309 via `waveshare/esp_oled_ssd1309`
  1.0.2 (what the zello port uses), LVGL I1, contrast as brightness,
  `display_backlight(on)` = panel on/off.
- microSD: reuse `sdcard_wio_l2.c` (1-bit SDMMC, pins from `board.h`).
- PTT: `ptt.c` is not built for this board; the OLED UI's input task owns all
  four buttons.

### OLED UI (`ui_oled.c` + pure `oled_logic.c`, ported from zello)

Implements `ui.h` (`ui_start`; the keyboard/text-field hooks are no-ops).
Redraws on QSO status changes (polled every 200 ms), onboarding changes and
a 1 s tick.

Home, idle:
```
┌────────────────────────────┐
│KD8XYZ             ▂▄▆ 87%  │  inverted bar: own call, Wi-Fi, battery
│ 2/5  ★                     │  favorite index
│ W1AW-R                     │  big: selected favorite
│Idle · hold PTT to call     │  status / last end reason · vol
└────────────────────────────┘
```
Connecting: `Calling W1AW-R…`. Connected: big line is the remote call, status
`Connected · vol 70`; while receiving `◀ W1AW-R`; while transmitting the
screen inverts and shows `TX`. No favorites: "No favorites — add them on the
web page" plus the address.

Setup (onboarding incomplete or hotspot up): hotspot name, address, access
code, next step (Wi-Fi / account).

Info (MENU long press; leaves on MENU or after 10 s): SSID, IP, access code,
firmware version.

| Button | Short | Long (≥1 s) |
|---|---|---|
| PTT (6) | connected: hold to talk | idle: call the shown favorite (release doesn't key) |
| MENU (5) | idle: next favorite; connected: "Disconnect?" — MENU again within 3 s confirms | Info |
| BOOT (0) | volume −10 | screen off/on |
| PWR (4) | volume +10 | nothing |

PTT while connecting does nothing. Volume saved via the `volume` setting.
PWR polarity learned as in zello (level stable 2 s = released).

Screen saver / burn-in: as zello — off after 60 s without a button; a talk
burst or an incoming call turns it on, staying lit at most 60 s after
activity ends; 1 px shift every few minutes; a wake press only wakes, except
PTT which still acts.

Wi-Fi recovery (this board only, as zello): after onboarding, 60 s without an
IP starts the setup hotspot; MENU+BOOT held 3 s starts it immediately for 10
minutes. Needs a small `web_config_hotspot_start(timeout)` entry point.

### Web page: calling (all boards)

- `/api/status` gains `qso: {state, remote, receiving, ptt, end_reason}`.
- `POST /api/qso/connect {target}` → `el_qso_connect()`; `POST
  /api/qso/disconnect`.
- Page: a Connect button on each station row, a status bar with Disconnect
  while connecting/connected.
- Status reports `vibrate_supported` so the page shows the `vibrate`
  dropdown only on this board.

### Vibrate setting

`vibrate` u8 in `settings_t` (off / light / medium / strong; default medium),
console `set vibrate <name>`, web settings + backup like `volume`; invalid
values rejected. Starting strengths (tune on hardware): light 45 %/100 ms,
medium 70 %/150 ms, strong 100 %/250 ms, each with a 20 ms 100 % kick. Fires
on an incoming call and when receive starts; other boards ignore it.

## Verification

- `scripts/build-upload-monitor.sh --waveshare-lr1121 --just-build` and every
  other env still builds.
- Host tests pass; new ones for `oled_logic` (buttons, saver, fallback,
  combo), the `vibrate` setting and the QSO web endpoints.
- **No flashing** until the user says so. Hardware checks later: OLED init,
  mic channels, PWR polarity, volume curve, vibration strengths.

## Left to the builder

Exact pixel layout, signal-bar thresholds, web page styling of the call
controls.
