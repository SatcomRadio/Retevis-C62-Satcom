/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_YSF_TX_H
#define OPENRTX_YSF_TX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "core/cps.h"
#include "core/settings.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Yaesu System Fusion (YSF) Phase-1 DN (DT=2, V/D Mode 2) frame builders
 * and C4FM 4FSK modulator:
 *   - 4800 baud 4FSK, Root-Raised-Cosine (roll-off 0.2) at 48 kHz (10 sps)
 *   - 960 bits (480 dibits, 100 ms) per frame, modulated in 50 ms halves
 *   - Header (FI=0) and Terminator (FI=2): Long DCH CSD1 (dst+src) & CSD2
 *   - Comm DN (FI=1, DT=2): Short DCH (FN=0..5) + 5x 104-bit VD2 AMBE+2
 */

#define YSF_TX_HEADERS       2
#define YSF_TX_TERMINATORS   2
#define YSF_TX_FRAME_BITS    960
#define YSF_TX_FRAME_DIBITS  480

#define YSF_MOD_RATE         48000
#define YSF_MOD_SPS          10
#define YSF_MOD_TAPS         81
#define YSF_MOD_HALF_DIBITS  240
#define YSF_MOD_HALF_SAMPLES 2400

/**
 * \brief Call metadata for YSF DN transmission.
 *
 * Callsign fields are 10 ASCII characters, uppercase and space-padded;
 * radioId is 5 ASCII characters, uppercase alphanumeric and space-padded.
 */
struct ysfTxCall {
    char src[10];
    char dst[10];
    char down[10];
    char up[10];
    char radioId[5];
    uint8_t dgId;
};

/**
 * \brief Validate and clamp a YSF TX DG-ID setting (0..99, else 0).
 *
 * @param setting: configured DG-ID value.
 * @return DG-ID in 0..99.
 */
uint8_t ysfTx_dgId(uint8_t setting);

/**
 * \brief Effective YSF TX DG-ID, from the channel only (0 = DG-ID 00).
 *
 * @param ch: active channel (may be NULL).
 * @return DG-ID in 0..99.
 */
static inline uint8_t ysfTx_effectiveDgId(const channel_t *ch)
{
    if (ch != NULL && ch->mode == OPMODE_YSF && ch->ysf.txDgId != 0u)
        return (uint8_t)((ch->ysf.txDgId - 1u) % 100u);
    return 0u;
}

/**
 * \brief Effective YSF RX DG-ID filter, from the channel only.
 *
 * @param ch: active channel (may be NULL).
 * @return 0 = Any, 1..99 = match DG-ID.
 */
static inline uint8_t ysfRx_effectiveDgId(const channel_t *ch)
{
    if (ch != NULL && ch->mode == OPMODE_YSF && ch->ysf.rxDgId <= 99u)
        return ch->ysf.rxDgId;
    return 0u;
}

/**
 * \brief Format a callsign setting into a 10-char uppercase space-padded field.
 *
 * Empty, NULL, or all-whitespace input defaults to "N0CALL    ".
 *
 * @param setting: input callsign string (may be NULL).
 * @param out: 10-byte destination buffer (not NUL-terminated).
 */
void ysfTx_callsign(const char *setting, char out[10]);

/**
 * \brief Format a Radio ID setting into a 5-char uppercase/digit field.
 *
 * Empty, NULL, or all-whitespace input defaults to "00001".
 *
 * @param setting: input Radio ID string (may be NULL).
 * @param out: 5-byte destination buffer (not NUL-terminated).
 */
void ysfTx_radioId(const char *setting, char out[5]);

/**
 * \brief Build a 960-bit YSF Header frame (FI=0, CM=0, DT=2, FN=0, FT=5).
 *
 * Carries Long DCH CSD1 (dst[10] + src[10]) and CSD2 (down[10] + up[10]).
 *
 * @param bits: output 960 bits, one bit per byte (0 or 1).
 * @param call: call metadata.
 */
void ysfTx_headerFrame(uint8_t bits[960], const struct ysfTxCall *call);

/**
 * \brief Build a 960-bit YSF Comm DN (DT=2 / VD2) frame (FI=1, CM=0, FT=5).
 *
 * Carries 5 interleaved slices of Short DCH (selected by fn % 6) and
 * 5x 104-bit VD2-encoded AMBE+2 2450 voice frames.
 *
 * @param bits: output 960 bits, one bit per byte (0 or 1).
 * @param call: call metadata.
 * @param fn: frame number (wrapped modulo 6).
 * @param ambe: five 49-bit AMBE+2 2450 parameter vectors (0 or 1 per char).
 */
void ysfTx_dnFrame(uint8_t bits[960], const struct ysfTxCall *call,
                   uint8_t fn, const char ambe[5][49]);

/**
 * \brief Build a 960-bit YSF Terminator frame (FI=2, CM=0, DT=2, FN=0, FT=5).
 *
 * Carries the same Long DCH CSD1 and CSD2 blocks as ysfTx_headerFrame().
 *
 * @param bits: output 960 bits, one bit per byte (0 or 1).
 * @param call: call metadata.
 */
void ysfTx_termFrame(uint8_t bits[960], const struct ysfTxCall *call);

/**
 * \brief Fill five valid AMBE+2 2450 silence parameter vectors (b0 = 124).
 *
 * @param ambe: destination 5 x 49 parameter bits (0 or 1 per char).
 */
void ysfTx_silence(char ambe[5][49]);

/**
 * YSF C4FM 4FSK Root-Raised-Cosine (alpha = 0.2) modulator state.
 */
struct ysfMod {
    float h[YSF_MOD_TAPS];
    float gain;     /**< Scale from symbol {-3,-1,+1,+3} to int16 sample */
    int8_t hist[8]; /**< Last 8 symbols of the previous half-frame */
};

/**
 * \brief Initialise the YSF C4FM RRC (alpha = 0.2) modulator at 48 kHz.
 *
 * @param m: modulator instance.
 * @param outer: sample value of a sustained +3 symbol (outer deviation;
 *               negative for inverting TX chains).
 */
void ysfMod_init(struct ysfMod *m, float outer);

/**
 * \brief Modulate half a YSF frame (480 bits = 240 dibits = 50 ms).
 *
 * Dibit mapping: 01 -> +3, 00 -> +1, 10 -> -1, 11 -> -3.
 *
 * @param m: modulator instance.
 * @param bits480: 480 input bits, one bit per byte (0 or 1).
 * @param out2400: output buffer for 2400 int16 samples at 48 kHz.
 */
void ysfMod_half(struct ysfMod *m, const uint8_t *bits480, int16_t *out2400);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_YSF_TX_H */
