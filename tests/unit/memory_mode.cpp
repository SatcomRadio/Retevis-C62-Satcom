/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Memory mode with the real UI state machine on a zone of saved channels:
 * only an edit of a channel is written to it, never a change of mode or
 * what the tools tune to.
 */

#include <catch2/catch_test_macros.hpp>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <vector>

extern "C" {
#include "core/chedits.h"
#include "core/event.h"
#include "core/input.h"
#include "core/memch.h"
#include "core/state.h"
#include "core/ui.h"
#include "protocols/NXDN/NxdnStatus.h"
#include "protocols/YSF/YsfStatus.h"
#include "rtx/rtx.h"
#include "ui/ui_default.h"
#include "ui/ui_strings.h"
int _ui_getFMValueName(char *buf, uint8_t max_len, uint8_t index);
int _ui_getP25ValueName(char *buf, uint8_t max_len, uint8_t index);
int _ui_getRadioValueName(char *buf, uint8_t max_len, uint8_t index);
}

static const uint32_t HZ = 439125000;
static const uint8_t slotMode[] = { OPMODE_FM, OPMODE_YSF, OPMODE_DMR,
                                    OPMODE_P25, OPMODE_NXDN };
#define SLOTS (sizeof(slotMode) / sizeof(slotMode[0]))
/* Zone 2, its first slot */
#define FIRST MEMCH_ZONE_SLOTS

static std::vector<uint8_t> image(void)
{
    /* What is pending after an edit is written now, not in 5 s */
    chedits_flush();
    std::vector<uint8_t> v(0x30000);
    REQUIRE(memch_flashRead(0, v.data(), v.size()) == 0);
    return v;
}

static void event(uint32_t value, uint8_t type = EVENT_KBD)
{
    bool sync = false;
    ui_pushEvent(type, value);
    // Also the one ui_requestMode() pushed, if any
    for (int i = 0; i < 3; i++)
        ui_updateFSM(&sync);
}

static void press(uint32_t keys, bool longPress = false)
{
    kbd_msg_t msg;
    msg.value = 0;
    msg.keys = keys;
    event(msg.value);
    if (longPress) {
        msg.long_press = true;
        event(msg.value);
    }
    event(0);
    event(0, EVENT_STATUS);
}

static void toMode(uint8_t mode)
{
    REQUIRE(ui_requestMode(mode));
    event(0, EVENT_STATUS);
    event(0, EVENT_STATUS);
    REQUIRE(state.channel.mode == mode);
}

/* A zone with a channel of five modes on one frequency, on this slot */
static void start(size_t slot)
{
    static bool ready = false;
    if (!ready) {
        /* zones.bin is in the working directory */
        char dir[] = "/tmp/memory_modeXXXXXX";
        REQUIRE(mkdtemp(dir) != NULL);
        REQUIRE(chdir(dir) == 0);
        memch_init();
        ready = true;
    }
    REQUIRE(memch_setZone(1) == 0);
    for (size_t i = 0; i < SLOTS; i++) {
        channel_t ch;
        memset(&ch, 0, sizeof(ch));
        ch.mode = slotMode[i];
        ch.bandwidth = (i == 0) ? BW_25 : BW_12_5;
        ch.power = 1000;
        ch.rx_frequency = HZ;
        ch.tx_frequency = HZ - 7600000;
        strcpy(ch.name, "Slot");
        REQUIRE(memch_save((uint16_t)(FIRST + i), &ch) == 0);
    }

    state.settings = default_settings;
    state.settings.memChannel = (uint16_t)(slot + 1);
    memset(&state.channel, 0, sizeof(state.channel));
    state.channel.mode = OPMODE_FM;
    state.channel.power = 1000;
    state.channel.rx_frequency = state.channel.tx_frequency = 145500000;
    state.txDisable = false;
    ui_init();
    state.charge = 100;
    event(0, EVENT_STATUS);
    REQUIRE(state.ui_screen == MAIN_MEM);
    REQUIRE(state.channel.mode == slotMode[slot]);
}

/* The menu entry of a settings screen, reached as with the keys */
static void settings(uint8_t screen, int row)
{
    press(KEY_ENTER);
    REQUIRE(state.ui_screen == MENU_TOP);
    state.ui_screen = screen;
    for (int i = 0; i < row; i++)
        press(KEY_DOWN);
}

TEST_CASE("Changing the mode writes no saved channel", "[ui][memch]")
{
    uint8_t modes[16];
    uint8_t n = ui_modesBuiltIn(modes, sizeof(modes));
    REQUIRE(n >= 7);

    for (size_t slot = 0; slot < SLOTS; slot++)
        for (int dir = -1; dir <= 1; dir += 2) {
            start(slot);
            std::vector<uint8_t> before = image();
            int at = 0;
            while (modes[at] != slotMode[slot])
                at++;
            for (int i = 0; i < 2 * n; i++) {
                at = (at + dir + n) % n;
                INFO("slot " << slot << " to mode " << int(modes[at]));
                toMode(modes[at]);
                /* A menu opened, its screens keep the main one in mind */
                press(KEY_ENTER);
                REQUIRE(state.ui_screen == MENU_TOP);
                press(KEY_ESC);
                REQUIRE((image() == before));
                if (state.ui_screen == MAIN_VFO) {
                    /* Red: the VFO, and memory mode again */
                    press(KEY_ESC);
                    REQUIRE((image() == before));
                }
            }
        }
}

TEST_CASE("A mode without a channel stays on the frequency", "[ui][memch]")
{
    start(4);
    std::vector<uint8_t> before = image();
    /* With the keys: long 5, then M17's number */
    press(KEY_5, true);
    REQUIRE(state.ui_screen == MODE_PICK);
    press(KEY_2);
    REQUIRE(state.channel.mode == OPMODE_M17);
    REQUIRE(state.ui_screen == MAIN_VFO);
    REQUIRE(state.channel.name[0] == '\0');
    REQUIRE(state.channel.rx_frequency == HZ);
    /* An edit of it is not one of the slot */
    state.channel.power = 5000;
    event(0, EVENT_STATUS);
    REQUIRE((image() == before));
    /* Nor after it is saved, as asked, in another one (zone 1, the first) */
    settings(CHEDIT_ACTION, 1);
    press(KEY_ENTER);
    REQUIRE(state.ui_screen == CHEDIT_LIST);
    channel_t ch;
    REQUIRE(memch_read(0, &ch));
    REQUIRE(ch.mode == OPMODE_M17);
    before = image();
    state.channel.power = 2500;
    event(0, EVENT_STATUS);
    REQUIRE((image() == before));
    REQUIRE(memch_delete(0) == 0);
    toMode(OPMODE_NXDN);
    REQUIRE(state.channel.power == 1000);
    REQUIRE(state.channel.tx_frequency == HZ - 7600000);
}

TEST_CASE("An edit of a saved channel is written to it alone", "[ui][memch]")
{
    start(0);
    std::vector<uint8_t> before = image();
    settings(SETTINGS_FM, FM_WIDTH);
    press(KEY_RIGHT);
    if (state.channel.bandwidth == BW_25) {
        press(KEY_ENTER);
        press(KEY_RIGHT);
    }
    REQUIRE(state.channel.bandwidth == BW_12_5);
    event(0, EVENT_STATUS);
    REQUIRE((image() != before));
    for (size_t i = 0; i < SLOTS; i++) {
        channel_t ch;
        REQUIRE(memch_read((uint16_t)(FIRST + i), &ch));
        REQUIRE(ch.mode == slotMode[i]);
        REQUIRE(ch.bandwidth == BW_12_5);
        REQUIRE(ch.tx_frequency == HZ - 7600000);
    }

    /* The edit just before a mode change is kept too, on its own slot */
    state.channel.power = 5000;
    toMode(OPMODE_M17);
    chedits_flush();
    channel_t ch;
    REQUIRE(memch_read(FIRST, &ch));
    REQUIRE(ch.mode == OPMODE_FM);
    REQUIRE(ch.power == 5000);
}

TEST_CASE("The tools write no saved channel", "[ui][memch]")
{
    /* The range scan hops over the channel's own frequency, simplex */
    start(0);
    std::vector<uint8_t> before = image();
    state.settings.scanRangeLo = HZ;
    state.settings.scanRangeHi = HZ + 100000;
    settings(RANGE_SCAN_MENU, 3);
    press(KEY_ENTER);
    REQUIRE(state.ui_screen == RANGE_SCAN);
    event(0, EVENT_STATUS);
    REQUIRE((image() == before));
    /* Asked for another mode, its own channel is in use after */
    toMode(OPMODE_DMR);
    REQUIRE(state.ui_screen == MAIN_MEM);
    REQUIRE(state.channel.tx_frequency == HZ - 7600000);
    REQUIRE((image() == before));

    /* And the band scope, its cursor there again */
    start(0);
    before = image();
    kbd_msg_t msg;
    msg.value = 0;
    msg.keys = KEY_MONI | KEY_0;
    event(msg.value);
    event(0);
    REQUIRE(state.ui_screen == SPECTRUM);
    press(KEY_UP);
    press(KEY_DOWN);
    REQUIRE((image() == before));
    toMode(OPMODE_FM);
    REQUIRE(state.ui_screen == MAIN_MEM);
    REQUIRE(state.channel.tx_frequency == HZ - 7600000);
    REQUIRE((image() == before));
}

TEST_CASE("YSF: red mutes a call, the receiver ends it", "[ui][ysf]")
{
    start(1);
    struct ysfCallInfo call;
    memset(&call, 0, sizeof(call));
    strcpy(call.src, "AB1CDE");
    ysf_statusCallStart(&call, 1000);
    REQUIRE(ysf_statusActive());
    (void)ysf_takeSkip();
    kbd_msg_t msg;
    msg.value = 0;
    msg.keys = KEY_ESC;
    event(msg.value);
    REQUIRE(state.ui_screen == MAIN_MEM);
    /* Ended here, the receiver would see no call to mute */
    REQUIRE(ysf_statusActive());
    REQUIRE(ysf_takeSkip());
    ysf_statusCallEnd(2000, true);
}

TEST_CASE("UP/DOWN steps across all protocols in a mixed zone", "[ui][memch]")
{
    start(0);
    /* Zone 2 has 5 slots: FM, YSF, DMR, P25, NXDN; add sparse slot 9 = D-STAR */
    channel_t ch;
    memset(&ch, 0, sizeof(ch));
    ch.mode = OPMODE_DSTAR;
    ch.bandwidth = BW_12_5;
    ch.power = 1000;
    ch.rx_frequency = HZ;
    ch.tx_frequency = HZ;
    strcpy(ch.name, "DSTAR9");
    REQUIRE(memch_save((uint16_t)(FIRST + 8), &ch) == 0);

    const uint8_t expectedModes[] = { OPMODE_FM,  OPMODE_YSF, OPMODE_DMR,
                                      OPMODE_P25, OPMODE_NXDN, OPMODE_DSTAR };
    const uint16_t expectedNums[] = { 1, 2, 3, 4, 5, 9 };
    const size_t N = sizeof(expectedModes) / sizeof(expectedModes[0]);

    /* Step UP through all 6 channels and wrap back to slot 1 */
    for (size_t i = 0; i < N; i++) {
        REQUIRE(state.ui_screen == MAIN_MEM);
        REQUIRE(state.channel.mode == expectedModes[i]);
        REQUIRE(state.channel_number == expectedNums[i]);
        press(KEY_UP);
    }
    REQUIRE(state.channel.mode == expectedModes[0]);
    REQUIRE(state.channel_number == expectedNums[0]);

    /* Step DOWN wraps to sparse slot 9 and walks backwards */
    for (size_t i = N; i > 0; i--) {
        press(KEY_DOWN);
        REQUIRE(state.ui_screen == MAIN_MEM);
        REQUIRE(state.channel.mode == expectedModes[i - 1]);
        REQUIRE(state.channel_number == expectedNums[i - 1]);
    }

    /* Direct keypad jump to sparse slot 9 (D-STAR), then slot 3 (DMR) */
    press(KEY_9);
    press(KEY_ENTER);
    REQUIRE(state.channel.mode == OPMODE_DSTAR);
    REQUIRE(state.channel_number == 9);

    press(KEY_3);
    press(KEY_ENTER);
    REQUIRE(state.channel.mode == OPMODE_DMR);
    REQUIRE(state.channel_number == 3);

    REQUIRE(memch_delete((uint16_t)(FIRST + 8)) == 0);
}

TEST_CASE("ESC from FM VFO enters a digital-only zone", "[ui][memch]")
{
    start(0);
    /* Populate Zone 3 with only YSF and DMR (no FM channel) */
    const uint16_t z3 = 2 * MEMCH_ZONE_SLOTS;
    for (uint16_t s = 0; s < 10; s++)
        REQUIRE(memch_delete((uint16_t)(z3 + s)) == 0);

    channel_t ch;
    memset(&ch, 0, sizeof(ch));
    ch.mode = OPMODE_YSF;
    ch.bandwidth = BW_12_5;
    ch.power = 1000;
    ch.rx_frequency = ch.tx_frequency = HZ;
    strcpy(ch.name, "Z3_YSF");
    REQUIRE(memch_save(z3, &ch) == 0);

    ch.mode = OPMODE_DMR;
    strcpy(ch.name, "Z3_DMR");
    REQUIRE(memch_save((uint16_t)(z3 + 1), &ch) == 0);

    REQUIRE(memch_setZone(2) == 0);
    state.settings = default_settings;
    state.settings.memChannel = 0;
    memset(&state.channel, 0, sizeof(state.channel));
    state.channel.mode = OPMODE_FM;
    state.channel.power = 1000;
    state.channel.rx_frequency = state.channel.tx_frequency = 145500000;
    ui_init();
    state.charge = 100;
    event(0, EVENT_STATUS);
    REQUIRE(state.ui_screen == MAIN_VFO);
    REQUIRE(state.channel.mode == OPMODE_FM);

    /* ESC enters MAIN_MEM on Zone 3 slot 1 (YSF), UP steps to slot 2 (DMR) */
    press(KEY_ESC);
    REQUIRE(state.ui_screen == MAIN_MEM);
    REQUIRE(state.channel.mode == OPMODE_YSF);
    REQUIRE(strcmp(state.channel.name, "Z3_YSF") == 0);
    REQUIRE(state.channel_number == 1);

    press(KEY_UP);
    REQUIRE(state.channel.mode == OPMODE_DMR);
    REQUIRE(strcmp(state.channel.name, "Z3_DMR") == 0);
    REQUIRE(state.channel_number == 2);

    /* Mode switch to FM (not in Zone 3) goes cleanly to MAIN_VFO, blank name */
    toMode(OPMODE_FM);
    REQUIRE(state.ui_screen == MAIN_VFO);
    REQUIRE(state.channel.mode == OPMODE_FM);
    REQUIRE(state.channel.name[0] == '\0');

    /* Restore Zone 2 for any subsequent tests */
    REQUIRE(memch_delete(z3) == 0);
    REQUIRE(memch_delete((uint16_t)(z3 + 1)) == 0);
    REQUIRE(memch_setZone(1) == 0);
}

TEST_CASE("settings.memChannel persists zone slot stably across edits",
          "[ui][memch]")
{
    start(2); /* Zone 2 slot 3 (global slot FIRST + 2 = DMR) */
    ui_saveState();
    REQUIRE(state.settings.memChannel == (MEMCH_PERSIST_FLAG | (FIRST + 2)));

    /* Delete earlier slots 1 and 2 in Zone 2 (shifts flat ordinal from 2 -> 0) */
    REQUIRE(memch_delete(FIRST) == 0);
    REQUIRE(memch_delete((uint16_t)(FIRST + 1)) == 0);

    /* Rebooting with persisted memChannel still loads the exact DMR slot 3 */
    uint16_t persisted = state.settings.memChannel;
    state.settings = default_settings;
    state.settings.memChannel = persisted;
    memset(&state.channel, 0, sizeof(state.channel));
    state.channel.mode = OPMODE_FM;
    state.channel.power = 1000;
    state.channel.rx_frequency = state.channel.tx_frequency = 145500000;
    ui_init();
    REQUIRE(state.ui_screen == MAIN_MEM);
    REQUIRE(state.channel.mode == OPMODE_DMR);
    REQUIRE(state.channel_number == 3);
    REQUIRE(state.settings.memChannel == persisted);
}

static bool pressSync(uint32_t keys)
{
    bool sync = false;
    kbd_msg_t msg;
    msg.value = 0;
    msg.keys = keys;
    ui_pushEvent(EVENT_KBD, msg.value);
    for (int i = 0; i < 3; i++)
        ui_updateFSM(&sync);
    ui_pushEvent(EVENT_KBD, 0);
    for (int i = 0; i < 3; i++)
        ui_updateFSM(&sync);
    ui_pushEvent(EVENT_STATUS, 0);
    for (int i = 0; i < 3; i++)
        ui_updateFSM(&sync);
    return sync;
}

static void openSettingsItem(uint8_t targetItem)
{
    /* Open MENU_TOP -> M_SETTINGS */
    press(KEY_ENTER);
    REQUIRE(state.ui_screen == MENU_TOP);
    for (uint8_t i = 0; i < M_SETTINGS; i++)
        press(KEY_DOWN);
    press(KEY_ENTER);
    REQUIRE(state.ui_screen == MENU_SETTINGS);

    uint8_t row = 0;
    while (row < settings_num
           && _ui_settingsItemAt(row, state.channel.mode) != targetItem)
        row++;
    REQUIRE(row < settings_num);
    for (uint8_t i = 0; i < row; i++)
        press(KEY_DOWN);
    press(KEY_ENTER);
}

TEST_CASE("Settings > FM protects active digital channel union", "[ui][memch]")
{
    start(2); /* Zone 2 slot 3 = DMR */
    /* Populate non-zero DMR union fields so corruption is unmistakable */
    channel_t dmr = state.channel;
    dmr.bandwidth = BW_12_5;
    dmr.dmr.rxColorCode = 7;
    dmr.dmr.txColorCode = 5;
    dmr.dmr.dmr_timeslot = 2;
    dmr.dmr.txFlags = DMR_CH_CC_SET | DMR_CH_TS_SET;
    dmr.dmr.txTg = 1234;
    REQUIRE(memch_save((uint16_t)(FIRST + 2), &dmr) == 0);
    start(2);
    REQUIRE(memch_save((uint16_t)(FIRST + 2), &dmr) == 0);
    state.settings = default_settings;
    state.settings.memChannel = (uint16_t)(MEMCH_PERSIST_FLAG | (FIRST + 2));
    ui_init();
    state.charge = 100;
    event(0, EVENT_STATUS);
    REQUIRE(state.ui_screen == MAIN_MEM);
    REQUIRE(state.channel.mode == OPMODE_DMR);
    REQUIRE(state.channel.dmr.rxColorCode == 7);
    REQUIRE(state.channel.dmr.txColorCode == 5);
    REQUIRE(state.channel.dmr.dmr_timeslot == 2);
    REQUIRE(state.channel.dmr.txTg == 1234);

    const std::vector<uint8_t> beforeFlash = image();
    const channel_t chBefore = state.channel;

    /* Display strings in Settings > FM must say "FM only" for channel items */
    ui_saveState();
    char buf[32];
    REQUIRE(_ui_getFMValueName(buf, sizeof(buf), FM_WIDTH) == 0);
    REQUIRE(strcmp(buf, "FM only") == 0);
    REQUIRE(_ui_getFMValueName(buf, sizeof(buf), FM_TX_TONE) == 0);
    REQUIRE(strcmp(buf, "FM only") == 0);
    REQUIRE(_ui_getFMValueName(buf, sizeof(buf), FM_RX_TONE) == 0);
    REQUIRE(strcmp(buf, "FM only") == 0);
    REQUIRE(_ui_getFMValueName(buf, sizeof(buf), FM_TSQ) == 0);
    REQUIRE(strcmp(buf, "FM only") == 0);
    REQUIRE(_ui_getFMValueName(buf, sizeof(buf), FM_SQUELCH) == 0);
    REQUIRE(strcmp(buf, "FM only") != 0);

    /* Open Settings > FM and try to edit Width, TX tone, RX tone, TSQ */
    openSettingsItem(S_FM);
    REQUIRE(state.ui_screen == SETTINGS_FM);

    /* FM_SQUELCH (row 0) remains editable on DMR */
    uint8_t sqlBefore = state.settings.sqlLevel;
    press(KEY_ENTER);
    press(KEY_UP);
    press(KEY_ENTER);
    REQUIRE(state.settings.sqlLevel == sqlBefore + 1);

    /* FM_WIDTH (row 1): ENTER refused, UP/DOWN only navigate */
    press(KEY_DOWN);
    press(KEY_ENTER);
    REQUIRE(state.ui_screen == SETTINGS_FM);
    REQUIRE(memcmp(&state.channel, &chBefore, sizeof(chBefore)) == 0);

    /* FM_TX_TONE (row 2), FM_RX_TONE (row 3), FM_TSQ (row 4): never open TONE_PICK */
    for (int r = 0; r < 3; r++) {
        press(KEY_DOWN);
        press(KEY_ENTER);
        REQUIRE(state.ui_screen == SETTINGS_FM);
        REQUIRE(memcmp(&state.channel, &chBefore, sizeof(chBefore)) == 0);
    }

    /* Exit back to MAIN_MEM and flush: flash image untouched */
    press(KEY_ESC);
    press(KEY_ESC);
    press(KEY_ESC);
    REQUIRE(state.ui_screen == MAIN_MEM);
    REQUIRE(memcmp(&state.channel, &chBefore, sizeof(chBefore)) == 0);
    REQUIRE(image() == beforeFlash);
}

TEST_CASE("Settings > P25 Private calls matches p25FollowUu polarity", "[ui]")
{
    start(0);
    char buf[32];

    state.settings.p25FollowUu = 0; /* 0 = follow UU */
    ui_saveState();
    REQUIRE(_ui_getP25ValueName(buf, sizeof(buf), P25_S_PRIV) == 0);
    REQUIRE(strcmp(buf, currentLanguage->on) == 0);

    state.settings.p25FollowUu = 1; /* 1 = skip UU */
    ui_saveState();
    REQUIRE(_ui_getP25ValueName(buf, sizeof(buf), P25_S_PRIV) == 0);
    REQUIRE(strcmp(buf, "Skip") == 0);
}

TEST_CASE("Settings > Reset to defaults resets UI, MEM, filters and syncs RTX",
          "[ui][memch]")
{
    start(2); /* MAIN_MEM on DMR */
    state.reverse = true;
    state.bank_enabled = true;
    state.step_index = 0;
    state.settings.sqlLevel = 12;
    state.settings.nxdnRan = 6;
    nxdnStatus_setFilter(6, true, false);
    REQUIRE(nxdnStatus_ranFilter() == 6);

    openSettingsItem(S_RESET2DEFAULTS);
    REQUIRE(state.ui_screen == SETTINGS_RESET2DEFAULTS);

    /* First ENTER arms confirmation, second ENTER resets */
    press(KEY_ENTER);
    REQUIRE(state.ui_screen == SETTINGS_RESET2DEFAULTS);
    bool synced = pressSync(KEY_ENTER);
    REQUIRE(synced);
    REQUIRE(state.ui_screen == MENU_SETTINGS);
    REQUIRE(state.settings.memChannel == 0);
    REQUIRE(state.channel.mode == OPMODE_FM);
    REQUIRE(state.vfo_channel.mode == OPMODE_FM);
    REQUIRE_FALSE(state.bank_enabled);
    REQUIRE_FALSE(state.reverse);
    REQUIRE(state.step_index == 4);
    REQUIRE(nxdnStatus_ranFilter() == 0);

    /* Backing out of menus lands in MAIN_VFO, never stale MAIN_MEM */
    press(KEY_ESC);
    REQUIRE(state.ui_screen == MENU_TOP);
    press(KEY_ESC);
    REQUIRE(state.ui_screen == MAIN_VFO);
    REQUIRE(state.settings.memChannel == 0);
}

TEST_CASE("rx_only stays set on Airband and out-of-TX-band across UI paths",
          "[ui][memch][airband]")
{
    start(0);
    const uint16_t z3 = 2 * MEMCH_ZONE_SLOTS;
    for (uint16_t s = 0; s < 5; s++)
        REQUIRE(memch_delete((uint16_t)(z3 + s)) == 0);

    /* Zone 3 has only an Airband FM channel (118.1 MHz) */
    channel_t air;
    memset(&air, 0, sizeof(air));
    air.mode = OPMODE_FM;
    air.bandwidth = BW_25;
    air.power = 1000;
    air.rx_frequency = 118100000;
    air.tx_frequency = 118100000;
    air.rx_only = 1;
    strcpy(air.name, "AIR118");
    REQUIRE(memch_save(z3, &air) == 0);
    REQUIRE(memch_setZone(2) == 0);

    /* 1. From DMR VFO, switching mode to FM seeds from Zone 3 Airband slot */
    state.settings = default_settings;
    state.settings.memChannel = 0;
    memset(&state.channel, 0, sizeof(state.channel));
    state.channel.mode = OPMODE_DMR;
    state.channel.bandwidth = BW_12_5;
    state.channel.power = 1000;
    state.channel.rx_frequency = state.channel.tx_frequency = HZ;
    ui_init();
    state.charge = 100;
    event(0, EVENT_STATUS);
    REQUIRE(state.ui_screen == MAIN_VFO);

    toMode(OPMODE_FM);
    REQUIRE(state.ui_screen == MAIN_VFO);
    REQUIRE(state.channel.rx_frequency == 118100000);
    REQUIRE(state.channel.tx_frequency == 118100000);
    REQUIRE(state.channel.rx_only == 1);

    /* 2. Switching to D-STAR on 118.1 MHz (no D-STAR in Zone 3) keeps rx_only */
    toMode(OPMODE_DSTAR);
    REQUIRE(state.ui_screen == MAIN_VFO);
    REQUIRE(state.channel.rx_frequency == 118100000);
    REQUIRE(state.channel.rx_only == 1);

    /* 3. Channel Edit > Edit VFO saving 118.1 MHz forces rx_only = 1 */
    toMode(OPMODE_FM);
    press(KEY_ENTER); /* MENU_TOP */
    REQUIRE(state.ui_screen == MENU_TOP);
    for (uint8_t i = 0; i < M_CHEDIT; i++)
        press(KEY_DOWN);
    press(KEY_ENTER); /* CHEDIT_ZONES (opens on active zone = Zone 3) */
    REQUIRE(state.ui_screen == CHEDIT_ZONES);
    press(KEY_ENTER); /* CHEDIT_ZONE_ACT (row 0 = Open) */
    REQUIRE(state.ui_screen == CHEDIT_ZONE_ACT);
    press(KEY_ENTER); /* CHEDIT_LIST (slot 1) */
    REQUIRE(state.ui_screen == CHEDIT_LIST);
    press(KEY_ENTER); /* CHEDIT_ACTION */
    REQUIRE(state.ui_screen == CHEDIT_ACTION);
    uint8_t actCount = _ui_cheditActionCount();
    uint8_t vfoAct = 0;
    while (vfoAct < actCount && _ui_cheditActionAt(vfoAct) != CHEDIT_ACT_EDIT_VFO)
        vfoAct++;
    REQUIRE(vfoAct < actCount);
    for (uint8_t a = 0; a < vfoAct; a++)
        press(KEY_DOWN);
    press(KEY_ENTER); /* CHEDIT_FORM for Edit VFO */
    REQUIRE(state.ui_screen == CHEDIT_FORM);
    /* Force rx_only=0 in the form and hit Save */
    ui_chedit_ch.rx_frequency = 118100000;
    ui_chedit_ch.tx_frequency = 146000000;
    ui_chedit_ch.rx_only = 0;
    uint8_t rows = _ui_cheditFormCount();
    uint8_t saveRow = 0;
    while (saveRow < rows && _ui_cheditFormField(saveRow) != CHEDIT_F_SAVE)
        saveRow++;
    REQUIRE(saveRow < rows);
    for (uint8_t r = 0; r < saveRow; r++)
        press(KEY_DOWN);
    press(KEY_ENTER);
    REQUIRE(state.channel.rx_frequency == 118100000);
    REQUIRE(state.channel.tx_frequency == 118100000);
    REQUIRE(state.channel.rx_only == 1);

    /* Cleanup Zone 3 and restore Zone 2 */
    REQUIRE(memch_delete(z3) == 0);
    REQUIRE(memch_setZone(1) == 0);
}

TEST_CASE("Settings > Repeater > Offset syncs RTX and rejects cleanly", "[ui]")
{
    start(0);
    /* Move to FM VFO 145.500 MHz simplex */
    press(KEY_ESC);
    REQUIRE(state.ui_screen == MAIN_VFO);
    state.channel.rx_frequency = 145500000;
    state.channel.tx_frequency = 145500000;
    state.channel.rx_only = 0;

    openSettingsItem(S_REPEATER);
    REQUIRE(state.ui_screen == SETTINGS_REPEATER);
    /* Row 0 is R_OFFSET: enter 600000 Hz (600 kHz) */
    press(KEY_ENTER);
    press(KEY_6);
    press(KEY_0);
    press(KEY_0);
    press(KEY_0);
    press(KEY_0);
    press(KEY_0);
    bool synced = pressSync(KEY_ENTER);
    REQUIRE(synced);
    REQUIRE(state.channel.tx_frequency == 146100000);

    /* Airband frequency rejects offset and exits edit_mode so ESC leaves screen */
    state.channel.rx_frequency = 118100000;
    state.channel.tx_frequency = 118100000;
    press(KEY_ENTER);
    press(KEY_6);
    press(KEY_0);
    press(KEY_0);
    press(KEY_0);
    press(KEY_0);
    press(KEY_0);
    press(KEY_ENTER);
    REQUIRE(state.channel.tx_frequency == 118100000);
    /* Because edit_mode was cleared on rejection, single ESC exits to MENU_SETTINGS */
    press(KEY_ESC);
    REQUIRE(state.ui_screen == MENU_SETTINGS);
}

TEST_CASE("_ui_afterZoneSave keeps lastMemoryIndex on later-slot save",
          "[ui][memch]")
{
    start(0);
    /* Put DMR in both slot 1 (FIRST) and slot 3 (FIRST+2), start on slot 3 */
    channel_t dmr;
    memset(&dmr, 0, sizeof(dmr));
    dmr.mode = OPMODE_DMR;
    dmr.bandwidth = BW_12_5;
    dmr.power = 1000;
    dmr.rx_frequency = dmr.tx_frequency = HZ;
    strcpy(dmr.name, "DMR1");
    REQUIRE(memch_save(FIRST, &dmr) == 0);
    strcpy(dmr.name, "DMR3");
    REQUIRE(memch_save((uint16_t)(FIRST + 2), &dmr) == 0);

    state.settings = default_settings;
    state.settings.memChannel = (uint16_t)(MEMCH_PERSIST_FLAG | (FIRST + 2));
    ui_init();
    state.charge = 100;
    event(0, EVENT_STATUS);
    REQUIRE(state.ui_screen == MAIN_MEM);
    REQUIRE(state.channel_number == 3);
    REQUIRE(strcmp(state.channel.name, "DMR3") == 0);

    /* Save current channel into later slot 8 (FIRST+7) via Menu > Channel edit */
    press(KEY_ENTER); /* MENU_TOP */
    for (uint8_t i = 0; i < M_CHEDIT; i++)
        press(KEY_DOWN);
    press(KEY_ENTER); /* CHEDIT_ZONES (starts on Zone 1 -> DOWN to Zone 2) */
    REQUIRE(state.ui_screen == CHEDIT_ZONES);
    press(KEY_DOWN);  /* Zone 2 */
    press(KEY_ENTER); /* CHEDIT_ZONE_ACT (row 0 = Open) */
    REQUIRE(state.ui_screen == CHEDIT_ZONE_ACT);
    press(KEY_ENTER); /* CHEDIT_LIST (slot 1) */
    REQUIRE(state.ui_screen == CHEDIT_LIST);
    /* Jump directly to slot 8 (FIRST+7, empty) */
    press(KEY_8);
    press(KEY_ENTER); /* CHEDIT_ACTION */
    REQUIRE(state.ui_screen == CHEDIT_ACTION);
    uint8_t actCount = _ui_cheditActionCount();
    uint8_t saveAct = 0;
    while (saveAct < actCount && _ui_cheditActionAt(saveAct) != CHEDIT_ACT_SAVE_VFO)
        saveAct++;
    REQUIRE(saveAct < actCount);
    for (uint8_t a = 0; a < saveAct; a++)
        press(KEY_DOWN);
    press(KEY_ENTER); /* Saves into slot 8, calls _ui_afterZoneSave */
    REQUIRE(memch_used((uint16_t)(FIRST + 7)));

    /* Return to MAIN_MEM, toggle VFO -> MEM: must return to slot 3, NOT slot 1 */
    press(KEY_ESC); /* CHEDIT_ZONE_ACT */
    press(KEY_ESC); /* CHEDIT_ZONES */
    press(KEY_ESC); /* MENU_TOP */
    press(KEY_ESC); /* MAIN_MEM */
    REQUIRE(state.ui_screen == MAIN_MEM);
    REQUIRE(state.channel_number == 3);

    press(KEY_ESC); /* MAIN_VFO */
    REQUIRE(state.ui_screen == MAIN_VFO);
    press(KEY_ESC); /* MAIN_MEM */
    REQUIRE(state.ui_screen == MAIN_MEM);
    REQUIRE(state.channel_number == 3);
    REQUIRE(strcmp(state.channel.name, "DMR3") == 0);

    REQUIRE(memch_delete((uint16_t)(FIRST + 7)) == 0);
}

TEST_CASE("Settings > Radio formats P1/P2 keys without TORCH or REPLAY", "[ui]")
{
    start(0);
    state.settings.keyP1Short = PKEY_ZONES;
    state.settings.keyP1Long = PKEY_LOCK;
    state.settings.keyP2Short = PKEY_SCAN;
    state.settings.keyP2Long = PKEY_MODE_PICK;
    last_state = state;
    last_state.ui_screen = SETTINGS_RADIO;

    uint8_t rows = _ui_radioRows(SETTINGS_RADIO);
    int checked = 0;
    for (uint8_t r = 0; r < rows; r++) {
        uint8_t item = _ui_radioItemAt(SETTINGS_RADIO, r);
        char buf[32];
        if (item == R_P1_SHORT) {
            REQUIRE(_ui_getRadioValueName(buf, sizeof(buf), r) == 0);
            REQUIRE(strcmp(buf, "Zones") == 0);
            checked++;
        } else if (item == R_P1_LONG) {
            REQUIRE(_ui_getRadioValueName(buf, sizeof(buf), r) == 0);
            REQUIRE(strcmp(buf, "Lock") == 0);
            checked++;
        } else if (item == R_P2_SHORT) {
            REQUIRE(_ui_getRadioValueName(buf, sizeof(buf), r) == 0);
            REQUIRE(strcmp(buf, "Scan") == 0);
            checked++;
        } else if (item == R_P2_LONG) {
            REQUIRE(_ui_getRadioValueName(buf, sizeof(buf), r) == 0);
            REQUIRE(strcmp(buf, "Mode") == 0);
            checked++;
        }
    }
    REQUIRE(checked == 4);
}

TEST_CASE("M17 short ESC toggles VFO/MEM when idle (opStatus==RX, lsfOk==false)",
          "[ui][memch][m17]")
{
    static pthread_mutex_t rtxMut = PTHREAD_MUTEX_INITIALIZER;
    start(0);
    /* Save an M17 channel in Zone 2 slot 6 (FIRST+5) */
    channel_t m17;
    memset(&m17, 0, sizeof(m17));
    m17.mode = OPMODE_M17;
    m17.bandwidth = BW_12_5;
    m17.power = 1000;
    m17.rx_frequency = m17.tx_frequency = HZ;
    strcpy(m17.name, "M17_CH");
    REQUIRE(memch_save((uint16_t)(FIRST + 5), &m17) == 0);

    /* Put RTX into real idle M17 RX state: opStatus == RX, lsfOk == false */
    rtx_init(&rtxMut);
    rtxStatus_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.opMode = OPMODE_M17;
    cfg.rxFrequency = cfg.txFrequency = HZ;
    cfg.sqlLevel = 15;
    cfg.txDisable = true;
    rtx_configure(&cfg);
    for (int i = 0; i < 4; i++)
        rtx_task();
    rtxStatus_t st = rtx_getCurrentStatus();
    REQUIRE(st.opStatus == RX);
    REQUIRE_FALSE(st.lsfOk);

    /* Switch UI to M17 VFO and verify short ESC toggles VFO -> MEM -> VFO */
    press(KEY_ESC); /* to MAIN_VFO */
    REQUIRE(state.ui_screen == MAIN_VFO);
    toMode(OPMODE_M17);
    REQUIRE(state.ui_screen == MAIN_VFO);
    REQUIRE(state.channel.mode == OPMODE_M17);

    press(KEY_ESC);
    REQUIRE(state.ui_screen == MAIN_MEM);
    REQUIRE(state.channel.mode == OPMODE_M17);
    REQUIRE(strcmp(state.channel.name, "M17_CH") == 0);

    press(KEY_ESC);
    REQUIRE(state.ui_screen == MAIN_VFO);
    REQUIRE(state.channel.mode == OPMODE_M17);

    rtx_terminate();
    REQUIRE(memch_delete((uint16_t)(FIRST + 5)) == 0);
}
