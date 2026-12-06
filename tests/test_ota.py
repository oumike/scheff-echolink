import unittest

from host_harness import ROOT, run_c


class OtaLogicTests(unittest.TestCase):
    def test_release_tag_parsing_and_comparison(self):
        run_c(r"""
#include <assert.h>
#include <string.h>
#include "ota_logic.h"
int main(void) {
    assert(ota_tag_is_newer("3.4.1", "v3.4.2"));
    assert(ota_tag_is_newer("3.4.1", "v3.10.0"));
    assert(ota_tag_is_newer("3.9.9", "4.0.0"));
    assert(!ota_tag_is_newer("3.4.1", "v3.4.1"));
    assert(!ota_tag_is_newer("3.4.1", "v3.3.9"));
    assert(!ota_tag_is_newer("3.4.1", "v3.5.0-rc1"));
    assert(!ota_tag_is_newer("3.4.1-dirty", "v9.0.0"));
    assert(!ota_tag_is_newer("3.4.1", "v3.5"));
    char tag[24];
    assert(ota_tag_from_location("https://github.com/oumike/scheff-echolink/releases/tag/v3.5.0", tag, sizeof(tag)));
    assert(!strcmp(tag, "v3.5.0"));
    assert(ota_tag_from_location("/oumike/scheff-echolink/releases/tag/3.5.0?x=1", tag, sizeof(tag)));
    assert(!strcmp(tag, "3.5.0"));
    assert(!ota_tag_from_location("https://github.com/oumike/scheff-echolink/releases", tag, sizeof(tag)) && !tag[0]);
    assert(!ota_tag_from_location("https://github.com/x/releases/tag/nightly", tag, sizeof(tag)) && !tag[0]);
    assert(!ota_tag_from_location(NULL, tag, sizeof(tag)) && !tag[0]);
    assert(!ota_tag_from_location("/releases/tag/v1.2.3", tag, 4) && !tag[0]);
    return 0;
}
""", extra=("-I", ROOT / "main", ROOT / "main/ota_logic.c"))


if __name__ == "__main__":
    unittest.main()
