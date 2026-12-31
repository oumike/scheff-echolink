# scheff-echolink

An EchoLink client for the **LilyGO T-Display-P4** (ESP32-P4), **M5Stack
Tab5** (ESP32-P4), **LilyGO T-Deck Plus** (ESP32-S3), **Seeed Wio Tracker
L2** (ESP32-S3), **M5Stack Cardputer-Adv** (ESP32-S3), **Waveshare
ESP32-S3-LR1121-OLED-1.54** (ESP32-S3) and the **M5Stack CardputerZero**
(Raspberry Pi CM0, Linux).
It uses
each board's onboard display, microphone, speaker and Wi-Fi hardware so you
can connect to EchoLink stations, links, repeaters and conferences without a
PC.

**Status: early.** The ESP32 targets compile with PlatformIO's ESP-IDF v5.5;
the Tab5 and the CardputerZero have been run on a device, the others not yet.
The protocol pieces were checked on the host (see
[Verification](#verification)).

**Install from the browser:** [oumike.github.io/scheff-echolink](https://oumike.github.io/scheff-echolink/)
flashes the latest release over USB (desktop Chrome or Edge). It's built
from `site/` by the Pages workflow, which also runs after every release.

## What works (in code)

- Login to the EchoLink directory (TCP 5200). It re-registers every 5 min and
  reports ONLINE when idle and BUSY while in a QSO.
- Station list download, with lookup by callsign, node number or IP.
- Outgoing and incoming QSOs over UDP 5198/5199:
  - RTCP SDES keepalives and BYE
  - GSM 06.10 audio: 4 frames (80 ms) per packet
  - info and chat text
- Full audio path at 8 kHz mono: mic → GSM encode → UDP, and UDP → GSM
  decode → 240 ms jitter buffer → speaker.
- Half-duplex PTT: hold **BOOT** on T-Display-P4, hold **Space** on T-Deck
  Plus, hold the **user button** on Wio Tracker L2, hold **Space** or **G0** on
  Cardputer-Adv, hold **PTT** on the Waveshare LR1121, hold the on-screen talk
  button (the only option on the Tab5), or use the `ptt` console command.
- USB headset on the Tab5's USB-A port (see below).
- Serial console for setup and operation. Settings are saved in NVS.
- Mic → speaker loopback mode for testing the audio hardware.

## Hardware notes (T-Display-P4 V1.0)

| Function | Details |
| --- | --- |
| Codec | ES8311 @ I2C 0x18 on SDA 20 / SCL 21; I2S0 MCLK 13, BCLK 12, WS 9, DOUT 10, DIN 11 |
| Audio power | XL9535 expander (I2C 0x20 on SDA 7 / SCL 8) IO6. This turns on the NS4150B amp and the ES8311 analog rail |
| Wi-Fi | ESP32-C6 over SDIO slot 1 (CLK 18, CMD 19, D0–D3 14–17). C6 EN is XL9535 IO14 |
| PTT | BOOT = GPIO35, active low. This pin is also Ethernet RMII TXD1, so it can't be used as PTT if Ethernet is ever enabled |

Pins are taken from LilyGO's
`lilygo_device_driver/src/device/t_display_p4/t_display_p4_config.h`.

Wi-Fi uses **ESP-Hosted** through LilyGO's fork, which is a submodule in
`third_party/esp_hosted`. The fork adds a reset callback, which is needed
because the C6 EN line is on the I/O expander. The C6 must run the matching
ESP-Hosted slave firmware. The LilygoBox factory image already uses it. If
you've flashed something else onto the C6, reflash the network-adapter image
from the [LilygoBox releases](https://github.com/Xinyuan-LilyGO/lilygobox-espidf/releases/latest),
or run `scripts/flash-c6.sh <port> [image.bin]` over the C6's UART connector.
If you don't give an image, the script uses the ESP-Hosted v2.12 C6 image that
ships with PlatformIO's Arduino-ESP32.
The T-Display-P4 README explains the procedure.

## Hardware notes (T-Deck Plus)

| Function | Details |
| --- | --- |
| Display | ST7789 320x240 landscape LCD with GT911 touch |
| Audio | ES7210 microphone ADC on I2S1; I2S speaker on I2S0 |
| Wi-Fi | Native ESP32-S3 Wi-Fi |
| PTT | Hold the keyboard Space bar; raw keyboard matrix mode provides press and release state |
| Storage | microSD over the display's shared SPI2 bus |

The Plus uses the original T-Deck peripheral pin map; its integrated GPS does
not change the display, keyboard, audio, SD or battery connections used here.

## Hardware notes (Wio Tracker L2)

| Function | Details |
| --- | --- |
| Display | NV3031B 240x320 LCD over QSPI (SPI3: SCLK 42, IO0–IO3 41/40/39/38, CS 46), driven as 320x240 landscape. LP5814 backlight driver at I2C 0x2C. GT911 touch at 0x5D, polled |
| I/O expander | PCA9555 at 0x21 on I2C SDA 47 / SCL 48. It switches LCD power and reset, touch reset, the audio amp (IO12), SD power (IO14) and GNSS power (kept off) |
| Audio | ES8311 DAC at 0x18 and ES7243E microphone ADC at 0x14 on one I2S port: MCLK 10, BCLK 11, WS 12, DOUT 16, DIN 15 |
| Wi-Fi | Native ESP32-S3 Wi-Fi |
| PTT | User button = GPIO0 (also the BOOT strap), active low |
| Storage | microSD over 1-bit SDMMC: CLK 2, CMD 3, D0 1 |
| Battery | ADS1115 at 0x48, AIN0 through a 1:2 divider |

Pins come from Seeed's Meshtastic variant and camillia-mt. The panel init
sequence follows LovyanGFX's `Panel_NV3031B`. The SX1262 LoRa radio and the
GNSS module aren't used: the radio's CS (GPIO21) is held high and GNSS power
stays off. Display colours, touch mapping and the microphone path haven't been
checked on a device yet.

## Hardware notes (Cardputer-Adv)

| Function | Details |
| --- | --- |
| Display | ST7789V2 240x135 LCD on SPI2 (SCK 36, MOSI 35, CS 37, DC 34, RST 33), landscape; PWM backlight on GPIO38 |
| Keyboard | TCA8418 at I2C 0x34 (SDA 8 / SCL 9), interrupt on GPIO11 |
| Audio | ES8311 codec at 0x18 on I2S0 without MCLK: BCLK 41, WS 43, DOUT 42, DIN 46. MEMS microphone; speaker through the NS4150B amplifier |
| Wi-Fi | Native ESP32-S3 Wi-Fi |
| PTT | Hold **Space** (when no text field has focus) or the **G0** button (GPIO0) |
| Storage | microSD on SPI3: SCK 40, MOSI 14, MISO 39, CS 12 (the LoRa cap's CS, GPIO5, is held high) |
| Battery | ADC on GPIO10 through a 1:2 divider |

The ESP32-S3FN8 has **8 MB flash and no PSRAM**, so everything shares the
S3's internal RAM and the build uses `partitions_8mb.csv` (see
[Partition table](#partition-table)). To fit, the EchoLink station list
(some 6,500 stations) isn't held in RAM: it is written as it downloads to
`echolink/stations.bin` on the microSD card, or to the `storage` partition
without one, and looking a station up reads through that file. The list is
refreshed every 15 minutes on a card and hourly on the partition, to spare
the flash; a card mounted after the first download takes over from the
partition with an immediate refresh. The saved server list holds at most 200 nodes
(fewer if internal RAM is short), taken from that file after the first
download: conferences first, then links, then repeaters. The letter lists and
search show those, then every other online station from the file, a page at
a time. TLS frees its buffers between records.

Keys follow the CardputerZero: the arrows are fn+; . , / (and plain ; . , /
when no text field has focus), **`** is Back (fn+` types it, shift+` gives
~), Tab / shift+Tab move between controls, fn+Backspace is delete, and the
minus and = (+) keys set the volume when no text field has focus (fn+- /
fn+= anywhere). The IMU and the expansion port stay off; nothing
has been checked on a device yet.

## Hardware notes (Waveshare ESP32-S3-LR1121-OLED-1.54)

| Function | Details |
| --- | --- |
| Display | SSD1309 128x64 one-bit OLED at I2C 0x3C (SDA 13 / SCL 14), through Waveshare's `esp_oled_ssd1309` driver; contrast is the brightness |
| Audio | ES8311 DAC at 0x18 and ES7210 microphone ADC at 0x40 on one I2S port: MCLK 17, BCLK 18, WS 21, DOUT 16, DIN 15. Only MIC1 and MIC2 are recorded (averaged); MIC3 carries the speaker. NS4150B amplifier enable on GPIO8 |
| Wi-Fi | Native ESP32-S3 Wi-Fi |
| Buttons | PTT = GPIO6, MENU = GPIO5, BOOT = GPIO0 (all active low), PWR = GPIO4 (also the hardware power switch) |
| Vibration | Motor on GPIO9, LEDC PWM |
| Storage | No microSD slot: the server lists live in the internal `storage` partition, and SD backup and crash reports are unavailable |
| Battery | BQ27220 fuel gauge at 0x55 (charge and charging state) |

The LR1121 LoRa radio isn't used: its CS (GPIO42) is held high. There is no
touch screen, so the board runs its own small UI (`ui_oled.c`) instead of
the touch screens. Set up Wi-Fi and the account, and pick favorites, on the
[web config](#web-config); the device then calls and talks with four buttons:

| Button | Short press | Long press (1 s) |
| --- | --- | --- |
| PTT | connected: hold to talk | idle: call the favorite shown (releasing doesn't key) |
| MENU | idle: next favorite; connected: "Disconnect?", press again within 3 s to confirm | Info screen (SSID, IP, access code, version) |
| BOOT | volume −10 | screen off |
| PWR | volume +10 | — (held 3 s it switches the board off) |

Holding MENU and BOOT together for 3 s starts the setup hotspot for 10
minutes; after setup, the hotspot also comes up by itself when Wi-Fi has had
no address for a minute. The screen turns off after a minute without a button
(an incoming call or someone talking lights it again), and the first press on
a dark screen only wakes it, except PTT. The motor buzzes when a call comes in
and when the other station starts talking; set its strength (off, light,
medium, strong) in the web config's Device section. Pins follow Waveshare's
examples and the scheff-zello port; nothing has been checked on a device yet.

## Hardware notes (Tab5)

| Function | Details |
| --- | --- |
| Display | 5" 720x1280 MIPI-DSI LCD, 2 lanes: ST7123, ST7121 or ILI9881C, identified at boot by the touch controller beside it (ST7123/ST7121 touch at 0x55, or GT911). Backlight PWM on GPIO22 |
| I/O expanders | PI4IOE5V6408 at 0x43 and 0x44 on I2C SDA 31 / SCL 32. They switch the speaker amp, LCD/touch reset, the C6's power and the USB-A port's 5 V |
| Audio | ES8388 DAC at 0x10 and ES7210 microphone ADC at 0x40 on one I2S port: MCLK 30, BCLK 27, WS 29, DOUT 26, DIN 28 |
| Wi-Fi | ESP32-C6 over ESP-Hosted SDIO (CLK 12, CMD 13, D0–D3 11/10/9/8, reset 15) |
| PTT | No button: hold the on-screen talk button in Chat, or use `ptt` |
| Storage | microSD on SDMMC slot 0, 4-bit, as on the T-Display-P4 |
| Battery | INA226 at 0x41 (2S pack) |
| USB headset | USB-A host port (see below) |

Pins and init sequences come from M5Stack's Tab5 BSP, M5Unified/M5GFX,
scheff-zello and monster-cyberspace. The panel, audio and Wi-Fi bring-up
haven't been checked on a device with this firmware yet.

### USB headset (Tab5)

Plug a USB headset or USB sound card (UAC 1.0, e.g. a C-Media adapter) into
the Tab5's USB-A port. While it's plugged in its microphone feeds transmit
and its earphones get receive audio; the built-in mic and speaker take over
again when it's unplugged. Hot-plugging works. `status` on the console shows
whether a headset is in use, and `set volume` sets the headset's volume too.

- The device needs a 16-bit PCM format at 8, 16, 24, 32 or 48 kHz, mono or
  stereo; it is converted to EchoLink's 8 kHz mono. Adapters that only offer
  44.1 kHz aren't supported.
- Many adapters mix the microphone into the earphones in hardware (sidetone);
  the firmware mutes that path when it finds a control for it.
- `mic_gain` only affects the built-in microphones, and headset buttons
  aren't used for PTT.
- Turn it off with `CONFIG_EL_USB_AUDIO` (menuconfig: EchoLink Client).

## CardputerZero

The CardputerZero runs Debian (aarch64), so it gets a Linux build instead of
firmware: the same `main/` code on a small ESP-IDF compat layer (`linux/`),
drawn straight to `/dev/fb0`, with PulseAudio for sound, NetworkManager for
Wi-Fi and settings in `~/.config/scheff-echolink`. It ships as an arm64
`.deb` for the launcher (APPLaunch) and is in the CardputerZero app store as
**Scheff EchoLink** (share code `SELK`). Tested on a device: directory login,
an ECHOTEST QSO, transmit and receive.

Keys:

| Key | Does |
| --- | --- |
| Hold **Space** | Talk (in a QSO) |
| Arrows, Enter | Move between controls, press |
| **Esc** | Back |
| Hold **Esc** 3 s | Quit (a ring counts it down on screen) |

- A USB headset (or USB sound card) is used automatically while it's plugged
  in; otherwise the built-in speaker and microphone. The volume slider sets
  the output's system volume.
- The web config listens on port **8573** (not 80/8080, to stay clear of other
  apps): `http://<device-ip>:8573/`.
- Only one copy runs at a time.
- Started from a desktop session it opens a window instead of drawing on the
  LCD (`SCHEFF_DISPLAY=window|lcd` overrides the choice), and the package adds
  it to the desktop's menu. In a window it is a desktop app: the window
  resizes (the layout reflows and fills it) and remembers its size and
  position (`window.conf` in `~/.local/share/scheff-echolink`). The mouse
  clicks, scrolls with the wheel and highlights what it is over. A regular
  keyboard types as usual: hold Space to talk, Esc goes back, Tab/arrows
  move, Ctrl/Cmd+V pastes, F11 toggles fullscreen and Ctrl/Cmd+Q (or closing
  the window) quits. The header leaves Wi-Fi and battery to the desktop.

Build (Docker; Apple Silicon and arm64 Linux run it natively, x86 needs QEMU):

```bash
scripts/build-cardputer-zero.sh          # linux/build/cp0/scheff-echolink
scripts/build-cardputer-zero.sh --deb    # dist/scheff-echolink-cardputer-zero-vX.Y.Z_arm64.deb
sudo apt install ./scheff-echolink-cardputer-zero-vX.Y.Z_arm64.deb   # on the device
```

Releases attach the `.deb`. To publish it to the app store, run
`czdev publish --deb <path to .deb>` from `linux/packaging` (its
`app-builder.json` holds the store listing, icon and screenshots).

## Build

```bash
git clone --recursive <this repo>    # or: git submodule update --init --recursive
. ~/esp/esp-idf/export.sh             # ESP-IDF v5.5.4+
idf.py set-target esp32p4
idf.py menuconfig                     # optional: EchoLink Client -> defaults
idf.py build flash monitor
```

Or build with PlatformIO, the way camillia-mt does. PlatformIO downloads and
manages ESP-IDF itself, so you don't need a separate install:

```bash
scripts/build-upload-monitor.sh                 # build + flash + monitor
scripts/build-upload-monitor.sh --tab5          # select M5Stack Tab5
scripts/build-upload-monitor.sh --tdeck-plus    # select T-Deck Plus
scripts/build-upload-monitor.sh --wio-tracker-l2  # select Wio Tracker L2
scripts/build-upload-monitor.sh --cardputer-adv   # select M5Stack Cardputer-Adv
scripts/build-upload-monitor.sh --waveshare-lr1121  # select Waveshare ESP32-S3-LR1121-OLED-1.54
scripts/build-upload-monitor.sh --tdisplay-p4   # explicitly select T-Display-P4
scripts/build-upload-monitor.sh -Z             # CardputerZero: build the .deb, install on mike@basil
scripts/build-upload-monitor.sh -Z --cz-host=user@host  # ... on another CardputerZero
scripts/build-upload-monitor.sh --port /dev/cu.usbmodem1101
scripts/build-upload-monitor.sh --just-build    # compile only, no board needed
scripts/build-upload-monitor.sh --fullclean     # fullclean first
scripts/build-upload-monitor.sh --erase         # erase flash first (wipes settings)
```

Notes:

- All targets use the script's separate PlatformIO core
  (`~/.platformio-p4`). This stops other projects' `espressif32` versions from
  replacing the pioarduino platform.
- ESP-IDF needs space-free build and framework paths. The script builds in
  `~/.platformio-p4/build/scheff-echolink`; `ECHOLINK_BUILD_DIR` overrides it.
  If the core directory points to a volume with spaces, use a real space-free
  core/package installation, not just a symlink to the framework.
- `sdkconfig.pio.defaults` selects the ECO2 (pre-v3) P4 silicon both P4
  boards carry; `sdkconfig.pio.tab5.defaults` adds the Tab5's board and
  ESP-Hosted pins. `sdkconfig.cardputer-adv.defaults` is the Cardputer-Adv's
  whole configuration: 8 MB flash, the 8 MB partition table and PSRAM off.

### Releases and bmorcelli's Launcher

Cut a release with `scripts/release.sh`. It asks for the version, drafts
`RELEASE_NOTES.md` with Claude (`ANTHROPIC_API_KEY` or the `claude` CLI) from
the changes since the last tag, lets you accept, edit or reject it, commits
and pushes it, and dispatches Actions → **Release**. `--notes-only` just writes
the notes; `--use-committed-notes` publishes them as they stand; `--force`
re-cuts an existing version (the workflow's `recreate` input). The firmware
embeds `RELEASE_NOTES.md` and shows it from the account screen (Release
notes), so the device and the release say the same thing.

The workflow runs the host tests, builds every board with the version
(keeping each board's `firmware.elf` as a 90-day debug-symbols artifact),
commits `VERSION`, signs the over-the-air images, tags `vX.Y.Z` and publishes
three images per ESP32 board (plus the OTA image's signature) with
`RELEASE_NOTES.md` as the notes. It then builds the CardputerZero `.deb` from
the tag and attaches it (see [CardputerZero](#cardputerzero)):

| Asset | Use |
| --- | --- |
| `scheff-echolink-<board>-vX.Y.Z.bin` | Full image for `esptool.py write_flash 0x0`, and the one to install with [bmorcelli's Launcher](https://github.com/bmorcelli/Launcher) |
| `scheff-echolink-<board>-vX.Y.Z-app.bin` | App only (`0x20000`, the `ota_0` slot) |
| `scheff-echolink-<board>-ota.bin` (+ `.sig`) | The same app, fetched by the device for [over-the-air updates](#over-the-air-updates) |

`scripts/package-firmware.py` copies a build's images to `dist/` after
checking the bootloader and partition table offsets, that the bootloader ends
before the partition table, that `otadata` in the full image is blank (so a
USB flash always boots `ota_0`), and that the app is the one at `ota_0` and
fits both app slots.

Launcher lists firmware per board from LauncherHub, which indexes the full
images of these boards (the Waveshare LR1121 board has no Launcher port):

| Board | Launcher category |
| --- | --- |
| `tdisplay-p4` | `t-display-p4` |
| `tab5` | `tab5` |
| `tdeck-plus` | `t-deck` |
| `wio-tracker-l2` | `seeedstudio_wio_tracker_l2` |
| `cardputer-adv` | `cardputer-adv` |

Under Launcher the device runs Launcher's partition table. Launcher adds a
`storage` FAT partition only when it installs the full image (from the SD
card or from LauncherHub), because only the full image carries our partition
table, and makes it 448 KB rather than 4 MB. That holds the server lists, but
not the Cardputer-Adv's station file (about 520 KB): under Launcher the
Cardputer-Adv needs a microSD card for the station list. Installed from the
`-app.bin` there is no `storage`: the server lists then live on the microSD card in
`/sdcard/echolink/`, and without a card they are rebuilt from the directory
after each boot, and edits and favorites aren't kept. Settings stay in NVS,
which Launcher shares. Launcher's own `coredump` partition (64 KB) is smaller
than ours, so a crash under Launcher may leave only the crash report's log,
without the `.elf` core dump. Over-the-air updates are off under Launcher
(its table keeps Launcher itself in one of the app slots); install the full
image without Launcher to get them.

On an aarch64 Linux host, Espressif doesn't ship a ninja binary. Run
`pip install ninja` inside the IDF Python env.

If boot fails with a chip-revision error, your P4 is older than v3.x. Enable
`ESP32P4_SELECTS_REV_LESS_V3` in menuconfig.

## Touch UI

The LVGL 9 UI uses the T-Display-P4's 568x1232 RM69A10/GT9895 display, the
Tab5's 720x1280 LCD, the T-Deck Plus's 320x240 ST7789/GT911 display, the Wio Tracker L2's 320x240
NV3031B/GT911 display, or the Cardputer-Adv's 240x135 ST7789 (keyboard only, no
touch). The smaller targets use compact fonts and controls, and scroll
workflows that do not fit in one viewport.

- **Wi-Fi Setup** appears on first boot, or after an erase when no network is
  saved. You can:
  - tap **Scan for networks** and pick one from the list, or
  - type the network name yourself.

  Enter the password (it's shown, not masked; open networks need none) and
  tap **Join**. A status box shows *Connecting...* then *Connected!*, and a
  second later the next step opens.
- **EchoLink Account** comes next in onboarding. Enter your callsign and
  EchoLink password (masked); name and location are optional.
- **Home** is where the device boots once onboarding is done. Your callsign is
  at the top, with an **Edit** button under it that changes the account.
  Saving logs in to the directory again straight away.
  **Wi-Fi** reopens network setup even while offline; **Back** returns without
  saving changes. A successful join saves the network and restarts the device.
  - **Search** by callsign, description or node number, or pick a letter
    (A-Z, 0-9) to list the known nodes starting with it. **`*`** lists your
    favorites; Home opens on it when you have some. Lists show 20 per page (8 on the Cardputer-Adv).
  - **Tap** a node to connect to it.
  - Tap a node's **gear** (on the right) for a menu: **Edit** it, or
    **Favorite** / **Unfavorite** it. Favorites show in gold.
  - **Create Manual** adds a node by hand. You enter the callsign, node
    number, a description, and optionally a host or IP address to connect to
    directly.
- **PTT:** hold the P4's **BOOT** button, the T-Deck Plus **Space** bar or
  the Wio Tracker L2 **user button** or the Cardputer-Adv **G0** button
  anywhere, or **Space** on the Cardputer-Adv when no text field has focus
  (the Tab5 has no button). In Chat it lights the talk
  button like the on-screen one does.
- **Chat** opens once connected:
  - Incoming and console-initiated calls also open Chat from Home. Active
    settings forms are left open until you finish or return.
  - It shows the station and the info text it sends when you connect.
  - The large button is **green** when you can talk; hold it to transmit.
  - It turns **red** while someone else is talking.
  - **Leave** disconnects and returns to Home.
- **Screensaver (Tab5):** after 2 minutes untouched (once set up), the
  screen shows the Scheff logo bouncing slowly round it, carrying one line of
  status: who is talking, the QSO, or whether you're online. Audio keeps
  playing. After 10 more minutes the screen goes dark; a tap lights it again.
  **Double tap**, or hold a finger on it for 2 s, to get back to where you
  were.

### Web config

You can do the same onboarding from a phone or computer.

- **Unlock the page** with the random four-character access code generated each time the app
  starts. The Account screen's **Web access** button shows the address and code;
  from Home, choose **Edit > Web access**. The code is also printed to the local
  console. All configuration APIs, including backups, require the resulting
  browser session. Restarting invalidates both the code and existing sessions.
  Five incorrect attempts block login for 30 seconds.
- **Until Wi-Fi connects**, the device runs an open setup hotspot (no password)
  named `Scheff-EchoLink-P4-XXXX`, `Scheff-EchoLink-Tab5-XXXX`,
  `Scheff-EchoLink-TDeck-XXXX`, `Scheff-EchoLink-WioL2-XXXX`,
  `Scheff-EchoLink-CPAdv-XXXX` or `Scheff-EchoLink-WSLR-XXXX`. Join it and phones open the setup page by
  themselves; otherwise browse to `http://192.168.4.1`. Because it's open,
  the Wi-Fi and EchoLink passwords you enter there cross the air
  unencrypted.
- **What the page does:** it scans for or accepts a Wi-Fi network, and saves
  the EchoLink account. After the initial Wi-Fi connection succeeds, the
  device saves the network and restarts before continuing account setup.
- **After station Wi-Fi gets an IP address**, the hotspot stays up for another
  minute so the page can show the device's new address, then turns off. The page stays
  available at `http://<device IP>` on your network
  (`http://<device IP>:8573` on CardputerZero).

The page also manages servers:

- **Servers:** search, or pick a letter (`*` for favorites) to list the saved
  servers, followed by every other station online in the directory. ☆/★
  toggles a favorite; favoriting a directory station saves it. You can add, edit or
  delete one; changes go to `echolink-servers.xml`, and the device's list
  updates straight away. **Connect** on a station calls it; while a call is
  up, a bar at the top shows who it's with (and who's talking) and has a
  **Disconnect** button. A call already in progress is never replaced: the
  page says so instead.
- **Backup:**
  - **Download complete backup** saves `scheff-echolink-backup.xml` to your
    computer. It includes every persisted setting, your favorite stations and any
    servers you added by hand.
  - **Import a backup** restores those settings and merges its stations into
    the server list.
    Legacy `echolink-servers.xml` files remain importable and leave settings
    unchanged.
  - **Export to SD card** and **Import from SD card** use
    `scheff-echolink-backup.xml` at the root of a FAT-formatted microSD card.
    Import also reads `echolink-p4-backup.xml`, the name from before the
    rename. Boards without a microSD slot (the Waveshare
    LR1121) don't show these buttons.

  The complete backup includes Wi-Fi and EchoLink passwords in readable form,
  so store it securely. Restoring a backup keeps the current list: its
  stations are marked as favorites (hand-added ones with their saved details)
  and any that are missing are added. A legacy server-list file replaces the
  working list instead; the default list is never touched. Legacy files with
  no `<server>` entries are rejected. Imports validate the complete XML before
  applying changes, and failed SD exports retain the previous backup.

- **Firmware update** (ESP32 boards): the installed and latest versions, and
  buttons to check for and install an update; see
  [Over-the-air updates](#over-the-air-updates).

The page never displays saved passwords, but complete backup exports contain
them. Leaving the EchoLink password blank keeps the saved one. Authorization
does not encrypt HTTP: use a trusted network, and do not forward the web-config
port to the Internet.

### Partition table

```
nvs       0x9000    24K  settings
otadata   0xF000     8K  which app slot boots
ota_0     0x20000  5.9M  application
storage   0x610000   4M  FAT, mounted at /data: server lists
coredump  0xA10000 256K  ESP-IDF core dump from the last crash
ota_1     0xA50000 5.7M  the other app slot, for over-the-air updates
```

NVS, storage and the core dump sit where the older single-app layout had
them, so moving to this layout keeps the settings and the server lists.

The Cardputer-Adv has 8 MB of flash and uses `partitions_8mb.csv`:

```
nvs       0x9000    24K  settings
otadata   0xF000     8K  which app slot boots
ota_0     0x20000    3M  application
ota_1     0x320000   3M  the other app slot, for over-the-air updates
storage   0x620000 1.7M  FAT, mounted at /data: server lists
coredump  0x7D0000 192K  ESP-IDF core dump from the last crash
```

### Over-the-air updates

ESP32 boards only. The account screen (Home > **Edit**, below Release notes)
and the web config's **Firmware update** section show the installed version
and check this repository's GitHub releases (20 s after Wi-Fi comes up, then
daily, or on demand). Installing is always a tap or a click: the device
downloads `scheff-echolink-<board>-ota.bin` from the latest release straight
from GitHub over HTTPS into the spare app slot, checks its ECDSA P-256
signature (`.sig`) against the public key built in
(`main/ota_signing_pubkey.h`) and only then boots it. An image that doesn't
stay up for 30 s is rolled back by the bootloader (app rollback is on).
Settings and server lists are kept. The CardputerZero updates from its app
store instead.

A device still on the old single-app layout (or running under Launcher) says
so and needs one USB flash of a full release image first; after that, updates
arrive over the air.

The signing key is `ota_signing_key.pem` at the repository root (git-ignored;
back it up). The **Release** workflow reads it from the `OTA_SIGNING_KEY`
secret of the `release` environment, signs each `-ota.bin`, checks the
signature against the committed public key, and refuses to release without
it. Changing keys means regenerating `main/ota_signing_pubkey.h`
(`openssl ec -in ota_signing_key.pem -pubout`), and devices on the old key
need one USB flash.

### Server lists

Known nodes (conferences, links and repeaters) are stored as XML on a 4 MB
FAT partition in internal flash, mounted at `/data` (on the microSD card under
Launcher; see [Releases](#releases-and-bmorcellis-launcher)):

| File | Purpose |
| --- | --- |
| `echolink-default-servers.xml` | Snapshot taken from the first EchoLink directory download. It's written once and never edited, and serves as the backup. |
| `echolink-servers.xml` | Working copy, created from the default. Home reads it; manual entries and edits are saved to it. |

Each node is an element like
`<server call="*ECHOTEST*" node="9999" type="conference" desc="..." ip="..." host=""/>`.
`ip` is the address last seen in the directory. EchoLink addresses change, so
connecting still looks the station up in the live directory, unless the entry
has a fixed `host`.

### Crash reports

ESP32 builds only. Every log line is also kept in a RAM ring buffer that
survives a panic or watchdog reset. After a crash, watchdog or brownout reset
the device says so on screen, and the next boot writes to the microSD card's
`crash/` folder:

- `NNNN-crash.txt`: reset reason, firmware and ELF SHA256, panic reason,
  crashed task and backtrace/registers, and the log leading up to the reset
- `NNNN-core.elf`: the raw core dump from the 256 KB `coredump` partition,
  decoded against the matching build's `firmware.elf` with
  `esp-coredump info_corefile -c NNNN-core.elf firmware.elf`

The web config's **Crash reports** section lists, downloads and deletes them.
With no card in, the core dump stays in flash until the `crash` console
command or the next boot with a card saves it. `crash test` crashes on purpose.

## Serial console

Everything above can also be set from the serial console:

```
echolink> wifi MySSID MyPassword
echolink> set callsign N0CALL
echolink> set password ********
echolink> set name Mike
echolink> set location Anytown, ST
echolink> login
echolink> status
```

Your callsign must already be
[validated by EchoLink](https://secure.echolink.org/validation/). The
directory only sends the station list to a station that is logged in from
that IP.

## Use

```
echolink> list ECHOTEST            # search the directory
echolink> connect *ECHOTEST*       # or: c 9999, or: c 1.2.3.4
  (hold BOOT on T-Display-P4, Space on T-Deck Plus, the user button on
   Wio Tracker L2 or the on-screen button on Tab5 to talk; ECHOTEST plays
   it back)
echolink> chat hello               # text chat
echolink> dc                       # disconnect
echolink> set volume 60
echolink> set mic_gain 30          # dB of PGA gain
echolink> loopback on              # local mic -> speaker test
```

### Network / NAT

EchoLink needs UDP **5198–5199** to reach the device. Outgoing calls usually
work through a typical home NAT, because the device sends from those same
ports. Incoming calls, and some routers that rewrite source ports, need UDP
5198–5199 forwarded to the board. TCP 5200 outbound is needed for the
directory.

Incoming connections are only accepted when:

- the device is idle,
- `accept_incoming` is on, and
- the caller's IP is in the downloaded directory list. The official client
  applies the same rule.

## Layout

```
main/
  app_main.c       startup sequence
  board.c/.h       I2C buses, XL9535 expander, power rails
  audio.c/.h       ES8311 via esp_codec_dev, playback jitter buffer, mic task
  net_wifi.c/.h    ESP-Hosted bring-up, STA connect, SNTP
  el_directory.*   directory login + station list (TCP 5200)
  el_qso.*         QSO state machine, RTCP, GSM audio, chat (UDP 5198/5199)
  ptt.c/.h         Board button/keyboard hold-to-talk
  console_cmds.*   serial REPL
  settings.*       NVS-backed configuration
  display.*        RM69A10 MIPI-DSI panel + GT9895 touch, LVGL port
  lv_mem_psram.c   LVGL allocations in PSRAM
  server_list.*    known-node XML lists on the /data FAT partition
  xml.*            validated EchoLink XML parsing via Expat
  file_store.*     recoverable file replacement and complete text reads
  ui*.c            LVGL screens: Wi-Fi setup, account, Home, Chat, the Tab5's screensaver
  saver_logo.c     the screensaver's logo, made from linux/packaging/icon.svg
                   by scripts/make_saver_logo.py
  onboard.*        onboarding state shared by the screen and the web config
  web_config.c     setup hotspot and HTTP API; page in web/index.html
  ota.c/.h         signed over-the-air updates from GitHub releases
                   (ota_logic.c: tag parsing; ota_signing_pubkey.h: the key)
  sdcard.*         microSD (SDMMC slot 0, 4-bit) at /sdcard
  *_tdeck.c        T-Deck Plus board, display, audio, keyboard PTT and SD
  *_wio_l2.c       Wio Tracker L2 board, display, audio and SD
  *_cardputer_adv.c  Cardputer-Adv board, display, audio and TCA8418 keyboard
  *_waveshare_lr1121.c  Waveshare LR1121 board (fuel gauge, motor), audio and OLED
  ui_oled.c        the Waveshare LR1121's button-and-OLED UI (timing rules
                   in oled_logic.c); qso_target.c picks what a favorite dials
                   (its microSD shares sdcard_tdeck.c)
  mem_caps.h       large allocations in PSRAM, or internal RAM without it
  *_tab5.c         Tab5 board, display and audio (panel_tab5_init.h: panel init lists)
  usb_audio.*      USB headset (UAC host) on the Tab5's USB-A port
linux/             CardputerZero build: compat/ (ESP-IDF shims), src/ (fb, keys,
                   Pulse audio, Wi-Fi), packaging/ (.deb, app store listing)
components/gsm     libgsm 1.0.22 (TU Berlin), unmodified, see COPYRIGHT
third_party/esp_hosted  LilyGO ESP-Hosted fork (submodule)
```

## Verification

Run the checked-in host regressions with:

```bash
python3 -m unittest discover -s tests -v
```

They require Python 3, Node.js, a native C compiler with AddressSanitizer/UBSan,
and Expat headers/library. They compile production logic with hardware, RTOS
and LVGL test doubles and exercise the browser's login and backup handlers;
no board, external network service or real flasher is used.

The CardputerZero build script additionally runs CTest regressions against its
real LVGL library: Back navigation, keyboard loss, PTT release, three-second
Escape hold, and volume persistence. Those cases are skipped by the standalone
Python command; the socket restart regression requires Linux.

The protocol code follows SvxLink's `echolib`. The following were checked on
the host:

- **RTCP:** the SDES and BYE builders produce byte-identical output to
  SvxLink's `rtp_make_sdes` / `rtp_make_bye`.
- **GSM:** the vendored codec, built with the firmware's flags, round-trips a
  440 Hz tone using 33-byte frames.
- **Directory list:** the parser was tested against a real reply from
  `servers.echolink.org` (the "NOT LOGGED IN" message set) plus sample station
  entries.

Not verified yet: anything on hardware. That includes codec levels, I2S at
8 kHz, ESP-Hosted bring-up, and a real QSO.

## Next steps

- Ethernet (IP101) as an alternative to Wi-Fi
- Receive jitter handling that uses RTP sequence numbers (reorder/loss concealment)
- Optional VOX, courtesy tone, AGC on the mic path
- Speex codec support (SvxLink's PRIV "SPEEX" extension) for SvxLink peers
