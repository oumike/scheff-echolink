"""Timing rules of the Waveshare LR1121 OLED UI, compiled on the host."""

import unittest

from host_harness import ROOT, run_c


class OledLogicTests(unittest.TestCase):
    """The Waveshare LR1121 OLED UI's timing rules (main/oled_logic.c)."""

    def check(self, body):
        run_c('#include <assert.h>\n#include "oled_logic.h"\nint main(void) {\n' + body + "\nreturn 0;\n}\n",
              extra=(f"-I{ROOT / 'main'}", ROOT / "main/oled_logic.c"))

    def test_short_and_long_press(self):
        self.check(r"""
            for (uint32_t t0 = 0; t0 != 2; t0++) {
                uint32_t base = t0 ? 0xFFFFFFFFu - 500 : 0;
                btn_t b = {0};
                assert(btn_poll(&b, true, base) == BTN_NONE);
                assert(btn_poll(&b, false, base + 999) == BTN_SHORT);
                assert(btn_poll(&b, true, base + 2000) == BTN_NONE);
                assert(btn_poll(&b, true, base + 2999) == BTN_NONE);
                assert(btn_poll(&b, true, base + 3000) == BTN_LONG);
                assert(btn_poll(&b, true, base + 4000) == BTN_NONE);
                assert(btn_poll(&b, false, base + 4010) == BTN_NONE);
            }
        """)

    def test_pwr_held_at_boot(self):
        self.check(r"""
            pwr_key_t k;
            pwr_key_init(&k, 0, 0);
            for (uint32_t t = 0; t < 1500; t += 10) assert(!pwr_key_down(&k, 0, t));
            for (uint32_t t = 1500; t <= 3500; t += 10) assert(!pwr_key_down(&k, 1, t));
            assert(pwr_key_down(&k, 0, 3600));
            assert(!pwr_key_down(&k, 1, 3700));
        """)

    def test_pwr_idle_at_boot(self):
        self.check(r"""
            pwr_key_t k;
            pwr_key_init(&k, 1, 0);
            for (uint32_t t = 0; t <= 2000; t += 10) assert(!pwr_key_down(&k, 1, t));
            assert(pwr_key_down(&k, 0, 2100));
        """)

    def test_saver_timeout(self):
        self.check(r"""
            for (int w = 0; w < 2; w++) {
                uint32_t base = w ? 0xFFFFFFFFu - 500 : 0;
                oled_saver_t s;
                oled_saver_init(&s, base);
                assert(oled_saver_lit(&s, base + 59999));
                assert(!oled_saver_lit(&s, base + 60000));
                oled_saver_button(&s, base + 70000);
                assert(oled_saver_lit(&s, base + 70001));
                assert(!oled_saver_lit(&s, base + 130000));
            }
        """)

    def test_busy_channel_cannot_hold_screen(self):
        self.check(r"""
            oled_saver_t s;
            oled_saver_init(&s, 0);
            oled_saver_receiving(&s, true, 30000);
            assert(oled_saver_lit(&s, 150000));
            oled_saver_receiving(&s, false, 200000);
            assert(oled_saver_lit(&s, 200000 + 59999));
            assert(!oled_saver_lit(&s, 200000 + 60000));
            oled_saver_receiving(&s, true, 300000);
            assert(oled_saver_lit(&s, 300001));
            oled_saver_force_off(&s);
            assert(!oled_saver_lit(&s, 300002));
            oled_saver_receiving(&s, false, 310000);
            assert(!oled_saver_lit(&s, 310001));
            oled_saver_receiving(&s, true, 320000);
            assert(oled_saver_lit(&s, 320001));
            oled_saver_force_off(&s);
            oled_saver_button(&s, 330000);
            assert(oled_saver_lit(&s, 330001));
        """)

    def test_wifi_fallback(self):
        self.check(r"""
            wifi_fallback_t w = {0};
            assert(!wifi_fallback_poll(&w, true, false, 0));
            assert(!wifi_fallback_poll(&w, true, false, 59999));
            assert(wifi_fallback_poll(&w, true, false, 60000));
            assert(!wifi_fallback_poll(&w, true, false, 60010));
            assert(!wifi_fallback_poll(&w, true, true, 70000));
            assert(!wifi_fallback_poll(&w, true, false, 80000));
            assert(!wifi_fallback_poll(&w, true, false, 139999));
            assert(wifi_fallback_poll(&w, true, false, 140000));
            wifi_fallback_t n = {0};
            for (uint32_t t = 0; t < 300000; t += 1000) assert(!wifi_fallback_poll(&n, false, false, t));
        """)

    def test_combo_swallows_buttons(self):
        self.check(r"""
            combo_t c = {0};
            btn_t menu = {0}, boot = {0};
            int fired = 0;
            for (uint32_t t = 0; t <= 4000; t += 10) {
                bool down = t < 4000;
                if (combo_poll(&c, down, down, t)) fired++;
                if (combo_engaged(&c)) {btn_swallow(&menu); btn_swallow(&boot);}
                assert(btn_poll(&menu, down, t) == BTN_NONE);
                assert(btn_poll(&boot, down, t) == BTN_NONE);
            }
            assert(fired == 1);
            assert(btn_poll(&menu, true, 5000) == BTN_NONE);
            assert(btn_poll(&menu, false, 5100) == BTN_SHORT);
        """)


    def test_fav_select_clamps(self):
        self.check(r"""
            assert(fav_select(0, 0) == 0);
            assert(fav_select(5, 0) == 0);
            assert(fav_select(2, 3) == 2);
            assert(fav_select(3, 3) == 2);
            assert(fav_select(9, 1) == 0);
        """)

    def test_ptt_idle_action(self):
        self.check(r"""
            assert(ptt_idle_action(3, true) == PTT_IDLE_CALL);
            assert(ptt_idle_action(0, true) == PTT_IDLE_NO_FAVORITES);
            assert(ptt_idle_action(3, false) == PTT_IDLE_OFFLINE);
            assert(ptt_idle_action(0, false) == PTT_IDLE_OFFLINE);
        """)

    def test_disconnect_confirm(self):
        self.check(r"""
            for (uint32_t t0 = 0; t0 != 2; t0++) {
                uint32_t base = t0 ? 0xFFFFFFFFu - 1000 : 100;
                confirm_t c = {0};
                assert(!confirm_press(&c, base));
                confirm_open(&c, base);
                assert(c.open);
                confirm_poll(&c, true, base + 2999);
                assert(c.open);
                assert(confirm_press(&c, base + 2999));
                assert(!c.open);

                confirm_open(&c, base);
                assert(!confirm_press(&c, base + 3000));
                assert(!c.open);

                confirm_open(&c, base);
                confirm_poll(&c, true, base + 3000);
                assert(!c.open);

                confirm_open(&c, base);
                confirm_poll(&c, false, base + 500);
                assert(!c.open);
                assert(!confirm_press(&c, base + 600));
            }
        """)

    def test_active_qso_wins_over_setup(self):
        self.check(r"""
            assert(oled_view(false, true, false, false) == OLED_VIEW_HOME);
            assert(oled_view(false, false, false, false) == OLED_VIEW_SETUP);
            assert(oled_view(false, true, true, false) == OLED_VIEW_SETUP);
            assert(oled_view(false, true, true, true) == OLED_VIEW_HOME);
            assert(oled_view(true, true, true, true) == OLED_VIEW_INFO);
            assert(oled_view(true, true, false, false) == OLED_VIEW_INFO);

            assert(oled_menu_acts(true, false, false));
            assert(!oled_menu_acts(true, true, false));
            assert(!oled_menu_acts(false, false, false));
            assert(oled_menu_acts(true, true, true));
        """)

if __name__ == "__main__":
    unittest.main()
