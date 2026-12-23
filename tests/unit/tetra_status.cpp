/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* The call shown and played (TetraStatus.c), the rest of the mode stubbed */

#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <tetra/tetra.h>
#include "interfaces/delays.h"
#include "protocols/TETRA/TetraConfig.h"
#include "protocols/TETRA/TetraFocus.h"
#include "protocols/TETRA/TetraIds.h"
#include "protocols/TETRA/TetraSpeech.h"
#include "protocols/TETRA/TetraStatus.h"

static long long now;
static unsigned played;

extern "C" {
long long getTick()
{
    return now;
}
bool tetraIds_isAlarm(uint32_t ssi)
{
    return ssi == 999;
}
bool tetraConfig_alarmBeep(void)
{
    return false;
}
void tetraSpeech_alert(void)
{
}
void tetraSpeech_traffic(const struct tetra_traffic *)
{
    played++;
}
int tetra_sds_parse_text(const struct tetra_sds *, struct tetra_sds_text *)
{
    return -1;
}
int tetra_sds_text_utf8(const struct tetra_sds_text *, char *, size_t)
{
    return -1;
}
}

static void start()
{
    now += 100000;
    played = 0;
    tetraStatus_setCallee(0, 0, false);
    tetraStatus_reset();
}

static void call(enum tetra_call_what what, uint16_t id, uint8_t marker,
                 uint32_t dst, uint32_t src, bool encrypted = false)
{
    struct tetra_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = TETRA_EV_CALL;
    ev.u.call.what = what;
    ev.u.call.call_id = id;
    ev.u.call.usage_marker = marker;
    ev.u.call.dst_ssi = dst;
    ev.u.call.src_ssi = src;
    ev.u.call.group = true;
    ev.u.call.encrypted = encrypted;
    tetraStatus_onEvent(NULL, &ev);
}

static void traffic(uint16_t id, uint8_t marker, uint32_t talker)
{
    struct tetra_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = TETRA_EV_TRAFFIC;
    ev.u.traffic.call_id = id;
    ev.u.traffic.usage_marker = marker;
    ev.u.traffic.talker_ssi = talker;
    tetraStatus_onEvent(NULL, &ev);
}

static struct tetraStatus get()
{
    struct tetraStatus s;
    tetra_getStatus(&s);
    return s;
}

TEST_CASE("TETRA traffic of a missed setup drops the last call's parties",
          "[tetra][status]")
{
    start();
    call(TETRA_CALL_SETUP, 8, 3, 1001, 501);
    traffic(8, 3, 501);
    REQUIRE(get().callDst == 1001);

    SECTION("the call shown fell silent")
    {
        now += TETRA_FOCUS_HANG_MS;
        traffic(9, 4, 0);
        REQUIRE(get().call);
        REQUIRE(get().callId == 9); // what red skips
        REQUIRE(get().callDst == 0);
        REQUIRE_FALSE(get().callGroup);
        REQUIRE(get().talker == 0);
        REQUIRE(get().txStart == now);

        // Its parties, once heard
        call(TETRA_CALL_TX_GRANTED, 9, 4, 1002, 502);
        REQUIRE(get().callDst == 1002);
        REQUIRE(get().talker == 502);
    }

    SECTION("the call shown was released, its number used again")
    {
        call(TETRA_CALL_RELEASE, 8, 3, 0, 0);
        traffic(8, 4, 503);
        REQUIRE(get().callId == 8);
        REQUIRE(get().callDst == 0);
        REQUIRE(get().talker == 503);
    }

    SECTION("what was heard of the call meanwhile is shown")
    {
        // Declined: call 8 has the focus
        call(TETRA_CALL_SETUP, 9, 4, 1002, 502);
        REQUIRE(get().callDst == 1001);
        now += TETRA_FOCUS_HANG_MS;
        tetraStatus_setCallee(9, 1002, true);
        traffic(9, 4, 502);
        REQUIRE(get().callId == 9);
        REQUIRE(get().callDst == 1002);
        REQUIRE(get().callGroup);
    }

    SECTION("a marker of no known call: nothing is known")
    {
        now += TETRA_FOCUS_HANG_MS;
        traffic(0, 5, 0);
        REQUIRE(get().callId == 0);
        REQUIRE(get().callDst == 0);
    }

    SECTION("the same call goes on: all of it stays")
    {
        traffic(0, 3, 0); // placed by its marker
        now += TETRA_FOCUS_HANG_MS;
        traffic(8, 3, 0);
        REQUIRE(get().callId == 8);
        REQUIRE(get().callDst == 1001);
        REQUIRE(get().talker == 501);
    }
    REQUIRE(played >= 2);
}

TEST_CASE("TETRA encryption and alarm do not pass to another call",
          "[tetra][status]")
{
    start();
    call(TETRA_CALL_SETUP, 8, 3, 999, 501, true);
    REQUIRE(get().callEncrypted);
    REQUIRE(get().callAlarm);
    traffic(9, 4, 0); // clear speech takes over at once
    REQUIRE(get().callId == 9);
    REQUIRE_FALSE(get().callEncrypted);
    REQUIRE_FALSE(get().callAlarm);
}

TEST_CASE("TETRA speech on a followed carrier keeps the call shown",
          "[tetra][status]")
{
    start();
    tetraStatus_select(8, 1001, 501, true);
    tetraStatus_setFollow(392000000);
    for (int i = 0; i < 100; i++, now += 57)
        traffic(i % 2 ? 8 : 0, i % 2 ? 3 : 0, 501);

    call(TETRA_CALL_SETUP, 9, 4, 1002, 502);
    REQUIRE(get().callId == 8);
    REQUIRE(get().callDst == 1001);
    REQUIRE(played == 100);

    // Silent, it gives way
    now += TETRA_FOCUS_HANG_MS;
    call(TETRA_CALL_SETUP, 9, 4, 1002, 502);
    REQUIRE(get().callId == 9);
}
