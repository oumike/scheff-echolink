#pragma once

// Known EchoLink nodes (conferences, links, repeaters), kept as XML on the
// internal FAT partition:
//
//   /data/echolink-default-servers.xml  snapshot of the first directory list,
//                                       written once and never edited
//   /data/echolink-servers.xml          working copy the UI reads and edits,
//                                       created from the default
//
// File format:
//   <?xml version="1.0" encoding="UTF-8"?>
//   <echolink-servers version="1" generated="2026-09-26T18:00:00Z">
//     <server call="*ECHOTEST*" node="9999" type="conference"
//             desc="EchoLink Test Server" ip="1.2.3.4" host=""
//             favorite="true"/>
//   </echolink-servers>
//
// `ip` is the address last seen in the directory (EchoLink addresses change,
// so connects still resolve through the directory). `host` is an optional
// fixed hostname or IP entered by hand for a manual entry.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "el_directory.h"
#include "mem_caps.h"

#define SERVER_LIST_DEFAULT_PATH "/data/echolink-default-servers.xml"
#define SERVER_LIST_PATH         "/data/echolink-servers.xml"

#if EL_LOW_MEMORY
// Without PSRAM the list lives in internal RAM (144 bytes an entry, and edits
// copy it), so it holds at most this many entries. The first directory
// snapshot fills it with conferences first, then links, then repeaters, as
// many as the heap has room for.
#define SERVER_LIST_MAX 200
#endif

typedef enum {
    SERVER_CONFERENCE,
    SERVER_LINK,
    SERVER_REPEATER,
    SERVER_OTHER,
} server_type_t;

typedef struct {
    char call[16];
    char desc[48];
    char host[64];
    uint32_t node;
    uint32_t ip;  // network byte order, 0 if unknown
    server_type_t type;
    bool manual;
    bool favorite;
} server_entry_t;

// Mounts /data and loads the working list, creating it from the default if
// only the default exists. A missing list is not an error: the snapshot is
// taken on the first directory download.
esp_err_t server_list_init(void);

// Called with each fresh directory list. Writes the default snapshot (and
// working copy) the first time; later calls do nothing.
void server_list_on_directory(const el_station_t *stations, size_t count);
#if EL_LOW_MEMORY
// The same, from a file of el_station_t records (the low-memory directory).
void server_list_on_directory_file(const char *path);
#endif

size_t server_list_count(void);

// Whether server_list_on_directory() would use a directory list (the default
// snapshot isn't written yet), and the kind of node a callsign names.
bool server_list_wants_directory(void);
server_type_t server_list_type(const char *call);

// Bucket key for an entry or filter: 'A'..'Z', or '#' for callsigns that
// start with a digit. The leading "*" of a conference name is ignored.
char server_list_bucket(const char *call);

// Pseudo-bucket for server_list_get_bucket(): favorites only.
#define SERVER_BUCKET_FAVORITES '*'

// Copies up to `max` entries in bucket `bucket` (or all favorites, for
// SERVER_BUCKET_FAVORITES) into `out`, sorted. Returns the number copied.
size_t server_list_get_bucket(char bucket, server_entry_t *out, size_t max);

// Copies up to `max` entries whose callsign or description contains `query`
// (case-insensitive), or whose node number starts with it, into `out`.
size_t server_list_search(const char *query, server_entry_t *out, size_t max);

// As above, after skipping the first `skip` matches: lets callers page
// through the list without a buffer for every match.
size_t server_list_get_bucket_from(char bucket, size_t skip, server_entry_t *out, size_t max);
size_t server_list_search_from(const char *query, size_t skip, server_entry_t *out, size_t max);

// Pages through a letter (or favorites), or a search: the saved list first,
// then the stations the directory has online that aren't saved. Reads the
// directory a page at a time, so any number of stations can be listed.
typedef struct {
    char bucket;     // SERVER_BUCKET_FAVORITES, 'A'..'Z' or '#'; unused with a query
    char query[64];  // search text, or empty to list `bucket`
    size_t list_pos; // saved entries already returned
    size_t dir_pos;  // next directory record to read
    bool list_done;
} server_browse_t;

void server_browse_start(server_browse_t *b, char bucket, const char *query);
// Copies the next (up to) `max` entries into `out`; returns 0 at the end.
size_t server_browse_next(server_browse_t *b, server_entry_t *out, size_t max);

// Copies the entry with callsign `call` (case-insensitive) into `out`.
bool server_list_get(const char *call, server_entry_t *out);

size_t server_list_favorite_count(void);
// Favorite or hand-added entries: the ones a backup holds.
size_t server_list_backup_count(void);

// Marks or unmarks `call` as a favorite and saves the working list. A
// directory station that isn't in the list is added to it.
esp_err_t server_list_set_favorite(const char *call, bool favorite);

// Saves `entry` to the working list and rewrites echolink-servers.xml. With
// `orig_call` set, the entry with that callsign is replaced (an edit, which
// may rename it); otherwise it is added, replacing any with the same callsign.
// The default file is never touched. New entries are marked manual.
esp_err_t server_list_put(const char *orig_call, const server_entry_t *entry);

// Removes the entry with callsign `call` from the working list.
esp_err_t server_list_delete(const char *call);

// Loads the <server> entries in `xml` and saves the list. A legacy server-list
// file replaces the working list (an empty one returns ESP_ERR_NOT_FOUND); a
// complete backup, which holds only favorites and manual entries, is merged
// in: its stations become favorites and missing ones are added. Validation
// failures leave the list unchanged. The default file is never touched.
esp_err_t server_list_import_buffer(const char *xml, size_t *count);
esp_err_t server_list_import_file(const char *path, size_t *count);

// Writes the working list to `path` (e.g. on the SD card).
esp_err_t server_list_export_file(const char *path);

typedef esp_err_t (*server_list_write_cb_t)(void *ctx, const char *data, size_t len);
// Streams the favorite and manual <server> elements for a backup: from a RAM
// snapshot where there is room (so a slow network transfer doesn't hold the
// list lock), otherwise under the lock.
esp_err_t server_list_export_entries(server_list_write_cb_t write, void *ctx);

// Registers a callback run (from the caller's task) whenever the list changes.
void server_list_set_changed_cb(void (*cb)(void));
