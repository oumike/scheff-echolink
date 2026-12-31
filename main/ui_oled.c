// The Waveshare ESP32-S3-LR1121-OLED-1.54's UI: a 128x64 one-bit OLED and
// four buttons, built instead of the touch UI (ui*.c).
//
//   PTT   connected: hold to talk / idle, held 1 s: call the shown favorite
//   MENU  idle: next favorite; connected: "Disconnect?", again to confirm
//         long: Info screen
//   BOOT  volume down / long: screen off
//   PWR   volume up (held 3 s it is the hardware power switch)
//   MENU+BOOT held 3 s: the setup hotspot, for 10 minutes
//
// One task polls the buttons every 10 ms and redraws when something changed
// or once a second. The timing rules live in oled_logic.c.

#include "ui.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "lvgl.h"

#include "audio.h"
#include "board.h"
#include "display.h"
#include "el_directory.h"
#include "el_qso.h"
#include "net_wifi.h"
#include "oled_logic.h"
#include "onboard.h"
#include "ptt.h"
#include "qso_target.h"
#include "server_list.h"
#include "settings.h"
#include "web_config.h"

LV_FONT_DECLARE(font_tomthumb);

static const char *TAG = "ui_oled";

#define POLL_MS 10
#define STATUS_EVERY 5          // polls between status reads (50 ms)
#define TICK_MS 1000
#define OVERLAY_MS 1500
#define CONFIRM_SHOW_MS 3000    // how long "Disconnect?" stays up (oled_logic's window)
#define INFO_MS 10000
#define END_REASON_MS 10000     // how long a QSO's end reason stays in the status line
#define PTT_CALL_MS 1000
#define COMBO_AP_MS 600000u
#define SHIFT_MS 180000u        // burn-in shift period
#define VOLUME_STEP 10

// esp_lvgl_port lights an OLED pixel where LVGL draws dark: a white screen is
// a dark panel.
#define LIT  lv_color_black()
#define DARK lv_color_white()

typedef enum { AP_NONE, AP_FALLBACK, AP_COMBO } ap_mode_t;
typedef enum { PTT_UP, PTT_TALK, PTT_HOLD, PTT_IGNORED } ptt_mode_t;

static atomic_bool s_dirty = true;

// LVGL objects; touched only with display_lock() held.
static lv_obj_t *s_home, *s_bar, *s_call, *s_bars[3], *s_battery, *s_sub, *s_big, *s_status;
static lv_obj_t *s_page, *s_page_title, *s_lines[4];
static lv_obj_t *s_overlay, *s_overlay_text;

// Input task state.
static oled_saver_t s_saver;
static btn_t s_menu, s_boot, s_pwr;
static pwr_key_t s_pwr_key;
static combo_t s_combo;
static wifi_fallback_t s_fallback;
static confirm_t s_confirm;
static ap_mode_t s_ap_mode;
static ptt_mode_t s_ptt;
static uint32_t s_ptt_since, s_combo_at, s_overlay_until, s_info_until, s_ended_at;
static bool s_info, s_overlay_on, s_onboarded, s_panel_lit = true, s_ended;
static size_t s_fav;
static qso_status_t s_qso;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void mark_dirty(void)
{
    atomic_store(&s_dirty, true);
}

static bool favorite_at(size_t index, server_entry_t *out, size_t *count)
{
    *count = server_list_favorite_count();
    if (*count == 0) return false;
    return server_list_get_bucket_from(SERVER_BUCKET_FAVORITES, fav_select(index, *count), out, 1) == 1;
}

// ---- drawing ---------------------------------------------------------------

static lv_obj_t *box(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, lv_color_t bg)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, bg, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, int32_t x, int32_t y, int32_t w,
                      lv_color_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_pos(l, x, y);
    // One line high: with a content height LVGL wraps rather than adding dots.
    lv_obj_set_size(l, w, lv_font_get_line_height(font));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_label_set_text(l, "");
    return l;
}

static void show(lv_obj_t *o, bool on)
{
    if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static void build(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_remove_style_all(scr);
    lv_obj_set_style_bg_color(scr, DARK, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    // Home: inverted title bar, a small line, the big line, the status line.
    s_home = box(scr, 0, 0, DISPLAY_H_RES, DISPLAY_V_RES, DARK);
    s_bar = box(s_home, 0, 0, DISPLAY_H_RES, 10, LIT);
    // unscii_8 is 8 px a character: 9 for the callsign, 5 for "100%+".
    s_call = text(s_bar, &lv_font_unscii_8, 1, 1, 72, DARK);
    for (int i = 0; i < 3; i++) s_bars[i] = box(s_bar, 76 + i * 3, 7 - 2 * i, 2, 2 + 2 * i, DARK);
    s_battery = text(s_bar, &lv_font_unscii_8, 87, 1, 41, DARK);
    lv_obj_set_style_text_align(s_battery, LV_TEXT_ALIGN_RIGHT, 0);
    s_sub = text(s_home, &lv_font_unscii_8, 0, 13, DISPLAY_H_RES, LIT);
    s_big = text(s_home, &lv_font_unscii_16, 0, 28, DISPLAY_H_RES, LIT);
    lv_obj_set_style_text_align(s_big, LV_TEXT_ALIGN_CENTER, 0);
    s_status = text(s_home, &lv_font_unscii_8, 0, 55, DISPLAY_H_RES, LIT);

    // Setup and Info: a title and four lines.
    s_page = box(scr, 0, 0, DISPLAY_H_RES, DISPLAY_V_RES, DARK);
    s_page_title = text(s_page, &lv_font_unscii_8, 0, 0, DISPLAY_H_RES, LIT);
    for (int i = 0; i < 4; i++) s_lines[i] = text(s_page, &lv_font_unscii_8, 0, 16 + i * 12, DISPLAY_H_RES, LIT);

    // The short overlay for a favorite, volume or "Disconnect?".
    s_overlay = box(scr, 4, 20, DISPLAY_H_RES - 8, 24, DARK);
    lv_obj_set_style_border_color(s_overlay, LIT, 0);
    lv_obj_set_style_border_width(s_overlay, 1, 0);
    s_overlay_text = text(s_overlay, &lv_font_unscii_8, 2, 8, DISPLAY_H_RES - 12, LIT);
    lv_obj_set_style_text_align(s_overlay_text, LV_TEXT_ALIGN_CENTER, 0);
    show(s_overlay, false);
}

static int wifi_bars(void)
{
    int rssi;
    if (!net_wifi_has_ip() || esp_wifi_sta_get_rssi(&rssi) != ESP_OK) return 0;
    return rssi > -60 ? 3 : rssi > -70 ? 2 : rssi > -80 ? 1 : 0;
}

static void set_big(const char *s)
{
    // unscii_16 fits 8 characters; anything longer drops to unscii_8 (16).
    const lv_font_t *font = strlen(s) > 8 ? &lv_font_unscii_8 : &lv_font_unscii_16;
    lv_obj_set_style_text_font(s_big, font, 0);
    lv_obj_set_height(s_big, lv_font_get_line_height(font));
    lv_obj_set_y(s_big, font == &lv_font_unscii_16 ? 28 : 32);
    lv_label_set_text(s_big, s);
}

// Setup and Info lines too long for unscii_8 (16 characters) drop to Tom
// Thumb (4 px a character, 32 a line) rather than end in dots.
static void fit_lines(void)
{
    for (int i = 0; i < 4; i++) {
        const lv_font_t *font = strlen(lv_label_get_text(s_lines[i])) > 16 ? &font_tomthumb : &lv_font_unscii_8;
        lv_obj_set_style_text_font(s_lines[i], font, 0);
        lv_obj_set_height(s_lines[i], lv_font_get_line_height(font));
        lv_obj_set_y(s_lines[i], 16 + i * 12 + (font == &font_tomthumb ? 1 : 0));
    }
}

static void draw_home(uint32_t now)
{
    const qso_status_t *q = &s_qso;
    bool tx = q->state == QSO_CONNECTED && q->ptt;
    lv_color_t fg = tx ? DARK : LIT, bg = tx ? LIT : DARK;
    lv_obj_set_style_bg_color(s_home, bg, 0);
    lv_obj_set_style_text_color(s_sub, fg, 0);
    lv_obj_set_style_text_color(s_big, fg, 0);
    lv_obj_set_style_text_color(s_status, fg, 0);

    // Burn-in: the title bar and status line move 1 px every few minutes.
    int32_t shift = (now / SHIFT_MS) & 1;
    lv_obj_set_x(s_bar, shift);
    lv_obj_set_x(s_status, shift);

    lv_label_set_text(s_call, g_settings.callsign[0] ? g_settings.callsign : "no call");
    int bars = wifi_bars();
    for (int i = 0; i < 3; i++) show(s_bars[i], i < bars);
    uint8_t pct;
    char buf[48];
    if (board_battery_percent(&pct) == ESP_OK) snprintf(buf, sizeof(buf), "%u%%%s", pct, board_charging() ? "+" : "");
    else buf[0] = 0;
    lv_label_set_text(s_battery, buf);

    if (q->state == QSO_CONNECTED) {
        lv_label_set_text(s_sub, q->remote_name);
        if (tx) {
            set_big("TX");
        } else {
            snprintf(buf, sizeof(buf), "%s%s", q->receiving ? "<" : "", q->remote_call);
            set_big(buf);
        }
        snprintf(buf, sizeof(buf), "Connected vol %u", g_settings.volume);
        lv_label_set_text(s_status, buf);
        return;
    }
    if (q->state == QSO_CONNECTING) {
        lv_label_set_text(s_sub, "Calling");
        snprintf(buf, sizeof(buf), "%s...", q->remote_call);
        set_big(buf);
        lv_label_set_text(s_status, "MENU to cancel");
        return;
    }

    server_entry_t fav;
    size_t count;
    if (favorite_at(s_fav, &fav, &count)) {
        snprintf(buf, sizeof(buf), "%u/%u *", (unsigned)(fav_select(s_fav, count) + 1), (unsigned)count);
        lv_label_set_text(s_sub, buf);
        set_big(fav.call);
    } else {
        lv_label_set_text(s_sub, "No favorites");
        set_big("add on web page");
    }

    char ip[16];
    if (!net_wifi_has_ip()) lv_label_set_text(s_status, "No Wi-Fi");
    else if (count == 0) lv_label_set_text(s_status, net_wifi_sta_ip(ip, sizeof(ip)) ? ip : "");
    else if (!el_dir_logged_in()) lv_label_set_text(s_status, "Logging in...");
    else if (s_ended && now - s_ended_at < END_REASON_MS && q->end_reason[0]) lv_label_set_text(s_status, q->end_reason);
    else lv_label_set_text(s_status, "Hold PTT to call");
}

static void draw_setup(void)
{
    lv_label_set_text(s_page_title, "Setup");
    if (net_wifi_ap_active()) {
        lv_label_set_text(s_lines[0], net_wifi_ap_ssid());
        lv_label_set_text(s_lines[1], "http://192.168.4.1");
    } else {
        char ip[16];
        if (net_wifi_sta_ip(ip, sizeof(ip))) lv_label_set_text_fmt(s_lines[1], "http://%s", ip);
        else lv_label_set_text(s_lines[1], "no Wi-Fi yet");
        lv_label_set_text(s_lines[0], "Open in browser:");
    }
    lv_label_set_text_fmt(s_lines[2], "code %s", web_config_access_code());
    const char *next = !onboard_wifi_done()      ? "next: Wi-Fi"
                       : !onboard_account_done() ? "next: account"
                                                 : "change settings";
    lv_label_set_text(s_lines[3], next);
}

static void draw_info(void)
{
    char ip[16];
    lv_label_set_text(s_page_title, "Info");
    lv_label_set_text(s_lines[0], g_settings.wifi_ssid[0] ? g_settings.wifi_ssid : "no Wi-Fi");
    lv_label_set_text(s_lines[1], net_wifi_sta_ip(ip, sizeof(ip)) ? ip : "no IP");
    lv_label_set_text_fmt(s_lines[2], "code %s", web_config_access_code());
    lv_label_set_text_fmt(s_lines[3], "v%s", esp_app_get_description()->version);
}

static void redraw(uint32_t now)
{
    s_onboarded = onboard_complete();
    oled_view_t view = oled_view(s_info, s_onboarded, s_ap_mode != AP_NONE, s_qso.state != QSO_IDLE);
    if (!display_lock()) return;
    if (view == OLED_VIEW_INFO) draw_info();
    else if (view == OLED_VIEW_SETUP) draw_setup();
    else draw_home(now);
    if (view != OLED_VIEW_HOME) fit_lines();
    show(s_page, view != OLED_VIEW_HOME);
    show(s_home, view == OLED_VIEW_HOME);
    show(s_overlay, s_overlay_on);
    display_unlock();
}

static void overlay(const char *msg, uint32_t now, uint32_t ms)
{
    if (!display_lock()) return;
    lv_label_set_text(s_overlay_text, msg);
    display_unlock();
    s_overlay_on = true;
    s_overlay_until = now + ms;
    mark_dirty();
}

// ---- actions ---------------------------------------------------------------

static void next_favorite(uint32_t now)
{
    server_entry_t fav;
    size_t count = server_list_favorite_count();
    if (count == 0) {
        s_fav = 0;
        overlay("no favorites", now, OVERLAY_MS);
        return;
    }
    s_fav = (fav_select(s_fav, count) + 1) % count;
    if (favorite_at(s_fav, &fav, &count)) overlay(fav.call, now, OVERLAY_MS);
}

static void call_favorite(uint32_t now)
{
    server_entry_t fav;
    size_t count = server_list_favorite_count();
    switch (ptt_idle_action(count, el_dir_logged_in())) {
    case PTT_IDLE_OFFLINE:
        overlay(net_wifi_has_ip() ? "not logged in" : "no Wi-Fi", now, OVERLAY_MS);
        return;
    case PTT_IDLE_NO_FAVORITES:
        overlay("no favorites", now, OVERLAY_MS);
        return;
    default:
        break;
    }
    // Read at the moment of the call: the list may have changed on the web.
    if (!favorite_at(s_fav, &fav, &count)) return;
    char target[64], err[64];
    if (!qso_target_resolve(&fav, target, sizeof(target), err, sizeof(err))) {
        overlay(err, now, OVERLAY_MS * 2);
        return;
    }
    ESP_LOGI(TAG, "calling %s (%s)", fav.call, target);
    if (el_qso_connect(target) != ESP_OK) overlay("call failed", now, OVERLAY_MS);
    s_ended = false;
}

static void change_volume(int delta, uint32_t now)
{
    int v = g_settings.volume + delta;
    if (v > 100) v = 100;
    if (v < 0) v = 0;
    g_settings.volume = v;
    audio_set_volume(v);
    if (settings_save() != ESP_OK) ESP_LOGW(TAG, "volume not saved");
    char buf[16];
    snprintf(buf, sizeof(buf), "vol %d", v);
    overlay(buf, now, OVERLAY_MS);
}

static void hotspots(uint32_t now)
{
    bool has_ip = net_wifi_has_ip();
    if (wifi_fallback_poll(&s_fallback, s_onboarded, has_ip, now) && s_ap_mode == AP_NONE) {
        ESP_LOGW(TAG, "no Wi-Fi for a minute: starting the setup hotspot");
        if (web_config_hotspot_start() == ESP_OK) s_ap_mode = AP_FALLBACK;
        mark_dirty();
    }
    if (s_ap_mode == AP_FALLBACK && has_ip) {
        web_config_hotspot_stop();
        s_ap_mode = AP_NONE;
        mark_dirty();
    }
    if (s_ap_mode == AP_COMBO && now - s_combo_at >= COMBO_AP_MS) {
        // Still without Wi-Fi, it carries on as the fallback hotspot.
        if (has_ip || !s_onboarded) {
            web_config_hotspot_stop();
            s_ap_mode = AP_NONE;
        } else {
            s_ap_mode = AP_FALLBACK;
        }
        mark_dirty();
    }
}

static void combo_fired(uint32_t now)
{
    // Before onboarding the setup hotspot is already up, and must stay up.
    if (!s_onboarded) return;
    ESP_LOGI(TAG, "MENU+BOOT: starting the setup hotspot");
    if (s_ap_mode != AP_NONE || web_config_hotspot_start() == ESP_OK) {
        s_ap_mode = AP_COMBO;
        s_combo_at = now;
    }
    s_info = false;
    mark_dirty();
}

static void menu_short(uint32_t now)
{
    if (s_qso.state == QSO_IDLE) {
        next_favorite(now);
    } else if (confirm_press(&s_confirm, now)) {
        el_qso_disconnect();
        s_overlay_on = false;
    } else {
        confirm_open(&s_confirm, now);
        overlay(s_qso.state == QSO_CONNECTING ? "Cancel call?" : "Disconnect?", now, CONFIRM_SHOW_MS);
    }
}

static void on_event(btn_event_t ev, char which, uint32_t now)
{
    if (ev == BTN_NONE) return;
    mark_dirty();
    switch (which) {
    case 'M':
        if (s_info) s_info = false;
        else if (ev == BTN_LONG) {
            s_info = true;
            s_info_until = now + INFO_MS;
        } else if (oled_menu_acts(s_onboarded, s_ap_mode != AP_NONE, s_qso.state != QSO_IDLE)) {
            menu_short(now);
        }
        break;
    case 'B':
        if (ev == BTN_LONG) oled_saver_force_off(&s_saver);
        else change_volume(-VOLUME_STEP, now);
        break;
    case 'P':
        if (ev == BTN_SHORT) change_volume(VOLUME_STEP, now);
        break;
    }
}

// PTT acts even on a dark screen. What a press does is decided when it goes
// down: talk while connected, call after 1 s while idle, nothing otherwise;
// the release only ends a talk.
static void ptt_poll(bool down, uint32_t now)
{
    if (down && s_ptt == PTT_UP) {
        oled_saver_button(&s_saver, now);
        s_ptt_since = now;
        if (s_qso.state == QSO_CONNECTED) {
            s_ptt = PTT_TALK;
            el_qso_set_ptt(true);
        } else if (s_qso.state == QSO_IDLE && s_onboarded && s_ap_mode == AP_NONE && !s_info) {
            s_ptt = PTT_HOLD;
        } else {
            s_ptt = PTT_IGNORED;
        }
        mark_dirty();
    } else if (down && s_ptt == PTT_HOLD && now - s_ptt_since >= PTT_CALL_MS) {
        s_ptt = PTT_IGNORED;
        call_favorite(now);
        mark_dirty();
    } else if (!down && s_ptt != PTT_UP) {
        if (s_ptt == PTT_TALK) el_qso_set_ptt(false);
        s_ptt = PTT_UP;
        mark_dirty();
    }
}

static void poll_status(uint32_t now)
{
    qso_state_t was = s_qso.state;
    bool was_rx = s_qso.receiving, was_ptt = s_qso.ptt;
    el_qso_get_status(&s_qso);
    // Outgoing calls pass through CONNECTING; an incoming one arrives connected.
    bool incoming = was == QSO_IDLE && s_qso.state == QSO_CONNECTED;
    bool rx_start = s_qso.state == QSO_CONNECTED && s_qso.receiving && !was_rx;
    if (incoming || rx_start) board_vibrate(g_settings.vibrate);
    if (incoming) oled_saver_button(&s_saver, now);
    if (was != QSO_IDLE && s_qso.state == QSO_IDLE) {
        s_ended = true;
        s_ended_at = now;
    }
    confirm_poll(&s_confirm, s_qso.state != QSO_IDLE, now);
    if (!s_confirm.open && s_overlay_on && was != QSO_IDLE && s_qso.state == QSO_IDLE) s_overlay_on = false;
    oled_saver_receiving(&s_saver, s_qso.receiving || s_qso.ptt, now);
    if (was != s_qso.state || was_rx != s_qso.receiving || was_ptt != s_qso.ptt) mark_dirty();
}

// ---- the task --------------------------------------------------------------

static void input_task(void *arg)
{
    uint32_t start = now_ms(), last_tick = start;
    oled_saver_init(&s_saver, start);
    pwr_key_init(&s_pwr_key, gpio_get_level(BOARD_PWR_BUTTON), start);
    unsigned polls = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
        uint32_t now = now_ms();

        if (polls++ % STATUS_EVERY == 0) poll_status(now);

        bool menu = gpio_get_level(BOARD_MENU_BUTTON) == 0;
        bool boot = gpio_get_level(BOARD_BOOT_BUTTON) == 0;
        bool pwr = pwr_key_down(&s_pwr_key, gpio_get_level(BOARD_PWR_BUTTON), now);
        bool fresh = (menu && !s_menu.down) || (boot && !s_boot.down) || (pwr && !s_pwr.down);

        ptt_poll(gpio_get_level(BOARD_PTT_BUTTON) == 0, now);
        bool combo = combo_poll(&s_combo, menu, boot, now);
        btn_event_t ev_m = btn_poll(&s_menu, menu, now);
        btn_event_t ev_b = btn_poll(&s_boot, boot, now);
        btn_event_t ev_p = btn_poll(&s_pwr, pwr, now);

        if (fresh) {
            // A press that finds the screen dark only wakes it.
            if (!s_panel_lit) {
                if (menu) btn_swallow(&s_menu);
                if (boot) btn_swallow(&s_boot);
                if (pwr) btn_swallow(&s_pwr);
            }
            oled_saver_button(&s_saver, now);
        }
        if (combo_engaged(&s_combo)) {
            btn_swallow(&s_menu);
            btn_swallow(&s_boot);
            ev_m = ev_b = BTN_NONE;
        }
        if (combo) combo_fired(now);
        on_event(ev_m, 'M', now);
        on_event(ev_b, 'B', now);
        on_event(ev_p, 'P', now);

        hotspots(now);
        if (s_info && (int32_t)(now - s_info_until) >= 0) {
            s_info = false;
            mark_dirty();
        }
        if (s_overlay_on && (int32_t)(now - s_overlay_until) >= 0) {
            s_overlay_on = false;
            mark_dirty();
        }

        bool lit = oled_saver_lit(&s_saver, now);
        if (lit != s_panel_lit) {
            if (lit) redraw(now);  // a fresh frame before the panel lights
            if (display_lock()) {
                display_backlight(lit);
                display_unlock();
            }
            s_panel_lit = lit;
        }

        if (now - last_tick >= TICK_MS) {
            last_tick = now;
            mark_dirty();
        }
        if (atomic_exchange(&s_dirty, false) && s_panel_lit) redraw(now);
    }
}

void ui_start(void)
{
    s_onboarded = onboard_complete();
    el_qso_get_status(&s_qso);
    if (!display_lock()) return;
    build();
    display_unlock();
    redraw(now_ms());

    onboard_set_ui_cb(mark_dirty);
    server_list_set_changed_cb(mark_dirty);
    if (xTaskCreate(input_task, "ui_oled", 4096, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "no memory for the input task");
    }
}

// The input task above owns all four buttons, PTT included.
void ptt_button_start(void)
{
}

void ui_hw_keyboard_present(void)
{
}

bool ui_text_field_focused(void)
{
    return false;
}

void ui_text_field_key(char c)
{
    (void)c;
}
