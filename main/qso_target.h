#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "server_list.h"

// Picks what to hand el_qso_connect() for a server-list entry: the fixed host
// (as dotted IPv4) for manual entries, otherwise the callsign or node number
// the directory knows. On failure writes a user-facing reason to err.
bool qso_target_resolve(const server_entry_t *entry, char *out, size_t size, char *err, size_t err_size);
