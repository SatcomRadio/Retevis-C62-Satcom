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
#include <vector>
#include "protocols/P25/P25Demod.h"
#include "protocols/P25/P25Fec.h"
#include "protocols/P25/P25Link.h"
#include "protocols/P25/P25Status.h"
#include "protocols/P25/P25Trunk.h"
#include "protocols/P25/P25Tx.h"
#include "protocols/DMR/DmrTx.h"
#include "protocols/NXDN/NxdnTx.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace
{

constexpr uint64_t FRAME_SYNC = 0x5575F5FF77FFULL;

void appendBits(std::vector<uint8_t> &bits, uint64_t val, int width)
{
    for (int i = width - 1; i >= 0; i--)
        bits.push_back((uint8_t)((val >> i) & 1ULL));
}

void bytesToHex(const uint8_t *bytes, size_t nBytes, uint8_t *hex)
{
    size_t bitLen = nBytes * 8u;
    size_t nHex = bitLen / 6u;
    for (size_t h = 0; h < nHex; h++) {
        uint8_t sym = 0u;
        for (size_t b = 0; b < 6u; b++) {
            size_t pos = h * 6u + b;
            uint8_t bit = (uint8_t)((bytes[pos / 8u] >> (7u - (pos % 8u)))
                                    & 1u);
            sym = (uint8_t)((sym << 1) | bit);
        }
        hex[h] = sym;
    }
}

std::vector<uint8_t> bitsToDibits(const std::vector<uint8_t> &bits)
{
    std::vector<uint8_t> out;
    out.reserve(bits.size() / 2u);
    for (size_t i = 0; i + 1u < bits.size(); i += 2u)
        out.push_back((uint8_t)(((bits[i] & 1u) << 1) | (bits[i + 1u] & 1u)));
    return out;
}

std::vector<uint8_t> packWireFrame(uint16_t nac, uint8_t duid,
                                   const std::vector<uint8_t> &payloadDibits,
                                   uint8_t statusDibit = 1u)
{
    std::vector<uint8_t> data;
    data.reserve(56u + payloadDibits.size() + 35u);

    for (int i = 0; i < 24; i++)
        data.push_back((uint8_t)((FRAME_SYNC >> (46 - 2 * i)) & 3ULL));

    uint16_t data16 = (uint16_t)(((nac & 0x0FFFu) << 4) | (duid & 0x0Fu));
    uint64_t cw63 = p25_bchEncode(data16);
    uint8_t bit63 = (duid == P25_DUID_LDU1 || duid == P25_DUID_LDU2) ? 1u : 0u;
    uint64_t nid64 = (cw63 << 1) | (uint64_t)bit63;
    for (int i = 0; i < 32; i++)
        data.push_back((uint8_t)((nid64 >> (62 - 2 * i)) & 3ULL));

    data.insert(data.end(), payloadDibits.begin(), payloadDibits.end());
    size_t rem = data.size() % 35u;
    if (rem != 0u)
        data.insert(data.end(), 35u - rem, 0u);

    std::vector<uint8_t> wire;
    wire.reserve((data.size() / 35u) * 36u);
    for (size_t i = 0; i < data.size(); i += 35u) {
        wire.insert(wire.end(), data.begin() + (ptrdiff_t)i,
                    data.begin() + (ptrdiff_t)(i + 35u));
        wire.push_back((uint8_t)(statusDibit & 3u));
    }
    return wire;
}

std::vector<uint8_t> buildHduFrame(uint16_t nac, uint16_t tgid, uint8_t algId,
                                   uint16_t keyId, uint8_t mfid = 0x00u,
                                   uint8_t statusDibit = 1u)
{
    uint8_t hdu[15];
    memset(hdu, 0, sizeof(hdu));
    if (p25_algid_is_enc(algId)) {
        for (int i = 0; i < 9; i++)
            hdu[i] = (uint8_t)(0x11u * (uint8_t)(i + 1));
    }
    hdu[9]  = mfid;
    hdu[10] = algId;
    hdu[11] = (uint8_t)(keyId >> 8);
    hdu[12] = (uint8_t)(keyId & 0xFFu);
    hdu[13] = (uint8_t)(tgid >> 8);
    hdu[14] = (uint8_t)(tgid & 0xFFu);

    uint8_t rs[36];
    bytesToHex(hdu, 15u, rs);
    p25_rsEncode(rs, 36, 20);

    std::vector<uint8_t> bits;
    bits.reserve(36u * 18u);
    for (int i = 0; i < 36; i++)
        appendBits(bits, p25_golay18Encode(rs[i]), 18);

    return packWireFrame(nac, P25_DUID_HDU, bitsToDibits(bits), statusDibit);
}

std::array<uint8_t, 144> makeImbeFrame(uint8_t tag,
                                       std::array<uint8_t, 144> *flatOut)
{
    std::array<uint8_t, 144> flat;
    for (size_t j = 0; j < 144u; j++) {
        uint8_t v = (uint8_t)((j * 7u + (size_t)tag * 13u + 5u) & 1u);
        flat[j] = v;
    }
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

std::array<uint8_t, 144> flattenImbeSoft(const struct p25SoftBit fr[8][23])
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

std::vector<uint8_t> assembleLduPayload(
    const std::array<std::array<uint8_t, 144>, 9> &imbe,
    const uint8_t rs24[24], uint8_t lsd0, uint8_t lsd1)
{
    std::vector<uint8_t> hamBits;
    hamBits.reserve(240u);
    for (int i = 0; i < 24; i++)
        appendBits(hamBits, p25_hamming10Encode(rs24[i]), 10);

    std::vector<uint8_t> bits;
    bits.reserve(1568u);
    bits.insert(bits.end(), imbe[0].begin(), imbe[0].end());
    bits.insert(bits.end(), imbe[1].begin(), imbe[1].end());
    for (int g = 0; g < 6; g++) {
        bits.insert(bits.end(), hamBits.begin() + g * 40,
                    hamBits.begin() + (g + 1) * 40);
        bits.insert(bits.end(), imbe[(size_t)(g + 2)].begin(),
                    imbe[(size_t)(g + 2)].end());
    }
    appendBits(bits, p25_cyclic16Encode(lsd0), 16);
    appendBits(bits, p25_cyclic16Encode(lsd1), 16);
    bits.insert(bits.end(), imbe[8].begin(), imbe[8].end());
    return bitsToDibits(bits);
}

void buildGroupLc(uint8_t lc[9], uint16_t tgid, uint32_t rid, uint8_t opts,
                  uint8_t mfid = 0x00u)
{
    lc[0] = 0x00u;
    lc[1] = mfid;
    lc[2] = opts;
    lc[3] = 0x00u;
    lc[4] = (uint8_t)(tgid >> 8);
    lc[5] = (uint8_t)(tgid & 0xFFu);
    lc[6] = (uint8_t)((rid >> 16) & 0xFFu);
    lc[7] = (uint8_t)((rid >> 8) & 0xFFu);
    lc[8] = (uint8_t)(rid & 0xFFu);
}

void buildUuLc(uint8_t lc[9], uint32_t dst, uint32_t src, uint8_t opts,
               uint8_t mfid = 0x00u)
{
    lc[0] = 0x03u;
    lc[1] = mfid;
    lc[2] = opts;
    lc[3] = (uint8_t)((dst >> 16) & 0xFFu);
    lc[4] = (uint8_t)((dst >> 8) & 0xFFu);
    lc[5] = (uint8_t)(dst & 0xFFu);
    lc[6] = (uint8_t)((src >> 16) & 0xFFu);
    lc[7] = (uint8_t)((src >> 8) & 0xFFu);
    lc[8] = (uint8_t)(src & 0xFFu);
}

std::vector<uint8_t> buildLdu1Frame(
    uint16_t nac, const uint8_t lc[9],
    const std::array<std::array<uint8_t, 144>, 9> &imbe,
    uint8_t lsd0 = 0x12u, uint8_t lsd1 = 0x34u, uint8_t statusDibit = 1u)
{
    uint8_t rs[24];
    bytesToHex(lc, 9u, rs);
    p25_rsEncode(rs, 24, 12);
    return packWireFrame(nac, P25_DUID_LDU1,
                         assembleLduPayload(imbe, rs, lsd0, lsd1), statusDibit);
}

std::vector<uint8_t> buildLdu2Frame(
    uint16_t nac, uint8_t algId, uint16_t keyId,
    const std::array<std::array<uint8_t, 144>, 9> &imbe,
    uint8_t lsd0 = 0x56u, uint8_t lsd1 = 0x78u, uint8_t statusDibit = 1u)
{
    uint8_t ess[12];
    memset(ess, 0, sizeof(ess));
    if (p25_algid_is_enc(algId)) {
        for (int i = 0; i < 9; i++)
            ess[i] = (uint8_t)(0xA0u + (uint8_t)i);
    }
    ess[9]  = algId;
    ess[10] = (uint8_t)(keyId >> 8);
    ess[11] = (uint8_t)(keyId & 0xFFu);

    uint8_t rs[24];
    bytesToHex(ess, 12u, rs);
    p25_rsEncode(rs, 24, 16);
    return packWireFrame(nac, P25_DUID_LDU2,
                         assembleLduPayload(imbe, rs, lsd0, lsd1), statusDibit);
}

std::vector<uint8_t> buildTduFrame(uint16_t nac, uint8_t statusDibit = 3u)
{
    return packWireFrame(nac, P25_DUID_TDU, {}, statusDibit);
}

std::vector<uint8_t> buildTdulpFrame(uint16_t nac, const uint8_t lc[9],
                                     uint8_t statusDibit = 3u)
{
    uint8_t rs[24];
    bytesToHex(lc, 9u, rs);
    p25_rsEncode(rs, 24, 12);

    std::vector<uint8_t> bits;
    bits.reserve(12u * 24u);
    for (int i = 0; i < 24; i += 2) {
        uint16_t w12 = (uint16_t)(((uint16_t)rs[i] << 6) | rs[i + 1]);
        appendBits(bits, p25_golay24Encode(w12), 24);
    }
    return packWireFrame(nac, P25_DUID_TDULC, bitsToDibits(bits), statusDibit);
}

std::vector<uint8_t> buildTsduFrame(
    uint16_t nac, const std::vector<std::array<uint8_t, 10>> &blocks,
    uint8_t statusDibit = 3u)
{
    std::vector<uint8_t> payload;
    payload.reserve(blocks.size() * 98u);
    for (size_t i = 0; i < blocks.size(); i++) {
        uint8_t blk[12];
        memcpy(blk, blocks[i].data(), 10u);
        blk[0] = (uint8_t)((blk[0] & 0x7Fu)
                           | ((i + 1u == blocks.size()) ? 0x80u : 0x00u));
        uint16_t crc = p25_crc16(blk, 10u);
        blk[10] = (uint8_t)(crc >> 8);
        blk[11] = (uint8_t)(crc & 0xFFu);
        uint8_t wire98[98];
        p25_trellisEncode(blk, wire98);
        payload.insert(payload.end(), wire98, wire98 + 98);
    }
    return packWireFrame(nac, P25_DUID_TSDU, payload, statusDibit);
}

std::vector<uint8_t> buildAmbtPduFrame(uint16_t nac,
                                       const uint8_t hdr10[10],
                                       const std::vector<uint8_t> &rawData,
                                       uint8_t nBlocks,
                                       uint8_t statusDibit = 3u)
{
    uint8_t hdr[12];
    memcpy(hdr, hdr10, 10u);
    uint16_t hcrc = p25_crc16(hdr, 10u);
    hdr[10] = (uint8_t)(hcrc >> 8);
    hdr[11] = (uint8_t)(hcrc & 0xFFu);

    size_t totalBytes = (size_t)nBlocks * 12u;
    std::vector<uint8_t> data(totalBytes, 0u);
    size_t copyLen = std::min(rawData.size(), totalBytes - 4u);
    memcpy(data.data(), rawData.data(), copyLen);

    uint32_t crc32 = p25_crc32(data.data(), totalBytes - 4u);
    data[totalBytes - 4u] = (uint8_t)(crc32 >> 24);
    data[totalBytes - 3u] = (uint8_t)((crc32 >> 16) & 0xFFu);
    data[totalBytes - 2u] = (uint8_t)((crc32 >> 8) & 0xFFu);
    data[totalBytes - 1u] = (uint8_t)(crc32 & 0xFFu);

    std::vector<uint8_t> payload;
    payload.reserve(((size_t)nBlocks + 1u) * 98u);
    uint8_t wire98[98];
    p25_trellisEncode(hdr, wire98);
    payload.insert(payload.end(), wire98, wire98 + 98);
    for (uint8_t b = 0; b < nBlocks; b++) {
        p25_trellisEncode(&data[(size_t)b * 12u], wire98);
        payload.insert(payload.end(), wire98, wire98 + 98);
    }
    return packWireFrame(nac, P25_DUID_PDU, payload, statusDibit);
}

/*
 * TIA-102.BAAA C4FM TX pulse-shaping FIR at 48 kHz (10 samples/symbol):
 * H_tx(f) = H_RC(f; alpha=0.2) * (pi*f*T / sin(pi*f*T)), 101-tap Hann window.
 */
const std::vector<double> &c4fmTxTaps()
{
    static std::vector<double> taps;
    if (!taps.empty())
        return taps;

    const int nTaps = 101;
    const int half = nTaps / 2;
    const int nFft = 512;
    const double fs = 48000.0;
    const double T = 1.0 / 4800.0;
    const double alpha = 0.2;
    const double f1 = (1.0 - alpha) / (2.0 * T);
    const double f2 = (1.0 + alpha) / (2.0 * T);

    std::vector<double> H(nFft, 0.0);
    for (int k = 0; k < nFft; k++) {
        double f = (k <= nFft / 2) ? ((double)k * fs / (double)nFft)
                                   : ((double)(k - nFft) * fs / (double)nFft);
        double af = std::fabs(f);
        double hrc = 0.0;
        if (af <= f1) {
            hrc = 1.0;
        } else if (af < f2) {
            hrc = 0.5 * (1.0 + std::cos((M_PI * T / alpha) * (af - f1)));
        }
        double invSinc = 1.0;
        if (af > 0.0 && af < f2) {
            double x = M_PI * af * T;
            invSinc = x / std::sin(x);
        }
        H[(size_t)k] = hrc * invSinc;
    }

    taps.resize(nTaps, 0.0);
    double sum = 0.0;
    for (int n = 0; n < nTaps; n++) {
        int m = n - half;
        double acc = 0.0;
        for (int k = 0; k < nFft; k++) {
            double ang = 2.0 * M_PI * (double)k * (double)m / (double)nFft;
            acc += H[(size_t)k] * std::cos(ang);
        }
        double w = 0.5 * (1.0 - std::cos(2.0 * M_PI * (double)n
                                         / (double)(nTaps - 1)));
        taps[(size_t)n] = (acc / (double)nFft) * w;
        sum += taps[(size_t)n];
    }

    /* Normalize so sum(h) == 10 (unit gain at symbol instants) */
    for (size_t n = 0; n < taps.size(); n++)
        taps[n] *= 10.0 / sum;

    return taps;
}

std::vector<int16_t> modulateC4fm(const std::vector<uint8_t> &dibits,
                                  double amp = 15000.0, bool invert = false,
                                  double dcStart = 0.0, double dcEnd = 0.0,
                                  double noiseStd = 0.0, size_t lead = 1200u,
                                  size_t tail = 1200u, unsigned seed = 7u)
{
    const auto &h = c4fmTxTaps();
    const int half = (int)(h.size() / 2u);
    const size_t total = lead + dibits.size() * 10u + tail;

    std::vector<double> imp(total, 0.0);
    for (size_t i = 0; i < dibits.size(); i++)
        imp[lead + i * 10u] = (double)p25_dibitToLevel(dibits[i]);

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

struct LinkCapture {
    struct p25Link link;
    std::vector<struct p25Event> events;
    std::vector<std::array<uint8_t, 144>> imbeFrames;

    LinkCapture()
    {
        p25Link_init(
            &link,
            [](const struct p25Event *ev, void *ctx) {
                auto *c = static_cast<LinkCapture *>(ctx);
                c->events.push_back(*ev);
            },
            [](const struct p25SoftBit fr[8][23], void *ctx) {
                auto *c = static_cast<LinkCapture *>(ctx);
                c->imbeFrames.push_back(flattenImbeSoft(fr));
            },
            this);
    }

    void feed(const std::vector<int16_t> &pcm)
    {
        for (size_t i = 0; i < pcm.size(); i += 1440u) {
            size_t n = std::min<size_t>(1440u, pcm.size() - i);
            p25Link_feed(&link, &pcm[i], n);
        }
    }

    int countEvents(enum p25EventType type) const
    {
        int n = 0;
        for (const auto &ev : events) {
            if (ev.type == type)
                n++;
        }
        return n;
    }

    const struct p25Event *findEvent(enum p25EventType type,
                                     int index = 0) const
    {
        int seen = 0;
        for (const auto &ev : events) {
            if (ev.type == type) {
                if (seen == index)
                    return &ev;
                seen++;
            }
        }
        return nullptr;
    }
};

/* Helpers for building 12-byte TSBKs (CRC-16 populated) */
void finalizeTsbk(uint8_t b[12])
{
    uint16_t crc = p25_crc16(b, 10u);
    b[10] = (uint8_t)(crc >> 8);
    b[11] = (uint8_t)(crc & 0xFFu);
}

void makeIdenUp(uint8_t b[12], uint8_t id, uint32_t baseHz, uint32_t spacingHz,
                int32_t txOffsetHz)
{
    memset(b, 0, 12u);
    uint16_t spRaw = (uint16_t)(spacingHz / 125u);
    uint32_t baseRaw = baseHz / 5u;
    bool pos = (txOffsetHz >= 0);
    uint32_t mag = (uint32_t)((pos ? txOffsetHz : -txOffsetHz) / 250000);

    b[0] = 0x3Du;
    b[1] = 0x00u;
    b[2] = (uint8_t)((id << 4) | 0x05u);
    b[3] = (uint8_t)((pos ? 0x04u : 0x00u) | ((mag >> 6) & 0x03u));
    b[4] = (uint8_t)(((mag & 0x3Fu) << 2) | ((spRaw >> 8) & 0x03u));
    b[5] = (uint8_t)(spRaw & 0xFFu);
    b[6] = (uint8_t)((baseRaw >> 24) & 0xFFu);
    b[7] = (uint8_t)((baseRaw >> 16) & 0xFFu);
    b[8] = (uint8_t)((baseRaw >> 8) & 0xFFu);
    b[9] = (uint8_t)(baseRaw & 0xFFu);
    finalizeTsbk(b);
}

void makeIdenUpVuOrTdma(uint8_t b[12], uint8_t op, uint8_t id,
                        uint8_t chanType, uint32_t baseHz, uint32_t spacingHz,
                        int32_t txOffsetSteps = 0)
{
    memset(b, 0, 12u);
    uint16_t spRaw = (uint16_t)(spacingHz / 125u);
    uint32_t baseRaw = baseHz / 5u;
    bool pos = (txOffsetSteps >= 0);
    uint32_t mag = (uint32_t)(pos ? txOffsetSteps : -txOffsetSteps) & 0x1FFFu;

    b[0] = op;
    b[1] = 0x00u;
    b[2] = (uint8_t)((id << 4) | (chanType & 0x0Fu));
    b[3] = (uint8_t)((pos ? 0x80u : 0x00u) | ((mag >> 6) & 0x7Fu));
    b[4] = (uint8_t)(((mag & 0x3Fu) << 2) | ((spRaw >> 8) & 0x03u));
    b[5] = (uint8_t)(spRaw & 0xFFu);
    b[6] = (uint8_t)((baseRaw >> 24) & 0xFFu);
    b[7] = (uint8_t)((baseRaw >> 16) & 0xFFu);
    b[8] = (uint8_t)((baseRaw >> 8) & 0xFFu);
    b[9] = (uint8_t)(baseRaw & 0xFFu);
    finalizeTsbk(b);
}

void makeGrpGrant(uint8_t b[12], uint16_t ch, uint16_t tg, uint32_t rid,
                  uint8_t opts = 0x00u)
{
    memset(b, 0, 12u);
    b[0] = 0x00u;
    b[1] = 0x00u;
    b[2] = opts;
    b[3] = (uint8_t)(ch >> 8);
    b[4] = (uint8_t)(ch & 0xFFu);
    b[5] = (uint8_t)(tg >> 8);
    b[6] = (uint8_t)(tg & 0xFFu);
    b[7] = (uint8_t)((rid >> 16) & 0xFFu);
    b[8] = (uint8_t)((rid >> 8) & 0xFFu);
    b[9] = (uint8_t)(rid & 0xFFu);
    finalizeTsbk(b);
}

void makeGrpGrantUpdt(uint8_t b[12], uint16_t ch1, uint16_t tg1,
                      uint16_t ch2 = 0u, uint16_t tg2 = 0u)
{
    memset(b, 0, 12u);
    b[0] = 0x02u;
    b[1] = 0x00u;
    b[2] = (uint8_t)(ch1 >> 8);
    b[3] = (uint8_t)(ch1 & 0xFFu);
    b[4] = (uint8_t)(tg1 >> 8);
    b[5] = (uint8_t)(tg1 & 0xFFu);
    b[6] = (uint8_t)(ch2 >> 8);
    b[7] = (uint8_t)(ch2 & 0xFFu);
    b[8] = (uint8_t)(tg2 >> 8);
    b[9] = (uint8_t)(tg2 & 0xFFu);
    finalizeTsbk(b);
}

void makeUuGrant(uint8_t b[12], uint16_t ch, uint32_t targetRid,
                 uint32_t sourceRid)
{
    memset(b, 0, 12u);
    b[0] = 0x04u;
    b[1] = 0x00u;
    b[2] = (uint8_t)(ch >> 8);
    b[3] = (uint8_t)(ch & 0xFFu);
    b[4] = (uint8_t)((targetRid >> 16) & 0xFFu);
    b[5] = (uint8_t)((targetRid >> 8) & 0xFFu);
    b[6] = (uint8_t)(targetRid & 0xFFu);
    b[7] = (uint8_t)((sourceRid >> 16) & 0xFFu);
    b[8] = (uint8_t)((sourceRid >> 8) & 0xFFu);
    b[9] = (uint8_t)(sourceRid & 0xFFu);
    finalizeTsbk(b);
}

void makeNetSts(uint8_t b[12], uint32_t wacn, uint16_t sysId, uint16_t ccCh)
{
    memset(b, 0, 12u);
    b[0] = 0x3Bu;
    b[1] = 0x00u;
    b[3] = (uint8_t)((wacn >> 12) & 0xFFu);
    b[4] = (uint8_t)((wacn >> 4) & 0xFFu);
    b[5] = (uint8_t)(((wacn & 0x0Fu) << 4) | ((sysId >> 8) & 0x0Fu));
    b[6] = (uint8_t)(sysId & 0xFFu);
    b[7] = (uint8_t)(ccCh >> 8);
    b[8] = (uint8_t)(ccCh & 0xFFu);
    b[9] = 0x70u;
    finalizeTsbk(b);
}

void makeRfssSts(uint8_t b[12], uint16_t sysId, uint8_t rfssId, uint8_t siteId,
                 uint16_t ccCh)
{
    memset(b, 0, 12u);
    b[0] = 0x3Au;
    b[1] = 0x00u;
    b[3] = (uint8_t)((sysId >> 8) & 0x0Fu);
    b[4] = (uint8_t)(sysId & 0xFFu);
    b[5] = rfssId;
    b[6] = siteId;
    b[7] = (uint8_t)(ccCh >> 8);
    b[8] = (uint8_t)(ccCh & 0xFFu);
    b[9] = 0x70u;
    finalizeTsbk(b);
}

void makeAdjSts(uint8_t b[12], uint16_t sysId, uint8_t rfssId, uint8_t siteId,
                uint16_t ch, uint8_t srv = 0x70u)
{
    memset(b, 0, 12u);
    b[0] = 0x3Cu;
    b[1] = 0x00u;
    b[3] = (uint8_t)((sysId >> 8) & 0x0Fu);
    b[4] = (uint8_t)(sysId & 0xFFu);
    b[5] = rfssId;
    b[6] = siteId;
    b[7] = (uint8_t)(ch >> 8);
    b[8] = (uint8_t)(ch & 0xFFu);
    b[9] = srv;
    finalizeTsbk(b);
}

void makeSccb(uint8_t b[12], uint8_t rfssId, uint8_t siteId, uint16_t ch1,
              uint16_t ch2)
{
    memset(b, 0, 12u);
    b[0] = 0x39u;
    b[1] = 0x00u;
    b[2] = rfssId;
    b[3] = siteId;
    b[4] = (uint8_t)(ch1 >> 8);
    b[5] = (uint8_t)(ch1 & 0xFFu);
    b[6] = 0x70u;
    b[7] = (uint8_t)(ch2 >> 8);
    b[8] = (uint8_t)(ch2 & 0xFFu);
    b[9] = 0x70u;
    finalizeTsbk(b);
}

void makeSccbExp(uint8_t b[12], uint8_t rfssId, uint8_t siteId, uint16_t chTx,
                 uint16_t chRx)
{
    memset(b, 0, 12u);
    b[0] = 0x29u;
    b[1] = 0x00u;
    b[2] = rfssId;
    b[3] = siteId;
    b[4] = (uint8_t)(chTx >> 8);
    b[5] = (uint8_t)(chTx & 0xFFu);
    b[6] = (uint8_t)(chRx >> 8);
    b[7] = (uint8_t)(chRx & 0xFFu);
    b[8] = (uint8_t)(chRx & 0xFFu);
    b[9] = 0x70u;
    finalizeTsbk(b);
}

bool ccListHas(const struct p25Trunk &t, uint32_t hz)
{
    for (uint8_t i = 0; i < t.nCcs; i++) {
        if (t.ccList[i] == hz)
            return true;
    }
    return false;
}

int popcount64(uint64_t v)
{
    int c = 0;
    while (v != 0ULL) {
        v &= v - 1ULL;
        c++;
    }
    return c;
}

} // namespace

/* =========================================================================
 * FEC Unit Tests
 * ========================================================================= */

TEST_CASE("P25 GF(64) exp, log, mul, div, and inv identities", "[p25][fec]")
{
    REQUIRE(p25_gf64Exp[0] == 1u);
    REQUIRE(p25_gf64Exp[1] == 2u);
    REQUIRE(p25_gf64Exp[126] == p25_gf64Exp[0]);
    REQUIRE(p25_gf64Exp[127] == p25_gf64Exp[1]);

    for (uint8_t i = 0; i < 63u; i++) {
        REQUIRE(p25_gf64Exp[i] == p25_gf64Exp[i + 63u]);
        REQUIRE(p25_gf64Log[p25_gf64Exp[i]] == i);
    }
    for (uint8_t x = 1; x < 64u; x++) {
        REQUIRE(p25_gf64Exp[p25_gf64Log[x]] == x);
        REQUIRE(p25_gf64Mul(x, 0u) == 0u);
        REQUIRE(p25_gf64Mul(0u, x) == 0u);
        REQUIRE(p25_gf64Mul(x, 1u) == x);
        REQUIRE(p25_gf64Mul(x, p25_gf64Inv(x)) == 1u);
        REQUIRE(p25_gf64Div(x, 0u) == 0u);
    }
    REQUIRE(p25_gf64Inv(0u) == 0u);

    for (uint8_t a = 0; a < 64u; a++) {
        for (uint8_t b = 1; b < 64u; b++) {
            uint8_t prod = p25_gf64Mul(a, b);
            REQUIRE(prod == p25_gf64Mul(b, a));
            REQUIRE(p25_gf64Div(prod, b) == a);
            REQUIRE(p25_gf64Div(a, b) == p25_gf64Mul(a, p25_gf64Inv(b)));
        }
    }

    /* Distributivity and associativity spot-check */
    for (uint8_t a = 1; a < 64u; a += 7u) {
        for (uint8_t b = 1; b < 64u; b += 9u) {
            for (uint8_t c = 1; c < 64u; c += 11u) {
                uint8_t lhs = p25_gf64Mul(a, (uint8_t)(b ^ c));
                uint8_t rhs = (uint8_t)(p25_gf64Mul(a, b) ^ p25_gf64Mul(a, c));
                REQUIRE(lhs == rhs);
                REQUIRE(p25_gf64Mul(p25_gf64Mul(a, b), c)
                        == p25_gf64Mul(a, p25_gf64Mul(b, c)));
            }
        }
    }
}

TEST_CASE("P25 BCH(63,16,23) corrects 0..11 errors, ignores bit 63, rejects 12",
          "[p25][fec]")
{
    std::mt19937 rng(101);
    const uint16_t words[] = { 0x0000u, 0xFFFFu, 0x2930u, 0x2935u,
                               0x293Au, 0x2937u, 0x1234u, 0xA55Au };

    for (uint16_t data : words) {
        uint64_t cw = p25_bchEncode(data);
        REQUIRE((cw >> 63) == 0ULL);
        REQUIRE((uint16_t)((cw >> 47) & 0xFFFFu) == data);

        /* Bit 63 ignored whether 0 or 1 */
        uint16_t out = 0u;
        REQUIRE(p25_bchDecode(cw, &out) == 0);
        REQUIRE(out == data);
        out = 0u;
        REQUIRE(p25_bchDecode(cw | (1ULL << 63), &out) == 0);
        REQUIRE(out == data);

        /* Correct 1..11 random bit errors in bits 0..62 */
        std::vector<int> pos(63);
        for (int i = 0; i < 63; i++)
            pos[(size_t)i] = i;

        for (int nErr = 1; nErr <= 11; nErr++) {
            std::shuffle(pos.begin(), pos.end(), rng);
            uint64_t bad = cw | (((nErr & 1) != 0) ? (1ULL << 63) : 0ULL);
            for (int e = 0; e < nErr; e++)
                bad ^= (1ULL << pos[(size_t)e]);

            out = 0u;
            int got = p25_bchDecode(bad, &out);
            REQUIRE(got == nErr);
            REQUIRE(out == data);
        }
    }

    /* 12-bit error rejection: verify deterministic 12-bit patterns reject */
    uint64_t cw = p25_bchEncode(0x2935u);
    int rejected = 0;
    for (int shift = 0; shift < 40; shift += 4) {
        uint64_t mask = 0xFFFULL << shift;
        uint16_t out = 0u;
        if (p25_bchDecode(cw ^ mask, &out) < 0)
            rejected++;
    }
    REQUIRE(rejected >= 8);
}

TEST_CASE("P25 Golay(24,12,8) and Golay(18,6,8) error correction and rejection",
          "[p25][fec]")
{
    std::mt19937 rng(202);
    const uint16_t data12List[] = { 0x000u, 0x001u, 0x293u,
                                    0x555u, 0xAAAu, 0xFFFu };

    for (uint16_t d12 : data12List) {
        uint32_t cw = p25_golay24Encode(d12);
        REQUIRE((popcount64(cw) % 4) == 0);

        uint16_t out = 0u;
        REQUIRE(p25_golay24Decode(cw, &out) == 0);
        REQUIRE(out == d12);

        /* All 24 single-bit errors */
        for (int b = 0; b < 24; b++) {
            REQUIRE(p25_golay24Decode(cw ^ (1u << b), &out) == 1);
            REQUIRE(out == d12);
        }

        /* Cover all 4 decoder branches for 2- and 3-bit errors */
        const uint32_t masks3[] = {
            (1u << 0) | (1u << 4) | (1u << 11),  /* 3 parity */
            (1u << 12) | (1u << 2) | (1u << 9),  /* 1 data + 2 parity */
            (1u << 13) | (1u << 18) | (1u << 23),/* 3 data */
            (1u << 5) | (1u << 14) | (1u << 20), /* 1 parity + 2 data */
        };
        for (uint32_t m : masks3) {
            REQUIRE(p25_golay24Decode(cw ^ m, &out) == 3);
            REQUIRE(out == d12);
        }

        /* 4-bit errors MUST always be rejected (d_min = 8) */
        std::vector<int> pos(24);
        for (int i = 0; i < 24; i++)
            pos[(size_t)i] = i;
        for (int trial = 0; trial < 20; trial++) {
            std::shuffle(pos.begin(), pos.end(), rng);
            uint32_t m4 = (1u << pos[0]) | (1u << pos[1]) | (1u << pos[2])
                        | (1u << pos[3]);
            REQUIRE(p25_golay24Decode(cw ^ m4, &out) == -1);
        }
    }

    /* Shortened Golay(18,6,8): exhaustive 64 symbols, 0..3 errors, 4 reject */
    for (uint8_t d6 = 0; d6 < 64u; d6++) {
        uint32_t cw18 = p25_golay18Encode(d6);
        uint8_t out6 = 0u;
        REQUIRE(p25_golay18Decode(cw18, &out6) == 0);
        REQUIRE(out6 == d6);

        for (int b = 0; b < 18; b++) {
            REQUIRE(p25_golay18Decode(cw18 ^ (1u << b), &out6) == 1);
            REQUIRE(out6 == d6);
        }

        uint32_t m3 = (1u << 0) | (1u << 9) | (1u << 17);
        REQUIRE(p25_golay18Decode(cw18 ^ m3, &out6) == 3);
        REQUIRE(out6 == d6);

        uint32_t m4 = (1u << 1) | (1u << 6) | (1u << 12) | (1u << 16);
        REQUIRE(p25_golay18Decode(cw18 ^ m4, &out6) == -1);
    }

    /* Subspace check: valid Golay(24,12) codeword with d12 >= 64 rejected */
    uint32_t outOfSub = p25_golay24Encode(0x040u);
    uint8_t out6 = 0u;
    REQUIRE(p25_golay18Decode(outOfSub & 0x3FFFFu, &out6) == -1);
}

TEST_CASE("P25 Hamming(10,6,3) and Cyclic(16,8,5) coding", "[p25][fec]")
{
    /* Exhaustive Hamming(10,6,3) single-bit correction */
    for (uint8_t d6 = 0; d6 < 64u; d6++) {
        uint16_t cw = p25_hamming10Encode(d6);
        uint8_t out = 0u;
        REQUIRE(p25_hamming10Decode(cw, &out) == 0);
        REQUIRE(out == d6);

        for (int b = 0; b < 10; b++) {
            REQUIRE(p25_hamming10Decode((uint16_t)(cw ^ (1u << b)), &out) == 1);
            REQUIRE(out == d6);
        }

        /* 2-bit parity flips generating uncorrectable syndromes -> erasure */
        const uint16_t uncorr[] = { 0x05u, 0x06u, 0x09u, 0x0Au, 0x0Fu };
        for (uint16_t m : uncorr)
            REQUIRE(p25_hamming10Decode((uint16_t)(cw ^ m), &out) == -1);
    }

    /* Cyclic(16,8,5): minimum distance = 5 and 0..2 bit correction */
    int minWeight = 16;
    for (unsigned d8 = 1u; d8 < 256u; d8++) {
        int w = popcount64(p25_cyclic16Encode((uint8_t)d8));
        if (w < minWeight)
            minWeight = w;
    }
    REQUIRE(minWeight == 5);

    const uint8_t bytes[] = { 0x00u, 0x01u, 0x5Au, 0xA5u, 0xFFu };
    for (uint8_t d8 : bytes) {
        uint16_t cw = p25_cyclic16Encode(d8);
        uint8_t out = 0u;
        REQUIRE(p25_cyclic16Decode(cw, &out) == 0);
        REQUIRE(out == d8);

        for (int i = 0; i < 16; i++) {
            REQUIRE(p25_cyclic16Decode((uint16_t)(cw ^ (1u << i)), &out) == 1);
            REQUIRE(out == d8);
            for (int j = i + 1; j < 16; j++) {
                uint16_t bad = (uint16_t)(cw ^ (1u << i) ^ (1u << j));
                REQUIRE(p25_cyclic16Decode(bad, &out) == 2);
                REQUIRE(out == d8);
            }
        }
    }
}

TEST_CASE("P25 Reed-Solomon RS(36,20), RS(24,12), RS(24,16) over GF(64)",
          "[p25][fec]")
{
    struct RsCfg {
        int n;
        int k;
    } cfgs[] = {
        { 36, 20 },
        { 24, 12 },
        { 24, 16 },
    };

    std::mt19937 rng(303);

    for (const auto &cfg : cfgs) {
        const int n = cfg.n;
        const int k = cfg.k;
        const int nsym = n - k;
        const int tMax = nsym / 2;

        std::vector<uint8_t> orig((size_t)n, 0u);
        for (int i = 0; i < k; i++)
            orig[(size_t)i] = (uint8_t)((i * 11 + 5) & 0x3F);
        p25_rsEncode(orig.data(), n, k);

        /* Clean decode */
        std::vector<uint8_t> work = orig;
        REQUIRE(p25_rsDecode(work.data(), n, k, nullptr, 0) == 0);
        REQUIRE(work == orig);

        std::vector<uint8_t> idx((size_t)n);
        for (int i = 0; i < n; i++)
            idx[(size_t)i] = (uint8_t)i;

        /* Error-only up to tMax */
        for (int e = 1; e <= tMax; e++) {
            std::shuffle(idx.begin(), idx.end(), rng);
            work = orig;
            for (int j = 0; j < e; j++) {
                uint8_t delta = (uint8_t)(1u + (rng() % 63u));
                work[idx[(size_t)j]] ^= delta;
            }
            REQUIRE(p25_rsDecode(work.data(), n, k, nullptr, 0) == e);
            REQUIRE(work == orig);
        }

        /* Pure-erasure up to nsym */
        std::shuffle(idx.begin(), idx.end(), rng);
        work = orig;
        for (int j = 0; j < nsym; j++)
            work[idx[(size_t)j]] ^= (uint8_t)(1u + (rng() % 63u));
        REQUIRE(p25_rsDecode(work.data(), n, k, idx.data(), nsym) == nsym);
        REQUIRE(work == orig);

        /* Mixed errors + erasures satisfying 2*e + v <= nsym */
        for (int v = 2; v <= nsym - 2; v += 2) {
            int e = (nsym - v) / 2;
            std::shuffle(idx.begin(), idx.end(), rng);
            work = orig;
            for (int j = 0; j < v + e; j++)
                work[idx[(size_t)j]] ^= (uint8_t)(1u + (rng() % 63u));
            REQUIRE(p25_rsDecode(work.data(), n, k, idx.data(), v) == v + e);
            REQUIRE(work == orig);
        }

        /* Over-capacity rejection: e > tMax, v > nsym, 2*e + v > nsym */
        std::shuffle(idx.begin(), idx.end(), rng);
        work = orig;
        for (int j = 0; j < tMax + 1; j++)
            work[idx[(size_t)j]] ^= (uint8_t)(1u + (rng() % 63u));
        std::vector<uint8_t> snap = work;
        REQUIRE(p25_rsDecode(work.data(), n, k, nullptr, 0) == -1);
        REQUIRE(work == snap);

        work = orig;
        for (int j = 0; j < nsym + 1; j++)
            work[idx[(size_t)j]] ^= 0x15u;
        REQUIRE(p25_rsDecode(work.data(), n, k, idx.data(), nsym + 1) == -1);

        int vOver = 4;
        int eOver = (nsym - vOver) / 2 + 1;
        work = orig;
        for (int j = 0; j < vOver + eOver; j++)
            work[idx[(size_t)j]] ^= (uint8_t)(1u + (rng() % 63u));
        REQUIRE(p25_rsDecode(work.data(), n, k, idx.data(), vOver) == -1);
    }
}

TEST_CASE("P25 CRC-16, CRC-32, and 1/2-rate Trellis hard + soft Viterbi",
          "[p25][fec]")
{
    const uint8_t checkStr[] = "123456789";
    REQUIRE(p25_crc16(checkStr, 0u) == 0xFFFFu);
    REQUIRE(p25_crc16(checkStr, 9u) == 0xCE3Cu);

    const uint8_t sampleTsbk[10] = { 0x80u, 0x00u, 0x00u, 0x01u, 0x00u,
                                     0x04u, 0x00u, 0x01u, 0xE2u, 0x40u };
    REQUIRE(p25_crc16(sampleTsbk, 10u) == 0x2388u);

    uint8_t flipped[10];
    memcpy(flipped, sampleTsbk, 10u);
    flipped[4] ^= 0x08u;
    REQUIRE(p25_crc16(flipped, 10u) != 0x2388u);

    REQUIRE(p25_crc32(checkStr, 0u) == 0xFFFFFFFFu);
    REQUIRE(p25_crc32(checkStr, 9u) == 0x765E7680u);

    /* 1/2-rate Trellis encode + hard/soft Viterbi round-trip */
    std::mt19937 rng(404);
    for (int trial = 0; trial < 20; trial++) {
        uint8_t in12[12];
        for (int i = 0; i < 12; i++)
            in12[i] = (uint8_t)rng();

        uint8_t wire[98];
        p25_trellisEncode(in12, wire);

        uint8_t outHard[12];
        REQUIRE(p25_trellisDecodeHard(wire, outHard));
        REQUIRE(memcmp(in12, outHard, 12u) == 0);

        /* Hard Viterbi corrects an isolated dibit error */
        uint8_t noisyWire[98];
        memcpy(noisyWire, wire, 98u);
        noisyWire[17] ^= 1u;
        REQUIRE(p25_trellisDecodeHard(noisyWire, outHard));
        REQUIRE(memcmp(in12, outHard, 12u) == 0);

        /* Soft Viterbi handles Gaussian noise across all 98 symbols */
        float syms[98];
        std::normal_distribution<float> g(0.0f, 0.12f);
        for (int k = 0; k < 98; k++)
            syms[k] = p25_dibitToLevel(wire[k]) + g(rng);

        uint8_t outSoft[12];
        REQUIRE(p25_trellisDecodeSoft(syms, outSoft));
        REQUIRE(memcmp(in12, outSoft, 12u) == 0);

        /* Soft Viterbi recovers 3 well-separated weak/ambiguous symbols */
        for (int k = 0; k < 98; k++)
            syms[k] = p25_dibitToLevel(wire[k]);
        syms[0]  = 0.0f; /* trellis step 0  */
        syms[10] = 0.0f; /* trellis step 20 */
        syms[20] = 0.0f; /* trellis step 40 */
        REQUIRE(p25_trellisDecodeSoft(syms, outSoft));
        REQUIRE(memcmp(in12, outSoft, 12u) == 0);
    }
}

TEST_CASE("P25 TIA-102.BAAA external known-answer vectors (BCH and RS)",
          "[p25][fec]")
{
    /*
     * Independent GF(64) multiplication modulo x^6 + x + 1 (0x43), NOT using
     * P25Fec.c's tables or helpers.
     */
    auto gfMul = [](uint8_t a, uint8_t b) -> uint8_t {
        uint8_t r = 0u;
        for (int i = 0; i < 6; i++) {
            if ((b & 1u) != 0u)
                r ^= a;
            uint8_t hi = (uint8_t)(a & 0x20u);
            a = (uint8_t)((a << 1) & 0x3Fu);
            if (hi != 0u)
                a ^= 0x03u;
            b >>= 1;
        }
        return r;
    };

    auto gfPow = [&](uint8_t base, int exp) -> uint8_t {
        uint8_t r = 1u;
        for (int i = 0; i < exp; i++)
            r = gfMul(r, base);
        return r;
    };

    /*
     * TIA-102.BAAA §7.3 BCH(63,16,23) generator polynomial in octal:
     * g(x) = 6331141367235453_8 (0xCD930BDD3B2B).
     */
    constexpr uint64_t kBchGenOct = 06331141367235453ULL;
    REQUIRE(kBchGenOct == 0xCD930BDD3B2BULL);

    struct BchVec {
        uint16_t nid;
        uint64_t expectedCw;
    } const bchVecs[] = {
        { 0x0001u, 0x0000CD930BDD3B2BULL },
        { 0x2930u, 0x1498079DAEFC00E1ULL }, /* NAC 0x293, HDU  */
        { 0x2935u, 0x149AAAF796329A1BULL }, /* NAC 0x293, LDU1 */
        { 0x293Au, 0x149D5D49DF613515ULL }, /* NAC 0x293, LDU2 */
        { 0x2937u, 0x149BFC428A55D766ULL }, /* NAC 0x293, TSDU */
        { 0xFFFFu, 0x7FFFFFFFFFFFFFFFULL },
    };

    for (const auto &v : bchVecs) {
        uint64_t cw = p25_bchEncode(v.nid);
        REQUIRE(cw == v.expectedCw);

        /* Verify independent polynomial division by TIA-102.BAAA g(x) */
        uint64_t rem = cw;
        for (int i = 62; i >= 47; i--) {
            if (((rem >> i) & 1ULL) != 0ULL)
                rem ^= kBchGenOct << (i - 47);
        }
        REQUIRE(rem == 0ULL);

        /* Verify all 22 consecutive BCH roots alpha^1..alpha^22 in GF(64) */
        for (int j = 1; j <= 22; j++) {
            uint8_t aj = gfPow(2u, j);
            uint8_t s = 0u;
            for (int i = 62; i >= 0; i--)
                s = (uint8_t)(gfMul(s, aj) ^ (uint8_t)((cw >> i) & 1ULL));
            REQUIRE(s == 0u);
        }

        uint16_t dec = 0u;
        REQUIRE(p25_bchDecode(cw, &dec) == 0);
        REQUIRE(dec == v.nid);
    }

    /*
     * TIA-102.BAAA Reed-Solomon over GF(64) with primitive poly x^6 + x + 1:
     * every encoded RS(36,20), RS(24,12), and RS(24,16) codeword must vanish
     * at all consecutive roots alpha^1 .. alpha^(n-k), evaluated independently
     * of P25Fec.c.
     */
    struct RsSpec {
        int n;
        int k;
    } const specs[] = {
        { 36, 20 },
        { 24, 12 },
        { 24, 16 },
    };

    for (const auto &sp : specs) {
        std::vector<uint8_t> cw((size_t)sp.n, 0u);
        for (int i = 0; i < sp.k; i++)
            cw[(size_t)i] = (uint8_t)((i * 5 + 3) & 0x3F);

        p25_rsEncode(cw.data(), sp.n, sp.k);

        int nsym = sp.n - sp.k;
        for (int j = 1; j <= nsym; j++) {
            uint8_t aj = gfPow(2u, j);
            uint8_t eval = 0u;
            for (int i = 0; i < sp.n; i++)
                eval = (uint8_t)(gfMul(eval, aj) ^ cw[(size_t)i]);
            REQUIRE(eval == 0u);
        }

        /* Perturbing one symbol breaks the root check (sanity check) */
        cw[0] ^= 1u;
        uint8_t evalBad = 0u;
        uint8_t a1 = gfPow(2u, 1);
        for (int i = 0; i < sp.n; i++)
            evalBad = (uint8_t)(gfMul(evalBad, a1) ^ cw[(size_t)i]);
        REQUIRE(evalBad != 0u);
    }
}

/* =========================================================================
 * Demod & Link Unit Tests
 * ========================================================================= */

TEST_CASE("P25 Link framing, 36-dibit status alignment, ALGID, and IMBE",
          "[p25][link]")
{
    REQUIRE(p25_algid_is_enc(0x00u));
    REQUIRE_FALSE(p25_algid_is_enc(0x80u));
    REQUIRE(p25_algid_is_enc(0x81u));
    REQUIRE(p25_algid_is_enc(0x84u));
    REQUIRE(p25_algid_is_enc(0xAAu));

    auto feedWireDirect = [](LinkCapture &cap,
                             const std::vector<uint8_t> &wire) {
        REQUIRE((wire.size() % 36u) == 0u);
        p25Link_onSync(&cap.link);
        enum p25DemodAction lastAct = P25_DEMOD_CONTINUE;
        for (size_t i = 24u; i < wire.size(); i++) {
            uint8_t d = wire[i];
            lastAct = p25Link_feedSymbol(&cap.link, d, p25_dibitToLevel(d),
                                         255u, 255u);
            if (i + 1u < wire.size())
                REQUIRE(lastAct == P25_DEMOD_CONTINUE);
        }
        REQUIRE(lastAct == P25_DEMOD_FRAME_DONE);
    };

    std::array<std::array<uint8_t, 144>, 9> imbe1Tx, imbe2Tx;
    std::array<std::array<uint8_t, 144>, 9> imbe1Flat, imbe2Flat;
    for (size_t f = 0; f < 9u; f++) {
        imbe1Tx[f] = makeImbeFrame((uint8_t)f, &imbe1Flat[f]);
        imbe2Tx[f] = makeImbeFrame((uint8_t)(f + 9u), &imbe2Flat[f]);
    }

    uint8_t lc[9];
    buildGroupLc(lc, 1024u, 123456u, 0x00u);

    auto hdu = buildHduFrame(0x293u, 1024u, 0x80u, 0u, 0u, 2u);
    auto ldu1 = buildLdu1Frame(0x293u, lc, imbe1Tx, 0xABu, 0xCDu, 1u);
    auto ldu2 = buildLdu2Frame(0x293u, 0x80u, 0u, imbe2Tx, 0x55u, 0xAAu, 3u);
    auto tdu = buildTduFrame(0x293u, 0u);
    auto tdulc = buildTdulpFrame(0x293u, lc, 2u);

    REQUIRE(hdu.size() == 396u);
    REQUIRE(ldu1.size() == 864u);
    REQUIRE(ldu2.size() == 864u);
    REQUIRE(tdu.size() == 72u);
    REQUIRE(tdulc.size() == 216u);

    LinkCapture cap;
    feedWireDirect(cap, hdu);
    feedWireDirect(cap, ldu1);
    REQUIRE(cap.link.lsdValid);
    REQUIRE(cap.link.lsd[0] == 0xABu);
    REQUIRE(cap.link.lsd[1] == 0xCDu);
    feedWireDirect(cap, ldu2);
    REQUIRE(cap.link.lsdValid);
    REQUIRE(cap.link.lsd[0] == 0x55u);
    REQUIRE(cap.link.lsd[1] == 0xAAu);
    feedWireDirect(cap, tdu);

    REQUIRE(cap.imbeFrames.size() == 18u);
    for (size_t f = 0; f < 9u; f++) {
        REQUIRE(cap.imbeFrames[f] == imbe1Flat[f]);
        REQUIRE(cap.imbeFrames[9u + f] == imbe2Flat[f]);
    }

    /* Late entry on UU LDU1 without prior HDU */
    LinkCapture lateCap;
    uint8_t uuLc[9];
    buildUuLc(uuLc, 654321u, 111222u, 0x80u);
    feedWireDirect(lateCap, buildLdu1Frame(0x123u, uuLc, imbe1Tx));
    const auto *evLc = lateCap.findEvent(P25_EV_LC);
    REQUIRE(evLc != nullptr);
    REQUIRE(evLc->call.lateEntry);
    REQUIRE_FALSE(evLc->call.group);
    REQUIRE(evLc->call.dst == 654321u);
    REQUIRE(evLc->call.src == 111222u);
    REQUIRE(evLc->call.emergency);
}

TEST_CASE("P25 Link encKnown gating on late-entry and HDU calls",
          "[p25][link]")
{
    struct GatedCapture {
        struct p25Link link;
        size_t totalImbe = 0u;
        std::vector<std::array<uint8_t, 144>> forwarded;
        std::vector<bool> seenEncKnown;
        std::vector<bool> seenEncrypted;

        GatedCapture()
        {
            p25Link_init(
                &link, nullptr,
                [](const struct p25SoftBit fr[8][23], void *ctx) {
                    auto *g = static_cast<GatedCapture *>(ctx);
                    g->totalImbe++;
                    g->seenEncKnown.push_back(g->link.call.encKnown);
                    g->seenEncrypted.push_back(g->link.call.encrypted);
                    /* Matches OpMode_P25.cpp voice gate */
                    if (g->link.call.encKnown && !g->link.call.encrypted)
                        g->forwarded.push_back(flattenImbeSoft(fr));
                },
                this);
        }

        void feedWire(const std::vector<uint8_t> &wire)
        {
            REQUIRE((wire.size() % 36u) == 0u);
            p25Link_onSync(&link);
            for (size_t i = 24u; i < wire.size(); i++) {
                uint8_t d = wire[i];
                p25Link_feedSymbol(&link, d, p25_dibitToLevel(d), 255u, 255u);
            }
        }
    };

    std::array<std::array<uint8_t, 144>, 9> imbeTx;
    for (size_t f = 0; f < 9u; f++)
        imbeTx[f] = makeImbeFrame((uint8_t)(f + 3u), nullptr);

    /* 1. Late-entry encrypted LDU2 (no HDU): AES-256 (0x84) & ACCORDION */
    for (uint8_t algId : { (uint8_t)0x84u, (uint8_t)0x00u }) {
        GatedCapture cap;
        auto ldu2 = buildLdu2Frame(0x293u, algId, 0x0042u, imbeTx);
        cap.feedWire(ldu2);

        REQUIRE(cap.totalImbe == 9u);
        REQUIRE(cap.forwarded.empty());
        REQUIRE(cap.link.call.encKnown);
        REQUIRE(cap.link.call.encrypted);
        REQUIRE(cap.link.call.algId == algId);
    }

    /* 2. Clear HDU + LDU1: encKnown && !encrypted from VC1 (all 9 forwarded) */
    {
        GatedCapture cap;
        uint8_t lc[9];
        buildGroupLc(lc, 1024u, 123456u, 0x00u);
        cap.feedWire(buildHduFrame(0x293u, 1024u, 0x80u, 0u));
        REQUIRE(cap.link.call.encKnown);
        REQUIRE_FALSE(cap.link.call.encrypted);

        cap.feedWire(buildLdu1Frame(0x293u, lc, imbeTx));
        REQUIRE(cap.totalImbe == 9u);
        REQUIRE(cap.forwarded.size() == 9u);
        for (size_t i = 0; i < 9u; i++) {
            REQUIRE(cap.seenEncKnown[i]);
            REQUIRE_FALSE(cap.seenEncrypted[i]);
        }
    }

    /* 3. Late-entry clear LDU1 (P=0, no HDU): VC1..7 muted, VC8..9 unmuted */
    {
        GatedCapture cap;
        uint8_t lc[9];
        buildGroupLc(lc, 1024u, 123456u, 0x00u);
        cap.feedWire(buildLdu1Frame(0x293u, lc, imbeTx));

        REQUIRE(cap.totalImbe == 9u);
        REQUIRE(cap.forwarded.size() == 2u);
        REQUIRE(cap.link.call.lateEntry);
        REQUIRE(cap.link.call.encKnown);
        REQUIRE_FALSE(cap.link.call.encrypted);
        for (size_t i = 0; i < 7u; i++)
            REQUIRE_FALSE(cap.seenEncKnown[i]);
        for (size_t i = 7u; i < 9u; i++) {
            REQUIRE(cap.seenEncKnown[i]);
            REQUIRE_FALSE(cap.seenEncrypted[i]);
        }
    }
}

TEST_CASE("P25 C4FM 48 kHz baseband voice round-trip (clear and AES, normal "
          "and inverted with DC wander)",
          "[p25][link]")
{
    std::array<std::array<uint8_t, 144>, 9> imbe1Tx, imbe2Tx;
    std::array<std::array<uint8_t, 144>, 9> imbe1Flat, imbe2Flat;
    for (size_t f = 0; f < 9u; f++) {
        imbe1Tx[f] = makeImbeFrame((uint8_t)(f + 1u), &imbe1Flat[f]);
        imbe2Tx[f] = makeImbeFrame((uint8_t)(f + 20u), &imbe2Flat[f]);
    }

    struct Case {
        bool invert;
        double dcStart;
        double dcEnd;
        uint8_t algId;
        uint16_t keyId;
        bool useTdulp;
    } cases[] = {
        { false, 0.0, 0.0, 0x80u, 0x0000u, false },
        { true, 1600.0, -1400.0, 0x80u, 0x0000u, false },
        { false, -900.0, 1100.0, 0x84u, 0x0042u, true },
        { true, 1200.0, 1200.0, 0x84u, 0x0042u, true },
    };

    for (const auto &k : cases) {
        const uint16_t nac = 0x293u;
        const uint16_t tgid = k.algId == 0x80u ? 1024u : 2048u;
        const uint32_t rid = k.algId == 0x80u ? 123456u : 654321u;
        const bool expectEnc = p25_algid_is_enc(k.algId);
        uint8_t opts = expectEnc ? 0xC0u : 0x00u;

        uint8_t lc[9];
        buildGroupLc(lc, tgid, rid, opts);

        std::vector<uint8_t> stream;
        auto hdu = buildHduFrame(nac, tgid, k.algId, k.keyId);
        auto ldu1 = buildLdu1Frame(nac, lc, imbe1Tx);
        auto ldu2 = buildLdu2Frame(nac, k.algId, k.keyId, imbe2Tx);
        auto endF = k.useTdulp ? buildTdulpFrame(nac, lc)
                               : buildTduFrame(nac);

        stream.insert(stream.end(), hdu.begin(), hdu.end());
        stream.insert(stream.end(), ldu1.begin(), ldu1.end());
        stream.insert(stream.end(), ldu2.begin(), ldu2.end());
        stream.insert(stream.end(), endF.begin(), endF.end());

        /* Include 600 ms silent tail to verify P25_EV_LOST */
        auto pcm = modulateC4fm(stream, 15000.0, k.invert, k.dcStart, k.dcEnd,
                                150.0, 1200u, 30000u, 19u);

        LinkCapture cap;
        cap.feed(pcm);

        REQUIRE(cap.countEvents(P25_EV_LOCK) == 1);
        REQUIRE(cap.countEvents(P25_EV_HDU) == 1);
        REQUIRE(cap.countEvents(P25_EV_ES) == 1);
        REQUIRE(cap.countEvents(P25_EV_TDU) == 1);
        REQUIRE(cap.countEvents(P25_EV_LOST) == 1);
        REQUIRE(cap.countEvents(P25_EV_LC) == (k.useTdulp ? 2 : 1));
        REQUIRE(cap.link.demod.inverted == k.invert);

        const auto *evHdu = cap.findEvent(P25_EV_HDU);
        REQUIRE(evHdu != nullptr);
        REQUIRE(evHdu->nac == nac);
        REQUIRE(evHdu->call.tgid == tgid);
        REQUIRE(evHdu->call.algId == k.algId);
        REQUIRE(evHdu->call.keyId == k.keyId);
        REQUIRE(evHdu->call.encrypted == expectEnc);
        REQUIRE_FALSE(evHdu->call.lateEntry);

        const auto *evLc = cap.findEvent(P25_EV_LC, 0);
        REQUIRE(evLc != nullptr);
        REQUIRE(evLc->call.tgid == tgid);
        REQUIRE(evLc->call.src == rid);
        REQUIRE(evLc->call.group);
        REQUIRE(evLc->call.encrypted == expectEnc);

        const auto *evEs = cap.findEvent(P25_EV_ES);
        REQUIRE(evEs != nullptr);
        REQUIRE(evEs->call.algId == k.algId);
        REQUIRE(evEs->call.keyId == k.keyId);
        REQUIRE(evEs->call.encrypted == expectEnc);

        const auto *evTdu = cap.findEvent(P25_EV_TDU);
        REQUIRE(evTdu != nullptr);
        REQUIRE(evTdu->duid == (k.useTdulp ? P25_DUID_TDULC : P25_DUID_TDU));

        /* 18/18 IMBE frames decoded bit-for-bit */
        REQUIRE(cap.imbeFrames.size() == 18u);
        for (size_t f = 0; f < 9u; f++) {
            REQUIRE(cap.imbeFrames[f] == imbe1Flat[f]);
            REQUIRE(cap.imbeFrames[9u + f] == imbe2Flat[f]);
        }
    }
}

TEST_CASE("P25 C4FM 48 kHz baseband TSDU (1- and 3-block) and AMBT PDU",
          "[p25][link]")
{
    std::array<uint8_t, 10> bIden, bNet, bRfss, bGrant;
    uint8_t tmp[12];
    makeIdenUpVuOrTdma(tmp, 0x34u, 0u, 4u, 430000000u, 12500u, 0);
    memcpy(bIden.data(), tmp, 10u);
    makeNetSts(tmp, 0xBEE00u, 0x1A2u, 0x00F8u);
    memcpy(bNet.data(), tmp, 10u);
    makeRfssSts(tmp, 0x1A2u, 1u, 2u, 0x00F8u);
    memcpy(bRfss.data(), tmp, 10u);
    makeGrpGrant(tmp, 0x0100u, 1024u, 123456u, 0x00u);
    memcpy(bGrant.data(), tmp, 10u);

    auto tsdu1 = buildTsduFrame(0x293u, { bIden });
    auto tsdu3 = buildTsduFrame(0x293u, { bNet, bRfss, bGrant });
    REQUIRE(tsdu1.size() == 180u);
    REQUIRE(tsdu3.size() == 360u);

    /* 2-block AMBT PDU carrying RFSS_STS_BCST (op 0x3A) */
    uint8_t mbtHdr[10] = { 0x17u, 0x3Du, 0x00u, 0x00u, 0x01u,
                           0xA2u, 0x02u, 0x3Au, 0x00u, 0x00u };
    std::vector<uint8_t> mbtBody(20u, 0u);
    mbtBody[0] = 0x05u; /* RFSS */
    mbtBody[1] = 0x07u; /* Site */
    mbtBody[2] = 0x00u;
    mbtBody[3] = 0xF8u; /* CC ch */
    mbtBody[6] = 0x70u; /* srvClass */
    auto pdu2 = buildAmbtPduFrame(0x293u, mbtHdr, mbtBody, 2u);
    REQUIRE(pdu2.size() == 360u);

    std::vector<uint8_t> stream;
    stream.insert(stream.end(), tsdu1.begin(), tsdu1.end());
    stream.insert(stream.end(), tsdu3.begin(), tsdu3.end());
    stream.insert(stream.end(), pdu2.begin(), pdu2.end());

    for (bool inv : { false, true }) {
        auto pcm = modulateC4fm(stream, 15000.0, inv, inv ? -1200.0 : 800.0,
                                inv ? 1200.0 : -800.0, 120.0, 1200u, 2400u,
                                55u);
        LinkCapture cap;
        cap.feed(pcm);

        REQUIRE(cap.countEvents(P25_EV_TSBK) == 4);
        REQUIRE(cap.countEvents(P25_EV_MBT) == 1);
        REQUIRE(cap.link.tsbkGood == 4u);
        REQUIRE(cap.link.tsbkBad == 0u);
        REQUIRE(cap.link.demod.inverted == inv);

        const auto *t0 = cap.findEvent(P25_EV_TSBK, 0);
        const auto *t1 = cap.findEvent(P25_EV_TSBK, 1);
        const auto *t2 = cap.findEvent(P25_EV_TSBK, 2);
        const auto *t3 = cap.findEvent(P25_EV_TSBK, 3);
        REQUIRE(t0 != nullptr);
        REQUIRE(t1 != nullptr);
        REQUIRE(t2 != nullptr);
        REQUIRE(t3 != nullptr);
        REQUIRE((t0->tsbk[0] & 0x3Fu) == 0x34u);
        REQUIRE((t0->tsbk[0] & 0x80u) != 0u);
        REQUIRE((t1->tsbk[0] & 0x3Fu) == 0x3Bu);
        REQUIRE((t1->tsbk[0] & 0x80u) == 0u);
        REQUIRE((t2->tsbk[0] & 0x3Fu) == 0x3Au);
        REQUIRE((t3->tsbk[0] & 0x3Fu) == 0x00u);
        REQUIRE((t3->tsbk[0] & 0x80u) != 0u);

        const auto *mbt = cap.findEvent(P25_EV_MBT, 0);
        REQUIRE(mbt != nullptr);
        REQUIRE(mbt->mbtBlocks == 2u);
        REQUIRE(memcmp(mbt->mbtHdr, mbtHdr, 10u) == 0);
        REQUIRE(memcmp(mbt->mbtData, mbtBody.data(), 20u) == 0);
    }
}

TEST_CASE("P25 receiver does not lock onto noise or FM tone", "[p25][link]")
{
    std::mt19937 rng(606);
    std::normal_distribution<double> gauss(0.0, 4000.0);
    std::vector<int16_t> pcm(48000u * 2u);
    for (size_t i = 0; i < pcm.size(); i++) {
        double v = (i < pcm.size() / 2u)
                       ? gauss(rng)
                       : 8000.0 * std::sin(2.0 * M_PI * 1000.0 * (double)i
                                           / 48000.0);
        pcm[i] = (int16_t)std::max(-32767.0, std::min(32767.0, v));
    }

    LinkCapture cap;
    cap.feed(pcm);
    REQUIRE(cap.link.goodFrames == 0u);
    REQUIRE(cap.countEvents(P25_EV_HDU) == 0);
    REQUIRE(cap.countEvents(P25_EV_TSBK) == 0);
}

/* =========================================================================
 * Trunking State Machine Unit Tests
 * ========================================================================= */

TEST_CASE("P25 Trunking IDEN math, uint64 overflow, TDMA skip, and broadcasts",
          "[p25][trunk]")
{
    struct p25Trunk t;
    p25Trunk_init(&t, 851012500u);
    const struct p25Band bands[] = {
        { 400000000u, 480000000u },
        { 851000000u, 869000000u },
    };
    p25Trunk_setBands(&t, bands, 2u);

    /* IDEN_UP (0x3D) on 800 MHz with -45 MHz TX offset */
    uint8_t tsbk[12];
    makeIdenUp(tsbk, 0u, 851006250u, 6250u, -45000000);
    p25Trunk_onTsbk(&t, tsbk, 1000);
    REQUIRE(t.iden[0].valid);
    REQUIRE(t.iden[0].baseHz == 851006250u);
    REQUIRE(t.iden[0].spacingHz == 6250u);
    REQUIRE(t.iden[0].txOffsetHz == -45000000);
    REQUIRE(t.iden[0].tdmaSlots == 1u);

    uint32_t hz = 0u;
    bool tdma = false;
    REQUIRE(p25Trunk_chanToFreq(&t, 0x0001u, &hz, &tdma));
    REQUIRE(hz == 851012500u);
    REQUIRE_FALSE(tdma);

    /* uint64_t overflow protection in IDEN baseHz64 = baseRaw * 5 */
    memset(tsbk, 0, sizeof(tsbk));
    tsbk[0] = 0x3Du;
    tsbk[2] = 0x10u; /* IDEN 1 */
    tsbk[5] = 100u;  /* 12.5 kHz */
    tsbk[6] = 0x40u; /* baseRaw = 0x40000000 -> *5 = 5.368e9 > UINT32_MAX */
    finalizeTsbk(tsbk);
    p25Trunk_onTsbk(&t, tsbk, 1020);
    REQUIRE_FALSE(t.iden[1].valid);

    /* uint64_t overflow protection in chanToFreq (base + slot * spacing) */
    t.iden[2].valid = true;
    t.iden[2].baseHz = 4294900000u;
    t.iden[2].spacingHz = 125000u;
    t.iden[2].tdmaSlots = 1u;
    REQUIRE_FALSE(p25Trunk_chanToFreq(&t, 0x200Au, &hz, &tdma));
    REQUIRE(hz == 0u);

    /* IDEN_UP_VU (0x34) on UHF */
    makeIdenUpVuOrTdma(tsbk, 0x34u, 3u, 4u, 430000000u, 12500u, -400);
    p25Trunk_onTsbk(&t, tsbk, 1040);
    REQUIRE(t.iden[3].valid);
    REQUIRE(t.iden[3].baseHz == 430000000u);
    REQUIRE(t.iden[3].spacingHz == 12500u);
    REQUIRE(t.iden[3].txOffsetHz == -5000000);
    REQUIRE(p25Trunk_chanToFreq(&t, 0x3100u, &hz, &tdma));
    REQUIRE(hz == 433200000u);
    REQUIRE_FALSE(tdma);

    /* IDEN_UP_TDMA (0x33): 2-slot (type 3) and 4-slot (type 4) */
    makeIdenUpVuOrTdma(tsbk, 0x33u, 4u, 3u, 450000000u, 12500u, 0);
    p25Trunk_onTsbk(&t, tsbk, 1060);
    REQUIRE(t.iden[4].valid);
    REQUIRE(t.iden[4].tdmaSlots == 2u);
    uint32_t hzA = 0u, hzB = 0u;
    REQUIRE(p25Trunk_chanToFreq(&t, 0x400Au, &hzA, &tdma));
    REQUIRE(tdma);
    REQUIRE(p25Trunk_chanToFreq(&t, 0x400Bu, &hzB, &tdma));
    REQUIRE(tdma);
    REQUIRE(hzA == 450062500u);
    REQUIRE(hzB == 450062500u);

    makeIdenUpVuOrTdma(tsbk, 0x33u, 5u, 4u, 450000000u, 12500u, 0);
    p25Trunk_onTsbk(&t, tsbk, 1080);
    REQUIRE(t.iden[5].tdmaSlots == 4u);
    REQUIRE(p25Trunk_chanToFreq(&t, 0x500Bu, &hz, &tdma));
    REQUIRE(tdma);
    REQUIRE(hz == 450025000u);

    /* Phase 2 TDMA grant MUST be skipped */
    makeGrpGrant(tsbk, 0x400Au, 1024u, 123456u, 0x00u);
    struct p25TrunkAction act = p25Trunk_onTsbk(&t, tsbk, 1100);
    REQUIRE_FALSE(act.retune);
    REQUIRE(t.state == P25_TRUNK_CC_LOCK);

    /* NET_STS_BCST + RFSS_STS_BCST establish current site */
    makeNetSts(tsbk, 0xBEE00u, 0x1A2u, 0x0001u);
    p25Trunk_onTsbk(&t, tsbk, 1120);
    makeRfssSts(tsbk, 0x1A2u, 1u, 2u, 0x0001u);
    p25Trunk_onTsbk(&t, tsbk, 1140);
    REQUIRE(t.wacn == 0xBEE00u);
    REQUIRE(t.sysId == 0x1A2u);
    REQUIRE(t.rfssId == 1u);
    REQUIRE(t.siteId == 2u);

    /* SCCB (0x39) adds BOTH secondary control channels */
    makeSccb(tsbk, 1u, 2u, 0x30F8u, 0x30FAu);
    p25Trunk_onTsbk(&t, tsbk, 1160);
    REQUIRE(ccListHas(t, 433100000u));
    REQUIRE(ccListHas(t, 433125000u));

    /* SCCB_EXP (0x29) adds downlink Ch(T) ONLY, never uplink Ch(R) */
    makeSccbExp(tsbk, 1u, 2u, 0x30FCu, 0x3120u);
    p25Trunk_onTsbk(&t, tsbk, 1180);
    REQUIRE(ccListHas(t, 433150000u));
    REQUIRE_FALSE(ccListHas(t, 433600000u));

    /* ADJ_STS_BCST (0x3C) records foreign neighbor WITHOUT overwriting current
     * site or adding a different system's CC to our hunt list */
    makeAdjSts(tsbk, 0x333u, 9u, 14u, 0x3104u, 0x70u);
    p25Trunk_onTsbk(&t, tsbk, 1200);
    REQUIRE(t.sysId == 0x1A2u);
    REQUIRE(t.rfssId == 1u);
    REQUIRE(t.siteId == 2u);
    REQUIRE(t.neighbors[0].valid);
    REQUIRE(t.neighbors[0].sysId == 0x333u);
    REQUIRE(t.neighbors[0].rfssId == 9u);
    REQUIRE(t.neighbors[0].siteId == 14u);
    REQUIRE(t.neighbors[0].ccHz == 433250000u);
    REQUIRE_FALSE(ccListHas(t, 433250000u));

    /* Same-system ADJ_STS_BCST adds neighbor CC to our hunt list */
    makeAdjSts(tsbk, 0x1A2u, 9u, 15u, 0x3106u, 0x70u);
    p25Trunk_onTsbk(&t, tsbk, 1210);
    REQUIRE(ccListHas(t, 433275000u));

    /* AMBT ADJ_STS_BCST (same sysId) keeps current site intact and adds neighbor */
    uint8_t mbtHdr[12];
    uint8_t mbtData[12];
    memset(mbtHdr, 0, sizeof(mbtHdr));
    memset(mbtData, 0, sizeof(mbtData));
    mbtHdr[0] = 0x17u;
    mbtHdr[1] = 0x3Du;
    mbtHdr[2] = 0x00u;
    mbtHdr[4] = 0x01u;
    mbtHdr[5] = 0xA2u; /* nSys = 0x1A2 (same system) */
    mbtHdr[6] = 0x01u;
    mbtHdr[7] = 0x3Cu; /* ADJ_STS_BCST */
    mbtData[0] = 11u;  /* nRfss */
    mbtData[1] = 12u;  /* nSite */
    mbtData[2] = 0x31u;
    mbtData[3] = 0x08u; /* ch 0x3108 -> 433.300 MHz */
    mbtData[6] = 0x70u;
    p25Trunk_onMbt(&t, mbtHdr, mbtData, 1u, 1220);
    REQUIRE(t.sysId == 0x1A2u);
    REQUIRE(t.rfssId == 1u);
    REQUIRE(t.siteId == 2u);
    REQUIRE(ccListHas(t, 433300000u));
}

TEST_CASE("P25 Trunking full FSM lifecycle and 1500 ms post-call hangtime",
          "[p25][trunk]")
{
    struct p25Trunk t;
    p25Trunk_init(&t, 433100000u);
    REQUIRE(t.state == P25_TRUNK_CONV);

    uint8_t tsbk[12];
    makeIdenUpVuOrTdma(tsbk, 0x34u, 0u, 4u, 430000000u, 12500u, 0);
    struct p25TrunkAction act = p25Trunk_onTsbk(&t, tsbk, 1000);
    REQUIRE_FALSE(act.retune);
    REQUIRE(t.state == P25_TRUNK_CC_LOCK);
    REQUIRE(t.trunked);
    REQUIRE(t.ccLocked);

    /* Grant -> VC_ACQUIRE */
    makeGrpGrant(tsbk, 0x0100u, 1024u, 123456u, 0x00u);
    act = p25Trunk_onTsbk(&t, tsbk, 1100);
    REQUIRE(act.retune);
    REQUIRE(act.toVc);
    REQUIRE_FALSE(act.toCc);
    REQUIRE(act.targetHz == 433200000u);
    REQUIRE(t.state == P25_TRUNK_VC_ACQUIRE);
    REQUIRE(p25Trunk_isVoice(&t));
    REQUIRE(p25Trunk_targetHz(&t) == 433200000u);

    /* Voice received -> VC_ACTIVE */
    act = p25Trunk_onVoice(&t, 1250);
    REQUIRE_FALSE(act.retune);
    REQUIRE(t.state == P25_TRUNK_VC_ACTIVE);

    /* Natural TDU -> CC_RETURN with 1500 ms hangtime armed */
    act = p25Trunk_onTdu(&t, 2000);
    REQUIRE(act.retune);
    REQUIRE(act.toCc);
    REQUIRE_FALSE(act.toVc);
    REQUIRE(act.targetHz == 433100000u);
    REQUIRE(t.state == P25_TRUNK_CC_RETURN);
    REQUIRE(t.hangActive);
    REQUIRE(t.hangUntilMs == 2000 + P25_TRUNK_HANG_MS);

    p25Trunk_ccReturned(&t, 2050);
    REQUIRE(t.state == P25_TRUNK_CC_LOCK);
    REQUIRE_FALSE(p25Trunk_isVoice(&t));

    /* During hangtime: different TG (same priority) is ignored */
    makeGrpGrant(tsbk, 0x0102u, 2000u, 555u, 0x00u);
    act = p25Trunk_onTsbk(&t, tsbk, 2500);
    REQUIRE_FALSE(act.retune);
    REQUIRE(t.state == P25_TRUNK_CC_LOCK);

    /* During hangtime: same TG 1024 IS followed immediately */
    makeGrpGrant(tsbk, 0x0100u, 1024u, 123457u, 0x00u);
    act = p25Trunk_onTsbk(&t, tsbk, 2600);
    REQUIRE(act.retune);
    REQUIRE(act.toVc);
    REQUIRE(t.state == P25_TRUNK_VC_ACQUIRE);

    /* Return via TDU again, let hangtime expire at +1500 ms */
    p25Trunk_onVoice(&t, 2700);
    p25Trunk_onTdu(&t, 3000);
    p25Trunk_ccReturned(&t, 3050);
    makeGrpGrant(tsbk, 0x0102u, 2000u, 555u, 0x00u);
    act = p25Trunk_onTsbk(&t, tsbk, 4500);
    REQUIRE(act.retune);
    REQUIRE(act.targetHz == 433225000u);
    REQUIRE(t.activeGrant.tgid == 2000u);

    /* VC_ACQUIRE timeout (1000 ms) returns to CC without hangtime */
    act = p25Trunk_tick(&t, 4500 + P25_TRUNK_VC_ACQUIRE_MS);
    REQUIRE(act.retune);
    REQUIRE(act.toCc);
    REQUIRE_FALSE(t.hangActive);
    p25Trunk_ccReturned(&t, 5550);

    /* VC_ACTIVE voice loss (1200 ms) returns to CC WITH hangtime */
    makeGrpGrant(tsbk, 0x0100u, 1024u, 123456u, 0x00u);
    REQUIRE(p25Trunk_onTsbk(&t, tsbk, 5600).retune);
    p25Trunk_onVoice(&t, 5700);
    act = p25Trunk_tick(&t, 5700 + P25_TRUNK_VC_LOSS_MS);
    REQUIRE(act.retune);
    REQUIRE(act.toCc);
    REQUIRE(t.hangActive);
}

TEST_CASE("P25 Trunking encrypted skip on CC and VC without ping-pong",
          "[p25][trunk]")
{
    struct p25Trunk t;
    p25Trunk_init(&t, 433100000u);

    uint8_t tsbk[12];
    makeIdenUpVuOrTdma(tsbk, 0x34u, 0u, 4u, 430000000u, 12500u, 0);
    p25Trunk_onTsbk(&t, tsbk, 1000);

    /* 1. Encrypted grant on CC (opts & 0x40) skipped & added to temp-skip */
    makeGrpGrant(tsbk, 0x0100u, 2048u, 654321u, 0x40u);
    struct p25TrunkAction act = p25Trunk_onTsbk(&t, tsbk, 1100);
    REQUIRE_FALSE(act.retune);
    REQUIRE(t.encGrantsSkipped == 1u);
    REQUIRE(t.state == P25_TRUNK_CC_LOCK);

    /* 2. Follow-up GRANT_UPDT on already-skipped TG 2048 must NOT retune */
    makeGrpGrantUpdt(tsbk, 0x0100u, 2048u);
    act = p25Trunk_onTsbk(&t, tsbk, 1200);
    REQUIRE_FALSE(act.retune);
    REQUIRE(t.state == P25_TRUNK_CC_LOCK);

    /* 3. Separate TG 2049 with UPDT-only (no prior encrypted grant) -> VC ->
     *    encryption discovered on VC via p25Trunk_onVoiceEnc() */
    makeGrpGrantUpdt(tsbk, 0x0104u, 2049u);
    act = p25Trunk_onTsbk(&t, tsbk, 1250);
    REQUIRE(act.retune);
    REQUIRE(act.toVc);
    REQUIRE(act.targetHz == 433250000u);
    p25Trunk_onVoice(&t, 1300);

    act = p25Trunk_onVoiceEnc(&t, 1400);
    REQUIRE(act.retune);
    REQUIRE(act.toCc);
    REQUIRE(act.targetHz == 433100000u);
    REQUIRE_FALSE(t.hangActive); /* NO hangtime armed */
    p25Trunk_ccReturned(&t, 1450);

    /* Repeated CC updates refresh 5000 ms cooldown -> NO ping-pong! */
    makeGrpGrantUpdt(tsbk, 0x0104u, 2049u);
    REQUIRE_FALSE(p25Trunk_onTsbk(&t, tsbk, 1500).retune);
    REQUIRE_FALSE(p25Trunk_onTsbk(&t, tsbk, 4500).retune);
    /* Original 1400+5000=6400 passed, still skipped due to refresh at 4500 */
    REQUIRE_FALSE(p25Trunk_onTsbk(&t, tsbk, 7500).retune);

    /* Different clear TG followed immediately (no hangtime was armed!) */
    makeGrpGrant(tsbk, 0x0102u, 3000u, 999u, 0x00u);
    act = p25Trunk_onTsbk(&t, tsbk, 7600);
    REQUIRE(act.retune);
    REQUIRE(act.targetHz == 433225000u);
    p25Trunk_onTdu(&t, 7700);
    p25Trunk_ccReturned(&t, 7750);

    /* Once 5000 ms pass after last refresh (7500 + 5000 = 12500), TG allowed */
    makeGrpGrantUpdt(tsbk, 0x0104u, 2049u);
    act = p25Trunk_onTsbk(&t, tsbk, 12600);
    REQUIRE(act.retune);
    REQUIRE(act.targetHz == 433250000u);

    /* When showEnc == true, onVoiceEnc stays on VC */
    p25Trunk_setOptions(&t, true, true);
    p25Trunk_onVoice(&t, 12700);
    REQUIRE_FALSE(p25Trunk_onVoiceEnc(&t, 12800).retune);
    REQUIRE(t.state == P25_TRUNK_VC_ACTIVE);
}

TEST_CASE("P25 Trunking manual skip, hold, allow/block, UU skip, and CC hunt",
          "[p25][trunk]")
{
    struct p25Trunk t;
    p25Trunk_init(&t, 433100000u);

    uint8_t tsbk[12];
    makeIdenUpVuOrTdma(tsbk, 0x34u, 0u, 4u, 430000000u, 12500u, 0);
    p25Trunk_onTsbk(&t, tsbk, 1000);

    /* Manual skip: NO hangtime armed, skips TG 1024, allows TG 2000 */
    makeGrpGrant(tsbk, 0x0100u, 1024u, 100u);
    REQUIRE(p25Trunk_onTsbk(&t, tsbk, 1100).retune);
    p25Trunk_onVoice(&t, 1200);
    struct p25TrunkAction act = p25Trunk_onManualSkip(&t, 1300);
    REQUIRE(act.retune);
    REQUIRE(act.toCc);
    REQUIRE_FALSE(t.hangActive);
    p25Trunk_ccReturned(&t, 1350);

    /* Group skip (isGroup=true, id=1024) must NOT block UU (isGroup=false) */
    makeGrpGrant(tsbk, 0x0100u, 1024u, 100u);
    REQUIRE_FALSE(p25Trunk_onTsbk(&t, tsbk, 1500).retune);

    makeUuGrant(tsbk, 0x0102u, 1024u, 5000u);
    act = p25Trunk_onTsbk(&t, tsbk, 1600);
    REQUIRE(act.retune);
    REQUIRE_FALSE(t.activeGrant.isGroup);
    REQUIRE(t.activeGrant.dst == 1024u);

    /* Skip UU id=1024, then verify group TG 1024 after expiry works while UU
     * id=1024 remains skipped */
    p25Trunk_onManualSkip(&t, 1700);
    p25Trunk_ccReturned(&t, 1750);
    makeUuGrant(tsbk, 0x0102u, 1024u, 5000u);
    REQUIRE_FALSE(p25Trunk_onTsbk(&t, tsbk, 3000).retune); /* refreshes UU */
    makeGrpGrant(tsbk, 0x0100u, 1024u, 100u);
    act = p25Trunk_onTsbk(&t, tsbk, 6000); /* group skip expired at 5500 */
    REQUIRE(act.retune);
    REQUIRE(t.activeGrant.isGroup);
    p25Trunk_onManualSkip(&t, 6100);
    p25Trunk_ccReturned(&t, 6150);

    /* TG hold + Motorola patch supergroup */
    p25Trunk_setHoldTg(&t, 2000u);
    makeGrpGrant(tsbk, 0x0100u, 3000u, 100u);
    REQUIRE_FALSE(p25Trunk_onTsbk(&t, tsbk, 12000).retune);
    makeUuGrant(tsbk, 0x0102u, 2000u, 5000u);
    REQUIRE_FALSE(p25Trunk_onTsbk(&t, tsbk, 12100).retune);

    /* Motorola GRG_ADD: supergroup 5000 includes member 2000 */
    memset(tsbk, 0, sizeof(tsbk));
    tsbk[0] = 0x00u;
    tsbk[1] = 0x90u;
    tsbk[2] = (uint8_t)(5000u >> 8);
    tsbk[3] = (uint8_t)(5000u & 0xFFu);
    tsbk[4] = (uint8_t)(2000u >> 8);
    tsbk[5] = (uint8_t)(2000u & 0xFFu);
    finalizeTsbk(tsbk);
    p25Trunk_onTsbk(&t, tsbk, 12200);

    makeGrpGrant(tsbk, 0x0100u, 5000u, 100u);
    REQUIRE(p25Trunk_onTsbk(&t, tsbk, 12300).retune);
    p25Trunk_onManualSkip(&t, 12400);
    p25Trunk_ccReturned(&t, 12450);
    p25Trunk_setHoldTg(&t, 0u);

    /* Explicit block overrides wildcard AND allow-list */
    auto blockFn = [](uint16_t tg, void *) -> bool {
        return tg == 666u || tg == 200u;
    };
    p25Trunk_setFilter(&t, nullptr, blockFn, nullptr);
    makeGrpGrant(tsbk, 0x0100u, 666u, 1u);
    REQUIRE_FALSE(p25Trunk_onTsbk(&t, tsbk, 20000).retune);

    auto allowFn = [](uint16_t tg, uint8_t *prio, void *) -> bool {
        if (tg == 100u) {
            *prio = 1u;
            return true;
        }
        if (tg == 200u) {
            *prio = 5u;
            return true;
        }
        if (tg == 300u) {
            *prio = 8u;
            return true;
        }
        return false;
    };
    p25Trunk_setFilter(&t, allowFn, blockFn, nullptr);

    makeGrpGrant(tsbk, 0x0100u, 200u, 1u); /* allowed but explicitly blocked */
    REQUIRE_FALSE(p25Trunk_onTsbk(&t, tsbk, 20100).retune);
    makeGrpGrant(tsbk, 0x0100u, 999u, 1u); /* not in allow-list */
    REQUIRE_FALSE(p25Trunk_onTsbk(&t, tsbk, 20200).retune);
    /* Dual grant update picks higher-priority TG 300 over TG 100 */
    makeGrpGrantUpdt(tsbk, 0x0100u, 100u, 0x0102u, 300u);
    act = p25Trunk_onTsbk(&t, tsbk, 20300);
    REQUIRE(act.retune);
    REQUIRE(t.activeGrant.tgid == 300u);

    /* Multi-CC hunt on startup and CC timeout */
    struct p25Trunk h;
    p25Trunk_init(&h, 433100000u);
    const uint32_t ccs[] = { 433100000u, 433125000u, 433150000u };
    p25Trunk_setSiteCcs(&h, ccs, 3u);
    REQUIRE(h.state == P25_TRUNK_CC_HUNT);
    REQUIRE(p25Trunk_targetHz(&h) == 433100000u);

    REQUIRE_FALSE(p25Trunk_tick(&h, 1000).retune); /* arms hunt timer */
    act = p25Trunk_tick(&h, 2000);
    REQUIRE(act.retune);
    REQUIRE(act.toCc);
    REQUIRE(act.targetHz == 433125000u);

    act = p25Trunk_tick(&h, 3000);
    REQUIRE(act.retune);
    REQUIRE(act.targetHz == 433150000u);

    /* Lock onto CC[2] via TSBK and verify rolling 1 s quality */
    makeIdenUpVuOrTdma(tsbk, 0x34u, 0u, 4u, 430000000u, 12500u, 0);
    p25Trunk_onTsbk(&h, tsbk, 3100);
    p25Trunk_onTsbk(&h, tsbk, 3200);
    p25Trunk_onTsbk(&h, tsbk, 3300);
    p25Trunk_onTsbkBad(&h, 3300);
    REQUIRE(h.state == P25_TRUNK_CC_LOCK);
    REQUIRE(h.ccLocked);
    REQUIRE(p25Trunk_ccQuality(&h, 3300) == 75u);

    /* CC timeout (1500 ms without TSBK) drops to hunt and steps to CC[0] */
    act = p25Trunk_tick(&h, 3300 + P25_TRUNK_CC_LOST_MS);
    REQUIRE(act.retune);
    REQUIRE(act.toCc);
    REQUIRE(act.targetHz == 433100000u);
    REQUIRE(h.state == P25_TRUNK_CC_HUNT);
    REQUIRE_FALSE(h.ccLocked);
}

/* =========================================================================
 * Status Module Unit Tests
 * ========================================================================= */

TEST_CASE("P25 Status NAC lock, TG hold, shownCall, stopCall, and algName",
          "[p25][status]")
{
    REQUIRE(strcmp(p25Status_algName(0x00u), "ACC") == 0);
    REQUIRE(strcmp(p25Status_algName(0x80u), "CLR") == 0);
    REQUIRE(strcmp(p25Status_algName(0x81u), "DES") == 0);
    REQUIRE(strcmp(p25Status_algName(0x9Fu), "DES") == 0);
    REQUIRE(strcmp(p25Status_algName(0x82u), "3DES") == 0);
    REQUIRE(strcmp(p25Status_algName(0x83u), "3DES") == 0);
    REQUIRE(strcmp(p25Status_algName(0x84u), "AES") == 0);
    REQUIRE(strcmp(p25Status_algName(0x85u), "AES") == 0);
    REQUIRE(strcmp(p25Status_algName(0xAAu), "ADP") == 0);
    REQUIRE(strcmp(p25Status_algName(0x99u), "ENC") == 0);

    p25Status_reset(433200000u);
    p25Status_setFilter(0x293u + 1u, true, false);
    p25Status_holdTg(1024u);
    REQUIRE(p25Status_heldTg() == 1024u);

    struct p25Filter flt;
    p25Status_getFilter(&flt);
    REQUIRE(flt.nacFilter == 0x294u);
    REQUIRE(flt.follow);
    REQUIRE_FALSE(flt.showEnc);

    struct p25Call c;
    memset(&c, 0, sizeof(c));
    c.nac = 0x100u;
    c.nacKnown = true;
    c.tgid = 1024u;
    c.dst = 1024u;
    c.src = 123456u;
    c.algId = 0x80u;
    c.ids = true;
    c.group = true;

    /* Wrong NAC rejected */
    REQUIRE_FALSE(p25Status_wanted(&c));
    REQUIRE_FALSE(p25Status_onCall(&c, true, 1000));

    /* Matching NAC accepted */
    c.nac = 0x293u;
    REQUIRE(p25Status_wanted(&c));
    REQUIRE(p25Status_onCall(&c, true, 1100));

    struct p25Status st;
    p25_getStatus(&st);
    REQUIRE(st.heldTg == 1024u);
    const struct p25StatusCall *shown = p25_shownCall(&st, 1200);
    REQUIRE(shown != nullptr);
    REQUIRE(shown->active);
    REQUIRE(shown->call.tgid == 1024u);

    /* Natural TDU: call hangs for P25_STATUS_HANG_MS (3000 ms) */
    p25Status_onTdu(2000);
    p25_getStatus(&st);
    REQUIRE(p25_shownCall(&st, 2000 + P25_STATUS_HANG_MS - 1) != nullptr);
    REQUIRE(p25_shownCall(&st, 2000 + P25_STATUS_HANG_MS) == nullptr);

    /* Manual stop hides call immediately and mutes updates until newCall */
    uint32_t stopsBefore = p25Status_stops();
    REQUIRE(p25Status_onCall(&c, true, 6000));
    REQUIRE(p25Status_stopCall(6100));
    REQUIRE(p25Status_stops() == stopsBefore + 1u);
    p25_getStatus(&st);
    REQUIRE(p25_shownCall(&st, 6200) == nullptr);
    REQUIRE_FALSE(p25Status_onCall(&c, false, 6300));
    REQUIRE(p25Status_onCall(&c, true, 6400));

    /* Encrypted call rejected when !showEnc, allowed when showEnc */
    c.algId = 0x84u;
    c.encrypted = true;
    REQUIRE_FALSE(p25Status_wanted(&c));
    p25Status_setFilter(0u, true, true);
    REQUIRE(p25Status_wanted(&c));

    /* Trunk & link stats snapshot */
    struct p25Trunk tr;
    p25Trunk_init(&tr, 433100000u);
    uint8_t tsbk[12];
    makeNetSts(tsbk, 0xBEE00u, 0x1A2u, 0x00F8u);
    p25Trunk_onTsbk(&tr, tsbk, 1000);
    p25Status_setTrunk(&tr, 1000);
    p25Status_setLinkStats(true, true, 0x293u, 0.05f, true, 12u, 1u);
    p25_getStatus(&st);
    REQUIRE(st.locked);
    REQUIRE(st.nacKnown);
    REQUIRE(st.nac == 0x293u);
    REQUIRE(st.inverted);
    REQUIRE(st.symbolError == 5u);
    REQUIRE(st.goodFrames == 12u);
    REQUIRE(st.badFrames == 1u);
    REQUIRE(st.trunked);
    REQUIRE(st.ccLocked);
    REQUIRE(st.wacn == 0xBEE00u);
    REQUIRE(st.sysId == 0x1A2u);

    /* Clean global filter/hold state */
    p25Status_holdTg(0u);
    p25Status_setFilter(0u, true, false);
}

TEST_CASE("P25 Status lightweight helpers: active, callShown, recentCount",
          "[p25][status]")
{
    p25Status_setFilter(0u, true, false);
    p25Status_holdTg(0u);
    p25Status_reset(433200000u);

    /* Far past any previous hangtime */
    long long t = 100000;
    REQUIRE_FALSE(p25Status_active());
    REQUIRE_FALSE(p25Status_callShown(t));

    uint8_t beforeRecent = p25Status_recentCount();

    struct p25Call c;
    memset(&c, 0, sizeof(c));
    c.nac = 0x293u;
    c.nacKnown = true;
    c.tgid = 7001u;
    c.dst = 7001u;
    c.src = 900001u;
    c.algId = 0x80u;
    c.ids = true;
    c.group = true;

    /* Call start -> active and shown */
    REQUIRE(p25Status_onCall(&c, true, t));
    REQUIRE(p25Status_active());
    REQUIRE(p25Status_callShown(t + 500));

    /* TDU -> inactive, still shown during hangtime, recentCount incremented */
    p25Status_onTdu(t + 1000);
    REQUIRE_FALSE(p25Status_active());
    REQUIRE(p25Status_callShown(t + 1000 + P25_STATUS_HANG_MS - 1));
    REQUIRE_FALSE(p25Status_callShown(t + 1000 + P25_STATUS_HANG_MS));
    if (beforeRecent < P25_STATUS_RECENT)
        REQUIRE(p25Status_recentCount() == beforeRecent + 1u);
    else
        REQUIRE(p25Status_recentCount() == P25_STATUS_RECENT);

    /* Duplicate TG/SRC call deduplicates in recent[] */
    uint8_t afterFirst = p25Status_recentCount();
    t += 10000;
    REQUIRE(p25Status_onCall(&c, true, t));
    p25Status_onTdu(t + 500);
    REQUIRE(p25Status_recentCount() == afterFirst);

    /* Manual stop hides call immediately */
    t += 10000;
    REQUIRE(p25Status_onCall(&c, true, t));
    REQUIRE(p25Status_active());
    REQUIRE(p25Status_stopCall(t + 100));
    REQUIRE_FALSE(p25Status_active());
    REQUIRE_FALSE(p25Status_callShown(t + 150));

    /* Fill beyond P25_STATUS_RECENT distinct calls -> saturates at max */
    for (uint16_t i = 0; i < P25_STATUS_RECENT + 2u; i++) {
        t += 5000;
        c.tgid = (uint16_t)(8000u + i);
        c.dst = c.tgid;
        c.src = 910000u + i;
        REQUIRE(p25Status_onCall(&c, true, t));
        REQUIRE(p25Status_active());
        p25Status_onTdu(t + 200);
        REQUIRE_FALSE(p25Status_active());
    }
    REQUIRE(p25Status_recentCount() == P25_STATUS_RECENT);
}

/* =========================================================================
 * P25 Phase 1 C4FM Transmitter & TX->RX Loopback Tests
 * ========================================================================= */

namespace
{

void packImbeBits18(const std::array<uint8_t, 144> &tx144, uint8_t out18[18])
{
    memset(out18, 0, 18u);
    for (size_t i = 0; i < 144u; i++) {
        if ((tx144[i] & 1u) != 0u)
            out18[i >> 3] |= (uint8_t)(1u << (7u - (i & 7u)));
    }
}

std::vector<int16_t> modulateP25TxChunks(const std::vector<uint8_t> &dibits,
                                         float outer)
{
    struct p25Mod mod;
    p25Mod_init(&mod, outer);

    /* Lead + payload + tail zeros, streamed in P25_MOD_CHUNK_DIBITS chunks */
    std::vector<uint8_t> stream;
    stream.reserve(120u + dibits.size() + 240u);
    stream.insert(stream.end(), 120u, 0u);
    stream.insert(stream.end(), dibits.begin(), dibits.end());
    stream.insert(stream.end(), 120u, 0u);
    size_t rem = stream.size() % P25_MOD_CHUNK_DIBITS;
    if (rem != 0u)
        stream.insert(stream.end(), P25_MOD_CHUNK_DIBITS - rem, 0u);

    std::vector<int16_t> pcm(stream.size() * P25_MOD_SPS, 0);
    for (size_t off = 0u; off < stream.size(); off += P25_MOD_CHUNK_DIBITS) {
        p25Mod_symbols(&mod, &stream[off], P25_MOD_CHUNK_DIBITS,
                       &pcm[off * P25_MOD_SPS]);
    }
    return pcm;
}

void runP25TxLoopback(uint16_t nac, uint16_t tg, uint32_t src, float outer)
{
    struct p25TxCall call;
    call.nac = nac;
    call.tg  = tg;
    call.src = src;

    std::array<std::array<uint8_t, 144>, 18> expectedFlat;
    uint8_t imbe1[9][18];
    uint8_t imbe2[9][18];
    for (size_t i = 0; i < 9u; i++) {
        auto tx1 = makeImbeFrame((uint8_t)(i + 1u), &expectedFlat[i]);
        auto tx2 = makeImbeFrame((uint8_t)(i + 10u), &expectedFlat[i + 9u]);
        packImbeBits18(tx1, imbe1[i]);
        packImbeBits18(tx2, imbe2[i]);
    }

    uint8_t hduBuf[P25_TX_HDU_DIBITS];
    uint8_t ldu1Buf[P25_TX_LDU1_DIBITS];
    uint8_t ldu2Buf[P25_TX_LDU2_DIBITS];
    uint8_t tduBuf[P25_TX_TDU_DIBITS];

    size_t nHdu  = p25Tx_hdu(hduBuf, &call);
    size_t nLdu1 = p25Tx_ldu1(ldu1Buf, &call, imbe1);
    size_t nLdu2 = p25Tx_ldu2(ldu2Buf, &call, imbe2);
    size_t nTdu  = p25Tx_tdu(tduBuf, &call);

    REQUIRE(nHdu == P25_TX_HDU_DIBITS);
    REQUIRE(nLdu1 == P25_TX_LDU1_DIBITS);
    REQUIRE(nLdu2 == P25_TX_LDU2_DIBITS);
    REQUIRE(nTdu == P25_TX_TDU_DIBITS);

    /* Verify status dibits placed at every 36th transmitted wire dibit (10=inbound) */
    for (size_t i = 35u; i < nHdu; i += 36u)
        REQUIRE(hduBuf[i] == 2u);
    for (size_t i = 35u; i < nLdu1; i += 36u)
        REQUIRE(ldu1Buf[i] == 2u);
    for (size_t i = 35u; i < nLdu2; i += 36u)
        REQUIRE(ldu2Buf[i] == 2u);
    for (size_t i = 35u; i < nTdu; i += 36u)
        REQUIRE(tduBuf[i] == 2u);

    std::vector<uint8_t> wire;
    wire.reserve(nHdu + nLdu1 + nLdu2 + nTdu);
    wire.insert(wire.end(), hduBuf, hduBuf + nHdu);
    wire.insert(wire.end(), ldu1Buf, ldu1Buf + nLdu1);
    wire.insert(wire.end(), ldu2Buf, ldu2Buf + nLdu2);
    wire.insert(wire.end(), tduBuf, tduBuf + nTdu);

    std::vector<int16_t> pcm = modulateP25TxChunks(wire, outer);

    LinkCapture cap;
    cap.feed(pcm);

    REQUIRE(cap.link.badFrames == 0u);
    REQUIRE(cap.link.goodFrames == 4u);
    REQUIRE(cap.link.inverted == (outer < 0.0f));
    REQUIRE(cap.countEvents(P25_EV_HDU) == 1);
    REQUIRE(cap.countEvents(P25_EV_LC) == 1);
    REQUIRE(cap.countEvents(P25_EV_ES) == 1);
    REQUIRE(cap.countEvents(P25_EV_TDU) == 1);

    const struct p25Event *hdu = cap.findEvent(P25_EV_HDU);
    REQUIRE(hdu != nullptr);
    REQUIRE(hdu->nac == (nac & 0x0FFFu));
    REQUIRE(hdu->call.tgid == tg);
    REQUIRE(hdu->call.algId == 0x80u);
    REQUIRE(hdu->call.keyId == 0u);
    REQUIRE_FALSE(hdu->call.encrypted);

    const struct p25Event *lc = cap.findEvent(P25_EV_LC);
    REQUIRE(lc != nullptr);
    REQUIRE(lc->nac == (nac & 0x0FFFu));
    REQUIRE(lc->call.group);
    REQUIRE(lc->call.ids);
    REQUIRE(lc->call.tgid == tg);
    REQUIRE(lc->call.src == (src & 0xFFFFFFu));
    REQUIRE_FALSE(lc->call.encrypted);

    const struct p25Event *es = cap.findEvent(P25_EV_ES);
    REQUIRE(es != nullptr);
    REQUIRE(es->nac == (nac & 0x0FFFu));
    REQUIRE(es->call.algId == 0x80u);
    REQUIRE(es->call.keyId == 0u);
    REQUIRE_FALSE(es->call.encrypted);

    const struct p25Event *tdu = cap.findEvent(P25_EV_TDU);
    REQUIRE(tdu != nullptr);
    REQUIRE(tdu->nac == (nac & 0x0FFFu));
    REQUIRE(tdu->duid == P25_DUID_TDU);

    REQUIRE(cap.imbeFrames.size() == 18u);
    for (size_t i = 0; i < 18u; i++)
        REQUIRE(cap.imbeFrames[i] == expectedFlat[i]);
}

} // namespace

TEST_CASE("P25 TX setting helpers map defaults and ranges", "[p25][tx]")
{
    REQUIRE(p25Tx_nac(0u) == 0x293u);
    REQUIRE(p25Tx_nac(1u) == 0x000u);
    REQUIRE(p25Tx_nac(0x294u) == 0x293u);
    REQUIRE(p25Tx_nac(0x1000u) == 0x0FFFu);

    REQUIRE(p25Tx_talkgroup(0u) == 10u);
    REQUIRE(p25Tx_talkgroup(10200u) == 10200u);

    REQUIRE(p25Tx_radioId(0u, 0u) == 1u);
    REQUIRE(p25Tx_radioId(0u, 3101234u) == 3101234u);
    REQUIRE(p25Tx_radioId(5051234u, 3101234u) == 5051234u);
    REQUIRE(p25Tx_radioId(0xFF505123u, 0u) == 0x505123u);
}

TEST_CASE("P25 TX silence produces valid TIA-102.BABA unvoiced IMBE frames",
          "[p25][tx]")
{
    uint8_t imbe[9][18];
    memset(imbe, 0, sizeof(imbe));
    p25Tx_silence(imbe);

    for (int i = 1; i < 9; i++)
        REQUIRE(memcmp(imbe[0], imbe[i], 18u) == 0);

    struct p25TxCall call = { 0x293u, 10u, 5051234u };
    uint8_t ldu1[P25_TX_LDU1_DIBITS];
    size_t n = p25Tx_ldu1(ldu1, &call, imbe);
    REQUIRE(n == P25_TX_LDU1_DIBITS);

    LinkCapture cap;
    p25Link_onSync(&cap.link);
    for (size_t i = 24u; i < n; i++) {
        p25Link_feedSymbol(&cap.link, ldu1[i], p25_dibitToLevel(ldu1[i]),
                           255u, 255u);
    }

    REQUIRE(cap.imbeFrames.size() == 9u);
    for (size_t f = 0; f < 9u; f++) {
        const auto &flat = cap.imbeFrames[f];
        /* u0 = Golay(23,12) of 0x800 (b0 = 128) -> 0x40063A */
        uint32_t u0cw = 0u;
        for (size_t b = 0; b < 23u; b++)
            u0cw = (u0cw << 1) | (uint32_t)(flat[b] & 1u);
        REQUIRE(u0cw == 0x40063Au);

        /* Descramble c1..c6 with TIA-102.BABA PRNG seeded by u0_d = 0x800 */
        uint32_t pr = (16u * 0x800u) & 0xFFFFu;
        for (size_t i = 0; i < 114u; i++) {
            pr = (173u * pr + 13849u) & 0xFFFFu;
            uint8_t bit = (uint8_t)((flat[23u + i] ^ ((pr >> 15) & 1u)) & 1u);
            REQUIRE(bit == 0u);
        }
        for (size_t i = 137u; i < 144u; i++)
            REQUIRE(flat[i] == 0u);
    }
}

TEST_CASE("P25 TX->RX C4FM full call loopback decodes default and custom NAC",
          "[p25][tx][loopback]")
{
    /* Default Pi-Star NAC 0x293, TG 10, 24-bit Radio ID 5051234 */
    runP25TxLoopback(0x293u, 10u, 5051234u, 15000.0f);

    /* Custom NAC 0x1A5, TG 3100, max 24-bit Radio ID 0xFFFFFF */
    runP25TxLoopback(0x1A5u, 3100u, 0xFFFFFFu, 15000.0f);
}

TEST_CASE("P25 TX->RX C4FM loopback decodes with inverted polarity",
          "[p25][tx][loopback]")
{
    runP25TxLoopback(0x293u, 10200u, 5051234u, -15000.0f);
}

TEST_CASE("P25 TX C4FM pulse ISI and 4FSK eye opening", "[p25][tx]")
{
    /*
     * Extract the exact single-symbol (+3) impulse response of p25Mod_symbols()
     * by linearity: modulate two identical +1 (dibit 0x00) streams that differ
     * only at the center symbol (+3 = dibit 0x01 vs -3 = dibit 0x03), then
     * take 0.5 * (pcmPos - pcmNeg).
     */
    const float outer = 15000.0f;
    const size_t nSyms = 41u;
    const size_t midSym = 20u;
    const size_t nSamples = nSyms * P25_MOD_SPS;

    std::vector<uint8_t> dibPos(nSyms, 0x00u);
    std::vector<uint8_t> dibNeg(nSyms, 0x00u);
    dibPos[midSym] = 0x01u; /* +3 */
    dibNeg[midSym] = 0x03u; /* -3 */

    struct p25Mod modPos, modNeg;
    p25Mod_init(&modPos, outer);
    p25Mod_init(&modNeg, outer);

    std::vector<int16_t> pcmPos(nSamples, 0);
    std::vector<int16_t> pcmNeg(nSamples, 0);
    p25Mod_symbols(&modPos, dibPos.data(), nSyms, pcmPos.data());
    p25Mod_symbols(&modNeg, dibNeg.data(), nSyms, pcmNeg.data());

    std::vector<double> imp(nSamples, 0.0);
    for (size_t n = 0; n < nSamples; n++)
        imp[n] = 0.5 * ((double)pcmPos[n] - (double)pcmNeg[n]);

    /* Centered 11-tap trapezoidal 1-symbol boxcar (exact 10-tap half-sample) */
    const double boxcar[11] = {
        0.05, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.05
    };
    std::vector<double> resp(nSamples, 0.0);
    for (size_t n = 5u; n + 5u < nSamples; n++) {
        double acc = 0.0;
        for (int j = -5; j <= 5; j++)
            acc += imp[(size_t)((ptrdiff_t)n + j)] * boxcar[j + 5];
        resp[n] = acc;
    }

    /* Locate main symbol peak and check gain accuracy within 2% of outer */
    size_t peakIdx = 0u;
    double peakVal = -1.0;
    for (size_t n = 5u; n + 5u < nSamples; n++) {
        if (resp[n] > peakVal) {
            peakVal = resp[n];
            peakIdx = n;
        }
    }
    REQUIRE(std::fabs(peakVal - (double)outer) / (double)outer < 0.02);

    /* Sum normalized |ISI| at all non-zero symbol offsets k != 0 */
    double sumIsi = 0.0;
    for (int k = -10; k <= 10; k++) {
        if (k == 0)
            continue;
        ptrdiff_t idx = (ptrdiff_t)peakIdx + (ptrdiff_t)k * P25_MOD_SPS;
        if (idx >= 5 && (size_t)idx + 5u < nSamples)
            sumIsi += std::fabs(resp[(size_t)idx]) / peakVal;
    }

    REQUIRE(sumIsi < 0.06);
    double eyeOpening = 1.0 - 3.0 * sumIsi;
    REQUIRE(eyeOpening > 0.80);
}

TEST_CASE("P25 Motorola GRG_DEL zero-padded slots do not wipe patch", "[p25][trunk]")
{
    struct p25Trunk tr;
    p25Trunk_init(&tr, 851012500u);

    auto findPatch = [&](uint16_t member) -> uint16_t {
        for (size_t i = 0; i < P25_TRUNK_MAX_PATCHES; i++) {
            if (tr.patches[i].valid && tr.patches[i].member == member)
                return tr.patches[i].supergroup;
        }
        return 0u;
    };

    /* Add members 100 and 200 to supergroup 900 */
    uint8_t addTsbk[12] = { 0 };
    addTsbk[0] = 0x80u; /* LB=1, op=0x00 (OP_MOT_GRG_ADD) */
    addTsbk[1] = 0x90u; /* MFID_MOTO */
    addTsbk[2] = 0x03u; addTsbk[3] = 0x84u; /* sg = 900 */
    addTsbk[4] = 0x00u; addTsbk[5] = 0x64u; /* g1 = 100 */
    addTsbk[6] = 0x00u; addTsbk[7] = 0xC8u; /* g2 = 200 */
    p25Trunk_onTsbk(&tr, addTsbk, 1000LL);
    REQUIRE(findPatch(100u) == 900u);
    REQUIRE(findPatch(200u) == 900u);

    /* Delete member 100 with zero-padded GA2/GA3 -> 200 must survive! */
    uint8_t delOne[12] = { 0 };
    delOne[0] = 0x81u; /* LB=1, op=0x01 (OP_MOT_GRG_DEL) */
    delOne[1] = 0x90u;
    delOne[2] = 0x03u; delOne[3] = 0x84u; /* sg = 900 */
    delOne[4] = 0x00u; delOne[5] = 0x64u; /* g1 = 100, g2=0, g3=0 */
    p25Trunk_onTsbk(&tr, delOne, 1100LL);
    REQUIRE(findPatch(100u) == 0u);
    REQUIRE(findPatch(200u) == 900u);

    /* All-zero member slots still delete the entire supergroup */
    uint8_t delAll[12] = { 0 };
    delAll[0] = 0x81u;
    delAll[1] = 0x90u;
    delAll[2] = 0x03u; delAll[3] = 0x84u; /* sg = 900, g1=g2=g3=0 */
    p25Trunk_onTsbk(&tr, delAll, 1200LL);
    REQUIRE(findPatch(200u) == 0u);
}

TEST_CASE("P25 Trellis soft decode handles huge impulse spike", "[p25][fec]")
{
    uint8_t in[12] = { 0x80u, 0x00u, 0x12u, 0x34u, 0x56u, 0x78u,
                       0x9Au, 0xBCu, 0xDEu, 0xF0u, 0x00u, 0x00u };
    uint16_t crc = p25_crc16(in, 10u);
    in[10] = (uint8_t)(crc >> 8);
    in[11] = (uint8_t)(crc & 0xFFu);

    /* Encode 12 bytes -> 98 dibits using trellis FSM */
    static const uint8_t pairTbl[4][4][2] = {
        { { 0, 2 }, { 3, 0 }, { 0, 1 }, { 3, 3 } },
        { { 3, 2 }, { 0, 0 }, { 3, 1 }, { 0, 3 } },
        { { 2, 1 }, { 1, 3 }, { 2, 2 }, { 1, 0 } },
        { { 1, 1 }, { 2, 3 }, { 1, 2 }, { 2, 0 } }
    };
    static const uint8_t il[98] = {
         0,  1,  8,  9, 16, 17, 24, 25, 32, 33, 40, 41, 48, 49, 56, 57,
        64, 65, 72, 73, 80, 81, 88, 89, 96, 97,  2,  3, 10, 11, 18, 19,
        26, 27, 34, 35, 42, 43, 50, 51, 58, 59, 66, 67, 74, 75, 82, 83,
        90, 91,  4,  5, 12, 13, 20, 21, 28, 29, 36, 37, 44, 45, 52, 53,
        60, 61, 68, 69, 76, 77, 84, 85, 92, 93,  6,  7, 14, 15, 22, 23,
        30, 31, 38, 39, 46, 47, 54, 55, 62, 63, 70, 71, 78, 79, 86, 87,
        94, 95
    };
    static const float lvl[4] = { 1.0f, 3.0f, -1.0f, -3.0f };
    float deil[98];
    uint8_t st = 0u;
    for (int t = 0; t < 49; t++) {
        uint8_t ns = 0u;
        if (t < 48)
            ns = (uint8_t)((in[t / 4] >> (6 - 2 * (t % 4))) & 3u);
        deil[2 * t]     = lvl[pairTbl[st][ns][0]];
        deil[2 * t + 1] = lvl[pairTbl[st][ns][1]];
        st = ns;
    }
    float wire[98];
    for (int k = 0; k < 98; k++)
        wire[k] = deil[il[k]];

    /* Inject a massive 1e6 impulse spike on one symbol */
    wire[10] = 1e6f;
    uint8_t out[12] = { 0 };
    REQUIRE(p25_trellisDecodeSoft(wire, out));
    REQUIRE(memcmp(in, out, 12u) == 0);
}

TEST_CASE("P25 TX effective NAC prefers channel non-wildcard NAC", "[p25][tx]")
{
    channel_t ch;
    std::memset(&ch, 0, sizeof(ch));
    ch.mode = OPMODE_P25;

    /* Channel non-wildcard rxNac is sent */
    ch.p25.rxNac = 0x3A1u + 1u;
    REQUIRE(p25Tx_effectiveNac(&ch) == 0x3A1u);

    /* Channel wildcard $F7E / $F7F or Any: the default 0x293 */
    ch.p25.rxNac = 0xF7Eu + 1u;
    REQUIRE(p25Tx_effectiveNac(&ch) == 0x293u);
    ch.p25.rxNac = 0xF7Fu + 1u;
    REQUIRE(p25Tx_effectiveNac(&ch) == 0x293u);
    ch.p25.rxNac = 0u;
    REQUIRE(p25Tx_effectiveNac(&ch) == 0x293u);

    /* Non-P25 channel or NULL: the default */
    ch.mode = OPMODE_FM;
    ch.p25.rxNac = 0x3A1u + 1u;
    REQUIRE(p25Tx_effectiveNac(&ch) == 0x293u);
    REQUIRE(p25Tx_effectiveNac(nullptr) == 0x293u);
}

TEST_CASE("Channel routing getters: channel or built-in, never settings",
          "[p25][dmr][nxdn][tx]")
{
    channel_t ch;

    /* Unset: the built-in defaults */
    std::memset(&ch, 0, sizeof(ch));
    ch.mode = OPMODE_DMR;
    REQUIRE(dmrTx_chTalkgroup(&ch) == C62_DMR_TX_TG);
    REQUIRE_FALSE(dmrTx_chPrivate(&ch));
    REQUIRE(dmr_chSlot(&ch) == 0u);
    REQUIRE(dmr_chRxCc(&ch) == 0u);
    REQUIRE(dmrTx_chColourCode(&ch, false, 7) == 1u);
    REQUIRE(dmrTx_chColourCode(&ch, true, 7) == 7u);
    REQUIRE(dmrTx_chColourCode(&ch, true, -1) == 1u);
    ch.mode = OPMODE_NXDN;
    REQUIRE(nxdn_chRan(&ch) == 0u);
    REQUIRE(nxdnTx_chRan(&ch) == 0u);
    REQUIRE(nxdnTx_chTalkgroup(&ch) == 1u);
    ch.mode = OPMODE_P25;
    REQUIRE(p25_chNac(&ch) == 0u);
    REQUIRE(p25Tx_chTalkgroup(&ch) == 10u);

    /* Set: the channel's */
    ch.mode = OPMODE_DMR;
    ch.dmr.txTg = 91u;
    ch.dmr.dmr_timeslot = 2u;
    ch.dmr.rxColorCode = 3u;
    ch.dmr.txColorCode = 3u;
    ch.dmr.txFlags = DMR_CH_CC_SET | DMR_CH_TS_SET | DMR_CH_PRIVATE;
    REQUIRE(dmrTx_chTalkgroup(&ch) == 91u);
    REQUIRE(dmrTx_chPrivate(&ch));
    REQUIRE(dmr_chSlot(&ch) == 2u);
    REQUIRE(dmr_chRxCc(&ch) == 4u);
    REQUIRE(dmrTx_chColourCode(&ch, true, 7) == 3u);

    std::memset(&ch, 0, sizeof(ch));
    ch.mode = OPMODE_NXDN;
    ch.nxdn.ran = 12u + 1u;
    ch.nxdn.txTg = 4000u;
    REQUIRE(nxdn_chRan(&ch) == 13u);
    REQUIRE(nxdnTx_chRan(&ch) == 12u);
    REQUIRE(nxdnTx_chTalkgroup(&ch) == 4000u);

    std::memset(&ch, 0, sizeof(ch));
    ch.mode = OPMODE_P25;
    ch.p25.rxNac = 0x3A1u + 1u;
    ch.p25.txTg = 10200u;
    REQUIRE(p25_chNac(&ch) == 0x3A2u);
    REQUIRE(p25Tx_chTalkgroup(&ch) == 10200u);

    /* Another mode's block is never read */
    ch.mode = OPMODE_FM;
    REQUIRE(p25_chNac(&ch) == 0u);
    REQUIRE(p25Tx_chTalkgroup(&ch) == 10u);
    REQUIRE(dmrTx_chTalkgroup(&ch) == C62_DMR_TX_TG);
    REQUIRE(nxdn_chRan(&ch) == 0u);
}

namespace
{

void buildIdenTsbk(uint8_t out[12], uint8_t op, uint8_t idenId,
                   uint8_t chanType, uint32_t baseHz, uint32_t spacingHz)
{
    std::memset(out, 0, 12u);
    out[0] = (uint8_t)(0x80u | (op & 0x3Fu));
    out[1] = 0x00u; /* MFID_STD */
    out[2] = (uint8_t)(((idenId & 0x0Fu) << 4) | (chanType & 0x0Fu));
    uint16_t spRaw = (uint16_t)(spacingHz / 125u);
    out[4] = (uint8_t)((spRaw >> 8) & 0x03u);
    out[5] = (uint8_t)(spRaw & 0xFFu);
    uint32_t baseRaw = baseHz / 5u;
    out[6] = (uint8_t)((baseRaw >> 24) & 0xFFu);
    out[7] = (uint8_t)((baseRaw >> 16) & 0xFFu);
    out[8] = (uint8_t)((baseRaw >> 8) & 0xFFu);
    out[9] = (uint8_t)(baseRaw & 0xFFu);
}

void buildGrpGrantTsbk(uint8_t out[12], uint8_t opts, uint16_t ch,
                       uint16_t tgid, uint32_t src)
{
    std::memset(out, 0, 12u);
    out[0] = 0x80u; /* LB=1, OP_GRP_V_CH_GRANT (0x00) */
    out[1] = 0x00u;
    out[2] = opts;
    out[3] = (uint8_t)(ch >> 8);
    out[4] = (uint8_t)(ch & 0xFFu);
    out[5] = (uint8_t)(tgid >> 8);
    out[6] = (uint8_t)(tgid & 0xFFu);
    out[7] = (uint8_t)((src >> 16) & 0xFFu);
    out[8] = (uint8_t)((src >> 8) & 0xFFu);
    out[9] = (uint8_t)(src & 0xFFu);
}

void buildUuGrantTsbk(uint8_t out[12], uint16_t ch, uint32_t dst, uint32_t src)
{
    std::memset(out, 0, 12u);
    out[0] = (uint8_t)(0x80u | 0x04u); /* OP_UU_V_CH_GRANT */
    out[1] = 0x00u;
    out[2] = (uint8_t)(ch >> 8);
    out[3] = (uint8_t)(ch & 0xFFu);
    out[4] = (uint8_t)((dst >> 16) & 0xFFu);
    out[5] = (uint8_t)((dst >> 8) & 0xFFu);
    out[6] = (uint8_t)(dst & 0xFFu);
    out[7] = (uint8_t)((src >> 16) & 0xFFu);
    out[8] = (uint8_t)((src >> 8) & 0xFFu);
    out[9] = (uint8_t)(src & 0xFFu);
}

bool allowOnlyTg100(uint16_t tgid, uint8_t *prio, void *)
{
    if (tgid == 100u) {
        if (prio != nullptr)
            *prio = 4u;
        return true;
    }
    return false;
}

} /* namespace */

TEST_CASE("P25 trunking resolveChan and lastMiss diagnostics", "[p25][trunk]")
{
    struct p25Trunk tr;
    p25Trunk_init(&tr, 453012500u);

    uint32_t hz = 0u;
    bool tdma = false;

    /* No IDEN installed -> P25_MISS_NOIDEN */
    REQUIRE(p25Trunk_resolveChan(&tr, 0x0001u, &hz, &tdma) == P25_MISS_NOIDEN);

    uint8_t tsbk[12];
    buildGrpGrantTsbk(tsbk, 0x00u, 0x0001u, 100u, 1234u);
    auto act = p25Trunk_onTsbk(&tr, tsbk, 1000LL);
    REQUIRE_FALSE(act.retune);
    REQUIRE(tr.lastMiss.reason == P25_MISS_NOIDEN);
    REQUIRE(tr.lastMiss.tgid == 100u);

    /* IDEN 0: 453.000 MHz FDMA (in band) */
    buildIdenTsbk(tsbk, 0x34u, 0u, 0u, 453000000u, 12500u);
    p25Trunk_onTsbk(&tr, tsbk, 1050LL);
    /* IDEN 1: 851.000 MHz FDMA (out of C62 band) */
    buildIdenTsbk(tsbk, 0x3Du, 1u, 0u, 851000000u, 12500u);
    p25Trunk_onTsbk(&tr, tsbk, 1060LL);
    /* IDEN 2: 454.000 MHz TDMA 2-slot (chanType=3) */
    buildIdenTsbk(tsbk, 0x33u, 2u, 3u, 454000000u, 12500u);
    p25Trunk_onTsbk(&tr, tsbk, 1070LL);

    REQUIRE(p25Trunk_resolveChan(&tr, 0x0002u, &hz, &tdma) == P25_MISS_NONE);
    REQUIRE(hz == 453025000u);
    REQUIRE_FALSE(tdma);

    REQUIRE(p25Trunk_resolveChan(&tr, 0x1001u, &hz, &tdma) == P25_MISS_BAND);
    REQUIRE(hz == 851012500u);

    REQUIRE(p25Trunk_resolveChan(&tr, 0x2004u, &hz, &tdma) == P25_MISS_TDMA);
    REQUIRE(tdma);
    REQUIRE(hz == 454025000u);

    /* TDMA grant records P25_MISS_TDMA and logs into P25Status recent */
    p25Status_reset(453012500u);
    buildGrpGrantTsbk(tsbk, 0x00u, 0x2004u, 200u, 5555u);
    act = p25Trunk_onTsbk(&tr, tsbk, 1100LL);
    REQUIRE_FALSE(act.retune);
    REQUIRE(tr.lastMiss.reason == P25_MISS_TDMA);
    p25Status_setTrunk(&tr, 1100LL);
    struct p25Status st;
    p25_getStatus(&st);
    REQUIRE(st.nRecent >= 1u);
    REQUIRE(st.recent[0].missReason == (uint8_t)P25_MISS_TDMA);
    REQUIRE(st.recent[0].vcHz == 454025000u);

    /* Follow disabled -> P25_MISS_NOFOLLOW */
    p25Trunk_setOptions(&tr, false, false);
    buildGrpGrantTsbk(tsbk, 0x00u, 0x0002u, 100u, 1234u);
    act = p25Trunk_onTsbk(&tr, tsbk, 1200LL);
    REQUIRE_FALSE(act.retune);
    REQUIRE(tr.lastMiss.reason == P25_MISS_NOFOLLOW);

    /* Encrypted grant with showEnc=false -> P25_MISS_ENC */
    p25Trunk_setOptions(&tr, true, false);
    buildGrpGrantTsbk(tsbk, 0x40u, 0x0002u, 101u, 1234u);
    act = p25Trunk_onTsbk(&tr, tsbk, 1300LL);
    REQUIRE_FALSE(act.retune);
    REQUIRE(tr.lastMiss.reason == P25_MISS_ENC);
}

TEST_CASE("P25 trunking tuning knobs: hangMs, emergAny, followUu", "[p25][trunk]")
{
    struct p25Trunk tr;
    p25Trunk_init(&tr, 453012500u);
    uint8_t tsbk[12];
    buildIdenTsbk(tsbk, 0x34u, 0u, 0u, 453000000u, 12500u);
    p25Trunk_onTsbk(&tr, tsbk, 1000LL);

    /* followUu=false blocks UU grants; followUu=true follows them */
    p25Trunk_setTuning(&tr, 4000u, false, false);
    buildUuGrantTsbk(tsbk, 0x0002u, 10001u, 10002u);
    auto act = p25Trunk_onTsbk(&tr, tsbk, 1100LL);
    REQUIRE_FALSE(act.retune);
    REQUIRE(tr.lastMiss.reason == P25_MISS_FILTER);

    p25Trunk_setTuning(&tr, 4000u, false, true);
    act = p25Trunk_onTsbk(&tr, tsbk, 1200LL);
    REQUIRE(act.retune);
    REQUIRE(act.toVc);
    /* Return cleanly via TDU -> custom 4000 ms hangtime armed */
    act = p25Trunk_onTdu(&tr, 1500LL);
    REQUIRE(act.retune);
    p25Trunk_ccReturned(&tr, 1550LL);
    REQUIRE(tr.hangActive);
    p25Trunk_tick(&tr, 4000LL); /* 2500 ms after 1500 -> still active */
    REQUIRE(tr.hangActive);
    p25Trunk_tick(&tr, 5500LL); /* 4000 ms after 1500 -> expired */
    REQUIRE_FALSE(tr.hangActive);

    /* emergAny bypasses allow-list and TG hold */
    p25Trunk_setFilter(&tr, allowOnlyTg100, nullptr, nullptr);
    p25Trunk_setHoldTg(&tr, 100u);
    p25Trunk_setTuning(&tr, 2000u, false, true);
    buildGrpGrantTsbk(tsbk, 0x80u, 0x0003u, 911u, 7777u); /* emergency */
    act = p25Trunk_onTsbk(&tr, tsbk, 6000LL);
    REQUIRE_FALSE(act.retune);
    REQUIRE(tr.lastMiss.reason == P25_MISS_FILTER);

    p25Trunk_setTuning(&tr, 2000u, true, true);
    act = p25Trunk_onTsbk(&tr, tsbk, 6100LL);
    REQUIRE(act.retune);
    REQUIRE(act.toVc);
    REQUIRE(tr.activeGrant.tgid == 911u);
    REQUIRE(tr.activeGrant.emergency);
}

TEST_CASE("P25 trunking voice mismatch, patchMember, and low-quality CC hunt",
          "[p25][trunk]")
{
    struct p25Trunk tr;
    p25Trunk_init(&tr, 453012500u);
    const uint32_t ccs[2] = { 453012500u, 453112500u };
    p25Trunk_setSiteCcs(&tr, ccs, 2u);

    uint8_t tsbk[12];
    buildIdenTsbk(tsbk, 0x34u, 0u, 0u, 453000000u, 12500u);
    p25Trunk_onTsbk(&tr, tsbk, 1000LL);

    /* Install Motorola patch: supergroup 900 -> member 100 */
    uint8_t patch[12] = { 0 };
    patch[0] = 0x80u;
    patch[1] = 0x90u;
    patch[2] = 0x03u; patch[3] = 0x84u; /* sg = 900 */
    patch[4] = 0x00u; patch[5] = 0x64u; /* member = 100 */
    p25Trunk_onTsbk(&tr, patch, 1050LL);
    REQUIRE(p25Trunk_patchMember(&tr, 900u, 1060LL) == 100u);
    REQUIRE(p25Trunk_patchMember(&tr, 901u, 1060LL) == 0u);

    /* Follow grant for supergroup 900 */
    buildGrpGrantTsbk(tsbk, 0x00u, 0x0002u, 900u, 4444u);
    auto act = p25Trunk_onTsbk(&tr, tsbk, 1100LL);
    REQUIRE(act.retune);
    REQUIRE(p25Trunk_tgMatchesGrant(&tr, 900u, 1150LL));
    REQUIRE(p25Trunk_tgMatchesGrant(&tr, 100u, 1150LL));
    REQUIRE_FALSE(p25Trunk_tgMatchesGrant(&tr, 200u, 1150LL));

    /* Voice mismatch returns to CC immediately without arming hangtime */
    act = p25Trunk_onVoiceMismatch(&tr, 1200LL);
    REQUIRE(act.retune);
    REQUIRE_FALSE(act.toVc);
    REQUIRE_FALSE(tr.hangActive);
    p25Trunk_ccReturned(&tr, 1250LL);

    /* Sustained <50% CC quality for >= P25_TRUNK_LOW_QUAL_MS hunts to CC #2 */
    long long tMs = 2000LL;
    bool hunted = false;
    for (int step = 0; step < 30; step++) {
        /* 1 good TSBK every 500 ms + 5 bad TSBKs -> ~17% quality, CC not lost */
        p25Trunk_onTsbk(&tr, patch, tMs);
        for (int b = 0; b < 5; b++)
            p25Trunk_onTsbkBad(&tr, tMs + 10LL * b);
        auto tickAct = p25Trunk_tick(&tr, tMs + 100LL);
        if (tickAct.retune && tickAct.targetHz == 453112500u) {
            hunted = true;
            break;
        }
        tMs += 500LL;
    }
    REQUIRE(hunted);
}

TEST_CASE("P25 status temporary lockouts and Monitor All flag", "[p25][status]")
{
    p25Status_reset(453012500u);
    p25Status_clearLockouts();
    p25Status_setFilter(0u, true, false);
    p25Status_setMonitorAll(false);

    struct p25Call c;
    std::memset(&c, 0, sizeof(c));
    c.ids = true;
    c.group = true;
    c.tgid = 500u;

    REQUIRE(p25Status_lockoutCount() == 0u);
    REQUIRE(p25Status_wanted(&c));

    /* Toggle on locks out TG 500 */
    REQUIRE(p25Status_lockoutToggle(500u));
    REQUIRE(p25Status_isLockedOut(500u));
    REQUIRE(p25Status_lockoutCount() == 1u);
    REQUIRE_FALSE(p25Status_wanted(&c));

    /* Monitor All flag updates filter state */
    p25Status_setMonitorAll(true);
    struct p25Filter f;
    p25Status_getFilter(&f);
    REQUIRE(f.monitorAll);
    /* Explicit lockout still suppresses TG 500 */
    REQUIRE_FALSE(p25Status_wanted(&c));

    /* Toggle off restores TG 500 */
    REQUIRE_FALSE(p25Status_lockoutToggle(500u));
    REQUIRE_FALSE(p25Status_isLockedOut(500u));
    REQUIRE(p25Status_wanted(&c));

    /* Fill beyond P25_MAX_LOCKOUTS: oldest entry (1) is evicted FIFO */
    for (uint16_t tg = 1u; tg <= (uint16_t)(P25_MAX_LOCKOUTS + 1u); tg++)
        REQUIRE(p25Status_lockoutToggle(tg));
    REQUIRE(p25Status_lockoutCount() == P25_MAX_LOCKOUTS);
    REQUIRE_FALSE(p25Status_isLockedOut(1u));
    REQUIRE(p25Status_isLockedOut(2u));
    REQUIRE(p25Status_isLockedOut((uint16_t)(P25_MAX_LOCKOUTS + 1u)));

    p25Status_clearLockouts();
    p25Status_setMonitorAll(false);
    REQUIRE(p25Status_lockoutCount() == 0u);
}
