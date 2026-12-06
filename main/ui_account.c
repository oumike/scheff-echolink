// EchoLink account: callsign and password (plus the optional name and
// location the directory shows). Part of onboarding after Wi-Fi, and editable
// later from Home.

#include <stdio.h>
#include <string.h>
#include "net_wifi.h"
#include "onboard.h"
#include "ota.h"
#include "settings.h"
#include "ui_internal.h"

static lv_obj_t *s_root, *s_call, *s_pass, *s_name, *s_loc;
static bool s_onboarding;

static void upper_focused(lv_event_t *e)
{
    lv_keyboard_set_mode(lv_event_get_user_data(e), LV_KEYBOARD_MODE_TEXT_UPPER);
}

static void lower_focused(lv_event_t *e)
{
    lv_keyboard_set_mode(lv_event_get_user_data(e), LV_KEYBOARD_MODE_TEXT_LOWER);
}

static void build_fields(lv_obj_t *col, lv_obj_t *kb)
{
    s_call = ui_field(col, "Callsign", "e.g. N0CALL", kb);
    lv_textarea_set_max_length(s_call, sizeof(g_settings.callsign) - 1);
    lv_obj_add_event_cb(s_call, upper_focused, LV_EVENT_FOCUSED, kb);

    // Masked, unlike the Wi-Fi password: this one is an account secret.
    s_pass = ui_field(col, "EchoLink password", "Password", kb);
    lv_textarea_set_password_mode(s_pass, true);
    lv_textarea_set_max_length(s_pass, sizeof(g_settings.password) - 1);
    lv_obj_add_event_cb(s_pass, lower_focused, LV_EVENT_FOCUSED, kb);

    s_name = ui_field(col, "Your name (optional)", "e.g. Mike", kb);
    lv_textarea_set_max_length(s_name, sizeof(g_settings.name) - 1);
    lv_obj_add_event_cb(s_name, lower_focused, LV_EVENT_FOCUSED, kb);

    s_loc = ui_field(col, "Location (optional)", "Shown in the directory", kb);
    lv_textarea_set_max_length(s_loc, sizeof(g_settings.location) - 1);
    lv_obj_add_event_cb(s_loc, lower_focused, LV_EVENT_FOCUSED, kb);

    lv_textarea_set_text(s_call, g_settings.callsign);
    lv_textarea_set_text(s_pass, g_settings.password);
    lv_textarea_set_text(s_name, g_settings.name);
    lv_textarea_set_text(s_loc, g_settings.location);
}

// Validates and applies the form. Returns false (with a message up) if the
// form needs fixing.
static bool apply(void)
{
    const char *err = NULL;
    bool onboarding = s_onboarding;
    esp_err_t e = onboard_save_account(lv_textarea_get_text(s_call), lv_textarea_get_text(s_pass),
                                       lv_textarea_get_text(s_name), lv_textarea_get_text(s_loc), &err);
    if (e != ESP_OK) {
        ui_modal_message(err ? err : "Couldn't save.", UI_COLOR_WARN, true, NULL);
        return false;
    }
    // Onboarding moves on by itself (ui.c); an edit just closes.
    if (!onboarding) ui_account_destroy();
    return true;
}

#if OTA_SUPPORTED
// Firmware update, below Release notes: the version, what the last check
// found, and one button that checks or, once a newer release is known,
// installs it.
static lv_obj_t *s_ota_status, *s_ota_btn;
static lv_timer_t *s_ota_timer;

static void ota_refresh(lv_timer_t *t)
{
    if (!s_ota_status) return;
    ota_status_t st;
    ota_get_status(&st);
    char text[128];
    if (!st.layout_ok) {
        snprintf(text, sizeof(text), "v%s. Flash a full release image once to get updates here.", st.current);
    } else {
        switch (st.state) {
        case OTA_CHECKING: snprintf(text, sizeof(text), "v%s. Checking for updates...", st.current); break;
        case OTA_UP_TO_DATE: snprintf(text, sizeof(text), "v%s is the latest.", st.current); break;
        case OTA_AVAILABLE: snprintf(text, sizeof(text), "v%s. %s is available.", st.current, st.latest); break;
        case OTA_INSTALLING: {
            int pct = ota_percent(&st);
            if (pct >= 0) snprintf(text, sizeof(text), "Installing %s: %d%%", st.latest, pct);
            else snprintf(text, sizeof(text), "Installing %s...", st.latest);
            break;
        }
        case OTA_DONE: snprintf(text, sizeof(text), "Installed %s. Restarting...", st.latest); break;
        case OTA_FAILED: snprintf(text, sizeof(text), "v%s. Update failed: %s", st.current, st.error); break;
        default: snprintf(text, sizeof(text), "v%s", st.current); break;
        }
    }
    if (strcmp(lv_label_get_text(s_ota_status), text)) lv_label_set_text(s_ota_status, text);

    bool busy = st.state == OTA_CHECKING || st.state == OTA_INSTALLING || st.state == OTA_DONE;
    if (!st.layout_ok || busy) lv_obj_add_state(s_ota_btn, LV_STATE_DISABLED);
    else lv_obj_remove_state(s_ota_btn, LV_STATE_DISABLED);
    char btn[48];
    if (st.state == OTA_AVAILABLE) snprintf(btn, sizeof(btn), LV_SYMBOL_DOWNLOAD "  Install %s", st.latest);
    else strlcpy(btn, LV_SYMBOL_REFRESH "  Check for updates", sizeof(btn));
    lv_obj_t *l = lv_obj_get_child(s_ota_btn, 0);
    if (strcmp(lv_label_get_text(l), btn)) lv_label_set_text(l, btn);
    lv_obj_set_style_bg_color(s_ota_btn, st.state == OTA_AVAILABLE ? UI_COLOR_GO : UI_COLOR_PANEL, 0);
}

static void ota_confirmed(int index)
{
    if (!ota_install()) ui_modal_message("Couldn't start the update.\nCheck again first.", UI_COLOR_WARN, true, NULL);
    ota_refresh(NULL);
}

static void ota_clicked(lv_event_t *e)
{
    ota_status_t st;
    ota_get_status(&st);
    if (st.state == OTA_AVAILABLE) {
        static char title[64];
        snprintf(title, sizeof(title), "Install %s?\nThe device restarts when done.", st.latest);
        static const char *const items[] = {LV_SYMBOL_DOWNLOAD "  Install"};
        const lv_color_t go = UI_COLOR_GO;
        ui_modal_menu(title, items, &go, 1, ota_confirmed);
        return;
    }
    if (!ota_check()) ui_modal_message(net_wifi_has_ip() ? "Busy, try again shortly." : "Not connected to Wi-Fi.",
                                       UI_COLOR_WARN, true, NULL);
    ota_refresh(NULL);
}

static void build_ota(lv_obj_t *col)
{
    s_ota_status = ui_label(col, "", UI_FONT_SMALL, UI_COLOR_MUTED);
    lv_obj_set_width(s_ota_status, LV_PCT(100));
    lv_label_set_long_mode(s_ota_status, LV_LABEL_LONG_WRAP);
    s_ota_btn = ui_button(col, "", UI_COLOR_PANEL, ota_clicked, NULL);
    ota_refresh(NULL);
    s_ota_timer = lv_timer_create(ota_refresh, 500, NULL);
}
#endif

void ui_account_destroy(void)
{
#if OTA_SUPPORTED
    if (s_ota_timer) lv_timer_delete(s_ota_timer);
    s_ota_timer = NULL;
    s_ota_status = s_ota_btn = NULL;
#endif
    lv_obj_t *root = s_root;
    s_root = NULL;
    if (!root) return;
    if (s_onboarding) {
        lv_obj_delete_async(root);  // a screen: deleted once the next one is up
    } else {
        lv_obj_delete(root);  // an overlay on the top layer
    }
}

bool ui_account_is_open(void)
{
    return s_root != NULL;
}

// Saving advances onboarding (ui.c) and closes this form.
static void save_clicked(lv_event_t *e)
{
    apply();
}

static void cancel_clicked(lv_event_t *e)
{
    ui_account_destroy();
}

static void web_clicked(lv_event_t *e)
{
    ui_web_access_show();
}

static void notes_clicked(lv_event_t *e)
{
    ui_release_notes_show();
}

static lv_obj_t *spacer(lv_obj_t *col)
{
    lv_obj_t *sp = lv_obj_create(col);
    lv_obj_set_width(sp, LV_PCT(100));
    lv_obj_set_flex_grow(sp, 1);
    lv_obj_set_style_bg_opa(sp, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(sp, 0, 0);
    lv_obj_remove_flag(sp, LV_OBJ_FLAG_CLICKABLE);
    return sp;
}

void ui_account_onboard(void)
{
    lv_obj_t *kb;
    lv_obj_t *col = ui_screen_create(&s_root, &kb);
    s_onboarding = true;

    ui_title(col, "EchoLink Account");
    ui_label(col,
             "Enter the callsign and password you use with EchoLink. The callsign must already be validated "
             "at echolink.org.",
             UI_FONT_SMALL, UI_COLOR_MUTED);
    ui_button(col, "Web access", UI_COLOR_PANEL, web_clicked, NULL);
    build_fields(col, kb);
    spacer(col);
    ui_button(col, "Continue", UI_COLOR_GO, save_clicked, NULL);
    ui_web_hint_update(ui_label(col, "", UI_FONT_SMALL, UI_COLOR_MUTED));
    lv_screen_load(s_root);
}

void ui_account_edit(void)
{
    if (s_root) return;
    lv_obj_t *kb;
    lv_obj_t *col = ui_layout_create(lv_layer_top(), &s_root, &kb);
    s_onboarding = false;

    ui_title(col, "EchoLink Account");
    ui_label(col, "Changes take effect right away: the device logs in to the directory again.", UI_FONT_SMALL,
             UI_COLOR_MUTED);
    ui_button(col, "Web access", UI_COLOR_PANEL, web_clicked, NULL);
    build_fields(col, kb);
    spacer(col);
    ui_button(col, LV_SYMBOL_SAVE "  Save", UI_COLOR_GO, save_clicked, NULL);
    ui_button(col, "Release notes", UI_COLOR_PANEL, notes_clicked, NULL);
#if OTA_SUPPORTED
    build_ota(col);
#endif
    ui_button(col, "Cancel", UI_COLOR_PANEL, cancel_clicked, NULL);
}
