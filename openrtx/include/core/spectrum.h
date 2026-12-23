/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef SPECTRUM_H
#define SPECTRUM_H

#include <stdbool.h>
#include <stdint.h>
#include "core/airband.h"
#include "core/utils.h"
#include "hwconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Spectrum view (CONFIG_SPECTRUM): the signal strength across a band, as
 * the Quansheng UV-K5's spectrum mod draws it. The UI starts it, moves it
 * and stops it; the FM mode sweeps on the rtx thread, retuning the radio to
 * each point and reading its RSSI (radio.h, radio_spectrum...()). Between
 * sweeps, and while the squelch is open, the radio listens at the rx
 * frequency (the cursor).
 */

/** Points across the screen */
#define SPECTRUM_BINS 80
/**
 * Time measuring on each update of the FM mode, ms; at least one point
 * (C62: ~20 ms each, nearly all of it asleep), so that the UI keeps running
 */
#define SPECTRUM_RUN_MS 6
/** Reading of a point not measured (outside the radio's range), dBm */
#define SPECTRUM_NONE (-160)
/** Sweeps kept for the waterfall */
#define SPECTRUM_WF_ROWS 60
/**
 * While the scope is open, an RF squelch at or under this level, dBm, counts
 * as closed: noise would hold it open (C62 floor -101..-104 dBm) and no sweep
 * would finish.
 */
#define SPECTRUM_SQL_FLOOR_DBM (-100)

/**
 * @return true if noise holds the FM mode's squelch open at this level: at
 * level 0, and where it goes by the RSSI alone up to the floor above.
 */
static inline bool spectrum_sqlOnNoise(uint8_t level, uint32_t hz)
{
#ifdef CONFIG_NOISE_SQUELCH
    if (!airband_contains(hz))
        return level == 0;
#endif
    (void)hz;
    return sql_levelToDbm(level) <= SPECTRUM_SQL_FLOOR_DBM;
}

/**
 * Frequency of a point.
 *
 * @param center: frequency at the middle of the view, Hz.
 * @param step: distance between points, Hz.
 * @param bin: point, 0 to SPECTRUM_BINS - 1.
 * @return the frequency, Hz.
 */
static inline uint32_t spectrum_binHz(uint32_t center, uint32_t step,
                                      unsigned bin)
{
    return center + (uint32_t)((int32_t)bin - SPECTRUM_BINS / 2) * step;
}

/** A complete sweep */
struct spectrumSweep {
    uint32_t center;             /**< Of the view swept, Hz */
    uint32_t step;               /**< Of the view swept, Hz */
    uint32_t count;              /**< Sweeps done since the start */
    int16_t rssi[SPECTRUM_BINS]; /**< dBm, or SPECTRUM_NONE */
};

/**
 * Start sweeping (UI).
 *
 * @param center: frequency at the middle, Hz.
 * @param step: distance between points, Hz.
 */
void spectrum_start(uint32_t center, uint32_t step);

/** Move or zoom the view: the next sweep uses it (UI). */
void spectrum_setView(uint32_t center, uint32_t step);

/** Stop, and give the radio back to normal reception (UI). */
void spectrum_stop(void);

/** @return true between spectrum_start() and spectrum_stop(). */
bool spectrum_requested(void);

/** Copy the last complete sweep (UI). count is 0 before the first. */
void spectrum_get(struct spectrumSweep *out);

/** Listen at the rx frequency for ms, no sweeping (UI, after a retune). */
void spectrum_hold(uint32_t ms);

/**
 * A sweep of the waterfall (UI).
 *
 * @param age: 0 for the newest complete sweep, up to SPECTRUM_WF_ROWS - 1.
 * @param out: SPECTRUM_BINS levels, dBm, or SPECTRUM_NONE.
 * @return false if there is no such sweep yet (cleared on start and when
 * the view moves).
 */
bool spectrum_waterfallRow(unsigned age, int16_t *out);

/** @return true while the sweep waits, listening to a signal (squelch open)
 * at the rx frequency (UI). */
bool spectrum_listening(void);

/**
 * For the FM mode, on each update: sweeps a part of the band while the
 * view is open, and listens at the rx frequency after each sweep.
 *
 * @param sqlOpen: the squelch is open at the rx frequency; no sweep until
 * it closes (and LISTEN_MS after).
 * @param silent: true when squelch is below the floor (no listen gap needed).
 * @return true while the spectrum view has the radio: the mode does
 * nothing else, and receives again normally once it returns false.
 */
bool spectrum_run(bool sqlOpen, bool silent);

/** The sweep's state and counters, for tests (spectrum_debug()) */
struct spectrumDebug {
    bool requested, running, listening;
    bool sqlOpen;        /**< At the last spectrum_run() */
    unsigned pos;        /**< Next point of the sweep */
    unsigned wfCount;    /**< Waterfall rows */
    uint32_t count;      /**< Of the last complete sweep */
    uint32_t workCenter; /**< Sweep being measured, Hz */
    uint32_t workStep;
    uint32_t viewCenter; /**< Asked by the UI, Hz */
    uint32_t viewStep;
    int32_t listenMs;    /**< Left listening (< 0: past), ms */
    int32_t holdMs;      /**< Left holding after a move (< 0: past), ms */
    uint32_t runs;       /**< spectrum_run() calls */
    uint32_t sqlHolds;   /**< Of them, no sweep: squelch open */
    uint32_t timerHolds; /**< Of them, no sweep: listening or holding */
    uint32_t sweeps;     /**< Sweeps completed since boot */
    uint32_t lastRun;    /**< Since the last spectrum_run(), ms */
};

/** Copy the sweep's state and counters (any thread, unlocked). */
void spectrum_debug(struct spectrumDebug *out);

#ifdef __cplusplus
}
#endif

#endif /* SPECTRUM_H */
