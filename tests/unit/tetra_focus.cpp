/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>
#include "protocols/TETRA/TetraFocus.h"

TEST_CASE("TETRA focus keeps the first call", "[tetra][focus]")
{
    tetraFocus f;
    tetraFocus_init(&f);

    // Call 8 starts, call 9 starts on another slot meanwhile
    REQUIRE(tetraFocus_offer(&f, 8, 3, false, true, 0));
    REQUIRE_FALSE(tetraFocus_offer(&f, 9, 4, false, true, 100));
    REQUIRE(tetraFocus_offer(&f, 8, 3, false, true, 200));

    // A pause shorter than the hang time keeps it
    REQUIRE_FALSE(
        tetraFocus_offer(&f, 9, 4, false, true, 200 + TETRA_FOCUS_HANG_MS - 1));
    REQUIRE(
        tetraFocus_offer(&f, 8, 3, false, true, 200 + TETRA_FOCUS_HANG_MS - 1));

    // Silent for the hang time: the other call takes over
    long long t = 200 + 2 * TETRA_FOCUS_HANG_MS;
    REQUIRE(tetraFocus_offer(&f, 9, 4, false, true, t));
    REQUIRE_FALSE(tetraFocus_offer(&f, 8, 3, false, true, t + 10));
}

TEST_CASE("TETRA focus matches traffic by usage marker", "[tetra][focus]")
{
    tetraFocus f;
    tetraFocus_init(&f);

    // The call event gives both, traffic only the usage marker
    REQUIRE(tetraFocus_offer(&f, 8, 3, false, true, 0));
    REQUIRE(tetraFocus_offer(&f, 0, 3, false, true, 10));
    REQUIRE_FALSE(tetraFocus_offer(&f, 0, 4, false, true, 20));

    // Traffic first, the call identifier learnt later
    tetraFocus_init(&f);
    REQUIRE(tetraFocus_offer(&f, 0, 5, false, true, 0));
    REQUIRE(tetraFocus_offer(&f, 12, 5, false, true, 10));
    REQUIRE(tetraFocus_offer(&f, 12, 0, false, true, 20));
    REQUIRE_FALSE(tetraFocus_offer(&f, 13, 6, false, true, 30));

    // Traffic that cannot be placed only takes a free focus
    REQUIRE_FALSE(tetraFocus_offer(&f, 0, 0, false, true, 40));
}

TEST_CASE("TETRA focus gives way to an alarm and on release", "[tetra][focus]")
{
    tetraFocus f;
    tetraFocus_init(&f);

    REQUIRE(tetraFocus_offer(&f, 8, 3, false, true, 0));
    REQUIRE(tetraFocus_offer(&f, 40, 7, true, true, 10));
    REQUIRE_FALSE(tetraFocus_offer(&f, 8, 3, false, true, 20));

    // Another alarm does not take over from an alarm
    REQUIRE_FALSE(tetraFocus_offer(&f, 41, 9, true, true, 30));

    // Released: the next call takes it at once
    tetraFocus_release(&f, 99);
    REQUIRE_FALSE(tetraFocus_offer(&f, 8, 3, false, true, 40));
    tetraFocus_release(&f, 40);
    REQUIRE(tetraFocus_offer(&f, 8, 3, false, true, 50));
}

TEST_CASE("TETRA focus prefers playable speech over encrypted/data calls",
          "[tetra][focus]")
{
    tetraFocus f;
    tetraFocus_init(&f);

    // Encrypted call takes free focus, then clear speech preempts immediately
    REQUIRE(tetraFocus_offer(&f, 10, 2, false, false, 0));
    REQUIRE(tetraFocus_offer(&f, 11, 3, false, true, 50));
    REQUIRE_FALSE(tetraFocus_offer(&f, 10, 2, false, false, 100));

    // Unplayable alarm does not preempt playable speech
    REQUIRE_FALSE(tetraFocus_offer(&f, 12, 4, true, false, 150));

    // Clear call turns encrypted mid-call: another clear call can preempt it
    REQUIRE(tetraFocus_offer(&f, 11, 3, false, false, 200));
    REQUIRE(tetraFocus_offer(&f, 13, 5, false, true, 250));
}

TEST_CASE("TETRA focus is held by speech on a followed carrier",
          "[tetra][focus]")
{
    tetraFocus f;
    tetraFocus_init(&f);

    // Nothing to hold
    tetraFocus_hold(&f, 8, 0);
    REQUIRE_FALSE(f.active);

    REQUIRE(tetraFocus_offer(&f, 8, 3, false, true, 0));
    tetraFocus_hold(&f, 8, 1500);
    REQUIRE_FALSE(tetraFocus_offer(&f, 9, 4, false, true, 2500));
    tetraFocus_hold(&f, 0, 3000);
    REQUIRE_FALSE(tetraFocus_offer(&f, 9, 4, false, true, 4500));

    // Not by another call's
    tetraFocus_hold(&f, 7, 4500);
    REQUIRE(tetraFocus_offer(&f, 9, 4, false, true,
                             3000 + TETRA_FOCUS_HANG_MS));
}

TEST_CASE("TETRA focus keeps direct mode speech, which names no call",
          "[tetra][focus]")
{
    tetraFocus f;
    tetraFocus_init(&f);

    for (long long t = 0; t < 5000; t += 60)
        REQUIRE(tetraFocus_offer(&f, 0, 0, false, true, t));

    // Not taken for a call that is named
    tetraFocus_init(&f);
    REQUIRE(tetraFocus_offer(&f, 8, 3, false, true, 0));
    REQUIRE_FALSE(tetraFocus_offer(&f, 0, 0, false, true, 100));
}
