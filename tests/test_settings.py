"""Settings fields, compiled on the host against an in-memory NVS."""

import unittest

from host_harness import COMMON, header, implementation, run_c


NVS = r"""
#define CONFIG_EL_CALLSIGN ""
#define CONFIG_EL_PASSWORD ""
#define CONFIG_EL_NAME ""
#define CONFIG_EL_LOCATION ""
#define CONFIG_EL_DIRECTORY_SERVER "servers.echolink.org"
#define CONFIG_EL_WIFI_SSID ""
#define CONFIG_EL_WIFI_PASSWORD ""
typedef int nvs_handle_t;
enum { NVS_READONLY, NVS_READWRITE };
#define ESP_ERR_NVS_NO_FREE_PAGES 0x1100
#define ESP_ERR_NVS_NEW_VERSION_FOUND 0x1101
static struct { char key[16]; uint8_t u8; } nvs_u8s[32];
static int nvs_u8_count;
static esp_err_t nvs_flash_init(void) { return ESP_OK; }
static esp_err_t nvs_flash_erase(void) { return ESP_OK; }
static esp_err_t nvs_open(const char *ns, int mode, nvs_handle_t *h) { *h = 1; return ESP_OK; }
static void nvs_close(nvs_handle_t h) {}
static esp_err_t nvs_commit(nvs_handle_t h) { return ESP_OK; }
static esp_err_t nvs_get_str(nvs_handle_t h, const char *k, char *out, size_t *len) { return ESP_ERR_NOT_FOUND; }
static esp_err_t nvs_set_str(nvs_handle_t h, const char *k, const char *v) { return ESP_OK; }
static esp_err_t nvs_get_u8(nvs_handle_t h, const char *k, uint8_t *out) {
    for (int i = 0; i < nvs_u8_count; i++) if (!strcmp(nvs_u8s[i].key, k)) { *out = nvs_u8s[i].u8; return ESP_OK; }
    return ESP_ERR_NOT_FOUND;
}
static esp_err_t nvs_set_u8(nvs_handle_t h, const char *k, uint8_t v) {
    for (int i = 0; i < nvs_u8_count; i++) if (!strcmp(nvs_u8s[i].key, k)) { nvs_u8s[i].u8 = v; return ESP_OK; }
    strcpy(nvs_u8s[nvs_u8_count].key, k);
    nvs_u8s[nvs_u8_count++].u8 = v;
    return ESP_OK;
}
"""


def run_settings(body):
    run_c(COMMON + header("main/settings.h") + NVS + implementation("main/settings.c") + body)


class SettingsTests(unittest.TestCase):
    def test_vibrate_default_names_and_round_trip(self):
        run_settings(r"""
int main(void) {
    assert(settings_load() == ESP_OK);
    assert(g_settings.vibrate == VIBRATE_MEDIUM);
    const char *names[] = {"off", "light", "medium", "strong"};
    for (int i = 0; i < 4; i++) {
        assert(settings_set("vibrate", names[i]) == ESP_OK && g_settings.vibrate == i);
        assert(!strcmp(settings_vibrate_name(i), names[i]));
        assert(settings_save() == ESP_OK);
        g_settings.vibrate = VIBRATE_MEDIUM;
        assert(settings_load() == ESP_OK && g_settings.vibrate == i);
    }
    assert(settings_set("vibrate", "Strong") == ESP_OK && g_settings.vibrate == VIBRATE_STRONG);
    return 0;
}
""")

    def test_vibrate_rejects_unknown_values_and_repairs_stored_ones(self):
        run_settings(r"""
int main(void) {
    assert(settings_load() == ESP_OK);
    assert(settings_set("vibrate", "light") == ESP_OK);
    assert(settings_set("vibrate", "loud") == ESP_ERR_INVALID_ARG);
    assert(settings_set("vibrate", "4") == ESP_ERR_INVALID_ARG);
    assert(settings_set("vibrate", "") == ESP_ERR_INVALID_ARG);
    assert(g_settings.vibrate == VIBRATE_LIGHT);
    nvs_set_u8(1, "vibrate", 9);
    assert(settings_load() == ESP_OK && g_settings.vibrate == VIBRATE_MEDIUM);
    assert(!strcmp(settings_vibrate_name(9), "medium"));
    return 0;
}
""")


if __name__ == "__main__":
    unittest.main()
