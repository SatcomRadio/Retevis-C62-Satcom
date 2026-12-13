/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <random>
#include <string>
#include <utility>
#include <vector>
#include "protocols/YSF/YsfDemod.h"
#include "protocols/YSF/YsfFec.h"
#include "protocols/YSF/YsfLink.h"
#include "protocols/YSF/YsfStatus.h"
#include "protocols/YSF/YsfTx.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace
{

constexpr uint64_t YSF_FS = 0xD471C9634DULL;

/* DMR / YSF VD1 AMBE 3600x2450 interleave table (matches YsfFec.c) */
constexpr uint8_t kRw[36] = {
    0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1,
    0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 2,
    0, 2, 0, 2, 0, 2, 0, 2, 0, 2, 0, 2
};
constexpr uint8_t kRx[36] = {
    23, 10, 22, 9, 21, 8, 20, 7, 19, 6, 18, 5,
    17,  4, 16, 3, 15, 2, 14, 1, 13, 0, 12, 10,
    11,  9, 10, 8,  9, 7,  8, 6,  7, 5,  6, 4
};
constexpr uint8_t kRy[36] = {
    0, 2, 0, 2, 0, 2, 0, 2, 0, 3, 0, 3,
    1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3,
    1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3
};
constexpr uint8_t kRz[36] = {
     5,  3,  4,  2,  3,  1,  2, 0,  1, 13,  0, 12,
    22, 11, 21, 10, 20,  9, 19, 8, 18,  7, 17,  6,
    16,  5, 15,  4, 14,  3, 13, 2, 12,  1, 11,  0
};

int popcount32(uint32_t v)
{
    int c = 0;
    while (v != 0u) {
        v &= v - 1u;
        c++;
    }
    return c;
}

double dibitToNormLevel(uint8_t dibit)
{
    static const double levels[4] = {
         1.0 / 3.0, /* 00 -> +1 */
         1.0,       /* 01 -> +3 */
        -1.0 / 3.0, /* 10 -> -1 */
        -1.0        /* 11 -> -3 */
    };
    return levels[dibit & 3u];
}

void dibitsToSoftBits(const uint8_t *dibits, size_t nDibits,
                      uint8_t *softBits)
{
    for (size_t i = 0; i < nDibits; i++) {
        softBits[2u * i]      = ((dibits[i] >> 1) & 1u) ? 255u : 0u;
        softBits[2u * i + 1u] = (dibits[i] & 1u) ? 255u : 0u;
    }
}

void bitsToDibits(const uint8_t *bits, size_t nBits, uint8_t *dibits)
{
    for (size_t i = 0; i < nBits / 2u; i++) {
        dibits[i] = (uint8_t)(((bits[2u * i] & 1u) << 1)
                              | (bits[2u * i + 1u] & 1u));
    }
}

void padCall10(const char *str, uint8_t out[10])
{
    memset(out, ' ', 10u);
    size_t n = std::min<size_t>(strlen(str), 10u);
    memcpy(out, str, n);
}

void makeCsd20(const char *first, const char *second, uint8_t out[20])
{
    padCall10(first, out);
    padCall10(second, out + 10u);
}

/* Encode 20-byte Long DCH: PN9 whiten -> CRC-16/GSM -> K=5 conv -> 20x9 */
void encodeLongDch(const uint8_t plain20[20], uint8_t wire180[180])
{
    uint8_t buf[23];
    for (size_t i = 0; i < 20u; i++)
        buf[i] = (uint8_t)(plain20[i] ^ ysfWhitening[i]);

    uint16_t crc = ysf_crc16(buf, 20u);
    buf[20] = (uint8_t)(crc >> 8);
    buf[21] = (uint8_t)(crc & 0xFFu);
    buf[22] = 0u; /* 4 zero flush bits */

    uint8_t conv[180];
    ysf_convEncode(buf, 180u, conv);

    for (size_t i = 0; i < 180u; i++) {
        size_t w = 20u * (i % 9u) + (i / 9u);
        wire180[w] = conv[i];
    }
}

/* Encode 10-byte Short DCH: PN9 whiten -> CRC-16/GSM -> K=5 conv -> 20x5 */
void encodeShortDch(const uint8_t plain10[10], uint8_t wire100[100])
{
    uint8_t buf[13];
    for (size_t i = 0; i < 10u; i++)
        buf[i] = (uint8_t)(plain10[i] ^ ysfWhitening[i]);

    uint16_t crc = ysf_crc16(buf, 10u);
    buf[10] = (uint8_t)(crc >> 8);
    buf[11] = (uint8_t)(crc & 0xFFu);
    buf[12] = 0u; /* 4 zero flush bits */

    uint8_t conv[100];
    ysf_convEncode(buf, 100u, conv);

    for (size_t i = 0; i < 100u; i++) {
        size_t w = 20u * (i % 5u) + (i / 5u);
        wire100[w] = conv[i];
    }
}

/* Encode 49-bit AMBE+2 VD2 payload -> tribit repeat -> PN9 -> 26x4 -> 52d */
void encodeVd2Vch(const char ambeD[49], uint8_t wireBits[104])
{
    uint8_t raw[104];
    memset(raw, 0, sizeof(raw));

    for (size_t i = 0; i < 27u; i++) {
        uint8_t b = (uint8_t)(ambeD[i] & 1);
        raw[3u * i]      = b;
        raw[3u * i + 1u] = b;
        raw[3u * i + 2u] = b;
    }
    for (size_t i = 27u; i < 49u; i++)
        raw[81u + (i - 27u)] = (uint8_t)(ambeD[i] & 1);
    raw[103] = 0u;

    for (size_t k = 0; k < 104u; k++) {
        size_t idx = 26u * (k % 4u) + (k / 4u);
        uint8_t pn = (uint8_t)((ysfWhitening[idx >> 3] >> (7u - (idx & 7u)))
                               & 1u);
        wireBits[k] = (uint8_t)(raw[idx] ^ pn);
    }
}

std::array<char, 49> makeAmbeDPattern(uint8_t tag)
{
    std::array<char, 49> out;
    for (size_t i = 0; i < 49u; i++)
        out[i] = (char)(((i * 5u + (size_t)tag * 11u + 3u) & 1u));
    return out;
}

std::array<uint8_t, 72> makeVd1Pattern(uint8_t tag)
{
    std::array<uint8_t, 72> out;
    for (size_t i = 0; i < 72u; i++)
        out[i] = (uint8_t)(((i * 3u + (size_t)tag * 7u + 1u) & 1u));
    return out;
}

std::array<uint8_t, 72> extractVd1Bits(const struct ysfSoftBit fr[4][24])
{
    std::array<uint8_t, 72> out;
    for (int i = 0; i < 36; i++) {
        out[(size_t)(2 * i)]     = (uint8_t)(fr[kRw[i]][kRx[i]].bit & 1u);
        out[(size_t)(2 * i + 1)] = (uint8_t)(fr[kRy[i]][kRz[i]].bit & 1u);
    }
    return out;
}

std::array<uint8_t, 144> makeImbeTxBits(uint8_t tag,
                                        std::array<uint8_t, 144> *flatOut)
{
    std::array<uint8_t, 144> flat;
    for (size_t j = 0; j < 144u; j++)
        flat[j] = (uint8_t)(((j * 7u + (size_t)tag * 13u + 5u) & 1u));
    if (flatOut != nullptr)
        *flatOut = flat;

    /* TIA-102.BABA §7.5 144-bit interleaver */
    std::array<uint8_t, 144> tx;
    for (size_t j = 0; j < 144u; j++) {
        size_t pos = 6u * (j % 24u) + ((j / 24u) ^ (j % 2u));
        tx[pos] = flat[j];
    }
    return tx;
}

std::array<uint8_t, 144> flattenImbeSoft(const struct ysfSoftBit fr[8][23])
{
    static const uint8_t len[8] = { 23, 23, 23, 23, 15, 15, 15, 7 };
    std::array<uint8_t, 144> flat;
    size_t idx = 0u;
    for (int u = 0; u < 8; u++) {
        for (int b = len[u] - 1; b >= 0; b--)
            flat[idx++] = (uint8_t)(fr[u][b].bit & 1u);
    }
    return flat;
}

void writeFsAndFich(std::array<uint8_t, YSF_FRAME_DIBITS> &frame,
                    const struct ysfFich &fich)
{
    for (int i = 0; i < YSF_SYNC_DIBITS; i++)
        frame[(size_t)i] = (uint8_t)((YSF_FS >> (38 - 2 * i)) & 3ULL);
    ysf_fichEncode(&fich, &frame[YSF_SYNC_DIBITS]);
}

std::array<uint8_t, YSF_FRAME_DIBITS> buildHeaderOrTermFrame(
    const struct ysfFich &fich, const uint8_t csd1[20],
    const uint8_t csd2[20])
{
    std::array<uint8_t, YSF_FRAME_DIBITS> frame{};
    writeFsAndFich(frame, fich);

    uint8_t dch1[180];
    uint8_t dch2[180];
    encodeLongDch(csd1, dch1);
    encodeLongDch(csd2, dch2);

    for (size_t b = 0; b < 5u; b++) {
        size_t off = YSF_SYNC_DIBITS + YSF_FICH_DIBITS + b * 72u;
        memcpy(&frame[off], dch1 + b * 36u, 36u);
        memcpy(&frame[off + 36u], dch2 + b * 36u, 36u);
    }
    return frame;
}

std::array<uint8_t, YSF_FRAME_DIBITS> buildVd2CommFrame(
    const struct ysfFich &fich, const uint8_t dch10[10],
    const std::array<std::array<char, 49>, 5> &vchAmbe)
{
    std::array<uint8_t, YSF_FRAME_DIBITS> frame{};
    writeFsAndFich(frame, fich);

    uint8_t dch100[100];
    encodeShortDch(dch10, dch100);

    for (size_t b = 0; b < 5u; b++) {
        size_t off = YSF_SYNC_DIBITS + YSF_FICH_DIBITS + b * 72u;
        memcpy(&frame[off], dch100 + b * 20u, 20u);

        uint8_t vchBits[104];
        encodeVd2Vch(vchAmbe[b].data(), vchBits);
        bitsToDibits(vchBits, 104u, &frame[off + 20u]);
    }
    return frame;
}

std::array<uint8_t, YSF_FRAME_DIBITS> buildVd1CommFrame(
    const struct ysfFich &fich, const uint8_t dch20[20],
    const std::array<std::array<uint8_t, 72>, 5> &vchBits)
{
    std::array<uint8_t, YSF_FRAME_DIBITS> frame{};
    writeFsAndFich(frame, fich);

    uint8_t dch180[180];
    encodeLongDch(dch20, dch180);

    for (size_t b = 0; b < 5u; b++) {
        size_t off = YSF_SYNC_DIBITS + YSF_FICH_DIBITS + b * 72u;
        memcpy(&frame[off], dch180 + b * 36u, 36u);
        bitsToDibits(vchBits[b].data(), 72u, &frame[off + 36u]);
    }
    return frame;
}

std::array<uint8_t, YSF_FRAME_DIBITS> buildVfrCommFrame(
    const struct ysfFich &fich,
    const std::array<std::array<uint8_t, 144>, 5> &imbeTx)
{
    std::array<uint8_t, YSF_FRAME_DIBITS> frame{};
    writeFsAndFich(frame, fich);

    for (size_t b = 0; b < 5u; b++) {
        size_t off = YSF_SYNC_DIBITS + YSF_FICH_DIBITS + b * 72u;
        bitsToDibits(imbeTx[b].data(), 144u, &frame[off]);
    }
    return frame;
}

/*
 * YSF C4FM Root-Raised-Cosine (RRC, alpha = 0.2) TX FIR at 48 kHz (10 sps).
 * Normalized so sum(h) == 10 (unit DC gain at symbol instants).
 */
const std::vector<double> &ysfRrcTxTaps()
{
    static std::vector<double> taps;
    if (!taps.empty())
        return taps;

    const int nTaps = 161;
    const int half = nTaps / 2;
    const double fs = 48000.0;
    const double T = 1.0 / 4800.0;
    const double alpha = 0.2;

    taps.resize((size_t)nTaps, 0.0);
    double sum = 0.0;
    for (int n = 0; n < nTaps; n++) {
        double t = ((double)(n - half) / fs) / T;
        double h = 0.0;
        if (std::fabs(t) < 1e-12) {
            h = 1.0 - alpha + 4.0 * alpha / M_PI;
        } else if (std::fabs(std::fabs(t) - 1.0 / (4.0 * alpha)) < 1e-9) {
            double a = M_PI / (4.0 * alpha);
            h = (alpha / std::sqrt(2.0))
              * ((1.0 + 2.0 / M_PI) * std::sin(a)
                 + (1.0 - 2.0 / M_PI) * std::cos(a));
        } else {
            double num = std::sin(M_PI * t * (1.0 - alpha))
                       + 4.0 * alpha * t * std::cos(M_PI * t * (1.0 + alpha));
            double den = M_PI * t * (1.0 - (4.0 * alpha * t) * (4.0 * alpha * t));
            h = num / den;
        }
        taps[(size_t)n] = h;
        sum += h;
    }

    for (double &v : taps)
        v *= 10.0 / sum;

    return taps;
}

std::vector<int16_t> modulateYsfC4fm(const std::vector<uint8_t> &dibits,
                                     double amp = 15000.0, bool invert = false,
                                     double dcStart = 0.0, double dcEnd = 0.0,
                                     double noiseStd = 0.0, size_t lead = 1200u,
                                     size_t tail = 1200u, unsigned seed = 17u)
{
    const auto &h = ysfRrcTxTaps();
    const int half = (int)(h.size() / 2u);
    const size_t total = lead + dibits.size() * 10u + tail;

    std::vector<double> imp(total, 0.0);
    for (size_t i = 0; i < dibits.size(); i++)
        imp[lead + i * 10u] = dibitToNormLevel(dibits[i]);

    std::mt19937 rng(seed);
    std::normal_distribution<double> gauss(0.0, 1.0);
    double pol = invert ? -1.0 : 1.0;

    std::vector<int16_t> pcm(total, 0);
    for (size_t n = 0; n < total; n++) {
        double acc = 0.0;
        for (int k = -half; k <= half; k++) {
            long idx = (long)n - k;
            if (idx >= 0 && idx < (long)total)
                acc += imp[(size_t)idx] * h[(size_t)(k + half)];
        }
        double t = (total > 1u) ? ((double)n / (double)(total - 1u)) : 0.0;
        double dc = dcStart + t * (dcEnd - dcStart);
        double v = acc * amp * pol + dc + noiseStd * gauss(rng);
        v = std::max(-32767.0, std::min(32767.0, v));
        pcm[n] = (int16_t)std::llround(v);
    }
    return pcm;
}

void appendFrame(std::vector<uint8_t> &stream,
                 const std::array<uint8_t, YSF_FRAME_DIBITS> &frame)
{
    stream.insert(stream.end(), frame.begin(), frame.end());
}

struct YsfHarness {
    struct ysfDemod demod;
    struct ysfLink  link;
    long long       nowMs = 1000;
    bool            useStatus = false;

    std::vector<struct ysfCallInfo> starts;
    std::vector<struct ysfCallInfo> updates;
    std::vector<struct ysfCallInfo> ends;
    std::vector<struct ysfFich>     fichs;
    std::vector<bool>               fichAccepted;
    std::vector<std::array<char, 49>>       vd2Voice;
    std::vector<uint8_t>                    vd2Errs;
    std::vector<std::array<uint8_t, 72>>    vd1Voice;
    std::vector<std::array<uint8_t, 144>>   vfrVoice;

    YsfHarness(bool withStatus = false) : useStatus(withStatus)
    {
        if (useStatus)
            ysf_statusReset(439125000u);

        struct ysfLinkCallbacks cb;
        cb.onVoice = [](const struct ysfVoiceData *v, void *ctx) {
            auto *h = static_cast<YsfHarness *>(ctx);
            if (v->codec == YSF_CODEC_AMBE2450_D) {
                std::array<char, 49> d;
                memcpy(d.data(), v->u.ambe_d, 49u);
                h->vd2Voice.push_back(d);
                h->vd2Errs.push_back(v->errs);
            } else if (v->codec == YSF_CODEC_AMBE3600) {
                h->vd1Voice.push_back(extractVd1Bits(v->u.ambeFr));
            } else if (v->codec == YSF_CODEC_IMBE7200) {
                h->vfrVoice.push_back(flattenImbeSoft(v->u.imbeFr));
            }
        };
        cb.onCallStart = [](const struct ysfCallInfo *c, void *ctx) {
            auto *h = static_cast<YsfHarness *>(ctx);
            h->starts.push_back(*c);
            if (h->useStatus)
                ysf_statusCallStart(c, h->nowMs);
        };
        cb.onCallUpdate = [](const struct ysfCallInfo *c, void *ctx) {
            auto *h = static_cast<YsfHarness *>(ctx);
            h->updates.push_back(*c);
            if (h->useStatus)
                ysf_statusCallUpdate(c, h->nowMs);
        };
        cb.onCallEnd = [](const struct ysfCallInfo *c, void *ctx) {
            auto *h = static_cast<YsfHarness *>(ctx);
            h->ends.push_back(*c);
            if (h->useStatus)
                ysf_statusCallEnd(h->nowMs, false);
        };
        cb.onFich = [](const struct ysfFich *f, bool accepted, void *ctx) {
            auto *h = static_cast<YsfHarness *>(ctx);
            h->fichs.push_back(*f);
            h->fichAccepted.push_back(accepted);
            if (h->useStatus)
                ysf_statusFich(f->sq, f->dt);
        };

        ysfLink_init(&link, &cb, this);
        ysfDemod_init(
            &demod,
            [](const struct ysfDemodFrame *frame, void *ctx) {
                auto *h = static_cast<YsfHarness *>(ctx);
                ysfLink_frame(&h->link, frame, h->nowMs);
                if (h->useStatus) {
                    ysf_statusSignal(ysfDemod_locked(&h->demod),
                                     ysfDemod_symbolError(&h->demod),
                                     ysfDemod_inverted(&h->demod),
                                     ysfLink_goodFrames(&h->link),
                                     ysfLink_badFrames(&h->link));
                }
                h->nowMs += 100;
            },
            this);
    }

    void feed(const std::vector<int16_t> &pcm)
    {
        for (size_t i = 0; i < pcm.size(); i += 1440u) {
            size_t n = std::min<size_t>(1440u, pcm.size() - i);
            ysfDemod_feed(&demod, &pcm[i], n);
        }
    }
};

} // namespace

/* =========================================================================
 * FEC Unit Tests
 * ========================================================================= */

TEST_CASE("YSF CRC-16/GSM test vector and check", "[ysf][fec]")
{
    const uint8_t vec[9] = { '1', '2', '3', '4', '5', '6', '7', '8', '9' };
    REQUIRE(ysf_crc16(vec, sizeof(vec)) == 0xCE3Cu);
    REQUIRE(ysf_crc16(nullptr, 5u) == 0xFFFFu);
    REQUIRE(ysf_crc16(vec, 0u) == 0xFFFFu);

    uint8_t msg[11];
    memcpy(msg, vec, 9u);
    msg[9]  = 0xCEu;
    msg[10] = 0x3Cu;
    REQUIRE(ysf_crc16Check(msg, sizeof(msg)));

    /* Single-bit error in payload or CRC must fail */
    for (size_t i = 0; i < sizeof(msg); i++) {
        uint8_t bad[11];
        memcpy(bad, msg, sizeof(msg));
        bad[i] ^= 0x04u;
        REQUIRE_FALSE(ysf_crc16Check(bad, sizeof(bad)));
    }

    REQUIRE_FALSE(ysf_crc16Check(nullptr, 4u));
    REQUIRE_FALSE(ysf_crc16Check(msg, 1u));
    REQUIRE_FALSE(ysf_crc16Check(msg, 0u));
}

TEST_CASE("YSF Golay(24,12,8) error correction and 4-bit rejection",
          "[ysf][fec]")
{
    const uint16_t words[] = { 0x000u, 0x001u, 0x293u, 0x555u,
                               0xAAAu, 0xA5Au, 0xFFFu };

    for (uint16_t d12 : words) {
        uint32_t cw = ysf_golay2412Encode(d12);
        REQUIRE((popcount32(cw) % 4) == 0);
        if (d12 != 0u)
            REQUIRE(popcount32(cw) >= 8);

        /* 0-bit errors */
        uint16_t out = 0xFFFFu;
        uint8_t errs = 0xFFu;
        REQUIRE(ysf_golay2412Decode(cw, &out, &errs));
        REQUIRE(out == d12);
        REQUIRE(errs == 0u);

        /* All 24 single-bit errors */
        for (int b = 0; b < 24; b++) {
            out = 0xFFFFu;
            errs = 0xFFu;
            REQUIRE(ysf_golay2412Decode(cw ^ (1u << b), &out, &errs));
            REQUIRE(out == d12);
            REQUIRE(errs == 1u);
        }

        /* 2-bit errors across parity, data, and mixed */
        const uint32_t masks2[] = {
            (1u << 0) | (1u << 7),
            (1u << 12) | (1u << 23),
            (1u << 3) | (1u << 18),
            (1u << 11) | (1u << 12),
        };
        for (uint32_t m : masks2) {
            out = 0xFFFFu;
            errs = 0xFFu;
            REQUIRE(ysf_golay2412Decode(cw ^ m, &out, &errs));
            REQUIRE(out == d12);
            REQUIRE(errs == 2u);
        }

        /* All 4 decoder branches for 3-bit errors */
        const uint32_t masks3[] = {
            (1u << 0) | (1u << 4) | (1u << 11),  /* 3 parity */
            (1u << 12) | (1u << 2) | (1u << 9),  /* 1 data + 2 parity */
            (1u << 13) | (1u << 18) | (1u << 23),/* 3 data */
            (1u << 5) | (1u << 14) | (1u << 20), /* 1 parity + 2 data */
        };
        for (uint32_t m : masks3) {
            out = 0xFFFFu;
            errs = 0xFFu;
            REQUIRE(ysf_golay2412Decode(cw ^ m, &out, &errs));
            REQUIRE(out == d12);
            REQUIRE(errs == 3u);
        }

        /* 4-bit errors must always be rejected (d_min = 8) */
        const uint32_t masks4[] = {
            (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3),
            (1u << 12) | (1u << 13) | (1u << 14) | (1u << 15),
            (1u << 0) | (1u << 6) | (1u << 12) | (1u << 18),
            (1u << 2) | (1u << 9) | (1u << 16) | (1u << 23),
        };
        for (uint32_t m : masks4)
            REQUIRE_FALSE(ysf_golay2412Decode(cw ^ m, &out, &errs));
    }

    /* Optional output pointers may be NULL */
    REQUIRE(ysf_golay2412Decode(ysf_golay2412Encode(0x3C5u), nullptr, nullptr));
}

TEST_CASE("YSF K=5 convolutional encode and soft-decision Viterbi decode",
          "[ysf][fec]")
{
    /* 96 data bits + 4 zero flush bits = 100 dibits */
    uint8_t src100[13] = {
        0xD4u, 0x71u, 0xC9u, 0x63u, 0x4Du, 0x55u,
        0xAAu, 0x0Fu, 0xF0u, 0x12u, 0x34u, 0x56u, 0x00u
    };
    uint8_t dibits100[100];
    uint8_t soft100[200];
    uint8_t dec100[13];

    ysf_convEncode(src100, 100u, dibits100);
    dibitsToSoftBits(dibits100, 100u, soft100);
    ysf_viterbiDecode(soft100, 100u, dec100);
    REQUIRE(memcmp(dec100, src100, 12u) == 0);

    /* Inject spaced hard bit errors + soft erasures */
    uint8_t noisy[200];
    memcpy(noisy, soft100, sizeof(noisy));
    const size_t flipIdx[] = { 10u, 45u, 88u, 131u, 174u };
    for (size_t idx : flipIdx)
        noisy[idx] = (uint8_t)(255u - noisy[idx]);
    const size_t eraseIdx[] = { 23u, 67u, 112u, 155u };
    for (size_t idx : eraseIdx)
        noisy[idx] = 128u;

    ysf_viterbiDecode(noisy, 100u, dec100);
    REQUIRE(memcmp(dec100, src100, 12u) == 0);

    /* 176 data bits + 4 zero flush bits = 180 dibits */
    uint8_t src180[23];
    for (size_t i = 0; i < 22u; i++)
        src180[i] = (uint8_t)(0xA5u ^ (uint8_t)(i * 19u));
    src180[22] = 0u;

    uint8_t dibits180[180];
    uint8_t soft180[360];
    uint8_t dec180[23];

    ysf_convEncode(src180, 180u, dibits180);
    dibitsToSoftBits(dibits180, 180u, soft180);

    /* Soft degradation across all bits + 6 hard flips */
    for (size_t i = 0; i < 360u; i++)
        soft180[i] = (soft180[i] >= 128u) ? 210u : 45u;
    for (size_t idx = 15u; idx < 340u; idx += 55u)
        soft180[idx] = (uint8_t)(255u - soft180[idx]);

    ysf_viterbiDecode(soft180, 180u, dec180);
    REQUIRE(memcmp(dec180, src180, 22u) == 0);
}

TEST_CASE("YSF FICH encode/decode round-trip across all fields and errors",
          "[ysf][fich]")
{
    const struct ysfFich cases[] = {
        { YSF_FI_HEADER, 2u, YSF_CM_GROUP,    0u, 0u, 0u, 0u, 0u, 0u, 0u,
          YSF_DT_VD2,      0u,  0u, { 0, 0, 0, 0 } },
        { YSF_FI_COMM,   3u, YSF_CM_INDIV,    3u, 2u, 5u, 7u, 1u, 6u, 1u,
          YSF_DT_VOICE_FR, 1u, 99u, { 0, 0, 0, 0 } },
        { YSF_FI_TERM,   1u, YSF_CM_NODE_ID,  1u, 3u, 2u, 4u, 0u, 3u, 1u,
          YSF_DT_VD1,      1u, 42u, { 0, 0, 0, 0 } },
        { YSF_FI_TEST,   0u, YSF_CM_RADIO_ID, 2u, 1u, 7u, 1u, 1u, 7u, 0u,
          YSF_DT_DATA_FR,  0u, 17u, { 0, 0, 0, 0 } },
    };

    for (const auto &in : cases) {
        uint8_t dibits[100];
        uint8_t soft[200];
        ysf_fichEncode(&in, dibits);
        dibitsToSoftBits(dibits, 100u, soft);

        struct ysfFich out;
        memset(&out, 0xFF, sizeof(out));
        REQUIRE(ysf_fichDecode(soft, &out));
        REQUIRE(out.fi == in.fi);
        REQUIRE(out.cs == in.cs);
        REQUIRE(out.cm == in.cm);
        REQUIRE(out.bn == in.bn);
        REQUIRE(out.bt == in.bt);
        REQUIRE(out.fn == in.fn);
        REQUIRE(out.ft == in.ft);
        REQUIRE(out.dev == in.dev);
        REQUIRE(out.mr == in.mr);
        REQUIRE(out.voip == in.voip);
        REQUIRE(out.dt == in.dt);
        REQUIRE(out.sql == in.sql);
        REQUIRE(out.sq == in.sq);

        uint8_t expRaw[4] = {
            (uint8_t)((in.fi << 6) | (in.cs << 4) | (in.cm << 2) | in.bn),
            (uint8_t)((in.bt << 6) | (in.fn << 3) | in.ft),
            (uint8_t)((in.dev << 6) | (in.mr << 3) | (in.voip << 2) | in.dt),
            (uint8_t)((in.sql << 7) | in.sq),
        };
        REQUIRE(memcmp(out.raw, expRaw, 4u) == 0);

        /* Soft error resilience: 8 spaced hard flips + 6 erasures survive
         * concatenated K=5 Viterbi + 4x Golay(24,12,8) */
        uint8_t noisy[200];
        memcpy(noisy, soft, sizeof(noisy));
        for (size_t idx = 7u; idx < 195u; idx += 24u)
            noisy[idx] = (uint8_t)(255u - noisy[idx]);
        for (size_t idx = 18u; idx < 190u; idx += 31u)
            noisy[idx] = 127u;

        struct ysfFich rec;
        memset(&rec, 0, sizeof(rec));
        REQUIRE(ysf_fichDecode(noisy, &rec));
        REQUIRE(memcmp(rec.raw, expRaw, 4u) == 0);
        REQUIRE(rec.sq == in.sq);
        REQUIRE(rec.dt == in.dt);
    }

    /* Heavily corrupted FICH must fail */
    uint8_t garbage[200];
    for (size_t i = 0; i < 200u; i++)
        garbage[i] = (uint8_t)((i * 73u) & 1u ? 255u : 0u);
    REQUIRE_FALSE(ysf_fichDecode(garbage, nullptr));
    REQUIRE_FALSE(ysf_fichDecode(nullptr, nullptr));
}

TEST_CASE("YSF known-answer FICH Golay(24,12), CRC-16/GSM, and PN9 whitening",
          "[ysf][fec][fich]")
{
    /*
     * 1. Independent PN9 whitening sequence (x^9 + x^5 + 1, init 0x1C9):
     *    MSB-first packing of LSB output, feedback = bit0 ^ bit4 into bit8.
     */
    uint16_t lfsr = 0x1C9u;
    for (size_t i = 0; i < 20u; i++) {
        uint8_t b = 0u;
        for (int bit = 0; bit < 8; bit++) {
            uint8_t out = (uint8_t)(lfsr & 1u);
            b = (uint8_t)((b << 1) | out);
            uint8_t fb = (uint8_t)(((lfsr >> 0) ^ (lfsr >> 4)) & 1u);
            lfsr = (uint16_t)((lfsr >> 1) | ((uint16_t)fb << 8));
        }
        REQUIRE(ysfWhitening[i] == b);
    }

    /*
     * 2. Real YSF DN FICH: FI=1 (Comm), CS=0, CM=0, BN=0, BT=0, FN=0, FT=5,
     *    DEV=0, MR=2, VOIP=0, DT=2 (VD2/DN), SQL=0, SQ=0.
     */
    struct ysfFich fich;
    memset(&fich, 0, sizeof(fich));
    fich.fi = YSF_FI_COMM;
    fich.fn = 0u;
    fich.ft = 5u;
    fich.mr = 2u;
    fich.dt = YSF_DT_VD2;
    fich.sq = 0u;

    const uint8_t raw4[4] = { 0x40u, 0x05u, 0x12u, 0x00u };

    /* Independent CRC-16/GSM (poly 0x1021, init 0x0000, xorout 0xFFFF) */
    uint16_t crc = 0x0000u;
    for (size_t i = 0; i < 4u; i++) {
        crc ^= (uint16_t)((uint16_t)raw4[i] << 8);
        for (int b = 0; b < 8; b++) {
            crc = ((crc & 0x8000u) != 0u)
                      ? (uint16_t)((crc << 1) ^ 0x1021u)
                      : (uint16_t)(crc << 1);
        }
    }
    crc ^= 0xFFFFu;
    REQUIRE(ysf_crc16(raw4, 4u) == crc);

    const uint8_t fich6[6] = {
        raw4[0], raw4[1], raw4[2], raw4[3],
        (uint8_t)(crc >> 8), (uint8_t)(crc & 0xFFu)
    };
    REQUIRE(ysf_crc16Check(fich6, 6u));

    /* Independent Extended Golay(24,12) using standard generator 0xC75 */
    auto refGolay24 = [](uint16_t d12) -> uint32_t {
        uint32_t rem = ((uint32_t)(d12 & 0xFFFu)) << 11;
        for (int i = 22; i >= 11; i--) {
            if (((rem >> i) & 1u) != 0u)
                rem ^= 0xC75u << (i - 11);
        }
        uint32_t cw23 = (((uint32_t)(d12 & 0xFFFu)) << 11) | (rem & 0x7FFu);
        uint32_t par = (uint32_t)(popcount32(cw23) & 1);
        return (((uint32_t)(d12 & 0xFFFu)) << 12) | ((rem & 0x7FFu) << 1) | par;
    };

    const uint16_t gIn[4] = {
        (uint16_t)(((uint16_t)fich6[0] << 4) | (fich6[1] >> 4)),
        (uint16_t)(((uint16_t)(fich6[1] & 0x0Fu) << 8) | fich6[2]),
        (uint16_t)(((uint16_t)fich6[3] << 4) | (fich6[4] >> 4)),
        (uint16_t)(((uint16_t)(fich6[4] & 0x0Fu) << 8) | fich6[5]),
    };

    uint8_t golayBytes[13];
    for (int i = 0; i < 4; i++) {
        uint32_t refCw = refGolay24(gIn[i]);
        REQUIRE(ysf_golay2412Encode(gIn[i]) == refCw);
        golayBytes[3 * i]     = (uint8_t)((refCw >> 16) & 0xFFu);
        golayBytes[3 * i + 1] = (uint8_t)((refCw >> 8) & 0xFFu);
        golayBytes[3 * i + 2] = (uint8_t)(refCw & 0xFFu);
    }
    golayBytes[12] = 0u; /* 4 zero flush bits */

    /* Independent K=5 conv (G0=0x19, G1=0x17) + 20x5 block interleave */
    uint8_t expDibits[100];
    uint8_t st = 0u;
    for (size_t i = 0; i < 100u; i++) {
        uint8_t d = (uint8_t)((golayBytes[i >> 3] >> (7u - (i & 7u))) & 1u);
        uint8_t reg5 = (uint8_t)((st << 1) | d);
        uint8_t s0 = (uint8_t)(popcount32(reg5 & 0x19u) & 1);
        uint8_t s1 = (uint8_t)(popcount32(reg5 & 0x17u) & 1);
        size_t w = 20u * (i % 5u) + (i / 5u);
        expDibits[w] = (uint8_t)((s0 << 1) | s1);
        st = (uint8_t)(reg5 & 0x0Fu);
    }

    uint8_t gotDibits[100];
    ysf_fichEncode(&fich, gotDibits);
    REQUIRE(memcmp(gotDibits, expDibits, sizeof(expDibits)) == 0);

    uint8_t soft[200];
    dibitsToSoftBits(expDibits, 100u, soft);
    struct ysfFich dec;
    memset(&dec, 0xFF, sizeof(dec));
    REQUIRE(ysf_fichDecode(soft, &dec));
    REQUIRE(dec.fi == YSF_FI_COMM);
    REQUIRE(dec.fn == 0u);
    REQUIRE(dec.ft == 5u);
    REQUIRE(dec.dt == YSF_DT_VD2);
    REQUIRE(dec.mr == 2u);
    REQUIRE(dec.sq == 0u);
    REQUIRE(memcmp(dec.raw, raw4, 4u) == 0);
}

TEST_CASE("YSF Long DCH (20x9) and Short DCH (20x5) CRC before de-whitening",
          "[ysf][dch]")
{
    uint8_t csd1[20];
    makeCsd20("ALL", "VK5URD", csd1);

    uint8_t wire180[180];
    uint8_t soft360[360];
    encodeLongDch(csd1, wire180);
    dibitsToSoftBits(wire180, 180u, soft360);

    uint8_t dec20[20];
    REQUIRE(ysf_dchLongDecode(soft360, dec20));
    REQUIRE(memcmp(dec20, csd1, 20u) == 0);

    /* Bit-error resilience in Long DCH */
    uint8_t soft360Err[360];
    memcpy(soft360Err, soft360, sizeof(soft360));
    for (size_t idx = 12u; idx < 350u; idx += 70u)
        soft360Err[idx] = (uint8_t)(255u - soft360Err[idx]);
    memset(dec20, 0, sizeof(dec20));
    REQUIRE(ysf_dchLongDecode(soft360Err, dec20));
    REQUIRE(memcmp(dec20, csd1, 20u) == 0);

    /* Wrong order (CRC computed on unwhitened plaintext) MUST be rejected */
    {
        uint8_t wrongBuf[23];
        uint16_t plainCrc = ysf_crc16(csd1, 20u);
        for (size_t i = 0; i < 20u; i++)
            wrongBuf[i] = (uint8_t)(csd1[i] ^ ysfWhitening[i]);
        wrongBuf[20] = (uint8_t)(plainCrc >> 8);
        wrongBuf[21] = (uint8_t)(plainCrc & 0xFFu);
        wrongBuf[22] = 0u;

        uint8_t conv[180];
        uint8_t badWire[180];
        uint8_t badSoft[360];
        ysf_convEncode(wrongBuf, 180u, conv);
        for (size_t i = 0; i < 180u; i++)
            badWire[20u * (i % 9u) + (i / 9u)] = conv[i];
        dibitsToSoftBits(badWire, 180u, badSoft);
        REQUIRE_FALSE(ysf_dchLongDecode(badSoft, dec20));
    }

    /* Short DCH (10 bytes, 20x5 interleave) */
    uint8_t shortIn[10];
    padCall10("VK5URD", shortIn);

    uint8_t wire100[100];
    uint8_t soft200[200];
    encodeShortDch(shortIn, wire100);
    dibitsToSoftBits(wire100, 100u, soft200);

    uint8_t dec10[10];
    REQUIRE(ysf_dchShortDecode(soft200, dec10));
    REQUIRE(memcmp(dec10, shortIn, 10u) == 0);

    /* Wrong order (CRC on unwhitened short payload) MUST be rejected */
    {
        uint8_t wrongBuf[13];
        uint16_t plainCrc = ysf_crc16(shortIn, 10u);
        for (size_t i = 0; i < 10u; i++)
            wrongBuf[i] = (uint8_t)(shortIn[i] ^ ysfWhitening[i]);
        wrongBuf[10] = (uint8_t)(plainCrc >> 8);
        wrongBuf[11] = (uint8_t)(plainCrc & 0xFFu);
        wrongBuf[12] = 0u;

        uint8_t conv[100];
        uint8_t badWire[100];
        uint8_t badSoft[200];
        ysf_convEncode(wrongBuf, 100u, conv);
        for (size_t i = 0; i < 100u; i++)
            badWire[20u * (i % 5u) + (i / 5u)] = conv[i];
        dibitsToSoftBits(badWire, 100u, badSoft);
        REQUIRE_FALSE(ysf_dchShortDecode(badSoft, dec10));
    }
}

TEST_CASE("YSF VD2 104-bit VCH soft tribit majority vote, PN9, and errors",
          "[ysf][vch]")
{
    auto ambeIn = makeAmbeDPattern(42u);
    uint8_t wireBits[104];
    encodeVd2Vch(ambeIn.data(), wireBits);

    uint8_t soft[104];
    for (size_t k = 0; k < 104u; k++)
        soft[k] = wireBits[k] ? 255u : 0u;

    /* Clean decode */
    char ambeOut[49];
    uint8_t errs = ysf_vd2DecodeAmbe(soft, ambeOut);
    REQUIRE(errs == 0u);
    REQUIRE(memcmp(ambeOut, ambeIn.data(), 49u) == 0);

    /* Map from deinterleaved index idx -> wire index k */
    size_t idxToWire[104];
    for (size_t k = 0; k < 104u; k++)
        idxToWire[26u * (k % 4u) + (k / 4u)] = k;

    /* Inject 1 hard error per tribit across 7 tribits */
    uint8_t softHard[104];
    memcpy(softHard, soft, sizeof(soft));
    for (size_t t = 0; t < 7u; t++) {
        size_t idx = 3u * (t * 3u) + (t % 3u);
        size_t wk = idxToWire[idx];
        softHard[wk] = (uint8_t)(255u - softHard[wk]);
    }
    errs = ysf_vd2DecodeAmbe(softHard, ambeOut);
    REQUIRE(errs == 7u);
    REQUIRE(memcmp(ambeOut, ambeIn.data(), 49u) == 0);

    /* Soft majority vote beats hard majority vote:
     * 2 weak wrong copies (distance 10 from threshold) + 1 strong right copy */
    uint8_t softAdv[104];
    memcpy(softAdv, soft, sizeof(soft));

    auto setDeintSoft = [&](size_t idx, uint8_t postPnVal) {
        size_t wk = idxToWire[idx];
        uint8_t pn = (uint8_t)((ysfWhitening[idx >> 3] >> (7u - (idx & 7u)))
                               & 1u);
        softAdv[wk] = pn ? (uint8_t)(255u - postPnVal) : postPnVal;
    };

    /* Find one tribit with value 1 and one with value 0 */
    size_t idxOne = 0u;
    size_t idxZero = 0u;
    for (size_t i = 0; i < 27u; i++) {
        if (ambeIn[i] == 1)
            idxOne = i;
        else
            idxZero = i;
    }

    /* For bit==1: 118 + 118 + 255 = 491 >= 383 -> soft picks 1, 1 tribit err */
    setDeintSoft(3u * idxOne + 0u, 118u);
    setDeintSoft(3u * idxOne + 1u, 118u);
    setDeintSoft(3u * idxOne + 2u, 255u);

    /* For bit==0: 138 + 138 + 0 = 276 < 383 -> soft picks 0, 1 tribit err */
    setDeintSoft(3u * idxZero + 0u, 138u);
    setDeintSoft(3u * idxZero + 1u, 138u);
    setDeintSoft(3u * idxZero + 2u, 0u);

    errs = ysf_vd2DecodeAmbe(softAdv, ambeOut);
    REQUIRE(errs == 2u);
    REQUIRE(ambeOut[idxOne] == 1);
    REQUIRE(ambeOut[idxZero] == 0);
    REQUIRE(memcmp(ambeOut, ambeIn.data(), 49u) == 0);

    /* Corrupt pad bit raw[103] -> adds 1 error */
    setDeintSoft(103u, 255u);
    errs = ysf_vd2DecodeAmbe(softAdv, ambeOut);
    REQUIRE(errs == 3u);
    REQUIRE(memcmp(ambeOut, ambeIn.data(), 49u) == 0);
}

TEST_CASE("YSF VD1 72-bit ambeFr and VFR 144-bit imbeFr unpack", "[ysf][vch]")
{
    /* VD1 (DT=0) 72-bit AMBE 3600x2450 unpack */
    auto vd1Bits = makeVd1Pattern(9u);
    uint8_t vd1Soft[72];
    for (size_t i = 0; i < 72u; i++) {
        uint8_t mag = (uint8_t)(40u + (i % 80u));
        vd1Soft[i] = vd1Bits[i] ? (uint8_t)(128u + mag) : (uint8_t)(127u - mag);
    }

    struct ysfSoftBit ambeFr[4][24];
    ysf_vd1UnpackAmbe(vd1Soft, ambeFr);

    auto gotVd1 = extractVd1Bits(ambeFr);
    REQUIRE(gotVd1 == vd1Bits);

    /* Verify exact confidence mapping and zeroing of unused slots */
    for (int i = 0; i < 36; i++) {
        uint8_t s0 = vd1Soft[2 * i];
        uint8_t s1 = vd1Soft[2 * i + 1];
        uint8_t expConf0 = (s0 >= 128u)
            ? (uint8_t)(((uint16_t)(s0 - 128u) * 255u) / 127u)
            : (uint8_t)(((uint16_t)(127u - s0) * 255u) / 127u);
        uint8_t expConf1 = (s1 >= 128u)
            ? (uint8_t)(((uint16_t)(s1 - 128u) * 255u) / 127u)
            : (uint8_t)(((uint16_t)(127u - s1) * 255u) / 127u);
        REQUIRE(ambeFr[kRw[i]][kRx[i]].conf == expConf0);
        REQUIRE(ambeFr[kRy[i]][kRz[i]].conf == expConf1);
    }
    REQUIRE(ambeFr[1][23].bit == 0u);
    REQUIRE(ambeFr[1][23].conf == 0u);
    REQUIRE(ambeFr[2][11].bit == 0u);
    REQUIRE(ambeFr[3][14].bit == 0u);

    /* VFR (DT=3) 144-bit IMBE 7200x4400 unpack */
    std::array<uint8_t, 144> flatExpected;
    auto tx144 = makeImbeTxBits(5u, &flatExpected);
    uint8_t imbeSoft[144];
    for (size_t i = 0; i < 144u; i++)
        imbeSoft[i] = tx144[i] ? 255u : 0u;

    struct ysfSoftBit imbeFr[8][23];
    ysf_vfrUnpackImbe(imbeSoft, imbeFr);

    auto flatGot = flattenImbeSoft(imbeFr);
    REQUIRE(flatGot == flatExpected);

    static const uint8_t len[8] = { 23, 23, 23, 23, 15, 15, 15, 7 };
    for (int u = 0; u < 8; u++) {
        for (int b = 0; b < len[u]; b++)
            REQUIRE(imbeFr[u][b].conf == 255u);
        for (int b = len[u]; b < 23; b++) {
            REQUIRE(imbeFr[u][b].bit == 0u);
            REQUIRE(imbeFr[u][b].conf == 0u);
        }
    }
}

/* =========================================================================
 * End-to-End C4FM Loopback Tests (Mod -> YsfDemod -> YsfLink -> YsfStatus)
 * ========================================================================= */

TEST_CASE("YSF DT=2 (DN) full C4FM loopback: Header + 4 Comm + Term + Status",
          "[ysf][loopback]")
{
    uint8_t csd1[20], csd2[20];
    makeCsd20("ALL", "VK5URD", csd1);
    makeCsd20("VK5RAA", "VK5RBB", csd2);

    struct ysfFich baseFich{};
    baseFich.cs   = 2u;
    baseFich.cm   = YSF_CM_GROUP;
    baseFich.ft   = 3u;
    baseFich.mr   = 2u;
    baseFich.voip = 1u;
    baseFich.dt   = YSF_DT_VD2;
    baseFich.sql  = 1u;
    baseFich.sq   = 27u;

    std::vector<uint8_t> stream;
    std::vector<std::array<char, 49>> expectedAmbe;

    /* Header */
    struct ysfFich fHdr = baseFich;
    fHdr.fi = YSF_FI_HEADER;
    fHdr.fn = 0u;
    appendFrame(stream, buildHeaderOrTermFrame(fHdr, csd1, csd2));

    /* 4 Comm frames (FN=0..3: Dest, Src, Down, Up) + 20 AMBE+2 voice frames */
    const char *shortFields[4] = { "ALL", "VK5URD", "VK5RAA", "VK5RBB" };
    for (uint8_t fn = 0u; fn < 4u; fn++) {
        struct ysfFich fComm = baseFich;
        fComm.fi = YSF_FI_COMM;
        fComm.fn = fn;

        uint8_t dch10[10];
        padCall10(shortFields[fn], dch10);

        std::array<std::array<char, 49>, 5> vch;
        for (size_t b = 0; b < 5u; b++) {
            vch[b] = makeAmbeDPattern((uint8_t)(fn * 5u + b));
            expectedAmbe.push_back(vch[b]);
        }
        appendFrame(stream, buildVd2CommFrame(fComm, dch10, vch));
    }

    /* Terminator */
    struct ysfFich fTerm = baseFich;
    fTerm.fi = YSF_FI_TERM;
    fTerm.fn = 0u;
    appendFrame(stream, buildHeaderOrTermFrame(fTerm, csd1, csd2));

    auto pcm = modulateYsfC4fm(stream);

    YsfHarness h(true);
    h.feed(pcm);

    REQUIRE(ysfDemod_locked(&h.demod));
    REQUIRE_FALSE(ysfDemod_inverted(&h.demod));
    REQUIRE(ysfLink_goodFrames(&h.link) == 6u);
    REQUIRE(ysfLink_badFrames(&h.link) == 0u);
    REQUIRE(h.starts.size() == 1u);
    REQUIRE(h.ends.size() == 1u);
    REQUIRE(std::string(h.starts[0].dst) == "ALL");
    REQUIRE(std::string(h.starts[0].src) == "VK5URD");
    REQUIRE(std::string(h.starts[0].down) == "VK5RAA");
    REQUIRE(std::string(h.starts[0].up) == "VK5RBB");
    REQUIRE(h.starts[0].dgId == 27u);
    REQUIRE(h.starts[0].dt == YSF_DT_VD2);
    REQUIRE(h.starts[0].voip);
    REQUIRE(h.vd2Voice.size() == 20u);
    for (size_t i = 0; i < 20u; i++) {
        REQUIRE(h.vd2Errs[i] == 0u);
        REQUIRE(h.vd2Voice[i] == expectedAmbe[i]);
    }

    /* Verify YsfStatus snapshot & hang behavior */
    struct ysfStatus st;
    ysf_getStatus(&st);
    REQUIRE(st.locked);
    REQUIRE(st.goodFrames == 6u);
    REQUIRE(st.badFrames == 0u);
    REQUIRE(st.lastDgId == 27u);
    REQUIRE(st.lastDt == YSF_DT_VD2);
    REQUIRE(st.tunedHz == 439125000u);
    REQUIRE_FALSE(st.current.active);
    REQUIRE(st.nRecent >= 1u);
    REQUIRE(std::string(st.recent[0].call.src) == "VK5URD");
    REQUIRE(std::string(st.recent[0].call.dst) == "ALL");

    /* Within 3000 ms hang window -> shown; past 3000 ms -> NULL */
    const struct ysfStatusCall *shown = ysf_shownCall(&st, st.recent[0].last + 500);
    REQUIRE(shown != nullptr);
    REQUIRE(std::string(shown->call.src) == "VK5URD");
    REQUIRE(ysf_shownCall(&st, st.recent[0].last + YSF_STATUS_HANG_MS) == nullptr);

    /* Manual stop hides hanging call immediately */
    ysf_statusCallEnd(st.recent[0].last + 500, true);
    ysf_getStatus(&st);
    REQUIRE(ysf_shownCall(&st, st.recent[0].last + 500) == nullptr);
}

TEST_CASE("YSF DT=3 (VW) full C4FM loopback: Header + 2 Comm (10 IMBE) + Term",
          "[ysf][loopback]")
{
    uint8_t csd1[20], csd2[20];
    makeCsd20("CQ", "W1AW", csd1);
    makeCsd20("W1AW-R", "W1AW-R", csd2);

    struct ysfFich baseFich{};
    baseFich.cs  = 2u;
    baseFich.cm  = YSF_CM_GROUP;
    baseFich.dt  = YSF_DT_VOICE_FR;
    baseFich.sql = 0u;
    baseFich.sq  = 0u;

    std::vector<uint8_t> stream;
    std::vector<std::array<uint8_t, 144>> expectedImbe;

    struct ysfFich fHdr = baseFich;
    fHdr.fi = YSF_FI_HEADER;
    appendFrame(stream, buildHeaderOrTermFrame(fHdr, csd1, csd2));

    for (uint8_t fn = 0u; fn < 2u; fn++) {
        struct ysfFich fComm = baseFich;
        fComm.fi = YSF_FI_COMM;
        fComm.fn = fn;

        std::array<std::array<uint8_t, 144>, 5> txBlock;
        for (size_t b = 0; b < 5u; b++) {
            std::array<uint8_t, 144> flat;
            txBlock[b] = makeImbeTxBits((uint8_t)(fn * 5u + b), &flat);
            expectedImbe.push_back(flat);
        }
        appendFrame(stream, buildVfrCommFrame(fComm, txBlock));
    }

    struct ysfFich fTerm = baseFich;
    fTerm.fi = YSF_FI_TERM;
    appendFrame(stream, buildHeaderOrTermFrame(fTerm, csd1, csd2));

    auto pcm = modulateYsfC4fm(stream);

    YsfHarness h(false);
    h.feed(pcm);

    REQUIRE(ysfLink_goodFrames(&h.link) == 4u);
    REQUIRE(ysfLink_badFrames(&h.link) == 0u);
    REQUIRE(h.starts.size() == 1u);
    REQUIRE(h.ends.size() == 1u);
    REQUIRE(std::string(h.starts[0].src) == "W1AW");
    REQUIRE(std::string(h.starts[0].dst) == "CQ");
    REQUIRE(h.starts[0].dt == YSF_DT_VOICE_FR);
    REQUIRE(h.vfrVoice.size() == 10u);
    for (size_t i = 0; i < 10u; i++)
        REQUIRE(h.vfrVoice[i] == expectedImbe[i]);
}

TEST_CASE("YSF DT=0 (DN1) full C4FM loopback: Header + 2 Comm (10 AMBE) + Term",
          "[ysf][loopback]")
{
    uint8_t csd1[20], csd2[20];
    makeCsd20("ALL", "N0CALL", csd1);
    makeCsd20("K0REP", "K0UP", csd2);

    struct ysfFich baseFich{};
    baseFich.cs  = 2u;
    baseFich.cm  = YSF_CM_GROUP;
    baseFich.ft  = 1u;
    baseFich.dt  = YSF_DT_VD1;
    baseFich.sql = 1u;
    baseFich.sq  = 10u;

    std::vector<uint8_t> stream;
    std::vector<std::array<uint8_t, 72>> expectedVd1;

    struct ysfFich fHdr = baseFich;
    fHdr.fi = YSF_FI_HEADER;
    appendFrame(stream, buildHeaderOrTermFrame(fHdr, csd1, csd2));

    for (uint8_t fn = 0u; fn < 2u; fn++) {
        struct ysfFich fComm = baseFich;
        fComm.fi = YSF_FI_COMM;
        fComm.fn = fn;

        std::array<std::array<uint8_t, 72>, 5> vch;
        for (size_t b = 0; b < 5u; b++) {
            vch[b] = makeVd1Pattern((uint8_t)(fn * 5u + b));
            expectedVd1.push_back(vch[b]);
        }
        const uint8_t *dch20 = (fn == 0u) ? csd1 : csd2;
        appendFrame(stream, buildVd1CommFrame(fComm, dch20, vch));
    }

    struct ysfFich fTerm = baseFich;
    fTerm.fi = YSF_FI_TERM;
    appendFrame(stream, buildHeaderOrTermFrame(fTerm, csd1, csd2));

    auto pcm = modulateYsfC4fm(stream);

    YsfHarness h(false);
    h.feed(pcm);

    REQUIRE(ysfLink_goodFrames(&h.link) == 4u);
    REQUIRE(ysfLink_badFrames(&h.link) == 0u);
    REQUIRE(h.starts.size() == 1u);
    REQUIRE(h.ends.size() == 1u);
    REQUIRE(std::string(h.starts[0].dst) == "ALL");
    REQUIRE(std::string(h.starts[0].src) == "N0CALL");
    REQUIRE(std::string(h.starts[0].down) == "K0REP");
    REQUIRE(std::string(h.starts[0].up) == "K0UP");
    REQUIRE(h.starts[0].dgId == 10u);
    REQUIRE(h.starts[0].dt == YSF_DT_VD1);
    REQUIRE(h.vd1Voice.size() == 10u);
    for (size_t i = 0; i < 10u; i++)
        REQUIRE(h.vd1Voice[i] == expectedVd1[i]);
}

TEST_CASE("YSF C4FM loopback with inverted polarity, DC drift, and AWGN",
          "[ysf][loopback]")
{
    uint8_t csd1[20], csd2[20];
    makeCsd20("ALL", "VK5URD", csd1);
    makeCsd20("VK5RAA", "VK5RAA", csd2);

    struct ysfFich baseFich{};
    baseFich.cs  = 2u;
    baseFich.cm  = YSF_CM_GROUP;
    baseFich.ft  = 3u;
    baseFich.dt  = YSF_DT_VD2;
    baseFich.sql = 1u;
    baseFich.sq  = 5u;

    std::vector<uint8_t> stream;
    struct ysfFich fHdr = baseFich;
    fHdr.fi = YSF_FI_HEADER;
    appendFrame(stream, buildHeaderOrTermFrame(fHdr, csd1, csd2));

    const char *shortFields[4] = { "ALL", "VK5URD", "VK5RAA", "VK5RAA" };
    for (uint8_t fn = 0u; fn < 4u; fn++) {
        struct ysfFich fComm = baseFich;
        fComm.fi = YSF_FI_COMM;
        fComm.fn = fn;

        uint8_t dch10[10];
        padCall10(shortFields[fn], dch10);

        std::array<std::array<char, 49>, 5> vch;
        for (size_t b = 0; b < 5u; b++)
            vch[b] = makeAmbeDPattern((uint8_t)(fn * 5u + b));
        appendFrame(stream, buildVd2CommFrame(fComm, dch10, vch));
    }

    struct ysfFich fTerm = baseFich;
    fTerm.fi = YSF_FI_TERM;
    appendFrame(stream, buildHeaderOrTermFrame(fTerm, csd1, csd2));

    /* Inverted polarity (-1.0) + slow DC/CFO wander + AWGN */
    auto pcm = modulateYsfC4fm(stream, 15000.0, true, 2500.0, -1800.0, 900.0,
                               1200u, 1200u, 99u);

    YsfHarness h(false);
    h.feed(pcm);

    REQUIRE(ysfDemod_locked(&h.demod));
    REQUIRE(ysfDemod_inverted(&h.demod));
    REQUIRE(ysfLink_goodFrames(&h.link) == 6u);
    REQUIRE(ysfLink_badFrames(&h.link) == 0u);
    REQUIRE(h.starts.size() == 1u);
    REQUIRE(h.ends.size() == 1u);
    REQUIRE(std::string(h.starts[0].src) == "VK5URD");
    REQUIRE(std::string(h.starts[0].dst) == "ALL");
    REQUIRE(h.starts[0].dgId == 5u);
    REQUIRE(h.vd2Voice.size() == 20u);
}

TEST_CASE("YSF DG-ID filter accept (0 and exact match) and reject (mismatch)",
          "[ysf][filter]")
{
    uint8_t csd1[20], csd2[20];
    makeCsd20("ALL", "VK5URD", csd1);
    makeCsd20("VK5RAA", "VK5RAA", csd2);

    struct ysfFich baseFich{};
    baseFich.cs  = 2u;
    baseFich.cm  = YSF_CM_GROUP;
    baseFich.dt  = YSF_DT_VD2;
    baseFich.sql = 1u;
    baseFich.sq  = 42u;

    std::vector<uint8_t> stream;
    struct ysfFich fHdr = baseFich;
    fHdr.fi = YSF_FI_HEADER;
    appendFrame(stream, buildHeaderOrTermFrame(fHdr, csd1, csd2));

    uint8_t dch10[10];
    padCall10("ALL", dch10);
    std::array<std::array<char, 49>, 5> vch;
    for (size_t b = 0; b < 5u; b++)
        vch[b] = makeAmbeDPattern((uint8_t)b);

    struct ysfFich fComm = baseFich;
    fComm.fi = YSF_FI_COMM;
    fComm.fn = 0u;
    appendFrame(stream, buildVd2CommFrame(fComm, dch10, vch));

    struct ysfFich fTerm = baseFich;
    fTerm.fi = YSF_FI_TERM;
    appendFrame(stream, buildHeaderOrTermFrame(fTerm, csd1, csd2));

    auto pcm = modulateYsfC4fm(stream);

    /* Filter = 0 (Any / open squelch) -> accept */
    {
        YsfHarness h(false);
        ysfLink_setDgIdFilter(&h.link, 0u);
        h.feed(pcm);
        REQUIRE(ysfLink_goodFrames(&h.link) == 3u);
        REQUIRE(h.starts.size() == 1u);
        REQUIRE(h.ends.size() == 1u);
        REQUIRE(h.vd2Voice.size() == 5u);
        REQUIRE(h.fichAccepted.size() == 3u);
        REQUIRE(h.fichAccepted[0]);
    }

    /* Filter = 42 (exact match) -> accept */
    {
        YsfHarness h(false);
        ysfLink_setDgIdFilter(&h.link, 42u);
        h.feed(pcm);
        REQUIRE(ysfLink_goodFrames(&h.link) == 3u);
        REQUIRE(h.starts.size() == 1u);
        REQUIRE(h.ends.size() == 1u);
        REQUIRE(h.vd2Voice.size() == 5u);
        REQUIRE(h.fichAccepted.size() == 3u);
        REQUIRE(h.fichAccepted[0]);
    }

    /* Filter = 15 (mismatch) -> reject call & voice, still count good FICH */
    {
        YsfHarness h(false);
        ysfLink_setDgIdFilter(&h.link, 15u);
        h.feed(pcm);
        REQUIRE(ysfLink_goodFrames(&h.link) == 3u);
        REQUIRE(ysfLink_badFrames(&h.link) == 0u);
        REQUIRE(h.starts.empty());
        REQUIRE(h.ends.empty());
        REQUIRE(h.vd2Voice.empty());
        REQUIRE(h.fichAccepted.size() == 3u);
        for (bool acc : h.fichAccepted)
            REQUIRE_FALSE(acc);
    }

    /* YsfStatus filter & skip helpers */
    struct ysfFilter fSet = { 42u };
    struct ysfFilter fGot = { 0u };
    ysf_setFilter(&fSet);
    ysf_getFilter(&fGot);
    REQUIRE(fGot.dgIdFilter == 42u);

    struct ysfFilter fOob = { 120u };
    ysf_setFilter(&fOob);
    ysf_getFilter(&fGot);
    REQUIRE(fGot.dgIdFilter == 0u);

    REQUIRE_FALSE(ysf_takeSkip());
    ysf_requestSkip();
    REQUIRE(ysf_takeSkip());
    REQUIRE_FALSE(ysf_takeSkip());

    /* Verify callStopped prevents stale updates from resurrecting active,
     * and ysf_statusCallStart clears both callStopped and skipRequested. */
    struct ysfCallInfo c1{};
    strcpy(c1.src, "W1AW");
    strcpy(c1.dst, "ALL");
    c1.dt = YSF_DT_VD2;
    c1.dgId = 12u;

    ysf_statusReset(439125000u);
    REQUIRE_FALSE(ysf_statusActive());
    ysf_statusCallStart(&c1, 1000);
    REQUIRE(ysf_statusActive());
    REQUIRE_FALSE(ysf_statusCallStopped());

    /* Manual stop archives call, sets callStopped + skipRequested */
    ysf_statusCallEnd(1500, true);
    REQUIRE_FALSE(ysf_statusActive());
    REQUIRE(ysf_statusCallStopped());
    REQUIRE(ysf_statusRecentCount() >= 1u);

    /* Stale update must not resurrect active while callStopped */
    ysf_statusCallUpdate(&c1, 1600);
    REQUIRE_FALSE(ysf_statusActive());
    REQUIRE(ysf_takeSkip());
    REQUIRE_FALSE(ysf_takeSkip());

    /* New call clears callStopped and any stale skipRequested */
    ysf_requestSkip();
    ysf_statusCallStart(&c1, 2000);
    REQUIRE(ysf_statusActive());
    REQUIRE_FALSE(ysf_statusCallStopped());
    REQUIRE_FALSE(ysf_takeSkip());

    /* Natural call end clears active and does not set skipRequested */
    ysf_statusCallEnd(2500, false);
    REQUIRE_FALSE(ysf_statusActive());
    REQUIRE_FALSE(ysf_statusCallStopped());
    REQUIRE_FALSE(ysf_takeSkip());
}

TEST_CASE("YSF call timeout via ysfLink_tick after 1200 ms", "[ysf][timeout]")
{
    uint8_t csd1[20], csd2[20];
    makeCsd20("ALL", "VK5URD", csd1);
    makeCsd20("VK5RAA", "VK5RAA", csd2);

    struct ysfFich fHdr{};
    fHdr.fi  = YSF_FI_HEADER;
    fHdr.cs  = 2u;
    fHdr.cm  = YSF_CM_GROUP;
    fHdr.dt  = YSF_DT_VD2;
    fHdr.sql = 0u;
    fHdr.sq  = 0u;

    struct ysfFich fComm = fHdr;
    fComm.fi = YSF_FI_COMM;
    fComm.fn = 0u;

    uint8_t dch10[10];
    padCall10("ALL", dch10);
    std::array<std::array<char, 49>, 5> vch;
    for (size_t b = 0; b < 5u; b++)
        vch[b] = makeAmbeDPattern((uint8_t)b);

    /* Send Header + 1 Comm frame without a Terminator */
    std::vector<uint8_t> stream;
    appendFrame(stream, buildHeaderOrTermFrame(fHdr, csd1, csd2));
    appendFrame(stream, buildVd2CommFrame(fComm, dch10, vch));

    auto pcm = modulateYsfC4fm(stream);

    YsfHarness h(false);
    h.nowMs = 1000;
    h.feed(pcm);

    /* Header processed at 1000 ms, Comm at 1100 ms -> lastFrameMs == 1100 */
    REQUIRE(h.starts.size() == 1u);
    REQUIRE(h.ends.empty());
    REQUIRE(h.link.call.active);
    REQUIRE(h.link.lastFrameMs == 1100);

    /* 1199 ms after last frame: still active */
    ysfLink_tick(&h.link, 1100 + YSF_CALL_TIMEOUT_MS - 1);
    REQUIRE(h.link.call.active);
    REQUIRE(h.ends.empty());

    /* Exactly 1200 ms after last frame: expires and fires onCallEnd */
    ysfLink_tick(&h.link, 1100 + YSF_CALL_TIMEOUT_MS);
    REQUIRE_FALSE(h.link.call.active);
    REQUIRE(h.ends.size() == 1u);
    REQUIRE(std::string(h.ends[0].src) == "VK5URD");

    /* Subsequent ticks are no-ops */
    ysfLink_tick(&h.link, 1100 + YSF_CALL_TIMEOUT_MS + 5000);
    REQUIRE(h.ends.size() == 1u);
}

/* =========================================================================
 * TX Frame Builders & C4FM Modulator -> RX Demodulator Loopback Tests
 * ========================================================================= */

TEST_CASE("YSF TX setting helpers and AMBE+2 silence vector", "[ysf][tx]")
{
    REQUIRE(ysfTx_dgId(0u) == 0u);
    REQUIRE(ysfTx_dgId(42u) == 42u);
    REQUIRE(ysfTx_dgId(99u) == 99u);
    REQUIRE(ysfTx_dgId(100u) == 0u);
    REQUIRE(ysfTx_dgId(255u) == 0u);

    char call[10];
    ysfTx_callsign(nullptr, call);
    REQUIRE(memcmp(call, "N0CALL    ", 10u) == 0);

    ysfTx_callsign("", call);
    REQUIRE(memcmp(call, "N0CALL    ", 10u) == 0);

    ysfTx_callsign("   ", call);
    REQUIRE(memcmp(call, "N0CALL    ", 10u) == 0);

    ysfTx_callsign("vk5urd", call);
    REQUIRE(memcmp(call, "VK5URD    ", 10u) == 0);

    ysfTx_callsign("w1aw/p", call);
    REQUIRE(memcmp(call, "W1AW/P    ", 10u) == 0);

    ysfTx_callsign("1234567890extra", call);
    REQUIRE(memcmp(call, "1234567890", 10u) == 0);

    char rid[5];
    ysfTx_radioId(nullptr, rid);
    REQUIRE(memcmp(rid, "00001", 5u) == 0);

    ysfTx_radioId("", rid);
    REQUIRE(memcmp(rid, "00001", 5u) == 0);

    ysfTx_radioId("     ", rid);
    REQUIRE(memcmp(rid, "00001", 5u) == 0);

    ysfTx_radioId("a1b2", rid);
    REQUIRE(memcmp(rid, "A1B2 ", 5u) == 0);

    ysfTx_radioId("54321", rid);
    REQUIRE(memcmp(rid, "54321", 5u) == 0);

    ysfTx_radioId("abcde99", rid);
    REQUIRE(memcmp(rid, "ABCDE", 5u) == 0);

    /* Unterminated 6-byte fields: loop MUST stop at i < 6u (no OOB read) */
    const char rawNonAlnum[8] = { '-', '-', '-', '-', '-', '-', 'X', 'Y' };
    ysfTx_radioId(rawNonAlnum, rid);
    REQUIRE(memcmp(rid, "00001", 5u) == 0);

    const char rawPartial[8] = { '-', 'a', '-', '-', '-', '-', 'Z', '9' };
    ysfTx_radioId(rawPartial, rid);
    REQUIRE(memcmp(rid, "A    ", 5u) == 0);

    const char rawFull[8] = { 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H' };
    ysfTx_radioId(rawFull, rid);
    REQUIRE(memcmp(rid, "ABCDE", 5u) == 0);

    /* Valid AMBE+2 2450 silence: b0 = 124 (bits 0, 1, 2, 3, 37 = 1, rest 0) */
    char sil[5][49];
    memset(sil, 0x55, sizeof(sil));
    ysfTx_silence(sil);
    for (size_t f = 0; f < 5u; f++) {
        for (size_t b = 0; b < 49u; b++) {
            bool expectOne = (b == 0u || b == 1u || b == 2u
                              || b == 3u || b == 37u);
            REQUIRE(sil[f][b] == (expectOne ? 1 : 0));
        }
    }
}

namespace
{

void runYsfTxDnLoopback(float outer, bool expectInverted)
{
    struct ysfTxCall call;
    memset(&call, 0, sizeof(call));
    ysfTx_callsign("vk5urd", call.src);
    ysfTx_callsign("ALL", call.dst);
    ysfTx_callsign("vk5raa", call.down);
    ysfTx_callsign("vk5rbb", call.up);
    ysfTx_radioId("r7x9k", call.radioId);
    call.dgId = ysfTx_dgId(27u);

    /* 2 Headers + 6 DN Comm frames (FN 0..5) + 2 Terminators = 10 frames */
    std::vector<std::array<uint8_t, YSF_TX_FRAME_BITS>> frames;
    std::vector<std::array<char, 49>> expectedAmbe;

    for (unsigned h = 0; h < YSF_TX_HEADERS; h++) {
        std::array<uint8_t, YSF_TX_FRAME_BITS> f{};
        ysfTx_headerFrame(f.data(), &call);
        frames.push_back(f);
    }

    for (uint8_t fn = 0; fn < 6u; fn++) {
        char ambe[5][49];
        if (fn == 5u) {
            ysfTx_silence(ambe);
        } else {
            for (size_t b = 0; b < 5u; b++) {
                auto pat = makeAmbeDPattern((uint8_t)(fn * 5u + b));
                memcpy(ambe[b], pat.data(), 49u);
            }
        }
        for (size_t b = 0; b < 5u; b++) {
            std::array<char, 49> copy;
            memcpy(copy.data(), ambe[b], 49u);
            expectedAmbe.push_back(copy);
        }

        std::array<uint8_t, YSF_TX_FRAME_BITS> f{};
        ysfTx_dnFrame(f.data(), &call, fn, ambe);
        frames.push_back(f);
    }

    for (unsigned t = 0; t < YSF_TX_TERMINATORS; t++) {
        std::array<uint8_t, YSF_TX_FRAME_BITS> f{};
        ysfTx_termFrame(f.data(), &call);
        frames.push_back(f);
    }

    /* Modulate via ysfMod_init + ysfMod_half with 25 ms lead-in & tail */
    struct ysfMod mod;
    ysfMod_init(&mod, outer);

    std::vector<int16_t> pcm(1200u, 0);
    std::array<int16_t, YSF_MOD_HALF_SAMPLES> half{};
    for (const auto &f : frames) {
        ysfMod_half(&mod, &f[0], half.data());
        pcm.insert(pcm.end(), half.begin(), half.end());
        ysfMod_half(&mod, &f[480], half.data());
        pcm.insert(pcm.end(), half.begin(), half.end());
    }
    pcm.insert(pcm.end(), 1200u, 0);

    /* Demodulate + parse with YsfDemod + YsfLink, and capture Short DCH */
    struct LoopbackCtx {
        YsfHarness harness;
        std::vector<std::pair<uint8_t, std::string>> shortDch;
    } ctx;

    ysfDemod_init(
        &ctx.harness.demod,
        [](const struct ysfDemodFrame *frame, void *arg) {
            auto *c = static_cast<LoopbackCtx *>(arg);
            struct ysfFich fich;
            if (ysf_fichDecode(&frame->softBits[YSF_SYNC_DIBITS * 2u], &fich)
                && fich.fi == YSF_FI_COMM && fich.dt == YSF_DT_VD2) {
                const uint8_t *pay = &frame->softBits[(YSF_SYNC_DIBITS
                                                       + YSF_FICH_DIBITS) * 2u];
                uint8_t dchSoft[200];
                for (size_t b = 0; b < 5u; b++)
                    memcpy(dchSoft + b * 40u, pay + b * 144u, 40u);
                uint8_t dch10[10];
                if (ysf_dchShortDecode(dchSoft, dch10)) {
                    c->shortDch.emplace_back(
                        fich.fn,
                        std::string(reinterpret_cast<const char *>(dch10), 10u));
                }
            }
            ysfLink_frame(&c->harness.link, frame, c->harness.nowMs);
            c->harness.nowMs += 100;
        },
        &ctx);

    ctx.harness.feed(pcm);

    REQUIRE(ysfDemod_locked(&ctx.harness.demod));
    REQUIRE(ysfDemod_inverted(&ctx.harness.demod) == expectInverted);
    REQUIRE(ysfDemod_symbolError(&ctx.harness.demod) < 25u);

    REQUIRE(ysfLink_goodFrames(&ctx.harness.link) == 10u);
    REQUIRE(ysfLink_badFrames(&ctx.harness.link) == 0u);
    REQUIRE(ctx.harness.fichs.size() == 10u);

    /* Verify FICH fields across Header, DN Comm (FN 0..5), Terminator */
    for (size_t i = 0; i < 2u; i++) {
        REQUIRE(ctx.harness.fichs[i].fi == YSF_FI_HEADER);
        REQUIRE(ctx.harness.fichs[i].cm == YSF_CM_GROUP);
        REQUIRE(ctx.harness.fichs[i].dt == YSF_DT_VD2);
        REQUIRE(ctx.harness.fichs[i].fn == 0u);
        REQUIRE(ctx.harness.fichs[i].ft == 5u);
        REQUIRE(ctx.harness.fichs[i].mr == 0u);
        REQUIRE(ctx.harness.fichs[i].sql == 0u);
        REQUIRE(ctx.harness.fichs[i].sq == 27u);
    }
    for (size_t i = 0; i < 6u; i++) {
        const auto &f = ctx.harness.fichs[2u + i];
        REQUIRE(f.fi == YSF_FI_COMM);
        REQUIRE(f.cm == YSF_CM_GROUP);
        REQUIRE(f.dt == YSF_DT_VD2);
        REQUIRE(f.fn == (uint8_t)i);
        REQUIRE(f.ft == 5u);
        REQUIRE(f.mr == 0u);
        REQUIRE(f.sql == 0u);
        REQUIRE(f.sq == 27u);
    }
    for (size_t i = 0; i < 2u; i++) {
        const auto &f = ctx.harness.fichs[8u + i];
        REQUIRE(f.fi == YSF_FI_TERM);
        REQUIRE(f.cm == YSF_CM_GROUP);
        REQUIRE(f.dt == YSF_DT_VD2);
        REQUIRE(f.fn == 0u);
        REQUIRE(f.ft == 5u);
        REQUIRE(f.mr == 0u);
        REQUIRE(f.sql == 0u);
        REQUIRE(f.sq == 27u);
    }

    /* Verify call metadata decoded by YsfLink */
    REQUIRE(ctx.harness.starts.size() == 1u);
    REQUIRE(ctx.harness.ends.size() == 1u);
    REQUIRE(std::string(ctx.harness.starts[0].src) == "VK5URD");
    REQUIRE(std::string(ctx.harness.starts[0].dst) == "ALL");
    REQUIRE(std::string(ctx.harness.starts[0].down) == "VK5RAA");
    REQUIRE(std::string(ctx.harness.starts[0].up) == "VK5RBB");
    REQUIRE(ctx.harness.starts[0].dgId == 27u);
    REQUIRE(ctx.harness.starts[0].dt == YSF_DT_VD2);
    REQUIRE(ctx.harness.starts[0].cm == YSF_CM_GROUP);
    REQUIRE(ctx.harness.starts[0].mr == 0u);
    REQUIRE(std::string(ctx.harness.ends[0].src) == "VK5URD");
    REQUIRE(std::string(ctx.harness.ends[0].dst) == "ALL");

    /* Verify all 30 AMBE+2 49-bit voice frames with 0 bit errors */
    REQUIRE(ctx.harness.vd2Voice.size() == expectedAmbe.size());
    REQUIRE(ctx.harness.vd2Errs.size() == expectedAmbe.size());
    for (size_t i = 0; i < expectedAmbe.size(); i++) {
        REQUIRE(ctx.harness.vd2Errs[i] == 0u);
        REQUIRE(memcmp(ctx.harness.vd2Voice[i].data(),
                       expectedAmbe[i].data(), 49u) == 0);
    }

    /* Verify Short DCH slices FN=0..5 including FN=5 Rem4 Radio ID */
    REQUIRE(ctx.shortDch.size() == 6u);
    REQUIRE(ctx.shortDch[0].first == 0u);
    REQUIRE(ctx.shortDch[0].second == "ALL       ");
    REQUIRE(ctx.shortDch[1].first == 1u);
    REQUIRE(ctx.shortDch[1].second == "VK5URD    ");
    REQUIRE(ctx.shortDch[2].first == 2u);
    REQUIRE(ctx.shortDch[2].second == "VK5RAA    ");
    REQUIRE(ctx.shortDch[3].first == 3u);
    REQUIRE(ctx.shortDch[3].second == "VK5RBB    ");
    REQUIRE(ctx.shortDch[4].first == 4u);
    REQUIRE(ctx.shortDch[4].second == "          ");
    REQUIRE(ctx.shortDch[5].first == 5u);
    REQUIRE(ctx.shortDch[5].second == "     R7X9K");
}

} // namespace

TEST_CASE("YSF TX DN (DT=2) full loopback: normal polarity",
          "[ysf][tx][loopback]")
{
    runYsfTxDnLoopback(15000.0f, false);
}

TEST_CASE("YSF TX DN (DT=2) full loopback: inverted polarity (C62 TX)",
          "[ysf][tx][loopback]")
{
    runYsfTxDnLoopback(-15000.0f, true);
}

TEST_CASE("YSF TX DN late-entry Short DCH recovery and default DG-ID 00",
          "[ysf][tx][loopback]")
{
    struct ysfTxCall call;
    memset(&call, 0, sizeof(call));
    ysfTx_callsign("W1AW", call.src);
    ysfTx_callsign("ALL", call.dst);
    memset(call.down, ' ', 10u);
    memset(call.up, ' ', 10u);
    ysfTx_radioId("", call.radioId);
    call.dgId = ysfTx_dgId(0u);

    char sil[5][49];
    ysfTx_silence(sil);

    struct ysfMod mod;
    ysfMod_init(&mod, 15000.0f);

    std::vector<int16_t> pcm(1200u, 0);
    std::array<int16_t, YSF_MOD_HALF_SAMPLES> half{};

    /* Start directly at DN Comm FN=0..5 (no Header) + Terminator */
    for (uint8_t fn = 0; fn < 6u; fn++) {
        uint8_t bits[YSF_TX_FRAME_BITS];
        ysfTx_dnFrame(bits, &call, fn, sil);
        ysfMod_half(&mod, &bits[0], half.data());
        pcm.insert(pcm.end(), half.begin(), half.end());
        ysfMod_half(&mod, &bits[480], half.data());
        pcm.insert(pcm.end(), half.begin(), half.end());
    }
    {
        uint8_t bits[YSF_TX_FRAME_BITS];
        ysfTx_termFrame(bits, &call);
        ysfMod_half(&mod, &bits[0], half.data());
        pcm.insert(pcm.end(), half.begin(), half.end());
        ysfMod_half(&mod, &bits[480], half.data());
        pcm.insert(pcm.end(), half.begin(), half.end());
    }
    pcm.insert(pcm.end(), 1200u, 0);

    struct LateCtx {
        YsfHarness harness;
        std::string fn5Rem;
    } ctx;

    ysfDemod_init(
        &ctx.harness.demod,
        [](const struct ysfDemodFrame *frame, void *arg) {
            auto *c = static_cast<LateCtx *>(arg);
            struct ysfFich fich;
            if (ysf_fichDecode(&frame->softBits[YSF_SYNC_DIBITS * 2u], &fich)
                && fich.fi == YSF_FI_COMM && fich.fn == 5u) {
                const uint8_t *pay = &frame->softBits[(YSF_SYNC_DIBITS
                                                       + YSF_FICH_DIBITS) * 2u];
                uint8_t dchSoft[200];
                for (size_t b = 0; b < 5u; b++)
                    memcpy(dchSoft + b * 40u, pay + b * 144u, 40u);
                uint8_t dch10[10];
                if (ysf_dchShortDecode(dchSoft, dch10))
                    c->fn5Rem.assign(reinterpret_cast<const char *>(dch10), 10u);
            }
            ysfLink_frame(&c->harness.link, frame, c->harness.nowMs);
            c->harness.nowMs += 100;
        },
        &ctx);

    ctx.harness.feed(pcm);

    REQUIRE(ysfLink_goodFrames(&ctx.harness.link) == 7u);
    REQUIRE(ysfLink_badFrames(&ctx.harness.link) == 0u);
    REQUIRE(ctx.harness.starts.size() == 1u);
    REQUIRE(ctx.harness.ends.size() == 1u);
    REQUIRE(std::string(ctx.harness.ends[0].dst) == "ALL");
    REQUIRE(std::string(ctx.harness.ends[0].src) == "W1AW");
    REQUIRE(ctx.harness.ends[0].dgId == 0u);
    REQUIRE(ctx.harness.fichs[0].sql == 0u);
    REQUIRE(ctx.harness.fichs[0].sq == 0u);
    REQUIRE(ctx.fn5Rem == "     00001");
    REQUIRE(std::string(ctx.harness.ends[0].radioId) == "00001");
    REQUIRE(ctx.harness.vd2Voice.size() == 30u);
    for (uint8_t e : ctx.harness.vd2Errs)
        REQUIRE(e == 0u);

    /*
     * DG-ID getters: the channel is the only source (VFO = channel), so
     * they take no settings. Unset means RX Any and TX DG-ID 00.
     */
    channel_t ch;
    memset(&ch, 0, sizeof(ch));
    ch.mode = OPMODE_YSF;
    REQUIRE(ysfRx_effectiveDgId(&ch) == 0u);
    REQUIRE(ysfTx_effectiveDgId(&ch) == 0u);
    ch.ysf.rxDgId = 42u;
    REQUIRE(ysfRx_effectiveDgId(&ch) == 42u);
    ch.ysf.rxDgId = 120u; /* out of range -> Any */
    REQUIRE(ysfRx_effectiveDgId(&ch) == 0u);
    ch.ysf.txDgId = 1u; /* 1 -> DG-ID 00 */
    REQUIRE(ysfTx_effectiveDgId(&ch) == 0u);
    ch.ysf.txDgId = 26u; /* 26 -> DG-ID 25 */
    REQUIRE(ysfTx_effectiveDgId(&ch) == 25u);
    ch.ysf.rxDgId = 42u;
    ch.mode = OPMODE_FM;
    REQUIRE(ysfRx_effectiveDgId(&ch) == 0u);
    REQUIRE(ysfTx_effectiveDgId(&ch) == 0u);
    REQUIRE(ysfTx_effectiveDgId(NULL) == 0u);
}
