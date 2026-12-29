/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_DMR_STATUS_H
#define OPENRTX_DMR_STATUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "protocols/DMR/DmrLink.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * What the DMR receive mode hears, for the UI: the signal, each timeslot's
 * call, and the recent calls. Written by the rtx thread, read with
 * dmr_getStatus(). The settings' timeslot and colour code filters apply
 * here: a call they exclude is not shown.
 */

/** Recent calls kept */
#define DMR_STATUS_RECENT 8
/** A call is shown this long after it ended, ms */
#define DMR_STATUS_HANG_MS 3000
/** PTT calls back who made a private call to this radio, for this long after
 * it ended, ms */
#define DMR_REPLY_MS 10000

/** Timeslot filter */
enum dmrSlotFilter {
    DMR_SLOTS_BOTH = 0,
    DMR_SLOTS_1 = 1,
    DMR_SLOTS_2 = 2,
};

struct dmrStatusCall {
    struct dmrCall call;
    long long start; /**< Tick the call started */
    long long last;  /**< Tick it was last heard, or ended */
    bool active;     /**< Still on */
    bool decrypted;  /**< Encrypted call actively decrypted with channel key */
};

struct dmrStatus {
    bool locked;          /**< Locked to a DMR signal */
    enum dmrSync sync;    /**< What sent it: base station, mobile... */
    bool ccKnown;
    uint8_t colourCode;   /**< Of the last burst decoded */
    long long lastData;   /**< Tick of the last data or idle burst */
    uint8_t lastDataType; /**< Its data type */
    uint8_t lastDataSlot;
    /** Each timeslot's call (index 1 and 2; 0 for a single transmitter) */
    struct dmrStatusCall slot[3];
    struct dmrStatusCall recent[DMR_STATUS_RECENT]; /**< Newest first */
    uint8_t nRecent;
    bool recentStopped;   /**< The newest recent call was stopped on the
                               keypad: not shown once more after it */
    uint16_t symbolError; /**< Symbol error, % of the outer level */
    bool inverted;        /**< Discriminator polarity found inverted */
    uint32_t goodBursts;
    uint32_t badBursts;
    uint32_t tunedHz;
    uint32_t caller;      /**< Who called this radio last (private), 0: none */
    long long callerLast; /**< Tick of the last event of that call */
    uint32_t replyTo;     /**< Being called back by our transmission, 0: none */
};

/**
 * Copy the current DMR status.
 *
 * @param out: destination.
 */
void dmr_getStatus(struct dmrStatus *out);

/**
 * @return the call to show: the newest active one of a timeslot let
 * through, else the last one ended within DMR_STATUS_HANG_MS; NULL if none.
 * Points into status.
 */
const struct dmrStatusCall *dmr_shownCall(const struct dmrStatus *status,
                                          long long now);

/* For the DMR mode */

/**
 * Clear the status (new frequency, mode change).
 *
 * @param freq: frequency received, Hz.
 */
void dmrStatus_reset(uint32_t freq);

/**
 * Handle a receiver event.
 *
 * @param ev: event.
 * @param now: current tick, ms.
 * @return true if the filters let it through (a call they exclude is
 * false).
 */
bool dmrStatus_onEvent(const struct dmrEvent *ev, long long now);

/**
 * Update the demodulator figures.
 */
void dmrStatus_setDemod(float symbolError, bool inverted, uint32_t good,
                        uint32_t bad);

/**
 * Set the filters (from the settings).
 *
 * @param slots: enum dmrSlotFilter.
 * @param colourCode: 0 for any, else the colour code plus one.
 */
void dmrStatus_setFilter(uint8_t slots, uint8_t colourCode);

/**
 * @return true if the filters let a call through.
 */
bool dmrStatus_wanted(const struct dmrCall *c);

/**
 * Stop the call shown (red pressed during it): it is neither shown nor
 * played until it ends, and goes to the recent calls. Called by the UI.
 *
 * @param now: current tick, ms.
 * A call that ended but is still shown is hidden.
 *
 * @return false if no call was on or shown.
 */
bool dmrStatus_stopCall(long long now);

/**
 * A transmission starts: is it the reply to a private call (DMR_REPLY_MS)?
 *
 * @param now: tick, ms.
 * @return the radio to call back, also in the status (replyTo) for the
 * screen; 0 for the channel's own call.
 */
uint32_t dmrStatus_startReply(long long now);

/**
 * Set or clear talkgroup hold (0 = no hold). Every other call is neither
 * shown nor played, private calls included.
 */
void dmrStatus_holdTg(uint32_t tg);

/** Return the currently held talkgroup ID (0 = none). */
uint32_t dmrStatus_heldTg(void);

/** Record decoded Talker Alias for a timeslot (0..2). */
void dmrStatus_setAlias(uint8_t slot, const char *alias);

/** Copy active Talker Alias for a timeslot (0..2); returns true if non-empty. */
bool dmr_getAlias(uint8_t slot, char *buf, size_t len);

/** Copy Talker Alias for recent call index (0..nRecent-1); returns true if non-empty. */
bool dmr_getRecentAlias(uint8_t idx, char *buf, size_t len);

/** Mark whether the call on slot (0..2) is being decrypted with the channel key. */
void dmrStatus_setDecrypted(uint8_t slot, bool decrypted);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_DMR_STATUS_H */
