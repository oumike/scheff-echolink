# Waveshare ESP32-S3-LR1121-OLED-1.54 target — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add a `waveshare-lr1121` build of Scheff EchoLink with a four-button OLED UI, plus web-page calling on every board.

**Architecture:** New per-board files (`board_/audio_/display_waveshare_lr1121.c`) like the other S3 boards; `ui_oled.c` replaces the `ui*.c` touch UI on this board only, with its timing rules in pure-C `oled_logic.c` (ported from scheff-zello). Web config gains QSO connect/disconnect endpoints and a `vibrate` setting.

**Tech Stack:** ESP-IDF 5.5 via PlatformIO (pioarduino 55.03.312-1), LVGL 9 via esp_lvgl_port, `waveshare/esp_oled_ssd1309` 1.0.2, esp_codec_dev (ES8311 + ES7210), Python unittest host tests (`tests/host_harness.py`).

**Spec:** `docs/superpowers/specs/2026-12-30-waveshare-lr1121-oled-design.md`

**Reference implementation:** scheff-zello branch `waveshare-lr1121-oled`
(`/Volumes/T7Shield/Projects/scheff/scheff-zello`): `main/oled_logic.[ch]`,
`main/ui_oled.c`, the LR1121 blocks of `main/board.c`, `main/audio.c`,
`main/display.c`, `main/web_config.c` (`web_config_hotspot_start/stop`) and
`tests/test_runtime.py` (`OledLogicTests`). Port, don't reinvent; adapt
names from `ZELLO_` to `EL_`.

## Global Constraints

- Kconfig symbol `EL_BOARD_WAVESHARE_LR1121`; env/flasher id `waveshare-lr1121`; board name "Waveshare ESP32-S3-LR1121-OLED-1.54"; hostname `scheff-echolink-wslr`; AP prefix `Scheff-EchoLink-WSLR`.
- Every other board builds and behaves as before; touch-UI files are not built for this board and are not edited for it.
- ES7210 records MIC1|MIC2 only — never MIC3.
- `vibrate` values: `off`, `light`, `medium`, `strong` (NVS u8 0–3), default `medium`.
- Vibration starting values: light 45 %/100 ms, medium 70 %/150 ms, strong 100 %/250 ms, each preceded by 20 ms at 100 %.
- OLED off after 60 s without a button; activity keeps it lit at most 60 s after it ends.
- Wi-Fi fallback after 60 s without an IP (post-onboarding); MENU+BOOT 3 s starts the hotspot for 10 min.
- PTT while idle never transmits; long press (≥1 s) only calls.
- Never flash a device. Build only.
- Host tests: `python3 -m unittest discover -s tests` (baseline: 71 OK, 7 skipped).
- Firmware build: `scripts/build-upload-monitor.sh --<env> --just-build`.

## Review Focus

1. **Favorites change while one is shown** (deleted/unfavorited on the web) — the OLED must clamp the index and never call a stale entry. Test in Task 5 (`fav_select` clamp).
2. **Web connect while already connected / connecting** — must return 409, not tear down the live QSO. Test in Task 3.
3. **Disconnect confirm across a remote hang-up** — if the QSO ends while "Disconnect?" is up, the prompt clears and the next MENU press is "next favorite". Test in Task 5 (`confirm` logic).
4. **PTT long press when no favorites / not logged in** — nothing is transmitted or called; status says why. Covered by `ptt_idle_action` test in Task 5.
5. **Invalid `vibrate` in a restored backup** — rejected, existing value kept. Test in Task 2.

---

### Task 1: OLED timing logic (port)

**Files:**
- Create: `main/oled_logic.h`, `main/oled_logic.c` (copy from scheff-zello)
- Test: `tests/test_oled_logic.py`

**Interfaces — Produces:** exactly zello's `oled_logic.h` API (`btn_poll`, `btn_swallow`, `pwr_key_init/down`, `oled_saver_*`, `wifi_fallback_poll`, `combo_poll/engaged`).

- [ ] Port zello's `OledLogicTests` into `tests/test_oled_logic.py`, compiling with this repo's `host_harness.run_c` (pass `main/oled_logic.c` source via `implementation()`).
- [ ] Run: `python3 -m unittest tests.test_oled_logic -v` → FAIL (no file).
- [ ] Copy `oled_logic.[ch]`; keep comments, fix any zello-specific wording.
- [ ] Run again → PASS. Commit `oled: host-tested button, saver and Wi-Fi fallback timing`.

### Task 2: `vibrate` setting

**Files:** Modify `main/settings.h`, `main/settings.c`, `main/web_config.c` (settings JSON + backup write/restore), `main/web/index.html`; Test: `tests/test_storage.py` or a new `tests/test_settings.py`.

**Interfaces — Produces:**
- `settings.h`: `typedef enum { VIBRATE_OFF, VIBRATE_LIGHT, VIBRATE_MEDIUM, VIBRATE_STRONG } settings_vibrate_t;` and `uint8_t vibrate;` appended to `settings_t`.
- `const char *settings_vibrate_name(uint8_t v);` (out-of-range → `"medium"`).
- New field type `F_VIBRATE` in `FIELDS`: `settings_set("vibrate", name)` accepts only the four names (case-insensitive), else `ESP_ERR_INVALID_ARG`; load maps values >3 to `VIBRATE_MEDIUM`; print shows the name.
- Web: `/api/status` `"vibrate_supported": bool` (true only on this board), settings JSON/backup key `vibrate` with the name.

- [ ] Tests: default is `medium`; round trip of all four names; `"loud"` and `"4"` rejected and the value unchanged; stored u8 9 loads as `medium`; a backup with `vibrate="loud"` restores other settings but keeps vibrate.
- [ ] Run → FAIL. Implement. Run → PASS.
- [ ] Page: a Vibration `<select>` in the audio settings, hidden unless `vibrate_supported`. Extend `tests/test_web_page.py` to assert it exists and is hidden by default.
- [ ] Full host suite passes. Commit `settings: vibrate strength`.

### Task 3: Calling from the web page (all boards)

**Files:** Modify `main/web_config.c`, `main/web/index.html`; Test: `tests/test_web_auth.py` (route list) + a handler test file following the existing harness pattern.

**Interfaces — Produces:**
- `/api/status` adds `"qso": {"state": "idle"|"connecting"|"connected", "remote": str, "receiving": bool, "ptt": bool, "end_reason": str}` from `el_qso_get_status()`.
- `POST /api/qso/connect` body `{"target": "<call or node>"}` → 200 `{"ok":true}`; 409 when state ≠ idle; 400 when target empty; other `el_qso_connect` errors → 502 with message.
- `POST /api/qso/disconnect` → `el_qso_disconnect()`, 200.
- Both behind the existing session auth (`h_authorized`); bump `max_uri_handlers` if needed.

- [ ] Tests: unauthorized requests rejected (add routes to the auth route test); connect while connected → 409 and `el_qso_disconnect` not called; empty target → 400; status reports the stub QSO state.
- [ ] Run → FAIL. Implement. Run → PASS.
- [ ] Page: "Connect" button per station row; a call bar (state, remote, Disconnect) shown while not idle, refreshed by the existing status poll. Extend `tests/test_web_page.py` for the button and bar.
- [ ] Full host suite passes. Commit `web: connect and disconnect from the page`.

### Task 4: Board target, audio and display

**Files:**
- Create: `main/board_waveshare_lr1121.c`, `main/audio_waveshare_lr1121.c`, `main/display_waveshare_lr1121.c`, `boards/waveshare_lr1121.json`, `sdkconfig.waveshare-lr1121.defaults`
- Modify: `main/Kconfig.projbuild`, `main/board.h`, `main/display.h`, `main/CMakeLists.txt`, `main/idf_component.yml`, `platformio.ini`, `scripts/build-upload-monitor.sh`

**Interfaces — Produces:**
- `board.h` block with zello's pin defines (`BOARD_I2C_SDA 13`, `SCL 14`, `BOARD_OLED_ADDR 0x3C`, I2S 17/18/21/16/15, `BOARD_ES8311_ADDR 0x18`, `BOARD_ES7210_ADDR 0x40`, `BOARD_PA_EN 8`, `BOARD_VIBRATE 9`, SD 12/10/11, `BOARD_LORA_CS 42`, `BOARD_BOOT_BUTTON 0`, `BOARD_MENU_BUTTON 5`, `BOARD_PTT_BUTTON 6`, `BOARD_PWR_BUTTON 4`, `BOARD_BQ27220_ADDR 0x55`), plus `esp_err_t board_vibrate(uint8_t level);` and `bool board_charging(void);`; `board_battery_percent()` reads BQ27220 state of charge.
- `display.h`: `DISPLAY_H_RES 128`, `DISPLAY_V_RES 64` (before the generic S3 branch) and `void display_backlight(bool on);` for this board too.
- Sources for this board: board/display/audio above + `sdcard_wio_l2.c` + `ui_oled.c` + `oled_logic.c`; **not** `ui*.c` touch files, `ptt.c`, `saver_logo.c`. Move `ui.c ui_wifi.c ui_account.c ui_home.c ui_chat.c ui_notes.c` out of `COMMON_SRCS` into a `UI_SRCS` list used by every other board.
- Task 4 ships a temporary `ui_oled.c` that implements `ui.h` with a single "Scheff EchoLink" label so the env links; Task 5 replaces it.
- `sdkconfig.waveshare-lr1121.defaults`: the Wio's file with the board swapped, `CODEC_ES7210_SUPPORT` instead of ES7243E, unscii 8/16 fonts with unscii 8 default, no Montserrat default, `ZELLO`→none.
- `platformio.ini` `[env:waveshare-lr1121]` like `cardputer-adv`'s USB reset block but 16 MB / `partitions.csv`; build script `--waveshare-lr1121`.

- [ ] Implement, adapting zello's LR1121 blocks to this repo's per-board file style (compare `board_wio_l2.c`, `audio_wio_l2.c`, `display_wio_l2.c`). Audio runs at `AUDIO_RATE` (8 kHz), MCLK ×256, std stereo, ES8311 DAC only, ES7210 MIC1|MIC2 averaged.
- [ ] Run: `scripts/build-upload-monitor.sh --waveshare-lr1121 --just-build` → success.
- [ ] Run: `--wio-tracker-l2 --just-build` and `--tdeck-plus --just-build` → success (CMake change touches them).
- [ ] Host suite passes. Commit `waveshare-lr1121: board target, audio, OLED display`.

### Task 5: OLED UI, buttons, vibration, Wi-Fi recovery

**Files:** Replace `main/ui_oled.c`; extend `main/oled_logic.[ch]`; modify `main/web_config.[ch]`, `main/app_main.c` (only if needed); Test: `tests/test_oled_logic.py`.

**Interfaces:**
- Consumes: Task 1 logic, Task 2 `g_settings.vibrate`, Task 4 board API, `server_list_get_bucket(SERVER_BUCKET_FAVORITES…)`/`server_list_favorite_count()`, `el_qso_*`, `web_config_access_code()`.
- Produces in `oled_logic.h` (pure, tested):
  - `size_t fav_select(size_t index, size_t count);` → `index` clamped to `count-1`, 0 when `count == 0`.
  - `typedef enum { PTT_IDLE_NONE, PTT_IDLE_CALL, PTT_IDLE_NO_FAVORITES, PTT_IDLE_OFFLINE } ptt_idle_t;` `ptt_idle_t ptt_idle_action(size_t fav_count, bool logged_in);`
  - `typedef struct { bool open; uint32_t since; } confirm_t;` `void confirm_open(confirm_t*, uint32_t now);` `bool confirm_press(confirm_t*, uint32_t now);` (true = confirmed within 3000 ms) `void confirm_poll(confirm_t*, bool connected, uint32_t now);` (closes on timeout or when not connected).
- `web_config.h`: `esp_err_t web_config_hotspot_start(void); void web_config_hotspot_stop(void);` as zello (on-request hotspot not auto-stopped on IP; 10 min timeout lives in ui_oled).

- [ ] Tests for `fav_select`, `ptt_idle_action`, `confirm_*` (confirm at 2999 ms true; at 3000 ms false; remote hang-up closes it so next press returns false).
- [ ] Run → FAIL. Implement logic. Run → PASS.
- [ ] Implement `ui_oled.c` per the spec's screens and button table: an input task polling buttons every 10 ms (PTT down while connected → `el_qso_set_ptt(true)`, up → false; ≥1 s while idle → `ptt_idle_action` → `el_qso_connect(call)`; the release after a long press never keys), an LVGL timer at 200 ms for redraws, buzz via `board_vibrate(g_settings.vibrate)` on QSO idle→connected when incoming and on `receiving` false→true, saver + 1 px shift every 3 min, Setup screen with hotspot SSID, `http://<ip>`, access code and next step, Info screen with SSID/IP/access code/version.
- [ ] Build this env and wio-tracker-l2 → success. Host suite passes. Commit `waveshare-lr1121: OLED UI, buttons, vibration, Wi-Fi recovery`.

### Task 6: CI, flasher site, README

**Files:** `.github/workflows/build.yml` (matrix), `.github/workflows/release.yml` (if it lists envs), `site/devices.json`, `README.md` (intro list, PTT line, a "Hardware notes (Waveshare ESP32-S3-LR1121-OLED-1.54)" section with the pin table and button table, untested-on-hardware note), `RELEASE_NOTES.md` only if the repo adds unreleased entries there.

- [ ] Edit; `python3 -m unittest discover -s tests` passes (site/README tests included).
- [ ] Build every ESP32 env with `--just-build` → all succeed.
- [ ] Commit `waveshare-lr1121: CI, flasher site and README`.
