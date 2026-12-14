/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef PAGER_CORE_H
#define PAGER_CORE_H

#include <stdbool.h>
#include <stdint.h>
#include "protocols/PAGER/Pager.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Pager receive (POCSAG / FLEX), shared by the rtx thread (OpMode_Pager) and
 * the UI. Every function here is thread safe.
 *
 * While pager_requested() is true the rtx config is overridden (threads.c):
 * OPMODE_PAGER, 25 kHz, rx = pager_frequency(), no tones, TX disabled.
 * state.channel is not touched.
 */

#define PAGER_DEFAULT_FREQ 148812500U /* SA GRN FLEX pager channel */
#define PAGER_LOG_MAX      32         /* Messages kept, RAM only */

typedef struct {
    pager_msg_t msg;
    uint32_t    tick; /**< getTick() ms when it was received */
} pager_entry_t;

/** Enter / leave the pager mode (UI). The log is kept. */
void pager_start(void);
void pager_stop(void);
bool pager_requested(void);

/**
 * Read requested and the session counter (bumped by every start and stop)
 * atomically together: the mode resets its decoder when it changes.
 *
 * @param session: where to put the session counter, may be NULL.
 * @return true while the pager mode is requested.
 */
bool pager_state(uint32_t *session);

/** The protocol decoded, enum pagerProto. */
uint8_t pager_protocol(void);
void    pager_setProtocol(uint8_t proto);

#define PAGER_SPEED_NUM 4 /* Auto and three fixed bit rates a protocol */

/**
 * A protocol's speed choices: 0 is Auto, then POCSAG 512 / 1200 / 2400 or
 * FLEX 1600 / 3200 / 6400 (settings.pagerPocsagSpd / pagerFlexSpd).
 *
 * @param proto: enum pagerProto.
 * @param idx: 0..PAGER_SPEED_NUM-1.
 * @return the bit rate, 0 for Auto or an index out of range.
 */
uint16_t pager_speedAt(uint8_t proto, uint8_t idx);

/**
 * The speed set for a protocol, kept for each protocol.
 *
 * @param proto: enum pagerProto.
 * @return the bit rate fixed, 0 for Auto.
 */
uint16_t pager_speed(uint8_t proto);

/**
 * Set a protocol's speed: a bit rate of its pager_speedAt() list, anything
 * else is Auto.
 *
 * @param proto: enum pagerProto.
 * @param baud: the bit rate, 0 for Auto.
 */
void pager_setSpeed(uint8_t proto, uint16_t baud);

/** The pager frequency: the cached setting, or the default if it is 0. */
uint32_t pager_frequency(void);
void     pager_setFrequency(uint32_t freq);

/**
 * True if the radio can receive on hz (the hwInfo VHF/UHF ranges).
 *
 * @param hz: frequency in Hz.
 * @return true if it is receivable.
 */
bool pager_freqValid(uint32_t hz);

/** Add a decoded message to the log (OpMode_Pager, emulator shell). */
void pager_logAdd(const pager_msg_t *msg);

/** Messages in the log, 0..PAGER_LOG_MAX. */
uint8_t pager_logCount(void);

/**
 * Copy a log entry.
 *
 * @param idx: 0 for the newest.
 * @param out: where to copy it.
 * @return false if idx is out of range.
 */
bool pager_logGet(uint8_t idx, pager_entry_t *out);

/** Messages received since power on. */
uint32_t pager_rxTotal(void);

/** Bumped on every change, so the UI knows when to redraw. */
uint32_t pager_generation(void);

/** Receive audio level of the last block, percent of full scale: set by
 *  OpMode_Pager, shown by the UI to check the RX gain (clipping at 100) */
void pager_setAfLevel(uint8_t peak, uint8_t rms);
void pager_getAfLevel(uint8_t *peak, uint8_t *rms);

#ifdef __cplusplus
}
#endif

#endif /* PAGER_CORE_H */
