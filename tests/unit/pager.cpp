/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * POCSAG and FLEX decoder self-check: a test side encoder and FM
 * discriminator model feed the decoders. Plain main, returns non-zero on
 * failure.
 *
 *   pager_test                 run the tests
 *   pager_test file.raw        decode raw s16 mono 24 kHz audio
 *   pager_test --dump dir rate write the clean test streams (for multimon-ng)
 */

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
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

static std::mt19937 rng(62);

/* ---- Encoder ---- */

struct Page {
    uint32_t    addr;
    int         type;  /* enum pagerType */
    int         func;  /* POCSAG function; FLEX vector type (set by type) */
    std::string text;  /* Hex words for FLEX binary */
    int         phase; /* FLEX phase 0..3 */
};

/* One symbol: level -3..3 (1 = data bit 1), symbol rate */
struct Sym {
    int8_t   level;
    uint16_t rate;
};
typedef std::vector<Sym> Syms;

static uint32_t bchRem(uint32_t cw)
{
    for (int i = 30; i >= 10; i--)
        if (cw & (1u << i))
            cw ^= 0x769u << (i - 10);
    return cw;
}

/* 21 data bits (bit 20 sent first) to a 32 bit word */
static uint32_t bchWord(uint32_t data)
{
    uint32_t cw = (data << 10) | bchRem(data << 10);
    return (cw << 1) | (__builtin_popcount(cw) & 1);
}

static void flipBits(uint32_t &w, int n)
{
    for (int i = 0; i < n; i++)
        w ^= 1u << (rng() % 32);
}

static void addWord(Syms &s, uint32_t w, uint16_t rate)
{
    for (int i = 31; i >= 0; i--)
        s.push_back({ (int8_t)(((w >> i) & 1) ? 3 : -3), rate });
}

/* POCSAG: bit 1 = lower frequency (multimon-ng default polarity) */
static Syms pocsag(const std::vector<Page> &pages, uint16_t baud,
                   int errs = 0)
{
    std::vector<uint32_t> cws;

    for (const Page &p : pages) {
        while (cws.size() % 16 != (p.addr & 7) * 2)
            cws.push_back(0x7A89C197);
        cws.push_back(bchWord(((p.addr >> 3) << 2) | (uint32_t)p.func));

        std::vector<int> bits;
        if (p.type == PAGER_NUMERIC) {
            static const char set[] = "0123456789*U -][";
            for (char c : p.text) {
                int d = (int)(strchr(set, c) - set);
                for (int k = 0; k < 4; k++)
                    bits.push_back((d >> k) & 1);
            }
            while (bits.size() % 20)
                for (int k = 0; k < 4; k++)
                    bits.push_back((0xC >> k) & 1);
        } else if (p.type == PAGER_ALPHA) {
            for (char c : p.text)
                for (int k = 0; k < 7; k++)
                    bits.push_back((c >> k) & 1);
            while (bits.size() % 20)
                bits.push_back(0);
        }
        for (size_t i = 0; i < bits.size(); i += 20) {
            uint32_t d = 1u << 20;
            for (int k = 0; k < 20; k++)
                d |= (uint32_t)bits[i + k] << (19 - k);
            cws.push_back(bchWord(d));
        }
    }
    cws.push_back(0x7A89C197);
    while (cws.size() % 16)
        cws.push_back(0x7A89C197);

    Syms s;
    for (int i = 0; i < 576; i++)
        s.push_back({ (int8_t)((i & 1) ? 3 : -3), baud });
    for (size_t i = 0; i < cws.size(); i++) {
        if (i % 16 == 0) {
            uint32_t sync = 0x7CD215D8;
            if (errs && i > 0)
                flipBits(sync, 1); /* The first must be exact */
            addWord(s, sync, baud);
        }
        uint32_t w = cws[i];
        flipBits(w, errs);
        addWord(s, w, baud);
    }
    for (Sym &x : s)
        x.level = (int8_t)-x.level;
    return s;
}

struct FlexMode {
    uint16_t code, bitRate, symRate;
    int      levels;
};

static const FlexMode flexModes[] = {
    { 0x870C, 1600, 1600, 2 },
    { 0xB068, 3200, 1600, 4 },
    { 0x7B18, 3200, 3200, 2 },
    { 0xDEA0, 6400, 3200, 4 },
};

static uint32_t rev21(uint32_t d)
{
    uint32_t r = 0;
    for (int i = 0; i < 21; i++)
        r |= ((d >> i) & 1) << (20 - i);
    return r;
}

/* FLEX data word: 21 bits sent LSB first */
static uint32_t flexWord(uint32_t d)
{
    return bchWord(rev21(d & 0x1FFFFF));
}

/* Set bits 0..3 so the 4 bit sum is 0xF */
static uint32_t withSum(uint32_t d)
{
    uint32_t s = 0;
    for (int i = 4; i < 21; i += 4)
        s += (d >> i) & 0xF;
    return d | ((0xF - s) & 0xF);
}

static void flexPhase(std::vector<uint32_t> &w, const std::vector<Page> &pg)
{
    std::vector<uint32_t> addr, vec, msg;
    int nAddr = 0;

    for (const Page &p : pg)
        nAddr += (p.addr > 1933312) ? 2 : 1;
    int voff = 1 + nAddr;
    int mpos = voff + nAddr;

    for (const Page &p : pg) {
        bool lng = p.addr > 1933312;
        std::vector<uint32_t> m; /* Message words, first one may move */
        uint32_t type = 0, len = 0, extra = 0;

        if (lng) {
            uint32_t x = p.addr - 2068480, a1 = x & 0x7FFF, hi = x >> 15;
            if (a1 == 0) {
                a1 = 0x8000;
                hi--;
            }
            addr.push_back(a1);
            addr.push_back(hi ^ 0x1FFFFF);
        } else {
            addr.push_back(p.addr + 0x8000);
        }

        if (p.type == PAGER_ALPHA) {
            type = 5;
            m.push_back(3u << 11); /* Header: first and only fragment */
            std::vector<int> ch(1, 0); /* Signature slot */
            for (char c : p.text)
                ch.push_back(c);
            while (ch.size() % 3)
                ch.push_back(3);
            for (size_t i = 0; i < ch.size(); i += 3)
                m.push_back(ch[i] | (ch[i + 1] << 7) | (ch[i + 2] << 14));
            len = m.size();
        } else if (p.type == PAGER_NUMERIC && p.func == 2) {
            static const char set[] = "0123456789*U -][";
            type = 2; /* Short message: three digits in the vector */
            for (size_t i = 0; i < 3; i++) {
                char c = (i < p.text.size()) ? p.text[i] : ' ';
                extra |= (uint32_t)(strchr(set, c) - set) << (2 + 4 * i);
            }
        } else if (p.type == PAGER_NUMERIC) {
            static const char set[] = "0123456789*U -][";
            std::vector<int> bits(2, 0);
            type = 3;
            for (char c : p.text) {
                int d = (int)(strchr(set, c) - set);
                for (int k = 0; k < 4; k++)
                    bits.push_back((d >> k) & 1);
            }
            while (bits.size() % 21)
                for (int k = 0; k < 4 && bits.size() % 21; k++)
                    bits.push_back((0xC >> k) & 1);
            for (size_t i = 0; i < bits.size(); i += 21) {
                uint32_t d = 0;
                for (int k = 0; k < 21; k++)
                    d |= (uint32_t)bits[i + k] << k;
                m.push_back(d);
            }
            len = m.size() - 1;
        } else if (p.type == PAGER_TONE) {
            type = 2;
            extra = 1; /* Short message type 1: no digits */
        } else {
            type = 6;
            for (size_t i = 0; i < p.text.size(); i += 7)
                m.push_back(strtoul(p.text.substr(i, 6).c_str(), 0, 16));
            len = m.size();
        }

        uint32_t first = 0;
        if (lng && !m.empty()) {
            first = m[0];
            m.erase(m.begin());
        }
        uint32_t start = m.empty() ? 0 : (uint32_t)mpos;
        vec.push_back(withSum((type << 4) | (start << 7) | (len << 14)
                              | (extra << 7)));
        if (lng)
            vec.push_back(first);
        msg.insert(msg.end(), m.begin(), m.end());
        mpos += m.size();
    }

    w.assign(88, 0);
    for (int i = 0; i < 88; i++)
        w[i] = (i & 1) ? 0x1FFFFF : 0; /* Idle */
    w[0] = withSum((uint32_t)voff << 10);
    for (size_t i = 0; i < addr.size(); i++)
        w[1 + i] = addr[i];
    for (size_t i = 0; i < vec.size(); i++)
        w[voff + i] = vec[i];
    for (size_t i = 0; i < msg.size(); i++)
        w[voff + vec.size() + i] = msg[i];
}

static Syms flex(const std::vector<Page> &pages, int mode, int frame,
                 int errs = 0)
{
    const FlexMode &md = flexModes[mode];
    Syms s;

    /* Sync 1 at 1600 2-FSK, its bits sent with 1 = lower frequency */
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

    uint32_t fiw = flexWord(withSum((3u << 4) | ((uint32_t)frame << 8)));
    flipBits(fiw, errs);
    addWord(s, fiw, 1600);

    for (int i = 0; i < md.symRate / 40; i++)
        s.push_back({ (int8_t)((i & 1) ? -3 : 3), md.symRate });

    std::vector<uint32_t> w[4];
    for (int p = 0; p < 4; p++) {
        std::vector<Page> pg;
        for (const Page &x : pages)
            if (x.phase == p)
                pg.push_back(x);
        flexPhase(w[p], pg);
        for (uint32_t &x : w[p]) {
            x = flexWord(x);
            flipBits(x, errs);
        }
    }

    for (int b = 0; b < 11; b++) {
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

/* ---- Channel ---- */

struct Opts {
    float amp    = 0.3f;  /* Outer level, fraction of full scale */
    float dc     = 0;     /* Fraction of full scale */
    float noise  = 0;     /* Gaussian std, fraction of the outer level */
    bool  invert = false;
    float lpfHz  = 4000;  /* Audio bandwidth, one pole */
    float hpfHz  = 0;     /* AC coupling, one pole */
    float rate   = 1.0f;  /* Symbol clock error */
    int   fs     = PAGER_SAMPLE_RATE;
};

typedef std::vector<int16_t> Audio;

static void quiet(Audio &a, float sec, int fs = PAGER_SAMPLE_RATE)
{
    a.insert(a.end(), (size_t)(sec * fs), 0);
}

/* Open squelch: full scale FM noise */
static void openNoise(Audio &a, float sec, int fs = PAGER_SAMPLE_RATE)
{
    std::normal_distribution<float> g(0, 14000);
    for (int i = 0; i < (int)(sec * fs); i++)
        a.push_back((int16_t)std::max(-32768.0f,
                                      std::min(32767.0f, g(rng))));
}

static void modulate(Audio &a, const Syms &s, const Opts &o)
{
    std::normal_distribution<float> g(0, 1);
    const float fs = (float)o.fs;
    float lp = 1 - expf(-2 * (float)M_PI * o.lpfHz / fs);
    float hp = 1 - expf(-2 * (float)M_PI * o.hpfHz / fs);
    float y = 0, base = 0;
    double t = 0, end = 0;

    /* 5 ms of carrier before and after */
    std::vector<Sym> sy(s);
    for (int k = 0; k < 8; k++) {
        sy.insert(sy.begin(), Sym{ 0, 1600 });
        sy.push_back(Sym{ 0, 1600 });
    }

    for (const Sym &x : sy) {
        end += 1.0 / (x.rate * o.rate);
        for (; t < end; t += 1.0 / fs) {
            float lv = (o.invert ? -x.level : x.level) / 3.0f;
            y += (lv - y) * lp;
            float v = y * o.amp + o.noise * o.amp * g(rng);
            base += (v - base) * hp;
            v = (v - base + o.dc) * 32767;
            a.push_back((int16_t)std::max(-32768.0f, std::min(32767.0f, v)));
        }
    }
}

/* ---- Decode and compare ---- */

typedef std::vector<pager_msg_t> Msgs;

static void collect(const pager_msg_t *m, void *ctx)
{
    ((Msgs *)ctx)->push_back(*m);
}

static double audioSec, cpuSec;

static Msgs decode(const Audio &a, int proto, uint16_t fixed = 0)
{
    static pocsag_t p;
    static flex_t f;
    Msgs out;
    std::uniform_int_distribution<int> chunk(1, 300);
    auto t0 = std::chrono::steady_clock::now();

    pocsag_init(&p);
    flex_init(&f);
    pocsag_setBaud(&p, (proto == PAGER_POCSAG) ? fixed : 0);
    flex_setBaud(&f, (proto == PAGER_FLEX) ? fixed : 0);
    for (size_t i = 0; i < a.size();) {
        size_t n = std::min((size_t)chunk(rng), a.size() - i);
        if (proto == PAGER_POCSAG)
            pocsag_process(&p, &a[i], n, collect, &out);
        else
            flex_process(&f, &a[i], n, collect, &out);
        i += n;
    }

    cpuSec += std::chrono::duration<double>(std::chrono::steady_clock::now()
                                            - t0).count();
    audioSec += (double)a.size() / PAGER_SAMPLE_RATE;
    return out;
}

static std::string show(const pager_msg_t &m)
{
    char b[300];
    snprintf(b, sizeof(b), "%s %u %u/%u t%u f%u '%s'",
             m.proto ? "FLEX" : "POCSAG", m.baud, m.address, m.address & 7,
             m.type, m.func, m.text);
    return b;
}

struct Want {
    uint32_t    addr;
    int         type;
    std::string text;
    uint16_t    baud;
    int         func; /* -1: any */
};

/* Every wanted message exactly once, nothing else */
static bool same(const Msgs &got, const std::vector<Want> &want,
                 const char *name)
{
    std::vector<bool> used(got.size(), false);
    bool ok = true;

    for (const Want &w : want) {
        bool found = false;
        for (size_t i = 0; i < got.size() && !found; i++) {
            const pager_msg_t &m = got[i];
            if (!used[i] && m.address == w.addr && m.type == w.type
                && w.text == m.text && m.baud == w.baud
                && (w.func < 0 || m.func == w.func))
                used[i] = found = true;
        }
        if (!found) {
            printf("  %s: missing %u '%s'\n", name, w.addr, w.text.c_str());
            ok = false;
        }
    }
    for (size_t i = 0; i < got.size(); i++) {
        if (!used[i]) {
            printf("  %s: extra %s\n", name, show(got[i]).c_str());
            ok = false;
        }
    }
    printf("%-44s %s (%zu msgs)\n", name, ok ? "ok" : "FAILED", got.size());
    CHECK(ok);
    return ok;
}

/* ---- Test data ---- */

static const char *lorem =
    "POCSAG long message test: the quick brown fox jumps over the lazy dog "
    "0123456789 THE QUICK BROWN FOX JUMPS OVER THE LAZY DOG. VK5URD C62 "
    "pager decoder, spanning more than one batch of codewords!";

static std::vector<Page> pocsagPages()
{
    return {
        { 1234567, PAGER_NUMERIC, 0, "0123456789 U-", 0 },
        { 1234560, PAGER_ALPHA, 3, "Hello from VK5URD", 0 },
        { 200001, PAGER_TONE, 1, "", 0 },
        { 2097151, PAGER_ALPHA, 3, lorem, 0 },
        { 8, PAGER_NUMERIC, 0, "911", 0 },
        { 77777, PAGER_ALPHA, 2, "func 2 alpha", 0 },
    };
}

static std::vector<Want> wants(const std::vector<Page> &pages, uint16_t baud,
                               int proto)
{
    std::vector<Want> w;
    for (const Page &p : pages) {
        std::string t = p.text;
        if (t.size() > PAGER_TEXT_MAX - 1)
            t.resize(PAGER_TEXT_MAX - 1);
        int func = p.func;
        if (proto == PAGER_FLEX) {
            static const int ft[] = { 2, 3, 5, 6 };
            func = (p.type == PAGER_NUMERIC && p.func == 2) ? 2 : ft[p.type];
        }
        w.push_back({ p.addr, p.type, t, baud, func });
    }
    return w;
}

static std::vector<Page> flexPages(int mode)
{
    /* Phases of 1600/2, 3200/4, 3200/2, 6400/4 */
    static const int phases[4][4] = {
        { 0 }, { 0, 1 }, { 0, 2 }, { 0, 1, 2, 3 }
    };
    static const int nph[4] = { 1, 2, 2, 4 };
    std::vector<Page> pg = {
        { 1800065, PAGER_ALPHA, 5, "FLEX alpha page from the C62 test", 0 },
        { 123456, PAGER_NUMERIC, 3, "0412345678", 0 },
        { 9999, PAGER_TONE, 2, "", 0 },
        { 2233394, PAGER_ALPHA, 5, "Long address alpha", 0 },
        { 2233395, PAGER_NUMERIC, 3, "5551234", 0 },
        { 42, PAGER_BINARY, 6, "0ABCDE 123456 1FFFFE", 0 },
        { 4321, PAGER_NUMERIC, 2, "987", 0 },
        { 1933312, PAGER_ALPHA, 5,
          "Short address top of range, longer text so it takes a few "
          "words of the message field.", 0 },
    };
    /* Spread over the phases of the mode */
    for (size_t i = 0; i < pg.size(); i++)
        pg[i].phase = phases[mode][i % nph[mode]];
    return pg;
}

/* ---- Tests ---- */

static Audio pocsagAudio(const std::vector<Page> &pg, uint16_t baud,
                         const Opts &o, int errs = 0)
{
    Audio a;
    openNoise(a, 0.5f, o.fs);
    modulate(a, pocsag(pg, baud, errs), o);
    openNoise(a, 1.0f, o.fs);
    return a;
}

static Audio flexAudio(const std::vector<Page> &pg, int mode, const Opts &o,
                       int errs = 0)
{
    Audio a;
    openNoise(a, 0.5f, o.fs);
    modulate(a, flex(pg, mode, 5, errs), o);
    openNoise(a, 0.5f, o.fs);
    return a;
}

static void pocsagTests()
{
    std::vector<Page> pg = pocsagPages();
    const uint16_t bauds[] = { 512, 1200, 2400 };
    char name[80];

    for (uint16_t b : bauds) {
        snprintf(name, sizeof(name), "POCSAG %u clean", b);
        same(decode(pocsagAudio(pg, b, Opts()), PAGER_POCSAG), wants(pg, b, 0),
             name);
    }

    struct {
        const char *name;
        Opts        o;
        int         errs;
    } cases[10];
    int nc = 0;
    cases[nc++] = { "inverted", Opts(), 0 };
    cases[0].o.invert = true;
    cases[nc] = { "DC +30%", Opts(), 0 };
    cases[nc++].o.dc = 0.3f;
    cases[nc] = { "DC -30%, inverted", Opts(), 0 };
    cases[nc].o.dc = -0.3f;
    cases[nc++].o.invert = true;
    cases[nc] = { "level 5%", Opts(), 0 };
    cases[nc++].o.amp = 0.05f;
    cases[nc] = { "level 5%, DC +30%", Opts(), 0 };
    cases[nc].o.amp = 0.05f;
    cases[nc++].o.dc = 0.3f;
    cases[nc] = { "clipped (150% FS)", Opts(), 0 };
    cases[nc++].o.amp = 1.5f;
    cases[nc] = { "clipped, DC +30%", Opts(), 0 };
    cases[nc].o.amp = 1.2f;
    cases[nc++].o.dc = 0.3f;
    cases[nc] = { "noise 35%, clock +0.5%", Opts(), 0 };
    cases[nc].o.noise = 0.35f;
    cases[nc++].o.rate = 1.005f;
    cases[nc++] = { "2 bit errors per word", Opts(), 2 };
    cases[nc] = { "2 bit errors per word, AC coupled 2 Hz", Opts(), 2 };
    cases[nc++].o.hpfHz = 2;

    for (int i = 0; i < nc; i++) {
        for (uint16_t b : bauds) {
            snprintf(name, sizeof(name), "POCSAG %u %s", b, cases[i].name);
            same(decode(pocsagAudio(pg, b, cases[i].o, cases[i].errs),
                        PAGER_POCSAG),
                 wants(pg, b, 0), name);
        }
    }

    /* Three bit errors in a message word: that message is dropped */
    {
        std::vector<Page> one = { pg[1] };
        Syms s = pocsag(one, 1200);
        /* Preamble 576, sync 32, then words: address at frame 0 is word 0,
         * the first message word is word 1 */
        for (int k : { 2, 9, 17 })
            s[576 + 32 + 32 + k].level = (int8_t)-s[576 + 32 + 32 + k].level;
        Audio a;
        modulate(a, s, Opts());
        openNoise(a, 1.0f);
        same(decode(a, PAGER_POCSAG), {}, "POCSAG 1200 uncorrectable word");
    }

    /* Several transmissions at all speeds in one stream, then fixed */
    {
        Audio a;
        std::vector<Want> all;
        for (uint16_t b : { 2400, 512, 1200, 2400 }) {
            std::vector<Page> p = { pg[0], pg[1] };
            p[1].text += " @" + std::to_string(b);
            Audio x = pocsagAudio(p, b, Opts());
            a.insert(a.end(), x.begin(), x.end());
            std::vector<Want> w = wants(p, b, 0);
            all.insert(all.end(), w.begin(), w.end());
        }
        same(decode(a, PAGER_POCSAG), all, "POCSAG mixed speeds, auto");
        for (uint16_t b : bauds) {
            std::vector<Want> w;
            for (const Want &x : all)
                if (x.baud == b)
                    w.push_back(x);
            snprintf(name, sizeof(name), "POCSAG mixed speeds, fixed %u", b);
            same(decode(a, PAGER_POCSAG, b), w, name);
        }
    }

    /* Text longer than PAGER_TEXT_MAX */
    {
        std::string big;
        for (int i = 0; i < 260; i++)
            big += (char)('A' + i % 26);
        std::vector<Page> p = { { 4242, PAGER_ALPHA, 3, big, 0 } };
        same(decode(pocsagAudio(p, 1200, Opts()), PAGER_POCSAG),
             wants(p, 1200, 0), "POCSAG 1200 260 characters, cut");
    }
}

static void flexTests()
{
    char name[80];

    for (int m = 0; m < 4; m++) {
        std::vector<Page> pg = flexPages(m);
        uint16_t br = flexModes[m].bitRate;
        const char *mn[] = { "1600/2", "3200/4", "3200/2", "6400/4" };

        struct {
            const char *name;
            Opts        o;
            int         errs;
        } cases[10];
        int nc = 0;
        cases[nc++] = { "clean", Opts(), 0 };
        cases[nc] = { "inverted", Opts(), 0 };
        cases[nc++].o.invert = true;
        cases[nc] = { "DC +30%", Opts(), 0 };
        cases[nc++].o.dc = 0.3f;
        cases[nc] = { "DC -30%, inverted", Opts(), 0 };
        cases[nc].o.dc = -0.3f;
        cases[nc++].o.invert = true;
        cases[nc] = { "level 5%, DC +30%", Opts(), 0 };
        cases[nc].o.amp = 0.05f;
        cases[nc++].o.dc = 0.3f;
        cases[nc] = { "clipped (150% FS)", Opts(), 0 };
        cases[nc++].o.amp = 1.5f;
        cases[nc] = { "noise 20%", Opts(), 0 };
        cases[nc++].o.noise = 0.2f;
        cases[nc] = { "clock -0.1%", Opts(), 0 };
        cases[nc++].o.rate = 0.999f;
        cases[nc++] = { "2 bit errors per word", Opts(), 2 };

        for (int i = 0; i < nc; i++) {
            snprintf(name, sizeof(name), "FLEX %s %s", mn[m], cases[i].name);
            same(decode(flexAudio(pg, m, cases[i].o, cases[i].errs),
                        PAGER_FLEX),
                 wants(pg, br, 1), name);
        }
    }

    /* Speed changes frame to frame, back to back and with gaps */
    Audio a;
    std::vector<Want> all;
    const int seq[] = { 0, 3, 2, 1, 0, 1, 3, 2 };
    openNoise(a, 0.3f);
    for (int i = 0; i < 8; i++) {
        int m = seq[i];
        std::vector<Page> p = {
            { (uint32_t)(1000 + i), PAGER_ALPHA, 5, "frame " +
                  std::to_string(i), 0 },
            { (uint32_t)(2000 + i), PAGER_NUMERIC, 3, "12345", 0 },
        };
        p[1].phase = (flexModes[m].symRate == 3200) ? 2
                     : (flexModes[m].levels == 4) ? 1 : 0;
        modulate(a, flex(p, m, i), Opts());
        if (i == 3)
            openNoise(a, 0.7f);
        std::vector<Want> w = wants(p, flexModes[m].bitRate, 1);
        all.insert(all.end(), w.begin(), w.end());
    }
    openNoise(a, 0.3f);
    same(decode(a, PAGER_FLEX), all, "FLEX speed changes, auto");
    for (uint16_t br : { 1600, 3200, 6400 }) {
        std::vector<Want> w;
        for (const Want &x : all)
            if (x.baud == br)
                w.push_back(x);
        snprintf(name, sizeof(name), "FLEX speed changes, fixed %u", br);
        same(decode(a, PAGER_FLEX, br), w, name);
    }

    /* 1-word long-address numeric page (start == 0 in vector word) & flex_t alignment */
    static_assert(alignof(flex_t) >= 8, "flex_t must be 8-byte aligned");
    {
        std::vector<Page> p = { { 123456789u, PAGER_NUMERIC, 3, "123", 0 } };
        same(decode(flexAudio(p, 0, Opts(), 0), PAGER_FLEX),
             wants(p, 1600, 1), "FLEX 1-word long-address numeric");
    }

    /* Fixed speed takes a frame whose mode word is damaged, auto not */
    {
        std::vector<Page> p = { { 31337, PAGER_ALPHA, 5, "damaged A", 0 } };
        Syms s = flex(p, 3, 1);
        for (int k : { 32 + 1, 32 + 6, 32 + 11, 32 + 14, 85 })
            s[k].level = (int8_t)-s[k].level;
        Audio x;
        openNoise(x, 0.3f);
        modulate(x, s, Opts());
        openNoise(x, 0.3f);
        same(decode(x, PAGER_FLEX), {}, "FLEX damaged mode word, auto");
        same(decode(x, PAGER_FLEX, 6400), wants(p, 6400, 1),
             "FLEX damaged mode word, fixed 6400");
    }
}

static void noiseTests()
{
    Audio a;
    openNoise(a, 60);
    same(decode(a, PAGER_POCSAG), {}, "POCSAG 60 s open squelch noise");
    same(decode(a, PAGER_FLEX), {}, "FLEX 60 s open squelch noise");
    for (uint16_t b : { 512, 1200, 2400 })
        CHECK(decode(a, PAGER_POCSAG, b).empty());
    for (uint16_t b : { 1600, 3200, 6400 })
        CHECK(decode(a, PAGER_FLEX, b).empty());

    /* Quieted carrier with weak noise */
    Audio q;
    std::normal_distribution<float> g(0, 300);
    for (int i = 0; i < 30 * PAGER_SAMPLE_RATE; i++)
        q.push_back((int16_t)(g(rng) + 2000));
    same(decode(q, PAGER_POCSAG), {}, "POCSAG 30 s quiet carrier");
    same(decode(q, PAGER_FLEX), {}, "FLEX 30 s quiet carrier");
}

/* ---- Tools ---- */

static int decodeFile(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return 2;
    Audio a;
    int16_t s;
    while (fread(&s, 2, 1, fp) == 1)
        a.push_back(s);
    fclose(fp);

    Msgs m = decode(a, PAGER_POCSAG);
    Msgs f = decode(a, PAGER_FLEX);
    m.insert(m.end(), f.begin(), f.end());
    for (const pager_msg_t &x : m)
        printf("%s\n", show(x).c_str());
    printf("%zu message(s)\n", m.size());
    return m.empty() ? 1 : 0;
}

static void writeRaw(const std::string &path, const Audio &a)
{
    FILE *fp = fopen(path.c_str(), "wb");
    if (fp) {
        fwrite(a.data(), 2, a.size(), fp);
        fclose(fp);
    }
}

static int dump(const char *dir, int fs)
{
    Opts o;
    o.fs = fs;
    for (uint16_t b : { 512, 1200, 2400 }) {
        Audio a;
        quiet(a, 0.2f, fs);
        modulate(a, pocsag(pocsagPages(), b), o);
        quiet(a, 0.5f, fs);
        writeRaw(std::string(dir) + "/pocsag" + std::to_string(b) + ".raw",
                 a);
    }
    const char *mn[] = { "1600_2", "3200_4", "3200_2", "6400_4" };
    for (int m = 0; m < 4; m++) {
        Audio a;
        quiet(a, 0.2f, fs);
        modulate(a, flex(flexPages(m), m, 5), o);
        quiet(a, 0.5f, fs);
        writeRaw(std::string(dir) + "/flex" + mn[m] + ".raw", a);
    }
    return 0;
}

int main(int argc, char **argv)
{
    if ((argc > 3) && (strcmp(argv[1], "--dump") == 0))
        return dump(argv[2], atoi(argv[3]));
    if (argc > 1)
        return decodeFile(argv[1]);

    pocsagTests();
    flexTests();
    noiseTests();

    printf("decoders real-time factor (native, one protocol): %.0fx\n",
           audioSec / cpuSec);
    printf("%s\n", failures ? "FAILED" : "PASSED");
    return failures ? 1 : 0;
}
