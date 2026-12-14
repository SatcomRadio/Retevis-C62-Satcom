/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include "hwconfig.h"
#include "core/pager.h"
#include "interfaces/delays.h"
#include "interfaces/radio.h"
#include "rtx/rtx.h"
#include "rtx/OpMode_Pager.hpp"

#ifdef CONFIG_PAGER

/* Input rate: the codec's own (48 kHz), averaged in pairs to the decoders' */
#define IN_RATE (2 * PAGER_SAMPLE_RATE)
/* 30 ms per half buffer, as DMR and APRS read it */
#define HALF_SAMPLES 1440

/* Decoder states: in PSRAM on the C62 (initialized before use; not zeroed
 * at boot). Share DMR's 48 kHz baseband DMA buffer when DMR RX is built:
 * only one OpMode runs at a time. */
#ifdef CONFIG_PAGER_SECTION
#define PAGER_BSS_ATTR \
    __attribute__((section(CONFIG_PAGER_SECTION), aligned(4)))
#else
#define PAGER_BSS_ATTR
#endif
#ifdef CONFIG_DMR_RX
extern int16_t dmrBaseband[2 * HALF_SAMPLES];
#define samples dmrBaseband
#else
static int16_t samples[2 * HALF_SAMPLES] PAGER_BSS_ATTR;
#endif
static pocsag_t pocsag PAGER_BSS_ATTR;
static flex_t flex PAGER_BSS_ATTR;

static void onMessage(const pager_msg_t *msg, void *ctx)
{
    (void)ctx;
    pager_logAdd(msg);
}

OpMode_Pager::OpMode_Pager()
    : startRx(false), session(0), proto(PAGER_FLEX), speed(0), rxPath(-1),
      rxStream(-1)
{
}

OpMode_Pager::~OpMode_Pager()
{
    disable();
}

void OpMode_Pager::resetDecoder()
{
    proto = pager_protocol();
    if (proto == PAGER_POCSAG)
        pocsag_init(&pocsag);
    else
        flex_init(&flex);
    applySpeed();
    pager_setAfLevel(0, 0);
}

/* The speed setting: kept by the decoder until its next init */
void OpMode_Pager::applySpeed()
{
    speed = pager_speed(proto);
    if (proto == PAGER_POCSAG)
        pocsag_setBaud(&pocsag, speed);
    else
        flex_setBaud(&flex, speed);
}

void OpMode_Pager::enable()
{
    pager_state(&session);
    resetDecoder();
    startRx = true;
}

void OpMode_Pager::disable()
{
    startRx = false;
    stopSampling();
    radio_disableRtx();
    pager_setAfLevel(0, 0);
}

void OpMode_Pager::startSampling()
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

void OpMode_Pager::stopSampling()
{
    if (rxStream >= 0)
        audioStream_terminate(rxStream);
    if (rxPath >= 0)
        audioPath_release(rxPath);
    rxStream = -1;
    rxPath = -1;
}

void OpMode_Pager::update(rtxStatus_t *const status, const bool newCfg)
{
    (void)newCfg;

    uint32_t curSession = 0;
    if (!pager_state(&curSession)) {
        session = curSession;
        stopSampling();
        radio_disableRtx();
        status->opStatus = OFF;
        pager_setAfLevel(0, 0);
        sleepFor(0, 5);
        return;
    }
    if (curSession != session || pager_protocol() != proto) {
        session = curSession;
        resetDecoder();
    } else if (pager_speed(proto) != speed) {
        applySpeed();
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
        pager_setAfLevel((uint8_t)peakPct, (uint8_t)rmsPct);
    }
    if (proto == PAGER_POCSAG)
        pocsag_process(&pocsag, block.data, n, onMessage, NULL);
    else
        flex_process(&flex, block.data, n, onMessage, NULL);
}

#endif /* CONFIG_PAGER */
