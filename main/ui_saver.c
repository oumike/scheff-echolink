// The Tab5's screensaver, after scheff-zello's:
//
//   UI --(idle 2 min)--> SAVER --(10 min)--> DARK
//    ^                     |                   |
//    +--(double tap, or held 2 s)--------------+
//
// The Tab5 has no button the firmware can read, so the screen stands in for
// one: a tap lights a dark screen again, and a double tap or a 2 s hold
// wakes the UI, which a pocket doesn't produce. The screensaver is the logo
// bouncing slowly round a black screen, carrying one line of EchoLink status
// with it: who is talking, the QSO, or whether we're online.

#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "display.h"
#include "el_directory.h"
#include "el_qso.h"
#include "net_wifi.h"
#include "onboard.h"
#include "saver_logo.h"
#include "settings.h"
#include "ui_internal.h"

static const char *TAG = "saver";

#define IDLE_MS        (2 * 60 * 1000)   // UI untouched this long: screensaver
#define DARK_MS        (10 * 60 * 1000)  // screensaver up this long: dark panel
#define HOLD_MS        2000
#define DOUBLE_TAP_MS  500               // tap to tap, for a double tap
#define DEBOUNCE_MS    25
#define TICK_MS        25
#define MOVE_EVERY     2                 // ticks per bounce step
#define TEXT_EVERY     20                // ticks per status refresh
#define BOX_W          480
#define STEP           2

typedef enum { SAVER_OFF, SAVER_ON, SAVER_DARK } saver_state_t;
static saver_state_t s_state;

static lv_obj_t *s_overlay, *s_box, *s_status;
static uint32_t s_since;  // when the screensaver last lit
static int32_t s_x, s_y, s_dx, s_dy;  // set by the first show()
static uint32_t s_ticks;
static char s_status_cache[96];

// ---- status ----------------------------------------------------------------

static void describe(char *text, size_t size, lv_color_t *color)
{
    qso_status_t st;
    el_qso_get_status(&st);
    const char *call = st.remote_call[0] ? st.remote_call : "the station";

    if (st.state == QSO_CONNECTED && st.receiving) {
        snprintf(text, size, LV_SYMBOL_VOLUME_MAX " %s is talking", call);
        *color = UI_COLOR_STOP;
    } else if (st.state == QSO_CONNECTED) {
        snprintf(text, size, "Connected to %s", call);
        *color = UI_COLOR_GO_LIT;
    } else if (st.state == QSO_CONNECTING) {
        snprintf(text, size, "Connecting to %s...", call);
        *color = UI_COLOR_WARN;
    } else if (!net_wifi_has_ip()) {
        snprintf(text, size, "Wi-Fi not connected");
        *color = UI_COLOR_WARN;
    } else if (el_dir_logged_in()) {
        snprintf(text, size, "%s online", g_settings.callsign);
        *color = UI_COLOR_MUTED;
    } else {
        snprintf(text, size, "%s offline", g_settings.callsign);
        *color = UI_COLOR_WARN;
    }
}

static void refresh_text(bool force)
{
    char text[sizeof(s_status_cache)];
    lv_color_t color;
    describe(text, sizeof(text), &color);
    if (force || strcmp(text, s_status_cache)) {
        strlcpy(s_status_cache, text, sizeof(s_status_cache));
        lv_label_set_text(s_status, text);
        lv_obj_set_style_text_color(s_status, color, 0);
    }
}

// ---- states ----------------------------------------------------------------

static void show(const char *why)
{
    if (s_state != SAVER_OFF) return;
    if (el_qso_ptt()) el_qso_set_ptt(false);

    s_overlay = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_overlay);
    lv_obj_set_size(s_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_overlay, UI_COLOR_BG, 0);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_COVER, 0);
    // Taps land here and go no further.
    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_overlay, LV_OBJ_FLAG_SCROLLABLE);

    s_box = lv_obj_create(s_overlay);
    lv_obj_remove_style_all(s_box);
    lv_obj_set_size(s_box, BOX_W, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_box, UI_GAP, 0);
    lv_obj_remove_flag(s_box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *logo = lv_image_create(s_box);
    lv_image_set_src(logo, &saver_logo_220);
    lv_obj_remove_flag(logo, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    s_status = ui_label(s_box, "", UI_FONT, UI_COLOR_MUTED);
    lv_obj_set_size(s_status, LV_PCT(100), lv_font_get_line_height(UI_FONT));
    lv_label_set_long_mode(s_status, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(s_status, LV_TEXT_ALIGN_CENTER, 0);
    refresh_text(true);

    lv_obj_update_layout(s_box);
    s_x = (DISPLAY_H_RES - BOX_W) / 2;
    s_y = (DISPLAY_V_RES - lv_obj_get_height(s_box)) / 2;
    lv_obj_set_pos(s_box, s_x, s_y);
    if (!s_dx) s_dx = s_dy = STEP;

    s_state = SAVER_ON;
    s_since = lv_tick_get();
    ESP_LOGI(TAG, "screensaver on (%s)", why);
}

static void wake(const char *why)
{
    if (s_state == SAVER_OFF) return;
    if (s_state == SAVER_DARK) display_backlight(true);
    lv_obj_delete(s_overlay);
    s_overlay = s_box = s_status = NULL;
    s_state = SAVER_OFF;
    lv_display_trigger_activity(NULL);
    ESP_LOGI(TAG, "screen awake (%s)", why);
}

static void go_dark(void)
{
    lv_obj_add_flag(s_box, LV_OBJ_FLAG_HIDDEN);
    display_backlight(false);
    s_state = SAVER_DARK;
    ESP_LOGI(TAG, "screen dark");
}

static void relight(void)
{
    lv_obj_remove_flag(s_box, LV_OBJ_FLAG_HIDDEN);
    refresh_text(true);
    display_backlight(true);
    s_state = SAVER_ON;
    s_since = lv_tick_get();
    ESP_LOGI(TAG, "screensaver lit again");
}

// ---- the screen as a button --------------------------------------------------

static lv_indev_t *touch_indev(void)
{
    for (lv_indev_t *i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i)) {
        if (lv_indev_get_type(i) == LV_INDEV_TYPE_POINTER) return i;
    }
    return NULL;
}

static bool touch_down(void)
{
    lv_indev_t *touch = touch_indev();
    return s_state != SAVER_OFF && touch && lv_indev_get_state(touch) == LV_INDEV_STATE_PRESSED;
}

static void tapped(void)
{
    // The finger is already up, so nothing is left to press the UI.
    static uint32_t last_tap;
    bool second = last_tap && lv_tick_elaps(last_tap) <= DOUBLE_TAP_MS;
    last_tap = second ? 0 : lv_tick_get();
    if (second) wake("double tap");
    else if (s_state == SAVER_DARK) relight();
}

static void held(void)
{
    wake("held");
    // The finger that woke it is still down: don't let it press the UI.
    lv_indev_wait_release(touch_indev());
}

static void touch_poll(void)
{
    static bool raw, stable, claimed;
    static uint32_t changed, pressed_at;

    bool now = touch_down();
    if (now != raw) {
        raw = now;
        changed = lv_tick_get();
    }
    if (stable != raw && lv_tick_elaps(changed) >= DEBOUNCE_MS) {
        stable = raw;
        if (stable) {
            pressed_at = lv_tick_get();
            claimed = false;
        } else if (!claimed) {
            tapped();
        }
    }
    if (stable && !claimed && lv_tick_elaps(pressed_at) >= HOLD_MS) {
        claimed = true;
        if (s_state != SAVER_OFF) held();
    }
}

// ---- timer -----------------------------------------------------------------

static void bounce(void)
{
    int32_t w = lv_obj_get_width(s_box), h = lv_obj_get_height(s_box);
    int32_t max_x = DISPLAY_H_RES - w, min_y = UI_SAFE_TOP, max_y = DISPLAY_V_RES - UI_SAFE_BOTTOM - h;
    if (max_x < 0) max_x = 0;
    if (max_y < min_y) max_y = min_y;
    s_x += s_dx;
    s_y += s_dy;
    if (s_x <= 0 || s_x >= max_x) s_dx = s_x <= 0 ? STEP : -STEP;
    if (s_y <= min_y || s_y >= max_y) s_dy = s_y <= min_y ? STEP : -STEP;
    s_x = LV_CLAMP(0, s_x, max_x);
    s_y = LV_CLAMP(min_y, s_y, max_y);
    lv_obj_set_pos(s_box, s_x, s_y);
}

static void tick(lv_timer_t *t)
{
    touch_poll();
    s_ticks++;

    if (s_state == SAVER_OFF) {
        // Transmitting (keyed from the console, say) is using the device.
        if (el_qso_ptt()) lv_display_trigger_activity(NULL);
        if (onboard_complete() && lv_display_get_inactive_time(NULL) >= IDLE_MS) show("idle");
        return;
    }

    // Anything opened since (a modal, the status bar) stays behind it.
    lv_obj_t *top = lv_layer_top();
    if (lv_obj_get_index(s_overlay) != (int32_t)lv_obj_get_child_count(top) - 1) {
        lv_obj_move_foreground(s_overlay);
    }

    if (s_state == SAVER_DARK) return;
    if (lv_tick_elaps(s_since) >= DARK_MS) {
        go_dark();
        return;
    }
    if (s_ticks % TEXT_EVERY == 0) refresh_text(false);
    if (s_ticks % MOVE_EVERY == 0) bounce();
}

void ui_saver_init(void)
{
    lv_timer_create(tick, TICK_MS, NULL);
}
