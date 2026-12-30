// Placeholder OLED UI so the Waveshare LR1121 target links; the real one
// replaces it.
#include "ui.h"

#include "lvgl.h"
#include "display.h"
#include "ptt.h"

void ui_start(void)
{
    display_lock();
    lv_obj_t *label = lv_label_create(lv_screen_active());
    lv_label_set_text(label, "Scheff EchoLink");
    lv_obj_center(label);
    display_unlock();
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
}

void ptt_button_start(void)
{
}
