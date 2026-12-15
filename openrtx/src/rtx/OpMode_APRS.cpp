/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include "hwconfig.h"
#include "core/aprs.h"
#include "core/utils.h"
#include "interfaces/delays.h"
#include "interfaces/radio.h"
#include "rtx/rtx.h"
#include "rtx/OpMode_APRS.hpp"

#ifdef CONFIG_APRS

/* Input rate: the codec's own (48 kHz), averaged in pairs to the modem's */
#define IN_RATE (2 * AFSK_SAMPLE_RATE)
/* 30 ms per half buffer, as DMR and TETRA read it */
#define HALF_SAMPLES 1440

/* Demodulator and modulator: in PSRAM on the C62 (all initialized before
 * use; not zeroed at boot). Share DMR's 48 kHz baseband DMA buffer when
 * DMR RX is built: only one OpMode runs at a time. */
#ifdef CONFIG_APRS_SECTION
#define APRS_BSS_ATTR __attribute__((section(CONFIG_APRS_SECTION), aligned(4)))
#else
#define APRS_BSS_ATTR
#endif
#ifdef CONFIG_DMR_RX
extern int16_t dmrBaseband[2 * HALF_SAMPLES];
#define samples dmrBaseband
#else
static int16_t samples[2 * HALF_SAMPLES] APRS_BSS_ATTR;
#endif
static afsk_demod_t demod APRS_BSS_ATTR;

/* ---- Transmit ---- */

/*
 * Calibration: peak sample to SINK_RTX, which sets the deviation. The C62
 * transmits APRS through the flat M17 TX path (radio_C62.cpp: no TX AGC,
 * no pre-emphasis), so both tones get the same deviation, proportional to
 * this. Measured on HackRF (145.175 MHz, 1 W, +50 kHz offset): 27000 gave
 * 3161 Hz (99.5th pct) / -0.23 dB twist -> 25600 targets ~3.0 kHz peak.
 */
#define TX_AMPLITUDE 25600
/* HDLC flags before the frame (6.67 ms each, 45 = 300 ms) to cover the
 * key-up, and after it */
#define TX_DELAY_FLAGS 45
#define TX_TAIL_FLAGS  3
/* Keyed at most this long, whatever happens (a 330 byte frame with the
 * preamble is ~3 s) */
#define TX_MAX_MS 4000
/* CSMA (KISS defaults): every slot the channel is clear, send with
 * probability PERSIST/256 */
#define CSMA_SLOT_MS 100
#define CSMA_PERSIST 63
/* The channel is busy above the FM squelch level, but never below this
 * (squelch 0 would mean never clear) */
#ifdef TARGET_C62
#define CSMA_FLOOR_DBM (-97)
#else
#define CSMA_FLOOR_DBM (-110)
#endif
/* A frame that finds no clear channel in this time is dropped */
#define CSMA_GIVEUP_MS 30000

/* The modulator streams from its own copy of the frame */
static afsk_mod_t mod APRS_BSS_ATTR;

static void onFrame(const uint8_t *frame, size_t len, void *ctx)
{
    (void)ctx;
    aprs_rxFrame(frame, len);
}

OpMode_APRS::OpMode_APRS()
    : startRx(false), txPending(false), session(0), rxPath(-1), rxStream(-1),
      txPath(-1), txStream(-1), nextSlot(0), queuedAt(0), txStart(0)
{
}

OpMode_APRS::~OpMode_APRS()
{
    disable();
}

void OpMode_APRS::enable()
{
    afsk_demodInit(&demod);
    aprs_setAfLevel(0, 0);
    srand((unsigned)getTick());
    session = aprs_session();
    txPending = false;
    startRx = true;
}

void OpMode_APRS::disable()
{
    startRx = false;
    txPending = false;
    stopSampling();
    endTx(false);
    radio_disableRtx();
    aprs_setAfLevel(0, 0);
}

void OpMode_APRS::startSampling()
{
    if (rxStream >= 0 || rxPath >= 0)
        stopSampling();
    /* The audio driver turns the radio's AF output on for this path; the
     * speaker is not part of it */
    rxPath = audioPath_request(SOURCE_RTX, SINK_MCU, PRIO_RX);
    if (rxPath < 0)
        return;
    rxStream = audioStream_start(rxPath, samples, 2 * HALF_SAMPLES, IN_RATE,
                                 STREAM_INPUT | BUF_CIRC_DOUBLE);
}

void OpMode_APRS::stopSampling()
{
    if (rxStream >= 0)
        audioStream_terminate(rxStream);
    if (rxPath >= 0)
        audioPath_release(rxPath);
    rxStream = -1;
    rxPath = -1;
}

/**
 * Key up and start the frame in mod. False (nothing keyed) if there is no
 * transmit audio path, as in the emulator.
 */
bool OpMode_APRS::startTx(rtxStatus_t *const status)
{
    stopSampling();
    txPath = audioPath_request(SOURCE_MCU, SINK_RTX, PRIO_TX);
    if (txPath < 0)
        return false;
    /* The RX buffer, unused now: its first half goes out as silence while
     * the radio keys up */
    memset(samples, 0, sizeof(samples));
    txStream = audioStream_start(txPath, samples, 2 * HALF_SAMPLES,
                                 AFSK_SAMPLE_RATE,
                                 STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (txStream < 0) {
        endTx(false);
        return false;
    }
    radio_disableRtx();
    radio_enableTx();
    aprs_setAfLevel(0, 0);
    aprs_setTxActive(true);
    txStart = getTick();
    status->opStatus = TX;
    return true;
}

/**
 * Unkey. done: the frame is out, let the last half play; else cut it.
 */
void OpMode_APRS::endTx(bool done)
{
    if (txStream >= 0) {
        if (done)
            audioStream_stop(txStream);
        else
            audioStream_terminate(txStream);
    }
    if (txPath >= 0)
        audioPath_release(txPath);
    if (txStream >= 0 || txPath >= 0) {
        radio_disableRtx();
        aprs_setTxActive(false);
    }
    txStream = -1;
    txPath = -1;
}

void OpMode_APRS::update(rtxStatus_t *const status, const bool newCfg)
{
    /* Detect aprs_stop() or a Stop+Start within one rtx loop so a stale
     * CSMA-pending or in-flight TX frame can never go out on the new session */
    uint32_t curSession = 0;
    bool req = aprs_state(&curSession);
    if (!req) {
        session = curSession;
        txPending = false;
        stopSampling();
        endTx(false);
        radio_disableRtx();
        status->opStatus = OFF;
        aprs_setAfLevel(0, 0);
        sleepFor(0, 5);
        return;
    }
    if (curSession != session || newCfg) {
        session = curSession;
        if (txPending) {
            txPending = false;
            aprs_txDrop();
        }
        if (txStream >= 0) {
            aprs_txDrop();
            endTx(false);
            status->opStatus = OFF;
        }
        afsk_demodInit(&demod);
        aprs_setAfLevel(0, 0);
    }

    /* Transmitting: one half buffer per call, so that a new configuration
     * (aprs_stop() among them) is seen between them */
    if (txStream >= 0) {
        bool abort = (status->txDisable != 0)
                  || !aprs_txAllowed(status->txFrequency);
        if (abort) {
            aprs_txDrop();
            endTx(false);
            status->opStatus = OFF;
        } else {
            stream_sample_t *out = outputStream_getIdleBuffer(txStream);
            size_t n = (out != NULL) ? afsk_modRead(&mod, out, HALF_SAMPLES) : 0;
            bool late = (getTick() - txStart) > TX_MAX_MS;
            if (n > 0 && !late) {
                memset(out + n, 0, (HALF_SAMPLES - n) * sizeof(*out));
                if (outputStream_sync(txStream, true))
                    return;
            }
            bool done = (out != NULL && n == 0 && !late);
            if (!done)
                aprs_txDrop();
            endTx(done);
            status->opStatus = OFF; /* Back to RX below */
        }
    }

    /* A frame to send: refused at once if transmitting is not allowed */
    if (txPending
        && (status->txDisable != 0 || !aprs_txAllowed(status->txFrequency))) {
        txPending = false;
        aprs_txDrop();
    }
    if (!txPending) {
        uint8_t frame[AX25_MAX_FRAME];
        size_t len = aprs_txNext(frame, sizeof(frame));
        if (len > 0) {
            if (status->txDisable == 0 && aprs_txAllowed(status->txFrequency)
                && afsk_modInit(&mod, frame, len, TX_DELAY_FLAGS, TX_TAIL_FLAGS,
                                TX_AMPLITUDE)) {
                txPending = true;
                queuedAt = getTick();
                nextSlot = queuedAt + CSMA_SLOT_MS; /* Lets the RSSI settle */
            } else {
                aprs_txDrop();
            }
        }
    }

    /* CSMA, checked while receiving (the RSSI is updated in RX only) */
    if (txPending && status->opStatus == RX && getTick() >= nextSlot) {
        rssi_t level = sql_levelToDbm(status->sqlLevel);
        if (level < CSMA_FLOOR_DBM)
            level = CSMA_FLOOR_DBM;
        bool clear = rtx_getRssi() <= level;
        nextSlot = getTick() + CSMA_SLOT_MS;
        if (getTick() - queuedAt > CSMA_GIVEUP_MS) {
            txPending = false;
            aprs_txDrop();
        } else if (clear && (rand() & 0xFF) <= CSMA_PERSIST) {
            txPending = false;
            if (startTx(status))
                return;
            aprs_txDrop();
            status->opStatus = OFF; /* No TX path: back to RX below */
        }
    }

    if (status->opStatus != RX) {
        radio_disableRtx();
        radio_enableRx();
        status->opStatus = RX;
        startRx = true;
    }
    if (startRx) {
        startSampling();
        startRx = false;
    }

    /* Blocks until half a buffer is in: the UI shares this priority */
    enum PathStatus path = audioPath_getStatus(rxPath);
    if (path == PATH_SUSPENDED) {
        sleepFor(0, 10);
        return;
    }
    dataBlock_t block = { NULL, 0 };
    if (path == PATH_OPEN && rxStream >= 0)
        block = inputStream_getData(rxStream);
    if (block.data == NULL) {
        /* No path, or the stream failed (lost or stalled): start again */
        stopSampling();
        startRx = true;
        sleepFor(0, 10);
        return;
    }

    /* 48 kHz to 24 kHz, in place: the mean of each pair. The level is for
     * the UI, to set the RX gain on the radio (peak on raw samples so
     * positive or negative rail clipping reports 100%) */
    size_t n = block.len / 2;
    int32_t peak = 0;
    uint64_t sumSq = 0;
    for (size_t i = 0; i < n; i++) {
        int32_t s0 = block.data[2 * i];
        int32_t s1 = block.data[2 * i + 1];
        int32_t s = (s0 + s1) / 2;
        block.data[i] = (int16_t)s;
        peak = std::max(peak, std::max(std::abs(s0), std::abs(s1)));
        sumSq += (uint32_t)(s * s);
    }
    if (n > 0) {
        int32_t peakPct = std::min<int32_t>(100, peak * 100 / 32767);
        int32_t rmsPct = std::min<int32_t>(
            100, (int32_t)(sqrtf((float)(sumSq / n)) * 100.0f / 32768.0f));
        aprs_setAfLevel((uint8_t)peakPct, (uint8_t)rmsPct);
    }
    afsk_demodProcess(&demod, block.data, n, onFrame, NULL);
}

#endif /* CONFIG_APRS */
