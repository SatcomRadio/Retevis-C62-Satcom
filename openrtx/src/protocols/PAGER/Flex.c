/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * FLEX receiver. Every 1.875 s frame starts with Sync 1 at 1600 bps 2-FSK:
 * 32 bits of 1010 dotting, the mode word A (16 bit code + 0xA6C6), B
 * (0xAAAA), the inverse of A, all sent with 1 as the lower frequency; then
 * the Frame Information Word, whose bits (like all data) are sent with 1 as
 * the higher frequency. Sync 2 (25 ms) and the 11 data blocks follow at the
 * speed the mode code announces:
 *
 *   code    bit rate  symbols/s  levels  phases
 *   0x870C  1600      1600       2       A
 *   0xB068  3200      1600       4       A B
 *   0x7B18  3200      3200       2       A C
 *   0xDEA0  6400      3200       4       A B C D
 *
 * 4-FSK symbols carry the A (or C) bit in their sign and the B (or D) bit in
 * their size (Gray code: +3 = 10, +1 = 11, -1 = 01, -3 = 00, so inner = 1).
 * At 3200 symbols/s even symbols belong to A/B and odd ones to C/D. A block
 * holds 8 words of 32 bits per phase, sent bit
 * 0 of words 0..7 first, then bit 1 and so on; a word is BCH(31,21) with
 * parity, its 21 data bits sent least significant first. Each phase of a
 * frame holds 88 words: the Block Information Word, the address field, the
 * vector field (one vector per address word) and the messages.
 */

#include <string.h>
#include "protocols/PAGER/Pager.h"
#include "PagerDsp.h"

#define MARKER   0xA6C6AAAAull
#define WORDS    88
#define BAD_WORD 0x80000000u /* Data word that failed BCH */
#define IDLE_A   0x000000u
#define IDLE_B   0x1FFFFFu

enum { HUNT = 0, FIW, SYNC2, DATA };

struct mode {
    uint16_t code;
    uint16_t bitRate;
    uint16_t symRate;
    uint8_t  levels;
};

static const struct mode modes[] = {
    { 0x870C, 1600, 1600, 2 },
    { 0xB068, 3200, 1600, 4 },
    { 0x7B18, 3200, 3200, 2 },
    { 0xDEA0, 6400, 3200, 4 },
    { 0x4C7C, 6400, 3200, 4 },
};

#define NUM_MODES (sizeof(modes) / sizeof(modes[0]))

static const char bcd[] = "0123456789*U -][";

struct flex {
    pg_fsk_t fsk;
    uint64_t sr;      /* Sync 1 bits, last one in bit 0 */
    uint32_t fiw;
    uint16_t cnt;     /* Bits or symbols done in this state */
    uint16_t fixed;   /* Bit rate, 0 = follow the frame */
    uint8_t  state;
    uint8_t  mode;
    uint8_t  inv;     /* Polarity from Sync 1 */
    uint32_t w[4][WORDS];
};

_Static_assert(sizeof(struct flex) <= sizeof(flex_t), "flex_t too small");
_Static_assert(_Alignof(struct flex) <= _Alignof(flex_t), "flex_t misaligned");

/* ---- Frame contents ---- */

/* 4 bit checksum over the 21 data bits used by FIW, BIW and vectors */
static bool sumOk(uint32_t d)
{
    uint32_t s = 0;

    for (int i = 0; i < 21; i += 4)
        s += (d >> i) & 0xFu;

    return (s & 0xFu) == 0xFu;
}

/* BCH check, then the 21 data bits, first sent in bit 0 */
static uint32_t dataWord(uint32_t w)
{
    uint32_t d = 0;

    if (!pg_bchFix(&w))
        return BAD_WORD;

    for (int i = 0; i < 21; i++)
        d |= ((w >> (31 - i)) & 1u) << i;

    return d;
}

static void putc_(pager_msg_t *m, size_t *n, char c)
{
    if (*n < PAGER_TEXT_MAX - 1)
        m->text[(*n)++] = c;
    m->text[*n] = '\0';
}

/* Digits, 4 bits LSB first, from bit skip of the words given */
static void numeric(pager_msg_t *m, const uint32_t *w, int nw, int skip)
{
    size_t n = 0;
    unsigned d = 0;
    int k = 0;

    for (int i = 0; i < nw; i++) {
        for (int b = (i == 0) ? skip : 0; b < 21; b++) {
            d |= ((w[i] >> b) & 1u) << k;
            if (++k == 4) {
                putc_(m, &n, bcd[d]);
                d = 0;
                k = 0;
            }
        }
    }
    while ((n > 0) && (m->text[n - 1] == ' '))
        m->text[--n] = '\0';
    m->type = PAGER_NUMERIC;
}

static void alpha(pager_msg_t *m, uint32_t hdr, const uint32_t *w, int nw)
{
    size_t n = 0;

    for (int i = 0; i < nw; i++) {
        for (int k = 0; k < 3; k++) {
            unsigned c = (w[i] >> (7 * k)) & 0x7Fu;
            /* The first slot of a first fragment is its signature */
            if ((i == 0) && (k == 0) && (((hdr >> 11) & 3u) == 3u))
                continue;
            if ((c == 0x03) || (c == 0x00))
                continue; /* Fill */
            if ((c < 0x20) || (c == 0x7F))
                c = ((c == '\n') || (c == '\r')) ? ' ' : '.';
            putc_(m, &n, (char)c);
        }
    }
    m->type = PAGER_ALPHA;
}

static void hexDump(pager_msg_t *m, const uint32_t *w, int nw)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t n = 0;

    for (int i = 0; i < nw; i++) {
        if (i > 0)
            putc_(m, &n, ' ');
        for (int s = 20; s >= 0; s -= 4)
            putc_(m, &n, hex[(w[i] >> s) & 0xFu]);
    }
    m->type = PAGER_BINARY;
}

/* Words a..a+n-1 of the phase, false if out of the frame or bad */
static bool span(const uint32_t *d, int a, int n)
{
    if ((a < 1) || (n < 0) || (a + n > WORDS))
        return false;
    for (int i = a; i < a + n; i++) {
        if (d[i] & BAD_WORD)
            return false;
    }

    return true;
}

static void page(const uint32_t *d, int j, bool lng, uint32_t cap,
                 uint16_t baud, pager_msgCb cb, void *ctx)
{
    pager_msg_t m;
    uint32_t v = d[j];
    uint32_t buf[WORDS + 1];
    int start = (v >> 7) & 0x7F;
    int len = (v >> 14) & 0x7F;
    int nw = 0;

    if (!sumOk(v))
        return;

    memset(&m, 0, sizeof(m));
    m.proto = PAGER_FLEX;
    m.func = (v >> 4) & 7u;
    m.baud = baud;
    m.address = cap;

    /* With a long address the second vector word is the first message
     * word (a header for alpha) */
    if (lng) {
        if (!span(d, j + 1, 1))
            return;
        buf[nw++] = d[j + 1];
    }

    switch (m.func) {
        case 2: /* Short message: three digits or tone only */
            if (((v >> 7) & 3u) == 0) {
                /* Three digits, then spaces (trimmed) */
                uint32_t dig = ((v >> 9) & 0xFFFu) | 0xCC000u;
                numeric(&m, &dig, 1, 0);
            }
            if (m.text[0] == '\0')
                m.type = PAGER_TONE;
            break;

        case 3: /* Standard numeric */
        case 4: /* Special format numeric */
        case 7: /* Numbered numeric */ {
            len &= 7;
            int extra = len + 1 - nw;
            if (extra < 0)
                return;
            if (extra > 0) {
                if (!span(d, start, extra))
                    return;
                memcpy(&buf[nw], &d[start], (size_t)extra * 4);
            }
            numeric(&m, buf, len + 1, (m.func == 7) ? 10 : 2);
            break;
        }

        case 5: /* Alphanumeric: header word, then 3 characters a word */ {
            int extra = len - nw;
            if ((len < 1) || (extra < 0))
                return;
            if (extra > 0) {
                if (!span(d, start, extra))
                    return;
                memcpy(&buf[nw], &d[start], (size_t)extra * 4);
            }
            alpha(&m, buf[0], &buf[1], len - 1);
            break;
        }

        case 1: /* Short instruction: the vector itself */
            hexDump(&m, &v, 1);
            break;

        default: /* Secure, binary */ {
            int extra = len - nw;
            if (extra < 0)
                return;
            if (extra > 0) {
                if (!span(d, start, extra))
                    return;
                memcpy(&buf[nw], &d[start], (size_t)extra * 4);
            }
            hexDump(&m, buf, len);
            break;
        }
    }

    if (cb != NULL)
        cb(&m, ctx);
}

static void phase(uint32_t *d, uint16_t baud, pager_msgCb cb, void *ctx)
{
    for (int i = 0; i < WORDS; i++)
        d[i] = dataWord(d[i]);

    uint32_t biw = d[0];
    if ((biw & BAD_WORD) || !sumOk(biw))
        return;

    int aoff = (int)((biw >> 8) & 3u) + 1;
    int voff = (int)((biw >> 10) & 0x3Fu);

    for (int i = aoff; i < voff; i++) {
        uint32_t a = d[i];
        int j = voff + i - aoff;
        bool lng;
        uint32_t cap;

        if ((a & BAD_WORD) || (a == IDLE_A) || (a == IDLE_B))
            continue;

        lng = (a < 0x8001u) || ((a > 0x1E0000u) && (a < 0x1F0001u))
              || (a > 0x1F7FFEu);
        if (lng) {
            if ((i + 1 >= voff) || (d[i + 1] & BAD_WORD)) {
                i++;
                continue;
            }
            cap = a + ((d[i + 1] ^ 0x1FFFFFu) << 15) + 2068480u;
            i++;
        } else {
            cap = a - 0x8000u;
        }

        if (span(d, j, 1))
            page(d, j, lng, cap, baud, cb, ctx);
    }
}

static void frameDone(struct flex *f, pager_msgCb cb, void *ctx)
{
    const struct mode *md = &modes[f->mode];

    phase(f->w[0], md->bitRate, cb, ctx);
    if (md->levels == 4)
        phase(f->w[1], md->bitRate, cb, ctx);
    if (md->symRate == 3200)
        phase(f->w[2], md->bitRate, cb, ctx);
    if ((md->levels == 4) && (md->symRate == 3200))
        phase(f->w[3], md->bitRate, cb, ctx);
}

/* ---- Sync and symbols ---- */

static void hunt(struct flex *f)
{
    f->state = HUNT;
    f->fsk.locked = 0;
    f->fsk.freq = 0; /* Learnt on the last frame, could be at the limit */
    pg_fskRate(&f->fsk, 1600);
    pg_fskLevels(&f->fsk, 2);
}

/* Sync 1 in the last 64 bits: mode index, or -1 */
static int sync1(struct flex *f)
{
    for (int pol = 0; pol < 2; pol++) {
        /* Sync 1 sends 1 as the lower frequency, the data the higher one */
        uint64_t s = pol ? f->sr : ~f->sr;
        int dm = __builtin_popcount((uint32_t)(s >> 16) ^ (uint32_t)MARKER);
        if (dm > 3)
            continue;

        uint32_t code = ((uint32_t)(s >> 48) << 16) | (uint32_t)(s & 0xFFFF);
        int best = -1, bestErr = 33;
        for (int i = 0; i < (int)NUM_MODES; i++) {
            uint32_t c = ((uint32_t)modes[i].code << 16)
                         | (modes[i].code ^ 0xFFFFu);
            int e = __builtin_popcount(code ^ c);
            if ((f->fixed != 0) && (modes[i].bitRate != f->fixed))
                e += 8; /* Another speed must be clearly announced */
            if (e < bestErr) {
                bestErr = e;
                best = i;
            }
        }

        if (f->fixed == 0) {
            if (dm + bestErr > 4)
                continue;
        } else if (modes[best].bitRate != f->fixed) {
            if (bestErr - 8 <= 3)
                continue; /* Clearly another speed */
            /* Mode word too damaged: take the fixed speed */
            for (best = 0; modes[best].bitRate != f->fixed; best++)
                ;
        }

        f->inv = (uint8_t)pol;
        f->mode = (uint8_t)best;
        return best;
    }

    return -1;
}

static void symbol(struct flex *f, int32_t v, int32_t thr, pager_msgCb cb,
                   void *ctx)
{
    const struct mode *md = &modes[f->mode];
    uint32_t a = (uint32_t)((v > 0) ^ f->inv);

    switch (f->state) {
        case HUNT:
            f->sr = (f->sr << 1) | (v > 0);
            if (sync1(f) >= 0) {
                f->state = FIW;
                f->cnt = 0;
                f->fsk.locked = 1;
            }
            break;

        case FIW:
            /* Rest of the inverted A word, then the FIW */
            f->fiw = (f->fiw << 1) | a;
            if (++f->cnt < 48)
                break;
            {
                uint32_t fiw = dataWord(f->fiw);
                if ((fiw & BAD_WORD) || !sumOk(fiw)) {
                    hunt(f);
                    break;
                }
            }
            pg_fskRate(&f->fsk, md->symRate);
            pg_fskLevels(&f->fsk, md->levels);
            memset(f->w, 0, sizeof(f->w));
            f->state = SYNC2;
            f->cnt = 0;
            break;

        case SYNC2:
            /* 25 ms of the frame speed */
            if (++f->cnt >= md->symRate / 40) {
                f->state = DATA;
                f->cnt = 0;
            }
            break;

        case DATA: {
            unsigned s = f->cnt, sub = 0;
            if (md->symRate == 3200) {
                sub = s & 1u;
                s >>= 1;
            }
            unsigned k = s & 255u;
            unsigned idx = (s >> 8) * 8u + (k & 7u);
            unsigned sh = 31u - (k >> 3);

            f->w[sub * 2][idx] |= a << sh;
            if (md->levels == 4) {
                uint32_t b = (v < 0 ? -v : v) < thr;
                f->w[sub * 2 + 1][idx] |= b << sh;
            }

            if (++f->cnt >= (md->symRate / 1600u) * 11u * 256u) {
                frameDone(f, cb, ctx);
                hunt(f);
            }
            break;
        }
    }
}

void flex_init(flex_t *d)
{
    struct flex *f = (struct flex *)d;

    memset(f, 0, sizeof(*f));
    hunt(f);
}

void flex_setBaud(flex_t *d, uint16_t baud)
{
    struct flex *f = (struct flex *)d;

    f->fixed = ((baud == 1600) || (baud == 3200) || (baud == 6400)) ? baud
                                                                   : 0;
}

void flex_process(flex_t *d, const int16_t *samples, size_t n,
                  pager_msgCb cb, void *ctx)
{
    struct flex *f = (struct flex *)d;

    for (size_t i = 0; i < n; i++) {
        int32_t v, thr;
        if (pg_fskSample(&f->fsk, samples[i], &v, &thr))
            symbol(f, v, thr, cb, ctx);
    }
}
