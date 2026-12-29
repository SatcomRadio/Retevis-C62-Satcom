/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <pthread.h>
#include <string.h>
#include "hwconfig.h"
#include "core/airband.h"
#include "core/spectrum.h"
#include "interfaces/delays.h"
#include "interfaces/radio.h"

#ifdef CONFIG_SPECTRUM

/* Lowest and highest frequency the radio tunes to receive, Hz */
#define RX_MIN_HZ AIRBAND_MIN_HZ
#define RX_MAX_HZ 600000000u

/*
 * Listen at the rx frequency after each sweep, ms: the FM mode retunes, opens
 * the squelch and the audio path an update later (30 ms, plus the codec's
 * route switch), and this sees it open one update after that; a tone squelch
 * takes longer. Also kept after the squelch closes, so that a fading signal
 * is not cut up.
 */
#define LISTEN_MS 300u

/* The waterfall: in PSRAM on the C62 (not zeroed at boot: cleared at start) */
#ifdef CONFIG_SPECTRUM_SECTION
#define WF_MEMORY __attribute__((section(CONFIG_SPECTRUM_SECTION)))
#else
#define WF_MEMORY
#endif

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;

/* Asked by the UI */
static bool requested;
static bool restart;
static uint32_t viewCenter;
static uint32_t viewStep;
static uint32_t holdUntil; /* Tick, ms */

/* The rtx thread's state */
static bool running;
static unsigned pos;              /* Next point of the sweep */
static uint32_t listenUntil;      /* Tick, ms */
static bool listening;
static struct spectrumSweep work; /* Sweep being measured */
static struct spectrumSweep done; /* Last complete sweep */

/* Sweeps, newest at wfHead: -dBm, 0 for none */
static uint8_t wf[SPECTRUM_WF_ROWS][SPECTRUM_BINS] WF_MEMORY;
static unsigned wfHead;
static unsigned wfCount;

/* For spectrum_debug(): calls, holds, sweeps */
static struct spectrumDebug dbg;
static uint32_t lastRun; /* Tick, ms */

static uint32_t now(void)
{
    return (uint32_t)getTick();
}

/* @return true until the tick (wraps safely) */
static bool before(uint32_t until, uint32_t t)
{
    return (int32_t)(until - t) > 0;
}

static void setViewLocked(uint32_t center, uint32_t step)
{
    if (center != viewCenter || step != viewStep)
        wfCount = 0;
    viewCenter = center;
    viewStep = step;
}

void spectrum_start(uint32_t center, uint32_t step)
{
    uint32_t t = now();
    pthread_mutex_lock(&mutex);
    setViewLocked(center, step);
    holdUntil = t;
    wfCount = 0;
    restart = true;
    requested = true;
    pthread_mutex_unlock(&mutex);
}

void spectrum_setView(uint32_t center, uint32_t step)
{
    pthread_mutex_lock(&mutex);
    setViewLocked(center, step);
    pthread_mutex_unlock(&mutex);
}

void spectrum_stop(void)
{
    pthread_mutex_lock(&mutex);
    requested = false;
    pthread_mutex_unlock(&mutex);
}

bool spectrum_requested(void)
{
    pthread_mutex_lock(&mutex);
    bool req = requested;
    pthread_mutex_unlock(&mutex);
    return req;
}

void spectrum_get(struct spectrumSweep *out)
{
    pthread_mutex_lock(&mutex);
    *out = done;
    pthread_mutex_unlock(&mutex);
}

void spectrum_hold(uint32_t ms)
{
    uint32_t until = now() + ms;
    pthread_mutex_lock(&mutex);
    holdUntil = until;
    pthread_mutex_unlock(&mutex);
}

bool spectrum_listening(void)
{
    pthread_mutex_lock(&mutex);
    bool l = listening;
    pthread_mutex_unlock(&mutex);
    return l;
}

bool spectrum_waterfallRow(unsigned age, int16_t *out)
{
    pthread_mutex_lock(&mutex);
    if (age >= wfCount) {
        pthread_mutex_unlock(&mutex);
        return false;
    }

    unsigned row = (wfHead + SPECTRUM_WF_ROWS - age) % SPECTRUM_WF_ROWS;
    for (unsigned i = 0; i < SPECTRUM_BINS; i++)
        out[i] = wf[row][i] ? -(int16_t)wf[row][i] : SPECTRUM_NONE;
    pthread_mutex_unlock(&mutex);

    return true;
}

/* Add the sweep just done to the waterfall (mutex held, before done = work) */
static void wfPush(void)
{
    /* Of a view the UI has left already */
    if (work.center != viewCenter || work.step != viewStep)
        return;

    /*
     * ponytail: 2-sweep max-hold, so that a carrier the sweep catches only
     * now and then draws as a line; real averaging if that is not enough
     */
    bool hold = (done.count > 0) && (done.center == work.center)
             && (done.step == work.step);

    unsigned row = (wfHead + 1) % SPECTRUM_WF_ROWS;
    for (unsigned i = 0; i < SPECTRUM_BINS; i++) {
        int16_t dbm = work.rssi[i];
        if (hold && done.rssi[i] > dbm)
            dbm = done.rssi[i];
        if (dbm <= SPECTRUM_NONE)
            wf[row][i] = 0;
        else if (dbm < -255)
            wf[row][i] = 255;
        else if (dbm > -1)
            wf[row][i] = 1;
        else
            wf[row][i] = (uint8_t)-dbm;
    }

    wfHead = row;
    if (wfCount < SPECTRUM_WF_ROWS)
        wfCount++;
}

/* Give the radio back to the FM mode (called without mutex held) */
static bool release(void)
{
    pthread_mutex_lock(&mutex);
    bool wasRunning = running;
    pthread_mutex_unlock(&mutex);

    if (wasRunning) {
        radio_spectrumStop();
        pthread_mutex_lock(&mutex);
        running = false;
        pthread_mutex_unlock(&mutex);
    }
    return false;
}

bool spectrum_run(bool sqlOpen, bool silent)
{
    uint32_t t = now();

    pthread_mutex_lock(&mutex);
    dbg.runs++;
    lastRun = t;
    dbg.sqlOpen = sqlOpen;

    if (!requested) {
        listening = false;
        pthread_mutex_unlock(&mutex);
        return release();
    }

    if (restart) {
        restart = false;
        pos = 0;
        listenUntil = t;
        memset(&done, 0, sizeof(done));
    }

    /*
     * Something heard at the rx frequency: listen to it until it ends, and a
     * little after. No sweeps meanwhile: each one makes the FM mode release
     * and request the audio path again, and that churn every couple of
     * seconds hung the C62's audio driver.
     */
    if (sqlOpen)
        listenUntil = t + LISTEN_MS;
    listening = sqlOpen;
    if (before(listenUntil, t) || before(holdUntil, t)) {
        if (sqlOpen)
            dbg.sqlHolds++;
        else
            dbg.timerHolds++;
        pthread_mutex_unlock(&mutex);
        return release();
    }
    listening = false;

    bool needStart = !running;
    if (needStart)
        running = true;
    pthread_mutex_unlock(&mutex);

    if (needStart)
        radio_spectrumStart();

    /* A few ms at a time: the UI shares the CPU with this thread */
    uint32_t start = now();
    do {
        pthread_mutex_lock(&mutex);
        if (!requested) {
            listening = false;
            pthread_mutex_unlock(&mutex);
            return release();
        }
        /* Moved or zoomed: start again at once */
        if (viewCenter != work.center || viewStep != work.step)
            pos = 0;
        if (pos == 0) {
            /* A new sweep, of the view asked for now */
            work.center = viewCenter;
            work.step = viewStep;
        }
        uint32_t curCenter = work.center;
        uint32_t curStep = work.step;
        unsigned curPos = pos;
        pthread_mutex_unlock(&mutex);

        uint32_t hz = spectrum_binHz(curCenter, curStep, curPos);
        if (hz >= RX_MIN_HZ && hz <= RX_MAX_HZ)
            work.rssi[curPos] = radio_spectrumRssi(hz);
        else
            work.rssi[curPos] = SPECTRUM_NONE;

        if (curPos + 1 == SPECTRUM_BINS) {
            uint32_t end = now();
            pthread_mutex_lock(&mutex);
            pos = 0;
            if (!restart) {
                work.count = done.count + 1;
                wfPush();
                done = work;
                dbg.sweeps++;
            }
            if (silent) {
                /* Squelch below floor: keep sweeping without release churn */
                pthread_mutex_unlock(&mutex);
                break;
            }
            /* Listen at the rx frequency before the next sweep */
            listenUntil = end + LISTEN_MS;
            pthread_mutex_unlock(&mutex);
            return release();
        }

        pthread_mutex_lock(&mutex);
        pos = curPos + 1;
        pthread_mutex_unlock(&mutex);
    } while (now() - start < SPECTRUM_RUN_MS);

    return true;
}

void spectrum_debug(struct spectrumDebug *out)
{
    uint32_t t = now();
    pthread_mutex_lock(&mutex);
    *out = dbg;
    out->requested = requested;
    out->running = running;
    out->listening = listening;
    out->pos = pos;
    out->count = done.count;
    out->workCenter = work.center;
    out->workStep = work.step;
    out->viewCenter = viewCenter;
    out->viewStep = viewStep;
    out->listenMs = (int32_t)(listenUntil - t);
    out->holdMs = (int32_t)(holdUntil - t);
    out->wfCount = wfCount;
    out->lastRun = t - lastRun;
    pthread_mutex_unlock(&mutex);
}

#endif /* CONFIG_SPECTRUM */
