/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * What the C62 does to received audio and to its own calibration: noise
 * reduction, FM noise squelch, airband limits, power and squelch calibration.
 */

#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>
#include "core/airband.h"
#include "core/noise_squelch.h"
#include "core/rx_nr.h"
#include "core/crc.h"
#include "rf_cal_c62.h"

static const float pi = 3.14159265f;

static double power(const std::vector<int16_t> &v, size_t from, size_t to)
{
    double sum = 0;
    for (size_t i = from; i < to; i++)
        sum += (double)v[i] * v[i];
    return sum / (double)(to - from);
}

static std::vector<int16_t> noise(size_t n, int amplitude)
{
    std::vector<int16_t> v(n);
    uint32_t lfsr = 1;
    float y = 0;
    for (auto &s : v) {
        lfsr = lfsr * 1664525u + 1013904223u;
        float x = (float)(int32_t)lfsr / 2147483648.0f * (float)amplitude;
        y += 0.3f * (x - y); /* Within the speech band, mostly */
        s = (int16_t)y;
    }
    return v;
}

static void run(std::vector<int16_t> &v, uint8_t level, bool am)
{
    for (size_t i = 0; i < v.size(); i += 480)
        rxNr_process(&v[i], std::min<size_t>(480, v.size() - i), 1, level, am);
}

TEST_CASE("Noise reduction turns steady noise down by its level", "[rx_nr]")
{
    const size_t n = 3 * 48000;
    double before = power(noise(n, 6000), n - 48000, n);
    double last = before;
    for (uint8_t level : { 1, 5, 10 }) {
        auto v = noise(n, 6000);
        rxNr_reset();
        run(v, level, false);
        double after = power(v, n - 48000, n);
        REQUIRE(after < last);
        last = after;
    }
    REQUIRE(10 * log10(last / before) < -15.0);

    auto am = noise(n, 6000);
    rxNr_reset();
    run(am, 10, true);
    double amDb = 10 * log10(power(am, n - 48000, n) / before);
    REQUIRE(amDb < -5.0);
    REQUIRE(amDb > 10 * log10(last / before));
}

TEST_CASE("Noise reduction keeps speech-like bursts", "[rx_nr]")
{
    /* 800 Hz, 0.25 s on and off, 20 dB over the noise */
    const size_t n = 4 * 48000;
    auto v = noise(n, 1500);
    for (size_t i = 0; i < n; i++)
        if ((i / 12000) % 2)
            v[i] = (int16_t)(v[i] + 6000 * sinf(2 * pi * 800 * i / 48000));
    auto in = v;
    rxNr_reset();
    run(v, 10, false);
    const size_t delay = 1632; /* 34 ms */
    size_t on = 13 * 12000 + 3000;
    double kept = power(v, on + delay, on + delay + 6000)
                / power(in, on, on + 6000);
    REQUIRE(10 * log10(kept) > -2.0);
    REQUIRE(10 * log10(kept) < 1.0);
}

TEST_CASE("Noise reduction leaves the other side and level 0 alone",
          "[rx_nr]")
{
    auto v = noise(9600, 6000);
    auto in = v;
    rxNr_reset();
    rxNr_process(v.data(), v.size(), 1, 0, false);
    REQUIRE(v == in);
    rxNr_process(v.data(), v.size(), 1, 11, false);
    REQUIRE(v == in);
    rxNr_process(v.data(), v.size() / 2, 2, 5, false);
    for (size_t i = 1; i < v.size(); i += 2)
        REQUIRE(v[i] == in[i]);

    std::vector<int16_t> silence(48000, 0);
    rxNr_reset();
    run(silence, 10, false);
    REQUIRE(power(silence, 0, silence.size()) == 0.0);
}

TEST_CASE("Noise squelch: all three open it, any one closes it", "[squelch]")
{
    const struct noiseSquelch lim = { 80, 50, 54, 70, 1, 20 };
    REQUIRE(noiseSquelch_valid(&lim));
    struct rxQuality q = { 80, 54, 1 };
    REQUIRE(noiseSquelch_opens(&lim, &q, false));
    for (struct rxQuality bad : { rxQuality{ 79, 54, 1 }, rxQuality{ 80, 55, 1 },
                                  rxQuality{ 80, 54, 2 } }) {
        REQUIRE_FALSE(noiseSquelch_opens(&lim, &bad, false));
        /* Between the limits: as it was */
        REQUIRE_FALSE(noiseSquelch_closes(&lim, &bad, false));
    }
    for (struct rxQuality bad : { rxQuality{ 49, 0, 0 }, rxQuality{ 300, 71, 0 },
                                  rxQuality{ 300, 0, 21 } })
        REQUIRE(noiseSquelch_closes(&lim, &bad, false));
    /* AM: the RSSI alone */
    struct rxQuality am = { 300, 127, 255 };
    REQUIRE(noiseSquelch_opens(&lim, &am, true));
    REQUIRE_FALSE(noiseSquelch_closes(&lim, &am, true));
    /* and 4 dB below the opening it closes */
    am.rssi = 72;
    REQUIRE_FALSE(noiseSquelch_closes(&lim, &am, true));
    am.rssi = 71;
    REQUIRE(noiseSquelch_closes(&lim, &am, true));
}

TEST_CASE("Airband limits", "[airband]")
{
    REQUIRE_FALSE(airband_contains(117974999));
    REQUIRE(airband_contains(117975000));
    REQUIRE(airband_contains(121500000));
    REQUIRE(airband_contains(136999999));
    REQUIRE_FALSE(airband_contains(137000000));
}

/* A journal as the OEM firmware writes it, with made-up figures */
static const size_t REC = 0xBDC;

static void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void seal(uint8_t *r)
{
    uint8_t sum = 0;
    for (size_t i = 4; i < REC; i++)
        sum = (uint8_t)(sum + r[i]);
    r[0] = 'Z';
    r[1] = sum;
    put16(r + 2, (uint16_t)REC);
}

static void record(uint8_t *r, uint16_t duty)
{
    static const uint32_t hz[10] = { 400000000, 420000000, 440000000,
                                     460000000, 480000000, 136000000,
                                     146000000, 156000000, 166000000,
                                     174000000 };
    memset(r, 0, REC);
    for (size_t i = 0; i < 10; i++) {
        uint8_t *row = r + 0x450 + 36 * i;
        put32(row, hz[i]);
        put16(row + 4, 35);
        put16(row + 6, (uint16_t)(duty + i));
        put16(row + 8, 65);
        put16(row + 10, 100);
    }
    seal(r);
}

/* The settings storage */
static std::map<uint16_t, std::vector<uint8_t>> store;
static bool storeFails;

extern "C" int rfCal_load(uint16_t id, void *buf, size_t len)
{
    auto r = store.find(id);
    if (r == store.end())
        return -1;
    memset(buf, 0, len);
    memcpy(buf, r->second.data(), std::min(len, r->second.size()));
    return 0;
}

extern "C" int rfCal_store(uint16_t id, const void *buf, size_t len)
{
    if (storeFails)
        return -1;
    const uint8_t *p = (const uint8_t *)buf;
    store[id].assign(p, p + len);
    return 0;
}

static std::vector<uint8_t> journal(uint16_t duty)
{
    std::vector<uint8_t> flash(0x10000, 0xFF);
    record(&flash[0], duty);
    return flash;
}

TEST_CASE("Factory calibration of the C62", "[rf_cal]")
{
    store.clear();
    std::vector<uint8_t> flash(0x10000, 0xFF);
    rfCal_init(flash.data(), flash.size());
    REQUIRE(rfCal_powerStatus() == RF_CAL_NO_FACTORY);
    REQUIRE(rfCal_squelchStatus() == RF_CAL_NO_FACTORY);
    REQUIRE(rfCal_duty(430000000, 5000) == 0);
    struct noiseSquelch s;
    rfCal_squelch(430000000, 7, &s);
    REQUIRE(s.openRssi == 130);

    record(&flash[0], 50);
    record(&flash[REC], 60);
    rfCal_init(flash.data(), flash.size());
    REQUIRE(rfCal_powerStatus() == RF_CAL_DEFAULT);
    /* The newest record; between points, and past both ends */
    REQUIRE(rfCal_duty(400000000, 5000) == 600);
    REQUIRE(rfCal_duty(410000000, 5000) == 605);
    REQUIRE(rfCal_duty(480000000, 5000) == 640);
    REQUIRE(rfCal_duty(600000000, 5000) == 640);
    REQUIRE(rfCal_duty(200000000, 5000) == 600);
    REQUIRE(rfCal_duty(180000000, 5000) == 690);
    REQUIRE(rfCal_duty(130000000, 5000) == 650);
    /* 5 to 10 W on a line */
    REQUIRE(rfCal_duty(400000000, 6000) == 680);
    REQUIRE(rfCal_duty(400000000, 10000) == 1000);
    REQUIRE(rfCal_duty(400000000, 1000) == 600);

    /* A damaged newest record, or figures that cannot be: the one before */
    flash[REC + 0x460] ^= 1;
    rfCal_init(flash.data(), flash.size());
    REQUIRE(rfCal_duty(400000000, 5000) == 500);
    record(&flash[REC], 95);
    rfCal_init(flash.data(), flash.size());
    REQUIRE(rfCal_duty(400000000, 5000) == 500);
}

TEST_CASE("Power calibration changed and kept", "[rf_cal]")
{
    store.clear();
    storeFails = false;
    auto flash = journal(60);
    rfCal_init(flash.data(), flash.size());

    const uint16_t good[6] = { 610, 650, 700, 750, 800, 900 };
    const uint16_t low[6] = { 590, 650, 700, 750, 800, 900 };
    const uint16_t flat[6] = { 610, 650, 650, 750, 800, 900 };
    const uint16_t high[6] = { 610, 650, 700, 750, 800, 1001 };
    REQUIRE_FALSE(rfCal_setPower(false, 0, 400000000, low));
    REQUIRE_FALSE(rfCal_setPower(false, 0, 400000000, flat));
    REQUIRE_FALSE(rfCal_setPower(false, 0, 400000000, high));
    REQUIRE_FALSE(rfCal_setPower(false, 0, 400000001, good));
    REQUIRE_FALSE(rfCal_setPower(false, 5, 400000000, good));
    storeFails = true;
    REQUIRE_FALSE(rfCal_setPower(false, 0, 400000000, good));
    storeFails = false;
    REQUIRE(rfCal_duty(400000000, 10000) == 1000);
    REQUIRE(rfCal_setPower(false, 0, 400000000, good));
    REQUIRE(store[5].size() == 0x84);

    rfCal_init(flash.data(), flash.size());
    REQUIRE(rfCal_powerStatus() == RF_CAL_PARTIAL);
    REQUIRE(rfCal_powerMask() == 1);
    REQUIRE(rfCal_duty(400000000, 10000) == 900);
    REQUIRE(rfCal_duty(420000000, 10000) == 1000);

    for (uint8_t p = 0; p < 10; p++) {
        uint32_t hz;
        uint16_t d[6];
        REQUIRE(rfCal_getPower(p >= 5, p % 5, &hz, d));
        REQUIRE(rfCal_setPower(p >= 5, p % 5, hz, d));
    }
    REQUIRE(rfCal_powerStatus() == RF_CAL_ALL);

    /* Another radio's, or damaged: not used */
    auto other = journal(61);
    rfCal_init(other.data(), other.size());
    REQUIRE(rfCal_powerStatus() == RF_CAL_DAMAGED);
    REQUIRE(rfCal_duty(400000000, 10000) == 1000);
    store[5][20] ^= 1;
    rfCal_init(flash.data(), flash.size());
    REQUIRE(rfCal_powerStatus() == RF_CAL_DAMAGED);
}

TEST_CASE("Squelch calibration changed and kept", "[rf_cal]")
{
    store.clear();
    storeFails = false;
    auto flash = journal(60);
    rfCal_init(flash.data(), flash.size());

    const struct noiseSquelch good = { 100, 90, 30, 60, 3, 9 };
    const struct noiseSquelch bad = { 90, 100, 30, 60, 3, 9 };
    REQUIRE_FALSE(rfCal_setSquelch(true, 4, 9, 174000000, &bad));
    REQUIRE_FALSE(rfCal_setSquelch(true, 4, 0, 174000000, &good));
    REQUIRE_FALSE(rfCal_setSquelch(true, 4, 10, 174000000, &good));
    REQUIRE_FALSE(rfCal_setSquelch(true, 4, 9, 166000000, &good));
    REQUIRE(rfCal_setSquelch(true, 4, 9, 174000000, &good));
    REQUIRE(store[9].size() == 0xEC);

    rfCal_init(flash.data(), flash.size());
    REQUIRE(rfCal_squelchStatus() == RF_CAL_PARTIAL);
    REQUIRE(rfCal_squelchMask() == 1u << 9);
    REQUIRE(rfCal_squelchRows() == 1);
    struct noiseSquelch s;
    rfCal_squelch(174000000, 9, &s);
    REQUIRE(memcmp(&s, &good, sizeof(s)) == 0);
    /* Half way to the next point, which has 170 */
    rfCal_squelch(170000000, 9, &s);
    REQUIRE(s.openRssi == 135);
    rfCal_squelch(174000000, 8, &s);
    REQUIRE(s.openRssi == 150);

    /* Each level asks for more than the one before; the first for -135 dBm */
    struct noiseSquelch less;
    rfCal_squelch(430000000, 1, &less);
    REQUIRE(less.openRssi / 2 - 160 == -135);
    for (uint8_t l = 2; l <= NOISE_SQL_LEVELS; l++) {
        rfCal_squelch(430000000, l, &s);
        REQUIRE(noiseSquelch_valid(&s));
        REQUIRE(s.openRssi > less.openRssi);
        REQUIRE(s.openNoise <= less.openNoise);
        REQUIRE(s.openGlitch <= less.openGlitch);
        less = s;
    }

    /* A level not changed is this firmware's, whatever the record has */
    std::vector<uint8_t> &r = store[9];
    r[0x12 + 54 + 7 * 6] = 160; /* Row 9, level 8, opening RSSI */
    uint16_t crc = crc_ccitt(r.data(), r.size() - 2);
    memcpy(&r[r.size() - 2], &crc, 2);
    rfCal_init(flash.data(), flash.size());
    REQUIRE(rfCal_squelchStatus() == RF_CAL_PARTIAL);
    rfCal_squelch(174000000, 8, &s);
    REQUIRE(s.openRssi == 150);
    rfCal_squelch(174000000, 9, &s);
    REQUIRE(memcmp(&s, &good, sizeof(s)) == 0);

    for (uint8_t p = 0; p < 10; p++)
        for (uint8_t l = 1; l <= 9; l++) {
            uint32_t hz;
            REQUIRE(rfCal_getSquelch(p >= 5, p % 5, l, &hz, &s));
            REQUIRE(rfCal_setSquelch(p >= 5, p % 5, l, hz, &s));
        }
    REQUIRE(rfCal_squelchStatus() == RF_CAL_ALL);
    REQUIRE(rfCal_squelchRows() == 90);
    store[8][40] ^= 1;
    rfCal_init(flash.data(), flash.size());
    REQUIRE(rfCal_squelchStatus() == RF_CAL_DAMAGED);
}
