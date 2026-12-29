/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>
#include "core/airband.h"

TEST_CASE("Airband limits", "[airband]")
{
    REQUIRE_FALSE(airband_isAm(107999990));
    REQUIRE(airband_isAm(108000000));
    REQUIRE(airband_isAm(118100000));
    REQUIRE(airband_isAm(136999990));
    REQUIRE_FALSE(airband_isAm(137000000));
    REQUIRE_FALSE(airband_isAm(0));
    REQUIRE_FALSE(airband_isAm(146000000));
}

TEST_CASE("8.33 kHz steps stay on the 25 kHz raster", "[airband]")
{
    uint32_t hz = 118000000;
    hz = airband_step(hz, AIRBAND_STEP_HZ, true);
    REQUIRE(hz == 118008333);
    hz = airband_step(hz, AIRBAND_STEP_HZ, true);
    REQUIRE(hz == 118016667);
    hz = airband_step(hz, AIRBAND_STEP_HZ, true);
    REQUIRE(hz == 118025000);

    // Up through the band and back, 19 MHz of it
    for (int i = 0; i < 2277; i++)
        hz = airband_step(hz, AIRBAND_STEP_HZ, true);
    REQUIRE(hz == 137000000);
    for (int i = 0; i < 2280; i++)
        hz = airband_step(hz, AIRBAND_STEP_HZ, false);
    REQUIRE(hz == 118000000);

    // From a frequency typed off the raster, onto it
    REQUIRE(airband_step(118008300, AIRBAND_STEP_HZ, true) == 118016667);
    // The highest frequency a channel receives on does not overflow
    REQUIRE(airband_step(1300000000, AIRBAND_STEP_HZ, false) == 1299991667);
}

TEST_CASE("Other steps are plain", "[airband]")
{
    REQUIRE(airband_step(118000000, 12500, true) == 118012500);
    REQUIRE(airband_step(137000000, 6250, false) == 136993750);
}
