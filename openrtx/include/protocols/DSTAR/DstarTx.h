/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_DSTAR_TX_H
#define OPENRTX_DSTAR_TX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "protocols/DSTAR/DstarFec.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * D-STAR DV (JARL D-STAR Standard) frame builders and 4800 baud GMSK
 * (BT = 0.5) modulator at 48 kHz (10 samples/bit):
 *   - Preamble: 64 bits of 0x55 LSB-first (1010...10)
 *   - Frame Sync: 15 bits 111011001010000 (0x7650 with preceding 0)
 *   - Header: 660 bits (41B + 2 flush bits -> K=3 conv -> 24x28 -> PN7)
 *   - Voice Frame: 96 bits (9B AMBE 3600x2400 + 3B slow data/sync, LSB-first)
 *   - End-of-TX: 9B AMBE silence + 6B {0x55,0x55,0x55,0x55,0xC8,0x7A} (120 bits)
 */

#define DSTAR_TX_PREAMBLE_BITS   64u
#define DSTAR_TX_FS_BITS         15u
#define DSTAR_TX_HEADER_BITS     (DSTAR_TX_PREAMBLE_BITS + DSTAR_TX_FS_BITS + DSTAR_HDR_BITS)
#define DSTAR_TX_VOICE_BITS      DSTAR_DV_FRAME_BITS
#define DSTAR_TX_EOT_BITS        120u /* 72 bits silence + 48 bits EOT sync */

#define DSTAR_MOD_RATE           48000u
#define DSTAR_MOD_SPS            10u
#define DSTAR_MOD_TAPS           41u
#define DSTAR_MOD_FRAME_SAMPLES  (DSTAR_DV_FRAME_BITS * DSTAR_MOD_SPS) /* 960 = 20 ms */

/**
 * \brief Call metadata for D-STAR DV transmission.
 *
 * Callsign fields are 8 ASCII characters, uppercase and space-padded;
 * my2 is 4 ASCII characters; text is 20 ASCII characters (slow-data message).
 */
struct dstarTxCall {
    uint8_t flag1;
    uint8_t flag2;
    uint8_t flag3;
    char    rpt2[8];
    char    rpt1[8];
    char    ur[8];
    char    my[8];
    char    my2[4];
    char    text[20];
};

/**
 * \brief Format a callsign string into an 8-char uppercase space-padded field.
 *
 * If setting is NULL, empty, or all-whitespace, fallback (8 chars) is used;
 * if fallback is NULL, 8 spaces are written.
 *
 * @param setting: input callsign string (may be NULL).
 * @param fallback: optional 8-char fallback (may be NULL).
 * @param out: 8-byte destination buffer (not NUL-terminated).
 */
void dstarTx_callsign8(const char *setting, const char *fallback, char out[8]);

/**
 * \brief Format a repeater callsign (RPT1/RPT2) so a trailing "<space><A-Z>"
 *        module letter lands at column 8 (index 7), e.g. "W1AW B" -> "W1AW   B".
 *
 * Empty or all-whitespace input yields an empty string "".
 *
 * @param in: input repeater string (may be NULL).
 * @param out: 9-byte NUL-terminated destination buffer.
 */
void dstarTx_formatRpt(const char *in, char out[9]);

/**
 * \brief Resolve the TX RPT1/RPT2 header fields. RPT1 is rpt1Set, or when
 *        empty derived from a channel name "<CALL> <A-D>"; RPT2 is rpt2Set,
 *        or when empty on a repeater RPT1 with 'G' at column 8.
 *
 * @param rpt1Set: configured RPT1 (may be NULL or empty).
 * @param rpt2Set: configured RPT2 (may be NULL or empty).
 * @param chName: channel name (may be NULL).
 * @param rpt1: 8-byte destination, space-padded (not NUL-terminated).
 * @param rpt2: 8-byte destination, space-padded (not NUL-terminated).
 */
void dstarTx_resolveRpt(const char *rpt1Set, const char *rpt2Set,
                        const char *chName, char rpt1[8], char rpt2[8]);

/**
 * \brief Whether an 8-char RPT1 field names a repeater (not blank, not
 *        "DIRECT").
 */
bool dstarTx_isRpt(const char rpt1[8]);

/**
 * \brief Format a 4-char MY2 suffix (uppercase, space-padded; default "    ").
 *
 * @param setting: input suffix string (may be NULL).
 * @param out: 4-byte destination buffer (not NUL-terminated).
 */
void dstarTx_ext4(const char *setting, char out[4]);

/**
 * \brief Format a 20-char slow-data text message (space-padded; default
 *        "Ultra 62 C62        ").
 *
 * @param text: input message string (may be NULL).
 * @param out: 20-byte destination buffer (not NUL-terminated).
 */
void dstarTx_text20(const char *text, char out[20]);

/**
 * \brief Build the 41-byte D-STAR radio header (including little-endian CRC-16).
 *
 * @param hdr41: destination 41-byte header buffer.
 * @param call: call metadata.
 */
void dstarTx_buildHeaderBytes(uint8_t hdr41[DSTAR_HDR_BYTES],
                              const struct dstarTxCall *call);

/**
 * \brief Build the complete header transmission bit sequence:
 *        64-bit preamble + 15-bit frame sync + 660-bit FEC/interleaved/scrambled
 *        radio header (739 bits total, one bit per byte).
 *
 * @param bits: destination buffer of DSTAR_TX_HEADER_BITS bytes.
 * @param call: call metadata.
 * @return number of bits written (DSTAR_TX_HEADER_BITS).
 */
size_t dstarTx_headerBits(uint8_t bits[DSTAR_TX_HEADER_BITS],
                          const struct dstarTxCall *call);

/**
 * \brief Build one 96-bit D-STAR DV voice frame (LSB-first air bit order).
 *
 * Frame (frameSeq % 21 == 0) carries unscrambled Data Sync {0x55, 0x2D, 0x16}.
 * Other frames carry scrambled slow data: even superframes send the embedded
 * 41-byte header (0x55 x 8 + 0x51) for late-entry recovery; odd superframes
 * send the 20-char text message (0x40..0x43); unused slots send idle 0x66.
 *
 * @param bits: destination buffer of 96 bits (one bit per byte, 0 or 1).
 * @param ambe9: 9-byte AMBE 3600x2400 voice payload (NULL uses silence).
 * @param hdr41: optional 41-byte header for slow-data late-entry embedding.
 * @param call: optional call metadata (for slow-data text).
 * @param frameSeq: 0-based voice frame counter within the transmission.
 */
void dstarTx_voiceFrameBits(uint8_t bits[DSTAR_TX_VOICE_BITS],
                            const uint8_t ambe9[DSTAR_DV_VOICE_BYTES],
                            const uint8_t hdr41[DSTAR_HDR_BYTES],
                            const struct dstarTxCall *call,
                            uint32_t frameSeq);

/**
 * \brief Build the 120-bit End-of-TX sequence (9B AMBE silence + 6B EOT sync,
 *        LSB-first air bit order).
 *
 * @param bits: destination buffer of DSTAR_TX_EOT_BITS bytes.
 * @return number of bits written (DSTAR_TX_EOT_BITS).
 */
size_t dstarTx_eotBits(uint8_t bits[DSTAR_TX_EOT_BITS]);

/**
 * \brief Copy the standard 9-byte D-STAR AMBE 3600x2400 silence frame.
 *
 * @param ambe9: destination 9-byte buffer.
 */
void dstarTx_silence(uint8_t ambe9[DSTAR_DV_VOICE_BYTES]);

/**
 * D-STAR 4800 baud GMSK (BT = 0.5) modulator state at 48 kHz (10 sps).
 */
struct dstarMod {
    float  h[DSTAR_MOD_TAPS];
    float  gain;    /**< Scale from bit {-1, +1} to int16 sample */
    int8_t hist[4]; /**< Last 4 bit symbols {-1, +1} */
};

/**
 * \brief Initialise the D-STAR 4800 baud GMSK (BT = 0.5) modulator at 48 kHz.
 *
 * @param m: modulator instance.
 * @param dev: sample value of a sustained +1 bit (+1200 Hz deviation;
 *             negative for inverting TX baseband chains).
 */
void dstarMod_init(struct dstarMod *m, float dev);

/**
 * \brief Modulate nBits bits into (nBits * DSTAR_MOD_SPS) int16 samples at 48 kHz.
 *
 * Bit mapping: 1 -> +dev (+1200 Hz), 0 -> -dev (-1200 Hz).
 *
 * @param m: modulator instance.
 * @param bits: input bits, one bit per byte (0 or 1).
 * @param nBits: number of input bits.
 * @param out: output buffer for (nBits * DSTAR_MOD_SPS) int16 samples.
 */
void dstarMod_bits(struct dstarMod *m, const uint8_t *bits, size_t nBits,
                   int16_t *out);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_DSTAR_TX_H */
