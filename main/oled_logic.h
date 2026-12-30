#pragma once

// Timing rules for the Waveshare LR1121 OLED UI. Pure C so the host tests can
// run them; every time is a millisecond tick and survives wraparound.

#include <stdbool.h>
#include <stdint.h>

typedef enum { BTN_NONE, BTN_SHORT, BTN_LONG } btn_event_t;

typedef struct { bool down; bool long_sent; bool swallowed; uint32_t since; } btn_t;

btn_event_t btn_poll(btn_t *b, bool down, uint32_t now_ms);
void btn_swallow(btn_t *b);

typedef struct { bool known; int last_level; int idle_level; uint32_t since; } pwr_key_t;

void pwr_key_init(pwr_key_t *k, int level, uint32_t now_ms);
bool pwr_key_down(pwr_key_t *k, int level, uint32_t now_ms);

typedef struct { bool lit; bool forced_off; uint32_t button_at; bool rx; uint32_t rx_end; } oled_saver_t;

void oled_saver_init(oled_saver_t *s, uint32_t now_ms);
void oled_saver_button(oled_saver_t *s, uint32_t now_ms);
void oled_saver_receiving(oled_saver_t *s, bool receiving, uint32_t now_ms);
void oled_saver_force_off(oled_saver_t *s);
bool oled_saver_lit(oled_saver_t *s, uint32_t now_ms);

typedef struct { bool down; uint32_t since; bool fired; } wifi_fallback_t;

bool wifi_fallback_poll(wifi_fallback_t *w, bool onboarded, bool has_ip, uint32_t now_ms);

typedef struct { bool held; uint32_t since; bool fired; } combo_t;

bool combo_poll(combo_t *c, bool menu_down, bool boot_down, uint32_t now_ms);
bool combo_engaged(const combo_t *c);

#include <stddef.h>

size_t fav_select(size_t index, size_t count);

typedef enum { PTT_IDLE_NONE, PTT_IDLE_CALL, PTT_IDLE_NO_FAVORITES, PTT_IDLE_OFFLINE } ptt_idle_t;

ptt_idle_t ptt_idle_action(size_t fav_count, bool logged_in);

typedef struct { bool open; uint32_t since; } confirm_t;

void confirm_open(confirm_t *c, uint32_t now_ms);
bool confirm_press(confirm_t *c, uint32_t now_ms);
void confirm_poll(confirm_t *c, bool connected, uint32_t now_ms);

// Which page the OLED shows. A live QSO always shows Home, even with the
// setup hotspot up, so it can be seen and hung up.
typedef enum { OLED_VIEW_HOME, OLED_VIEW_SETUP, OLED_VIEW_INFO } oled_view_t;

oled_view_t oled_view(bool info, bool onboarded, bool hotspot, bool qso_active);
bool oled_menu_acts(bool onboarded, bool hotspot, bool qso_active);
