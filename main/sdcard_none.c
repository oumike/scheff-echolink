// Boards without a microSD slot: there is never a card to mount.
#include "sdcard.h"

esp_err_t sdcard_mount(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

bool sdcard_mounted(void)
{
    return false;
}
