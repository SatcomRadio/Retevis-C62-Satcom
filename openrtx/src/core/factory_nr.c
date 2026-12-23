/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <math.h>
#include <string.h>
#include "hwconfig.h"
#include "core/factory_nr.h"

#define FFT_SIZE (2 * FACNR_HOP)
#define PI_F 3.14159265f
#define FRAMES 4 /* Spectra kept: a step looks two back */

/* Level of the sound for the network, which works alike over a wide range of
 * them. Undone in the result. */
#define LEVEL 0.05f

/* Where each table is in the tables, in floats, as factory_nr.py has it. The
 * echo canceller's result, the second spectrum, is here the sound again, and
 * its reference, the third, silence. */
enum {
    ENC_IM = 0x00 / 4,     /* 2 filters, 3 frames: of the second spectrum */
    ENC_RE = 0x20 / 4,
    MIC_IM = 0x40 / 4,     /* Of the first */
    MIC_RE = 0x60 / 4,
    REF_IM = 0x80 / 4,     /* Of the third */
    REF_RE = 0xa0 / 4,
    MIX_IM = 0xc0 / 4,     /* 16 channels of the 6 results above */
    MIX_RE = 0x240 / 4,
    ENC_BIAS_IM = 0x3c0 / 4,
    ENC_BIAS_RE = 0x3c8 / 4,
    MIC_BIAS_IM = 0x3d0 / 4,
    MIC_BIAS_RE = 0x3d8 / 4,
    REF_BIAS_IM = 0x3e0 / 4,
    REF_BIAS_RE = 0x3e8 / 4,
    MIX_BIAS_IM = 0x3f0 / 4,
    MIX_BIAS_RE = 0x470 / 4,
    TAPS_BIAS = 0x4b0 / 4, /* 3 */
    TAPS = 0x4c0 / 4,      /* 3 of the 16 channels */
    TURN_BIAS = 0x580 / 4, /* 2 */
    TURN = 0x590 / 4,      /* 2 of the 16 channels */
};

struct cplx {
    float re, im;
};

static struct {
    /* What the filters come to: for each channel, a factor for each of the
     * three frames, and a constant */
    struct cplx filter[FACNR_CHANNELS][3];
    struct cplx offset[FACNR_CHANNELS];
    float taps[3][FACNR_CHANNELS], tapsBias[3];
    float turn[2][FACNR_CHANNELS], turnBias[2];
    float window[FFT_SIZE];
    float cosTab[FFT_SIZE / 2], sinTab[FFT_SIZE / 2];
    /* Sound: the last hop taken, the last half window given */
    float last[FACNR_HOP];
    float tail[FACNR_HOP];
    /* Spectra, the newest at next - 1 */
    struct cplx spec[FRAMES][FACNR_BINS];
    unsigned int next;
    int8_t old[FACNR_CHANNELS][FACNR_BINS]; /* Input of the last frame */
    float re[FFT_SIZE], im[FFT_SIZE];
}
#ifdef CONFIG_RX_NR_SECTION
fn __attribute__((section(CONFIG_RX_NR_SECTION)));
#else
fn;
#endif

/** Add to channel c the filters of a spectrum, by the mixer's column */
static void addFilters(const float *t, unsigned int c, unsigned int column,
                       unsigned int re, unsigned int im, unsigned int biasRe,
                       unsigned int biasIm, bool heard)
{
    for (unsigned int f = 0; f < 2; f++) {
        float mr = t[MIX_RE + 6 * c + column + f];
        float mi = t[MIX_IM + 6 * c + column + f];
        for (unsigned int n = 0; heard && n < 3; n++) {
            float wr = t[re + 3 * f + n], wi = t[im + 3 * f + n];
            fn.filter[c][n].re += mr * wr - mi * wi;
            fn.filter[c][n].im += mr * wi + mi * wr;
        }
        /* Real filters on each part: the biases add up so */
        float br = t[biasRe + f] - t[biasIm + f];
        float bi = t[biasRe + f] + t[biasIm + f];
        fn.offset[c].re += mr * br - mi * bi;
        fn.offset[c].im += mr * bi + mi * br;
    }
}

void facNr_init(const void *tables)
{
    float t[FACNR_TABLES / sizeof(float)];

    memcpy(t, tables, sizeof(t));
    memset(&fn, 0, sizeof(fn));
    for (unsigned int c = 0; c < FACNR_CHANNELS; c++) {
        fn.offset[c].re = t[MIX_BIAS_RE + c] - t[MIX_BIAS_IM + c];
        fn.offset[c].im = t[MIX_BIAS_RE + c] + t[MIX_BIAS_IM + c];
        addFilters(t, c, 0, MIC_RE, MIC_IM, MIC_BIAS_RE, MIC_BIAS_IM, true);
        addFilters(t, c, 2, ENC_RE, ENC_IM, ENC_BIAS_RE, ENC_BIAS_IM, true);
        addFilters(t, c, 4, REF_RE, REF_IM, REF_BIAS_RE, REF_BIAS_IM, false);
        for (unsigned int n = 0; n < 3; n++)
            fn.taps[n][c] = t[TAPS + 16 * n + c] / 32.0f;
        for (unsigned int n = 0; n < 2; n++)
            fn.turn[n][c] = t[TURN + 16 * n + c] / 32.0f;
    }
    memcpy(fn.tapsBias, &t[TAPS_BIAS], sizeof(fn.tapsBias));
    memcpy(fn.turnBias, &t[TURN_BIAS], sizeof(fn.turnBias));

    /* Square root of a Hann window, applied twice: overlaps to 1 */
    for (unsigned int i = 0; i < FFT_SIZE; i++)
        fn.window[i] = sinf(PI_F * (float)i / FFT_SIZE);
    for (unsigned int i = 0; i < FFT_SIZE / 2; i++) {
        fn.cosTab[i] = cosf(2.0f * PI_F * (float)i / FFT_SIZE);
        fn.sinTab[i] = sinf(2.0f * PI_F * (float)i / FFT_SIZE);
    }
    facNr_reset();
}

/** In-place FFT of fn.re and fn.im, radix 2, forward (not scaled) */
static void fft(void)
{
    float *re = fn.re, *im = fn.im;

    for (unsigned int i = 1, j = 0; i < FFT_SIZE; i++) {
        unsigned int bit = FFT_SIZE >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j) {
            float x = re[i];
            re[i] = re[j];
            re[j] = x;
            x = im[i];
            im[i] = im[j];
            im[j] = x;
        }
    }
    for (unsigned int half = 1; half < FFT_SIZE; half <<= 1) {
        unsigned int step = FFT_SIZE / (2 * half);
        for (unsigned int k = 0; k < half; k++) {
            float wr = fn.cosTab[k * step];
            float wi = -fn.sinTab[k * step];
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

/** The network's input for the newest frame but late */
static void encode(int8_t *in, size_t between, unsigned int late)
{
    unsigned int n = fn.next - late;
    const struct cplx *x0 = fn.spec[(n - 3) % FRAMES];
    const struct cplx *x1 = fn.spec[(n - 2) % FRAMES];
    const struct cplx *x2 = fn.spec[(n - 1) % FRAMES];

    for (unsigned int c = 0; c < FACNR_CHANNELS; c++) {
        const struct cplx f0 = fn.filter[c][0], f1 = fn.filter[c][1];
        const struct cplx f2 = fn.filter[c][2], f3 = fn.offset[c];
        int8_t *to = in + c * between;
        for (unsigned int k = 0; k < FACNR_BINS; k++) {
            float re = f3.re + f0.re * x0[k].re - f0.im * x0[k].im
                     + f1.re * x1[k].re - f1.im * x1[k].im + f2.re * x2[k].re
                     - f2.im * x2[k].im;
            float im = f3.im + f0.re * x0[k].im + f0.im * x0[k].re
                     + f1.re * x1[k].im + f1.im * x1[k].re + f2.re * x2[k].im
                     + f2.im * x2[k].re;
            /* The root of the magnitude, in quarters */
            float v = 4.0f * sqrtf(sqrtf(re * re + im * im)) + 0.5f;
            to[k] = (v < 127.0f) ? (int8_t)v : 127;
        }
    }
}

void facNr_reset(void)
{
    memset(fn.last, 0, sizeof(fn.last));
    memset(fn.tail, 0, sizeof(fn.tail));
    memset(fn.spec, 0, sizeof(fn.spec));
    fn.next = FRAMES;
    /* The input for silence, which is not nought */
    encode(&fn.old[0][0], FACNR_BINS, 0);
}

void facNr_before(const float *pcm, int8_t *in)
{
    /* Two windows of real samples by one transform */
    for (unsigned int i = 0; i < FACNR_HOP; i++) {
        unsigned int j = i + FACNR_HOP;
        fn.re[i] = fn.last[i] * fn.window[i] * LEVEL;
        fn.re[j] = pcm[i] * fn.window[j] * LEVEL;
        fn.im[i] = pcm[i] * fn.window[i] * LEVEL;
        fn.im[j] = pcm[j] * fn.window[j] * LEVEL;
    }
    memcpy(fn.last, pcm + FACNR_HOP, sizeof(fn.last));
    fft();
    struct cplx *a = fn.spec[fn.next % FRAMES];
    struct cplx *b = fn.spec[(fn.next + 1) % FRAMES];
    fn.next += 2;
    for (unsigned int k = 0; k < FACNR_BINS; k++) {
        unsigned int j = (FFT_SIZE - k) % FFT_SIZE;
        a[k].re = 0.5f * (fn.re[k] + fn.re[j]);
        a[k].im = 0.5f * (fn.im[k] - fn.im[j]);
        b[k].re = 0.5f * (fn.im[k] + fn.im[j]);
        b[k].im = 0.5f * (fn.re[j] - fn.re[k]);
    }

    /* For each channel, the frame before these two and them */
    for (unsigned int c = 0; c < FACNR_CHANNELS; c++)
        memcpy(in + 3 * c * FACNR_BINS, fn.old[c], FACNR_BINS);
    encode(in + FACNR_BINS, 3 * FACNR_BINS, 1);
    encode(in + 2 * FACNR_BINS, 3 * FACNR_BINS, 0);
    for (unsigned int c = 0; c < FACNR_CHANNELS; c++)
        memcpy(fn.old[c], in + (3 * c + 2) * FACNR_BINS, FACNR_BINS);
}

/**
 * The spectrum of one of the two frames given: the frame before the newest
 * two, and the first of them.
 */
static void decode(const int8_t *out, unsigned int frame, struct cplx *to)
{
    unsigned int n = fn.next - 4 + frame;
    const struct cplx *before = fn.spec[n % FRAMES];
    const struct cplx *now = fn.spec[(n + 1) % FRAMES];
    const struct cplx *after = fn.spec[(n + 2) % FRAMES];

    for (unsigned int k = 0; k < FACNR_BINS; k++) {
        float taps[3], turn[2];
        memcpy(taps, fn.tapsBias, sizeof(taps));
        memcpy(turn, fn.turnBias, sizeof(turn));
        const int8_t *v = out + frame * FACNR_BINS + k;
        for (unsigned int c = 0; c < FACNR_CHANNELS; c++) {
            float x = v[2 * c * FACNR_BINS];
            taps[0] += fn.taps[0][c] * x;
            taps[1] += fn.taps[1][c] * x;
            taps[2] += fn.taps[2][c] * x;
            turn[0] += fn.turn[0][c] * x;
            turn[1] += fn.turn[1][c] * x;
        }
        float m0 = sqrtf(before[k].re * before[k].re
                         + before[k].im * before[k].im);
        float m1 = sqrtf(now[k].re * now[k].re + now[k].im * now[k].im);
        float m2 = sqrtf(after[k].re * after[k].re
                         + after[k].im * after[k].im);
        float gain = sqrtf(turn[0] * turn[0] + turn[1] * turn[1]);
        float level = taps[0] * m0 + taps[1] * m1 + taps[2] * m2;
        /* The phase of now, turned */
        float unit = m1 * gain;
        level = (unit > 1e-20f) ? level * tanhf(gain) / unit : 0.0f;
        to[k].re = level * (now[k].re * turn[0] - now[k].im * turn[1]);
        to[k].im = level * (now[k].re * turn[1] + now[k].im * turn[0]);
    }
    to[0].im = 0.0f; /* As a real sound has it */
}

void facNr_after(const int8_t *out, float *pcm)
{
    static struct cplx y[2][FACNR_BINS]
#ifdef CONFIG_RX_NR_SECTION
        __attribute__((section(CONFIG_RX_NR_SECTION)))
#endif
        ;

    decode(out, 0, y[0]);
    decode(out, 1, y[1]);
    /*
     * Two real sounds by one transform, y0 + j y1; the forward transform of
     * the conjugate is the conjugate of the inverse one.
     */
    memset(fn.re, 0, sizeof(fn.re));
    memset(fn.im, 0, sizeof(fn.im));
    for (unsigned int k = 0; k < FACNR_BINS; k++) {
        fn.re[k] = y[0][k].re - y[1][k].im;
        fn.im[k] = -(y[0][k].im + y[1][k].re);
        if (k > 0) {
            fn.re[FFT_SIZE - k] = y[0][k].re + y[1][k].im;
            fn.im[FFT_SIZE - k] = y[0][k].im - y[1][k].re;
        }
    }
    fft();
    const float scale = 1.0f / (LEVEL * FFT_SIZE);
    for (unsigned int i = 0; i < FACNR_HOP; i++) {
        unsigned int j = i + FACNR_HOP;
        float w = fn.window[i] * scale, v = fn.window[j] * scale;
        pcm[i] = fn.tail[i] + fn.re[i] * w;
        pcm[j] = fn.re[j] * v - fn.im[i] * w;
        fn.tail[i] = -fn.im[j] * v;
    }
}
