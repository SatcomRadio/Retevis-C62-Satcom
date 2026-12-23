/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef FACTORY_NR_H
#define FACTORY_NR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The stages around the noise reduction network of the radio's factory
 * firmware: from sound to what the network takes, and from what it gives back
 * to sound. 16 kHz, windows of 32 ms every 16, two to a step. The network and
 * these stages' tables are the radio maker's: they are not here, but read
 * from the user's own copy of that firmware (scripts/c62/nr_image.py).
 * scripts/c62/factory_nr.py is the same on a PC, and explains it.
 */

#define FACNR_HOP 256               /**< Samples in a window that are new */
#define FACNR_STEP (2 * FACNR_HOP)  /**< Samples a step takes and gives */
#define FACNR_BINS 256
#define FACNR_CHANNELS 16
#define FACNR_IN (FACNR_CHANNELS * 3 * FACNR_BINS)  /**< To the network */
#define FACNR_OUT (FACNR_CHANNELS * 2 * FACNR_BINS) /**< And from it */
#define FACNR_TABLES 0x610          /**< Bytes of tables */
/** Samples that what comes out is later than what went in */
#define FACNR_DELAY FACNR_STEP

/** Take the tables: FACNR_TABLES bytes. Call once, before the rest. */
void facNr_init(const void *tables);

/** Forget the sound in progress */
void facNr_reset(void);

/**
 * The next samples.
 *
 * @param pcm: FACNR_STEP samples, -1 to 1.
 * @param in: the network's input for them, FACNR_IN values.
 */
void facNr_before(const float *pcm, int8_t *in);

/**
 * The network's result for the last facNr_before().
 *
 * @param out: FACNR_OUT values.
 * @param pcm: where to put FACNR_STEP samples.
 */
void facNr_after(const int8_t *out, float *pcm);

#ifdef __cplusplus
}
#endif

#endif /* FACTORY_NR_H */
