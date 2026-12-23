/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef FACTORY_NR_C62_H
#define FACTORY_NR_C62_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * The factory firmware's noise reduction of received audio: its network runs
 * on the DSP (scripts/c62/nr_dsp.c) and the stages around it here, in a
 * thread of their own (core/factory_nr.h). The network is in the flash only
 * if the user put it there, from a dump of the radio's factory firmware
 * (scripts/c62/nr_image.py): without it this is not offered.
 */

enum facNrState {
    FACNR_ABSENT = 0, /**< No data in the flash */
    FACNR_IDLE,       /**< Data, not loaded yet */
    FACNR_LOADING,
    FACNR_READY,
    FACNR_FAILED, /**< See error in the status */
};

struct facNrStatus {
    enum facNrState state;
    int32_t error;      /**< If it failed: where, and the DSP's own code */
    uint32_t dspUs;     /**< Of a step, 32 ms of sound: time of the DSP */
    uint32_t totalUs;   /**< Longest time of a whole step */
    uint32_t steps;     /**< Done since the radio was turned on */
    uint32_t late;      /**< Steps dropped, as others were not done yet */
};

/** Whether the data is in the flash */
bool c62_facNrPresent(void);

/** Load it on the DSP, if not yet: takes about a second, in its thread */
void c62_facNrLoad(void);

void c62_facNrStatus(struct facNrStatus *status);

/** Forget the sound in progress. Audio worker only, as the next. */
void c62_facNrReset(void);

/**
 * Process samples in place, delayed by about 0.1 s.
 *
 * @param samples: first sample, 48 kHz.
 * @param count: number of samples.
 * @param stride: distance between samples.
 * @return false if it can't, and left them alone: not ready, or too slow.
 */
bool c62_facNrProcess(int16_t *samples, size_t count, size_t stride);

#endif /* FACTORY_NR_C62_H */
