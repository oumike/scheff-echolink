#include "el_directory.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "lwip/inet.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "mem_caps.h"
#include "net_wifi.h"
#include "sdcard.h"
#include "server_list.h"
#include "settings.h"

static const char *TAG = "el_dir";

#define DIR_PORT          "5200"
#define REFRESH_MS        (5 * 60 * 1000)
#define LIST_REFRESH_MS   (15 * 60 * 1000)
#define IO_TIMEOUT_S      15
#define LIST_MAX_BYTES    (2 * 1024 * 1024)

#if EL_LOW_MEMORY
// No PSRAM: the list (some 6,500 stations) doesn't fit in RAM, so it is parsed
// as it arrives into a file of el_station_t records, on the microSD card if
// there is one or the "storage" partition, and lookups read through the file.
// The partition is flash, so it is rewritten less often.
#define STATIONS_SD      SDCARD_MOUNT "/echolink/stations.bin"
#define STATIONS_FLASH   "/data/stations.bin"
#define FLASH_REFRESH_MS (60 * 60 * 1000)
#define CACHE_MAX        8
#define MISS_HOLD_MS     (60 * 1000)
#endif

static SemaphoreHandle_t s_lock;       // guards the station list
static SemaphoreHandle_t s_io_lock;    // one directory transaction at a time
static TaskHandle_t s_task;
#if EL_LOW_MEMORY
static const char *s_file;             // the station file, once written
static size_t s_total;                 // records in it
static el_station_t s_cache[CACHE_MAX];
static size_t s_cache_n, s_cache_next;
static uint32_t s_miss_ip;
static TickType_t s_miss_at;
#else
static el_station_t *s_list;
static size_t s_count;
#endif
// Station-list download progress, read by the UI without a lock.
static volatile bool s_fetching;
static volatile size_t s_fetch_done, s_fetch_total;
static volatile el_dir_status_t s_want = EL_DIR_ONLINE;
static volatile el_dir_status_t s_status = EL_DIR_OFFLINE;
static volatile bool s_logged_in;
static volatile bool s_relogin;

static void fetch_begin(void)
{
    s_fetch_done = s_fetch_total = 0;
    s_fetching = true;
}

bool el_dir_fetch_progress(size_t *done, size_t *total)
{
    if (!s_fetching) return false;
    *done = s_fetch_done;
    *total = s_fetch_total;
    return true;
}

static int dir_connect(void)
{
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM};
    struct addrinfo *res = NULL;
    int err = getaddrinfo(g_settings.dir_server, DIR_PORT, &hints, &res);
    if (err != 0 || !res) {
        ESP_LOGE(TAG, "DNS lookup for %s failed (%d)", g_settings.dir_server, err);
        return -1;
    }
    // servers.echolink.org resolves to several hosts; try them in order.
    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, 0);
        if (fd < 0) continue;
        struct timeval tv = {.tv_sec = IO_TIMEOUT_S};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) ESP_LOGE(TAG, "could not connect to %s:%s", g_settings.dir_server, DIR_PORT);
    return fd;
}

static bool send_all(int fd, const char *buf, size_t len)
{
    while (len) {
        int n = send(fd, buf, len, 0);
        if (n <= 0) return false;
        buf += n;
        len -= n;
    }
    return true;
}

esp_err_t el_dir_login(el_dir_status_t status)
{
    if (!g_settings.callsign[0] || !g_settings.password[0]) {
        ESP_LOGW(TAG, "callsign/password not set; use 'set callsign ...' and 'set password ...'");
        return ESP_ERR_INVALID_STATE;
    }

    // "l" CALL 0xAC 0xAC PASSWORD CR STATUS CR LOCATION CR
    char tstr[6] = "00:00";
    time_t now = time(NULL);
    struct tm tm;
    if (now > 1700000000) strftime(tstr, sizeof(tstr), "%H:%M", localtime_r(&now, &tm));
    const char *st = status == EL_DIR_OFFLINE ? "OFF-V3.40" : status == EL_DIR_BUSY ? "BUSY3.40(" : "ONLINE3.38(";
    char cmd[256];
    int len = snprintf(cmd, sizeof(cmd), "l%s\xac\xac%s\r%s%s%s\r%s\r", g_settings.callsign, g_settings.password, st,
                       status == EL_DIR_OFFLINE ? "" : tstr, status == EL_DIR_OFFLINE ? "" : ")", g_settings.location);
    if (len <= 0 || len >= sizeof(cmd)) return ESP_ERR_INVALID_SIZE;

    xSemaphoreTake(s_io_lock, portMAX_DELAY);
    esp_err_t ret = ESP_FAIL;
    int fd = dir_connect();
    if (fd >= 0) {
        char resp[64] = {0};
        int got = 0;
        if (send_all(fd, cmd, len)) {
            while (got < sizeof(resp) - 1) {
                int n = recv(fd, resp + got, sizeof(resp) - 1 - got, 0);
                if (n <= 0) break;
                got += n;
                if (got >= 2) break;
            }
        }
        close(fd);
        if (got >= 2 && memcmp(resp, "OK", 2) == 0) {
            ret = ESP_OK;
        } else {
            for (int i = 0; i < got; i++) if (!isprint((unsigned char)resp[i])) resp[i] = ' ';
            ESP_LOGE(TAG, "login rejected: \"%s\"", got ? resp : "(no reply)");
        }
    }
    xSemaphoreGive(s_io_lock);

    if (ret == ESP_OK) {
        s_status = status;
        s_logged_in = status != EL_DIR_OFFLINE;
        ESP_LOGI(TAG, "registered as %s (%s)", g_settings.callsign,
                 status == EL_DIR_OFFLINE ? "offline" : status == EL_DIR_BUSY ? "busy" : "online");
    }
    return ret;
}

static bool is_digits(const char *s)
{
    if (!*s) return false;
    for (; *s; s++) if (!isdigit((unsigned char)*s)) return false;
    return true;
}

// Compare callsigns ignoring case and the "*...*" conference decoration.
static bool call_eq(const char *a, const char *b)
{
    while (*a == '*') a++;
    while (*b == '*') b++;
    size_t la = strlen(a), lb = strlen(b);
    while (la && a[la - 1] == '*') la--;
    while (lb && b[lb - 1] == '*') lb--;
    return la == lb && strncasecmp(a, b, la) == 0;
}

// Parse "description [ON 12:34]" style data lines.
static void parse_data(el_station_t *st, char *data)
{
    char *br = strrchr(data, '[');
    if (br) {
        st->busy = strstr(br, "BUSY") != NULL;
        char *end = strchr(br, ']');
        if (end && end - br >= 6) {
            memcpy(st->time, end - 5, 5);
            st->time[5] = 0;
        }
        *br = 0;
    }
    size_t n = strlen(data);
    while (n && data[n - 1] == ' ') data[--n] = 0;
    strlcpy(st->desc, data, sizeof(st->desc));
}

#if !EL_LOW_MEMORY
// Response to "s": "@@@\n" COUNT "\n" then COUNT x {call, data, id, ip} lines,
// terminated by "+++". Entries with call "." are padding; call " " carries a
// server message instead of a station.
// Returns the next '\n'-terminated line (NUL-terminated in place, trailing
// '\r' stripped), or NULL if no complete line remains. Empty lines are kept,
// since every record is exactly four lines.
static char *next_line(char **p, char *end)
{
    char *nl = memchr(*p, '\n', end - *p);
    if (!nl) return NULL;
    char *line = *p;
    *nl = 0;
    if (nl > line && nl[-1] == '\r') nl[-1] = 0;
    *p = nl + 1;
    return line;
}

static size_t parse_list(char *buf, size_t len, el_station_t **out)
{
    *out = NULL;
    char *p = buf, *end = buf + len;
    char *hdr = next_line(&p, end);
    if (!hdr || strcmp(hdr, "@@@") != 0) {
        ESP_LOGE(TAG, "bad list header");
        return 0;
    }
    char *line = next_line(&p, end);
    char *count_end = NULL;
    errno = 0;
    unsigned long count = line ? strtoul(line, &count_end, 10) : 0;
    if (!line || !isdigit((unsigned char)*line) || *count_end || errno || !count || count > len / 4) {
        ESP_LOGE(TAG, "invalid list count");
        return 0;
    }

    el_station_t *list = heap_caps_calloc(count, sizeof(el_station_t), MALLOC_CAP_LARGE);
    if (!list) return 0;
    size_t n = 0, records = 0;
    while (records < count) {
        char *call = next_line(&p, end);
        char *data = next_line(&p, end);
        char *id = next_line(&p, end);
        char *ip = next_line(&p, end);
        if (!call || !data || !id || !ip) goto incomplete;
        if (!strcmp(call, ".")) continue;
        records++;
        if (!strcmp(call, " ")) {
            ESP_LOGW(TAG, "server: %s", data);
            continue;
        }
        el_station_t *st = &list[n++];
        strlcpy(st->call, call, sizeof(st->call));
        parse_data(st, data);
        st->node = strtoul(id, NULL, 10);
        st->ip = inet_addr(ip);
    }
    if (end - p < 3 || memcmp(p, "+++", 3)) goto incomplete;
    p += 3;
    while (p < end) {
        if (*p != '\r' && *p != '\n') goto incomplete;
        p++;
    }
    *out = list;
    return n;

incomplete:
    ESP_LOGE(TAG, "incomplete station list");
    free(list);
    return 0;
}

esp_err_t el_dir_fetch_list(void)
{
    char *buf = heap_caps_malloc(LIST_MAX_BYTES + 1, MALLOC_CAP_LARGE);
    if (!buf) return ESP_ERR_NO_MEM;

    xSemaphoreTake(s_io_lock, portMAX_DELAY);
    size_t got = 0, lines = 0;
    fetch_begin();
    int fd = dir_connect();
    if (fd >= 0) {
        if (send_all(fd, "s", 1)) {
            for (;;) {
                int n = recv(fd, buf + got, LIST_MAX_BYTES - got, 0);
                if (n <= 0) break;
                for (int i = 0; i < n; i++) {
                    if (buf[got + i] != '\n') continue;
                    // "@@@", the count, then four lines a record.
                    if (++lines == 2) s_fetch_total = strtoul(buf + 4, NULL, 10);
                    else if (lines > 2 && !((lines - 2) % 4)) s_fetch_done = (lines - 2) / 4;
                }
                got += n;
                if (got >= LIST_MAX_BYTES) break;
                if (got >= 4 && !memcmp(buf + got - 4, "+++", 3)) break;
                if (got >= 3 && !memcmp(buf + got - 3, "+++", 3)) break;
            }
        }
        close(fd);
    }
    s_fetching = false;
    xSemaphoreGive(s_io_lock);

    el_station_t *list = NULL;
    size_t n = got ? parse_list(buf, got, &list) : 0;
    free(buf);
    if (!n) {
        free(list);
        ESP_LOGE(TAG, "station list fetch failed (%u bytes)", (unsigned)got);
        return ESP_FAIL;
    }

    // First download on this device: saves echolink-default-servers.xml.
    server_list_on_directory(list, n);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    free(s_list);
    s_list = list;
    s_count = n;
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "station list: %u entries", (unsigned)n);
    return ESP_OK;
}
#else
// The list is read a record at a time: "@@@", the count, then count records of
// four lines (as parse_list() above, which the PSRAM boards use) and "+++".
typedef enum { P_HEADER, P_COUNT, P_RECORDS, P_TAIL, P_DONE, P_FAILED } parse_state_t;

typedef struct {
    parse_state_t state;
    unsigned long count, records;
    int field;
    char call[16];
    char data[96];
    char id[12];
    char line[160];
    size_t len;
    FILE *out;
    size_t total;
    bool write_failed;
} dir_parse_t;

// Both guarded by s_io_lock.
static dir_parse_t s_parse;
static char s_rx[1024];

static void station_done(dir_parse_t *ps, const char *ip)
{
    if (!strcmp(ps->call, ".")) return;
    ps->records++;
    s_fetch_done = ps->records;
    if (!strcmp(ps->call, " ")) {
        ESP_LOGW(TAG, "server: %s", ps->data);
        return;
    }
    el_station_t st = {0};
    strlcpy(st.call, ps->call, sizeof(st.call));
    parse_data(&st, ps->data);
    st.node = strtoul(ps->id, NULL, 10);
    st.ip = inet_addr(ip);
    if (fwrite(&st, sizeof(st), 1, ps->out) != 1) ps->write_failed = true;
    ps->total++;
}

static void parse_line(dir_parse_t *ps, char *line)
{
    switch (ps->state) {
    case P_HEADER:
        ps->state = strcmp(line, "@@@") ? P_FAILED : P_COUNT;
        break;
    case P_COUNT: {
        char *end = NULL;
        errno = 0;
        ps->count = strtoul(line, &end, 10);
        if (!isdigit((unsigned char)*line) || *end || errno || !ps->count) ps->state = P_FAILED;
        else ps->state = P_RECORDS;
        s_fetch_total = ps->count;
        break;
    }
    case P_RECORDS:
        switch (ps->field) {
        case 0: strlcpy(ps->call, line, sizeof(ps->call)); break;
        case 1: strlcpy(ps->data, line, sizeof(ps->data)); break;
        case 2: strlcpy(ps->id, line, sizeof(ps->id)); break;
        default: station_done(ps, line); break;
        }
        ps->field = (ps->field + 1) % 4;
        if (!ps->field && ps->records >= ps->count) ps->state = P_TAIL;
        break;
    case P_TAIL:
        ps->state = strncmp(line, "+++", 3) ? P_FAILED : P_DONE;
        break;
    default: break;
    }
}

// Reads the list from the directory into `ps`. Returns whether it arrived
// whole.
static bool read_list(dir_parse_t *ps)
{
    ps->state = P_HEADER;
    ps->records = ps->field = 0;
    ps->len = 0;
    int fd = dir_connect();
    if (fd < 0) return false;
    if (send_all(fd, "s", 1)) {
        while (ps->state < P_DONE && !ps->write_failed) {
            int got = recv(fd, s_rx, sizeof(s_rx), 0);
            if (got <= 0) break;
            for (int i = 0; i < got && ps->state < P_DONE; i++) {
                char c = s_rx[i];
                if (c != '\n') {
                    if (ps->len < sizeof(ps->line) - 1) ps->line[ps->len++] = c;
                    continue;
                }
                if (ps->len && ps->line[ps->len - 1] == '\r') ps->len--;
                ps->line[ps->len] = 0;
                ps->len = 0;
                parse_line(ps, ps->line);
            }
            // The directory may leave "+++" without a line end.
            if (ps->state == P_TAIL && ps->len >= 3 && !strncmp(ps->line, "+++", 3)) ps->state = P_DONE;
        }
    }
    close(fd);
    return ps->state == P_DONE && !ps->write_failed;
}

// The card if it's in (mounting it: nothing else does on a normal boot),
// else the partition.
static const char *stations_path(void)
{
    if (sdcard_mount() == ESP_OK) {
        mkdir(SDCARD_MOUNT "/echolink", 0775);
        return STATIONS_SD;
    }
    return STATIONS_FLASH;
}

static size_t file_records(const char *path)
{
    struct stat sb;
    return stat(path, &sb) == 0 ? (size_t)sb.st_size / sizeof(el_station_t) : 0;
}

// A station file left by an earlier boot.
static void stations_open_existing(void)
{
    const char *paths[] = {STATIONS_SD, STATIONS_FLASH};
    for (size_t i = 0; i < 2 && !s_file; i++) {
        size_t n = file_records(paths[i]);
        if (n) {
            s_file = paths[i];
            s_total = n;
            ESP_LOGI(TAG, "station list: %u entries in %s", (unsigned)n, s_file);
        }
    }
}

esp_err_t el_dir_fetch_list(void)
{
    const char *path = stations_path();
    char tmp[48];
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *out = fopen(tmp, "wb");
    if (!out) {
        ESP_LOGE(TAG, "can't write %s", tmp);
        return ESP_FAIL;
    }
    char *wbuf = malloc(2048);
    if (wbuf) setvbuf(out, wbuf, _IOFBF, 2048);

    dir_parse_t *ps = &s_parse;
    xSemaphoreTake(s_io_lock, portMAX_DELAY);
    memset(ps, 0, sizeof(*ps));
    ps->out = out;
    fetch_begin();
    bool ok = read_list(ps);
    s_fetching = false;
    size_t total = ps->total;
    ps->out = NULL;
    xSemaphoreGive(s_io_lock);

    ok = fclose(out) == 0 && ok && total;
    free(wbuf);
    if (!ok) {
        unlink(tmp);
        ESP_LOGE(TAG, "station list fetch failed");
        return ESP_FAIL;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    unlink(path);
    if (rename(tmp, path) == 0) {
        // A list on the other medium is now stale.
        if (s_file && strcmp(s_file, path)) unlink(s_file);
        s_file = path;
        s_total = total;
        s_cache_n = s_cache_next = 0;
    } else {
        ok = false;
    }
    xSemaphoreGive(s_lock);
    if (!ok) {
        ESP_LOGE(TAG, "can't replace %s", path);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "station list: %u entries in %s", (unsigned)total, path);
    // The server list's first snapshot reads the file just written, rather
    // than holding its nodes in RAM through the download.
    server_list_on_directory_file(path);
    return ESP_OK;
}

static void cache_put(const el_station_t *st)
{
    s_cache[s_cache_next] = *st;
    s_cache_next = (s_cache_next + 1) % CACHE_MAX;
    if (s_cache_n < CACHE_MAX) s_cache_n++;
}

typedef bool (*station_match_t)(const el_station_t *st, const void *ctx);

// Reads the station file, calling `match` on each record until it returns
// true. Holds s_lock, so the file isn't replaced underneath.
static bool file_scan(station_match_t match, const void *ctx, el_station_t *out)
{
    el_station_t chunk[8];
    bool found = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    FILE *f = s_file ? fopen(s_file, "rb") : NULL;
    if (f) {
        size_t n;
        while (!found && (n = fread(chunk, sizeof(chunk[0]), 8, f)) > 0) {
            for (size_t i = 0; i < n && !found; i++) {
                if (match(&chunk[i], ctx)) {
                    if (out) *out = chunk[i];
                    found = true;
                }
            }
        }
        fclose(f);
    }
    if (found && out) cache_put(out);
    xSemaphoreGive(s_lock);
    return found;
}
#endif

static void dir_task(void *arg)
{
    TickType_t next_login = 0, next_list = 0;
    el_dir_status_t attempted = EL_DIR_OFFLINE;
    bool retry = false;
#if EL_LOW_MEMORY
    bool sd_tried = false;
#endif
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000));
        if (!net_wifi_has_ip()) continue;

        TickType_t now = xTaskGetTickCount();
        bool relogin = s_relogin;
        if (relogin) s_relogin = false;
        el_dir_status_t want = s_want;
        if (relogin || want != attempted ||
            ((retry || want != EL_DIR_OFFLINE) && (int32_t)(now - next_login) >= 0)) {
            attempted = want;
            retry = el_dir_login(want) != ESP_OK;
            next_login = xTaskGetTickCount() + pdMS_TO_TICKS(retry ? 60 * 1000 : REFRESH_MS);
            if (retry && want != EL_DIR_OFFLINE) continue;
        }
#if EL_LOW_MEMORY
        // A list kept in flash because the card wasn't mounted yet moves to the
        // card once it is (one try; after that, the hourly refresh).
        if (!sd_tried && s_file && !strcmp(s_file, STATIONS_FLASH) && sdcard_mounted()) {
            sd_tried = true;
            next_list = now;
        }
        if (s_logged_in && (int32_t)(now - next_list) >= 0) {
            bool ok = el_dir_fetch_list() == ESP_OK;
            uint32_t every = s_file && !strcmp(s_file, STATIONS_FLASH) ? FLASH_REFRESH_MS : LIST_REFRESH_MS;
            next_list = now + pdMS_TO_TICKS(ok ? every : 60 * 1000);
        }
#else
        if (s_logged_in && (!s_count || (int32_t)(now - next_list) >= 0)) {
            next_list = now + pdMS_TO_TICKS(el_dir_fetch_list() == ESP_OK ? LIST_REFRESH_MS : 60 * 1000);
        }
#endif
    }
}

void el_dir_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_io_lock = xSemaphoreCreateMutex();
#if EL_LOW_MEMORY
    stations_open_existing();
#endif
    // Roomy: the list also writes the server snapshot (stdio + FAT).
    xTaskCreate(dir_task, "el_dir", 10240, NULL, 5, &s_task);
}

void el_dir_set_status(el_dir_status_t status)
{
    s_want = status;
    if (s_task) xTaskNotifyGive(s_task);
}

void el_dir_relogin(void)
{
    s_logged_in = false;
    s_relogin = true;
    if (s_task) xTaskNotifyGive(s_task);
}

el_dir_status_t el_dir_status(void)
{
    return s_status;
}

bool el_dir_logged_in(void)
{
    return s_logged_in;
}

size_t el_dir_count(void)
{
#if EL_LOW_MEMORY
    return s_total;
#else
    return s_count;
#endif
}

#if EL_LOW_MEMORY
typedef struct {
    const char *call;
    uint32_t node;
} station_query_t;

static bool match_query(const el_station_t *st, const void *ctx)
{
    const station_query_t *q = ctx;
    return q->call ? call_eq(st->call, q->call) : st->node == q->node;
}

static bool match_ip(const el_station_t *st, const void *ctx)
{
    return st->ip == *(const uint32_t *)ctx;
}

bool el_dir_find(const char *query, el_station_t *out)
{
    station_query_t q = {0};
    if (is_digits(query)) q.node = strtoul(query, NULL, 10);
    else q.call = query;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_cache_n; i++) {
        if (match_query(&s_cache[i], &q)) {
            *out = s_cache[i];
            xSemaphoreGive(s_lock);
            return true;
        }
    }
    xSemaphoreGive(s_lock);
    return file_scan(match_query, &q, out);
}

bool el_dir_find_ip(uint32_t ip, el_station_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_cache_n; i++) {
        if (s_cache[i].ip == ip) {
            *out = s_cache[i];
            xSemaphoreGive(s_lock);
            return true;
        }
    }
    // An unknown caller keeps calling: don't read the file for it every time.
    bool held = ip == s_miss_ip && xTaskGetTickCount() - s_miss_at < pdMS_TO_TICKS(MISS_HOLD_MS);
    xSemaphoreGive(s_lock);
    if (held) return false;
    if (file_scan(match_ip, &ip, out)) return true;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_miss_ip = ip;
    s_miss_at = xTaskGetTickCount();
    xSemaphoreGive(s_lock);
    return false;
}

bool el_dir_lookup(const char *query, el_station_t *out)
{
    return el_dir_find(query, out);
}

typedef struct {
    const char *filter;
    int max, shown;
} print_ctx_t;

static bool print_match(const el_station_t *st, const void *ctx)
{
    print_ctx_t *p = (print_ctx_t *)ctx;
    if (p->filter && *p->filter && !strcasestr(st->call, p->filter) && !strcasestr(st->desc, p->filter)) return false;
    printf("%7lu  %-12s %-4s %-5s  %s\n", (unsigned long)st->node, st->call, st->busy ? "BUSY" : "ON", st->time,
           st->desc);
    return ++p->shown >= p->max;
}

void el_dir_print(const char *filter, int max)
{
    print_ctx_t p = {.filter = filter, .max = max > 0 ? max : 1};
    file_scan(print_match, &p, NULL);
    printf("(%d shown, %u in directory)\n", p.shown, (unsigned)s_total);
}

void el_dir_each(size_t start, el_dir_each_cb_t cb, void *ctx)
{
    static el_station_t chunk[8];  // guarded by s_lock
    xSemaphoreTake(s_lock, portMAX_DELAY);
    FILE *f = s_file && start < s_total ? fopen(s_file, "rb") : NULL;
    if (f && fseek(f, (long)(start * sizeof(*chunk)), SEEK_SET) == 0) {
        size_t n, i = start;
        bool more = true;
        while (more && (n = fread(chunk, sizeof(*chunk), 8, f)) > 0) {
            for (size_t k = 0; k < n && more; k++, i++) more = cb(&chunk[k], i, ctx);
        }
    }
    if (f) fclose(f);
    xSemaphoreGive(s_lock);
}
#else
bool el_dir_find(const char *query, el_station_t *out)
{
    bool by_node = is_digits(query);
    uint32_t node = by_node ? strtoul(query, NULL, 10) : 0;
    bool found = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_count && !found; i++) {
        if (by_node ? s_list[i].node == node : call_eq(s_list[i].call, query)) {
            *out = s_list[i];
            found = true;
        }
    }
    xSemaphoreGive(s_lock);
    return found;
}

bool el_dir_find_ip(uint32_t ip, el_station_t *out)
{
    bool found = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_count && !found; i++) {
        if (s_list[i].ip == ip) {
            *out = s_list[i];
            found = true;
        }
    }
    xSemaphoreGive(s_lock);
    return found;
}

bool el_dir_lookup(const char *query, el_station_t *out)
{
    return el_dir_find(query, out);
}

void el_dir_print(const char *filter, int max)
{
    int shown = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_count && shown < max; i++) {
        const el_station_t *st = &s_list[i];
        if (filter && *filter && !strcasestr(st->call, filter) && !strcasestr(st->desc, filter)) continue;
        printf("%7lu  %-12s %-4s %-5s  %s\n", (unsigned long)st->node, st->call, st->busy ? "BUSY" : "ON",
               st->time, st->desc);
        shown++;
    }
    size_t total = s_count;
    xSemaphoreGive(s_lock);
    printf("(%d shown, %u in directory)\n", shown, (unsigned)total);
}

void el_dir_each(size_t start, el_dir_each_cb_t cb, void *ctx)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = start; i < s_count && cb(&s_list[i], i, ctx); i++) {
    }
    xSemaphoreGive(s_lock);
}
#endif
