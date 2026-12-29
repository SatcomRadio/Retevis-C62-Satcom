/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstring>
#include <random>
#include <vector>
#include <utility>
#include <initializer_list>
#include "protocols/NXDN/NxdnCoding.h"
#include "protocols/NXDN/NxdnLink.h"
#include "protocols/NXDN/NxdnStatus.h"
#include "protocols/NXDN/NxdnTrunk.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace
{

/* LICHs of a conventional call, direction inbound (a mobile) */
const uint8_t LICH_HEADER = (NXDN_RFCT_RDCH << 6) | (NXDN_FCT_SACCH_NS << 4)
                          | (NXDN_STEAL_FACCH << 2);
const uint8_t LICH_VOICE = (NXDN_RFCT_RDCH << 6) | (NXDN_FCT_SACCH_SS << 4)
                         | (NXDN_STEAL_NONE << 2);

struct Call {
    uint16_t src, dst;
    bool group;
    uint8_t ran;
    uint8_t cipher;
};

void vcallMessage(const Call &c, uint8_t msg[10])
{
    memset(msg, 0, 10);
    msg[0] = NXDN_MSG_VCALL;
    msg[1] = 0;
    msg[2] = c.group ? 0x20 : 0x80;
    msg[3] = (uint8_t)(c.src >> 8);
    msg[4] = (uint8_t)c.src;
    msg[5] = (uint8_t)(c.dst >> 8);
    msg[6] = (uint8_t)c.dst;
    msg[7] = (uint8_t)(c.cipher << 6);
}

void sacchOf(uint8_t structure, uint8_t ran, const uint8_t *msg, unsigned part,
             uint8_t out[4])
{
    memset(out, 0, 4);
    out[0] = (uint8_t)((structure << 6) | (ran & 0x3F));
    for (unsigned i = 0; i < 18; i++) {
        unsigned o = 18 * part + i;
        unsigned b = msg ? (msg[o / 8] >> (7 - o % 8)) & 1 : 0;
        unsigned p = 8 + i;
        if (b)
            out[p / 8] |= (uint8_t)(0x80 >> (p % 8));
    }
}

std::vector<uint8_t> frame(uint8_t lich, const uint8_t sacch[4],
                           const uint8_t *facch, const uint8_t *vch)
{
    std::vector<uint8_t> f(384, 0);
    nxdn_putFsw(f.data());
    nxdn_putLich(f.data(), lich);
    nxdn_putSacch(f.data(), sacch);
    if (facch != nullptr) {
        nxdn_putFacch1(f.data(), NXDN_PAYLOAD_AT, facch);
        nxdn_putFacch1(f.data(), NXDN_PAYLOAD_AT + NXDN_FACCH1_BITS, facch);
    }
    if (vch != nullptr)
        memcpy(&f[NXDN_PAYLOAD_AT], vch, 4 * NXDN_VCH_BITS);
    nxdn_scramble(f.data());
    return f;
}

/* A call: headers, superframes of voice, then the end */
std::vector<uint8_t> callBits(const Call &c, int superframes,
                              std::vector<uint8_t> *voiceSent,
                              bool header = true, unsigned seed = 1)
{
    std::mt19937 rng(seed);
    std::vector<uint8_t> bits;
    uint8_t msg[10], sacch[4];
    vcallMessage(c, msg);

    if (header) {
        sacchOf(NXDN_SR_SINGLE, c.ran, nullptr, 0, sacch);
        for (int i = 0; i < 2; i++) {
            auto f = frame(LICH_HEADER, sacch, msg, nullptr);
            bits.insert(bits.end(), f.begin(), f.end());
        }
    }
    for (int s = 0; s < superframes; s++) {
        for (unsigned part = 0; part < 4; part++) {
            static const uint8_t sr[4] = { NXDN_SR_1_4, NXDN_SR_2_4,
                                           NXDN_SR_3_4, NXDN_SR_4_4 };
            sacchOf(sr[part], c.ran, msg, part, sacch);
            uint8_t vch[4 * NXDN_VCH_BITS];
            for (auto &b : vch)
                b = (uint8_t)(rng() & 1);
            if (voiceSent)
                voiceSent->insert(voiceSent->end(), vch, vch + sizeof(vch));
            auto f = frame(LICH_VOICE, sacch, nullptr, vch);
            bits.insert(bits.end(), f.begin(), f.end());
        }
    }
    uint8_t rel[10] = { NXDN_MSG_TX_REL };
    rel[3] = (uint8_t)(c.src >> 8);
    rel[4] = (uint8_t)c.src;
    sacchOf(NXDN_SR_SINGLE, c.ran, nullptr, 0, sacch);
    auto f = frame(LICH_HEADER, sacch, rel, nullptr);
    bits.insert(bits.end(), f.begin(), f.end());
    return bits;
}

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
 * A transmitter's pulse (NXDN TS 1-A 3.4): the root raised cosine times
 * the sinc of a held symbol, i.e. the root raised cosine averaged over one
 * symbol. Tabled every 1/480 symbol over +-5.5 symbols, interpolated
 */
double txPulse(double t)
{
    static const int res = 480, half = 11 * res / 2;
    static std::vector<double> table;
    if (table.empty()) {
        table.resize(2 * half + 1);
        for (int i = 0; i <= 2 * half; i++) {
            double u = (double)(i - half) / res, s = 0;
            for (int k = 0; k < 64; k++)
                s += rrcPulse(u - 0.5 + (k + 0.5) / 64);
            table[i] = s / 64;
        }
    }
    double x = t * res + half;
    if (x < 0 || x >= 2 * half)
        return 0;
    int i = (int)x;
    double f = x - i;
    return table[i] * (1 - f) + table[i + 1] * f;
}

/* Discriminator output at 48 kHz: lead samples first, 2400 symbols/s off
 * by ppm, outer symbols at +-outer */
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
    double rate = 2400.0 * (1.0 + ppm * 1e-6) / 48000.0;
    size_t total = (size_t)lead + (size_t)((double)sym.size() / rate) + 4800;
    std::vector<int16_t> out(total);
    for (size_t n = 0; n < total; n++) {
        double v = 0;
        if ((long)n >= lead) {
            double t = (double)(n - lead) * rate;
            long k0 = (long)std::floor(t);
            for (long k = k0 - 5; k <= k0 + 5; k++) {
                if (k < 0 || k >= (long)sym.size())
                    continue;
                v += sym[k] * txPulse(t - (double)k);
            }
        }
        v = v * outer / 3.0 * (invert ? -1 : 1) + dc + noise * gauss(rng);
        out[n] = (int16_t)std::max(-32768.0, std::min(32767.0, v));
    }
    return out;
}

struct Rx {
    struct nxdnLink link;
    std::vector<nxdnEvent> events;
    std::vector<uint8_t> voice;
    std::vector<std::vector<uint8_t>> control; /* CAC messages, copied */

    Rx()
    {
        nxdnLink_init(
            &link,
            [](void *u, const nxdnEvent *ev) {
                Rx *rx = static_cast<Rx *>(u);
                rx->events.push_back(*ev);
                if (ev->type == NXDN_EV_CONTROL)
                    rx->control.emplace_back(ev->u.control.msg,
                                             ev->u.control.msg + 19);
                if (ev->type == NXDN_EV_VOICE)
                    rx->voice.insert(rx->voice.end(), ev->u.voice.bits,
                                     ev->u.voice.bits
                                         + ev->u.voice.frames * NXDN_VCH_BITS);
            },
            this);
    }

    void run(const std::vector<int16_t> &s)
    {
        for (size_t i = 0; i < s.size(); i += 1440)
            nxdnLink_process(&link, &s[i],
                             (unsigned)std::min<size_t>(1440, s.size() - i));
    }

    int count(enum nxdnCallWhat what) const
    {
        int n = 0;
        for (const auto &e : events)
            if (e.type == NXDN_EV_CALL && e.u.call.what == what)
                n++;
        return n;
    }

    nxdnCall last(enum nxdnCallWhat what) const
    {
        nxdnCall c = {};
        for (const auto &e : events)
            if (e.type == NXDN_EV_CALL && e.u.call.what == what)
                c = e.u.call.call;
        return c;
    }
};

/* Bit errors between what was sent and what came out, over the shorter */
size_t bitErrors(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b)
{
    size_t n = std::min(a.size(), b.size()), e = 0;
    for (size_t i = 0; i < n; i++)
        e += (a[i] != b[i]);
    return e;
}

} // namespace

TEST_CASE("NXDN SACCH and FACCH1 coding", "[nxdn][coding]")
{
    std::mt19937 rng(11);
    for (int trial = 0; trial < 50; trial++) {
        uint8_t sacch[4] = { (uint8_t)rng(), (uint8_t)rng(), (uint8_t)rng(),
                             (uint8_t)(rng() & 0xC0) };
        uint8_t msg[10];
        for (auto &b : msg)
            b = (uint8_t)rng();
        std::vector<uint8_t> f(384, 0);
        nxdn_putSacch(f.data(), sacch);
        nxdn_putFacch1(f.data(), NXDN_PAYLOAD_AT, msg);
        nxdn_putFacch1(f.data(), NXDN_PAYLOAD_AT + NXDN_FACCH1_BITS, msg);

        /* An error in each is always corrected (the punctured codes do
         * most of 3, measured below) */
        f[NXDN_SACCH_AT + rng() % NXDN_SACCH_BITS] ^= 1;
        f[NXDN_PAYLOAD_AT + rng() % NXDN_FACCH1_BITS] ^= 1;
        uint8_t s2[4], m2[10];
        REQUIRE(nxdn_sacch(f.data(), nullptr, s2));
        REQUIRE(memcmp(sacch, s2, 4) == 0);
        REQUIRE(nxdn_facch1(f.data(), nullptr, NXDN_PAYLOAD_AT, m2));
        REQUIRE(memcmp(msg, m2, 10) == 0);

        /* A corrupt field fails its CRC */
        for (int i = 0; i < NXDN_SACCH_BITS; i += 2)
            f[NXDN_SACCH_AT + i] ^= 1;
        REQUIRE_FALSE(nxdn_sacch(f.data(), nullptr, s2));
    }

    /* The LICH parity, and the scrambler undone by itself */
    for (unsigned lich = 0; lich < 256; lich += 2) {
        std::vector<uint8_t> f(384, 0);
        nxdn_putLich(f.data(), (uint8_t)lich);
        uint8_t got = nxdn_lich(f.data());
        REQUIRE((got & 0xFE) == lich);
        REQUIRE(nxdn_lichValid(got));
        REQUIRE_FALSE(nxdn_lichValid(got ^ 1));
    }
    std::vector<uint8_t> f(384), g;
    for (auto &b : f)
        b = (uint8_t)(rng() & 1);
    g = f;
    nxdn_scramble(g.data());
    REQUIRE(g != f);
    REQUIRE(memcmp(f.data(), g.data(), 20) == 0); /* Not the FSW */
    nxdn_scramble(g.data());
    REQUIRE(g == f);
}

TEST_CASE("NXDN codes correct most of three errors", "[nxdn][coding]")
{
    std::mt19937 rng(21);
    int sacchOk = 0, facchOk = 0;
    const int trials = 400;
    for (int t = 0; t < trials; t++) {
        uint8_t sacch[4] = { (uint8_t)rng(), (uint8_t)rng(), (uint8_t)rng(),
                             (uint8_t)(rng() & 0xC0) };
        uint8_t msg[10];
        for (auto &b : msg)
            b = (uint8_t)rng();
        std::vector<uint8_t> f(384, 0);
        nxdn_putSacch(f.data(), sacch);
        nxdn_putFacch1(f.data(), NXDN_PAYLOAD_AT, msg);
        std::vector<unsigned> s(NXDN_SACCH_BITS), p(NXDN_FACCH1_BITS);
        for (unsigned i = 0; i < s.size(); i++)
            s[i] = i;
        for (unsigned i = 0; i < p.size(); i++)
            p[i] = i;
        std::shuffle(s.begin(), s.end(), rng);
        std::shuffle(p.begin(), p.end(), rng);
        for (int e = 0; e < 3; e++) {
            f[NXDN_SACCH_AT + s[e]] ^= 1;
            f[NXDN_PAYLOAD_AT + p[e]] ^= 1;
        }
        uint8_t s2[4], m2[10];
        sacchOk += nxdn_sacch(f.data(), nullptr, s2)
                && memcmp(s2, sacch, 4) == 0;
        facchOk += nxdn_facch1(f.data(), nullptr, NXDN_PAYLOAD_AT, m2)
                && memcmp(m2, msg, 10) == 0;
    }
    REQUIRE(sacchOk >= trials * 93 / 100);
    REQUIRE(facchOk >= trials * 93 / 100);
}

TEST_CASE("NXDN soft decisions correct what hard ones do not", "[nxdn][coding]")
{
    /* Five errors in a SACCH, each on a weak bit: too many for hard
     * decisions, not when the decoder knows which bits are weak */
    std::mt19937 rng(4);
    int softOk = 0, hardOk = 0;
    for (int trial = 0; trial < 100; trial++) {
        uint8_t sacch[4] = { (uint8_t)rng(), (uint8_t)rng(), (uint8_t)rng(),
                             (uint8_t)(rng() & 0xC0) };
        std::vector<uint8_t> f(384, 0), soft(384, 220);
        nxdn_putSacch(f.data(), sacch);
        for (int e = 0; e < 5; e++) {
            unsigned p = NXDN_SACCH_AT + rng() % NXDN_SACCH_BITS;
            f[p] ^= 1;
            soft[p] = 20;
        }
        uint8_t out[4];
        softOk += nxdn_sacch(f.data(), soft.data(), out)
               && memcmp(out, sacch, 4) == 0;
        hardOk += nxdn_sacch(f.data(), nullptr, out)
               && memcmp(out, sacch, 4) == 0;
    }
    REQUIRE(softOk > hardOk);
    REQUIRE(softOk >= 90);
}

TEST_CASE("NXDN VCALL", "[nxdn][link]")
{
    Call c = { 1234, 4321, true, 0, NXDN_CIPHER_NONE };
    uint8_t msg[10];
    vcallMessage(c, msg);
    nxdnCall got = {};
    REQUIRE(nxdnLink_parseVcall(msg, &got));
    REQUIRE(got.ids);
    REQUIRE(got.src == 1234);
    REQUIRE(got.dst == 4321);
    REQUIRE(got.group);
    REQUIRE(got.cipher == NXDN_CIPHER_NONE);

    c.group = false;
    c.cipher = NXDN_CIPHER_AES;
    vcallMessage(c, msg);
    REQUIRE(nxdnLink_parseVcall(msg, &got));
    REQUIRE_FALSE(got.group);
    REQUIRE(got.cipher == NXDN_CIPHER_AES);

    msg[0] = NXDN_MSG_TX_REL;
    REQUIRE_FALSE(nxdnLink_parseVcall(msg, &got));
}

TEST_CASE("NXDN48 call received from the discriminator", "[nxdn][link]")
{
    Call c = { 2001, 100, true, 0, NXDN_CIPHER_NONE };

    struct Case {
        double ppm, outer, dc, noise;
        bool invert;
    } cases[] = {
        { 0, 3000, 0, 0, false },
        { 60, 3000, 400, 150, false },
        { -60, 2000, -300, 150, true },
        { 0, 3000, 0, 450, false },
    };

    for (const auto &k : cases) {
        std::vector<uint8_t> sent;
        Rx rx;
        rx.run(modulate(callBits(c, 4, &sent), 7777, k.ppm, k.outer, k.dc,
                        k.noise, k.invert));

        INFO("ppm " << k.ppm << " noise " << k.noise << " invert " << k.invert);
        REQUIRE(rx.count(NXDN_CALL_START) == 1);
        REQUIRE(rx.count(NXDN_CALL_END) == 1);
        nxdnCall s = rx.last(NXDN_CALL_START);
        REQUIRE(s.ids);
        REQUIRE_FALSE(s.lateEntry);
        REQUIRE(s.src == 2001);
        REQUIRE(s.dst == 100);
        REQUIRE(s.group);
        REQUIRE(s.ranKnown);
        REQUIRE(s.ran == 0);
        REQUIRE(rx.link.demod.inverted == k.invert);

        /* All 16 frames of speech, as sent */
        REQUIRE(rx.voice.size() == sent.size());
        REQUIRE(bitErrors(rx.voice, sent) <= sent.size() / 200);
    }
}

TEST_CASE("NXDN call joined late is named from the SACCH", "[nxdn][link]")
{
    Call c = { 77, 17, true, 17, NXDN_CIPHER_NONE };
    Rx rx;
    rx.run(
        modulate(callBits(c, 3, nullptr, false), 5000, 0, 3000, 0, 100, false));

    REQUIRE(rx.count(NXDN_CALL_START) == 1);
    REQUIRE(rx.count(NXDN_CALL_UPDATE) >= 1);
    nxdnCall u = rx.last(NXDN_CALL_UPDATE);
    REQUIRE(u.ids);
    REQUIRE(u.lateEntry);
    REQUIRE(u.src == 77);
    REQUIRE(u.dst == 17);
    REQUIRE(u.ran == 17);
    REQUIRE(rx.count(NXDN_CALL_END) == 1);
}

TEST_CASE("NXDN encrypted call is named, its voice marked", "[nxdn][link]")
{
    Call c = { 5, 6, true, 0, NXDN_CIPHER_DES };
    Rx rx;
    rx.run(modulate(callBits(c, 2, nullptr), 3000, 0, 3000, 0, 100, false));

    REQUIRE(rx.last(NXDN_CALL_START).cipher == NXDN_CIPHER_DES);
    int voice = 0;
    for (const auto &e : rx.events)
        if (e.type == NXDN_EV_VOICE) {
            voice++;
            REQUIRE(e.u.voice.encrypted);
        }
    REQUIRE(voice == 8);
}

TEST_CASE("NXDN receiver does not lock onto noise or FM", "[nxdn][link]")
{
    /* Noise, then a 1 kHz tone with deviation like speech */
    std::mt19937 rng(8);
    std::normal_distribution<double> gauss(0.0, 3000.0);
    std::vector<int16_t> s(48000 * 4);
    for (size_t i = 0; i < s.size(); i++) {
        double v = (i < s.size() / 2) ?
                       gauss(rng) :
                       4000.0 * std::sin(2 * M_PI * 1000.0 * i / 48000.0);
        s[i] = (int16_t)std::max(-32768.0, std::min(32767.0, v));
    }
    Rx rx;
    rx.run(s);
    REQUIRE(rx.count(NXDN_CALL_START) == 0);
    for (const auto &e : rx.events)
        REQUIRE(e.type != NXDN_EV_VOICE);
}

TEST_CASE("NXDN call stopped on the keypad is hidden and silent until it ends",
          "[nxdn][status]")
{
    nxdnStatus_reset(160000000);

    nxdnEvent call;
    memset(&call, 0, sizeof(call));
    call.type = NXDN_EV_CALL;
    call.u.call.what = NXDN_CALL_START;
    call.u.call.call.ids = true;
    call.u.call.call.group = true;
    call.u.call.call.dst = 100;
    call.u.call.call.src = 2001;
    REQUIRE(nxdnStatus_onEvent(&call, 1000));

    nxdnEvent voice;
    memset(&voice, 0, sizeof(voice));
    voice.type = NXDN_EV_VOICE;
    REQUIRE(nxdnStatus_onEvent(&voice, 1100));

    REQUIRE(nxdnStatus_stopCall(1200));
    nxdnStatus st;
    nxdn_getStatus(&st);
    REQUIRE(nxdn_shownCall(&st, 1300) == nullptr);
    REQUIRE(st.nRecent >= 1);

    REQUIRE_FALSE(nxdnStatus_onEvent(&voice, 1400));
    call.u.call.what = NXDN_CALL_END;
    REQUIRE_FALSE(nxdnStatus_onEvent(&call, 1500));

    call.u.call.what = NXDN_CALL_START;
    REQUIRE(nxdnStatus_onEvent(&call, 2000));
    REQUIRE(nxdnStatus_onEvent(&voice, 2100));
    nxdn_getStatus(&st);
    REQUIRE(nxdn_shownCall(&st, 2100) != nullptr);
}

namespace
{

void putField(uint8_t *msg, unsigned at, unsigned n, uint32_t v)
{
    for (unsigned i = 0; i < n; i++) {
        unsigned b = (v >> (n - 1 - i)) & 1, o = at + i;
        if (b)
            msg[o / 8] |= (uint8_t)(0x80 >> (o % 8));
        else
            msg[o / 8] &= (uint8_t) ~(0x80 >> (o % 8));
    }
}

/* A message in a CAC's 155 bits: structure and RAN, then the message */
void cacOf(uint8_t ran, const uint8_t *msg, uint8_t cac[NXDN_CAC_BYTES])
{
    memset(cac, 0, NXDN_CAC_BYTES);
    cac[0] = (uint8_t)(ran & 0x3F);
    for (unsigned i = 0; i < 147; i++)
        putField(cac, 8 + i, 1, (msg[i / 8] >> (7 - i % 8)) & 1);
}

void assignment(uint8_t type, uint16_t src, uint16_t dst, uint16_t channel,
                uint8_t msg[19], bool emergency = false, uint8_t callType = 1)
{
    memset(msg, 0, 19);
    msg[0] = type;
    putField(msg, 8, 8, emergency ? 0x80 : 0);
    putField(msg, 16, 3, callType);
    putField(msg, 24, 16, src);
    putField(msg, 40, 16, dst);
    putField(msg, 62, 10, channel);
}

void cchInfo(uint32_t location, uint16_t ch1, bool current, uint16_t ch2,
             uint8_t msg[19])
{
    memset(msg, 0, 19);
    msg[0] = NXDN_MSG_CCH_INFO;
    putField(msg, 8, 24, location);
    putField(msg, 32, 6, current ? 0x20 : 0);
    putField(msg, 38, 10, ch1);
    putField(msg, 54, 10, ch2);
}

void siteInfo(uint32_t location, uint16_t cc1, uint16_t cc2, uint8_t msg[19],
              uint32_t ca = 0)
{
    memset(msg, 0, 19);
    msg[0] = NXDN_MSG_SITE_INFO;
    putField(msg, 8, 24, location);
    putField(msg, 88, 24, ca);
    putField(msg, 124, 10, cc1);
    putField(msg, 134, 10, cc2);
}

/* Control channel frames (outbound CAC), scrambled */
const uint8_t LICH_CAC = (NXDN_RFCT_RCCH << 6) | NXDN_LICH_OUTBOUND;

std::vector<uint8_t> ccFrame(uint8_t ran, const uint8_t msg[19])
{
    std::vector<uint8_t> f(384, 0);
    uint8_t cac[NXDN_CAC_BYTES];
    cacOf(ran, msg, cac);
    nxdn_putFsw(f.data());
    nxdn_putLich(f.data(), LICH_CAC);
    nxdn_putCac(f.data(), cac);
    nxdn_scramble(f.data());
    return f;
}

} // namespace

TEST_CASE("NXDN LICH parity, conventional and trunked", "[nxdn][coding]")
{
    /* The conventional codes as MMDVMHost tabulates them */
    REQUIRE(nxdn_lichValid(0x81));
    REQUIRE(nxdn_lichValid(0xB7));
    REQUIRE(nxdn_lichValid(0x90));
    REQUIRE_FALSE(nxdn_lichValid(0x91));
    /* Trunked: a traffic channel's header (RTCH), the control channel */
    REQUIRE(nxdn_lichValid(0x41));
    REQUIRE(nxdn_lichValid(0x02));
    REQUIRE_FALSE(nxdn_lichValid(0x03));
}

TEST_CASE("NXDN CAC coding", "[nxdn][coding][trunk]")
{
    std::mt19937 rng(11);
    int ok = 0, falsePass = 0;
    for (int t = 0; t < 200; t++) {
        uint8_t in[NXDN_CAC_BYTES];
        for (auto &b : in)
            b = (uint8_t)rng();
        in[19] &= 0xE0; /* 155 bits */
        std::vector<uint8_t> f(384, 0);
        nxdn_putCac(f.data(), in);

        uint8_t out[NXDN_CAC_BYTES];
        REQUIRE(nxdn_cac(f.data(), nullptr, out));
        REQUIRE(memcmp(in, out, NXDN_CAC_BYTES) == 0);

        /* A few errors: corrected */
        std::vector<unsigned> pos(NXDN_CAC_BITS);
        for (unsigned i = 0; i < pos.size(); i++)
            pos[i] = i;
        std::shuffle(pos.begin(), pos.end(), rng);
        for (int e = 0; e < 5; e++)
            f[NXDN_CAC_AT + pos[e]] ^= 1;
        ok += nxdn_cac(f.data(), nullptr, out)
           && memcmp(in, out, NXDN_CAC_BYTES) == 0;

        /* Noise: refused */
        for (unsigned i = 0; i < NXDN_CAC_BITS; i++)
            f[NXDN_CAC_AT + i] = (uint8_t)(rng() & 1);
        falsePass += nxdn_cac(f.data(), nullptr, out);
    }
    REQUIRE(ok >= 190);
    REQUIRE(falsePass == 0);
}

TEST_CASE("NXDN control channel messages are read", "[nxdn][trunk]")
{
    uint8_t msg[19];
    nxdnCcMsg m;

    assignment(NXDN_MSG_VCALL_ASSGN, 1234, 299, 0x2A5, msg, true);
    REQUIRE(nxdnTrunk_parse(msg, false, &m));
    REQUIRE(m.type == NXDN_MSG_VCALL_ASSGN);
    REQUIRE(m.src == 1234);
    REQUIRE(m.dst == 299);
    REQUIRE(m.channel == 0x2A5);
    REQUIRE(m.group);
    REQUIRE(m.emergency);

    assignment(NXDN_MSG_VCALL_ASSGN_DUP, 7, 8, 3, msg, false, 4);
    REQUIRE(nxdnTrunk_parse(msg, false, &m));
    REQUIRE_FALSE(m.group);
    REQUIRE_FALSE(m.emergency);

    cchInfo(0x0102CA, 16, true, 32, msg);
    REQUIRE(nxdnTrunk_parse(msg, false, &m));
    REQUIRE(m.location == 0x0102CA);
    REQUIRE(m.cc1 == 16);
    REQUIRE(m.cc1Current);
    REQUIRE(m.cc2 == 32);

    /* DFA: 400 MHz base, 3.125 kHz steps */
    siteInfo(0x0102CA, 5, 6, msg, (1u << 23) | (3u << 21) | (3u << 18));
    REQUIRE(nxdnTrunk_parse(msg, false, &m));
    REQUIRE(m.dfa);
    REQUIRE(m.dfaStep == 3);
    REQUIRE(m.dfaBase == 3);
    REQUIRE(m.cc1 == 5);
    REQUIRE(m.cc2 == 6);

    msg[0] = NXDN_MSG_IDLE;
    REQUIRE_FALSE(nxdnTrunk_parse(msg, false, &m));
}

TEST_CASE("NXDN control channel received from the discriminator",
          "[nxdn][trunk]")
{
    std::vector<uint8_t> bits;
    uint8_t msg[19];
    for (int i = 0; i < 6; i++) {
        if (i % 2 == 0)
            siteInfo(0xABCDEF, 100, 116, msg);
        else
            assignment(NXDN_MSG_VCALL_ASSGN, 500 + i, 299, 101, msg);
        auto f = ccFrame(1, msg);
        bits.insert(bits.end(), f.begin(), f.end());
    }
    Rx rx;
    rx.run(modulate(bits, 3333, 40, 3000, 200, 150, false));

    REQUIRE(rx.control.size() >= 5);
    int assignments = 0;
    for (const auto &c : rx.control) {
        nxdnCcMsg m;
        REQUIRE(nxdnTrunk_parse(c.data(), false, &m));
        if (m.type == NXDN_MSG_VCALL_ASSGN) {
            assignments++;
            REQUIRE(m.dst == 299);
            REQUIRE(m.channel == 101);
        } else {
            REQUIRE(m.location == 0xABCDEF);
        }
    }
    REQUIRE(assignments >= 2);
    REQUIRE(rx.link.ranKnown);
    REQUIRE(rx.link.ran == 1);
    REQUIRE(rx.count(NXDN_CALL_START) == 0);
}

namespace
{

/* OnQ CN Tower as in the list: control channels, then traffic channels */
const uint32_t ONQ[] = { 422200000, 422300000, 422637500, 422206250, 422212500,
                         422237500, 422312500, 422337500, 422400000, 422406250,
                         422412500, 422437500, 422500000, 422506250, 422512500,
                         422537500, 422600000, 422606250, 422612500,
                         /* A GO channel: too far to be a candidate */
                         160830000 };

void onq(nxdnTrunk &t)
{
    memset(&t, 0, sizeof(t));
    nxdnTrunk_init(&t, 422300000);
    for (uint32_t hz : ONQ)
        nxdnTrunk_addKnown(&t, hz);
}

nxdnTrunkAction assign(nxdnTrunk &t, uint16_t src, uint16_t dst,
                       uint16_t channel, long long now)
{
    uint8_t msg[19];
    nxdnCcMsg m;
    assignment(NXDN_MSG_VCALL_ASSGN, src, dst, channel, msg);
    nxdnTrunk_parse(msg, false, &m);
    return nxdnTrunk_control(&t, &m, 1, now);
}

/* Measured levels: the given frequencies at their level, the rest -118 */
nxdnTrunkAction measure(nxdnTrunk &t,
                        std::initializer_list<std::pair<uint32_t, int>> lv,
                        long long now)
{
    std::vector<int16_t> dbm(t.nCand, -118);
    for (unsigned i = 0; i < t.nCand; i++)
        for (auto &p : lv)
            if (t.cand[i] == p.first)
                dbm[i] = (int16_t)p.second;
    return nxdnTrunk_measured(&t, dbm.data(), now);
}

} // namespace

TEST_CASE("NXDN follower learns a traffic channel", "[nxdn][trunk]")
{
    nxdnTrunk t;
    onq(t);
    long long now = 1000;

    /* Not known: the list channels near the control channel measured */
    REQUIRE(assign(t, 475, 141, 40, now) == NXDN_TRUNK_MEASURE);
    REQUIRE(t.nCand == 18); /* Not the control channel on, not GO's */
    for (unsigned i = 0; i < t.nCand; i++) {
        REQUIRE(t.cand[i] != 422300000);
        REQUIRE(t.cand[i] != 160830000);
    }
    REQUIRE(measure(t, { { 422237500, -85 }, { 422231250, -90 } }, now)
            == NXDN_TRUNK_FOLLOW);
    REQUIRE(t.nCand == 1);
    REQUIRE(nxdnTrunk_target(&t) == 422237500);

    /* The call there, named, on the site's RAN: learnt */
    now += 200;
    nxdnTrunk_traffic(&t, true, false, true, true, now);
    REQUIRE(nxdnTrunk_named(&t, 141, true, now) == NXDN_TRUNK_STAY);
    REQUIRE_FALSE(t.hunting);
    REQUIRE(t.learnt);
    REQUIRE(nxdnTrunk_channelHz(&t, 40) == 422237500);

    /* Over: back. The next time straight there */
    while (t.away) {
        now += 100;
        nxdnTrunk_traffic(&t, true, false, true, false, now);
        nxdnTrunk_tick(&t, now);
    }
    REQUIRE(nxdnTrunk_target(&t) == 422300000);
    REQUIRE(assign(t, 476, 141, 40, now) == NXDN_TRUNK_FOLLOW);
    REQUIRE(nxdnTrunk_target(&t) == 422237500);

    /* A new start on the same channel keeps what was learnt; another
     * forgets it */
    nxdnTrunk_init(&t, 422300000);
    REQUIRE(nxdnTrunk_channelHz(&t, 40) == 422237500);
    nxdnTrunk_init(&t, 422200000);
    REQUIRE(nxdnTrunk_channelHz(&t, 40) == 0);
}

TEST_CASE("NXDN follower moves on from the wrong frequencies", "[nxdn][trunk]")
{
    nxdnTrunk t;
    onq(t);
    long long now = 0;

    REQUIRE(assign(t, 16319, 603, 66, now) == NXDN_TRUNK_MEASURE);
    REQUIRE(measure(t,
                    { { 422637500, -80 },   /* Another control channel */
                      { 422312500, -84 },   /* Another call */
                      { 422437500, -86 },   /* The call, another site */
                      { 422500000, -88 },   /* Nothing decodes */
                      { 422406250, -89 },   /* Locked, no voice */
                      { 422412500, -90 } }, /* The call */
                    now)
            == NXDN_TRUNK_FOLLOW);
    REQUIRE(t.nCand == 6);
    REQUIRE(nxdnTrunk_target(&t) == 422637500);

    now += 100;
    nxdnTrunk_traffic(&t, true, true, true, false, now);
    REQUIRE(nxdnTrunk_tick(&t, now) == NXDN_TRUNK_FOLLOW);
    REQUIRE(nxdnTrunk_target(&t) == 422312500);

    now += 300;
    nxdnTrunk_traffic(&t, true, false, true, true, now);
    REQUIRE(nxdnTrunk_named(&t, 100, true, now) == NXDN_TRUNK_FOLLOW);
    REQUIRE(nxdnTrunk_target(&t) == 422437500);

    now += 300;
    nxdnTrunk_traffic(&t, true, false, false, true, now);
    REQUIRE(nxdnTrunk_named(&t, 603, false, now) == NXDN_TRUNK_FOLLOW);
    REQUIRE(nxdnTrunk_target(&t) == 422500000);

    now += NXDN_TRUNK_TRY_LOCK_MS + 10;
    REQUIRE(nxdnTrunk_tick(&t, now) == NXDN_TRUNK_FOLLOW);
    REQUIRE(nxdnTrunk_target(&t) == 422406250);

    /* Locked, no voice: the call ended; back */
    now += 100;
    nxdnTrunk_traffic(&t, true, false, true, false, now);
    now += NXDN_TRUNK_TRY_VOICE_MS;
    REQUIRE(nxdnTrunk_tick(&t, now) == NXDN_TRUNK_RETURN);
    REQUIRE_FALSE(t.away);

    /* Again, the call on the last one */
    now += 100;
    REQUIRE(assign(t, 16319, 603, 66, now) == NXDN_TRUNK_MEASURE);
    measure(t, { { 422412500, -90 } }, now);
    REQUIRE(nxdnTrunk_target(&t) == 422412500);
    now += 300;
    nxdnTrunk_traffic(&t, true, false, true, true, now);
    REQUIRE(nxdnTrunk_named(&t, 603, true, now) == NXDN_TRUNK_STAY);
    REQUIRE(nxdnTrunk_channelHz(&t, 66) == 422412500);

    /* The other control channel is no candidate any more, nor the
     * learnt frequency for another number */
    nxdnTrunk_leave(&t, now);
    now += NXDN_TRUNK_SKIP_MS + 1000;
    REQUIRE(assign(t, 1, 2, 70, now) == NXDN_TRUNK_MEASURE);
    REQUIRE(t.nCand == 16);
    for (unsigned i = 0; i < t.nCand; i++) {
        REQUIRE(t.cand[i] != 422637500);
        REQUIRE(t.cand[i] != 422412500);
    }

    /* None strong enough: stays on the control channel */
    REQUIRE(measure(t, {}, now) == NXDN_TRUNK_STAY);
    REQUIRE_FALSE(t.away);
    REQUIRE_FALSE(t.hunting);
}

TEST_CASE("NXDN follower: voice on the site's RAN, not named, is taken",
          "[nxdn][trunk]")
{
    nxdnTrunk t;
    onq(t);
    long long now = 0;
    REQUIRE(assign(t, 9, 10, 50, now) == NXDN_TRUNK_MEASURE);
    measure(t, { { 422537500, -90 } }, now);
    for (int i = 0; i < 20; i++) {
        now += 100;
        nxdnTrunk_traffic(&t, true, false, true, true, now);
        REQUIRE(nxdnTrunk_tick(&t, now) == NXDN_TRUNK_STAY);
    }
    REQUIRE_FALSE(t.hunting);
    REQUIRE(t.away);
    REQUIRE(nxdnTrunk_channelHz(&t, 50) == 0); /* Not learnt */
}

TEST_CASE("NXDN follower forgets a channel learnt wrong; red skips",
          "[nxdn][trunk]")
{
    nxdnTrunk t;
    onq(t);
    long long now = 0;
    REQUIRE(assign(t, 9, 10, 50, now) == NXDN_TRUNK_MEASURE);
    measure(t, { { 422537500, -90 } }, now);
    nxdnTrunk_traffic(&t, true, false, true, true, now + 100);
    REQUIRE(nxdnTrunk_named(&t, 10, true, now + 200) == NXDN_TRUNK_STAY);
    REQUIRE(nxdnTrunk_channelHz(&t, 50) == 422537500);
    nxdnTrunk_leave(&t, now + 300);

    /* Followed there again: another call: forgotten */
    now += NXDN_TRUNK_SKIP_MS + 1000;
    REQUIRE(assign(t, 9, 11, 50, now) == NXDN_TRUNK_FOLLOW);
    REQUIRE(nxdnTrunk_named(&t, 12, true, now + 300) == NXDN_TRUNK_RETURN);
    REQUIRE(nxdnTrunk_channelHz(&t, 50) == 0);

    /* Learnt and heard there, then another call on the channel at once:
     * kept */
    nxdnTrunk_leave(&t, now);
    now += NXDN_TRUNK_SKIP_MS + 1000;
    REQUIRE(assign(t, 9, 30, 52, now) == NXDN_TRUNK_MEASURE);
    measure(t, { { 422412500, -90 } }, now);
    REQUIRE(nxdnTrunk_named(&t, 30, true, now + 200) == NXDN_TRUNK_STAY);
    REQUIRE(nxdnTrunk_named(&t, 31, true, now + 700) == NXDN_TRUNK_RETURN);
    REQUIRE(nxdnTrunk_channelHz(&t, 52) == 422412500);

    /* Red: that call's assignments ignored while they go on */
    REQUIRE(assign(t, 9, 11, 50, now) == NXDN_TRUNK_MEASURE);
    measure(t, { { 422537500, -90 } }, now);
    REQUIRE(nxdnTrunk_leave(&t, now) == NXDN_TRUNK_RETURN);
    for (int i = 0; i < 10; i++) {
        now += 1000;
        REQUIRE(assign(t, 9, 11, 50, now) == NXDN_TRUNK_STAY);
    }
    now += NXDN_TRUNK_SKIP_MS + 1000;
    REQUIRE(assign(t, 9, 11, 50, now) == NXDN_TRUNK_MEASURE);
}

TEST_CASE("NXDN follower: a miss waits, empty channels rank lower",
          "[nxdn][trunk]")
{
    nxdnTrunk t;
    onq(t);
    long long now = 0;

    /* 422.3125 (next to the control channel) reads strongest but is empty;
     * the call is on 422.5125, weaker */
    REQUIRE(assign(t, 9, 10, 57, now) == NXDN_TRUNK_MEASURE);
    measure(t, { { 422312500, -104 }, { 422512500, -107 } }, now);
    REQUIRE(nxdnTrunk_target(&t) == 422312500);
    now += NXDN_TRUNK_TRY_LOCK_MS + 10;
    REQUIRE(nxdnTrunk_tick(&t, now) == NXDN_TRUNK_FOLLOW);
    REQUIRE(nxdnTrunk_target(&t) == 422512500);
    /* Another call there this time: not empty */
    now += 200;
    nxdnTrunk_traffic(&t, true, false, true, true, now);
    REQUIRE(nxdnTrunk_named(&t, 99, true, now) == NXDN_TRUNK_RETURN);

    /* Not found: its next assignments wait a moment */
    REQUIRE(assign(t, 9, 10, 57, now + 500) == NXDN_TRUNK_STAY);
    now += NXDN_TRUNK_RETRY_MS + 10;
    REQUIRE(assign(t, 9, 10, 57, now) == NXDN_TRUNK_MEASURE);

    /* The same levels: 422.3125, empty before, now after 422.5125 */
    measure(t, { { 422312500, -104 }, { 422512500, -107 } }, now);
    REQUIRE(nxdnTrunk_target(&t) == 422512500);

    /* None strong enough also waits */
    nxdnTrunk_leave(&t, now);
    now += NXDN_TRUNK_SKIP_MS + 1000;
    REQUIRE(assign(t, 9, 20, 58, now) == NXDN_TRUNK_MEASURE);
    REQUIRE(measure(t, {}, now) == NXDN_TRUNK_STAY);
    REQUIRE(assign(t, 9, 20, 58, now + 500) == NXDN_TRUNK_STAY);
}

TEST_CASE("NXDN follower tries only candidates near the strongest",
          "[nxdn][trunk]")
{
    nxdnTrunk t;
    onq(t);
    REQUIRE(assign(t, 2765, 100, 77, 0) == NXDN_TRUNK_MEASURE);
    measure(t,
            { { 422606250, -79 },
              { 422612500, -79 },
              { 422600000, -80 },
              { 422237500, -101 },
              { 422406250, -101 } },
            0);
    REQUIRE(t.nCand == 3);
}

TEST_CASE("NXDN follower with direct frequency assignment", "[nxdn][trunk]")
{
    nxdnTrunk t;
    memset(&t, 0, sizeof(t));
    nxdnTrunk_init(&t, 451000000);
    uint8_t msg[19];
    nxdnCcMsg m;

    /* 400 MHz base, 1.25 kHz steps */
    siteInfo(0x55, 0, 0, msg, (1u << 23) | (2u << 21) | (3u << 18));
    nxdnTrunk_parse(msg, false, &m);
    nxdnTrunk_control(&t, &m, 1, 0);
    REQUIRE(t.dfa);

    memset(msg, 0, sizeof(msg));
    msg[0] = NXDN_MSG_VCALL_ASSGN;
    putField(msg, 24, 16, 3);
    putField(msg, 40, 16, 4);
    putField(msg, 64, 16, 40810); /* OFN */
    nxdnTrunk_parse(msg, true, &m);
    REQUIRE(m.channel == 40810);
    REQUIRE(nxdnTrunk_control(&t, &m, 1, 0) == NXDN_TRUNK_FOLLOW);
    REQUIRE(nxdnTrunk_target(&t) == 400000000u + 40810u * 1250u);
}

#include "protocols/NXDN/NxdnTx.h"
#include "protocols/DMR/DmrTx.h"

TEST_CASE("NXDN transmitter: a call through the modulator is received",
          "[nxdn][tx]")
{
    struct nxdnTxCall c = { true, 4321, 77, 5 };
    std::vector<uint8_t> bits(384), vch(4 * NXDN_VCH_BITS), sent;
    std::vector<uint8_t> all;
    std::mt19937 rng(9);

    for (int i = 0; i < NXDN_TX_HEADERS; i++) {
        nxdnTx_headerFrame(bits.data(), &c);
        all.insert(all.end(), bits.begin(), bits.end());
    }
    for (unsigned f = 0; f < 12; f++) {
        for (auto &b : vch)
            b = (uint8_t)(rng() & 1);
        sent.insert(sent.end(), vch.begin(), vch.end());
        nxdnTx_voiceFrame(bits.data(), &c, f % 4, vch.data());
        all.insert(all.end(), bits.begin(), bits.end());
    }
    nxdnTx_endFrame(bits.data(), &c);
    all.insert(all.end(), bits.begin(), bits.end());

    /* Lead-in of idle symbols, then the call, then a tail */
    struct nxdnMod m;
    nxdnMod_init(&m, 3000.0f);
    std::vector<uint8_t> lead(4 * 192, 0), tail(4 * 192, 0);
    std::vector<uint8_t> stream = lead;
    stream.insert(stream.end(), all.begin(), all.end());
    stream.insert(stream.end(), tail.begin(), tail.end());
    std::vector<int16_t> samples;
    int16_t out[NXDN_MOD_SAMPLES];
    for (size_t i = 0; i + 192 <= stream.size(); i += 192) {
        nxdnMod_period(&m, &stream[i], out);
        samples.insert(samples.end(), out, out + NXDN_MOD_SAMPLES);
    }

    Rx rx;
    rx.run(samples);
    REQUIRE(rx.count(NXDN_CALL_START) >= 1);
    REQUIRE(rx.count(NXDN_CALL_END) == 1);
    nxdnCall got = rx.last(NXDN_CALL_START);
    REQUIRE(got.ids);
    REQUIRE(got.group);
    REQUIRE(got.src == 4321);
    REQUIRE(got.dst == 77);
    REQUIRE(got.ranKnown);
    REQUIRE(got.ran == 5);
    REQUIRE(rx.voice.size() == sent.size());
    REQUIRE(bitErrors(rx.voice, sent) == 0);
}

TEST_CASE("NXDN transmitter: silence is DMR's AMBE+2 silence frame",
          "[nxdn][tx]")
{
    uint8_t vch[4 * NXDN_VCH_BITS], three[216];
    nxdnTx_silence(vch);
    dmrTx_silence(three);
    for (unsigned i = 0; i < 4; i++)
        REQUIRE(memcmp(&vch[i * NXDN_VCH_BITS], three, NXDN_VCH_BITS) == 0);
}

TEST_CASE("NXDN receiver follows the DC wandering within frames",
          "[nxdn][link]")
{
    /*
     * The C62's discriminator DC moves within a frame's 80 ms: a DC taken
     * from the FSW alone left a few hundred bit errors here
     */
    Call c = { 2001, 100, true, 0, NXDN_CIPHER_NONE };
    std::vector<uint8_t> sent;
    auto s = modulate(callBits(c, 4, &sent), 7777, 0, 3000, 0, 150, false);
    for (size_t n = 0; n < s.size(); n++) {
        double v = s[n] + 900.0 * std::sin(2 * M_PI * 10.0 * n / 48000.0);
        s[n] = (int16_t)std::max(-32768.0, std::min(32767.0, v));
    }
    Rx rx;
    rx.run(s);
    REQUIRE(rx.count(NXDN_CALL_START) == 1);
    REQUIRE(rx.voice.size() == sent.size());
    REQUIRE(bitErrors(rx.voice, sent) <= sent.size() / 100);
}

TEST_CASE("NXDN receiver keeps the polarity of a decoded frame", "[nxdn][link]")
{
    /* A call decodes the right way up: the search no longer looks for the
     * FSW upside down, which noise matched now and then */
    Call c = { 2001, 100, true, 0, NXDN_CIPHER_NONE };
    Rx rx;
    rx.run(modulate(callBits(c, 2, nullptr), 3000, 0, 3000, 0, 150, false));
    REQUIRE(rx.count(NXDN_CALL_START) == 1);
    REQUIRE(rx.link.demod.polarityKnown);
    REQUIRE_FALSE(rx.link.demod.inverted);

    /* Kept through a retune */
    nxdnLink_reset(&rx.link);
    REQUIRE(rx.link.demod.polarityKnown);
    REQUIRE_FALSE(rx.link.demod.inverted);

    /* The same call upside down is not taken */
    rx.run(modulate(callBits(c, 2, nullptr), 3000, 0, 3000, 0, 150, true));
    REQUIRE(rx.count(NXDN_CALL_START) == 1);
}

TEST_CASE("NXDN receiver: SACCHs alone do not hold the polarity",
          "[nxdn][link]")
{
    /* Voice frames only, no FACCH1: noise passes a SACCH's 6-bit CRC */
    Call c = { 2001, 100, true, 0, NXDN_CIPHER_NONE };
    auto bits = callBits(c, 2, nullptr, false);
    bits.resize(bits.size() - 384);
    Rx rx;
    rx.run(modulate(bits, 3000, 0, 3000, 0, 150, true));
    REQUIRE(rx.count(NXDN_CALL_START) == 1);
    REQUIRE_FALSE(rx.link.demod.polarityKnown);
}

TEST_CASE("NXDN transmitter through the receive filter of the spec: no ISI",
          "[nxdn][tx]")
{
    /*
     * Random symbols read at their centres after H(f) D(f) (NXDN TS 1-A
     * 3.5, cut at 6 symbols). A root raised cosine alone left up to 0.48 of
     * the outer level here; a level step is 0.67
     */
    const float outer = 3000.0f;
    const int sps = NXDN_MOD_SPS, half = 6 * sps, steps = 600;
    std::vector<double> h(2 * half + 1);
    double sum = 0;
    for (int i = 0; i <= 2 * half; i++) {
        double t = (double)(i - half) / sps;
        for (int k = 0; k < steps; k++) {
            double f = (k + 0.5) * 0.6 / steps;
            double H = (f <= 0.4) ? 1.0 : std::cos(M_PI * (f - 0.4) / 0.4);
            h[i] += H * M_PI * f / std::sin(M_PI * f)
                  * std::cos(2 * M_PI * f * t);
        }
        sum += h[i];
    }

    std::mt19937 rng(5);
    std::vector<uint8_t> bits(20 * 192);
    for (auto &b : bits)
        b = (uint8_t)(rng() & 1);
    struct nxdnMod m;
    nxdnMod_init(&m, outer);
    std::vector<int16_t> s(20 * NXDN_MOD_SAMPLES);
    for (int p = 0; p < 20; p++)
        nxdnMod_period(&m, &bits[192 * p], &s[p * NXDN_MOD_SAMPLES]);

    double worst = 0;
    for (size_t j = 16; j + 16 < bits.size() / 2; j++) {
        /* Symbol j peaks at sample 20 (j + 4) */
        double y = 0;
        for (int i = 0; i <= 2 * half; i++)
            y += h[i] / sum * s[sps * (j + 4) + half - i];
        double v = (bits[2 * j + 1] ? 1.0 : 1.0 / 3) * (bits[2 * j] ? -1 : 1);
        worst = std::max(worst, std::fabs(y / outer - v));
    }
    INFO("worst " << worst << " of the outer level");
    REQUIRE(worst < 0.06);
}
