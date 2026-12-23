/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Follows, step by step and with its constants, the noise reduction of the
 * GPL-3.0-or-later firmware "Ultra62 Adaptive 291".
 */

#include <math.h>
#include <string.h>
#include "hwconfig.h"
#include "core/rx_nr.h"
#include "rx_nr_model.h"

#define DECIMATE 3 /* 48 kHz to 16 kHz */
#define IN_TAPS RX_NR_FIR_TAPS
#define OUT_TAPS 17 /* 16 kHz samples under the filter */
#define FFT_SIZE 256
#define HOP (FFT_SIZE / 2) /* 8 ms */
#define BINS (FFT_SIZE / 2 + 1)
#define PI_F 3.14159265f

#define EPS 1e-10f       /* Power that counts as none */
#define POST_MAX 1000.0f /* Highest signal to noise ratio told apart */
#define MIN_HOPS 12      /* Hops of a minimum, 96 ms... */
#define MIN_BLOCKS 4     /* ...and how many are kept */
/* The bins, 62.5 Hz apart, that speech harmonics are looked for in */
#define HARM_FIRST 3
#define HARM_LAST 60

struct nrState {
    bool tables;  /* Those below made */
    bool running; /* Not just reset */
    bool am;
    uint8_t phase;
    uint8_t inPos;
    uint8_t outPos;
    uint8_t fill;
    uint8_t minHops;
    uint8_t minBlock;
    uint8_t minBlocks;
    bool haveLast;
    uint32_t frames;
    /* Resampling: newest first, twice over to read them in a row */
    float inHist[2 * IN_TAPS];
    float outHist[2 * OUT_TAPS];
    float frame[FFT_SIZE];
    float tail[HOP];
    float ready[HOP];
    /* Per bin */
    float power[BINS];
    float smooth[BINS];
    float noise[BINS];
    float minimum[BINS];
    float minima[MIN_BLOCKS][BINS];
    float post[BINS];     /* Signal to noise ratio of the last hop */
    float gainLast[BINS]; /* Its gain, before the shaping below */
    float target[BINS];
    float gain[BINS];
    float last[RX_NR_BANDS]; /* Band levels of the last hop */
    float re[FFT_SIZE];
    float im[FFT_SIZE];
    float window[FFT_SIZE];
    float cosTab[FFT_SIZE / 2];
    float sinTab[FFT_SIZE / 2];
};

#ifdef CONFIG_RX_NR_SECTION
static struct nrState nr __attribute__((section(CONFIG_RX_NR_SECTION)));
#else
static struct nrState nr;
#endif

/* The least a bin is turned down to, by level */
static const float floorFm[RX_NR_LEVELS + 1] = {
    1.0f,   0.794f, 0.631f, 0.501f, 0.398f, 0.316f,
    0.251f, 0.2f,   0.158f, 0.126f, 0.089f,
};
static const float floorAm[RX_NR_LEVELS + 1] = {
    1.0f,  0.88f, 0.8f,  0.72f, 0.64f, 0.56f,
    0.49f, 0.43f, 0.39f, 0.35f, 0.32f,
};

static inline float maxf(float a, float b)
{
    return (a > b) ? a : b;
}

static inline float minf(float a, float b)
{
    return (a < b) ? a : b;
}

static inline float clampf(float x, float lo, float hi)
{
    return minf(maxf(x, lo), hi);
}

static void makeTables(void)
{
    /* Square root of a Hann window, applied twice: overlaps to 1 */
    for (unsigned int i = 0; i < FFT_SIZE; i++)
        nr.window[i] = sinf(PI_F * ((float)i + 0.5f) / FFT_SIZE);
    for (unsigned int i = 0; i < FFT_SIZE / 2; i++) {
        nr.cosTab[i] = cosf(2.0f * PI_F * (float)i / FFT_SIZE);
        nr.sinTab[i] = sinf(2.0f * PI_F * (float)i / FFT_SIZE);
    }
    nr.tables = true;
}

/** In-place FFT of re and im, radix 2, forward (not scaled) */
static void fft(float *re, float *im)
{
    for (unsigned int i = 1, j = 0; i < FFT_SIZE; i++) {
        unsigned int bit = FFT_SIZE >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j) {
            float t = re[i];
            re[i] = re[j];
            re[j] = t;
            t = im[i];
            im[i] = im[j];
            im[j] = t;
        }
    }
    for (unsigned int half = 1; half < FFT_SIZE; half <<= 1) {
        unsigned int step = FFT_SIZE / (2 * half);
        for (unsigned int k = 0; k < half; k++) {
            float wr = nr.cosTab[k * step];
            float wi = -nr.sinTab[k * step];
            for (unsigned int i = k; i < FFT_SIZE; i += 2 * half) {
                unsigned int j = i + half;
                float tr = re[j] * wr - im[j] * wi;
                float ti = re[j] * wi + im[j] * wr;
                re[j] = re[i] - tr;
                im[j] = im[i] - ti;
                re[i] += tr;
                im[i] += ti;
            }
        }
    }
}

/** Noise of each bin: the least power of the last half second, raised */
static void trackNoise(void)
{
    for (unsigned int k = 0; k < BINS; k++) {
        float p = maxf(nr.re[k] * nr.re[k] + nr.im[k] * nr.im[k], EPS);
        nr.power[k] = p;

        if (nr.frames == 0) {
            nr.smooth[k] = p;
            nr.minimum[k] = p;
            nr.noise[k] = maxf(0.72f * p, EPS);
            nr.post[k] = 1.0f;
            nr.gainLast[k] = 0.5f;
            nr.gain[k] = 1.0f;
            continue;
        }

        float s = nr.smooth[k] + 0.22f * (p - nr.smooth[k]);
        nr.smooth[k] = s;
        float least = (nr.minHops != 0) ? minf(s, nr.minimum[k]) : s;
        nr.minimum[k] = least;
        for (unsigned int b = 0; b < nr.minBlocks; b++)
            least = minf(least, nr.minima[b][k]);

        float n = maxf(minf(1.8f * least, s), EPS);
        nr.noise[k] += (n - nr.noise[k]) * ((nr.noise[k] > n) ? 0.24f : 0.07f);
    }
}

/**
 * FM: noise that rises at once, all over the band (a station fading), is
 * followed sooner than the minima do. Speech has peaks: it is told by their
 * absence.
 */
static void catchUpNoise(void)
{
    if (nr.frames <= 2)
        return;

    unsigned int lowOver = 0, highOver = 0;
    float low = 0.0f, high = 0.0f, peak = 0.0f;
    for (unsigned int k = HARM_FIRST; k < BINS; k++) {
        float p = nr.power[k];
        bool over = p > 3.5f * maxf(nr.noise[k], EPS);
        if (k < 64) {
            low += p;
            peak = maxf(peak, p);
            lowOver += over;
        } else {
            high += p;
            highOver += over;
        }
    }

    bool wide = (highOver >= 36) && (lowOver >= 29) && (high > 0.12f * low)
             && (peak < 0.18f * low);
    bool flat = (lowOver >= 45) && (peak < 0.105f * low);
    if (highOver >= 36 && lowOver < 29)
        flat = false;
    if (!wide && !flat)
        return;

    for (unsigned int k = HARM_FIRST; k < BINS; k++) {
        float n = nr.noise[k];
        if (nr.gainLast[k] < 0.6f && nr.power[k] > 2.5f * n)
            nr.noise[k] = n + 0.5f * (maxf(n, 0.8f * nr.smooth[k]) - n);
    }
}

/** How much a bin stands out of those around it, 0 to 1: a harmonic */
static float harmonic(unsigned int k)
{
    const float *s = nr.smooth;
    float around = maxf(
        0.25f * (s[k - 3] + s[k - 2] + s[k + 2] + s[k + 3]), EPS);
    return clampf(0.22f * (s[k] / around - 2.0f), 0.0f, 1.0f);
}

/** The gain of each bin: Wiener, from this hop and the last one */
static void computeGains(void)
{
    /* AM is treated more gently */
    const float decay = nr.am ? 0.72f : 0.8f;
    const float from = nr.am ? 1.0f : 1.2f;
    const float slope = nr.am ? 0.28f : 0.2f;
    const float knee = nr.am ? 1.15f : 1.7f;
    const float harmGain = nr.am ? 0.85f : 0.9f;

    for (unsigned int k = 0; k < BINS; k++) {
        float post = minf(nr.power[k] / maxf(nr.noise[k], EPS), POST_MAX);
        float g = nr.gainLast[k];
        float prior = slope * maxf(post - from, 0.0f)
                    + decay * g * g * nr.post[k];
        g = prior / (prior + knee);
        if (nr.am)
            g = maxf(g, 0.8f * clampf(0.24f * (post - 1.1f), 0.0f, 1.0f));
        if (k >= HARM_FIRST && k <= HARM_LAST)
            g = maxf(g, harmGain * harmonic(k));
        nr.target[k] = nr.gainLast[k] = g;
        nr.post[k] = post;
    }
}

/** FM: the gain the model gives each 250 Hz band, the surer the more of it */
static void applyModel(void)
{
    float in[RX_NR_INPUTS], hidden[RX_NR_HIDDEN], out[RX_NR_BANDS];
    float total = 0.0f;

    for (unsigned int b = 0; b < RX_NR_BANDS; b++) {
        float sum = 0.0f, peak = 0.0f;
        for (unsigned int k = 4 * b; k < 4 * b + 4; k++) {
            float p = clampf(nr.power[k], EPS, 65536.0f);
            sum += p;
            peak = maxf(peak, p);
        }
        float mean = 0.25f * sum + EPS;
        float level = log2f(mean);
        total += 0.25f * sum;
        in[b] = level;
        in[2 * RX_NR_BANDS + b] = peak / mean;
        in[3 * RX_NR_BANDS + b] = nr.haveLast ? level - nr.last[b] : 0.0f;
        nr.last[b] = level;
    }
    nr.haveLast = true;
    float all = log2f(total / RX_NR_BANDS + EPS);
    for (unsigned int b = 0; b < RX_NR_BANDS; b++)
        in[RX_NR_BANDS + b] = in[b] - all;

    memcpy(hidden, rxNr_bias1, sizeof(hidden));
    for (unsigned int i = 0; i < RX_NR_INPUTS; i++) {
        float x = clampf((in[i] - rxNr_meanIn[i]) * rxNr_scaleIn[i], -6.0f,
                         6.0f);
        const float *w = &rxNr_weight1[i * RX_NR_HIDDEN];
        for (unsigned int h = 0; h < RX_NR_HIDDEN; h++)
            hidden[h] += w[h] * x;
    }
    memcpy(out, rxNr_bias2, sizeof(out));
    for (unsigned int h = 0; h < RX_NR_HIDDEN; h++) {
        float x = maxf(hidden[h], 0.0f);
        const float *w = &rxNr_weight2[h * RX_NR_BANDS];
        for (unsigned int b = 0; b < RX_NR_BANDS; b++)
            out[b] += w[b] * x;
    }

    for (unsigned int b = 0; b < RX_NR_BANDS; b++) {
        float g = clampf(out[b], 0.0f, 1.0f);
        float sure = 0.8f * fabsf(g - 0.5f);
        for (unsigned int k = 4 * b; k < 4 * b + 4; k++)
            nr.target[k] = nr.target[k] * (1.0f - sure) + g * sure;
    }
}

/** FM: a steady tone on its own, a whistle, is turned down */
static void notchTone(void)
{
    const float *s = nr.smooth;
    if (nr.frames < 60)
        return;

    float total = 0.0f;
    for (unsigned int k = 3; k < 64; k++)
        total += s[k];
    unsigned int peaks = 0;
    for (unsigned int k = 2; k < 63; k++)
        peaks += (s[k] > 0.002f * total) && (s[k] > s[k - 1])
              && (s[k] >= s[k + 1]);
    if (peaks >= 3)
        return; /* Speech */

    for (unsigned int k = 4; k < 60; k++) {
        float around = 0.25f * (s[k - 4] + s[k - 3] + s[k + 3] + s[k + 4]);
        if (0.12f * s[k] > maxf(s[k - 2], s[k + 2])
            && s[k] > 10.0f * maxf(around, EPS) && s[k] > 0.07f * total
            && nr.noise[k] > 0.82f * s[k]
            && nr.power[k] < 1.5f * nr.noise[k]) {
            nr.target[k - 1] *= 0.42f;
            nr.target[k] *= 0.18f;
            nr.target[k + 1] *= 0.42f;
        }
    }
}

/** Smooth the gains, over the bins and in time, and apply them */
static void applyGains(float least)
{
    for (unsigned int k = 0; k < BINS; k++) {
        float left = nr.target[(k > 0) ? k - 1 : k];
        float right = nr.target[(k < BINS - 1) ? k + 1 : k];
        float g = 0.7f * nr.target[k] + 0.15f * (left + right);
        if (!nr.am)
            g = clampf(g + 2.0f * g * (1.0f - g) * (g - 0.4f), 0.0f, 1.0f);
        g = least + (1.0f - least) * g;
        float rate = (g > nr.gain[k]) ? (nr.am ? 0.82f : 0.75f)
                                      : (nr.am ? 0.18f : 0.28f);
        nr.gain[k] += rate * (g - nr.gain[k]);

        nr.re[k] *= nr.gain[k];
        nr.im[k] *= nr.gain[k];
        if (k > 0 && k < BINS - 1) {
            nr.re[FFT_SIZE - k] = nr.re[k];
            nr.im[FFT_SIZE - k] = -nr.im[k];
        }
    }
}

/** A whole window is in frame: clean it, leaving HOP samples in ready */
static void processFrame(float least)
{
    for (unsigned int i = 0; i < FFT_SIZE; i++) {
        nr.re[i] = nr.frame[i] * nr.window[i];
        nr.im[i] = 0.0f;
    }
    fft(nr.re, nr.im);

    trackNoise();
    if (!nr.am)
        catchUpNoise();
    computeGains();
    if (!nr.am) {
        applyModel();
        notchTone();
    }
    applyGains(least);

    /* Back to samples: the forward FFT of the conjugate, as the output is
     * real */
    for (unsigned int i = 0; i < FFT_SIZE; i++)
        nr.im[i] = -nr.im[i];
    fft(nr.re, nr.im);
    for (unsigned int i = 0; i < HOP; i++) {
        nr.ready[i] = nr.tail[i] + nr.re[i] * nr.window[i] / FFT_SIZE;
        nr.tail[i] = nr.re[i + HOP] * nr.window[i + HOP] / FFT_SIZE;
    }
    memmove(nr.frame, nr.frame + HOP, HOP * sizeof(float));

    if (++nr.minHops == MIN_HOPS) {
        memcpy(nr.minima[nr.minBlock], nr.minimum, sizeof(nr.minimum));
        nr.minBlock = (nr.minBlock + 1) % MIN_BLOCKS;
        if (nr.minBlocks < MIN_BLOCKS)
            nr.minBlocks++;
        nr.minHops = 0;
    }
    if (nr.frames != UINT32_MAX)
        nr.frames++;
}

void rxNr_reset(void)
{
    nr.running = false;
}

uint32_t rxNr_frames(void)
{
    return nr.running ? nr.frames : 0;
}

static void start(bool am)
{
    memset(&nr, 0, sizeof(nr));
    makeTables();
    nr.am = am;
    nr.running = true;
}

void rxNr_process(int16_t *samples, size_t count, size_t stride, uint8_t level,
                  bool am)
{
    if (level == 0 || level > RX_NR_LEVELS)
        return;
    if (!nr.running || nr.am != am)
        start(am);

    const float least = am ? floorAm[level] : floorFm[level];

    for (size_t n = 0; n < count; n++) {
        int16_t *s = &samples[n * stride];

        nr.inPos = (nr.inPos == 0) ? IN_TAPS - 1 : nr.inPos - 1;
        nr.inHist[nr.inPos] = nr.inHist[nr.inPos + IN_TAPS] =
            (float)*s / 32768.0f;

        if (nr.phase == 0) {
            const float *x = &nr.inHist[nr.inPos];
            float y = 0.0f;
            for (unsigned int i = 0; i < IN_TAPS; i++)
                y += x[i] * rxNr_fir[i];

            float out = nr.ready[nr.fill];
            nr.frame[HOP + nr.fill] = y;
            if (++nr.fill == HOP) {
                nr.fill = 0;
                processFrame(least);
            }
            nr.outPos = (nr.outPos == 0) ? OUT_TAPS - 1 : nr.outPos - 1;
            nr.outHist[nr.outPos] = nr.outHist[nr.outPos + OUT_TAPS] = out;
        }

        const float *h = &nr.outHist[nr.outPos];
        float y = 0.0f;
        for (unsigned int i = nr.phase; i < IN_TAPS; i += DECIMATE)
            y += *h++ * rxNr_fir[i];
        y *= DECIMATE * 32768.0f;
        nr.phase = (nr.phase + 1) % DECIMATE;

        *s = (y > 32767.0f)  ? 32767
           : (y < -32768.0f) ? -32768
                             : (int16_t)lroundf(y);
    }
}
