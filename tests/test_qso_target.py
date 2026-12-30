import unittest

from host_harness import COMMON, header, implementation, run_c


def program():
    return COMMON + r"""
#include <netdb.h>
#include <arpa/inet.h>
""" + header("main/el_directory.h") + header("main/server_list.h") + header("main/qso_target.h") + r"""
static size_t dir_count = 2;
static bool has_ip = true;
size_t el_dir_count(void) { return dir_count; }
bool el_dir_lookup(const char *q, el_station_t *out) { return !strcmp(q, "W1AW-R") || !strcmp(q, "4321"); }
bool net_wifi_has_ip(void) { return has_ip; }
""" + implementation("main/qso_target.c") + r"""
int main(void) {
    char out[64], err[160];
    server_entry_t e = {.call = "W1AW-R", .node = 1234};
    assert(qso_target_resolve(&e, out, sizeof(out), err, sizeof(err)) && !strcmp(out, "W1AW-R"));

    server_entry_t by_node = {.call = "OLDCALL", .node = 4321};
    assert(qso_target_resolve(&by_node, out, sizeof(out), err, sizeof(err)) && !strcmp(out, "4321"));

    server_entry_t offline = {.call = "K1ABC-L", .node = 99};
    assert(!qso_target_resolve(&offline, out, sizeof(out), err, sizeof(err)));
    assert(strstr(err, "K1ABC-L isn't online"));

    server_entry_t manual = {.call = "*MYCONF*", .host = "127.0.0.1"};
    dir_count = 0;
    assert(qso_target_resolve(&manual, out, sizeof(out), err, sizeof(err)) && !strcmp(out, "127.0.0.1"));
    assert(!qso_target_resolve(&e, out, sizeof(out), err, sizeof(err)) && strstr(err, "directory"));

    has_ip = false;
    assert(!qso_target_resolve(&manual, out, sizeof(out), err, sizeof(err)) && strstr(err, "Wi-Fi"));
}
"""


class QsoTargetTests(unittest.TestCase):
    def test_resolves_hosts_calls_and_nodes_like_the_touch_ui(self):
        run_c(program())
