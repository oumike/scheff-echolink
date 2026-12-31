#include "display.h"

#include "esp_check.h"
#include "esp_lcd_io_i2c.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_oled_ssd1309.h"
#include "board.h"

static const char *TAG = "display";

// SSD1309 on the shared I2C bus through Waveshare's panel driver, as its own
// examples for this board set it up. One bit per pixel: LVGL renders I1 into
// one full-screen buffer and esp_lvgl_port turns it into the panel's pages.
#define OLED_I2C_HZ        400000
#define BRIGHTNESS_DEFAULT 180

static esp_lcd_panel_io_handle_t s_io;
static esp_lcd_panel_handle_t s_panel;
static bool s_panel_on;
static bool s_backlight = true;
static uint8_t s_level = BRIGHTNESS_DEFAULT;

static void apply(void)
{
    bool on = s_backlight && s_level;
    if (on) esp_lcd_panel_io_tx_param(s_io, 0x81, &s_level, 1);  // contrast
    if (on != s_panel_on) esp_lcd_panel_disp_on_off(s_panel, on);
    s_panel_on = on;
}

void display_set_brightness(uint8_t level)
{
    s_level = level;
    if (s_io) apply();
}

void display_backlight(bool on)
{
    s_backlight = on;
    if (s_io) apply();
}

static esp_err_t panel_init(void)
{
    esp_lcd_panel_io_i2c_config_t io_cfg = {
        .dev_addr = BOARD_OLED_ADDR,
        .scl_speed_hz = OLED_I2C_HZ,
        .control_phase_bytes = 1,
        .dc_bit_offset = 6,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(board_main_i2c_bus(), &io_cfg, &s_io), TAG, "panel IO");

    esp_lcd_panel_ssd1309_config_t vendor = {.height = DISPLAY_V_RES};
    esp_lcd_panel_dev_config_t dev_cfg = {
        .reset_gpio_num = -1,  // pulled up in hardware
        .bits_per_pixel = 1,
        .vendor_config = &vendor,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ssd1309(s_io, &dev_cfg, &s_panel), TAG, "SSD1309");
    return esp_lcd_panel_init(s_panel);
}

esp_err_t display_init(void)
{
    ESP_RETURN_ON_ERROR(panel_init(), TAG, "panel");

    lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    port_cfg.task_stack = 6144;
    ESP_RETURN_ON_ERROR(lvgl_port_init(&port_cfg), TAG, "LVGL port");
    const lvgl_port_display_cfg_t display_cfg = {
        .io_handle = s_io,
        .panel_handle = s_panel,
        .buffer_size = DISPLAY_H_RES * DISPLAY_V_RES,
        .double_buffer = false,
        .hres = DISPLAY_H_RES,
        .vres = DISPLAY_V_RES,
        .monochrome = true,
        .color_format = LV_COLOR_FORMAT_I1,
        // esp_lvgl_port applies this mirror when it adds the display, replacing
        // the driver's init remap; both set turns the image right way up on
        // this board's mounting.
        .rotation = {.mirror_x = true, .mirror_y = true},
        .flags = {.buff_spiram = true},
    };
    lv_display_t *display = lvgl_port_add_disp(&display_cfg);
    ESP_RETURN_ON_FALSE(display, ESP_FAIL, TAG, "LVGL display");

    apply();
    ESP_LOGI(TAG, "%dx%d OLED ready", DISPLAY_H_RES, DISPLAY_V_RES);
    return ESP_OK;
}

bool display_lock(void)
{
    return lvgl_port_lock(0);
}

void display_unlock(void)
{
    lvgl_port_unlock();
}
