/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <math.h>
#include <string.h>
#include "protocols/NXDN/NxdnDemod.h"

#define SPS NXDN_DEMOD_SPS
#define TAPS NXDN_DEMOD_RRC_TAPS
#define MASK (NXDN_DEMOD_RING - 1)
#define FSW NXDN_FSW_SYMBOLS
#define PERIOD (NXDN_FRAME_SYMBOLS * SPS)

/*
 * Sync search. The FSW is short (10 symbols): unlocked, a match must be
 * close, and the frame after it must have its own where expected for the
 * lock to hold (the link layer drops a lock whose frames do not decode)
 */
#define SEARCH_SCORE 0.92f    /* Correlation to start a candidate, unlocked */
#define SEARCH_RESIDUAL 0.22f /* RMS misfit / level, unlocked */
#define TRACK_SCORE 0.7f
#define TRACK_RESIDUAL 0.45f
#define PEAK_SAMPLES 10 /* Keep looking for a better peak this long */
#define WINDOW 6        /* Samples around the expected FSW, locked */

/* Bit reliability scale, as DMR's: 1/3 of the outer level gives 216 */
#define SOFT_SCALE 648.0f

/*
 * DC tracking across a frame, after its FSW: each symbol's distance from
 * the level it was decided as moves the DC this much of the way. The C62's
 * discriminator DC wanders within 80 ms (DMR's demod tracks it the same
 * way). Kept within DC_TRACK_SPAN of the outer level from the FSW's DC, so
 * that wrong decisions in noise cannot walk it away.
 */
#define DC_TRACK 0.15f
#define DC_TRACK_SPAN 0.5f

static float rxTaps[TAPS];
static bool ready;

/* The FSW, -3 +1 -3 +3 -3 -3 +3 +3 -1 +3, in units of the outer level */
static const float fsw[FSW] = { -1.0f, 1.0f / 3, -1.0f, 1.0f,      -1.0f,
                                -1.0f, 1.0f,     1.0f,  -1.0f / 3, 1.0f };
static float fswMean, fswVar;

/*
 * The receive filter of NXDN TS 1-A 3.5: the root raised cosine H(f)
 * (roll-off 0.2) times D(f) = pi f T / sin(pi f T), from its inverse
 * Fourier transform (T = 1, H zero from f = 0.6). Transmitters send H(f)
 * times sin(pi f T) / (pi f T): together a raised cosine. A root raised
 * cosine alone left up to a third of the outer level of intersymbol
 * interference on such a signal (tests/unit/nxdn_rx.cpp). MMDVM and
 * dsd-neo receive the same way.
 */
#define RX_STEPS 240

static void initTables(void)
{
    const float pi = 3.14159265f;

    if (ready)
        return;

    for (int k = 0; k < RX_STEPS; k++) {
        float f = ((float)k + 0.5f) * 0.6f / RX_STEPS;
        float h = (f <= 0.4f) ? 1.0f : cosf(pi * (f - 0.4f) / 0.4f);
        float hd = h * pi * f / sinf(pi * f);
        for (int i = 0; i <= TAPS / 2; i++)
            rxTaps[i] += hd * cosf(2.0f * pi * f * (TAPS / 2 - i) / SPS);
    }
    for (int i = 0; i < TAPS / 2; i++)
        rxTaps[TAPS - 1 - i] = rxTaps[i];
    float sum = 0;
    for (int i = 0; i < TAPS; i++)
        sum += rxTaps[i];
    for (int i = 0; i < TAPS; i++)
        rxTaps[i] /= sum;

    float m = 0;
    for (int j = 0; j < FSW; j++)
        m += fsw[j];
    fswMean = m / FSW;
    float v = 0;
    for (int j = 0; j < FSW; j++)
        v += (fsw[j] - fswMean) * (fsw[j] - fswMean);
    fswVar = v;

    ready = true;
}

static inline float at(const struct nxdnDemod *d, uint32_t i)
{
    return d->ring[i & MASK];
}

static inline bool after(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) > 0;
}

struct fit {
    float score;    /* Correlation, signed: < 0 inverted */
    float level;    /* Outer level, signed like score */
    float dc;
    float residual; /* RMS misfit / |level| */
};

/** Least squares fit of the FSW ending at sample end: y = dc + level * u */
static struct fit fitFsw(const struct nxdnDemod *d, uint32_t end)
{
    struct fit r = { 0, 0, 0, 1 };
    float y[FSW], sy = 0;

    for (int j = 0; j < FSW; j++) {
        y[j] = at(d, end - (uint32_t)((FSW - 1 - j) * SPS));
        sy += y[j];
    }
    float my = sy / FSW, syy = 0, suy = 0;
    for (int j = 0; j < FSW; j++) {
        float dy = y[j] - my;
        syy += dy * dy;
        suy += (fsw[j] - fswMean) * dy;
    }
    if (syy <= 0)
        return r;

    r.score = suy / sqrtf(syy * fswVar);
    r.level = suy / fswVar;
    r.dc = my - r.level * fswMean;
    float e = 0;
    for (int j = 0; j < FSW; j++) {
        float m = y[j] - (r.dc + r.level * fsw[j]);
        e += m * m;
    }
    r.residual = (r.level != 0) ? sqrtf(e / FSW) / fabsf(r.level) : 1;
    return r;
}

static uint8_t reliability(float distance)
{
    float r = distance * SOFT_SCALE;
    return (r >= 255.0f) ? 255 : (uint8_t)r;
}

/** Slice the frame whose FSW ends at d->syncAt, and hand it over */
static void emitFrame(struct nxdnDemod *d)
{
    struct nxdnFrame *f = &d->frame;
    float inv = d->inverted ? -1.0f : 1.0f;
    float err = 0;

    if (d->level <= 0)
        return;

    const float fswDc = d->dc, span = DC_TRACK_SPAN * d->level;
    float dc = fswDc;
    for (int k = 0; k < NXDN_FRAME_SYMBOLS; k++) {
        uint32_t i = d->syncAt + (uint32_t)((k - (FSW - 1)) * SPS);
        float x = at(d, i);
        float v = inv * (x - dc) / d->level;
        uint8_t sign = (v < 0) ? 1 : 0;
        uint8_t outer = (fabsf(v) > 2.0f / 3.0f) ? 1 : 0;
        float ideal = (outer ? 1.0f : 1.0f / 3.0f) * (sign ? -1.0f : 1.0f);

        /* 01 is +3, 00 +1, 10 -1, 11 -3: the sign, then outer or not */
        f->bits[2 * k] = sign;
        f->bits[2 * k + 1] = outer;
        f->soft[2 * k] = reliability(fabsf(v));
        f->soft[2 * k + 1] = reliability(fabsf(fabsf(v) - 2.0f / 3.0f));
        err += (v - ideal) * (v - ideal);

        /* After the FSW, whose DC is fitted: follow the DC */
        if (k >= FSW) {
            dc += DC_TRACK * ((x - dc) - inv * ideal * d->level);
            if (dc > fswDc + span)
                dc = fswDc + span;
            else if (dc < fswDc - span)
                dc = fswDc - span;
        }
    }
    /* The next frame starts from where it ended (its FSW refines it) */
    d->dc = dc;

    f->syncFound = d->syncFound;
    f->syncScore = d->syncFound ? d->syncScore : 0;
    f->level = d->level;
    f->dc = fswDc;
    f->error = sqrtf(err / NXDN_FRAME_SYMBOLS);
    f->index = d->frames++;

    if (d->onFrame != NULL)
        d->onFrame(d->user, f);
}

void nxdnDemod_init(struct nxdnDemod *d, nxdnDemodFrameFn onFrame, void *user)
{
    initTables();
    memset(d, 0, sizeof(*d));
    d->onFrame = onFrame;
    d->user = user;
}

void nxdnDemod_reset(struct nxdnDemod *d)
{
    nxdnDemodFrameFn fn = d->onFrame;
    void *user = d->user;
    bool inverted = d->inverted;
    bool polarityKnown = d->polarityKnown;

    nxdnDemod_init(d, fn, user);
    d->inverted = inverted;
    d->polarityKnown = polarityKnown;
}

bool nxdnDemod_locked(const struct nxdnDemod *d)
{
    return d->locked;
}

/** Unlocked: look for the FSW, either sign, at the newest sample */
static void search(struct nxdnDemod *d, uint32_t cur)
{
    if (cur < (uint32_t)(FSW * SPS + TAPS))
        return;

    struct fit f = fitFsw(d, cur);
    /* Once a message decoded, the polarity is the receiver's: noise matching
     * the FSW the other way round is not looked at */
    bool rightSign = !d->polarityKnown || ((f.score < 0) == d->inverted);
    if (rightSign && fabsf(f.score) >= SEARCH_SCORE
        && f.residual <= SEARCH_RESIDUAL) {
        if (!d->candidate) {
            d->candidate = true;
            d->candidateEnd = cur + PEAK_SAMPLES;
            d->peakLevel = 0;
        }
        /* The eye's centre: where the fitted level is highest */
        if (fabsf(f.level) > d->peakLevel) {
            d->peakLevel = fabsf(f.level);
            d->syncAt = cur;
            d->syncScore = fabsf(f.score);
            d->level = fabsf(f.level);
            d->dc = f.dc;
            d->inverted = (f.score < 0);
        }
    }

    if (d->candidate && !after(d->candidateEnd, cur)) {
        d->candidate = false;
        d->locked = true;
        d->syncFound = true;
        d->decided = true;
        d->missed = 0;
        d->frames = 0;
        d->peakLevel = 0;
    }
}

/** Locked: refine the timing at the expected FSW */
static void track(struct nxdnDemod *d, uint32_t cur)
{
    if (d->decided || after(d->syncAt - WINDOW, cur))
        return;

    struct fit f = fitFsw(d, cur);
    bool rightSign = (f.score < 0) == d->inverted;
    if (rightSign && fabsf(f.score) >= TRACK_SCORE
        && f.residual <= TRACK_RESIDUAL && fabsf(f.level) > d->peakLevel) {
        d->peakLevel = fabsf(f.level);
        d->peakScore = fabsf(f.score);
        d->peakDc = f.dc;
        d->peakAt = cur;
    }

    if (cur != d->syncAt + WINDOW)
        return;

    d->decided = true;
    if (d->peakLevel > 0) {
        d->syncAt = d->peakAt;
        d->syncFound = true;
        d->syncScore = d->peakScore;
        /* The level and DC smoothed a little: 10 symbols are few */
        d->level = 0.7f * d->peakLevel + 0.3f * d->level;
        d->dc = 0.7f * d->peakDc + 0.3f * d->dc;
        d->missed = 0;
    } else {
        d->syncFound = false;
        d->missed++;
    }
    d->peakLevel = 0;
    d->peakScore = 0;
}

void nxdnDemod_process(struct nxdnDemod *d, const int16_t *samples, unsigned n)
{
    for (unsigned s = 0; s < n; s++) {
        if (!d->havePending) {
            d->pending = (float)samples[s];
            d->havePending = true;
            continue;
        }
        d->havePending = false;
        float x0 = 0.5f * (d->pending + (float)samples[s]);

        d->in[d->inPos] = x0;
        d->in[d->inPos + TAPS] = x0;
        d->inPos = (d->inPos + 1) % TAPS;
        const float *x = &d->in[d->inPos];
        float y = 0;
        for (int i = 0; i < TAPS; i++)
            y += rxTaps[i] * x[i];

        uint32_t cur = d->n++;
        d->ring[cur & MASK] = y;

        if (!d->locked) {
            search(d, cur);
            if (!d->locked)
                continue;
        } else {
            track(d, cur);
        }

        uint32_t end = d->syncAt + (uint32_t)((NXDN_FRAME_SYMBOLS - FSW) * SPS);
        if (cur == end) {
            emitFrame(d);
            if (d->missed >= NXDN_DEMOD_MISSED) {
                d->locked = false;
                d->candidate = false;
            } else {
                d->syncAt += PERIOD;
                d->syncFound = false;
                d->decided = false;
            }
        }
    }
}
