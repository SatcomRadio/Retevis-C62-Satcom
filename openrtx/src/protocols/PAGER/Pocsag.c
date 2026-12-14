/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * POCSAG receiver (ITU-R M.584): one slicer per speed runs on the same
 * audio, each hunts for the frame sync codeword in both polarities. After
 * sync, codewords are read in batches of sync + 16, every word checked with
 * BCH(31,21) and parity. A message is kept only if all its words are good.
 */

#include <string.h>
#include "protocols/PAGER/Pager.h"
#include "PagerDsp.h"

#define POCSAG_SYNC  0x7CD215D8u
#define POCSAG_IDLE  0x7A89C197u
#define MSG_BITS     1400 /* 200 alpha characters */
#define NUM_RATES    3

static const uint16_t rates[NUM_RATES] = { 512, 1200, 2400 };

/* Standard numeric character set: 0xA spare, U, space, hyphen, brackets */
static const char bcd[] = "0123456789*U -][";

enum { HUNT = 0, SYNCED };

struct rx {
    pg_fsk_t fsk;
    uint32_t sr;      /* Received bits, last one in bit 0 */
    uint32_t inv;     /* 0 or ~0: polarity found from the sync word */
    uint32_t ric;
    uint16_t baud;
    uint16_t nBits;   /* Message bits stored */
    uint8_t  state;
    uint8_t  bitCnt;  /* Bits of the current codeword */
    uint8_t  cw;      /* Codeword index in the batch, 16 = sync */
    uint8_t  inMsg;
    uint8_t  bad;     /* A word of the message failed */
    uint8_t  func;
    uint8_t  bits[MSG_BITS / 8];
};

struct pocsag {
    struct rx rx[NUM_RATES];
    uint16_t  fixed;  /* 0 = all speeds */
};

_Static_assert(sizeof(struct pocsag) <= sizeof(pocsag_t),
               "pocsag_t too small");

static int msgBit(const struct rx *r, int i)
{
    return (r->bits[i >> 3] >> (7 - (i & 7))) & 1;
}

/* LSB first value of n bits starting at bit i */
static unsigned msgVal(const struct rx *r, int i, int n)
{
    unsigned v = 0;

    for (int k = 0; k < n; k++)
        v |= (unsigned)msgBit(r, i + k) << k;

    return v;
}

static char printable(unsigned c)
{
    if ((c >= 0x20) && (c < 0x7F))
        return (char)c;

    return ((c == '\n') || (c == '\r') || (c == '\t')) ? ' ' : '.';
}

/* Numeric text, returns the count of unusual digits */
static int numText(const struct rx *r, char *t)
{
    int n = 0, odd = 0;

    for (int i = 0; i + 4 <= r->nBits; i += 4) {
        unsigned d = msgVal(r, i, 4);
        if ((d == 0xA) || (d >= 0xE))
            odd++;
        if (n < PAGER_TEXT_MAX - 1)
            t[n++] = bcd[d];
    }
    while ((n > 0) && (t[n - 1] == ' '))
        n--;
    t[n] = '\0';

    return odd;
}

/* Alphanumeric text, returns the count of non printable characters */
static int alphaText(const struct rx *r, char *t)
{
    int cnt = r->nBits / 7, odd = 0, n = 0;

    /* Padding: trailing NUL, ETX, EOT and the like */
    while ((cnt > 0) && (msgVal(r, (cnt - 1) * 7, 7) < 0x20))
        cnt--;

    for (int i = 0; i < cnt; i++) {
        unsigned c = msgVal(r, i * 7, 7);
        if (((c < 0x20) || (c == 0x7F)) && (c != '\n') && (c != '\r'))
            odd++;
        if (n < PAGER_TEXT_MAX - 1)
            t[n++] = printable(c);
    }
    t[n] = '\0';

    return odd;
}

static void endMsg(struct rx *r, pager_msgCb cb, void *ctx)
{
    pager_msg_t m;
    char alt[PAGER_TEXT_MAX];

    if (!r->inMsg || r->bad) {
        r->inMsg = 0;
        return;
    }
    r->inMsg = 0;

    memset(&m, 0, sizeof(m));
    m.proto = PAGER_POCSAG;
    m.func = r->func;
    m.baud = r->baud;
    m.address = r->ric;

    if (r->nBits == 0) {
        m.type = PAGER_TONE;
    } else {
        /* Function 0 is numeric by convention, the others mostly alpha;
         * switch if only the other reading is clean */
        int oddNum = numText(r, m.text);
        int oddAlpha = alphaText(r, alt);
        bool alpha = (r->func != 0);

        if (alpha && (oddAlpha > 0) && (oddNum == 0))
            alpha = false;
        else if (!alpha && (oddNum > 0) && (oddAlpha == 0))
            alpha = true;

        m.type = alpha ? PAGER_ALPHA : PAGER_NUMERIC;
        if (alpha)
            memcpy(m.text, alt, sizeof(m.text));
    }

    if (cb != NULL)
        cb(&m, ctx);
}

static void codeword(struct rx *r, uint32_t w, pager_msgCb cb, void *ctx)
{
    if (!pg_bchFix(&w)) {
        r->bad = 1;
        return;
    }

    if ((w == POCSAG_IDLE) || ((w >> 31) == 0)) {
        endMsg(r, cb, ctx);
        if (w == POCSAG_IDLE)
            return;

        r->ric = (((w >> 13) & 0x3FFFFu) << 3) | (uint32_t)(r->cw >> 1);
        r->func = (uint8_t)((w >> 11) & 3u);
        r->nBits = 0;
        r->bad = 0;
        r->inMsg = 1;
        return;
    }

    if (!r->inMsg)
        return;

    for (int i = 30; i >= 11; i--) {
        if (r->nBits >= MSG_BITS)
            break;
        uint8_t *b = &r->bits[r->nBits >> 3];
        uint8_t mask = (uint8_t)(0x80u >> (r->nBits & 7));
        if ((w >> i) & 1u)
            *b |= mask;
        else
            *b &= (uint8_t)~mask;
        r->nBits++;
    }
}

static void bit(struct rx *r, int b, pager_msgCb cb, void *ctx)
{
    r->sr = (r->sr << 1) | (uint32_t)b;

    if (r->state == HUNT) {
        if ((r->sr == POCSAG_SYNC) || (r->sr == ~POCSAG_SYNC)) {
            r->inv = (r->sr == POCSAG_SYNC) ? 0 : ~0u;
            r->state = SYNCED;
            r->fsk.locked = 1;
            r->bitCnt = 0;
            r->cw = 0;
        }
        return;
    }

    if (++r->bitCnt < 32)
        return;

    uint32_t w = r->sr ^ r->inv;
    r->bitCnt = 0;

    if (r->cw < 16) {
        codeword(r, w, cb, ctx);
        r->cw++;
        return;
    }

    /* Batch boundary: the sync word must be there, else the transmission
     * is over */
    if (__builtin_popcount(w ^ POCSAG_SYNC) <= 4) {
        r->cw = 0;
        return;
    }
    endMsg(r, cb, ctx);
    r->state = HUNT;
    r->fsk.locked = 0;
    r->fsk.freq = 0; /* Learnt on this transmission, could be at the limit */
}

void pocsag_init(pocsag_t *d)
{
    struct pocsag *p = (struct pocsag *)d;

    memset(p, 0, sizeof(*p));
    for (int i = 0; i < NUM_RATES; i++) {
        p->rx[i].baud = rates[i];
        pg_fskRate(&p->rx[i].fsk, rates[i]);
    }
}

void pocsag_setBaud(pocsag_t *d, uint16_t baud)
{
    struct pocsag *p = (struct pocsag *)d;

    p->fixed = 0;
    for (int i = 0; i < NUM_RATES; i++) {
        if (baud == rates[i])
            p->fixed = baud;
    }
}

void pocsag_process(pocsag_t *d, const int16_t *samples, size_t n,
                    pager_msgCb cb, void *ctx)
{
    struct pocsag *p = (struct pocsag *)d;

    for (int i = 0; i < NUM_RATES; i++) {
        struct rx *r = &p->rx[i];

        if ((p->fixed != 0) && (p->fixed != r->baud)) {
            /* Off: drop what it was doing, quietly */
            r->state = HUNT;
            r->inMsg = 0;
            r->fsk.locked = 0;
            r->fsk.freq = 0;
            continue;
        }

        for (size_t k = 0; k < n; k++) {
            int32_t v, thr;
            if (pg_fskSample(&r->fsk, samples[k], &v, &thr))
                bit(r, v > 0, cb, ctx);
        }
    }
}
