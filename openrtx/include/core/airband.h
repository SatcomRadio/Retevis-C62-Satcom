/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef AIRBAND_H
#define AIRBAND_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Civil aviation voice band, AM: 117.975 MHz up to, not including, 137 MHz.
 * FM channels tuned in it are received as AM. Receive only.
 */
#define AIRBAND_MIN_HZ 117975000U
#define AIRBAND_MAX_HZ 137000000U

/** @return true if the frequency, Hz, is in the AM airband. */
static inline bool airband_contains(uint32_t hz)
{
    return (hz >= AIRBAND_MIN_HZ) && (hz < AIRBAND_MAX_HZ);
}

#endif /* AIRBAND_H */
