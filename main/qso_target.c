#include "qso_target.h"

#include <stdio.h>
#include <string.h>
#include "lwip/inet.h"
#include "lwip/netdb.h"
#include "el_directory.h"
#include "net_wifi.h"

bool qso_target_resolve(const server_entry_t *entry, char *out, size_t size, char *err, size_t err_size)
{
    if (!net_wifi_has_ip()) {
        snprintf(err, err_size, "Not connected to Wi-Fi.");
        return false;
    }
    if (entry->host[0]) {
        struct addrinfo hints = {.ai_family = AF_INET}, *res = NULL;
        if (getaddrinfo(entry->host, NULL, &hints, &res) != 0 || !res) {
            snprintf(err, err_size, "Couldn't look up %s.", entry->host);
            return false;
        }
        strlcpy(out, inet_ntoa(((struct sockaddr_in *)res->ai_addr)->sin_addr), size);
        freeaddrinfo(res);
        return true;
    }
    if (!el_dir_count()) {
        snprintf(err, err_size, "The EchoLink directory hasn't loaded yet. Check your callsign and password.");
        return false;
    }
    el_station_t st;
    if (el_dir_lookup(entry->call, &st)) {
        strlcpy(out, entry->call, size);
        return true;
    }
    if (entry->node) {
        char node[12];
        snprintf(node, sizeof(node), "%lu", (unsigned long)entry->node);
        if (el_dir_lookup(node, &st)) {
            strlcpy(out, node, size);
            return true;
        }
    }
    snprintf(err, err_size, "%s isn't online right now.", entry->call);
    return false;
}
