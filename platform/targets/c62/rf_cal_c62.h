/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RF_CAL_C62_H
#define RF_CAL_C62_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "core/noise_squelch.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Transmit power and squelch calibration of the C62, at the ten frequencies
 * the factory calibrated each radio at: five in UHF, five in VHF.
 *
 * What the factory measured is in the OEM settings journal at 0x3B0000 of
 * the flash (factory_cal in c62.dts): read only, never written. The journal
 * is a row of 0xBDC byte records, the last valid one counts:
 *   0x000 u8 'Z', u8 sum of the bytes from 4 on, u16 length (0x0BDC)
 *   0x450 10 rows of 36 bytes, UHF then VHF, by frequency: u32 Hz, then u16
 *         duties of the power control PWM, %: low power from and to, high
 *         power from and to; other fields are not used here
 * The end of the low power range is taken as 5 W and that of the high one as
 * 10 W, those between on a line. Unproven: measure on a dummy load.
 *
 * What is changed from a computer (PC link settings pv0..pu4 and kv01..ku49)
 * is kept in the settings storage, tied to the factory record by a
 * fingerprint, so that it is not used on another radio. The records are
 * those of the firmware "Ultra62 Adaptive 291".
 */

#define RF_CAL_POINTS 5 /* Of each band */
#define RF_CAL_POWERS 6 /* 5 to 10 W */
#define RF_CAL_MIN_MW 5000u
#define RF_CAL_MAX_MW 10000u

/* Status, as the settings page has it (pcalst and scalst) */
enum rfCalStatus {
    RF_CAL_DEFAULT = 0,  /* Nothing changed */
    RF_CAL_ALL = 1,      /* Every row changed */
    RF_CAL_DAMAGED = 2,  /* Stored changes not valid here: not used */
    RF_CAL_NO_FACTORY = 3,
    RF_CAL_PARTIAL = 4,
};

/**
 * Read the calibration, at start-up, after the settings storage is up.
 *
 * @param journal: the factory_cal partition.
 * @param size: its size.
 */
void rfCal_init(const uint8_t *journal, size_t size);

/**
 * The power control duty for a power, 5000 to 10000 mW.
 *
 * @return thousandths, 0 without a factory calibration.
 */
uint16_t rfCal_duty(uint32_t hz, uint32_t mw);

/** The limits of squelch level 1 to 9 at a frequency. */
void rfCal_squelch(uint32_t hz, uint8_t level, struct noiseSquelch *out);

/* For the computer: point 0 to 4 of a band. Reading returns false without a
 * factory calibration; writing also if the values are refused, the frequency
 * is not the point's, or they could not be saved and read back. */
bool rfCal_getPower(bool vhf, uint8_t point, uint32_t *hz,
                    uint16_t duty[RF_CAL_POWERS]);
bool rfCal_setPower(bool vhf, uint8_t point, uint32_t hz,
                    const uint16_t duty[RF_CAL_POWERS]);
bool rfCal_getSquelch(bool vhf, uint8_t point, uint8_t level, uint32_t *hz,
                      struct noiseSquelch *lim);
bool rfCal_setSquelch(bool vhf, uint8_t point, uint8_t level, uint32_t hz,
                      const struct noiseSquelch *lim);

enum rfCalStatus rfCal_powerStatus(void);
enum rfCalStatus rfCal_squelchStatus(void);
/** Points with changes, a bit each: UHF 0 to 4, VHF 5 to 9 */
uint16_t rfCal_powerMask(void);
uint16_t rfCal_squelchMask(void);
/** Squelch rows changed, of 90 */
uint8_t rfCal_squelchRows(void);

/** The last readings of the squelch (radio_C62.cpp) */
void c62_getRxQuality(struct rxQuality *q);

/*
 * Storage, in nvmem_c62.c. Records 5 (power) and 7 to 9 (squelch).
 * rfCal_load() returns 0, -1 if there is no such record.
 */
int rfCal_load(uint16_t id, void *buf, size_t len);
int rfCal_store(uint16_t id, const void *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* RF_CAL_C62_H */
