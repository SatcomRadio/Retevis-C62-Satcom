/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Private to the POCSAG and FLEX decoders: the BCH(31,21) code with even
 * parity both protocols use, and an FSK symbol slicer for FM discriminator
 * audio. Header only, so it needs no build list entry.
 */

#ifndef PAGER_DSP_H
#define PAGER_DSP_H

#include <stdbool.h>
#include <stdint.h>
#include "protocols/PAGER/Pager.h"

/* ---- BCH(31,21), generator x^10+x^9+x^8+x^6+x^5+x^3+1, plus parity ---- */

#define PG_BCH_POLY 0x769u

/* Syndrome of a single error at bit i of the 31 bit codeword */
static const uint16_t pg_bchSyn[31] = {
    0x001, 0x002, 0x004, 0x008, 0x010, 0x020, 0x040, 0x080, 0x100, 0x200,
    0x369, 0x1BB, 0x376, 0x185, 0x30A, 0x17D, 0x2FA, 0x29D, 0x253, 0x3CF,
    0x0F7, 0x1EE, 0x3DC, 0x0D1, 0x1A2, 0x344, 0x1E1, 0x3C2, 0x0ED, 0x1DA,
    0x3B4
};

/* Remainder of a 31 bit polynomial (bit 30 = x^30) modulo the generator */
static inline uint32_t pg_bchRem(uint32_t cw)
{
    for (int i = 30; i >= 10; i--) {
        if (cw & (1u << i))
            cw ^= PG_BCH_POLY << (i - 10);
    }

    return cw;
}

/*
 * Check a 32 bit word: BCH over bits 31..1 (bit 31 sent first), even parity
 * in bit 0. Up to two errors are corrected in place; a third is detected
 * by the parity. Returns false if the word is not usable.
 */
static inline bool pg_bchFix(uint32_t *w)
{
    uint32_t cw = *w >> 1;
    uint32_t s = pg_bchRem(cw);
    int fixed = 0;

    if (s != 0) {
        for (int i = 0; (i < 31) && (fixed == 0); i++) {
            if (pg_bchSyn[i] == s) {
                cw ^= 1u << i;
                fixed = 1;
            }
        }
        for (int i = 0; (i < 31) && (fixed == 0); i++) {
            for (int j = i + 1; j < 31; j++) {
                if ((pg_bchSyn[i] ^ pg_bchSyn[j]) == s) {
                    cw ^= (1u << i) | (1u << j);
                    fixed = 2;
                    break;
                }
            }
        }
        if (fixed == 0)
            return false;
    }

    uint32_t par = (uint32_t)__builtin_popcount(cw) & 1u;
    if (((*w & 1u) != par) && (fixed == 2))
        return false;

    *w = (cw << 1) | par;
    return true;
}

/* ---- FSK slicer ---- */

/*
 * Boxcar matched filter one symbol long and a DPLL locked on the crossings
 * of the filter output through the middle level. The outer levels, which
 * give the DC offset and the size, are found by peak trackers (fast attack,
 * fast decay) while hunting; once locked they follow the decisions: every
 * outer symbol refines the level on its side, so long runs of one symbol do
 * not shrink them. 4-FSK inner symbols refine the inner level distance.
 */

#define PG_HIST 64 /* Filter history, > longest symbol (46.9 samples) */

typedef struct {
    int16_t  hist[PG_HIST];
    int32_t  sum;    /* Filter output */
    int32_t  hi;     /* Upper outer level of sum */
    int32_t  lo;     /* Lower outer level of sum */
    uint32_t phase;  /* Symbol clock, decision at wrap */
    uint32_t inc;
    int32_t  freq;   /* Clock error learnt while locked, added to inc */
    int32_t  pend;   /* 4-FSK: clock error at the last crossing */
    int32_t  inner;  /* 4-FSK: inner level distance from the middle */
    uint8_t  pos;
    uint8_t  len;    /* Filter length, samples */
    uint8_t  above;  /* Filter output above the middle at last sample */
    uint8_t  locked;
    uint8_t  levels; /* 2 or 4, used once locked */
    uint8_t  outer;  /* 4-FSK: last symbol was an outer one */
    uint8_t  crossed;
} pg_fsk_t;

/* Set the symbol rate; levels already tracked are kept. */
static inline void pg_fskRate(pg_fsk_t *f, uint32_t rate)
{
    uint8_t len = (uint8_t)(PAGER_SAMPLE_RATE / rate);
    int32_t sum = 0;

    for (uint8_t i = 1; i <= len; i++)
        sum += f->hist[(uint8_t)(f->pos - i) % PG_HIST];

    if ((f->len != 0) && (f->len != len)) {
        f->hi = f->hi * len / f->len;
        f->lo = f->lo * len / f->len;
        f->inner = f->inner * len / f->len;
    }

    uint32_t inc = (uint32_t)(((uint64_t)rate << 32) / PAGER_SAMPLE_RATE);
    if (f->inc != 0)
        f->freq = (int32_t)((int64_t)f->freq * inc / f->inc);

    f->sum = sum;
    f->len = len;
    f->inc = inc;
}

/* 2 or 4 levels; 4 starts with the inner levels at 1/3 of the outer ones */
static inline void pg_fskLevels(pg_fsk_t *f, uint8_t levels)
{
    f->levels = levels;
    f->inner = (f->hi - f->lo) / 6;
}

/* Locked clock loop: phase and frequency */
static inline void pg_fskTrack(pg_fsk_t *f, int32_t err)
{
    int32_t c = err >> 4;
    int32_t lim = (int32_t)(f->inc >> 5);

    /* Just past a decision: do not step back over it */
    f->phase = ((c > 0) && ((uint32_t)c > f->phase) && (f->phase < f->inc))
               ? 0 : f->phase - (uint32_t)c;
    f->freq -= err >> 14;
    if (f->freq > lim)
        f->freq = lim;
    if (f->freq < -lim)
        f->freq = -lim;
}

/*
 * Feed one sample. At a symbol decision returns true with *v the filter
 * output relative to the middle level and *thr the 4-FSK threshold between
 * inner and outer symbols (|*v| >= *thr is outer).
 */
static inline bool pg_fskSample(pg_fsk_t *f, int16_t x, int32_t *v,
                                int32_t *thr)
{
    f->sum += x - f->hist[(uint8_t)(f->pos - f->len) % PG_HIST];
    f->hist[f->pos % PG_HIST] = x;
    f->pos = (uint8_t)((f->pos + 1) % PG_HIST);

    int32_t mid = (f->hi + f->lo) >> 1;
    uint8_t above = f->sum > mid;

    if (above != f->above) {
        /* Crossings belong half way between decisions; the crossing
         * happened on average half a sample ago */
        int32_t err = (int32_t)(f->phase - 0x80000000u - (f->inc >> 1));
        f->above = above;
        if (f->locked && (f->levels == 4)) {
            f->pend = err;
            f->crossed = 1;
        } else if (f->locked) {
            pg_fskTrack(f, err);
        } else {
            f->phase -= (uint32_t)(err >> 2);
        }
    }

    uint32_t prev = f->phase;
    f->phase += f->inc + (uint32_t)f->freq;
    if (f->phase >= prev)
        return false;

    int32_t s = f->sum;
    int32_t sp = f->hi - f->lo;
    int32_t mag = (s < mid) ? mid - s : s - mid;

    *v = s - mid;
    *thr = ((sp >> 1) + f->inner) >> 1;

    if (f->locked) {
        uint8_t isOuter = (f->levels != 4) || (mag >= *thr);
        /* From an outer to an inner symbol the filter output crosses the
         * middle a quarter symbol late, the other way as early */
        if (f->crossed)
            pg_fskTrack(f, (int32_t)((uint32_t)f->pend
                                     + (uint32_t)(isOuter - f->outer)
                                       * (1u << 30)));
        f->crossed = 0;
        f->outer = isOuter;
        if (!isOuter)
            f->inner += (mag - f->inner) >> 4;
        else if (*v > 0)
            f->hi += (s - f->hi) >> 4;
        else
            f->lo += (s - f->lo) >> 4;
        return true;
    }

    if (s > f->hi)
        f->hi += (s - f->hi) >> 1;
    else
        f->hi -= sp >> 3;
    if (s < f->lo)
        f->lo += (s - f->lo) >> 1;
    else
        f->lo += sp >> 3;

    return true;
}

#endif /* PAGER_DSP_H */
