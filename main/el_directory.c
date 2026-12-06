#include "el_directory.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>
#include <time.h>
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
#include "server_list.h"
#include "settings.h"

static const char *TAG = "el_dir";

#define DIR_PORT          "5200"
#define REFRESH_MS        (5 * 60 * 1000)
#define LIST_REFRESH_MS   (15 * 60 * 1000)
#define IO_TIMEOUT_S      15
#define LIST_MAX_BYTES    (2 * 1024 * 1024)

#if EL_LOW_MEMORY
// No PSRAM: the list (some 6,500 stations, 400 KB of text) can't be held, so
// it is parsed as it arrives into compact records, at most DIR_MAX of them.
// el_dir_lookup() finds a station past those by reading the list again, an
// unknown incoming caller is looked up in the background (it keeps calling),
// and both are remembered in a small cache of full records.
#define DIR_MAX     1024
#define CACHE_MAX   8
#define MISS_HOLD_MS (60 * 1000)

typedef struct {
    char call[16];
    uint32_t node : 31;
    uint32_t busy : 1;
    uint32_t ip;
} dir_rec_t;
#endif

static SemaphoreHandle_t s_lock;       // guards the station list
static SemaphoreHandle_t s_io_lock;    // one directory transaction at a time
static TaskHandle_t s_task;
#if EL_LOW_MEMORY
static dir_rec_t *s_list;
static size_t s_total;                 // stations in the directory
static el_station_t s_cache[CACHE_MAX];
static size_t s_cache_n, s_cache_next;
static volatile uint32_t s_scan_ip;    // an incoming caller to look up
static uint32_t s_miss_ip;
static TickType_t s_miss_at;
#else
static el_station_t *s_list;
#endif
static size_t s_count;
static volatile el_dir_status_t s_want = EL_DIR_ONLINE;
static volatile el_dir_status_t s_status = EL_DIR_OFFLINE;
static volatile bool s_logged_in;
static volatile bool s_relogin;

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
    size_t got = 0;
    int fd = dir_connect();
    if (fd >= 0) {
        if (send_all(fd, "s", 1)) {
            for (;;) {
                int n = recv(fd, buf + got, LIST_MAX_BYTES - got, 0);
                if (n <= 0) break;
                got += n;
                if (got >= LIST_MAX_BYTES) break;
                if (got >= 4 && !memcmp(buf + got - 4, "+++", 3)) break;
                if (got >= 3 && !memcmp(buf + got - 3, "+++", 3)) break;
            }
        }
        close(fd);
    }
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
    // A fetch: the new table, and nodes for the server list's first snapshot.
    dir_rec_t *list;
    size_t n, total;
    el_station_t *snap;
    size_t snap_n;
    // A lookup: the station wanted, by callsign, node or address.
    const char *want_call;
    uint32_t want_node, want_ip;
    el_station_t found;
    bool hit;
} dir_parse_t;

// Both guarded by s_io_lock.
static dir_parse_t s_parse;
static char s_rx[1024];

static void keep_snapshot(dir_parse_t *ps, const el_station_t *st)
{
    server_type_t t = server_list_type(st->call);
    if (t == SERVER_OTHER) return;
    if (ps->snap_n < SERVER_LIST_MAX) {
        ps->snap[ps->snap_n++] = *st;
        return;
    }
    // Full: a conference displaces a link or repeater, a link a repeater.
    for (size_t i = 0; i < ps->snap_n; i++) {
        if (server_list_type(ps->snap[i].call) > t) {
            ps->snap[i] = *st;
            return;
        }
    }
}

static void station_done(dir_parse_t *ps, const char *ip)
{
    if (!strcmp(ps->call, ".")) return;
    ps->records++;
    if (!strcmp(ps->call, " ")) {
        ESP_LOGW(TAG, "server: %s", ps->data);
        return;
    }
    el_station_t st = {0};
    strlcpy(st.call, ps->call, sizeof(st.call));
    parse_data(&st, ps->data);
    st.node = strtoul(ps->id, NULL, 10);
    st.ip = inet_addr(ip);

    if (ps->list) {
        ps->total++;
        if (ps->n < DIR_MAX) {
            dir_rec_t *r = &ps->list[ps->n++];
            strlcpy(r->call, st.call, sizeof(r->call));
            r->node = st.node;
            r->busy = st.busy;
            r->ip = st.ip;
        }
        if (ps->snap) keep_snapshot(ps, &st);
    } else if (!ps->hit) {
        bool match = ps->want_call ? call_eq(st.call, ps->want_call)
                     : ps->want_node ? st.node == ps->want_node
                                     : st.ip == ps->want_ip;
        if (match) {
            ps->found = st;
            ps->hit = true;
        }
    }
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

// Reads the list from the directory into `ps`, which says what to keep.
// Returns whether it arrived whole, or (looking up) the station was found.
static bool read_list(dir_parse_t *ps)
{
    ps->state = P_HEADER;
    ps->records = ps->field = 0;
    ps->len = 0;
    int fd = dir_connect();
    if (fd < 0) return false;
    if (send_all(fd, "s", 1)) {
        while (ps->state < P_DONE && !ps->hit) {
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
    return ps->hit || ps->state == P_DONE;
}

esp_err_t el_dir_fetch_list(void)
{
    dir_parse_t *ps = &s_parse;
    dir_rec_t *list = heap_caps_malloc(DIR_MAX * sizeof(*list), MALLOC_CAP_LARGE);
    el_station_t *snap = server_list_wants_directory()
                             ? heap_caps_malloc(SERVER_LIST_MAX * sizeof(*snap), MALLOC_CAP_LARGE)
                             : NULL;
    if (!list) {
        free(snap);
        return ESP_ERR_NO_MEM;
    }

    xSemaphoreTake(s_io_lock, portMAX_DELAY);
    memset(ps, 0, sizeof(*ps));
    ps->list = list;
    ps->snap = snap;
    bool ok = read_list(ps);
    size_t n = ps->n, total = ps->total, snap_n = ps->snap_n;
    ps->list = NULL;
    ps->snap = NULL;
    xSemaphoreGive(s_io_lock);

    if (!ok || !n) {
        free(list);
        free(snap);
        ESP_LOGE(TAG, "station list fetch failed");
        return ESP_FAIL;
    }
    if (snap) {
        server_list_on_directory(snap, snap_n);
        free(snap);
    }
    // Most of the list is spare when the directory is quiet.
    dir_rec_t *fit = n < DIR_MAX ? heap_caps_realloc(list, n * sizeof(*list), MALLOC_CAP_LARGE) : NULL;
    if (fit) list = fit;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    free(s_list);
    s_list = list;
    s_count = n;
    s_total = total;
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "station list: %u entries, %u kept", (unsigned)total, (unsigned)n);
    return ESP_OK;
}

static void cache_put(const el_station_t *st)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_cache[s_cache_next] = *st;
    s_cache_next = (s_cache_next + 1) % CACHE_MAX;
    if (s_cache_n < CACHE_MAX) s_cache_n++;
    xSemaphoreGive(s_lock);
}

// Reads the whole list again for one station; see DIR_MAX.
static bool scan(const char *call, uint32_t node, uint32_t ip, el_station_t *out)
{
    dir_parse_t *ps = &s_parse;
    xSemaphoreTake(s_io_lock, portMAX_DELAY);
    memset(ps, 0, sizeof(*ps));
    ps->want_call = call;
    ps->want_node = node;
    ps->want_ip = ip;
    read_list(ps);
    bool hit = ps->hit;
    if (hit) *out = ps->found;
    xSemaphoreGive(s_io_lock);
    if (hit) cache_put(out);
    return hit;
}
#endif

static void dir_task(void *arg)
{
    TickType_t next_login = 0, next_list = 0;
    el_dir_status_t attempted = EL_DIR_OFFLINE;
    bool retry = false;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000));
        if (!net_wifi_has_ip()) continue;
#if EL_LOW_MEMORY
        uint32_t scan_ip = s_scan_ip;
        if (scan_ip) {
            el_station_t st;
            if (!scan(NULL, 0, scan_ip, &st)) {
                s_miss_ip = scan_ip;
                s_miss_at = xTaskGetTickCount();
            }
            s_scan_ip = 0;
        }
#endif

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
        if (s_logged_in && (!s_count || (int32_t)(now - next_list) >= 0)) {
            next_list = now + pdMS_TO_TICKS(el_dir_fetch_list() == ESP_OK ? LIST_REFRESH_MS : 60 * 1000);
        }
    }
}

void el_dir_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_io_lock = xSemaphoreCreateMutex();
    // Roomy: the first list also writes the server snapshot (stdio + FAT).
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
static void from_rec(const dir_rec_t *r, el_station_t *out)
{
    memset(out, 0, sizeof(*out));
    strlcpy(out->call, r->call, sizeof(out->call));
    out->node = r->node;
    out->busy = r->busy;
    out->ip = r->ip;
}

bool el_dir_find(const char *query, el_station_t *out)
{
    bool by_node = is_digits(query);
    uint32_t node = by_node ? strtoul(query, NULL, 10) : 0;
    bool found = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    // The cache first: its records are whole.
    for (size_t i = 0; i < s_cache_n && !found; i++) {
        if (by_node ? s_cache[i].node == node : call_eq(s_cache[i].call, query)) {
            *out = s_cache[i];
            found = true;
        }
    }
    for (size_t i = 0; i < s_count && !found; i++) {
        if (by_node ? s_list[i].node == node : call_eq(s_list[i].call, query)) {
            from_rec(&s_list[i], out);
            found = true;
        }
    }
    xSemaphoreGive(s_lock);
    return found;
}

bool el_dir_find_ip(uint32_t ip, el_station_t *out)
{
    bool found = false, partial;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_cache_n && !found; i++) {
        if (s_cache[i].ip == ip) {
            *out = s_cache[i];
            found = true;
        }
    }
    for (size_t i = 0; i < s_count && !found; i++) {
        if (s_list[i].ip == ip) {
            from_rec(&s_list[i], out);
            found = true;
        }
    }
    partial = s_total > s_count;
    xSemaphoreGive(s_lock);
    // Not kept: look it up in the background, without asking again for an
    // address just found missing.
    if (!found && partial && s_task && !s_scan_ip &&
        (ip != s_miss_ip || xTaskGetTickCount() - s_miss_at > pdMS_TO_TICKS(MISS_HOLD_MS))) {
        s_scan_ip = ip;
        xTaskNotifyGive(s_task);
    }
    return found;
}

bool el_dir_lookup(const char *query, el_station_t *out)
{
    if (el_dir_find(query, out)) return true;
    if (s_total <= s_count) return false;
    bool by_node = is_digits(query);
    return scan(by_node ? NULL : query, by_node ? strtoul(query, NULL, 10) : 0, 0, out);
}

void el_dir_print(const char *filter, int max)
{
    int shown = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_count && shown < max; i++) {
        const dir_rec_t *r = &s_list[i];
        if (filter && *filter && !strcasestr(r->call, filter)) continue;
        printf("%7lu  %-12s %s\n", (unsigned long)r->node, r->call, r->busy ? "BUSY" : "ON");
        shown++;
    }
    size_t kept = s_count, total = s_total;
    xSemaphoreGive(s_lock);
    printf("(%d shown, %u of %u in directory kept)\n", shown, (unsigned)kept, (unsigned)total);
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
#endif
