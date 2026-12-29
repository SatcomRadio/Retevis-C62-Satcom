/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The BK4819 driver's CTCSS frequency word (REG_07), as sent on its SPI bus.
 */

#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include "core/cps.h"
#include "drivers/baseband/BK4819.h"

extern "C" void delayUs(unsigned int)
{
}

static uint8_t bus[8];
static size_t busLen;
static uint16_t reg07;

static int transfer(const struct spiDevice *, const void *tx, void *,
                    const size_t size)
{
    for (size_t i = 0; (tx != NULL) && (i < size) && (busLen < 8); i++)
        bus[busLen++] = ((const uint8_t *)tx)[i];
    return 0;
}

static void select(const struct gpioDev *, const uint8_t)
{
    busLen = 0;
}

static void deselect(const struct gpioDev *, const uint8_t)
{
    if ((busLen == 3) && (bus[0] == BK4819_REG_07))
        reg07 = (uint16_t)((bus[1] << 8) | bus[2]);
}

TEST_CASE("CTCSS words of all the tones", "[bk4819]")
{
    struct gpioApi api = {};
    api.set = deselect;
    api.clear = select;
    const struct gpioDev port = { &api, NULL };
    const struct spiDevice spi = { transfer, NULL, NULL };
    const struct BK4819 dev = { &spi, { &port, 0 } };

    for (int i = 0; i < CTCSS_FREQ_NUM; i++) {
        INFO("tone " << ctcss_tone[i]);
        /* 26 MHz crystal: 20.64888 a hertz, tones in tenths */
        long word = std::lround(ctcss_tone[i] * 2.064888);
        reg07 = 0;
        bk4819_enable_tx_ctcss(&dev, ctcss_tone[i]);
        REQUIRE(reg07 == word);
        reg07 = 0;
        bk4819_enable_rx_ctcss(&dev, ctcss_tone[i]);
        REQUIRE(reg07 == word);
    }
}
