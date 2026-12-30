#pragma once

// Board support for the LilyGO T-Display-P4, M5Stack Tab5, LilyGO T-Deck Plus,
// Seeed Wio Tracker L2, M5Stack Cardputer-Adv, Waveshare
// ESP32-S3-LR1121-OLED-1.54 and M5Stack CardputerZero (Linux) targets. CONFIG_EL_BOARD_* selects the board.

#include <stdbool.h>
#include <stdint.h>
#include "sdkconfig.h"
#include "esp_err.h"
#if !CONFIG_EL_LINUX
#include "driver/i2c_master.h"
#endif
#if CONFIG_IDF_TARGET_ESP32S3
#include "driver/spi_master.h"
#endif

#if CONFIG_EL_BOARD_CARDPUTER_ZERO
// M5Stack CardputerZero: a Raspberry Pi CM0 running Debian. The hardware is
// the OS's (framebuffer, evdev keyboard, PulseAudio, NetworkManager); see
// linux/src/.
#define BOARD_NAME           "M5Stack CardputerZero"
#define BOARD_HOSTNAME       "scheff-echolink-cp0"
#define BOARD_AP_SSID_PREFIX "Scheff-EchoLink-CP0"
#define BOARD_PTT_HINT       "the Space bar"
#elif CONFIG_EL_BOARD_TDISPLAY_P4
#define BOARD_NAME           "LilyGO T-Display-P4"
#define BOARD_HOSTNAME       "scheff-echolink-p4"
#define BOARD_AP_SSID_PREFIX "Scheff-EchoLink-P4"
#define BOARD_PTT_HINT       "the BOOT button"

// I2C bus 1: XL9535 I/O expander, touch, RTC, fuel gauge.
#define BOARD_I2C1_SDA 7
#define BOARD_I2C1_SCL 8
// I2C bus 2: ES8311 codec, IMU, haptics.
#define BOARD_I2C2_SDA 20
#define BOARD_I2C2_SCL 21

// ES8311 I2S (port 0)
#define BOARD_I2S_MCLK 13
#define BOARD_I2S_BCLK 12
#define BOARD_I2S_WS   9
#define BOARD_I2S_DOUT 10  // P4 -> codec DAC
#define BOARD_I2S_DIN  11  // codec ADC -> P4
#define BOARD_ES8311_ADDR 0x18

// BOOT button, active low. Shared with the Ethernet RMII TXD1, so don't use
// it as PTT if Ethernet is ever enabled.
#define BOARD_BOOT_BUTTON 35
#elif CONFIG_EL_BOARD_TAB5
// M5Stack Tab5. Pins follow M5Stack's Tab5 BSP, M5Unified, scheff-zello and
// monster-cyberspace.
#define BOARD_NAME           "M5Stack Tab5"
#define BOARD_HOSTNAME       "scheff-echolink-tab5"
#define BOARD_AP_SSID_PREFIX "Scheff-EchoLink-Tab5"
#define BOARD_PTT_HINT       "the on-screen Talk button"

// One I2C bus: PI4IOE5V6408 expanders (0x43, 0x44), INA226 battery monitor
// (0x41), ES8388 DAC (0x10), ES7210 mic ADC (0x40), and the panel's touch
// controller (0x55, or a GT911 at 0x14/0x5D beside the ILI9881C panel).
#define BOARD_I2C_SDA 31
#define BOARD_I2C_SCL 32

// Touch interrupt, pulled up while the touch controller comes out of reset.
#define BOARD_TOUCH_INT 23

// LCD backlight, PWM.
#define BOARD_LCD_BL 22

// ES8388 DAC (into the NS4150B speaker amp) and ES7210 mic ADC share I2S0.
#define BOARD_I2S_MCLK 30
#define BOARD_I2S_BCLK 27
#define BOARD_I2S_WS   29
#define BOARD_I2S_DOUT 26  // P4 -> ES8388
#define BOARD_I2S_DIN  28  // ES7210 -> P4
#define BOARD_ES8388_ADDR 0x10
#define BOARD_ES7210_ADDR 0x40

// microSD on SDMMC slot 0, 4-bit (IO MUX pins CLK 43, CMD 44, D0-D3 39-42),
// as on the T-Display-P4. There is no talk button: BOARD_BOOT_BUTTON stays
// undefined and talking is on the screen (or a USB headset's mic).
#elif CONFIG_EL_BOARD_TDECK_PLUS
// LilyGO T-Deck Plus. The Plus uses the original T-Deck peripheral map.
#define BOARD_NAME           "LilyGO T-Deck Plus"
#define BOARD_HOSTNAME       "scheff-echolink-tdeck"
#define BOARD_AP_SSID_PREFIX "Scheff-EchoLink-TDeck"
#define BOARD_PTT_HINT       "the Space bar"

#define BOARD_POWER_ON       10
#define BOARD_I2C_SDA        18
#define BOARD_I2C_SCL         8
#define BOARD_BAT_ADC         4
#define BOARD_TOUCH_INT      16
#define BOARD_KEYBOARD_INT   46
#define BOARD_SDCARD_CS      39
#define BOARD_TFT_CS         12
#define BOARD_RADIO_CS        9
#define BOARD_TFT_DC         11
#define BOARD_TFT_BACKLIGHT  42
#define BOARD_SPI_MOSI       41
#define BOARD_SPI_MISO       38
#define BOARD_SPI_SCLK       40
#define BOARD_SPEAKER_WS      5
#define BOARD_SPEAKER_BCLK    7
#define BOARD_SPEAKER_DOUT    6
#define BOARD_MIC_MCLK       48
#define BOARD_MIC_WS         21
#define BOARD_MIC_BCLK       47
#define BOARD_MIC_DIN        14
#define BOARD_BOOT_BUTTON     0
#define BOARD_SPI_HOST SPI2_HOST
#define BOARD_SD_SPI_HOST BOARD_SPI_HOST
#elif CONFIG_EL_BOARD_WIO_TRACKER_L2
// Seeed Wio Tracker L2. Pins follow Seeed's Meshtastic variant
// (variants/esp32s3/seeed_wio_tracker_L2).
#define BOARD_NAME           "Seeed Wio Tracker L2"
#define BOARD_HOSTNAME       "scheff-echolink-wio-l2"
#define BOARD_AP_SSID_PREFIX "Scheff-EchoLink-WioL2"
#define BOARD_PTT_HINT       "the user button"

// One I2C bus: PCA9555 expander, GT911 touch, LP5814 backlight, ADS1115
// battery ADC, ES8311 DAC and ES7243E microphone ADC. Seeed runs it at
// 100 kHz.
#define BOARD_I2C_SDA        47
#define BOARD_I2C_SCL        48
#define BOARD_I2C_HZ         100000
#define BOARD_EXPANDER_ADDR  0x21
#define BOARD_BACKLIGHT_ADDR 0x2c
#define BOARD_BAT_ADC_ADDR   0x48
#define BOARD_ES8311_ADDR    0x18
#define BOARD_ES7243E_ADDR   0x14

// NV3031B LCD over QSPI. Its reset is on the expander.
#define BOARD_LCD_SPI_HOST   SPI3_HOST
#define BOARD_LCD_SCLK       42
#define BOARD_LCD_IO0        41
#define BOARD_LCD_IO1        40
#define BOARD_LCD_IO2        39
#define BOARD_LCD_IO3        38
#define BOARD_LCD_CS         46

// One I2S bus: ES8311 DAC on DOUT, ES7243E ADC on DIN.
#define BOARD_I2S_MCLK       10
#define BOARD_I2S_BCLK       11
#define BOARD_I2S_WS         12
#define BOARD_I2S_DOUT       16
#define BOARD_I2S_DIN        15

// microSD, 1-bit SDMMC through the GPIO matrix.
#define BOARD_SD_CLK          2
#define BOARD_SD_CMD          3
#define BOARD_SD_D0           1

// SX1262 LoRa chip select, held high so the radio stays off its bus.
#define BOARD_RADIO_CS       21

// User button, active low.
#define BOARD_BOOT_BUTTON     0
#elif CONFIG_EL_BOARD_CARDPUTER_ADV
// M5Stack Cardputer-Adv (ESP32-S3FN8: 8 MB flash, no PSRAM). Pins follow
// M5Stack's Cardputer-Adv docs and scheff-zello.
#define BOARD_NAME           "M5Stack Cardputer-Adv"
#define BOARD_HOSTNAME       "scheff-echolink-cpadv"
#define BOARD_AP_SSID_PREFIX "Scheff-EchoLink-CPAdv"
#define BOARD_PTT_HINT       "the Space bar"

// One I2C bus: the TCA8418 keyboard (0x34) and the ES8311 codec (0x18).
#define BOARD_I2C_SDA         8
#define BOARD_I2C_SCL         9

// ST7789V2 240x135 LCD on SPI2, which it has to itself. The visible window
// starts at column 40, row 53 of the controller's RAM once turned landscape.
#define BOARD_LCD_SPI_HOST   SPI2_HOST
#define BOARD_LCD_SCLK       36
#define BOARD_LCD_MOSI       35
#define BOARD_LCD_CS         37
#define BOARD_LCD_DC         34
#define BOARD_LCD_RST        33
#define BOARD_LCD_BL         38  // PWM
#define BOARD_LCD_X_GAP      40
#define BOARD_LCD_Y_GAP      53

// microSD on SPI3, shared with the expansion port: an M5Stack LoRa cap's
// radio has its chip select on GPIO5, held high so it stays off the bus.
#define BOARD_SD_SPI_HOST    SPI3_HOST
#define BOARD_SD_SCLK        40
#define BOARD_SD_MOSI        14
#define BOARD_SD_MISO        39
#define BOARD_SDCARD_CS      12
#define BOARD_RADIO_CS        5

// Keyboard: a TCA8418 scanning the 4x14 matrix; its interrupt line is low
// while key events wait.
#define BOARD_KB_ADDR      0x34
#define BOARD_KB_INT         11

// ES8311 codec on I2S0, speaker and analog microphone. No MCLK line.
#define BOARD_I2S_BCLK       41
#define BOARD_I2S_WS         43
#define BOARD_I2S_DOUT       42  // S3 -> ES8311
#define BOARD_I2S_DIN        46  // ES8311 -> S3
#define BOARD_ES8311_ADDR  0x18

// Battery: VBAT through a 2:1 divider (ADC1 channel 9).
#define BOARD_BAT_ADC        10

// The G0 button on the top edge, active low: hold to talk.
#define BOARD_BOOT_BUTTON     0
#elif CONFIG_EL_BOARD_WAVESHARE_LR1121
// Waveshare ESP32-S3-LR1121-OLED-1.54. Pins follow Waveshare's hardware docs,
// schematic and factory demo, and scheff-zello. The LR1121 radio and the RTC
// are unused.
#define BOARD_NAME           "Waveshare ESP32-S3-LR1121-OLED-1.54"
#define BOARD_HOSTNAME       "scheff-echolink-wslr"
#define BOARD_AP_SSID_PREFIX "Scheff-EchoLink-WSLR"
#define BOARD_PTT_HINT       "the PTT button"

// One I2C bus: SSD1309 OLED (0x3C), ES8311 DAC (0x18), ES7210 mic ADC (0x40),
// PCF85063A RTC (0x51), BQ27220 fuel gauge (0x55).
#define BOARD_I2C_SDA        13
#define BOARD_I2C_SCL        14
#define BOARD_OLED_ADDR    0x3C
#define BOARD_BQ27220_ADDR 0x55

// Audio on I2S0: ES8311 DAC into the NS4150B amplifier, and the ES7210 ADC
// from the two microphones (MIC1, MIC2; MIC3 is the speaker looped back and
// must never be recorded), sharing the clocks.
#define BOARD_I2S_MCLK       17
#define BOARD_I2S_BCLK       18
#define BOARD_I2S_WS         21
#define BOARD_I2S_DOUT       16  // S3 -> ES8311
#define BOARD_I2S_DIN        15  // ES7210 -> S3
#define BOARD_ES8311_ADDR  0x18
#define BOARD_ES7210_ADDR  0x40
#define BOARD_PA_EN           8  // NS4150B enable, high = on

// Vibration motor through a MOSFET, high = on.
#define BOARD_VIBRATE         9

// microSD, 1-bit SDMMC through the GPIO matrix (sdcard_wio_l2.c).
#define BOARD_SD_CLK         12
#define BOARD_SD_CMD         10
#define BOARD_SD_D0          11

// LR1121 chip select, held high so the radio stays quiet.
#define BOARD_LORA_CS        42

// Buttons. BOOT (also the strap), MENU and PTT are active low on internal
// pull-ups. PWR has an external pull-up and an undocumented polarity
// (ui_oled.c learns it); held 3 s it is the hardware power switch.
#define BOARD_BOOT_BUTTON     0
#define BOARD_MENU_BUTTON     5
#define BOARD_PTT_BUTTON      6
#define BOARD_PWR_BUTTON      4

// A short buzz: level is a settings_vibrate_t (off, light, medium, strong).
// Returns at once; a timer ends the pulse. OFF does nothing.
esp_err_t board_vibrate(uint8_t level);

// True while the fuel gauge reports current flowing into the battery.
bool board_charging(void);
#else
#error "No supported board selected (EL_BOARD in menuconfig)"
#endif

esp_err_t board_init(void);

// Speaker power: on the T-Display-P4 the shared OUT_5V audio domain (NS4150B
// speaker amp and the ES8311 analog supply), on the Tab5 the NS4150B amp.
esp_err_t board_audio_power(bool on);

// ESP32-C6 coprocessor: the EN line (active high) on the T-Display-P4, its
// power switch on the Tab5.
esp_err_t board_c6_enable(bool on);

// microSD card supply (XL9535 IO15, active low). A no-op on the Tab5, whose
// slot is always powered.
esp_err_t board_sd_power(bool on);

// 5 V to the Tab5's USB-A host port.
esp_err_t board_usb_host_power(bool on);

// RM69A10 AMOLED and GT9895 touch reset lines (XL9535). false holds the part
// in reset, true releases it.
esp_err_t board_screen_reset_release(bool released);
esp_err_t board_touch_reset_release(bool released);

// Reads the state of charge (0-100%): the BQ27220 gauge on the T-Display-P4
// and the Waveshare LR1121, an estimate from the pack voltage on the Tab5.
esp_err_t board_battery_percent(uint8_t *percent);

#if !CONFIG_EL_LINUX
// I2C bus 1 (expander, touch) and bus 2 (codec). The Tab5 returns its one
// shared bus for both.
i2c_master_bus_handle_t board_main_i2c_bus(void);
i2c_master_bus_handle_t board_codec_i2c_bus(void);
#endif
