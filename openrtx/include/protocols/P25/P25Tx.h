/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_P25_TX_H
#define OPENRTX_P25_TX_H

#include <stddef.h>
#include <stdint.h>
#include "core/cps.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * P25 Phase 1 conventional C4FM transmitter (TIA-102.BAAA / TIA-102.BABA):
 *   - Frame builders for HDU, LDU1, LDU2, and TDU with Frame Sync, BCH NID,
 *     RS/Golay/Hamming/Cyclic FEC, 9x 144-bit IMBE voice frames, and status
 *     symbols inserted every 36th transmitted dibit (wire index 35, 71, ...).
 *   - 4800 baud 4FSK (C4FM) modulator with 121-tap TIA-102.BAAA RC
 *     (alpha = 0.2) x inverse-sinc pulse (Kaiser beta = 3.0) at 48 kHz
 *     (10 samples/symbol), streaming continuously in 240-dibit (50 ms) chunks.
 */

/* Modulator parameters */
#define P25_MOD_RATE          48000
#define P25_MOD_SPS           10
#define P25_MOD_TAPS          121
#define P25_MOD_CHUNK_DIBITS  240 /* 50 ms at 4800 symbols/s */
#define P25_MOD_CHUNK_SAMPLES (P25_MOD_CHUNK_DIBITS * P25_MOD_SPS)

/* Wire dibit lengths per frame (including status dibits every 36th dibit) */
#define P25_TX_HDU_DIBITS  396
#define P25_TX_LDU1_DIBITS 864
#define P25_TX_LDU2_DIBITS 864
#define P25_TX_TDU_DIBITS  72
#define P25_TX_MAX_DIBITS  P25_TX_LDU1_DIBITS

/** TX NAC from setting (0 -> default 0x293, else (setting - 1) & 0xFFF) */
static inline uint16_t p25Tx_nac(uint16_t setting)
{
    return (setting == 0u) ? 0x293u : (uint16_t)((setting - 1u) & 0x0FFFu);
}

/*
 * The routing in use comes from the channel alone (the VFO has a block of
 * its own, seeded from the settings): a field left unset is the built-in
 * default, never a setting.
 */

/** RX NAC filter of a channel: 0 = Any, else NAC + 1 */
static inline uint16_t p25_chNac(const channel_t *ch)
{
    return (ch != NULL && ch->mode == OPMODE_P25) ? ch->p25.rxNac : 0u;
}

/**
 * Effective TX NAC: a P25 channel's non-wildcard rxNac ($F7E/$F7F
 * ignored), else the default 0x293.
 */
static inline uint16_t p25Tx_effectiveNac(const channel_t *ch)
{
    uint16_t nac = p25_chNac(ch);
    if (nac != 0u) {
        uint16_t chNac = (uint16_t)((nac - 1u) & 0x0FFFu);
        if (chNac != 0xF7Eu && chNac != 0xF7Fu)
            return chNac;
    }
    return 0x293u;
}

/** TX talkgroup from setting (0 -> default 10, Pi-Star parrot) */
static inline uint16_t p25Tx_talkgroup(uint16_t setting)
{
    return (setting == 0u) ? 10u : setting;
}

/** TX talkgroup of a channel (unset: the default) */
static inline uint16_t p25Tx_chTalkgroup(const channel_t *ch)
{
    return p25Tx_talkgroup((ch != NULL && ch->mode == OPMODE_P25)
                               ? ch->p25.txTg
                               : 0u);
}

/** TX 24-bit Radio ID from P25/DMR settings (fallback to 1) */
static inline uint32_t p25Tx_radioId(uint32_t p25Setting, uint32_t dmrSetting)
{
    return (p25Setting != 0u) ? (p25Setting & 0xFFFFFFu) :
           (dmrSetting != 0u) ? (dmrSetting & 0xFFFFFFu) :
                                1u;
}

/** Parameters of a conventional P25 Phase 1 clear group voice call */
struct p25TxCall {
    uint16_t nac; /**< 12-bit Network Access Code (0x000..0xFFF) */
    uint16_t tg;  /**< 16-bit destination Talkgroup ID */
    uint32_t src; /**< 24-bit source Radio ID */
};

/**
 * Build a Header Data Unit (DUID 0x0, clear ALGID 0x80, MFID 0, KID 0,
 * MI 0, destination TG = call->tg) including FS, NID, null padding, and
 * status symbols.
 *
 * @param dibits: output buffer of at least P25_TX_HDU_DIBITS bytes.
 * @param call: call metadata (nac, tg).
 * @return total wire dibits written (P25_TX_HDU_DIBITS).
 */
size_t p25Tx_hdu(uint8_t *dibits, const struct p25TxCall *call);

/**
 * Build a Logical Link Data Unit 1 (DUID 0x5) carrying 9 IMBE voice frames,
 * Group Voice Channel User LCW (LCF 0x00, MFID 0, ESO 0, TG, 24-bit SRC),
 * and zeroed LSD, including FS, NID, and status symbols.
 *
 * @param dibits: output buffer of at least P25_TX_LDU1_DIBITS bytes.
 * @param call: call metadata (nac, tg, src).
 * @param imbe: 9 interleaved 144-bit IMBE frames (18 bytes each, MSB first).
 * @return total wire dibits written (P25_TX_LDU1_DIBITS).
 */
size_t p25Tx_ldu1(uint8_t *dibits, const struct p25TxCall *call,
                  const uint8_t imbe[9][18]);

/**
 * Build a Logical Link Data Unit 2 (DUID 0xA) carrying 9 IMBE voice frames,
 * clear Encryption Sync (MI 0, ALGID 0x80, KID 0), and zeroed LSD,
 * including FS, NID, and status symbols.
 *
 * @param dibits: output buffer of at least P25_TX_LDU2_DIBITS bytes.
 * @param call: call metadata (nac).
 * @param imbe: 9 interleaved 144-bit IMBE frames (18 bytes each, MSB first).
 * @return total wire dibits written (P25_TX_LDU2_DIBITS).
 */
size_t p25Tx_ldu2(uint8_t *dibits, const struct p25TxCall *call,
                  const uint8_t imbe[9][18]);

/**
 * Build a simple Terminator Data Unit (DUID 0x3) including FS, NID, null
 * padding, and status symbols.
 *
 * @param dibits: output buffer of at least P25_TX_TDU_DIBITS bytes.
 * @param call: call metadata (nac).
 * @return total wire dibits written (P25_TX_TDU_DIBITS).
 */
size_t p25Tx_tdu(uint8_t *dibits, const struct p25TxCall *call);

/**
 * Fill 9 IMBE frames with a valid TIA-102.BABA unvoiced silence codeword
 * (b0 = 128, zero gain, Golay/Hamming/PRNG/interleaved).
 */
void p25Tx_silence(uint8_t imbe[9][18]);

/** Continuous 4800 baud C4FM (RC alpha = 0.2 x inv-sinc) baseband modulator */
struct p25Mod {
    float gain;      /**< Scale factor from symbol (+3) to outer sample */
    int8_t hist[12]; /**< Last 12 symbols from previous chunk */
};

/**
 * Initialise the C4FM modulator.
 *
 * @param m: modulator state.
 * @param outer: sample value of a sustained +3 symbol (negate to invert).
 */
void p25Mod_init(struct p25Mod *m, float outer);

/**
 * Modulate n wire dibits continuously into n * P25_MOD_SPS 48 kHz samples
 * (dibits: 01 -> +3, 00 -> +1, 10 -> -1, 11 -> -3).
 */
void p25Mod_symbols(struct p25Mod *m, const uint8_t *dibits, size_t n,
                    int16_t *out);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_P25_TX_H */
