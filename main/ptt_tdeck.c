#include "ptt.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "board.h"
#include "el_qso.h"
#include "ui.h"

static const char *TAG = "ptt";

// The T-Deck keyboard's ESP32-C3 (LilyGO's Keyboard_ESP32C3 firmware). Raw
// mode reports the whole matrix, one byte per column with a bit per row, so
// Space can be held to talk; the characters are decoded here from LilyGO's
// own tables.
#define KEYBOARD_ADDR            0x55
#define KEYBOARD_BRIGHTNESS_CMD  0x01
#define KEYBOARD_RAW_MODE_CMD    0x03
#define KEYBOARD_COLUMNS         5
#define KEYBOARD_ROWS            7
#define READ_PERIOD_MS           10
#define STABLE_READS             3
#define RELEASE_AFTER_MISSES     30

#define KEY(col, row) ((col) * KEYBOARD_ROWS + (row))
#define KEY_SPACE     KEY(0, 5)
#define KEY_SYM       KEY(0, 2)
#define KEY_SHIFT_L   KEY(1, 6)
#define KEY_SHIFT_R   KEY(2, 3)
#define KEY_ENTER     KEY(3, 3)
#define KEY_BACKSPACE KEY(4, 3)

static const char s_base[KEYBOARD_COLUMNS][KEYBOARD_ROWS] = {
    {'q', 'w', 0, 'a', 0, ' ', 0},
    {'e', 's', 'd', 'p', 'x', 'z', 0},
    {'r', 'g', 't', 0, 'v', 'c', 'f'},
    {'u', 'h', 'y', 0, 'b', 'n', 'j'},
    {'o', 'l', 'i', 0, '$', 'm', 'k'},
};

static const char s_symbol[KEYBOARD_COLUMNS][KEYBOARD_ROWS] = {
    {'#', '1', 0, '*', 0, 0, '0'},
    {'2', '4', '5', '@', '8', '7', 0},
    {'3', '/', '(', 0, '?', '9', '6'},
    {'_', ':', ')', 0, '!', ',', ';'},
    {'+', '"', '-', 0, 0, '.', '\''},
};

static bool down(const uint8_t *m, int key)
{
    return m[key / KEYBOARD_ROWS] & (1U << (key % KEYBOARD_ROWS));
}

static char key_char(const uint8_t *m, int col, int row)
{
    int key = KEY(col, row);
    if (key == KEY_ENTER) return '\n';
    if (key == KEY_BACKSPACE) return '\b';
    char c = down(m, KEY_SYM) ? s_symbol[col][row] : s_base[col][row];
    if (c >= 'a' && c <= 'z' && (down(m, KEY_SHIFT_L) || down(m, KEY_SHIFT_R))) c -= 'a' - 'A';
    return c;
}

static void ptt_task(void *arg)
{
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = KEYBOARD_ADDR,
        .scl_speed_hz = 100000,
    };
    i2c_master_dev_handle_t keyboard;
    if (i2c_master_bus_add_device(board_main_i2c_bus(), &cfg, &keyboard) != ESP_OK) {
        ESP_LOGE(TAG, "could not add T-Deck keyboard");
        vTaskDelete(NULL);
    }

    bool raw_mode = false;
    bool talking = false;  // Space is held and started talking
    uint8_t keys[KEYBOARD_COLUMNS] = {0}, last[KEYBOARD_COLUMNS] = {0};
    int stable = 0;
    int missed = 0;
    for (;;) {
        if (!raw_mode) {
            const uint8_t brightness[] = {KEYBOARD_BRIGHTNESS_CMD, 127};
            i2c_master_transmit(keyboard, brightness, sizeof(brightness), 100);
            const uint8_t command = KEYBOARD_RAW_MODE_CMD;
            raw_mode = i2c_master_transmit(keyboard, &command, 1, 100) == ESP_OK;
            if (!raw_mode) {
                vTaskDelay(pdMS_TO_TICKS(250));
                continue;
            }
            ui_hw_keyboard_present();
            ESP_LOGI(TAG, "keyboard ready: Space bar hold-to-talk");
        }

        uint8_t matrix[KEYBOARD_COLUMNS];
        if (i2c_master_receive(keyboard, matrix, sizeof(matrix), 100) != ESP_OK) {
            if (++missed >= RELEASE_AFTER_MISSES && talking) {
                talking = false;
                el_qso_set_ptt(false);
            }
            vTaskDelay(pdMS_TO_TICKS(READ_PERIOD_MS));
            continue;
        }
        missed = 0;

        // Debounce the whole matrix: act once it has read the same a few times.
        if (memcmp(matrix, last, sizeof(matrix)) != 0) {
            memcpy(last, matrix, sizeof(matrix));
            stable = 0;
        } else if (++stable == STABLE_READS && memcmp(matrix, keys, sizeof(matrix)) != 0) {
            for (int col = 0; col < KEYBOARD_COLUMNS; col++) {
                uint8_t pressed = matrix[col] & ~keys[col];
                for (int row = 0; row < KEYBOARD_ROWS; row++) {
                    if (!(pressed & (1U << row))) continue;
                    // Space talks unless a text field is taking the typing.
                    if (KEY(col, row) == KEY_SPACE && !ui_text_field_focused()) {
                        talking = true;
                        el_qso_set_ptt(true);
                        continue;
                    }
                    char c = key_char(matrix, col, row);
                    if (c) ui_text_field_key(c);
                }
            }
            if (talking && !down(matrix, KEY_SPACE)) {
                talking = false;
                el_qso_set_ptt(false);
            }
            memcpy(keys, matrix, sizeof(matrix));
        }
        vTaskDelay(pdMS_TO_TICKS(READ_PERIOD_MS));
    }
}

void ptt_button_start(void)
{
    xTaskCreate(ptt_task, "ptt_keyboard", 4096, NULL, 10, NULL);
}
