/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RX_NR_H
#define RX_NR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Noise reduction for received speech, FM or AM: 48 kHz samples are brought
 * to 16 kHz, each 16 ms window's spectrum is weighed by an estimate of the
 * noise that adapts to the channel, and brought back to 48 kHz. In FM a
 * small trained network (rx_nr_model.c) helps tell speech from noise.
 */

/** Levels: 0 is off, RX_NR_LEVELS the strongest */
#define RX_NR_LEVELS 10
/** One more, on radios that can: the radio's factory noise reduction, which
 * is not this one (audio_rxNrLevels()) */
#define RX_NR_FACTORY (RX_NR_LEVELS + 1)

/**
 * Forget the noise learned and the samples in progress: call when the
 * channel or the route changes.
 */
void rxNr_reset(void);

/** @return the windows processed since the last reset. */
uint32_t rxNr_frames(void);

/**
 * Process samples in place, delayed by 17 ms. One thread only.
 *
 * @param samples: first sample, 48 kHz.
 * @param count: number of samples.
 * @param stride: distance between samples, 2 for one side of a stereo buffer.
 * @param level: 1 to RX_NR_LEVELS; anything else leaves the samples alone.
 * @param am: airband AM, treated more gently than FM.
 */
void rxNr_process(int16_t *samples, size_t count, size_t stride, uint8_t level,
                  bool am);

#ifdef __cplusplus
}
#endif

#endif /* RX_NR_H */
