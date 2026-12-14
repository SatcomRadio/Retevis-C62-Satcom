/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * POCSAG and FLEX decoder robustness check, meant to run under ASan and
 * UBSan. Random samples almost never get past sync and BCH, so the frames
 * here are well formed on the air (sync, BCH, parity, FIW and BIW sums) but
 * carry random and hostile content: offsets and lengths out of the frame,
 * long addresses in the last slot, endless messages, words without an
 * address. Raw extreme sample streams are fed as well. Every message must be
 * sane, and after each stream a clean page must still decode. Plain main,
 * fixed seed, returns non-zero on failure.
 */

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <vector>
#include "protocols/PAGER/Pager.h"

static int failures = 0;
#define CHECK(c)                                                    \
    do {                                                            \
        if (!(c)) {                                                 \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);     \
            failures++;                                             \
        }                                                           \
    } while (0)

static std::mt19937 rng(6262);

static uint32_t rnd(uint32_t n)
{
    return rng() % n;
}

/* ---- Encoder (as tests/unit/pager.cpp) ---- */

struct Sym {
    int8_t   level;
    uint16_t rate;
};
typedef std::vector<Sym> Syms;
typedef std::vector<int16_t> Audio;

static uint32_t bchRem(uint32_t cw)
{
    for (int i = 30; i >= 10; i--)
        if (cw & (1u << i))
            cw ^= 0x769u << (i - 10);
    return cw;
}

static uint32_t bchWord(uint32_t data)
{
    data &= 0x1FFFFF;
    uint32_t cw = (data << 10) | bchRem(data << 10);
    return (cw << 1) | (__builtin_popcount(cw) & 1);
}

static uint32_t rev21(uint32_t d)
{
    uint32_t r = 0;
    for (int i = 0; i < 21; i++)
        r |= ((d >> i) & 1) << (20 - i);
    return r;
}

static uint32_t flexWord(uint32_t d)
{
    return bchWord(rev21(d & 0x1FFFFF));
}

static uint32_t withSum(uint32_t d)
{
    d &= 0x1FFFF0;
    uint32_t s = 0;
    for (int i = 4; i < 21; i += 4)
        s += (d >> i) & 0xF;
    return d | ((0xF - s) & 0xF);
}

/* Sometimes damage a coded word: 1-2 flips are corrected, junk is not */
static uint32_t damage(uint32_t w)
{
    switch (rnd(16)) {
        case 0:  return w ^ (1u << rnd(32));
        case 1:  return w ^ (1u << rnd(32)) ^ (1u << rnd(32));
        case 2:  return rng();
        default: return w;
    }
}

static void addWord(Syms &s, uint32_t w, uint16_t rate)
{
    for (int i = 31; i >= 0; i--)
        s.push_back({ (int8_t)(((w >> i) & 1) ? 3 : -3), rate });
}

/* Ideal FM discriminator: one pole 4 kHz audio bandwidth */
static void modulate(Audio &a, const Syms &s, float amp, float dc, bool inv,
                     double clk = 1)
{
    const float fs = PAGER_SAMPLE_RATE;
    float lp = 1 - expf(-2 * (float)M_PI * 4000 / fs);
    float y = 0;
    double t = 0, end = 0;

    for (const Sym &x : s) {
        end += 1.0 / (x.rate * clk);
        for (; t < end; t += 1.0 / fs) {
            float lv = (inv ? -x.level : x.level) / 3.0f;
            y += (lv - y) * lp;
            float v = (y * amp + dc) * 32767;
            a.push_back((int16_t)std::max(-32768.0f, std::min(32767.0f, v)));
        }
    }
}

static void gap(Audio &a, float sec)
{
    a.insert(a.end(), (size_t)(sec * PAGER_SAMPLE_RATE), 0);
}

/* ---- POCSAG ---- */

static const uint16_t pocsagBauds[] = { 512, 1200, 2400 };
#define POCSAG_SYNC 0x7CD215D8u
#define POCSAG_IDLE 0x7A89C197u

/* Any codeword: address, message (often), idle, sync, junk */
static uint32_t pocsagRandomWord(bool msgHeavy)
{
    switch (rnd(msgHeavy ? 20 : 8)) {
        case 0:  return POCSAG_IDLE;
        case 1:  return bchWord(rng() & 0x0FFFFF);    /* Address */
        case 2:  return POCSAG_SYNC;
        case 3:  return rng();
        case 4:  return ~POCSAG_SYNC;
        default: return bchWord(0x100000 | rng());   /* Message */
    }
}

static Syms pocsagRandom(uint16_t baud)
{
    Syms s;
    int pre = (rnd(4) == 0) ? (int)rnd(64) : 576;
    for (int i = 0; i < pre; i++)
        s.push_back({ (int8_t)((i & 1) ? 3 : -3), baud });

    int kind = rnd(3);
    int batches = 1 + rnd((kind == 1) ? 10 : 4);
    for (int b = 0; b < batches; b++) {
        uint32_t sync = POCSAG_SYNC;
        if (b > 0) {
            /* Later syncs: up to 4 errors are taken, more end it */
            for (int k = rnd(7); k > 0; k--)
                sync ^= 1u << rnd(32);
        }
        addWord(s, sync, baud);
        int words = (rnd(8) == 0) ? (int)rnd(16) : 16; /* Cut short */
        for (int i = 0; i < words; i++) {
            uint32_t w;
            if (kind == 1) /* Endless message: one address, then text */
                w = ((b == 0) && (i == 0)) ? bchWord(rng() & 0x0FFFFF)
                                           : bchWord(0x100000 | rng());
            else if (kind == 2) /* Message words with no address before */
                w = bchWord(0x100000 | rng());
            else
                w = pocsagRandomWord(true);
            addWord(s, damage(w), baud);
        }
        if (words < 16) {
            /* Ends mid batch, maybe mid word */
            for (int k = rnd(32); k > 0; k--)
                s.push_back({ (int8_t)(rnd(2) ? 3 : -3), baud });
            break;
        }
    }

    /* Bit 1 = lower frequency */
    for (Sym &x : s)
        x.level = (int8_t)-x.level;
    return s;
}

/* Clean alpha page "LIVE" to RIC 1234560 function 3 */
#define LIVE_RIC 1234560u
static Syms pocsagLive(uint16_t baud)
{
    Syms s;
    for (int i = 0; i < 576; i++)
        s.push_back({ (int8_t)((i & 1) ? 3 : -3), baud });
    addWord(s, POCSAG_SYNC, baud);
    addWord(s, bchWord(((LIVE_RIC >> 3) << 2) | 3), baud); /* Frame 0 */
    const char *t = "LIVE";
    uint32_t bits[28] = { 0 };
    for (int c = 0; c < 4; c++)
        for (int k = 0; k < 7; k++)
            bits[c * 7 + k] = (t[c] >> k) & 1;
    for (int w = 0; w < 2; w++) {
        uint32_t d = 1u << 20;
        for (int k = 0; k < 20; k++)
            d |= (uint32_t)((w * 20 + k < 28) ? bits[w * 20 + k] : 0)
                 << (19 - k);
        addWord(s, bchWord(d), baud);
    }
    for (int i = 3; i < 16; i++)
        addWord(s, POCSAG_IDLE, baud);
    for (Sym &x : s)
        x.level = (int8_t)-x.level;
    return s;
}

/* ---- FLEX ---- */

struct FlexMode {
    uint16_t code, bitRate, symRate;
    int      levels;
};

static const FlexMode flexModes[] = {
    { 0x870C, 1600, 1600, 2 },
    { 0xB068, 3200, 1600, 4 },
    { 0x7B18, 3200, 3200, 2 },
    { 0xDEA0, 6400, 3200, 4 },
    { 0x4C7C, 6400, 3200, 4 },
};
#define NUM_FLEX_MODES 5

/* Values next to the edges get picked often */
static uint32_t edgy(uint32_t max)
{
    static const uint32_t e[] = { 0, 1, 2, 7, 8, 63, 86, 87, 88, 89, 127 };
    if (rnd(2))
        return e[rnd(sizeof(e) / sizeof(e[0]))] & max;
    return rnd(max + 1);
}

static uint32_t flexAddr()
{
    switch (rnd(8)) {
        case 0:  return 0;                          /* Idle */
        case 1:  return 0x1FFFFF;
        case 2:  return 1 + rnd(0x8000);            /* Long, low */
        case 3:  return 0x1E0001 + rnd(0x10000);    /* Long, mid */
        case 4:  return 0x1F7FFF + rnd(0x8001);     /* Long, high */
        case 5:  return 0x8001 + rnd(0x1E0000 - 0x8001);
        default: return rng() & 0x1FFFFF;
    }
}

static uint32_t flexVector()
{
    uint32_t type = rnd(8), start = edgy(127), len = edgy(127);
    return withSum((type << 4) | (start << 7) | (len << 14) | (rng() & 0xF00000));
}

/* One phase of random content, data words (not coded) */
static void flexRandomPhase(uint32_t *w)
{
    for (int i = 0; i < 88; i++)
        w[i] = rnd(2) ? flexVector() : (rnd(2) ? flexAddr() : rng() & 0x1FFFFF);

    uint32_t voff = edgy(63), aoff = rnd(4);
    w[0] = withSum((rng() & 0x1F0000) | (voff << 10) | (aoff << 8)
                   | (rng() & 0xF0));
    if (rnd(4) == 0)
        w[0] = rng(); /* Most likely bad sum */
    for (uint32_t i = aoff + 1; i < voff && i < 88; i++)
        w[i] = flexAddr();
    for (uint32_t i = voff; i < 2 * voff && i < 88; i++)
        if (rnd(4))
            w[i] = flexVector();
}

/* Alpha "LIVE" to short capcode 4242 */
#define LIVE_CAP 4242u
static void flexLivePhase(uint32_t *w, bool live)
{
    for (int i = 0; i < 88; i++)
        w[i] = (i & 1) ? 0x1FFFFF : 0;
    if (!live)
        return; /* BIW 0: bad sum, phase skipped */
    w[0] = withSum(2u << 10);
    w[1] = LIVE_CAP + 0x8000;
    w[2] = withSum((5u << 4) | (3u << 7) | (3u << 14));
    w[3] = 3u << 11;
    w[4] = ('L' << 7) | ('I' << 14);
    w[5] = 'V' | ('E' << 7) | (3u << 14);
}

static Syms flexFrame(int mode, bool live)
{
    const FlexMode &md = flexModes[mode];
    Syms s;

    for (int i = 0; i < 32; i++)
        s.push_back({ (int8_t)((i & 1) ? -3 : 3), 1600 });
    uint32_t a = ((uint32_t)md.code << 16) | 0xA6C6;
    Syms sync;
    addWord(sync, a, 1600);
    for (int i = 15; i >= 0; i--)
        sync.push_back({ (int8_t)(((0xAAAA >> i) & 1) ? 3 : -3), 1600 });
    addWord(sync, ~a, 1600);
    for (Sym &x : sync)
        x.level = (int8_t)-x.level;
    s.insert(s.end(), sync.begin(), sync.end());

    uint32_t fiw = flexWord(withSum(live ? (3u << 4) : rng()));
    addWord(s, live ? fiw : damage(fiw), 1600);

    for (int i = 0; i < md.symRate / 40; i++)
        s.push_back({ (int8_t)((i & 1) ? -3 : 3), md.symRate });

    uint32_t w[4][88];
    for (int p = 0; p < 4; p++) {
        if (live)
            flexLivePhase(w[p], p == 0);
        else
            flexRandomPhase(w[p]);
        for (int i = 0; i < 88; i++) {
            w[p][i] = flexWord(w[p][i]);
            if (!live)
                w[p][i] = damage(w[p][i]);
        }
    }

    /* Random frames may be cut short */
    int blocks = (!live && rnd(8) == 0) ? (int)rnd(11) : 11;
    for (int b = 0; b < blocks; b++) {
        for (int k = 31; k >= 0; k--) {
            for (int j = 0; j < 8; j++) {
                int bit[4];
                for (int p = 0; p < 4; p++)
                    bit[p] = (w[p][b * 8 + j] >> k) & 1;
                for (int half = 0; half < md.symRate / 1600; half++) {
                    int A = bit[half * 2], B = bit[half * 2 + 1];
                    int lv = (md.levels == 2) ? 3 : (B ? 1 : 3);
                    s.push_back({ (int8_t)(A ? lv : -lv), md.symRate });
                }
            }
        }
    }

    return s;
}

/* ---- Decode and check ---- */

struct Seen {
    int  msgs;
    bool live[PAGER_PROTO_NUM][4]; /* Live page seen, per speed index */
};

static int speedIdx(const pager_msg_t *m)
{
    if (m->proto == PAGER_POCSAG)
        return (m->baud == 512) ? 0 : (m->baud == 1200) ? 1 : 2;
    return (m->baud == 1600) ? 0 : (m->baud == 3200) ? 1 : 2;
}

static void check(const pager_msg_t *m, void *ctx)
{
    Seen *s = (Seen *)ctx;
    const void *nul = memchr(m->text, 0, PAGER_TEXT_MAX);
    bool ok = (nul != NULL) && (m->proto < PAGER_PROTO_NUM)
              && (m->type <= PAGER_BINARY);

    for (const char *c = m->text; ok && *c; c++)
        ok = (*c >= 0x20) && (*c < 0x7F);
    if (ok && (m->proto == PAGER_POCSAG))
        ok = (m->func <= 3) && (m->address <= 0x1FFFFF)
             && ((m->baud == 512) || (m->baud == 1200) || (m->baud == 2400));
    if (ok && (m->proto == PAGER_FLEX))
        ok = (m->func <= 7)
             && ((m->baud == 1600) || (m->baud == 3200) || (m->baud == 6400));
    if (!ok) {
        printf("FAIL bad message: proto %u type %u func %u baud %u\n",
               m->proto, m->type, m->func, m->baud);
        failures++;
        return;
    }

    s->msgs++;
    uint32_t want = (m->proto == PAGER_POCSAG) ? LIVE_RIC : LIVE_CAP;
    if ((m->address == want) && (strcmp(m->text, "LIVE") == 0)
        && (m->type == PAGER_ALPHA))
        s->live[m->proto][speedIdx(m)] = true;
}

static std::unique_ptr<pocsag_t> pocsagDec(new pocsag_t);
static std::unique_ptr<flex_t>   flexDec(new flex_t);

/* Decode in random chunks with one protocol and setting */
static Seen decode(const Audio &a, int proto, uint16_t fixed)
{
    Seen s;
    memset(&s, 0, sizeof(s));
    pocsag_init(pocsagDec.get());
    flex_init(flexDec.get());
    pocsag_setBaud(pocsagDec.get(), fixed);
    flex_setBaud(flexDec.get(), fixed);
    for (size_t i = 0; i < a.size();) {
        size_t n = std::min((size_t)(1 + rnd(300)), a.size() - i);
        if (proto == PAGER_POCSAG)
            pocsag_process(pocsagDec.get(), &a[i], n, check, &s);
        else
            flex_process(flexDec.get(), &a[i], n, check, &s);
        i += n;
    }
    return s;
}

/* Clean live pages, one per speed */
static void addLive(Audio &a, int proto)
{
    /* A FLEX frame cut short still takes its full time (1.76 s) */
    gap(a, (proto == PAGER_FLEX) ? 2.0f : 0.3f);
    if (proto == PAGER_POCSAG) {
        for (uint16_t b : pocsagBauds) {
            modulate(a, pocsagLive(b), 0.3f, 0, false);
            gap(a, 0.3f);
        }
    } else {
        for (int m : { 0, 1, 3 }) { /* One per bit rate */
            modulate(a, flexFrame(m, true), 0.3f, 0, false);
            gap(a, 0.3f);
        }
    }
}

static const uint16_t fixedSets[PAGER_PROTO_NUM][4] = {
    { 0, 512, 1200, 2400 },
    { 0, 1600, 3200, 6400 },
};

/* Every setting of the protocol; the live pages must come through */
static void run(const Audio &a, int proto, const char *what, long *msgs)
{
    for (int k = 0; k < 4; k++) {
        uint16_t fx = fixedSets[proto][k];
        Seen s = decode(a, proto, fx);
        *msgs += s.msgs;
        for (int i = 0; i < 3; i++) {
            bool want = (fx == 0) || (fx == fixedSets[proto][i + 1]);
            if (want && !s.live[proto][i]) {
                printf("FAIL %s, setting %u: live page %u lost\n", what, fx,
                       fixedSets[proto][i + 1]);
                failures++;
            }
        }
    }
}

/* Level 5..145% (clipped), DC +-30%, either polarity, clock +-6% */
static void randomLevel(Audio &a, const Syms &s)
{
    float amp = 0.05f + 0.01f * rnd(140);
    float dc = 0.01f * ((int)rnd(61) - 30);
    bool inv = rnd(2);
    modulate(a, s, amp, dc, inv, 0.94 + 0.001 * rnd(121));
}

static void fuzzPocsag(int iters)
{
    long msgs = 0;
    for (int it = 0; it < iters; it++) {
        Audio a;
        for (int t = 0; t < 6; t++) {
            gap(a, 0.01f * rnd(30));
            randomLevel(a, pocsagRandom(pocsagBauds[rnd(3)]));
        }
        addLive(a, PAGER_POCSAG);
        run(a, PAGER_POCSAG, "POCSAG fuzz", &msgs);
    }
    printf("POCSAG fuzz: %d streams x 6 transmissions x 4 settings, "
           "%ld messages\n", iters, msgs);
}

static void fuzzFlex(int iters)
{
    long msgs = 0;
    for (int it = 0; it < iters; it++) {
        Audio a;
        for (int t = 0; t < 3; t++) {
            gap(a, 0.01f * rnd(30));
            randomLevel(a, flexFrame(rnd(NUM_FLEX_MODES), false));
        }
        addLive(a, PAGER_FLEX);
        run(a, PAGER_FLEX, "FLEX fuzz", &msgs);
    }
    printf("FLEX fuzz: %d streams x 3 frames x 4 settings, %ld messages\n",
           iters, msgs);
}

/* Raw extreme sample streams, then the live pages */
static void rawStreams()
{
    const int n = 3 * PAGER_SAMPLE_RATE;
    int cases = 0;

    for (int pat = 0; pat < 12; pat++) {
        /* Square wave half periods around every symbol length */
        static const int pers[] = { 1, 2, 3, 5, 7, 8, 10, 11, 15, 16, 20,
                                    23, 30, 46, 47, 64, 200 };
        for (int pi = 0; pi < ((pat == 3) ? 17 : 1); pi++) {
            int per = pers[pi];
            Audio a;
            for (int i = 0; i < n; i++) {
                int16_t x = 0;
                switch (pat) {
                    case 0: x = 0; break;
                    case 1: x = INT16_MIN; break;
                    case 2: x = INT16_MAX; break;
                    case 3: x = ((i / per) & 1) ? INT16_MAX : INT16_MIN; break;
                    case 4: x = (int16_t)rng(); break;
                    case 5: x = rnd(2) ? INT16_MAX : INT16_MIN; break;
                    case 6: x = (i < n / 2) ? INT16_MIN : INT16_MAX; break;
                    case 7: x = (int16_t)(i * 97); break; /* Sawtooth */
                    case 8: x = (i % 1000 == 0) ? INT16_MIN : 0; break;
                    case 9: x = (rnd(50) == 0) ? INT16_MAX : INT16_MIN; break;
                    case 10: /* Random lengths of full scale */
                        x = ((i / 7 + (i / 13) * (i / 101)) & 1) ? INT16_MAX
                                                                 : INT16_MIN;
                        break;
                    case 11: x = (i & 1) ? INT16_MIN : 0; break;
                }
                a.push_back(x);
            }
            for (int proto = 0; proto < PAGER_PROTO_NUM; proto++) {
                Audio b(a);
                addLive(b, proto);
                char what[48];
                snprintf(what, sizeof(what), "raw pattern %d/%d", pat, per);
                long msgs = 0;
                run(b, proto, what, &msgs);
            }
            cases++;
        }
    }
    printf("raw extreme streams: %d patterns x 2 protocols x 4 settings\n",
           cases);
}

int main()
{
    rawStreams();
    fuzzPocsag(130);
    fuzzFlex(130);
    printf("%s\n", failures ? "FAILED" : "PASSED");
    return failures ? 1 : 0;
}
