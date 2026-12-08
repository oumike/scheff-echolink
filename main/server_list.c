#include "server_list.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "wear_levelling.h"
#include "file_store.h"
#include "mem_caps.h"
#include "sdcard.h"
#include "xml.h"

static const char *TAG = "servers";

#define MOUNT_POINT    "/data"
#define PARTITION      "storage"
#define FILE_MAX_BYTES (2 * 1024 * 1024)

static SemaphoreHandle_t s_lock;
static server_entry_t *s_list;
static size_t s_count, s_cap;
static bool s_mounted;
// Where the two files live: the "storage" partition, or the SD card when the
// partition table has none (installed by bmorcelli's Launcher, whose table we
// run under). With neither, the list is kept in RAM only.
static const char *s_path = SERVER_LIST_PATH;
static const char *s_default_path = SERVER_LIST_DEFAULT_PATH;

#define SD_DIR          SDCARD_MOUNT "/echolink"
#define SD_PATH         SD_DIR "/echolink-servers.xml"
#define SD_DEFAULT_PATH SD_DIR "/echolink-default-servers.xml"
static void (*s_changed_cb)(void);

static const char *const TYPE_NAMES[] = {"conference", "link", "repeater", "other"};

// ---- helpers ---------------------------------------------------------------

static bool file_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

// Callsign without the "*...*" conference decoration, for sorting.
static const char *sort_key(const char *call)
{
    while (*call == '*') call++;
    return call;
}

static int entry_cmp(const void *a, const void *b)
{
    const server_entry_t *x = a, *y = b;
    int c = strcasecmp(sort_key(x->call), sort_key(y->call));
    return c ? c : strcmp(x->call, y->call);
}

char server_list_bucket(const char *call)
{
    call = sort_key(call);
    char c = toupper((unsigned char)*call);
    return (c >= 'A' && c <= 'Z') ? c : '#';
}

static server_type_t type_from_call(const char *call)
{
    size_t n = strlen(call);
    if (call[0] == '*') return SERVER_CONFERENCE;
    if (n > 2 && call[n - 2] == '-' && toupper((unsigned char)call[n - 1]) == 'L') return SERVER_LINK;
    if (n > 2 && call[n - 2] == '-' && toupper((unsigned char)call[n - 1]) == 'R') return SERVER_REPEATER;
    return SERVER_OTHER;
}

static server_type_t type_from_name(const char *name)
{
    for (int i = 0; i < 4; i++) {
        if (!strcmp(name, TYPE_NAMES[i])) return i;
    }
    return SERVER_OTHER;
}

typedef struct {
    server_entry_t *v;
    size_t n, cap;
} vec_t;

static bool vec_reserve(vec_t *vec, size_t n)
{
    if (n <= vec->cap) return true;
#ifdef SERVER_LIST_MAX
    if (n > SERVER_LIST_MAX) return false;
    size_t cap = vec->cap ? vec->cap : 32;
    while (cap < n) cap *= 2;
    if (cap > SERVER_LIST_MAX) cap = SERVER_LIST_MAX;
#else
    size_t cap = vec->cap ? vec->cap : 256;
    while (cap < n) cap *= 2;
#endif
    server_entry_t *p = heap_caps_realloc(vec->v, cap * sizeof(*p), MALLOC_CAP_LARGE);
    if (!p) return false;
    vec->v = p;
    vec->cap = cap;
    return true;
}

static bool reserve(size_t n)
{
    vec_t vec = {s_list, s_count, s_cap};
    if (!vec_reserve(&vec, n)) return false;
    s_list = vec.v;
    s_cap = vec.cap;
    return true;
}

static void notify_changed(void)
{
    if (s_changed_cb) s_changed_cb();
}

// ---- XML -------------------------------------------------------------------

static char *xml_escape(char *out, const char *s)
{
    for (; *s; s++) {
        const char *entity;
        switch (*s) {
        case '&': entity = "&amp;"; break;
        case '<': entity = "&lt;"; break;
        case '>': entity = "&gt;"; break;
        case '"': entity = "&quot;"; break;
        case '\'': entity = "&apos;"; break;
        default:
            // Directory text is Latin-1-ish; keep the file valid UTF-8 by
            // dropping anything outside printable ASCII.
            if ((unsigned char)*s >= 0x20 && (unsigned char)*s < 0x7f) *out++ = *s;
            continue;
        }
        size_t len = strlen(entity);
        memcpy(out, entity, len);
        out += len;
    }
    *out = 0;
    return out;
}

static esp_err_t write_server_entry(server_list_write_cb_t write, void *ctx, const server_entry_t *entry)
{
    ESP_RETURN_ON_FALSE(entry->type >= SERVER_CONFERENCE && entry->type <= SERVER_OTHER &&
                        strnlen(entry->call, sizeof(entry->call)) < sizeof(entry->call) &&
                        strnlen(entry->desc, sizeof(entry->desc)) < sizeof(entry->desc) &&
                        strnlen(entry->host, sizeof(entry->host)) < sizeof(entry->host),
                        ESP_ERR_INVALID_ARG, TAG, "invalid server entry");
    // Every string byte expands to at most six bytes; fixed fields fit in 192.
    char line[6 * (sizeof(entry->call) + sizeof(entry->desc) + sizeof(entry->host)) + 192];
    char *out = line;
    out += snprintf(out, sizeof(line), "  <server call=\"");
    out = xml_escape(out, entry->call);
    out += snprintf(out, sizeof(line) - (out - line), "\" node=\"%lu\" type=\"%s\" desc=\"",
                    (unsigned long)entry->node, TYPE_NAMES[entry->type]);
    out = xml_escape(out, entry->desc);
    char ip[16] = "";
    if (entry->ip) inet_ntop(AF_INET, &entry->ip, ip, sizeof(ip));
    out += snprintf(out, sizeof(line) - (out - line), "\" ip=\"%s\" host=\"", ip);
    out = xml_escape(out, entry->host);
    out += snprintf(out, sizeof(line) - (out - line), "\"%s%s/>\n",
                    entry->manual ? " manual=\"true\"" : "", entry->favorite ? " favorite=\"true\"" : "");
    return write(ctx, line, out - line);
}

static esp_err_t parse_server(void *ctx, const char **attributes)
{
    vec_t *out = ctx;
    server_entry_t entry = {0};
    if (xml_copy_attribute(attributes, "call", entry.call, sizeof(entry.call)) != 1 || !entry.call[0] ||
        xml_copy_attribute(attributes, "desc", entry.desc, sizeof(entry.desc)) < 0 ||
        xml_copy_attribute(attributes, "host", entry.host, sizeof(entry.host)) < 0) {
        return ESP_ERR_INVALID_ARG;
    }
    const char *value = xml_attribute(attributes, "node");
    if (value) {
        char *end;
        errno = 0;
        unsigned long node = strtoul(value, &end, 10);
        if (!isdigit((unsigned char)*value) || *end || errno || node > UINT32_MAX) return ESP_ERR_INVALID_ARG;
        entry.node = node;
    }
    value = xml_attribute(attributes, "ip");
    if (value && *value) {
        struct in_addr address;
        if (!inet_aton(value, &address)) return ESP_ERR_INVALID_ARG;
        entry.ip = address.s_addr;
    }
    value = xml_attribute(attributes, "type");
    entry.type = value ? type_from_name(value) : type_from_call(entry.call);
    value = xml_attribute(attributes, "manual");
    if (value && strcmp(value, "true") && strcmp(value, "false")) return ESP_ERR_INVALID_ARG;
    entry.manual = value && !strcmp(value, "true");
    value = xml_attribute(attributes, "favorite");
    if (value && strcmp(value, "true") && strcmp(value, "false")) return ESP_ERR_INVALID_ARG;
    entry.favorite = value && !strcmp(value, "true");
    if (!vec_reserve(out, out->n + 1)) return ESP_ERR_NO_MEM;
    out->v[out->n++] = entry;
    return ESP_OK;
}

static esp_err_t parse_xml(const char *buf, vec_t *out, bool *backup)
{
    out->n = 0;
    xml_document_t document;
    esp_err_t err = xml_read(buf, parse_server, out, &document);
    if (err != ESP_OK) return err;
    if (backup) *backup = document.backup;
    if (out->n > 1) qsort(out->v, out->n, sizeof(*out->v), entry_cmp);
    return ESP_OK;
}

static esp_err_t read_file(const char *path, char **out, size_t *len)
{
    return file_store_read_text(path, FILE_MAX_BYTES, out, len);
}

// Replaces the in-memory list with the contents of `path`. Call with s_lock.
static esp_err_t load_file(const char *path)
{
    char *buf;
    size_t len;
    esp_err_t err = read_file(path, &buf, &len);
    if (err != ESP_OK) return err;
    vec_t vec = {0};
    err = parse_xml(buf, &vec, NULL);
    free(buf);
    if (err != ESP_OK) {
        free(vec.v);
        return err;
    }
    free(s_list);
    s_list = vec.v;
    s_cap = vec.cap;
    s_count = vec.n;
    ESP_LOGI(TAG, "loaded %u entries from %s", (unsigned)s_count, path);
    return err;
}

typedef struct {
    const server_entry_t *entries;
    size_t count;
} server_xml_t;

static esp_err_t server_file_write(void *ctx, const char *data, size_t len)
{
    return fwrite(data, 1, len, ctx) == len ? ESP_OK : ESP_FAIL;
}

static esp_err_t write_server_file(FILE *f, void *ctx)
{
    const server_xml_t *data = ctx;
    char when[32] = "";
    time_t now = time(NULL);
    if (now > 1700000000) {
        struct tm tm;
        strftime(when, sizeof(when), "%Y-%m-%dT%H:%M:%SZ", gmtime_r(&now, &tm));
    }
    fprintf(f, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    fprintf(f, "<echolink-servers version=\"1\" generated=\"%s\">\n", when);
    for (size_t i = 0; i < data->count; i++) {
        esp_err_t err = write_server_entry(server_file_write, f, &data->entries[i]);
        if (err != ESP_OK) return err;
    }
    fprintf(f, "</echolink-servers>\n");
    return ferror(f) ? ESP_FAIL : ESP_OK;
}

static esp_err_t save_list(const char *path, const server_entry_t *entries, size_t count)
{
    server_xml_t data = {.entries = entries, .count = count};
    esp_err_t err = file_store_write(path, write_server_file, &data);
    if (err == ESP_OK) ESP_LOGI(TAG, "saved %u entries to %s", (unsigned)count, path);
    return err;
}

static esp_err_t save_file(const char *path)
{
    if (!s_mounted) return ESP_ERR_INVALID_STATE;
    return save_list(path, s_list, s_count);
}

// ---- public ----------------------------------------------------------------

esp_err_t server_list_init(void)
{
    s_lock = xSemaphoreCreateMutex();

    esp_vfs_fat_mount_config_t mcfg = {
        .format_if_mount_failed = true,
        .max_files = 4,
        .allocation_unit_size = CONFIG_WL_SECTOR_SIZE,
    };
    wl_handle_t wl;
    esp_err_t mount_err = esp_vfs_fat_spiflash_mount_rw_wl(MOUNT_POINT, PARTITION, &mcfg, &wl);
    if (mount_err != ESP_OK) {
        ESP_LOGW(TAG, "no \"" PARTITION "\" partition (%s); trying the SD card", esp_err_to_name(mount_err));
        if (sdcard_mount() != ESP_OK) {
            ESP_LOGW(TAG, "no SD card either: the server list lives in RAM until reboot");
            return ESP_OK;
        }
        mkdir(SD_DIR, 0775);
        s_path = SD_PATH;
        s_default_path = SD_DEFAULT_PATH;
    }
    s_mounted = true;

    esp_err_t default_recovery = file_store_recover(s_default_path);
    esp_err_t working_recovery = file_store_recover(s_path);
    if (default_recovery != ESP_OK || working_recovery != ESP_OK) {
        ESP_LOGE(TAG, "server list recovery failed");
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = load_file(s_path);
    if (err == ESP_ERR_NOT_FOUND && load_file(s_default_path) == ESP_OK) {
        save_file(s_path);
    } else if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) {
        ESP_LOGE(TAG, "%s unreadable: %s", s_path, esp_err_to_name(err));
    }
    xSemaphoreGive(s_lock);

    if (!s_count) ESP_LOGI(TAG, "no server list yet; it is created on the first directory download");
    return ESP_OK;
}

bool server_list_wants_directory(void)
{
    return !(s_mounted && file_exists(s_default_path));
}

server_type_t server_list_type(const char *call)
{
    return type_from_call(call);
}

// Keeps any manual or favorite entries (made or restored before the first
// download); returns how many.
static size_t keep_manual(void)
{
    size_t kept = 0;
    for (size_t i = 0; i < s_count; i++) {
        if (s_list[i].manual || s_list[i].favorite) s_list[kept++] = s_list[i];
    }
    s_count = kept;
    return kept;
}

static bool kept_has(size_t kept, const char *call)
{
    for (size_t i = 0; i < kept; i++) {
        if (!strcasecmp(s_list[i].call, call)) return true;
    }
    return false;
}

static void add_station(const el_station_t *st, server_type_t t)
{
    server_entry_t *e = &s_list[s_count++];
    memset(e, 0, sizeof(*e));
    strlcpy(e->call, st->call, sizeof(e->call));
    strlcpy(e->desc, st->desc, sizeof(e->desc));
    e->node = st->node;
    e->ip = st->ip;
    e->type = t;
}

// Sorts and saves the list just filled from the directory. Called with s_lock
// held; releases it.
static void finish_directory(size_t kept, size_t stations)
{
    qsort(s_list, s_count, sizeof(*s_list), entry_cmp);
    size_t nodes = s_count - kept;
    ESP_LOGI(TAG, "directory: %u stations, %u conferences/links/repeaters", (unsigned)stations, (unsigned)nodes);
    if (!nodes) {
        // Don't freeze an empty snapshot as the default; try the next list.
        xSemaphoreGive(s_lock);
        return;
    }

    // The default holds the directory snapshot only; manual entries live in
    // the working copy.
    if (!kept) {
        save_file(s_default_path);
    } else {
        server_entry_t *all = s_list;
        size_t all_count = s_count;
        server_entry_t *snap = heap_caps_malloc(all_count * sizeof(*snap), MALLOC_CAP_LARGE);
        if (snap) {
            size_t n = 0;
            for (size_t i = 0; i < all_count; i++) {
                if (!all[i].manual) snap[n++] = all[i];
            }
            s_list = snap;
            s_count = n;
            save_file(s_default_path);
            s_list = all;
            s_count = all_count;
            free(snap);
        }
    }
    save_file(s_path);
    xSemaphoreGive(s_lock);
    notify_changed();
}

void server_list_on_directory(const el_station_t *stations, size_t count)
{
    if (!server_list_wants_directory()) return;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t kept = keep_manual();
    for (size_t i = 0; i < count; i++) {
        server_type_t t = type_from_call(stations[i].call);
        if (t == SERVER_OTHER) continue;  // individual stations
        if (kept_has(kept, stations[i].call)) continue;
        if (!reserve(s_count + 1)) break;
        add_station(&stations[i], t);
    }
    finish_directory(kept, count);
}

#if EL_LOW_MEMORY
// Reads the station file (el_station_t records) twice: once to count the
// conferences, links and repeaters, then to keep as many as fit, in that
// order of preference. One allocation, sized up front, so the list doesn't
// need a doubling realloc in a nearly full heap.
void server_list_on_directory_file(const char *path)
{
    if (!server_list_wants_directory()) return;
    FILE *f = fopen(path, "rb");
    if (!f) return;

    el_station_t chunk[8];
    size_t got, stations = 0, have[SERVER_OTHER] = {0};
    while ((got = fread(chunk, sizeof(chunk[0]), 8, f)) > 0) {
        for (size_t i = 0; i < got; i++) {
            server_type_t t = type_from_call(chunk[i].call);
            if (t != SERVER_OTHER) have[t]++;
        }
        stations += got;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t kept = keep_manual();
    size_t want = have[SERVER_CONFERENCE] + have[SERVER_LINK] + have[SERVER_REPEATER];
    if (want > SERVER_LIST_MAX - kept) want = SERVER_LIST_MAX - kept;
    // Shrink the list until it fits in what the heap has left.
    while (want && !reserve(kept + want)) want = want * 3 / 4;

    size_t quota[SERVER_OTHER];
    size_t left = want;
    for (int t = SERVER_CONFERENCE; t < SERVER_OTHER; t++) {
        quota[t] = have[t] < left ? have[t] : left;
        left -= quota[t];
    }
    rewind(f);
    while (want && (got = fread(chunk, sizeof(chunk[0]), 8, f)) > 0) {
        for (size_t i = 0; i < got; i++) {
            server_type_t t = type_from_call(chunk[i].call);
            if (t == SERVER_OTHER || !quota[t] || kept_has(kept, chunk[i].call)) continue;
            quota[t]--;
            add_station(&chunk[i], t);
        }
    }
    fclose(f);
    finish_directory(kept, stations);
}
#endif

size_t server_list_count(void)
{
    return s_count;
}

size_t server_list_get_bucket_from(char bucket, size_t skip, server_entry_t *out, size_t max)
{
    size_t n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_count && n < max; i++) {
        bool match = bucket == SERVER_BUCKET_FAVORITES ? s_list[i].favorite
                                                       : server_list_bucket(s_list[i].call) == bucket;
        if (!match) continue;
        if (skip) skip--;
        else out[n++] = s_list[i];
    }
    xSemaphoreGive(s_lock);
    return n;
}

size_t server_list_get_bucket(char bucket, server_entry_t *out, size_t max)
{
    return server_list_get_bucket_from(bucket, 0, out, max);
}

size_t server_list_search(const char *query, server_entry_t *out, size_t max)
{
    return server_list_search_from(query, 0, out, max);
}

static bool all_digits(const char *s)
{
    bool digits = *s != 0;
    for (; *s; s++) digits = digits && isdigit((unsigned char)*s);
    return digits;
}

static bool search_match(const char *call, const char *desc, uint32_t node, const char *query, bool digits)
{
    if (strcasestr(call, query) || strcasestr(desc, query)) return true;
    if (!digits || !node) return false;
    char n[12];
    snprintf(n, sizeof(n), "%lu", (unsigned long)node);
    return !strncmp(n, query, strlen(query));
}

size_t server_list_search_from(const char *query, size_t skip, server_entry_t *out, size_t max)
{
    bool digits = all_digits(query);
    size_t n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_count && n < max; i++) {
        const server_entry_t *e = &s_list[i];
        if (!search_match(e->call, e->desc, e->node, query, digits)) continue;
        if (skip) skip--;
        else out[n++] = *e;
    }
    xSemaphoreGive(s_lock);
    return n;
}

// Whether `call` is in the list. Call with s_lock; the list is sorted.
static bool saved_locked(const char *call)
{
    const char *key = sort_key(call);
    size_t lo = 0, hi = s_count;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (strcasecmp(sort_key(s_list[mid].call), key) < 0) lo = mid + 1;
        else hi = mid;
    }
    for (; lo < s_count && !strcasecmp(sort_key(s_list[lo].call), key); lo++) {
        if (!strcasecmp(s_list[lo].call, call)) return true;
    }
    return false;
}

static void entry_from_station(const el_station_t *st, server_entry_t *e)
{
    memset(e, 0, sizeof(*e));
    strlcpy(e->call, st->call, sizeof(e->call));
    strlcpy(e->desc, st->desc, sizeof(e->desc));
    e->node = st->node;
    e->ip = st->ip;
    e->type = type_from_call(e->call);
}

void server_browse_start(server_browse_t *b, char bucket, const char *query)
{
    memset(b, 0, sizeof(*b));
    b->bucket = bucket;
    if (query) strlcpy(b->query, query, sizeof(b->query));
}

typedef struct {
    server_browse_t *b;
    server_entry_t *out;
    size_t n, max;
    bool digits;
} browse_fill_t;

static bool browse_station(const el_station_t *st, size_t index, void *ctx)
{
    browse_fill_t *f = ctx;
    server_browse_t *b = f->b;
    if (f->n >= f->max) return false;
    b->dir_pos = index + 1;
    bool match = b->query[0] ? search_match(st->call, st->desc, st->node, b->query, f->digits)
                             : server_list_bucket(st->call) == b->bucket;
    if (!match || !strcmp(st->call, " ") || !strcmp(st->call, ".")) return true;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool saved = saved_locked(st->call);
    xSemaphoreGive(s_lock);
    if (!saved) entry_from_station(st, &f->out[f->n++]);
    return f->n < f->max;
}

size_t server_browse_next(server_browse_t *b, server_entry_t *out, size_t max)
{
    size_t n = 0;
    if (!b->list_done) {
        n = b->query[0] ? server_list_search_from(b->query, b->list_pos, out, max)
                        : server_list_get_bucket_from(b->bucket, b->list_pos, out, max);
        b->list_pos += n;
        if (n < max) b->list_done = true;
    }
    // Favorites are all in the list; everything else continues into the
    // stations the directory has online.
    if (n < max && b->list_done && b->bucket != SERVER_BUCKET_FAVORITES) {
        browse_fill_t f = {.b = b, .out = out, .n = n, .max = max, .digits = all_digits(b->query)};
        el_dir_each(b->dir_pos, browse_station, &f);
        n = f.n;
    }
    return n;
}

size_t server_list_backup_count(void)
{
    size_t n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_count; i++) n += s_list[i].favorite || s_list[i].manual;
    xSemaphoreGive(s_lock);
    return n;
}

size_t server_list_favorite_count(void)
{
    size_t n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_count; i++) n += s_list[i].favorite;
    xSemaphoreGive(s_lock);
    return n;
}

static server_entry_t *find_entry(const vec_t *vec, const char *call)
{
    for (size_t i = 0; i < vec->n; i++) {
        if (!strcasecmp(vec->v[i].call, call)) return &vec->v[i];
    }
    return NULL;
}

bool server_list_get(const char *call, server_entry_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    server_entry_t *e = find_entry(&(vec_t){s_list, s_count, s_cap}, call);
    if (e) *out = *e;
    xSemaphoreGive(s_lock);
    return e != NULL;
}

// Publish edits only after their replacement file is safely on disk.
static esp_err_t commit_list_locked(vec_t *next)
{
    esp_err_t err = save_list(s_path, next->v, next->n);
    if (err == ESP_OK) {
        free(s_list);
        s_list = next->v;
        s_count = next->n;
        s_cap = next->cap;
        next->v = NULL;
    }
    return err;
}

static void remove_at(server_entry_t *e)
{
    memmove(e, e + 1, (s_list + s_count - (e + 1)) * sizeof(*e));
    s_count--;
}

// Edits are made in place and undone if the save fails: a copy of the whole
// list doesn't fit in internal RAM on the low-memory boards.
esp_err_t server_list_put(const char *orig_call, const server_entry_t *entry)
{
    ESP_RETURN_ON_FALSE(s_mounted, ESP_ERR_INVALID_STATE, TAG, "storage not mounted");
    ESP_RETURN_ON_FALSE(entry && entry->call[0] && strnlen(entry->call, sizeof(entry->call)) < sizeof(entry->call),
                        ESP_ERR_INVALID_ARG, TAG, "invalid callsign");

    xSemaphoreTake(s_lock, portMAX_DELAY);
    vec_t cur = {s_list, s_count, s_cap};
    server_entry_t *slot = orig_call && orig_call[0] ? find_entry(&cur, orig_call) : NULL;
    bool is_new = !slot;
    server_entry_t *same = find_entry(&cur, entry->call);
    // Renaming onto another callsign replaces it without keeping duplicates.
    bool dropped = slot && same && same != slot;
    server_entry_t dropped_entry = {0}, old = {0};
    if (!slot) slot = same;
    bool had_slot = slot != NULL;
    esp_err_t err = ESP_OK;
    if (had_slot) {
        old = *slot;
    } else {
#ifdef SERVER_LIST_MAX
        if (s_count >= SERVER_LIST_MAX) {
            ESP_LOGW(TAG, "list full (%d entries)", SERVER_LIST_MAX);
            err = ESP_ERR_NO_MEM;
        }
#endif
        if (err == ESP_OK && !reserve(s_count + 1)) err = ESP_ERR_NO_MEM;
    }
    if (err == ESP_OK) {
        if (dropped) {
            dropped_entry = *same;
            size_t at = slot - s_list;
            remove_at(same);
            if (same < s_list + at) at--;
            slot = &s_list[at];
        }
        if (!slot) slot = &s_list[s_count++];
        bool was_manual = !is_new && old.manual;
        *slot = *entry;
        slot->manual = is_new || was_manual || entry->manual;
        if (slot->type == SERVER_OTHER) slot->type = type_from_call(slot->call);
        qsort(s_list, s_count, sizeof(*s_list), entry_cmp);
        err = save_file(s_path);
        if (err != ESP_OK) {
            cur = (vec_t){s_list, s_count, s_cap};
            server_entry_t *e = find_entry(&cur, entry->call);
            if (had_slot) *e = old;
            else remove_at(e);
            if (dropped) s_list[s_count++] = dropped_entry;
            qsort(s_list, s_count, sizeof(*s_list), entry_cmp);
        }
    }
    xSemaphoreGive(s_lock);
    if (err == ESP_OK) notify_changed();
    return err;
}

// Drops plain directory entries (not favorite or manual), from the end of the
// list, until `extra` more fit under SERVER_LIST_MAX. Call with s_lock.
static bool make_room_locked(size_t extra)
{
#ifdef SERVER_LIST_MAX
    for (size_t i = s_count; i-- > 0 && s_count + extra > SERVER_LIST_MAX;) {
        if (s_list[i].manual || s_list[i].favorite) continue;
        memmove(&s_list[i], &s_list[i + 1], (s_count - i - 1) * sizeof(*s_list));
        s_count--;
    }
    if (s_count + extra > SERVER_LIST_MAX) return false;
#endif
    return !extra || reserve(s_count + extra);
}

esp_err_t server_list_set_favorite(const char *call, bool favorite)
{
    ESP_RETURN_ON_FALSE(s_mounted, ESP_ERR_INVALID_STATE, TAG, "storage not mounted");
    // A station from the directory that isn't in the list yet is added to it.
    // Looked up first: the directory lock is never taken under ours.
    el_station_t st;
    bool from_dir = favorite && el_dir_lookup(call, &st);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    // In place, undone if the save fails: a copy of the whole list doesn't fit
    // in internal RAM on the low-memory boards.
    server_entry_t *e = find_entry(&(vec_t){s_list, s_count, s_cap}, call);
    esp_err_t err = ESP_ERR_NOT_FOUND;
    if (e) {
        bool was = e->favorite;
        e->favorite = favorite;
        err = was == favorite ? ESP_OK : save_file(s_path);
        if (err != ESP_OK) e->favorite = was;
    } else if (from_dir) {
        err = make_room_locked(1) ? ESP_OK : ESP_ERR_NO_MEM;
        if (err == ESP_OK) {
            server_entry_t entry;
            entry_from_station(&st, &entry);
            entry.favorite = true;
            s_list[s_count++] = entry;
            qsort(s_list, s_count, sizeof(*s_list), entry_cmp);
            err = save_file(s_path);
            if (err != ESP_OK) {
                server_entry_t *added = find_entry(&(vec_t){s_list, s_count, s_cap}, entry.call);
                memmove(added, added + 1, (s_list + s_count - (added + 1)) * sizeof(*added));
                s_count--;
            }
        }
    }
    xSemaphoreGive(s_lock);
    if (err == ESP_OK) notify_changed();
    return err;
}

esp_err_t server_list_delete(const char *call)
{
    ESP_RETURN_ON_FALSE(s_mounted, ESP_ERR_INVALID_STATE, TAG, "storage not mounted");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    server_entry_t *e = find_entry(&(vec_t){s_list, s_count, s_cap}, call);
    esp_err_t err = ESP_ERR_NOT_FOUND;
    if (e) {
        server_entry_t removed = *e;
        size_t at = e - s_list;
        remove_at(e);
        err = save_file(s_path);
        if (err != ESP_OK) {
            memmove(&s_list[at + 1], &s_list[at], (s_count - at) * sizeof(*s_list));
            s_list[at] = removed;
            s_count++;
        }
    }
    xSemaphoreGive(s_lock);
    if (err == ESP_OK) notify_changed();
    return err;
}

// A backup holds only favorites and manual entries, so restoring one merges
// it into the list: its stations become favorites (manual ones with their
// saved details), missing ones are added, and nothing else is removed. Done
// in place, as there is no room for a copy on the low-memory boards; if the
// save fails, the merged list is saved with the next change.
static esp_err_t merge_locked(const vec_t *in)
{
    vec_t cur = {s_list, s_count, s_cap};
    size_t extra = 0;
    for (size_t i = 0; i < in->n; i++) extra += !find_entry(&cur, in->v[i].call);
    if (!make_room_locked(extra)) return ESP_ERR_NO_MEM;
    for (size_t i = 0; i < in->n; i++) {
        const server_entry_t *src = &in->v[i];
        cur = (vec_t){s_list, s_count, s_cap};
        server_entry_t *e = find_entry(&cur, src->call);
        if (!e) {
            s_list[s_count] = *src;
            if (s_list[s_count].type == SERVER_OTHER) s_list[s_count].type = type_from_call(src->call);
            s_count++;
            continue;
        }
        if (src->manual) {
            bool favorite = e->favorite;
            *e = *src;
            if (e->type == SERVER_OTHER) e->type = type_from_call(e->call);
            e->favorite = favorite || src->favorite;
        } else {
            e->favorite = e->favorite || src->favorite;
        }
    }
    qsort(s_list, s_count, sizeof(*s_list), entry_cmp);
    return save_file(s_path);
}

esp_err_t server_list_import_buffer(const char *xml, size_t *count)
{
    ESP_RETURN_ON_FALSE(s_mounted, ESP_ERR_INVALID_STATE, TAG, "storage not mounted");
    vec_t vec = {0};
    bool backup = false;
    esp_err_t err = parse_xml(xml, &vec, &backup);
    // A complete backup may intentionally contain an empty server list. Old
    // server-list XML still needs at least one entry to avoid accidental wipes.
    if (err == ESP_OK && !vec.n && !backup) err = ESP_ERR_NOT_FOUND;
    if (err != ESP_OK) {
        free(vec.v);
        return err;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (backup) {
        err = merge_locked(&vec);
        free(vec.v);
        vec.v = NULL;
    } else {
        err = commit_list_locked(&vec);
    }
    xSemaphoreGive(s_lock);
    if (err != ESP_OK) {
        free(vec.v);
        return err;
    }
    if (count) *count = vec.n;
    ESP_LOGI(TAG, "imported %u entries", (unsigned)vec.n);
    notify_changed();
    return err;
}

esp_err_t server_list_import_file(const char *path, size_t *count)
{
    ESP_RETURN_ON_FALSE(s_mounted, ESP_ERR_INVALID_STATE, TAG, "storage not mounted");
    char *buf;
    size_t len;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = read_file(path, &buf, &len);
    xSemaphoreGive(s_lock);
    if (err != ESP_OK) return err;
    err = server_list_import_buffer(buf, count);
    free(buf);
    return err;
}

esp_err_t server_list_export_file(const char *path)
{
    ESP_RETURN_ON_FALSE(s_mounted, ESP_ERR_INVALID_STATE, TAG, "storage not mounted");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = save_file(path);
    xSemaphoreGive(s_lock);
    return err;
}

// Backups keep what the directory can't give back: favorites and servers
// added by hand.
static bool backed_up(const server_entry_t *e)
{
    return e->favorite || e->manual;
}

esp_err_t server_list_export_entries(server_list_write_cb_t write, void *ctx)
{
    ESP_RETURN_ON_FALSE(s_mounted, ESP_ERR_INVALID_STATE, TAG, "storage not mounted");
    ESP_RETURN_ON_FALSE(write, ESP_ERR_INVALID_ARG, TAG, "missing backup writer");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t count = s_count;
#if EL_LOW_MEMORY
    // No room for a copy of the list in internal RAM: write it under the
    // lock, as save_file() does.
    esp_err_t err = ESP_OK;
    for (size_t i = 0; i < count && err == ESP_OK; i++) {
        if (backed_up(&s_list[i])) err = write_server_entry(write, ctx, &s_list[i]);
    }
    xSemaphoreGive(s_lock);
    return err;
#else
    size_t n = 0;
    for (size_t i = 0; i < count; i++) n += backed_up(&s_list[i]);
    server_entry_t *snapshot = n ? heap_caps_malloc(n * sizeof(*snapshot), MALLOC_CAP_LARGE) : NULL;
    if (snapshot) {
        n = 0;
        for (size_t i = 0; i < count; i++) {
            if (backed_up(&s_list[i])) snapshot[n++] = s_list[i];
        }
    }
    count = n;
    xSemaphoreGive(s_lock);
    ESP_RETURN_ON_FALSE(!count || snapshot, ESP_ERR_NO_MEM, TAG, "allocate backup snapshot");
    esp_err_t err = ESP_OK;
    for (size_t i = 0; i < count && err == ESP_OK; i++) err = write_server_entry(write, ctx, &snapshot[i]);
    free(snapshot);
    return err;
#endif
}

void server_list_set_changed_cb(void (*cb)(void))
{
    s_changed_cb = cb;
}
