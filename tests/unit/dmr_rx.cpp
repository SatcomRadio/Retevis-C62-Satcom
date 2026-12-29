/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>
#include "core/state.h"
#include "protocols/DMR/DmrCrypt.h"
#include "protocols/DMR/DmrDemod.h"
#include "protocols/DMR/DmrFec.h"
#include "protocols/DMR/DmrLink.h"
#include "protocols/DMR/DmrStatus.h"
#include "protocols/DMR/DmrMod.h"
#include "protocols/DMR/DmrTx.h"
#include "protocols/DMR/DmrVoice.h"

/* The radio's own ID, for private calls (DmrStatus.c) */
state_t state;

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/*
 * Tables and frames of MMDVMHost (G4KLX), an independent implementation:
 * the first parities of its Golay(20,8) and QR(16,7,6) encoding tables, and
 * a complete idle data burst.
 */
static const uint16_t golayTable[12] = {
    0x0000, 0xB08E, 0xE093, 0x501D, 0x70A9, 0xC027,
    0x903A, 0x20B4, 0x60DC, 0xD052, 0x804F, 0x30C1,
};
static const uint16_t qrTable[12] = {
    0x0000, 0x0273, 0x04E5, 0x0696, 0x09C9, 0x0BBA,
    0x0D2C, 0x0F5F, 0x11E2, 0x1391, 0x1507, 0x1774,
};
static const uint8_t idleBurst[33] = {
    0x53, 0xC2, 0x5E, 0xAB, 0xA8, 0x67, 0x1D, 0xC7, 0x38, 0x3B, 0xD9,
    0x36, 0x00, 0x0D, 0xFF, 0x57, 0xD7, 0x5D, 0xF5, 0xD0, 0x03, 0xF6,
    0xE4, 0x65, 0x17, 0x1B, 0x48, 0xCA, 0x6D, 0x4F, 0xC6, 0x10, 0xB4,
};

static void toBits(const uint8_t *bytes, unsigned n, uint8_t *bits)
{
    for (unsigned i = 0; i < n * 8; i++)
        bits[i] = (bytes[i / 8] >> (7 - i % 8)) & 1;
}

TEST_CASE("DMR Golay(20,8) matches MMDVMHost and corrects 3 errors",
          "[dmr][fec]")
{
    for (unsigned d = 0; d < 12; d++) {
        uint32_t cw = dmrFec_golay2087Encode((uint8_t)d);
        /* MMDVMHost keeps the 12 parity bits left aligned, bytes swapped */
        uint16_t p = (uint16_t)((cw & 0xfff) << 4);
        REQUIRE((uint16_t)((p >> 8) | (p << 8)) == golayTable[d]);
    }

    std::mt19937 rng(1);
    for (int t = 0; t < 2000; t++) {
        uint8_t d = rng() & 0xff, out;
        uint32_t cw = dmrFec_golay2087Encode(d);
        int nerr = t % 4;
        for (int e = 0; e < nerr; e++)
            cw ^= 1u << ((rng() % 20));
        int r = dmrFec_golay2087Decode(cw, &out);
        REQUIRE(r >= 0);
        REQUIRE(r <= nerr);
        REQUIRE(out == d);
    }
}

TEST_CASE("DMR QR(16,7,6) matches MMDVMHost and corrects 2 errors",
          "[dmr][fec]")
{
    for (unsigned d = 0; d < 12; d++)
        REQUIRE(dmrFec_qr1676Encode((uint8_t)d) == qrTable[d]);

    for (unsigned d = 0; d < 128; d++) {
        for (unsigned a = 0; a < 16; a++) {
            for (unsigned b = a; b < 16; b++) {
                uint8_t out;
                uint16_t cw = dmrFec_qr1676Encode((uint8_t)d);
                cw ^= (uint16_t)(1u << a);
                if (b != a)
                    cw ^= (uint16_t)(1u << b);
                REQUIRE(dmrFec_qr1676Decode(cw, &out) >= 0);
                REQUIRE(out == d);
            }
        }
    }
}

TEST_CASE("DMR idle burst of MMDVMHost decodes", "[dmr][fec]")
{
    uint8_t bits[264], st, info[196], out[12];

    toBits(idleBurst, 33, bits);

    uint32_t code = 0;
    for (int i = 0; i < 10; i++)
        code = (code << 1) | bits[98 + i];
    for (int i = 0; i < 10; i++)
        code = (code << 1) | bits[156 + i];
    /* MMDVMHost fills the slot type in when sending: zero here */
    REQUIRE(dmrFec_golay2087Decode(code, &st) == 0);
    REQUIRE(st == 0);

    /* Base station data sync */
    uint64_t sync = 0;
    for (int i = 0; i < 48; i++)
        sync = (sync << 1) | bits[108 + i];
    REQUIRE(sync == 0xDFF57D75DF5Dull);

    memcpy(info, bits, 98);
    memcpy(&info[98], &bits[166], 98);
    REQUIRE(dmrFec_bptc19696Decode(info, out));
}

TEST_CASE("DMR BPTC(196,96) round trip and error correction", "[dmr][fec]")
{
    std::mt19937 rng(2);

    for (int t = 0; t < 200; t++) {
        uint8_t in[12], out[12], bits[196];
        for (auto &b : in)
            b = rng() & 0xff;
        dmrFec_bptc19696Encode(in, bits);
        /* Errors in different rows and columns of the matrix */
        int nerr = t % 4;
        for (int e = 0; e < nerr; e++)
            bits[(e * 53 + t) % 196] ^= 1;
        REQUIRE(dmrFec_bptc19696Decode(bits, out));
        REQUIRE(memcmp(in, out, 12) == 0);
    }
}

TEST_CASE("DMR RS(12,9) and embedded link control", "[dmr][fec]")
{
    uint8_t lc[12] = { 0x00, 0x00, 0x00, 0x00, 0x0b, 0xcc, 0x2e, 0x1c, 0xb2 };
    dmrFec_rs129Parity(lc, &lc[9]);
    REQUIRE(dmrFec_rs129Check(lc));
    lc[4] ^= 0x10;
    REQUIRE_FALSE(dmrFec_rs129Check(lc));
    lc[4] ^= 0x10;

    uint8_t raw[128], back[9];
    dmrFec_embeddedLcEncode(lc, raw);
    REQUIRE(dmrFec_embeddedLcDecode(raw, back));
    REQUIRE(memcmp(lc, back, 9) == 0);
    raw[77] ^= 1; /* One error is corrected */
    REQUIRE(dmrFec_embeddedLcDecode(raw, back));
    REQUIRE(memcmp(lc, back, 9) == 0);
}

/*
 * A DMR transmitter: bursts as bits, 4FSK with a root raised cosine filter
 * at a symbol rate a little off, as a discriminator would output it.
 */
namespace
{

const uint64_t BS_VOICE = 0x755FD7DF75F7ull;
const uint64_t MS_VOICE = 0x7F7D5DD57DFDull;
const uint64_t DATA_FLIP = 0xAAAAAAAAAAAAull;

struct Lc {
    bool group;
    uint32_t dst, src;
    uint8_t options;
};

void lcBytes(const Lc &c, uint8_t lc[12])
{
    memset(lc, 0, 12);
    lc[0] = c.group ? DMR_FLCO_GROUP : DMR_FLCO_PRIVATE;
    lc[2] = c.options;
    lc[3] = c.dst >> 16;
    lc[4] = c.dst >> 8;
    lc[5] = c.dst;
    lc[6] = c.src >> 16;
    lc[7] = c.src >> 8;
    lc[8] = c.src;
}

/*
 * The privacy (PI) bit of each EMB sent, by EMB, from the first: true sets
 * it. Past its end, clear. Set by a test, cleared after.
 */
static std::vector<bool> piPattern;
static size_t embSent;

struct Tx {
    std::vector<uint8_t> bits; /* Dibits as bit pairs */
    std::mt19937 rng{ 7 };

    void put(uint64_t v, int n)
    {
        for (int i = n - 1; i >= 0; i--)
            bits.push_back((v >> i) & 1);
    }

    void random(int n)
    {
        for (int i = 0; i < n; i++)
            bits.push_back(rng() & 1);
    }

    void cach(int slot)
    {
        /* TACT bit TC at bit 4, the rest random */
        for (int i = 0; i < 24; i++)
            bits.push_back((i == 4) ? (uint8_t)(slot - 1) : (rng() & 1));
    }

    void slotType(uint8_t cc, uint8_t dt, int half)
    {
        uint32_t cw = dmrFec_golay2087Encode((uint8_t)(cc << 4 | dt));
        put(half == 0 ? (cw >> 10) : (cw & 0x3ff), 10);
    }

    void data(uint8_t cc, uint8_t dt, const uint8_t info[12], uint64_t sync)
    {
        uint8_t b[196];
        dmrFec_bptc19696Encode(info, b);
        bits.insert(bits.end(), b, b + 98);
        slotType(cc, dt, 0);
        put(sync ^ DATA_FLIP, 48);
        slotType(cc, dt, 1);
        bits.insert(bits.end(), b + 98, b + 196);
    }

    void lcBurst(uint8_t cc, uint8_t dt, const Lc &c, uint64_t sync)
    {
        uint8_t lc[12];
        lcBytes(c, lc);
        dmrFec_rs129Parity(lc, &lc[9]);
        uint8_t m = (dt == DMR_DT_VOICE_LC_HEADER) ? 0x96 : 0x99;
        lc[9] ^= m;
        lc[10] ^= m;
        lc[11] ^= m;
        data(cc, dt, lc, sync);
    }

    void idle(uint8_t cc, uint64_t sync)
    {
        uint8_t info[12];
        for (auto &b : info)
            b = rng() & 0xff;
        data(cc, DMR_DT_IDLE, info, sync);
    }

    /* Voice burst n (0 = A) of a superframe */
    void voice(uint8_t cc, const Lc &c, int n, uint64_t sync)
    {
        random(108);
        if (n == 0) {
            put(sync, 48);
        } else {
            static const uint8_t lcss[6] = { 0, 1, 3, 3, 2, 0 };
            uint8_t lc[12], raw[128];
            lcBytes(c, lc);
            dmrFec_embeddedLcEncode(lc, raw);
            bool pi = (embSent < piPattern.size()) && piPattern[embSent];
            embSent++;
            uint16_t emb = dmrFec_qr1676Encode(
                (uint8_t)(cc << 3 | (pi ? 4 : 0) | (lcss[n] & 3)));
            put(emb >> 8, 8);
            if (n >= 1 && n <= 4)
                bits.insert(bits.end(), raw + 32 * (n - 1), raw + 32 * n);
            else
                put(0, 32);
            put(emb & 0xff, 8);
        }
        random(108);
    }
};

double rrcPulse(double t)
{
    const double a = 0.2;
    if (std::fabs(t) < 1e-9)
        return 1.0 - a + 4.0 * a / M_PI;
    if (std::fabs(std::fabs(t) - 1.0 / (4.0 * a)) < 1e-9)
        return a / std::sqrt(2.0)
             * ((1.0 + 2.0 / M_PI) * std::sin(M_PI / (4.0 * a))
                + (1.0 - 2.0 / M_PI) * std::cos(M_PI / (4.0 * a)));
    return (std::sin(M_PI * t * (1.0 - a))
            + 4.0 * a * t * std::cos(M_PI * t * (1.0 + a)))
         / (M_PI * t * (1.0 - (4.0 * a * t) * (4.0 * a * t)));
}

/*
 * The discriminator output: lead samples of noise first, then the bits;
 * symbol rate off by ppm; deviation of an outer symbol in input units.
 */
std::vector<int16_t> modulate(const std::vector<uint8_t> &bits, int lead,
                              double ppm, double outer, double dc, double noise,
                              bool invert, unsigned seed = 3)
{
    std::vector<double> sym;
    for (size_t i = 0; i + 1 < bits.size(); i += 2) {
        double v = bits[i + 1] ? 3.0 : 1.0;
        sym.push_back(bits[i] ? -v : v);
    }

    std::mt19937 rng(seed);
    std::normal_distribution<double> gauss(0.0, 1.0);
    double rate = 4800.0 * (1.0 + ppm * 1e-6) / 48000.0;
    size_t total = (size_t)lead + (size_t)((double)sym.size() / rate) + 480;
    std::vector<int16_t> out(total);

    for (size_t n = 0; n < total; n++) {
        double v = 0;
        if ((long)n >= lead) {
            double t = (double)(n - lead) * rate;
            long k0 = (long)std::floor(t);
            for (long k = k0 - 5; k <= k0 + 5; k++) {
                if (k < 0 || k >= (long)sym.size())
                    continue;
                v += sym[k] * rrcPulse(t - (double)k);
            }
        }
        v = v * outer / 3.0 * (invert ? -1 : 1) + dc + noise * gauss(rng);
        out[n] = (int16_t)std::max(-32768.0, std::min(32767.0, v));
    }

    return out;
}

/* A base station downlink: a call on timeslot 1, idle on timeslot 2 */
std::vector<uint8_t> bsCall(const Lc &c, uint8_t cc, int superframes,
                            bool headers, bool terminator)
{
    Tx tx;
    auto pair = [&](auto slot1) {
        tx.cach(1);
        slot1();
        tx.cach(2);
        tx.idle(cc, BS_VOICE);
    };

    for (int i = 0; i < 4; i++)
        pair([&] { tx.idle(cc, BS_VOICE); });
    if (headers) {
        for (int i = 0; i < 3; i++)
            pair([&] { tx.lcBurst(cc, DMR_DT_VOICE_LC_HEADER, c, BS_VOICE); });
    }
    for (int f = 0; f < superframes; f++) {
        for (int n = 0; n < 6; n++)
            pair([&] { tx.voice(cc, c, n, BS_VOICE); });
    }
    if (terminator) {
        for (int i = 0; i < 2; i++)
            pair([&] { tx.lcBurst(cc, DMR_DT_TERMINATOR_LC, c, BS_VOICE); });
    }
    for (int i = 0; i < 6; i++)
        pair([&] { tx.idle(cc, BS_VOICE); });

    return tx.bits;
}

struct Rx {
    struct dmrLink link;
    std::vector<dmrEvent> events;

    Rx()
    {
        dmrLink_init(
            &link,
            [](void *u, const dmrEvent *ev) {
                static_cast<Rx *>(u)->events.push_back(*ev);
                if (getenv("DMR_DEBUG")) {
                    if (ev->type == DMR_EV_CALL) {
                        const dmrCall &c = ev->u.call.call;
                        printf("call %d slot %d cc %d ids %d %u -> %u enc %d "
                               "late %d\n",
                               ev->u.call.what, c.slot, c.colourCode, c.ids,
                               c.src, c.dst, c.encrypted, c.lateEntry);
                    } else if (ev->type == DMR_EV_LOCK) {
                        printf("lock %d sync %d\n", ev->u.lock.locked,
                               ev->u.lock.sync);
                    } else {
                        printf("data slot %d cc %d dt %d\n", ev->u.data.slot,
                               ev->u.data.colourCode, ev->u.data.dataType);
                    }
                }
            },
            this);
    }

    void run(const std::vector<int16_t> &s)
    {
        /* In blocks, as the radio delivers them */
        for (size_t i = 0; i < s.size(); i += 1440)
            dmrLink_process(&link, &s[i],
                            (unsigned)std::min<size_t>(1440, s.size() - i));
    }

    std::vector<dmrEvent> calls(enum dmrCallWhat what) const
    {
        std::vector<dmrEvent> r;
        for (const auto &e : events) {
            if (e.type == DMR_EV_CALL && e.u.call.what == what)
                r.push_back(e);
        }
        return r;
    }

    /* Last state of the call that ended */
    dmrCall ended() const
    {
        auto e = calls(DMR_CALL_END);
        REQUIRE(e.size() == 1);
        return e[0].u.call.call;
    }
};

} // namespace

TEST_CASE("DMR base station group call", "[dmr][rx]")
{
    Lc c{ true, 3020, 3021234, 0 };
    Rx rx;

    rx.run(
        modulate(bsCall(c, 1, 3, true, true), 1234, 40, 6000, 500, 300, false));

    dmrCall e = rx.ended();
    REQUIRE(e.slot == 1);
    REQUIRE(e.colourCode == 1);
    REQUIRE(e.ids);
    REQUIRE(e.group);
    REQUIRE(e.dst == 3020);
    REQUIRE(e.src == 3021234);
    REQUIRE_FALSE(e.encrypted);
    REQUIRE_FALSE(e.lateEntry);
    REQUIRE(rx.calls(DMR_CALL_START).size() == 1);
    REQUIRE_FALSE(dmrLink_inverted(&rx.link));

    /* Each voice burst of the three superframes, for its speech */
    int voice = 0;
    for (const auto &ev : rx.events) {
        if (ev.type != DMR_EV_VOICE)
            continue;
        voice++;
        REQUIRE(ev.u.voice.slot == 1);
        REQUIRE_FALSE(ev.u.voice.encrypted);
    }
    REQUIRE(voice == 18);
}

TEST_CASE("DMR privacy bit in one EMB does not mark a call encrypted",
          "[dmr][rx]")
{
    Lc c{ true, 37270, 37272, 0 };

    /* One EMB of fifteen with PI set, as a burst with errors can decode:
     * the call stays clear */
    piPattern.assign(15, false);
    piPattern[7] = true;
    embSent = 0;
    {
        Rx rx;
        rx.run(modulate(bsCall(c, 1, 3, true, true), 1234, 40, 6000, 500, 300,
                        false));
        REQUIRE_FALSE(rx.ended().encrypted);
    }

    /* Two apart: still clear */
    piPattern.assign(15, false);
    piPattern[3] = piPattern[9] = true;
    embSent = 0;
    {
        Rx rx;
        rx.run(modulate(bsCall(c, 1, 3, true, true), 1234, 40, 6000, 500, 300,
                        false));
        REQUIRE_FALSE(rx.ended().encrypted);
    }

    /* Every EMB: an encrypted call */
    piPattern.assign(15, true);
    embSent = 0;
    {
        Rx rx;
        rx.run(modulate(bsCall(c, 1, 3, true, true), 1234, 40, 6000, 500, 300,
                        false));
        REQUIRE(rx.ended().encrypted);
    }

    piPattern.clear();
}

TEST_CASE("DMR late entry from the embedded link control", "[dmr][rx]")
{
    Lc c{ false, 1234567, 7654321, DMR_OPT_PRIVACY };
    Rx rx;

    rx.run(modulate(bsCall(c, 7, 4, false, false), 77, -30, 5000, -800, 250,
                    false));

    auto start = rx.calls(DMR_CALL_START);
    REQUIRE(start.size() == 1);
    REQUIRE_FALSE(start[0].u.call.call.ids);

    dmrCall e = rx.ended();
    REQUIRE(e.ids);
    REQUIRE(e.lateEntry);
    REQUIRE_FALSE(e.group);
    REQUIRE(e.dst == 1234567);
    REQUIRE(e.src == 7654321);
    REQUIRE(e.encrypted);
    REQUIRE(e.colourCode == 7);

    /* Its speech is not to be played once the privacy is seen */
    const dmrEvent *last = nullptr;
    for (const auto &ev : rx.events)
        if (ev.type == DMR_EV_VOICE)
            last = &ev;
    REQUIRE(last != nullptr);
    REQUIRE(last->u.voice.encrypted);
    REQUIRE(last->u.voice.colourCode == 7);
}

TEST_CASE("DMR inverted discriminator is detected", "[dmr][rx]")
{
    Lc c{ true, 91, 2345678, 0 };
    Rx rx;

    rx.run(modulate(bsCall(c, 3, 3, true, true), 500, 0, 7000, 0, 300, true));

    REQUIRE(dmrLink_inverted(&rx.link));
    dmrCall e = rx.ended();
    REQUIRE(e.ids);
    REQUIRE(e.dst == 91);
    REQUIRE(e.src == 2345678);
}

TEST_CASE("DMR simplex call from a mobile", "[dmr][rx]")
{
    Lc c{ true, 99, 3027001, 0 };
    Tx tx;

    /* One timeslot of two: a burst every 60 ms (288 symbols), inner
     * symbols in between */
    auto gap = [&] {
        for (int i = 0; i < 144; i++) {
            tx.bits.push_back(i & 1);
            tx.bits.push_back(0);
        }
    };
    for (int i = 0; i < 3; i++) {
        tx.lcBurst(1, DMR_DT_VOICE_LC_HEADER, c, MS_VOICE);
        tx.random(24);
        gap();
    }
    for (int f = 0; f < 3; f++) {
        for (int n = 0; n < 6; n++) {
            tx.voice(1, c, n, MS_VOICE);
            tx.random(24);
            gap();
        }
    }
    tx.lcBurst(1, DMR_DT_TERMINATOR_LC, c, MS_VOICE);
    tx.random(24);

    Rx rx;
    rx.run(modulate(tx.bits, 3000, 20, 6000, 300, 300, false));

    dmrCall e = rx.ended();
    REQUIRE(e.slot == 0);
    REQUIRE(e.ids);
    REQUIRE(e.dst == 99);
    REQUIRE(e.src == 3027001);
}

/** A simplex call's bits: its header, some voice superframes, a terminator */
static std::vector<uint8_t> simplexCall(const Lc &c, unsigned superframes,
                                        bool header, bool terminator)
{
    Tx tx;
    auto gap = [&] {
        for (int i = 0; i < 144; i++) {
            tx.bits.push_back(i & 1);
            tx.bits.push_back(0);
        }
    };
    if (header) {
        for (int i = 0; i < 3; i++) {
            tx.lcBurst(1, DMR_DT_VOICE_LC_HEADER, c, MS_VOICE);
            tx.random(24);
            gap();
        }
    }
    for (unsigned f = 0; f < superframes; f++) {
        for (int n = 0; n < 6; n++) {
            tx.voice(1, c, n, MS_VOICE);
            tx.random(24);
            gap();
        }
    }
    if (terminator) {
        tx.lcBurst(1, DMR_DT_TERMINATOR_LC, c, MS_VOICE);
        tx.random(24);
    }
    return tx.bits;
}

TEST_CASE("DMR call is held through a short fade, ended by a long one",
          "[dmr][rx]")
{
    Lc c{ true, 99, 3027001, 0 };

    SECTION("1.2 s fade: the call goes on with its names")
    {
        Rx rx;
        rx.run(modulate(simplexCall(c, 2, true, false), 3000, 20, 6000, 300,
                        300, false));
        rx.run(modulate(std::vector<uint8_t>(), 48000 * 6 / 5, 0, 6000, 0, 3000,
                        false));
        rx.run(modulate(simplexCall(c, 1, false, true), 3000, 20, 6000, 300,
                        300, false));

        REQUIRE(rx.calls(DMR_CALL_START).size() == 1);
        dmrCall e = rx.ended();
        REQUIRE(e.ids);
        REQUIRE(e.dst == 99);
        REQUIRE(e.src == 3027001);
    }

    SECTION("3 s fade: the call is over before the signal returns")
    {
        Rx rx;
        rx.run(modulate(simplexCall(c, 2, true, false), 3000, 20, 6000, 300,
                        300, false));
        rx.run(modulate(std::vector<uint8_t>(), 48000 * 3, 0, 6000, 0, 3000,
                        false));
        REQUIRE(rx.calls(DMR_CALL_END).size() == 1);
    }
}

TEST_CASE("DMR noise after a call cut off is not played as voice", "[dmr][rx]")
{
    /* The transmitter stops without a terminator: the flywheel goes on for
     * a few bursts, and their noise must not reach the speech decoder */
    Lc c{ true, 99, 3027001, 0 };
    Rx rx;
    rx.run(modulate(simplexCall(c, 2, true, false), 3000, 20, 6000, 300, 300,
                    false));
    /* The C62's discriminator with no carrier: in band and loud, its bursts
     * 0.85 to 1.2 of the outer level from the ideal symbols. Random levels
     * at the symbol rate, shaped as the symbols, three times the outer */
    std::mt19937 rng(7);
    std::normal_distribution<double> gauss(0.0, 1.0);
    std::vector<double> lv(4800 + 12);
    for (auto &v : lv)
        v = 18000.0 * gauss(rng);
    std::vector<int16_t> tail(48000);
    for (size_t n = 0; n < tail.size(); n++) {
        double t = (double)n / 10.0, v = 0;
        for (long k = (long)t - 5; k <= (long)t + 5; k++) {
            if (k >= 0)
                v += lv[(size_t)k] * rrcPulse(t - (double)k);
        }
        tail[n] = (int16_t)std::max(-32768.0, std::min(32767.0, v));
    }
    rx.run(tail);

    size_t voice = 0;
    for (const auto &e : rx.events)
        voice += (e.type == DMR_EV_VOICE);
    REQUIRE(voice == 12);
}

TEST_CASE("DMR noise alone does not lock", "[dmr][rx]")
{
    std::vector<uint8_t> none;
    Rx rx;

    rx.run(modulate(none, 48000 * 5, 0, 6000, 0, 3000, false));

    for (const auto &e : rx.events)
        REQUIRE(e.type != DMR_EV_CALL);
}

TEST_CASE("DMR status filters and recent calls", "[dmr][status]")
{
    dmrEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = DMR_EV_CALL;
    dmrCall &c = ev.u.call.call;
    c.slot = 2;
    c.colourCode = 1;
    c.ids = true;
    c.group = true;
    /* IDs no other test uses: the recent calls stay across a reset (they
     * are history), so other tests' calls may be there before */
    c.dst = 3099;
    c.src = 3099991;

    dmrStatus_setFilter(DMR_SLOTS_BOTH, 0);
    dmrStatus_reset(446000000);
    dmrStatus st;
    dmr_getStatus(&st);
    const unsigned expected = std::min<unsigned>(st.nRecent + 1u,
                                                 DMR_STATUS_RECENT);
    ev.u.call.what = DMR_CALL_START;
    REQUIRE(dmrStatus_onEvent(&ev, 1000));

    dmr_getStatus(&st);
    const dmrStatusCall *shown = dmr_shownCall(&st, 1500);
    REQUIRE(shown != nullptr);
    REQUIRE(shown->call.dst == 3099);
    REQUIRE(shown->active);

    ev.u.call.what = DMR_CALL_END;
    dmrStatus_onEvent(&ev, 5000);
    dmr_getStatus(&st);
    REQUIRE(st.nRecent == expected);
    REQUIRE(st.recent[0].call.dst == 3099);
    REQUIRE(dmr_shownCall(&st, 6000) == &st.recent[0]);
    REQUIRE(dmr_shownCall(&st, 5000 + DMR_STATUS_HANG_MS) == nullptr);

    /* The same call again replaces its entry */
    ev.u.call.what = DMR_CALL_START;
    dmrStatus_onEvent(&ev, 9000);
    ev.u.call.what = DMR_CALL_END;
    dmrStatus_onEvent(&ev, 9500);
    dmr_getStatus(&st);
    REQUIRE(st.nRecent == expected);

    /* Filters: timeslot 1 only, then colour code 2 only */
    dmrStatus_setFilter(DMR_SLOTS_1, 0);
    ev.u.call.what = DMR_CALL_START;
    REQUIRE_FALSE(dmrStatus_onEvent(&ev, 10000));
    c.slot = 1;
    REQUIRE(dmrStatus_onEvent(&ev, 10000));
    dmrStatus_setFilter(DMR_SLOTS_BOTH, 3);
    REQUIRE_FALSE(dmrStatus_onEvent(&ev, 10000));
    c.colourCode = 2;
    REQUIRE(dmrStatus_onEvent(&ev, 10000));
    /* A single transmitter has no timeslot */
    dmrStatus_setFilter(DMR_SLOTS_2, 0);
    c.slot = 0;
    REQUIRE(dmrStatus_wanted(&c));
    dmrStatus_setFilter(DMR_SLOTS_BOTH, 0);
}

TEST_CASE("DMR call stopped on the keypad is hidden and silent until it ends",
          "[dmr][status]")
{
    dmrStatus_setFilter(DMR_SLOTS_BOTH, 0);
    dmrStatus_reset(446000000);

    dmrEvent call;
    memset(&call, 0, sizeof(call));
    call.type = DMR_EV_CALL;
    call.u.call.what = DMR_CALL_START;
    call.u.call.call.slot = 1;
    call.u.call.call.colourCode = 1;
    call.u.call.call.ids = true;
    call.u.call.call.dst = 3020;
    call.u.call.call.src = 3021234;
    REQUIRE(dmrStatus_onEvent(&call, 1000));

    dmrEvent voice;
    memset(&voice, 0, sizeof(voice));
    voice.type = DMR_EV_VOICE;
    voice.u.voice.slot = 1;
    voice.u.voice.colourCode = 1;
    REQUIRE(dmrStatus_onEvent(&voice, 1100));

    // Red: no call shown, not even as just ended; in the recent calls
    REQUIRE(dmrStatus_stopCall(1200));
    dmrStatus st;
    dmr_getStatus(&st);
    REQUIRE(dmr_shownCall(&st, 1300) == nullptr);
    REQUIRE(st.nRecent >= 1);
    REQUIRE(st.recent[0].call.dst == 3020);

    // Its speech and updates are held back, its end too
    REQUIRE_FALSE(dmrStatus_onEvent(&voice, 1400));
    call.u.call.what = DMR_CALL_UPDATE;
    REQUIRE_FALSE(dmrStatus_onEvent(&call, 1500));
    dmr_getStatus(&st);
    REQUIRE(dmr_shownCall(&st, 1500) == nullptr);
    call.u.call.what = DMR_CALL_END;
    REQUIRE_FALSE(dmrStatus_onEvent(&call, 1600));

    // The next call is heard
    call.u.call.what = DMR_CALL_START;
    REQUIRE(dmrStatus_onEvent(&call, 2000));
    REQUIRE(dmrStatus_onEvent(&voice, 2100));
    dmr_getStatus(&st);
    REQUIRE(dmr_shownCall(&st, 2100) != nullptr);

    // Ended but still shown: red hides it; then nothing is left to stop
    call.u.call.what = DMR_CALL_END;
    dmrStatus_onEvent(&call, 2200);
    REQUIRE(dmrStatus_stopCall(2300));
    dmr_getStatus(&st);
    REQUIRE(dmr_shownCall(&st, 2300) == nullptr);
    REQUIRE_FALSE(dmrStatus_stopCall(2400));
}

static bool callEvent(enum dmrCallWhat what, uint32_t dst, uint32_t src,
                      bool group, long long at)
{
    struct dmrEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = DMR_EV_CALL;
    ev.u.call.what = what;
    ev.u.call.call.colourCode = 1;
    ev.u.call.call.ids = true;
    ev.u.call.call.group = group;
    ev.u.call.call.dst = dst;
    ev.u.call.call.src = src;
    return dmrStatus_onEvent(&ev, at);
}

/* A voice burst of the call on: played, and shown as such? */
static bool heard(long long at)
{
    struct dmrEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = DMR_EV_VOICE;
    ev.u.voice.colourCode = 0xff;
    bool played = dmrStatus_onEvent(&ev, at);
    struct dmrStatus st;
    dmr_getStatus(&st);
    REQUIRE(st.slot[0].active == played);
    return played;
}

static const uint32_t OWN_ID = 5051270;

static void statusStart(void)
{
    state.settings.dmrTxId = OWN_ID;
    dmrStatus_setFilter(DMR_SLOTS_BOTH, 0);
    dmrStatus_holdTg(0);
    dmrStatus_reset(439125000);
}

TEST_CASE("DMR held talkgroup: other calls are neither shown nor played",
          "[dmr][status]")
{
    statusStart();
    REQUIRE(callEvent(DMR_CALL_START, 1024, 123456, true, 1000));
    REQUIRE(heard(1060));
    REQUIRE(callEvent(DMR_CALL_END, 1024, 123456, true, 2000));
    dmrStatus_holdTg(1024);

    REQUIRE(callEvent(DMR_CALL_START, 1024, 123456, true, 3000));
    REQUIRE(heard(3060));
    REQUIRE(callEvent(DMR_CALL_END, 1024, 123456, true, 4000));

    REQUIRE_FALSE(callEvent(DMR_CALL_START, 2222, 123456, true, 5000));
    REQUIRE_FALSE(heard(5060));
    REQUIRE_FALSE(callEvent(DMR_CALL_UPDATE, 2222, 123456, true, 5300));
    REQUIRE_FALSE(heard(5360));
    /* The hold changed during a call: both follow */
    dmrStatus_holdTg(0);
    REQUIRE(heard(5420));
    dmrStatus_holdTg(1024);
    REQUIRE_FALSE(heard(5480));
    REQUIRE_FALSE(callEvent(DMR_CALL_END, 2222, 123456, true, 6000));

    /* A private call, to this radio too: nor called back */
    REQUIRE_FALSE(callEvent(DMR_CALL_START, OWN_ID, 123456, false, 7000));
    REQUIRE_FALSE(heard(7060));
    REQUIRE_FALSE(callEvent(DMR_CALL_END, OWN_ID, 123456, false, 8000));
    REQUIRE(dmrStatus_startReply(8100) == 0);

    /* The held one again, not judged by the call before */
    REQUIRE(callEvent(DMR_CALL_START, 1024, 123456, true, 9000));
    REQUIRE(heard(9060));
    REQUIRE(callEvent(DMR_CALL_END, 1024, 123456, true, 9500));
    dmrStatus_holdTg(0);
}

TEST_CASE("DMR private reply: 10 s from the end of the call", "[dmr][status]")
{
    struct dmrStatus st;
    statusStart();
    REQUIRE(dmrStatus_startReply(500) == 0);
    REQUIRE(callEvent(DMR_CALL_START, OWN_ID, 123456, false, 1000));
    REQUIRE(callEvent(DMR_CALL_END, OWN_ID, 123456, false, 21000));
    REQUIRE(dmrStatus_startReply(30900) == 123456);
    dmr_getStatus(&st);
    REQUIRE(st.replyTo == 123456);
    REQUIRE(dmrStatus_startReply(31000) == 0);
    dmr_getStatus(&st);
    REQUIRE(st.replyTo == 0);

    /* Not a call to another radio, nor after a change of frequency */
    REQUIRE(callEvent(DMR_CALL_START, 77, 88, false, 40000));
    REQUIRE(callEvent(DMR_CALL_END, 77, 88, false, 41000));
    REQUIRE(dmrStatus_startReply(41100) == 0);
    REQUIRE(callEvent(DMR_CALL_START, OWN_ID, 99, false, 50000));
    REQUIRE(callEvent(DMR_CALL_END, OWN_ID, 99, false, 51000));
    dmrStatus_reset(439125000);
    REQUIRE(dmrStatus_startReply(51100) == 0);
}

TEST_CASE("DMR voice burst to AMBE+2 frames", "[dmr][voice]")
{
    /* Code word sizes of an AMBE+2 frame: C0 to C3 */
    static const int used[4] = { 24, 23, 11, 14 };

    /* Each of a frame's 72 bits lands on its own code word bit */
    for (int f = 0; f < DMR_VOICE_FRAMES; f++) {
        int seen[4][24] = {};
        for (int bit = 0; bit < DMR_VOICE_FRAME_BITS; bit++) {
            uint8_t burst[DMR_BURST_BITS] = {};
            /* Frame 2 goes around the 48 bits of sync in the middle */
            int at = (f == 0)   ? bit :
                     (f == 2)   ? 192 + bit :
                     (bit < 36) ? 72 + bit :
                                  156 + bit - 36;
            burst[at] = 1;
            dmrAmbeFrame frames[DMR_VOICE_FRAMES];
            dmrVoice_frames(burst, frames);
            int ones = 0;
            for (int g = 0; g < DMR_VOICE_FRAMES; g++)
                for (int w = 0; w < 4; w++)
                    for (int x = 0; x < 24; x++)
                        if (frames[g][w][x]) {
                            ones++;
                            REQUIRE(g == f);
                            REQUIRE(x < used[w]);
                            seen[w][x]++;
                        }
            REQUIRE(ones == 1);
        }
        for (int w = 0; w < 4; w++)
            for (int x = 0; x < used[w]; x++)
                REQUIRE(seen[w][x] == 1);
    }

    /* The sync or embedded signalling is not speech */
    uint8_t burst[DMR_BURST_BITS] = {};
    memset(&burst[108], 1, 48);
    dmrAmbeFrame frames[DMR_VOICE_FRAMES];
    dmrVoice_frames(burst, frames);
    for (int g = 0; g < DMR_VOICE_FRAMES; g++)
        for (int w = 0; w < 4; w++)
            for (int x = 0; x < 24; x++)
                REQUIRE(frames[g][w][x] == 0);
}

TEST_CASE("DMR voice frames with each bit's reliability", "[dmr][voice]")
{
    std::mt19937 rng(5);
    /* Each bit's place in the burst as its reliability, low byte then high
     * byte, tells where it went */
    uint8_t bits[DMR_BURST_BITS], lo[DMR_BURST_BITS], hi[DMR_BURST_BITS];
    for (int i = 0; i < DMR_BURST_BITS; i++) {
        bits[i] = (uint8_t)(rng() & 1);
        lo[i] = (uint8_t)i;
        hi[i] = (uint8_t)(i >> 8);
    }

    dmrAmbeFrame hard[DMR_VOICE_FRAMES];
    dmrAmbeSoftFrame sf[DMR_VOICE_FRAMES], sfHi[DMR_VOICE_FRAMES],
        sure[DMR_VOICE_FRAMES];
    dmrVoice_frames(bits, hard);
    dmrVoice_softFrames(bits, lo, sf);
    dmrVoice_softFrames(bits, hi, sfHi);
    dmrVoice_softFrames(bits, NULL, sure);

    static const int used[4] = { 24, 23, 11, 14 };
    for (int f = 0; f < DMR_VOICE_FRAMES; f++)
        for (int w = 0; w < 4; w++)
            for (int x = 0; x < 24; x++) {
                if (x >= used[w]) {
                    REQUIRE(sf[f][w][x].bit == 0);
                    continue;
                }
                REQUIRE(sf[f][w][x].bit == hard[f][w][x]);
                int at = sf[f][w][x].reliability
                       | (sfHi[f][w][x].reliability << 8);
                REQUIRE(bits[at] == hard[f][w][x]);
                REQUIRE((at < 108 || at >= 156)); /* Not the sync */
                REQUIRE(sure[f][w][x].reliability == 255);
            }
}

TEST_CASE("AMBE+2 frame sent in one piece, as NXDN's", "[dmr][voice]")
{
    /* The first frame of a DMR burst is one piece too: the same frame */
    std::mt19937 rng(17);
    uint8_t bits[DMR_BURST_BITS], soft[DMR_BURST_BITS];
    for (int i = 0; i < DMR_BURST_BITS; i++) {
        bits[i] = (uint8_t)(rng() & 1);
        soft[i] = (uint8_t)rng();
    }
    dmrAmbeSoftFrame burst[DMR_VOICE_FRAMES], one;
    dmrVoice_softFrames(bits, soft, burst);
    dmrVoice_softFrame(bits, soft, one);
    REQUIRE(memcmp(burst[0], one, sizeof(one)) == 0);
    dmrVoice_softFrame(&bits[192], &soft[192], one);
    REQUIRE(memcmp(burst[2], one, sizeof(one)) == 0);
}

TEST_CASE("DMR demodulator: reliability of each bit", "[dmr][demod]")
{
    /* Clean symbols are all sure; noise makes some of them guesses */
    struct dmrTxCall call = { true, 37270, 37271 };
    for (double noise : { 0.0, 1500.0 }) {
        struct dmrMod mod;
        dmrMod_init(&mod, 6000.0f);
        std::vector<int16_t> samples;
        int16_t period[DMR_MOD_PERIOD_SAMPLES];
        uint8_t b[DMR_BURST_BITS], speech[216];
        dmrTx_silence(speech);
        for (int i = 0; i < 3; i++) {
            dmrTx_lcBurst(b, 1, DMR_DT_VOICE_LC_HEADER, &call);
            dmrMod_period(&mod, b, period);
            samples.insert(samples.end(), period,
                           period + DMR_MOD_PERIOD_SAMPLES);
        }
        for (unsigned n = 0; n < 6; n++) {
            dmrTx_voiceBurst(b, 1, n, &call, speech);
            dmrMod_period(&mod, b, period);
            samples.insert(samples.end(), period,
                           period + DMR_MOD_PERIOD_SAMPLES);
        }
        std::mt19937 rng(9);
        std::normal_distribution<double> gauss(0.0, noise > 0 ? noise : 1);
        if (noise > 0)
            for (auto &s : samples)
                s = (int16_t)std::max(-32768.0,
                                      std::min(32767.0, s + gauss(rng)));

        static struct dmrDemod d;
        struct Seen {
            unsigned bursts = 0, weak = 0, minSure = 255;
        } seen;
        dmrDemod_init(
            &d,
            [](void *u, const dmrBurst *bu) {
                Seen *s = static_cast<Seen *>(u);
                s->bursts++;
                for (int i = 0; i < DMR_BURST_BITS; i++) {
                    if (bu->soft[i] < 100)
                        s->weak++;
                    if (bu->soft[i] < s->minSure)
                        s->minSure = bu->soft[i];
                }
            },
            &seen);
        dmrDemod_process(&d, samples.data(), (unsigned)samples.size());

        REQUIRE(seen.bursts >= 8);
        if (noise == 0)
            REQUIRE(seen.minSure >= 150);
        else
            REQUIRE(seen.weak > 0);
    }
}

TEST_CASE("DMR demodulator follows a DC drift within a burst", "[dmr][demod]")
{
    /*
     * The C62's discriminator DC wanders within a burst (mostly below
     * 200 Hz): a call with a 60 Hz wander of a quarter of the outer level
     * must still come out with few speech bit errors (about 1%; 10% with
     * the DC measured on the sync alone)
     */
    struct dmrTxCall call = { true, 37270, 37271 };
    struct dmrMod mod;
    dmrMod_init(&mod, 6000.0f);
    std::vector<int16_t> samples;
    int16_t period[DMR_MOD_PERIOD_SAMPLES];
    uint8_t b[DMR_BURST_BITS], speech[216];
    dmrTx_silence(speech);
    for (int i = 0; i < 3; i++) {
        dmrTx_lcBurst(b, 1, DMR_DT_VOICE_LC_HEADER, &call);
        dmrMod_period(&mod, b, period);
        samples.insert(samples.end(), period, period + DMR_MOD_PERIOD_SAMPLES);
    }
    for (int sf = 0; sf < 4; sf++) {
        for (unsigned n = 0; n < 6; n++) {
            dmrTx_voiceBurst(b, 1, n, &call, speech);
            dmrMod_period(&mod, b, period);
            samples.insert(samples.end(), period,
                           period + DMR_MOD_PERIOD_SAMPLES);
        }
    }
    for (size_t i = 0; i < samples.size(); i++) {
        double v = samples[i] + 1500.0 * sin(2 * M_PI * 60.0 * i / 48000.0);
        samples[i] = (int16_t)std::max(-32768.0, std::min(32767.0, v));
    }

    /* The speech bits of each voice burst received, against those sent */
    struct Count {
        uint8_t speech[216];
        unsigned bursts = 0, errors = 0;
    } count;
    memcpy(count.speech, speech, sizeof(speech));
    struct dmrLink link;
    dmrLink_init(
        &link,
        [](void *u, const dmrEvent *ev) {
            if (ev->type != DMR_EV_VOICE)
                return;
            Count *c = static_cast<Count *>(u);
            c->bursts++;
            for (int i = 0; i < 108; i++) {
                c->errors += ev->u.voice.bits[i] != c->speech[i];
                c->errors += ev->u.voice.bits[156 + i] != c->speech[108 + i];
            }
        },
        &count);
    for (size_t i = 0; i < samples.size(); i += 1440)
        dmrLink_process(&link, &samples[i],
                        (unsigned)std::min<size_t>(1440, samples.size() - i));

    REQUIRE(count.bursts >= 18);
    REQUIRE(count.errors * 100 <= count.bursts * 216 * 3); /* Under 3% */
}

TEST_CASE("DMR demodulator follows a DC that jumps from burst to burst",
          "[dmr][demod]")
{
    /* A mobile keys its carrier for its own bursts only: each one starts
     * after a gap, and the C62's discriminator gives it its own DC, up to
     * half the outer level from the last sync's (seen on air) */
    struct dmrTxCall call = { true, 37270, 37271 };
    struct dmrMod mod;
    dmrMod_init(&mod, 6000.0f);
    std::vector<int16_t> samples;
    std::vector<std::vector<uint8_t>> sent;
    int16_t period[DMR_MOD_PERIOD_SAMPLES];
    uint8_t b[DMR_BURST_BITS], speech[216];
    std::mt19937 rng(11);
    std::uniform_real_distribution<float> dc(-2700.0f, 2700.0f);
    std::uniform_int_distribution<int> byte(0, 255);
    auto add = [&](float offset) {
        dmrMod_period(&mod, b, period);
        for (int16_t v : period)
            samples.push_back((int16_t)std::max(
                -32768.0f, std::min(32767.0f, (float)v + offset)));
    };
    for (int i = 0; i < 3; i++) {
        dmrTx_lcBurst(b, 1, DMR_DT_VOICE_LC_HEADER, &call);
        add(0);
    }
    for (int sf = 0; sf < 4; sf++) {
        for (unsigned n = 0; n < 6; n++) {
            for (auto &x : speech)
                x = (uint8_t)(byte(rng) & 1);
            dmrTx_voiceBurst(b, 1, n, &call, speech);
            sent.emplace_back(b, b + DMR_BURST_BITS);
            add(n == 0 ? 0 : dc(rng));
        }
    }

    struct Seen {
        std::vector<std::vector<uint8_t>> voice;
    } seen;
    struct dmrLink link;
    dmrLink_init(
        &link,
        [](void *u, const dmrEvent *ev) {
            if (ev->type == DMR_EV_VOICE)
                static_cast<Seen *>(u)->voice.emplace_back(
                    ev->u.voice.bits, ev->u.voice.bits + DMR_BURST_BITS);
        },
        &seen);
    for (size_t i = 0; i < samples.size(); i += 1440)
        dmrLink_process(&link, &samples[i],
                        (unsigned)std::min<size_t>(1440, samples.size() - i));

    REQUIRE(seen.voice.size() == sent.size());
    unsigned wrong = 0;
    for (size_t i = 0; i < sent.size(); i++)
        for (int k = 0; k < DMR_BURST_BITS; k++)
            wrong += (seen.voice[i][k] != sent[i][k]);
    REQUIRE(wrong < sent.size() * DMR_BURST_BITS / 100);
}

TEST_CASE("DMR simplex call rides over a sync lost to an error", "[dmr][demod]")
{
    /* One voice superframe's sync (its burst A) garbled: the lock and the
     * speech go on through it */
    struct dmrTxCall call = { true, 37270, 37271 };
    struct dmrMod mod;
    dmrMod_init(&mod, 6000.0f);
    std::vector<int16_t> samples;
    int16_t period[DMR_MOD_PERIOD_SAMPLES];
    uint8_t b[DMR_BURST_BITS], speech[216];
    dmrTx_silence(speech);
    for (int i = 0; i < 3; i++) {
        dmrTx_lcBurst(b, 1, DMR_DT_VOICE_LC_HEADER, &call);
        dmrMod_period(&mod, b, period);
        samples.insert(samples.end(), period, period + DMR_MOD_PERIOD_SAMPLES);
    }
    for (int sf = 0; sf < 5; sf++) {
        for (unsigned n = 0; n < 6; n++) {
            dmrTx_voiceBurst(b, 1, n, &call, speech);
            if (sf == 2 && n == 0)
                for (int i = 108; i < 156; i++)
                    b[i] = (uint8_t)(i & 1); /* No sync there */
            dmrMod_period(&mod, b, period);
            samples.insert(samples.end(), period,
                           period + DMR_MOD_PERIOD_SAMPLES);
        }
    }

    struct Seen {
        unsigned locks = 0, unlocks = 0, voice = 0;
    } seen;
    struct dmrLink link;
    dmrLink_init(
        &link,
        [](void *u, const dmrEvent *ev) {
            Seen *s = static_cast<Seen *>(u);
            if (ev->type == DMR_EV_LOCK)
                (ev->u.lock.locked ? s->locks : s->unlocks)++;
            if (ev->type == DMR_EV_VOICE)
                s->voice++;
        },
        &seen);
    for (size_t i = 0; i < samples.size(); i += 1440)
        dmrLink_process(&link, &samples[i],
                        (unsigned)std::min<size_t>(1440, samples.size() - i));

    REQUIRE(seen.locks == 1);
    REQUIRE(seen.unlocks == 0);
    REQUIRE(seen.voice >= 28); /* 30 bursts, the garbled one may be lost */
}

TEST_CASE("DMR speech packed into a voice burst comes back out", "[dmr][voice]")
{
    static const int used[4] = { 24, 23, 11, 14 };
    std::mt19937 rng(62);
    struct dmrTxCall call = { true, 37270, 37271 };

    for (int trial = 0; trial < 20; trial++) {
        dmrAmbeFrame in[DMR_VOICE_FRAMES] = {};
        for (int f = 0; f < DMR_VOICE_FRAMES; f++)
            for (int w = 0; w < 4; w++)
                for (int x = 0; x < used[w]; x++)
                    in[f][w][x] = (char)(rng() & 1);

        uint8_t speech[216], burst[DMR_BURST_BITS];
        dmrVoice_pack(in, speech);
        dmrTx_voiceBurst(burst, 1, trial % 6, &call, speech);

        dmrAmbeFrame out[DMR_VOICE_FRAMES];
        dmrVoice_frames(burst, out);
        REQUIRE(memcmp(in, out, sizeof(in)) == 0);
    }
}

TEST_CASE("DMR transmitter: a call the receiver decodes", "[dmr][tx]")
{
    /* A call as the C62 sends it: modulated, then received as an ideal
     * discriminator would output it */
    struct dmrTxCall call = { true, 37270, 37271 };
    struct dmrMod mod;
    dmrMod_init(&mod, 6000.0f);

    std::vector<std::vector<uint8_t>> bursts;
    uint8_t b[DMR_BURST_BITS], speech[216];
    dmrTx_silence(speech);
    for (int i = 0; i < 3; i++) {
        dmrTx_lcBurst(b, 1, DMR_DT_VOICE_LC_HEADER, &call);
        bursts.emplace_back(b, b + DMR_BURST_BITS);
    }
    for (int f = 0; f < 3; f++) {
        for (unsigned n = 0; n < 6; n++) {
            dmrTx_voiceBurst(b, 1, n, &call, speech);
            bursts.emplace_back(b, b + DMR_BURST_BITS);
        }
    }
    for (int i = 0; i < 2; i++) {
        dmrTx_lcBurst(b, 1, DMR_DT_TERMINATOR_LC, &call);
        bursts.emplace_back(b, b + DMR_BURST_BITS);
    }

    std::vector<int16_t> samples;
    int16_t period[DMR_MOD_PERIOD_SAMPLES];
    for (const auto &burst : bursts) {
        dmrMod_period(&mod, burst.data(), period);
        samples.insert(samples.end(), period, period + DMR_MOD_PERIOD_SAMPLES);
    }
    /* Then a few periods of filler only, as after the carrier drops */
    std::vector<uint8_t> none(DMR_BURST_BITS, 0);
    for (int i = 0; i < 4; i++) {
        dmrMod_period(&mod, none.data(), period);
        samples.insert(samples.end(), period, period + DMR_MOD_PERIOD_SAMPLES);
    }

    Rx rx;
    rx.run(samples);

    dmrCall e = rx.ended();
    REQUIRE(e.ids);
    REQUIRE(e.group);
    REQUIRE(e.dst == 37270);
    REQUIRE(e.src == 37271);
    REQUIRE(e.colourCode == 1);
    REQUIRE_FALSE(e.encrypted);
    REQUIRE_FALSE(e.lateEntry);

    int voice = 0;
    for (const auto &ev : rx.events)
        if (ev.type == DMR_EV_VOICE) {
            voice++;
            REQUIRE_FALSE(ev.u.voice.encrypted);
        }
    REQUIRE(voice == 18);
}

TEST_CASE("DMR Enhanced Privacy: RC4, the MI and the key", "[dmr][crypt]")
{
    /* RC4 test vector: key "Key", "Plaintext" -> BBF316E8D940AF0AD3 */
    static const uint8_t want[9] = { 0xbb, 0xf3, 0x16, 0xe8, 0xd9,
                                     0x40, 0xaf, 0x0a, 0xd3 };
    uint8_t ks[9];
    dmrCrypt_rc4((const uint8_t *)"Key", 3, 0, ks, 9);
    for (int i = 0; i < 9; i++)
        REQUIRE((uint8_t)(ks[i] ^ "Plaintext"[i]) == want[i]);

    /* A frame encrypted twice is back as it was, and only once changed */
    uint8_t key[5];
    REQUIRE(dmrCrypt_parseKey("12345678", key));
    static const uint8_t k[5] = { 0x00, 0x12, 0x34, 0x56, 0x78 };
    REQUIRE(memcmp(key, k, 5) == 0);
    REQUIRE_FALSE(dmrCrypt_parseKey("12345678901", key));
    REQUIRE_FALSE(dmrCrypt_parseKey("", key));
    REQUIRE_FALSE(dmrCrypt_parseKey("12g4", key));

    char a[49], b[49];
    for (int i = 0; i < 49; i++)
        a[i] = b[i] = (char)((i * 5) & 1);
    dmrCrypt_frame(k, 0x1234abcd, 7, b);
    REQUIRE(memcmp(a, b, 49) != 0);
    dmrCrypt_frame(k, 0x1234abcd, 7, b);
    REQUIRE(memcmp(a, b, 49) == 0);

    /* The MI LFSR, x^32 + x^4 + x^2 + 1 stepped 32 times */
    uint32_t mi = 1;
    for (int i = 0; i < 32; i++)
        mi = (mi << 1) | (((mi >> 31) ^ (mi >> 3) ^ (mi >> 1)) & 1);
    REQUIRE(dmrCrypt_nextMi(1) == mi);
}

TEST_CASE("DMR Enhanced Privacy: the receiver follows the MI",
          "[dmr][tx][crypt]")
{
    /* A call as the C62 sends it encrypted: two LC headers, the PI header,
     * three superframes, the terminators */
    const uint32_t mi0 = 0x1234abcd;
    struct dmrTxCall call = { true, 37270, 37271, true };
    struct dmrMod mod;
    dmrMod_init(&mod, 6000.0f);

    std::vector<std::vector<uint8_t>> bursts;
    uint8_t b[DMR_BURST_BITS], speech[216];
    dmrTx_silence(speech);
    for (int i = 0; i < 2; i++) {
        dmrTx_lcBurst(b, 1, DMR_DT_VOICE_LC_HEADER, &call);
        bursts.emplace_back(b, b + DMR_BURST_BITS);
    }
    dmrTx_piBurst(b, 1, DMR_CRYPT_ALG_RC4, 1, mi0, 37270);
    bursts.emplace_back(b, b + DMR_BURST_BITS);
    for (int sf = 0; sf < 3; sf++) {
        for (unsigned n = 0; n < 6; n++) {
            dmrTx_voiceBurst(b, 1, n, &call, speech);
            bursts.emplace_back(b, b + DMR_BURST_BITS);
        }
    }
    for (int i = 0; i < 2; i++) {
        dmrTx_lcBurst(b, 1, DMR_DT_TERMINATOR_LC, &call);
        bursts.emplace_back(b, b + DMR_BURST_BITS);
    }

    std::vector<int16_t> samples;
    int16_t period[DMR_MOD_PERIOD_SAMPLES];
    for (const auto &burst : bursts) {
        dmrMod_period(&mod, burst.data(), period);
        samples.insert(samples.end(), period, period + DMR_MOD_PERIOD_SAMPLES);
    }
    std::vector<uint8_t> none(DMR_BURST_BITS, 0);
    for (int i = 0; i < 4; i++) {
        dmrMod_period(&mod, none.data(), period);
        samples.insert(samples.end(), period, period + DMR_MOD_PERIOD_SAMPLES);
    }

    Rx rx;
    rx.run(samples);

    dmrCall e = rx.ended();
    REQUIRE(e.encrypted);
    REQUIRE((e.options & DMR_OPT_PRIVACY) != 0);
    REQUIRE(e.dst == 37270);

    /* Each voice burst with its place and the superframe's MI */
    int voice = 0;
    uint32_t mi = mi0;
    for (const auto &ev : rx.events) {
        if (ev.type != DMR_EV_VOICE)
            continue;
        REQUIRE(ev.u.voice.miKnown);
        REQUIRE(ev.u.voice.alg == DMR_CRYPT_ALG_RC4);
        REQUIRE(ev.u.voice.keyId == 1);
        REQUIRE(ev.u.voice.pos == voice % 6);
        REQUIRE(ev.u.voice.mi == mi);
        voice++;
        if (voice % 6 == 0)
            mi = dmrCrypt_nextMi(mi);
    }
    REQUIRE(voice == 18);
}
