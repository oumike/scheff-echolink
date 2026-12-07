// The M5Stack Cardputer-Adv's keyboard (a TCA8418 scanning the Cardputer's
// 4x14 matrix) as an LVGL keypad, driving the UI the way the CardputerZero's
// keyboard does (linux/src/keys_cp0.c, whose focus handling this follows).
// Register setup and the key map are scheff-zello's main/adv_keys.c, which
// took them from M5Cardputer 1.1.x.
//
// Before each key the focus group is rebuilt, if the screen changed, from the
// focusable widgets of the top-most full-screen layer (a modal or form on
// lv_layer_top(), else the active screen). Then:
//   fn+; fn+.           up/down: move the focus (pick in an open dropdown);
//                       plain ; and . too unless typing
//   fn+, fn+/           left/right: move a text cursor or a slider, else the
//                       focus; plain , and / too unless typing
//   Tab, shift+Tab      next/previous
//   Enter               press the focused button, or leave a text field for
//                       the next one
//   ` (Esc), Backspace  back: Cancel/Back/OK on the top layer, or close an
//                       open dropdown (Backspace edits in a text field)
//   fn+Backspace        delete in a text field
//   fn+= fn+-           volume up/down
//   letters, digits     type, into the first text field if none has focus;
//                       shift gives the printed upper characters, shift+` is
//                       ~ and fn+` is `
//   Space               hold to talk, unless typing
// LVGL repeats held keys itself.

#include "keys_cardputer_adv.h"

#include <string.h>
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "audio.h"
#include "board.h"
#include "el_qso.h"
#include "settings.h"
#include "ui.h"
#include "src/themes/lv_theme_private.h"

static const char *TAG = "keys";

#define REG_CFG        0x01
#define REG_INT_STAT   0x02
#define REG_KEY_LCK_EC 0x03
#define REG_KEY_EVENT  0x04
#define CFG_KE_IEN     0x01

#define MAX_FOCUSABLE  128
#define KEY_NUMS       128  // TCA8418 key numbers are 7 bits
#define VOLUME_STEP    10

enum { K_BACKSPACE = 1, K_TAB, K_FN, K_SHIFT, K_ENTER, K_CTRL, K_OPT, K_ALT };

// Normal and shifted, by layout row and column (M5Cardputer's _key_value_map).
static const char s_map[4][14][2] = {
    {{'`', '~'}, {'1', '!'}, {'2', '@'}, {'3', '#'}, {'4', '$'}, {'5', '%'}, {'6', '^'},
     {'7', '&'}, {'8', '*'}, {'9', '('}, {'0', ')'}, {'-', '_'}, {'=', '+'}, {K_BACKSPACE, K_BACKSPACE}},
    {{K_TAB, K_TAB}, {'q', 'Q'}, {'w', 'W'}, {'e', 'E'}, {'r', 'R'}, {'t', 'T'}, {'y', 'Y'},
     {'u', 'U'}, {'i', 'I'}, {'o', 'O'}, {'p', 'P'}, {'[', '{'}, {']', '}'}, {'\\', '|'}},
    {{K_FN, K_FN}, {K_SHIFT, K_SHIFT}, {'a', 'A'}, {'s', 'S'}, {'d', 'D'}, {'f', 'F'}, {'g', 'G'},
     {'h', 'H'}, {'j', 'J'}, {'k', 'K'}, {'l', 'L'}, {';', ':'}, {'\'', '"'}, {K_ENTER, K_ENTER}},
    {{K_CTRL, K_CTRL}, {K_OPT, K_OPT}, {K_ALT, K_ALT}, {'z', 'Z'}, {'x', 'X'}, {'c', 'C'}, {'v', 'V'},
     {'b', 'B'}, {'n', 'N'}, {'m', 'M'}, {',', '<'}, {'.', '>'}, {'/', '?'}, {' ', ' '}},
};

static i2c_master_dev_handle_t s_dev;
static bool s_shift, s_fn, s_ptt;

// ---- TCA8418 ---------------------------------------------------------------

static esp_err_t reg_write(uint8_t reg, uint8_t val)
{
    uint8_t b[2] = {reg, val};
    return i2c_master_transmit(s_dev, b, sizeof(b), 50);
}

static esp_err_t reg_read(uint8_t reg, uint8_t *val)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, val, 1, 50);
}

// The layout cell for a TCA8418 key number (1 + 10 * row + column of its
// 7x8 matrix), or NULL if that number isn't wired.
static const char *lookup(uint8_t num)
{
    if (num < 1) return NULL;
    uint8_t row = (num - 1) / 10, col = (num - 1) % 10;
    if (row > 6 || col > 7) return NULL;
    return s_map[col % 4][row * 2 + (col > 3 ? 1 : 0)];
}

static esp_err_t tca8418_init(void)
{
    i2c_device_config_t dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = BOARD_KB_ADDR,
        .scl_speed_hz = 400000,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(board_main_i2c_bus(), &dev, &s_dev), TAG, "add");

    // Every pin a key-matrix row or column: rows 0-6, columns 0-7. No GPIO
    // interrupts, debounce on, events into the FIFO.
    static const uint8_t zero[] = {0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x2B};
    static const uint8_t ones[] = {0x20, 0x21, 0x22, 0x1A, 0x1B, 0x1C};
    for (size_t i = 0; i < sizeof(zero); i++) {
        ESP_RETURN_ON_ERROR(reg_write(zero[i], 0x00), TAG, "TCA8418 not responding");
    }
    for (size_t i = 0; i < sizeof(ones); i++) ESP_RETURN_ON_ERROR(reg_write(ones[i], 0xFF), TAG, "init");
    ESP_RETURN_ON_ERROR(reg_write(0x1D, 0x7F), TAG, "rows");
    ESP_RETURN_ON_ERROR(reg_write(0x1E, 0xFF), TAG, "cols");
    ESP_RETURN_ON_ERROR(reg_write(0x1F, 0x00), TAG, "cols");
    for (int i = 0; i < 16; i++) {  // whatever was queued before now
        uint8_t ev;
        if (reg_read(REG_KEY_EVENT, &ev) != ESP_OK || !ev) break;
    }
    ESP_RETURN_ON_ERROR(reg_write(REG_INT_STAT, 0x03), TAG, "int");
    ESP_RETURN_ON_ERROR(reg_write(REG_CFG, CFG_KE_IEN), TAG, "cfg");

    gpio_config_t io = {
        .pin_bit_mask = 1ULL << BOARD_KB_INT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    return gpio_config(&io);
}

// ---- focus -----------------------------------------------------------------

static void press(uint8_t num, uint32_t key);

static lv_group_t *s_group;
static lv_obj_t *s_focusable[MAX_FOCUSABLE];
static size_t s_focusable_count;
static lv_obj_t *s_last_root;

static bool is_type(lv_obj_t *o, const lv_obj_class_t *c)
{
    return o && lv_obj_check_type(o, c);
}

// The layer keys act on: the top-most visible full-width child of the top
// layer (a modal, or a form drawn over Home), else the active screen.
static lv_obj_t *top_root(void)
{
    lv_obj_t *top = lv_layer_top();
    int32_t w = lv_display_get_horizontal_resolution(lv_obj_get_display(top));
    for (int32_t i = (int32_t)lv_obj_get_child_count(top) - 1; i >= 0; i--) {
        lv_obj_t *c = lv_obj_get_child(top, i);
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;
        if (lv_obj_get_width(c) >= w) return c;
    }
    return lv_screen_active();
}

static void collect(lv_obj_t *o, lv_obj_t **out, size_t *n)
{
    uint32_t count = lv_obj_get_child_count(o);
    for (uint32_t i = 0; i < count; i++) {
        lv_obj_t *c = lv_obj_get_child(o, i);
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN) || lv_obj_has_state(c, LV_STATE_DISABLED)) continue;
        if (is_type(c, &lv_button_class) || is_type(c, &lv_textarea_class) || is_type(c, &lv_dropdown_class) ||
            is_type(c, &lv_slider_class)) {
            if (*n < MAX_FOCUSABLE) out[(*n)++] = c;
        }
        if (!is_type(c, &lv_textarea_class) && !is_type(c, &lv_dropdown_class)) collect(c, out, n);
    }
}

static void refresh_group(void)
{
    lv_obj_t *root = top_root();
    // Static: too big for the LVGL task's stack, and only touched from it.
    static lv_obj_t *found[MAX_FOCUSABLE];
    size_t n = 0;
    collect(root, found, &n);
    if (root == s_last_root && n == s_focusable_count && n == lv_group_get_obj_count(s_group) &&
        !memcmp(found, s_focusable, n * sizeof(found[0])))
        return;

    lv_obj_t *prev = lv_group_get_focused(s_group);
    lv_group_remove_all_objs(s_group);
    bool keep = false;
    for (size_t i = 0; i < n; i++) {
        lv_group_add_obj(s_group, found[i]);
        if (found[i] == prev) keep = true;
    }
    if (keep) lv_group_focus_obj(prev);
    memcpy(s_focusable, found, n * sizeof(found[0]));
    s_focusable_count = n;
    s_last_root = root;
}

static lv_obj_t *focused(void)
{
    return lv_group_get_focused(s_group);
}

// The focusable below (dir 1) or above (dir -1) the focused one: the nearest
// row, then the nearest in that row.
static lv_obj_t *spatial(int dir)
{
    lv_obj_t *f = focused();
    if (!f) return NULL;
    lv_area_t a;
    lv_obj_get_coords(f, &a);
    int32_t cy = (a.y1 + a.y2) / 2, cx = (a.x1 + a.x2) / 2;
    lv_obj_t *best = NULL;
    int64_t best_score = INT64_MAX;
    for (size_t i = 0; i < s_focusable_count; i++) {
        lv_obj_t *o = s_focusable[i];
        if (o == f) continue;
        lv_area_t b;
        lv_obj_get_coords(o, &b);
        int32_t dy = ((b.y1 + b.y2) / 2 - cy) * dir;
        if (dy <= 2 || (dir > 0 ? b.y1 < a.y1 : b.y2 > a.y2)) continue;
        int32_t dx = LV_ABS((b.x1 + b.x2) / 2 - cx);
        int64_t score = (int64_t)dy * 4 + dx;
        if (score < best_score) {
            best_score = score;
            best = o;
        }
    }
    return best;
}

// Up/Down: the open dropdown's own keys, else spatial focus.
static void vertical(uint8_t num, int dir, bool dd_open)
{
    if (dd_open) {
        press(num, dir > 0 ? LV_KEY_DOWN : LV_KEY_UP);
        return;
    }
    lv_obj_t *to = spatial(dir);
    if (to) lv_group_focus_obj(to);
    else if (!focused()) press(num, LV_KEY_NEXT);
}

static lv_obj_t *first_textarea(void)
{
    for (size_t i = 0; i < s_focusable_count; i++) {
        if (is_type(s_focusable[i], &lv_textarea_class)) return s_focusable[i];
    }
    return NULL;
}

static bool button_text_is(lv_obj_t *b, const char *want, bool suffix)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(b); i++) {
        lv_obj_t *l = lv_obj_get_child(b, i);
        if (!is_type(l, &lv_label_class)) continue;
        const char *t = lv_label_get_text(l);
        if (!t) continue;
        if (!suffix) return !strcmp(t, want);
        size_t lt = strlen(t), lw = strlen(want);
        return lt >= lw && !strcmp(t + lt - lw, want);
    }
    return false;
}

// Back: Cancel, then ...Back, then OK on the top layer. Never Leave: hanging
// up is a deliberate choice.
static void back_async(void *arg)
{
    refresh_group();
    lv_obj_t *f = focused();
    if (is_type(f, &lv_dropdown_class) && lv_dropdown_is_open(f)) {
        lv_dropdown_close(f);
        return;
    }
    static const struct {
        const char *text;
        bool suffix;
    } order[] = {{"Cancel", false}, {"Back", true}, {"OK", false}};
    for (size_t k = 0; k < sizeof(order) / sizeof(order[0]); k++) {
        for (size_t i = 0; i < s_focusable_count; i++) {
            lv_obj_t *b = s_focusable[i];
            if (is_type(b, &lv_button_class) && button_text_is(b, order[k].text, order[k].suffix)) {
                lv_obj_send_event(b, LV_EVENT_CLICKED, NULL);
                return;
            }
        }
    }
}

// The Chat screen's slider when it's up, so it follows; otherwise the setting
// alone.
static void volume_step(int step)
{
    int volume = LV_CLAMP(0, (int)g_settings.volume + step, 100);
    for (size_t i = 0; i < s_focusable_count; i++) {
        lv_obj_t *s = s_focusable[i];
        if (is_type(s, &lv_slider_class) && lv_slider_get_max_value(s) == 100) {
            lv_slider_set_value(s, volume, LV_ANIM_OFF);
            lv_obj_send_event(s, LV_EVENT_VALUE_CHANGED, NULL);
            return;
        }
    }
    g_settings.volume = volume;
    audio_set_volume(volume);
    if (settings_save() != ESP_OK) ESP_LOGW(TAG, "couldn't save the volume");
}

// ---- LVGL keypad -----------------------------------------------------------

typedef struct {
    uint32_t key;
    lv_indev_state_t state;
} out_key_t;

static out_key_t s_out[32];
static unsigned s_out_head, s_out_tail;
static uint32_t s_cur_key;
static lv_indev_state_t s_cur_state = LV_INDEV_STATE_RELEASED;
static uint32_t s_held[KEY_NUMS];  // the LVGL key each held key number sent

static void out_push(uint32_t key, lv_indev_state_t state)
{
    if (s_out_head - s_out_tail < 32) s_out[s_out_head++ % 32] = (out_key_t){key, state};
}

static void press(uint8_t num, uint32_t key)
{
    // One key at a time, as LVGL's keypad expects.
    if (s_cur_state == LV_INDEV_STATE_PRESSED) {
        out_push(s_cur_key, LV_INDEV_STATE_RELEASED);
        for (size_t i = 0; i < KEY_NUMS; i++) {
            if (s_held[i] == s_cur_key) s_held[i] = 0;
        }
    }
    out_push(key, LV_INDEV_STATE_PRESSED);
    s_cur_key = key;
    s_cur_state = LV_INDEV_STATE_PRESSED;
    s_held[num] = key;
}

static void release(uint8_t num)
{
    uint32_t key = s_held[num];
    s_held[num] = 0;
    if (!key || s_cur_state != LV_INDEV_STATE_PRESSED || key != s_cur_key) return;
    out_push(key, LV_INDEV_STATE_RELEASED);
    s_cur_state = LV_INDEV_STATE_RELEASED;
}

static void key_down(uint8_t num, const char *cell)
{
    refresh_group();
    lv_obj_t *f = focused();
    bool in_text = is_type(f, &lv_textarea_class);
    bool dd_open = is_type(f, &lv_dropdown_class) && lv_dropdown_is_open(f);
    char c = cell[0];

    // ; . , / are the arrows with fn held, and on their own unless typing;
    // - and = (+) likewise set the volume.
    if (s_fn || !in_text) {
        bool own = in_text || dd_open || is_type(f, &lv_slider_class);
        switch (c) {
        case ';': vertical(num, -1, dd_open); return;
        case '.': vertical(num, 1, dd_open); return;
        case ',': press(num, own ? LV_KEY_LEFT : LV_KEY_PREV); return;
        case '/': press(num, own ? LV_KEY_RIGHT : LV_KEY_NEXT); return;
        case '=': volume_step(VOLUME_STEP); return;
        case '-': volume_step(-VOLUME_STEP); return;
        default: break;
        }
    }
    if (s_fn) {
        switch (c) {
        case K_BACKSPACE: if (in_text) press(num, LV_KEY_DEL); return;
        case '`': break;  // types `, below
        default: return;
        }
    }

    switch (c) {
    case K_TAB:
        press(num, s_shift ? LV_KEY_PREV : LV_KEY_NEXT);
        return;
    case K_ENTER:
        press(num, in_text ? LV_KEY_NEXT : LV_KEY_ENTER);
        return;
    case K_BACKSPACE:
        if (in_text) press(num, LV_KEY_BACKSPACE);
        else lv_async_call(back_async, NULL);
        return;
    case '`':
        if (!s_fn && !s_shift) {
            lv_async_call(back_async, NULL);
            return;
        }
        break;
    case ' ':
        if (in_text) {
            press(num, ' ');
        } else {
            s_ptt = true;
            el_qso_set_ptt(true);
        }
        return;
    case K_CTRL: case K_OPT: case K_ALT:
        return;
    default: break;
    }

    c = s_fn ? '`' : cell[s_shift ? 1 : 0];
    if (!in_text) {
        lv_obj_t *ta = first_textarea();
        if (!ta) return;
        lv_group_focus_obj(ta);
    }
    press(num, (uint32_t)(unsigned char)c);
}

static void handle(uint8_t num, bool down)
{
    const char *cell = lookup(num);
    if (!cell) return;
    switch (cell[0]) {
    case K_SHIFT: s_shift = down; return;
    case K_FN: s_fn = down; return;
    case ' ':
        if (!down && s_ptt) {
            s_ptt = false;
            el_qso_set_ptt(false);
            return;
        }
        break;
    default: break;
    }
    if (down) key_down(num, cell);
    else release(num);
}

static void read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    // The TCA8418 holds its line low while events wait in its FIFO.
    if (s_out_head == s_out_tail && gpio_get_level(BOARD_KB_INT) == 0) {
        uint8_t n;
        if (reg_read(REG_KEY_LCK_EC, &n) == ESP_OK) {
            n &= 0x0F;
            reg_write(REG_INT_STAT, 0x03);
            for (uint8_t i = 0; i < n; i++) {
                uint8_t ev;
                if (reg_read(REG_KEY_EVENT, &ev) != ESP_OK || !ev) break;
                handle(ev & 0x7F, ev & 0x80);
            }
        }
    }

    if (s_out_head != s_out_tail) {
        out_key_t o = s_out[s_out_tail++ % 32];
        data->key = o.key;
        data->state = o.state;
    } else {
        data->key = s_cur_key;
        data->state = s_cur_state;
    }
    data->continue_reading = s_out_head != s_out_tail;
}

// ---- focus ring ------------------------------------------------------------

static lv_theme_t s_theme;
static lv_style_t s_focus_style;

static void theme_apply(lv_theme_t *th, lv_obj_t *o)
{
    (void)th;
    if (is_type(o, &lv_button_class) || is_type(o, &lv_textarea_class) || is_type(o, &lv_dropdown_class) ||
        is_type(o, &lv_slider_class))
        lv_obj_add_style(o, &s_focus_style, LV_STATE_FOCUS_KEY);
}

// The default theme's keypad focus is too faint to see on this screen.
static void focus_ring(lv_display_t *disp)
{
    lv_style_init(&s_focus_style);
    lv_style_set_outline_width(&s_focus_style, 2);
    lv_style_set_outline_pad(&s_focus_style, -2);  // inside, so lists don't clip it
    lv_style_set_outline_color(&s_focus_style, lv_color_hex(0xffc107));
    lv_style_set_outline_opa(&s_focus_style, LV_OPA_COVER);
    lv_theme_t *base = lv_display_get_theme(disp);
    if (!base) return;
    s_theme = *base;
    lv_theme_set_parent(&s_theme, base);
    lv_theme_set_apply_cb(&s_theme, theme_apply);
    lv_display_set_theme(disp, &s_theme);
}

esp_err_t adv_keys_start(lv_display_t *disp)
{
    ESP_RETURN_ON_ERROR(tca8418_init(), TAG, "TCA8418");

    lvgl_port_lock(0);
    focus_ring(disp);
    s_group = lv_group_create();
    lv_indev_t *kp = lv_indev_create();
    lv_indev_set_type(kp, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(kp, read_cb);
    lv_indev_set_display(kp, disp);
    lv_indev_set_group(kp, s_group);
    lvgl_port_unlock();
    ui_hw_keyboard_present();
    ESP_LOGI(TAG, "TCA8418 keyboard ready");
    return ESP_OK;
}
