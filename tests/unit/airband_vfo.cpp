/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The VFO typed and tuned through the airband with the real UI state machine:
 * no transmit frequency of another band is ever left behind there.
 */

#include <catch2/catch_test_macros.hpp>
#include <string.h>

extern "C" {
#include "core/airband.h"
#include "core/event.h"
#include "core/input.h"
#include "core/state.h"
#include "core/ui.h"
#include "rtx/rtx.h"
#include "ui/ui_default.h"
}

static void event(keyboard_t keys)
{
    bool sync = false;
    kbd_msg_t msg;
    msg.value = 0;
    msg.keys = keys;
    ui_pushEvent(EVENT_KBD, msg.value);
    ui_updateFSM(&sync);
}

static void press(keyboard_t key)
{
    event(key);
    event(0);
}

/* 7 digits, 100 Hz; the UIs that ask for a transmit frequency get 146 MHz */
static void typeVfo(const char *rx)
{
#ifndef CONFIG_UI_FM_SCREEN
    const char *tx = "1460000";
#else
    const char *tx = "";
#endif
    for (; *rx != '\0'; rx++)
        press(1u << (*rx - '0'));
    for (; *tx != '\0'; tx++)
        press(1u << (*tx - '0'));
}

static void start(uint32_t rx, uint32_t tx, uint8_t step)
{
    memset(&state.channel, 0, sizeof(state.channel));
    state.settings = default_settings;
    ui_init();
    state.charge = 100;
    state.channel.mode = OPMODE_FM;
    state.channel.bandwidth = BW_25;
    state.channel.power = 1000;
    state.channel.rx_frequency = rx;
    state.channel.tx_frequency = tx;
    state.step_index = step;
    state.ui_screen = MAIN_VFO;
}

#define VFO(rx, tx)                              \
    REQUIRE(state.ui_screen == MAIN_VFO);        \
    REQUIRE(state.channel.rx_frequency == (rx)); \
    REQUIRE(state.channel.tx_frequency == (tx))

TEST_CASE("VFO typed into and out of the airband", "[airband][ui]")
{
    start(146500000, 146500000 + 600000, 4);

    typeVfo("1181000");
    VFO(118100000, 118100000);
    REQUIRE(state.channel.rx_only == 1);
    typeVfo("1080000");
    VFO(108000000, 108000000);
    REQUIRE(state.channel.rx_only == 1);
    typeVfo("1079999"); // Not in any band: refused
    VFO(108000000, 108000000);
    typeVfo("1460000");
    VFO(146000000, 146000000);
    REQUIRE(state.channel.rx_only == 0);
}

TEST_CASE("VFO tuned across the top of the airband", "[airband][ui]")
{
    start(137000000, 137600000, 4);

    press(KEY_DOWN);
    VFO(136987500, 136987500);
    REQUIRE(state.channel.rx_only == 1);
    press(KEY_DOWN);
    VFO(136975000, 136975000);
    REQUIRE(state.channel.rx_only == 1);
    press(KEY_UP);
    press(KEY_UP);
    VFO(137000000, 137000000);
    REQUIRE(state.channel.rx_only == 0);
    press(KEY_UP);
    VFO(137012500, 137012500);
    REQUIRE(state.channel.rx_only == 0);
}

TEST_CASE("VFO stops at the bottom of the airband", "[airband][ui]")
{
    start(108012500, 108012500, 4);
    press(KEY_DOWN);
    VFO(108000000, 108000000);
    press(KEY_DOWN);
    VFO(108000000, 108000000);
}

TEST_CASE("A shift left by a channel goes at the first step", "[airband][ui]")
{
    // As _ui_fsm_vfoOfMode() copies a receive only channel
    start(120000000, 146000000, 4);
    press(KEY_UP);
    VFO(120012500, 120012500);

    start(120000000, 146000000, 4);
    typeVfo("1450000");
#ifdef CONFIG_UI_FM_SCREEN
    VFO(145000000, 145000000);
#else
    VFO(145000000, 146000000);
#endif
}

TEST_CASE("The repeater shift is kept outside the airband", "[airband][ui]")
{
    start(146000000, 146600000, 4);
    press(KEY_UP);
    VFO(146012500, 146612500);
    press(KEY_DOWN);
    VFO(146000000, 146600000);
}

TEST_CASE("8.33 kHz step in the VFO", "[airband][ui]")
{
    REQUIRE(freq_steps[n_freq_steps - 1] == AIRBAND_STEP_HZ);
    start(118000000, 118000000, (uint8_t)(n_freq_steps - 1));
    press(KEY_UP);
    VFO(118008333, 118008333);
    press(KEY_UP);
    press(KEY_UP);
    VFO(118025000, 118025000);
}

#if defined(CONFIG_SCAN) && defined(CONFIG_UI_FM_SCREEN)
TEST_CASE("Range scan through the top of the airband", "[airband][ui]")
{
    start(146000000, 146600000, 4);
    state.settings.scanRangeLo = 136000000;
    state.settings.scanRangeHi = 138000000;
    state.settings.scanRangeStep = 7; // 25 kHz

    kbd_msg_t hold;
    hold.value = 0;
    hold.keys = KEY_0;
    hold.long_press = 1;
    bool sync = false;
    event(KEY_0);
    ui_pushEvent(EVENT_KBD, hold.value);
    ui_updateFSM(&sync);
    event(0);
    REQUIRE(state.ui_screen == RANGE_SCAN);
    REQUIRE(state.txDisable);
    REQUIRE(state.channel.rx_frequency == 136000000);
    for (int i = 1; i <= 80; i++) {
        press(KEY_UP);
        REQUIRE(state.channel.rx_frequency == 136000000u + i * 25000u);
        REQUIRE(state.channel.tx_frequency == state.channel.rx_frequency);
    }
    press(KEY_UP); // Past the end: from the start
    REQUIRE(state.channel.rx_frequency == 136000000);
    press(KEY_ENTER);
    VFO(136000000, 136000000);
    // Out of the airband again: it may transmit, simplex
    typeVfo("1450000");
    VFO(145000000, 145000000);
    REQUIRE(state.channel.rx_only == 0);
}
#endif

#ifdef CONFIG_SPECTRUM
TEST_CASE("Band scope cursor in the airband", "[airband][ui]")
{
    start(121500000, 121500000, 4);
    event(KEY_MONI);
    event(KEY_MONI | KEY_0);
    event(0);
    REQUIRE(state.ui_screen == SPECTRUM);
    REQUIRE(state.txDisable);
    REQUIRE(state.channel.rx_frequency == 121500000);
    press(KEY_UP);
    uint32_t cursor = state.channel.rx_frequency;
    REQUIRE(cursor > 121500000);
    REQUIRE(state.channel.tx_frequency == cursor);
    press(KEY_ENTER);
    VFO(cursor, cursor);

    // From a repeater channel, down to the airband and back out with red
    start(137000000, 137600000, 4);
    event(KEY_MONI);
    event(KEY_MONI | KEY_0);
    event(0);
    press(KEY_DOWN);
    REQUIRE(airband_isAm(state.channel.rx_frequency));
    press(KEY_ESC);
    VFO(137000000, 137600000);
}
#endif
