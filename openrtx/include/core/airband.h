/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef AIRBAND_H
#define AIRBAND_H

#include <stdbool.h>
#include <stdint.h>
#include "hwconfig.h" /* TARGET_C62 */

#define AIRBAND_MIN_HZ 108000000u
#define AIRBAND_MAX_HZ 137000000u /* First frequency above it */

/* The 8.33 kHz step of freq_steps[]: a third of 25 kHz, see airband_step() */
#define AIRBAND_STEP_HZ 8333u

/**
 * \brief Is a receive frequency in the airband? There the FM mode
 * demodulates AM, and no mode transmits. Radios without the BK4819's AM
 * demodulator have no airband.
 *
 * @param rxHz: receive frequency, Hz.
 * @return true in the airband.
 */
static inline bool airband_isAm(uint32_t rxHz)
{
#if defined(TARGET_C62) || defined(PLATFORM_LINUX)
    return (rxHz >= AIRBAND_MIN_HZ) && (rxHz < AIRBAND_MAX_HZ);
#else
    (void)rxHz;
    return false;
#endif
}

/**
 * \brief One tuning step up or down. The 8.33 kHz step lands on the nearest
 * multiple of 25/3 kHz, so that three make 25 kHz and nothing accumulates.
 *
 * @param hz: frequency, Hz, up to 1300 MHz.
 * @param step: an entry of freq_steps[], Hz.
 * @param up: true for up, false for down.
 * @return the new frequency, Hz.
 */
static inline uint32_t airband_step(uint32_t hz, uint32_t step, bool up)
{
    hz = up ? hz + step : hz - step;
    if (step == AIRBAND_STEP_HZ)
        hz = ((hz * 3u + 12500u) / 25000u * 25000u + 1u) / 3u;
    return hz;
}

#endif /* AIRBAND_H */
