/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Keys and PTT through the real UI state machine and event queue, and the
 * PTT through the rtx.
 */

#include <catch2/catch_test_macros.hpp>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

extern "C" {
#include "core/cps.h"
#include "core/event.h"
#include "core/input.h"
#include "core/state.h"
#include "core/ui.h"
#include "emulator.h"
#include "rtx/rtx.h"
#include "ui/ui_default.h"
}

static uint32_t key(uint32_t keys, bool longPress = false)
{
    kbd_msg_t msg;
    msg.value = 0;
    msg.keys = keys;
    msg.long_press = longPress;
    return msg.value;
}

static bool event(uint32_t value, uint8_t type = EVENT_KBD)
{
    bool sync = false;
    ui_pushEvent(type, value);
    ui_updateFSM(&sync);
    return sync;
}

static void press(uint32_t keys)
{
    event(key(keys));
    event(key(0));
}

static void start(void)
{
    state.channel = cps_getDefaultChannel();
    state.channel.mode = OPMODE_FM;
    state.settings = default_settings;
    emulator_state.PTTstatus = false;
    ui_init();
    state.charge = 100;
    state.emergency = false;
    state.ui_screen = MAIN_VFO;
    state.txDisable = false;
}

TEST_CASE("A key gets in however slow the UI is", "[ui]")
{
    start();
    for (int i = 0; i < 100; i++)
        ui_pushEvent(EVENT_STATUS, 0);
    REQUIRE(ui_pushEvent(EVENT_KBD, key(KEY_ENTER)));
    bool sync = false;
    for (int i = 0; i < 3; i++)
        ui_updateFSM(&sync);
    REQUIRE(state.ui_screen == MENU_TOP);
}

TEST_CASE("A held key repeats along with the status events", "[ui]")
{
    start();
    kbd_msg_t msg;
    msg.value = key(KEY_UP);
    msg.repeat = 1;
    const freq_t before = state.channel.rx_frequency;
    event(key(KEY_UP));
    const freq_t step = state.channel.rx_frequency - before;
    REQUIRE(step != 0);
    bool sync = false;
    for (int i = 2; i < 12; i++) {
        // As main_thread() does in one pass
        ui_pushEvent(EVENT_STATUS, 0);
        ui_pushEvent(EVENT_KBD, msg.value);
        ui_updateFSM(&sync);
        ui_updateFSM(&sync);
        REQUIRE(state.channel.rx_frequency == before + i * step);
    }
    // The UI busy: no more than two wait
    for (int i = 0; i < 10; i++)
        ui_pushEvent(EVENT_KBD, msg.value);
    for (int i = 0; i < 10; i++)
        ui_updateFSM(&sync);
    REQUIRE(state.channel.rx_frequency == before + 13 * step);
    event(key(0));
}

TEST_CASE("event_t preserves kbd_msg_t.repeat and blocks repeat off-screen",
          "[ui]")
{
    /* Verify bit 30 (repeat) survives packing into event_t.payload */
    kbd_msg_t in;
    in.value = 0;
    in.keys = KEY_UP;
    in.repeat = 1;

    event_t ev;
    ev.type = EVENT_KBD;
    ev.payload = in.value;

    kbd_msg_t out;
    out.value = ev.payload;
    REQUIRE(ev.type == EVENT_KBD);
    REQUIRE(out.keys == KEY_UP);
    REQUIRE(out.repeat == 1);
    REQUIRE(out.long_press == 0);

    /* On a non-repeat screen (LOW_BAT), repeat events must be ignored */
    start();
    state.charge = 0;
    event(0, EVENT_STATUS);
    REQUIRE(state.ui_screen == LOW_BAT);
    event(in.value);
    REQUIRE(state.ui_screen == LOW_BAT);
    REQUIRE_FALSE(state.emergency);
}

TEST_CASE("Low battery screen: no transmission, until charged", "[ui]")
{
    for (uint8_t screen : { MAIN_VFO, MAIN_MEM, MENU_TOP }) {
        INFO("screen " << (int)screen);
        start();
        press(KEY_ENTER); // The VFO is the last main screen
        REQUIRE(state.ui_screen == MENU_TOP);
        state.ui_screen = screen;
        state.txDisable = (screen == MENU_TOP);

        // The rtx has to know: it then refuses the PTT (threads.c)
        state.charge = 0;
        REQUIRE(event(0, EVENT_STATUS));
        REQUIRE(state.ui_screen == LOW_BAT);
        REQUIRE_FALSE(ui_pttToMain());
        // Around empty: neither leaves nor asks again
        for (uint8_t charge : { 0, 1, 0, 4, 0 }) {
            state.charge = charge;
            REQUIRE_FALSE(event(0, EVENT_STATUS));
            REQUIRE(state.ui_screen == LOW_BAT);
        }
        state.charge = 5;
        REQUIRE(event(0, EVENT_STATUS));
        REQUIRE(state.ui_screen
                == ((screen == MAIN_MEM) ? MAIN_MEM : MAIN_VFO));
        REQUIRE_FALSE(state.txDisable);
        REQUIRE_FALSE(state.emergency);
        state.charge = 1;
        REQUIRE_FALSE(event(0, EVENT_STATUS));
        REQUIRE(state.ui_screen != LOW_BAT);
    }

    // A key: go on with the empty battery
    state.charge = 0;
    event(0, EVENT_STATUS);
    REQUIRE(state.ui_screen == LOW_BAT);
    REQUIRE(event(key(KEY_ENTER)));
    event(key(0));
    REQUIRE(state.ui_screen == MAIN_VFO);
    REQUIRE(state.emergency);
    REQUIRE_FALSE(state.txDisable);
    state.emergency = false;
}

#ifdef CONFIG_UI_FM_SCREEN
/* The CTCSS tone, in 0.1 Hz, chosen by typing these digits */
static uint16_t pick(const char *digits)
{
    state.ui_screen = SETTINGS_FM;
    for (int i = 0; (i < FM_TX_TONE) && (state.ui_screen == SETTINGS_FM); i++)
        press(KEY_DOWN);
    press(KEY_ENTER);
    REQUIRE(state.ui_screen == TONE_PICK);
    press(KEY_1); // CTCSS
    for (; *digits != '\0'; digits++)
        press(1u << (*digits - '0'));
    press(KEY_ENTER);
    REQUIRE(state.ui_screen == SETTINGS_FM);
    return ctcss_tone[state.channel.fm.txTone];
}

TEST_CASE("Tone picker: every tone can be typed", "[ui]")
{
    for (int i = 0; i < CTCSS_FREQ_NUM; i++) {
        char digits[8];
        snprintf(digits, sizeof(digits), "%u", ctcss_tone[i]);
        INFO(digits);
        start();
        REQUIRE(pick(digits) == ctcss_tone[i]);
    }
    start();
    REQUIRE(pick("254") == 2541);
    start();
    REQUIRE(pick("8852541") == 2541); // Another one at once
}
#endif

static rtxStatus_t cfg;

/* The configuration, and what the rtx does of it with the PTT as it is */
static int rtx(uint8_t mode, bool txDisable, bool menuLock)
{
    memset(&cfg, 0, sizeof(cfg));
    cfg.opMode = mode;
    cfg.rxFrequency = cfg.txFrequency = 439125000;
    cfg.sqlLevel = 15;
    cfg.txDisable = txDisable;
    cfg.txMenuLock = menuLock;
    rtx_configure(&cfg);
    for (int i = 0; i < 4; i++)
        rtx_task();
    return rtx_getCurrentStatus().opStatus;
}

TEST_CASE("PTT in a menu transmits, a locked channel does not", "[ui][rtx]")
{
    static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    start();
    strcpy(state.settings.callsign, "AB1CDE");
    emulator_state.RSSI = -140;
    rtx_init(&mutex);

    // The UI's side: the PTT leaves a menu, which lifts its lock
    REQUIRE_FALSE(ui_pttToMain());
    press(KEY_ENTER);
    REQUIRE(state.ui_screen == MENU_TOP);
    REQUIRE(state.txDisable);
    REQUIRE(ui_pttToMain());
    emulator_state.PTTstatus = true;
    REQUIRE(event(0, EVENT_STATUS));
    REQUIRE(state.ui_screen == MAIN_VFO);
    REQUIRE_FALSE(state.txDisable);
    emulator_state.PTTstatus = false;

    // The rtx's
    const uint8_t mode = OPMODE_FM;
    rtx_takeTxRefuse();
    REQUIRE(rtx(mode, true, true) == RX);
    emulator_state.PTTstatus = true;
    REQUIRE(rtx(mode, true, true) == RX);
    REQUIRE(rtx_takeTxRefuse() == TX_REFUSE_NONE);
    REQUIRE(rtx(mode, false, false) == TX);
    // Cut off (as by the time-out timer): not again with the PTT still held
    REQUIRE(rtx(mode, true, false) == RX);
    REQUIRE(rtx(mode, false, false) == RX);
    REQUIRE(rtx(mode, true, true) == RX);
    REQUIRE(rtx(mode, false, false) == RX);
    emulator_state.PTTstatus = false;
    REQUIRE(rtx(mode, true, false) == RX);
    // Receive only: refused at the press, for as long as it is held
    rtx_takeTxRefuse();
    emulator_state.PTTstatus = true;
    REQUIRE(rtx(mode, true, false) == RX);
    REQUIRE(rtx_takeTxRefuse() == TX_REFUSE_RX_ONLY);
    REQUIRE(rtx(mode, false, false) == RX);
    emulator_state.PTTstatus = false;
    REQUIRE(rtx(mode, true, true) == RX);
    // The same when the menu was left onto a receive only channel
    emulator_state.PTTstatus = true;
    REQUIRE(rtx(mode, true, true) == RX);
    REQUIRE(rtx(mode, true, false) == RX);
    REQUIRE(rtx_takeTxRefuse() == TX_REFUSE_RX_ONLY);
    REQUIRE(rtx(mode, false, false) == RX);
    emulator_state.PTTstatus = false;

    // M17 the same, but a computer without a microphone ends its transmission
    REQUIRE(rtx(OPMODE_M17, true, true) == RX);
    emulator_state.PTTstatus = true;
    REQUIRE(rtx(OPMODE_M17, true, true) == RX);
    REQUIRE(rtx_takeTxRefuse() == TX_REFUSE_NONE);
    rtx(OPMODE_M17, false, false);
    REQUIRE(rtx_takeTxRefuse() != TX_REFUSE_RX_ONLY);
    emulator_state.PTTstatus = false;
    REQUIRE(rtx(OPMODE_M17, true, false) == RX);
    rtx_takeTxRefuse();
    emulator_state.PTTstatus = true;
    REQUIRE(rtx(OPMODE_M17, true, false) == RX);
    REQUIRE(rtx_takeTxRefuse() == TX_REFUSE_RX_ONLY);
    emulator_state.PTTstatus = false;
    rtx_terminate();
}
