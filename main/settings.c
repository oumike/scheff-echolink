#include "settings.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#define NS "echolink"

settings_t g_settings;

typedef enum { F_STR, F_BOOL, F_U8, F_VIBRATE } ftype_t;

typedef struct {
    const char *key;
    ftype_t type;
    size_t off;
    size_t size;
    bool secret;
} field_t;

#define STR(k, secret) {#k, F_STR, offsetof(settings_t, k), sizeof(((settings_t *)0)->k), secret}
static const field_t FIELDS[] = {
    STR(callsign, false),
    STR(password, true),
    STR(name, false),
    STR(location, false),
    STR(dir_server, false),
    STR(wifi_ssid, false),
    STR(wifi_pass, true),
    {"accept_incoming", F_BOOL, offsetof(settings_t, accept_incoming), 1, false},
    {"volume", F_U8, offsetof(settings_t, volume), 1, false},
    {"mic_gain", F_U8, offsetof(settings_t, mic_gain), 1, false},
    {"vibrate", F_VIBRATE, offsetof(settings_t, vibrate), 1, false},
};

static const char *const VIBRATE_NAMES[] = {"off", "light", "medium", "strong"};

const char *settings_vibrate_name(uint8_t v)
{
    return VIBRATE_NAMES[v <= VIBRATE_STRONG ? v : VIBRATE_MEDIUM];
}

bool settings_vibrate_parse(const char *name, uint8_t *out)
{
    for (uint8_t i = 0; i <= VIBRATE_STRONG; i++) {
        if (!strcasecmp(name, VIBRATE_NAMES[i])) {
            *out = i;
            return true;
        }
    }
    return false;
}
#define NFIELDS (sizeof(FIELDS) / sizeof(FIELDS[0]))

// NVS keys are limited to 15 chars; all of ours fit.

static void set_defaults(settings_t *s)
{
    memset(s, 0, sizeof(*s));
    strlcpy(s->callsign, CONFIG_EL_CALLSIGN, sizeof(s->callsign));
    strlcpy(s->password, CONFIG_EL_PASSWORD, sizeof(s->password));
    strlcpy(s->name, CONFIG_EL_NAME, sizeof(s->name));
    strlcpy(s->location, CONFIG_EL_LOCATION, sizeof(s->location));
    strlcpy(s->dir_server, CONFIG_EL_DIRECTORY_SERVER, sizeof(s->dir_server));
    strlcpy(s->wifi_ssid, CONFIG_EL_WIFI_SSID, sizeof(s->wifi_ssid));
    strlcpy(s->wifi_pass, CONFIG_EL_WIFI_PASSWORD, sizeof(s->wifi_pass));
#ifdef CONFIG_EL_ACCEPT_INCOMING
    s->accept_incoming = true;
#endif
    s->volume = 70;
    s->mic_gain = 30;
    s->vibrate = VIBRATE_MEDIUM;
}

static void upcase(char *s)
{
    for (; *s; s++) *s = toupper((unsigned char)*s);
}

esp_err_t settings_load(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    if (err != ESP_OK) return err;

    set_defaults(&g_settings);
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return ESP_OK;  // first boot
    for (size_t i = 0; i < NFIELDS; i++) {
        const field_t *f = &FIELDS[i];
        void *p = (char *)&g_settings + f->off;
        if (f->type == F_STR) {
            size_t len = f->size;
            nvs_get_str(h, f->key, p, &len);
        } else {
            nvs_get_u8(h, f->key, p);
        }
    }
    nvs_close(h);
    upcase(g_settings.callsign);
    if (g_settings.vibrate > VIBRATE_STRONG) g_settings.vibrate = VIBRATE_MEDIUM;
    return ESP_OK;
}

esp_err_t settings_save(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    for (size_t i = 0; i < NFIELDS && err == ESP_OK; i++) {
        const field_t *f = &FIELDS[i];
        const void *p = (const char *)&g_settings + f->off;
        err = f->type == F_STR ? nvs_set_str(h, f->key, p) : nvs_set_u8(h, f->key, *(const uint8_t *)p);
    }
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

esp_err_t settings_set(const char *key, const char *value)
{
    for (size_t i = 0; i < NFIELDS; i++) {
        const field_t *f = &FIELDS[i];
        if (strcmp(f->key, key) != 0) continue;
        void *p = (char *)&g_settings + f->off;
        switch (f->type) {
        case F_STR:
            if (strlen(value) >= f->size) return ESP_ERR_INVALID_ARG;
            strlcpy(p, value, f->size);
            if (p == g_settings.callsign) upcase(g_settings.callsign);
            return ESP_OK;
        case F_BOOL:
            *(bool *)p = !strcmp(value, "1") || !strcasecmp(value, "on") ||
                         !strcasecmp(value, "true") || !strcasecmp(value, "yes");
            return ESP_OK;
        case F_U8: {
            char *end;
            long v = strtol(value, &end, 10);
            if (*end || v < 0 || v > 255) return ESP_ERR_INVALID_ARG;
            *(uint8_t *)p = v;
            return ESP_OK;
        }
        case F_VIBRATE:
            return settings_vibrate_parse(value, p) ? ESP_OK : ESP_ERR_INVALID_ARG;
        }
    }
    return ESP_ERR_NOT_FOUND;
}

void settings_print(void)
{
    for (size_t i = 0; i < NFIELDS; i++) {
        const field_t *f = &FIELDS[i];
        const void *p = (const char *)&g_settings + f->off;
        switch (f->type) {
        case F_STR:
            printf("  %-16s %s\n", f->key, f->secret ? (*(const char *)p ? "********" : "(unset)") : (const char *)p);
            break;
        case F_BOOL:
            printf("  %-16s %s\n", f->key, *(const bool *)p ? "on" : "off");
            break;
        case F_U8:
            printf("  %-16s %u\n", f->key, *(const uint8_t *)p);
            break;
        case F_VIBRATE:
            printf("  %-16s %s\n", f->key, settings_vibrate_name(*(const uint8_t *)p));
            break;
        }
    }
}
