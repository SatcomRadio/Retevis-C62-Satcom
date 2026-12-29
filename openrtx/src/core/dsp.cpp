/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/dsp.h"
#include <cmath>
#include <cstring>

int16_t dsp_dcBlockFilter(struct dcBlock *dcb, int16_t sample)
{
    /*
     * Implementation of a fixed-point DC block filter with noise shaping,
     * ensuring zero DC component at the output.
     * Filter pole set at 0.995
     *
     * Code adapted from https://dspguru.com/dsp/tricks/fixed-point-dc-blocking-filter-with-noise-shaping/
     */
    dcb->accum -= dcb->prevIn;
    dcb->prevIn = static_cast<int32_t>(sample) << 15;
    dcb->accum += dcb->prevIn;
    dcb->accum -= 164 * dcb->prevOut; // 32768.0 * (1.0 - pole)
    dcb->prevOut = dcb->accum >> 15;

    return static_cast<int16_t>(dcb->prevOut);
}

bool dsp_decimator(struct decimatorState *state, int16_t *sample,
                   uint16_t ratio)
{
    state->accumulator += *sample;
    state->count++;
    if (state->count >= ratio) {
        // Integer division truncates toward zero; this is intentional as
        // rounding is unnecessary for audio signal averaging.
        *sample = state->accumulator / ratio;
        state->accumulator = 0;
        state->count = 0;
        return true;
    }

    return false;
}

void dsp_firDecimatorInit(struct firDecimatorState *state, uint16_t ratio)
{
    // Cutoff in cycles per input sample: 0.45 of the output rate
    const float fc = 0.45f / static_cast<float>(ratio);
    const float centre = static_cast<float>(DSP_FIR_TAPS - 1) / 2.0f;
    const float pi = 3.14159265358979f;
    float sum = 0.0f;

    std::memset(state, 0, sizeof(*state));
    for (uint32_t n = 0; n < DSP_FIR_TAPS; n++) {
        float t = static_cast<float>(n) - centre;
        float x = 2.0f * pi * fc * t;
        float sinc = (std::fabs(x) < 1e-6f) ? 1.0f : std::sin(x) / x;
        float w = 0.54f - 0.46f * std::cos(2.0f * pi * n / (DSP_FIR_TAPS - 1));
        state->taps[n] = sinc * w;
        sum += state->taps[n];
    }

    for (uint32_t n = 0; n < DSP_FIR_TAPS; n++)
        state->taps[n] /= sum;

    state->ratio = ratio;
}

bool dsp_firDecimator(struct firDecimatorState *state, int16_t *sample)
{
    const float v = static_cast<float>(*sample);
    state->hist[state->pos] = v;
    state->hist[state->pos + DSP_FIR_TAPS] = v;
    if (++state->pos == DSP_FIR_TAPS)
        state->pos = 0;

    if (++state->count < state->ratio)
        return false;
    state->count = 0;

    // The oldest sample is at pos, the newest just before it
    const float *h = &state->hist[state->pos];
    float acc = 0.0f;
    for (uint32_t n = 0; n < DSP_FIR_TAPS; n++)
        acc += state->taps[n] * h[n];

    if (acc > 32767.0f)
        acc = 32767.0f;
    else if (acc < -32768.0f)
        acc = -32768.0f;
    *sample = static_cast<int16_t>(std::lrintf(acc));
    return true;
}

int16_t dsp_softClip(int32_t x)
{
    const int64_t knee = 16384;
    const int64_t room = 32767 - knee;
    int64_t a = (x < 0) ? -static_cast<int64_t>(x) : x;

    if (a > knee) {
        int64_t e = a - knee;
        a = knee + e * room / (e + room);
    }

    return static_cast<int16_t>((x < 0) ? -a : a);
}
