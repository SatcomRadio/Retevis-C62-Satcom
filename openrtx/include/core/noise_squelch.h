/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef NOISE_SQUELCH_H
#define NOISE_SQUELCH_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Squelch from three readings of the BK4819: the RSSI, the out-of-band noise
 * and the glitches of the demodulated FM. An FM signal quiets the noise
 * before it lifts the RSSI, and strong interference lifts the RSSI without
 * quieting it.
 */

#define NOISE_SQL_LEVELS 9 /* 1 to 9; level 0 is always open */

/** Limits of a squelch level, as the transceiver reads: no dBm */
struct noiseSquelch
{
    uint8_t openRssi;    /* Opens at this or above, below 256...    */
    uint8_t closeRssi;
    uint8_t openNoise;   /* ...with no more noise, 0 to 127...      */
    uint8_t closeNoise;
    uint8_t openGlitch;  /* ...and no more glitches, 0 to 255       */
    uint8_t closeGlitch;
};

/** The readings */
struct rxQuality
{
    uint16_t rssi; /* Half dB from -160 dBm, 0 to 511 */
    uint8_t noise;
    uint8_t glitch;
};

/** @return true if the limits make sense: each closes past its opening. */
static inline bool noiseSquelch_valid(const struct noiseSquelch *l)
{
    return (l->closeRssi <= l->openRssi) && (l->openNoise <= l->closeNoise)
        && (l->closeNoise <= 127) && (l->openGlitch <= l->closeGlitch);
}

/** @return true if a closed squelch should open: all three have to agree. */
static inline bool noiseSquelch_opens(const struct noiseSquelch *l,
                                      const struct rxQuality *q, bool rssiOnly)
{
    return (q->rssi >= l->openRssi)
        && (rssiOnly
            || ((q->noise <= l->openNoise) && (q->glitch <= l->openGlitch)));
}

/* By the RSSI alone it closes this far below the opening, half dB. The
 * closing limits are too low for that: the noise would hold it open */
#define NOISE_SQL_RSSI_ONLY_HYST 8

/** @return true if an open squelch should close: any one is enough. */
static inline bool noiseSquelch_closes(const struct noiseSquelch *l,
                                       const struct rxQuality *q, bool rssiOnly)
{
    return (q->rssi < l->closeRssi)
        || (rssiOnly && (q->rssi + NOISE_SQL_RSSI_ONLY_HYST < l->openRssi))
        || (!rssiOnly
            && ((q->noise > l->closeNoise) || (q->glitch > l->closeGlitch)));
}

#ifdef __cplusplus
}
#endif

#endif /* NOISE_SQUELCH_H */
