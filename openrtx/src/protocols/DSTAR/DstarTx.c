/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <math.h>
#include <string.h>
#include "protocols/DSTAR/DstarTx.h"

/* 15-bit JARL D-STAR Header Frame Sync: 111011001010000 */
#define DSTAR_TX_FS_15 0x7650u

/* GMSK BT = 0.5 shaping parameter: alpha = pi * BT * sqrt(2 / ln(2)) */
#define GMSK_ALPHA     2.6682231283f
#define SQRT_PI_F      1.7724538509f

/* =========================================================================
 * Field Formatting Helpers
 * ========================================================================= */

void dstarTx_callsign8(const char *setting, const char *fallback, char out[8])
{
    if (out == NULL)
        return;

    memset(out, ' ', 8u);
    bool hasChar = false;

    if (setting != NULL) {
        for (size_t i = 0u; i < 8u && setting[i] != '\0'; i++) {
            unsigned char c = (unsigned char)setting[i];
            if (c >= 'a' && c <= 'z')
                c = (unsigned char)(c - 'a' + 'A');
            if (c >= 0x20u && c <= 0x7Eu) {
                out[i] = (char)c;
                if (c != ' ')
                    hasChar = true;
            }
        }
    }

    if (!hasChar && fallback != NULL) {
        for (size_t i = 0u; i < 8u && fallback[i] != '\0'; i++)
            out[i] = fallback[i];
    }
}

void dstarTx_formatRpt(const char *in, char out[9])
{
    if (out == NULL)
        return;

    out[0] = '\0';
    if (in == NULL)
        return;

    /* Trim leading spaces */
    while (*in == ' ')
        in++;

    char tmp[9];
    size_t len = 0u;
    while (in[len] != '\0' && len < 8u) {
        unsigned char c = (unsigned char)in[len];
        if (c >= 'a' && c <= 'z')
            c = (unsigned char)(c - 'a' + 'A');
        tmp[len] = (c >= 0x20u && c <= 0x7Eu) ? (char)c : ' ';
        len++;
    }
    while (len > 0u && tmp[len - 1u] == ' ')
        len--;

    if (len == 0u)
        return;

    /* If trimmed input ends with "<space><A-Z>" and len <= 8, pad so module
     * lands at index 7 */
    if (len >= 3u && tmp[len - 2u] == ' '
        && tmp[len - 1u] >= 'A' && tmp[len - 1u] <= 'Z') {
        char mod = tmp[len - 1u];
        size_t baseLen = len - 2u;
        while (baseLen > 0u && tmp[baseLen - 1u] == ' ')
            baseLen--;
        if (baseLen > 0u && baseLen <= 7u) {
            memset(out, ' ', 8u);
            memcpy(out, tmp, baseLen);
            out[7] = mod;
            out[8] = '\0';
            return;
        }
    }

    memset(out, ' ', 8u);
    memcpy(out, tmp, len);
    out[8] = '\0';
}

static bool deriveRptFromChannelName(const char *name, char rpt1Out[9])
{
    if (name == NULL || rpt1Out == NULL)
        return false;

    while (*name == ' ')
        name++;
    size_t len = strlen(name);
    while (len > 0u && name[len - 1u] == ' ')
        len--;
    if (len < 5u || len > 8u)
        return false;

    char mod = name[len - 1u];
    if (mod >= 'a' && mod <= 'z')
        mod = (char)(mod - 'a' + 'A');
    if (mod != 'A' && mod != 'B' && mod != 'C' && mod != 'D')
        return false;
    if (name[len - 2u] != ' ')
        return false;

    size_t baseLen = len - 2u;
    while (baseLen > 0u && name[baseLen - 1u] == ' ')
        baseLen--;
    if (baseLen < 3u || baseLen > 6u)
        return false;

    bool hasDigit = false;
    char base[7];
    for (size_t i = 0u; i < baseLen; i++) {
        char c = name[i];
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 'a' + 'A');
        if (c >= '0' && c <= '9')
            hasDigit = true;
        else if (c < 'A' || c > 'Z')
            return false;
        base[i] = c;
    }
    if (!hasDigit)
        return false;

    memset(rpt1Out, ' ', 8u);
    memcpy(rpt1Out, base, baseLen);
    rpt1Out[7] = mod;
    rpt1Out[8] = '\0';
    return true;
}

void dstarTx_resolveRpt(const char *rpt1Set, const char *rpt2Set,
                        const char *chName, char rpt1[8], char rpt2[8])
{
    char fmt[9];
    dstarTx_formatRpt(rpt1Set, fmt);
    if (fmt[0] == '\0')
        (void)deriveRptFromChannelName(chName, fmt);
    dstarTx_callsign8(fmt, "        ", rpt1);

    dstarTx_formatRpt(rpt2Set, fmt);
    dstarTx_callsign8(fmt, "        ", rpt2);

    if (dstarTx_isRpt(rpt1) && memcmp(rpt2, "        ", 8u) == 0) {
        memcpy(rpt2, rpt1, 7u);
        rpt2[7] = 'G';
    }
}

bool dstarTx_isRpt(const char rpt1[8])
{
    return memcmp(rpt1, "        ", 8u) != 0
           && memcmp(rpt1, "DIRECT  ", 8u) != 0;
}

void dstarTx_ext4(const char *setting, char out[4])
{
    if (out == NULL)
        return;

    memset(out, ' ', 4u);

    if (setting != NULL) {
        for (size_t i = 0u; i < 4u && setting[i] != '\0'; i++) {
            unsigned char c = (unsigned char)setting[i];
            if (c >= 'a' && c <= 'z')
                c = (unsigned char)(c - 'a' + 'A');
            if (c >= 0x20u && c <= 0x7Eu)
                out[i] = (char)c;
        }
    }
}

void dstarTx_text20(const char *text, char out[20])
{
    if (out == NULL)
        return;

    memset(out, ' ', 20u);
    bool hasChar = false;

    if (text != NULL) {
        for (size_t i = 0u; i < 20u && text[i] != '\0'; i++) {
            unsigned char c = (unsigned char)text[i];
            if (c >= 0x20u && c <= 0x7Eu) {
                out[i] = (char)c;
                if (c != ' ')
                    hasChar = true;
            }
        }
    }

    if (!hasChar)
        memcpy(out, "Ultra 62 C62        ", 20u);
}

/* =========================================================================
 * Bit Packing & Frame Builders (LSB-first air order)
 * ========================================================================= */

static void packBytesLsb(const uint8_t *bytes, size_t nBytes, uint8_t *bits)
{
    for (size_t i = 0u; i < nBytes; i++) {
        uint8_t b = bytes[i];
        for (size_t bit = 0u; bit < 8u; bit++)
            bits[i * 8u + bit] = (uint8_t)((b >> bit) & 1u);
    }
}

static void copyPadded(uint8_t *dst, const char *src, size_t n)
{
    memset(dst, ' ', n);
    if (src == NULL)
        return;

    for (size_t i = 0u; i < n; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == 0x00u)
            break;
        dst[i] = (c >= 0x20u && c <= 0x7Eu) ? c : (uint8_t)' ';
    }
}

void dstarTx_buildHeaderBytes(uint8_t hdr41[DSTAR_HDR_BYTES],
                              const struct dstarTxCall *call)
{
    if (hdr41 == NULL || call == NULL)
        return;

    memset(hdr41, ' ', DSTAR_HDR_BYTES);
    hdr41[0] = call->flag1;
    hdr41[1] = call->flag2;
    hdr41[2] = call->flag3;
    copyPadded(hdr41 + 3u,  call->rpt2, 8u);
    copyPadded(hdr41 + 11u, call->rpt1, 8u);
    copyPadded(hdr41 + 19u, call->ur,   8u);
    copyPadded(hdr41 + 27u, call->my,   8u);
    copyPadded(hdr41 + 35u, call->my2,  4u);
    dstarFec_addCrc16(hdr41, DSTAR_HDR_BYTES);
}

size_t dstarTx_headerBits(uint8_t bits[DSTAR_TX_HEADER_BITS],
                          const struct dstarTxCall *call)
{
    if (bits == NULL || call == NULL)
        return 0u;

    /* 64-bit bit sync: 0x55 LSB-first = 1, 0, 1, 0, ..., 1, 0 */
    for (size_t i = 0u; i < DSTAR_TX_PREAMBLE_BITS; i++)
        bits[i] = (uint8_t)((i & 1u) == 0u ? 1u : 0u);

    /* 15-bit JARL Frame Sync: 111011001010000 (bits 14..0 of 0x7650) */
    for (size_t i = 0u; i < DSTAR_TX_FS_BITS; i++) {
        bits[DSTAR_TX_PREAMBLE_BITS + i] =
            (uint8_t)((DSTAR_TX_FS_15 >> (DSTAR_TX_FS_BITS - 1u - i)) & 1u);
    }

    uint8_t hdr41[DSTAR_HDR_BYTES];
    dstarTx_buildHeaderBytes(hdr41, call);
    dstarFec_encodeHeader(hdr41, &bits[DSTAR_TX_PREAMBLE_BITS + DSTAR_TX_FS_BITS]);

    return DSTAR_TX_HEADER_BITS;
}

static void buildSlowMini(uint8_t mini[6], const uint8_t hdr41[DSTAR_HDR_BYTES],
                          const struct dstarTxCall *call, uint32_t superframe,
                          uint32_t pair)
{
    /* Default idle slow-data mini-packet: 0x66 filler */
    memset(mini, 0x66u, 6u);

    /* Even superframes carry the 41-byte embedded header (9 mini-packets) */
    if (hdr41 != NULL && (superframe & 1u) == 0u) {
        if (pair < 8u) {
            mini[0] = 0x55u;
            memcpy(&mini[1], &hdr41[pair * 5u], 5u);
            return;
        }
        if (pair == 8u) {
            mini[0] = 0x51u;
            mini[1] = hdr41[40];
            return;
        }
        return;
    }

    /* Odd superframes (or when hdr41 is NULL) carry the 20-char text message */
    if (call != NULL && pair < 4u) {
        mini[0] = (uint8_t)(0x40u + pair);
        copyPadded(&mini[1], &call->text[pair * 5u], 5u);
    }
}

void dstarTx_voiceFrameBits(uint8_t bits[DSTAR_TX_VOICE_BITS],
                            const uint8_t ambe9[DSTAR_DV_VOICE_BYTES],
                            const uint8_t hdr41[DSTAR_HDR_BYTES],
                            const struct dstarTxCall *call,
                            uint32_t frameSeq)
{
    if (bits == NULL)
        return;

    uint8_t frame[DSTAR_DV_FRAME_BYTES];
    if (ambe9 != NULL)
        memcpy(frame, ambe9, DSTAR_DV_VOICE_BYTES);
    else
        memcpy(frame, dstarSilenceAmbe, DSTAR_DV_VOICE_BYTES);

    uint32_t slot = frameSeq % DSTAR_SUPERFRAME_LEN;
    if (slot == 0u) {
        /* Unscrambled Data Sync on frame 0 of each 21-frame superframe */
        memcpy(&frame[DSTAR_DV_VOICE_BYTES], dstarDataSync,
               DSTAR_DV_SLOW_BYTES);
    } else {
        uint32_t superframe = frameSeq / DSTAR_SUPERFRAME_LEN;
        uint32_t pair = (slot - 1u) / 2u;
        uint32_t half = (slot - 1u) % 2u;
        uint8_t mini[6];
        buildSlowMini(mini, hdr41, call, superframe, pair);

        uint8_t slow3[DSTAR_DV_SLOW_BYTES];
        memcpy(slow3, &mini[half * 3u], DSTAR_DV_SLOW_BYTES);
        dstarFec_scrambleSlowData(slow3);
        memcpy(&frame[DSTAR_DV_VOICE_BYTES], slow3, DSTAR_DV_SLOW_BYTES);
    }

    packBytesLsb(frame, DSTAR_DV_FRAME_BYTES, bits);
}

size_t dstarTx_eotBits(uint8_t bits[DSTAR_TX_EOT_BITS])
{
    if (bits == NULL)
        return 0u;

    packBytesLsb(dstarSilenceAmbe, DSTAR_DV_VOICE_BYTES, bits);
    packBytesLsb(dstarEotSync, sizeof(dstarEotSync), &bits[72]);
    return DSTAR_TX_EOT_BITS;
}

void dstarTx_silence(uint8_t ambe9[DSTAR_DV_VOICE_BYTES])
{
    if (ambe9 == NULL)
        return;

    memcpy(ambe9, dstarSilenceAmbe, DSTAR_DV_VOICE_BYTES);
}

/* =========================================================================
 * 4800 baud GMSK (BT = 0.5) Modulator at 48 kHz (10 samples/bit)
 * ========================================================================= */

static float gmskPulse(float u)
{
    /*
     * Integral of the Gaussian impulse response over one bit interval [-0.5, +0.5]:
     *   h(u) = (alpha / sqrt(pi)) * integral_{-0.5}^{0.5} exp(-alpha^2 * (u - tau)^2) dtau
     * Evaluated via 16-point midpoint quadrature (< 1e-7 error, uses only expf).
     */
    const int N = 16;
    const float dt = 1.0f / (float)N;
    float acc = 0.0f;
    for (int k = 0; k < N; k++) {
        float tau = -0.5f + ((float)k + 0.5f) * dt;
        float x = GMSK_ALPHA * (u - tau);
        acc += expf(-(x * x));
    }
    return acc * dt * (GMSK_ALPHA / SQRT_PI_F);
}

void dstarMod_init(struct dstarMod *m, float dev)
{
    if (m == NULL)
        return;

    memset(m, 0, sizeof(*m));
    const int half = (int)(DSTAR_MOD_TAPS / 2u);
    float dc = 0.0f;
    for (int i = 0; i < (int)DSTAR_MOD_TAPS; i++) {
        float u = (float)(i - half) / (float)DSTAR_MOD_SPS;
        m->h[i] = gmskPulse(u);
        if ((i % (int)DSTAR_MOD_SPS) == 0)
            dc += m->h[i];
    }
    m->gain = (dc > 0.0f) ? (dev / dc) : dev;
}

void dstarMod_bits(struct dstarMod *m, const uint8_t *bits, size_t nBits,
                   int16_t *out)
{
    if (m == NULL || bits == NULL || out == NULL)
        return;

    for (size_t k = 0u; k < nBits; k++) {
        int8_t cur = (bits[k] & 1u) ? 1 : -1;
        int8_t sym[5] = {
            m->hist[0], m->hist[1], m->hist[2], m->hist[3], cur
        };

        for (unsigned p = 0u; p < DSTAR_MOD_SPS; p++) {
            float y = m->h[p]       * (float)sym[4]
                    + m->h[p + 10u] * (float)sym[3]
                    + m->h[p + 20u] * (float)sym[2]
                    + m->h[p + 30u] * (float)sym[1];
            if (p == 0u)
                y += m->h[40] * (float)sym[0];
            y *= m->gain;

            int32_t v = (y >= 0.0f) ? (int32_t)(y + 0.5f) : (int32_t)(y - 0.5f);
            if (v > 32767)
                v = 32767;
            else if (v < -32768)
                v = -32768;
            out[k * DSTAR_MOD_SPS + p] = (int16_t)v;
        }

        m->hist[0] = sym[1];
        m->hist[1] = sym[2];
        m->hist[2] = sym[3];
        m->hist[3] = sym[4];
    }
}
