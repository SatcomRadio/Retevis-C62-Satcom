/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>
#include "core/dsp.h"

/* A sine at 48 kHz run through a decimator; the output rms (after the filter
 * has settled) over the input rms, in dB */
template <typename F>
static double gainDb(double hz, F decimate)
{
    const double rate = 48000.0;
    const double amp = 8000.0;
    const int n = 48000;
    double inSq = 0, outSq = 0;
    int outCount = 0;

    for (int i = 0; i < n; i++) {
        int16_t s = static_cast<int16_t>(
            std::lround(amp * std::sin(2.0 * M_PI * hz * i / rate)));
        double x = s;
        if (decimate(&s) && i > 4800) {
            outSq += static_cast<double>(s) * s;
            outCount++;
        }
        if (i > 4800)
            inSq += x * x;
    }

    double inRms = std::sqrt(inSq / (n - 4801));
    double outRms = std::sqrt(outSq / outCount);
    return 20.0 * std::log10(outRms / inRms);
}

static double firGain(double hz)
{
    struct firDecimatorState st;
    dsp_firDecimatorInit(&st, 6);
    return gainDb(hz, [&](int16_t *s) { return dsp_firDecimator(&st, s); });
}

static double avgGain(double hz)
{
    struct decimatorState st;
    dsp_resetState(st);
    return gainDb(hz, [&](int16_t *s) { return dsp_decimator(&st, s, 6); });
}

TEST_CASE("FIR decimation by 6 keeps the speech band",
          "[dsp][fir]")
{
    CHECK(std::fabs(firGain(300.0)) < 0.5);
    CHECK(std::fabs(firGain(1000.0)) < 0.5);
    CHECK(std::fabs(firGain(2500.0)) < 1.0);
    CHECK(firGain(3300.0) > -3.0);
}

TEST_CASE("FIR decimation by 6 cuts what would fold into the speech",
          "[dsp][fir]")
{
    // A 7 kHz tone folds to 1 kHz at 8 kHz; the same for 5 kHz to 3 kHz
    CHECK(firGain(5000.0) < -50.0);
    CHECK(firGain(6000.0) < -50.0);
    CHECK(firGain(7000.0) < -50.0);
    CHECK(firGain(10000.0) < -50.0);

    // The average used before was far weaker
    CHECK(avgGain(7000.0) > -25.0);
    CHECK(firGain(7000.0) < avgGain(7000.0) - 30.0);
}

TEST_CASE("FIR decimation passes DC and gives one output per ratio",
          "[dsp][fir]")
{
    struct firDecimatorState st;
    dsp_firDecimatorInit(&st, 6);

    int outputs = 0;
    int16_t last = 0;
    for (int i = 0; i < 1200; i++) {
        int16_t s = 1000;
        if (dsp_firDecimator(&st, &s)) {
            outputs++;
            last = s;
        }
    }

    CHECK(outputs == 200);
    CHECK(std::abs(last - 1000) <= 1);
}

TEST_CASE("FIR decimation clips instead of wrapping",
          "[dsp][fir]")
{
    struct firDecimatorState st;
    dsp_firDecimatorInit(&st, 6);

    // A full scale square wave at 400 Hz overshoots the filter's output
    int16_t maxOut = 0, minOut = 0;
    for (int i = 0; i < 4800; i++) {
        int16_t s = ((i / 60) & 1) ? 32767 : -32768;
        if (dsp_firDecimator(&st, &s)) {
            if (s > maxOut) maxOut = s;
            if (s < minOut) minOut = s;
        }
    }

    CHECK(maxOut > 30000);
    CHECK(minOut < -30000);
}

TEST_CASE("Soft clip leaves the speech alone and rounds off the peaks",
          "[dsp][softclip]")
{
    CHECK(dsp_softClip(0) == 0);
    CHECK(dsp_softClip(1000) == 1000);
    CHECK(dsp_softClip(-1000) == -1000);
    CHECK(dsp_softClip(16384) == 16384);
    CHECK(dsp_softClip(-16384) == -16384);

    // Above the knee: lower than the input, never past full scale, rising
    int16_t prev = 16384;
    for (int32_t x = 16385; x < 600000; x += 997) {
        int16_t y = dsp_softClip(x);
        CHECK(y >= prev);
        CHECK(y <= 32767);
        CHECK(y < x);
        CHECK(dsp_softClip(-x) == -y);
        prev = y;
    }

    CHECK(dsp_softClip(INT32_MAX) <= 32767);
    CHECK(dsp_softClip(INT32_MIN + 1) >= -32767);
    CHECK(dsp_softClip(1000000) > 31500);
}
