/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "rtx/OpMode_YSF.hpp"

#ifdef CONFIG_YSF

#include <stdio.h>
#include <string.h>
#ifdef __ZEPHYR__
#include <zephyr/kernel.h>
#endif
#include "hwconfig.h"
#include "core/replay.h"
#include "core/state.h"
#include "core/utils.h"
#include "interfaces/audio.h"
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "interfaces/radio.h"
#include "protocols/YSF/YsfDemod.h"
#include "protocols/YSF/YsfFec.h"
#include "protocols/YSF/YsfLink.h"
#include "protocols/YSF/YsfSpeech.h"
#include "protocols/YSF/YsfStatus.h"
#ifdef CONFIG_YSF_TX
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "protocols/DMR/DmrTxVoice.h"
#include "protocols/M17/DSP.hpp"
#include "protocols/YSF/YsfTx.h"
#ifdef CONFIG_DMR_TX
#include "protocols/DMR/DmrMod.h"
#include "rtx/OpMode_DMR.hpp"
#endif
#ifdef CONFIG_ROGER_BEEP
#include "core/roger_beep.h"
#endif
#endif
#ifdef CONFIG_TETRA_LOG
#include "protocols/TETRA/TetraLog.h"
#endif

/* 48 kHz baseband input, 30 ms per half buffer */
#define YSF_SAMPLE_RATE 48000
#define HALF_SAMPLES    1440

/* Samples dropped after start or retune (100 ms at 48 kHz) */
#define SETTLE_SAMPLES 4800

/* Signal summary in the log this often, ms */
#define LOG_SIGNAL_MS 10000

#ifdef CONFIG_TETRA_LOG
#define YLOG(...) tetraLog_printf(getTick(), __VA_ARGS__)
#else
#define YLOG(...) \
    do {          \
    } while (0)
#endif

/* Share DMR's 48 kHz baseband DMA buffer when DMR RX is built */
#ifdef CONFIG_DMR_RX
extern int16_t dmrBaseband[2 * HALF_SAMPLES];
#define baseband dmrBaseband
#else
static int16_t ysfBaseband[2 * HALF_SAMPLES];
#define baseband ysfBaseband
#endif

#ifdef CONFIG_YSF_SECTION
#define YSF_LARGE __attribute__((section(CONFIG_YSF_SECTION)))
#else
#define YSF_LARGE
#endif

static struct {
    struct ysfDemod demod;
    struct ysfLink link;
} receiver YSF_LARGE;

static uint32_t rxHz;
static bool callMuted;
static bool wasLocked;

#if defined(__ZEPHYR__) && defined(CONFIG_TETRA_LOG)
static uint32_t busyCycles;
static uint32_t busySamples;
#endif
#ifdef CONFIG_TETRA_LOG
static long long lastSignalLog;
static char loggedSrc[YSF_CALL_MAX];
static char loggedDst[YSF_CALL_MAX];
static uint8_t loggedDt;
static uint8_t loggedDgId;
#endif

#ifdef __ZEPHYR__
static int rxPrio;
static bool rxPrioRaised;
#endif

#ifdef CONFIG_TETRA_LOG
static const char *mhz(uint32_t hz)
{
    static char buf[2][16];
    static unsigned next;
    next = (next + 1u) % 2u;
    snprintf(buf[next], sizeof(buf[next]), "%lu.%05lu",
             (unsigned long)(hz / 1000000u),
             (unsigned long)((hz % 1000000u) / 10u));
    return buf[next];
}

static const char *dtName(uint8_t dt)
{
    switch (dt) {
        case YSF_DT_VD1:
            return "DN1";
        case YSF_DT_DATA_FR:
            return "DATA";
        case YSF_DT_VD2:
            return "DN";
        case YSF_DT_VOICE_FR:
            return "VW";
        default:
            return "?";
    }
}

static void logCallEvent(const struct ysfCallInfo *c, bool isStart)
{
    if (c == NULL)
        return;

    if (!isStart && c->dt == loggedDt && c->dgId == loggedDgId
        && strcmp(c->src, loggedSrc) == 0 && strcmp(c->dst, loggedDst) == 0)
        return;

    strncpy(loggedSrc, c->src, sizeof(loggedSrc) - 1u);
    loggedSrc[sizeof(loggedSrc) - 1u] = '\0';
    strncpy(loggedDst, c->dst, sizeof(loggedDst) - 1u);
    loggedDst[sizeof(loggedDst) - 1u] = '\0';
    loggedDt = c->dt;
    loggedDgId = c->dgId;

    YLOG("ysf %s %s DG%02u %s -> %s", isStart ? "call" : "update",
         dtName(c->dt), (unsigned)c->dgId,
         (c->src[0] != '\0') ? c->src : "?",
         (c->dst[0] != '\0') ? c->dst : "ALL");
}
#endif /* CONFIG_TETRA_LOG */

static void updateReplayTag(const struct ysfCallInfo *c)
{
#ifdef CONFIG_REPLAY
    struct replayTag tag;
    memset(&tag, 0, sizeof(tag));
    tag.mode = OPMODE_YSF;
    tag.hz = rxHz;
    strncpy(tag.channel, state.channel.name, sizeof(tag.channel) - 1u);
    if (c != NULL) {
        strncpy(tag.from, c->src, sizeof(tag.from) - 1u);
        strncpy(tag.to, c->dst, sizeof(tag.to) - 1u);
    }
    replay_setTag(&tag);
#else
    (void)c;
    (void)rxHz;
#endif
}

static void onDemodFrame(const struct ysfDemodFrame *frame, void *ctx)
{
    (void)ctx;
    ysfLink_frame(&receiver.link, frame, getTick());
}

static void onVoice(const struct ysfVoiceData *voice, void *ctx)
{
    (void)ctx;
    if (callMuted || voice == NULL)
        return;
    ysfSpeech_frame(voice);
}

static void onCallStart(const struct ysfCallInfo *call, void *ctx)
{
    (void)ctx;
    callMuted = false;
    ysf_statusCallStart(call, getTick());
    updateReplayTag(call);
#ifdef CONFIG_TETRA_LOG
    logCallEvent(call, true);
#endif
}

static void onCallUpdate(const struct ysfCallInfo *call, void *ctx)
{
    (void)ctx;
    if (callMuted)
        return;
    ysf_statusCallUpdate(call, getTick());
    updateReplayTag(call);
#ifdef CONFIG_TETRA_LOG
    logCallEvent(call, false);
#endif
}

static void onCallEnd(const struct ysfCallInfo *call, void *ctx)
{
    (void)ctx;
    bool wasMuted = callMuted;
    callMuted = false;
    if (!wasMuted) {
        long long now = getTick();
        if (call != NULL)
            ysf_statusCallUpdate(call, now);
        ysf_statusCallEnd(now, false);
    }
#ifdef CONFIG_TETRA_LOG
    loggedSrc[0] = '\0';
    loggedDst[0] = '\0';
    loggedDt = 0xFFu;
    loggedDgId = 0xFFu;
    YLOG("ysf call end");
#endif
}

static void onFich(const struct ysfFich *fich, bool accepted, void *ctx)
{
    (void)accepted;
    (void)ctx;
    if (fich != NULL)
        ysf_statusFich(fich->sq, fich->dt);
}

static const struct ysfLinkCallbacks linkCallbacks = {
    onVoice,
    onCallStart,
    onCallUpdate,
    onCallEnd,
    onFich,
};

#ifdef CONFIG_YSF_TX
/*
 * Phase-1 YSF DN (DT=2) C4FM transmission for Pi-Star / MMDVMHost:
 * on PTT or VOX, transmits 2 Header frames (CSD1 + CSD2), DN voice frames
 * (Short DCH FN=0..5 + 5x 104-bit VD2 AMBE+2 from DmrTxVoice or silence)
 * while keyed and until speech + roger beep have drained, then 2 Terminator
 * frames.
 */
#define TX_FINISH_MAX_MS 3000
/*
 * Outer deviation, scaled from M17's 2400 Hz (OpMode_DMR.cpp). C4FM is
 * +-2700 Hz, but the filter's peaks are 1.83 times the outer level: above
 * 1980 Hz they clip in 16 bits. The BK4819 makes 2700 Hz of these 1944
 * (C62_YSF_TX_REG40, radio_C62.cpp), not larger samples.
 */
#define M17_RRC_GAIN 23000.0f
#define YSF_OVER_M17 (1944.0f / 2400.0f)

#ifdef CONFIG_DMR_TX
extern int16_t dmrTxBuffer[2 * DMR_MOD_PERIOD_SAMPLES];
static_assert(YSF_MOD_HALF_SAMPLES <= DMR_MOD_PERIOD_SAMPLES,
              "YSF half-frames fit in DMR's transmit buffer");
#define txBuffer dmrTxBuffer
#else
static int16_t ysfTxBuffer[2 * YSF_MOD_HALF_SAMPLES] YSF_LARGE
    __attribute__((aligned(4)));
#define txBuffer ysfTxBuffer
#endif

static struct ysfMod txMod;
static struct ysfTxCall txCall;
static uint8_t txFrame[YSF_TX_FRAME_BITS];
static char txAmbe[5][49];
static unsigned txHalf;   /* Half of txFrame sent next (0 or 1) */
static unsigned txSeq;    /* Frames built in this call */
static unsigned txVoice;  /* DN voice frames built in this call */
static unsigned txSilent; /* DN voice frames sent with silence */
static unsigned txLeft;   /* Terminator frames still to send */
static bool txFinishing;  /* Key released: draining speech + roger beep */
static bool txEnding;     /* Terminator frames next */
static bool txActive;     /* TX session active (for disable() cleanup) */
static long long txFinishStart;
static long long txStart;
static uint32_t txFreq;
static pathId txPath = -1;
static streamId txStream = -1;
static stream_sample_t *txIdle;
static bool startTx;
#if defined(CONFIG_ROGER_BEEP) && defined(CONFIG_DMR_TX)
static bool txByPtt; /* Keyed with PTT, not VOX */
#endif
#ifdef __ZEPHYR__
static int txPrio;
static bool txPrioRaised;
#endif

static bool txKeyed(const rtxStatus_t *rtx)
{
    (void)rtx;
    bool ptt = platform_getPttStatus();
    bool vox = false;
#if defined(CONFIG_VOX) && defined(CONFIG_DMR_TX)
    vox = dmrTxVox(rtx, ysfDemod_locked(&receiver.demod));
#endif
#if defined(CONFIG_ROGER_BEEP) && defined(CONFIG_DMR_TX)
    if ((rtx->opStatus != TX) && (ptt || vox))
        txByPtt = ptt;
#endif
    return ptt || vox;
}

static bool txFailed;

static bool txWanted(const rtxStatus_t *rtx)
{
    bool keyed = txKeyed(rtx);
    if (!keyed)
        txFailed = false;
    if (!keyed || txFailed)
        return false;
    if (rtx->txDisable) {
        if (rtx->txMenuLock)
            return false; /* The UI is about to leave the menu */
        txFailed = true;
        rtx_setTxRefuse(TX_REFUSE_RX_ONLY);
        return false;
    }
    if (!callsign_isSet(state.settings.callsign)) {
        txFailed = true;
        rtx_setTxRefuse(TX_REFUSE_NO_CALL);
        return false;
    }
    return true;
}

static bool txBegin(const rtxStatus_t *rtx)
{
    float dc = 0.0f;
    for (size_t i = 0; i < M17::rrc_taps_48k.size(); i += YSF_MOD_SPS)
        dc += M17::rrc_taps_48k[i];
    float outer = 3.0f * M17_RRC_GAIN * dc * YSF_OVER_M17;
#ifdef CONFIG_TX_BASEBAND_INVERT
    /* The modulator inverts, as for M17, DMR, and NXDN */
    outer = -outer;
#endif
    ysfMod_init(&txMod, outer);

    memset(&txCall, 0, sizeof(txCall));
    ysfTx_callsign(state.settings.callsign, txCall.src);
    memcpy(txCall.dst, "ALL       ", 10u);
    memset(txCall.down, ' ', 10u);
    memset(txCall.up, ' ', 10u);
    ysfTx_radioId(state.settings.ysfRadioId, txCall.radioId);
    txCall.dgId = ysfTx_effectiveDgId(&state.channel);

    txHalf = 0u;
    txSeq = 0u;
    txVoice = 0u;
    txSilent = 0u;
    txLeft = YSF_TX_TERMINATORS;
    txFinishing = false;
    txEnding = false;
    txStart = getTick();
    txFreq = rtx->txFrequency;
    txActive = true;

#ifdef __ZEPHYR__
    /*
     * Above the speech encoder while sending so TX bursts never underrun
     * while the encoder runs (same pattern as OpMode_DMR.cpp).
     */
    if (!txPrioRaised) {
        txPrio = k_thread_priority_get(k_current_get());
        k_thread_priority_set(k_current_get(), txPrio - 1);
        txPrioRaised = true;
    }
#endif

    memset(txBuffer, 0, sizeof(txBuffer));
    /* Release shared PSRAM speech stack/DTCM before starting TX encoder */
    ysfSpeech_stop();
    bool voice = dmrTxVoice_start();
    (void)voice;

    radio_enableTx();
    txPath = audioPath_request(SOURCE_MCU, SINK_RTX, PRIO_TX);
    if (txPath < 0)
        return false;
    txStream = audioStream_start(txPath, txBuffer, 2 * YSF_MOD_HALF_SAMPLES,
                                 YSF_MOD_RATE,
                                 STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (txStream < 0)
        return false;
    txIdle = outputStream_getIdleBuffer(txStream);
    if (txIdle == NULL)
        return false;

    YLOG("ysf tx on %s: %.10s DG%02u RID %.5s, %s", mhz(rtx->txFrequency),
         txCall.src, (unsigned)txCall.dgId, txCall.radioId,
         voice ? "speech" : "silence");
    return true;
}

static void txEnd(void)
{
    if (txStream >= 0)
        audioStream_stop(txStream);
    if (txPath >= 0)
        audioPath_release(txPath);
    txStream = -1;
    txPath = -1;
    txIdle = NULL;
    radio_disableRtx();
    dmrTxVoice_stop();
#ifdef __ZEPHYR__
    if (txPrioRaised) {
        k_thread_priority_set(k_current_get(), txPrio);
        txPrioRaised = false;
    }
#endif
    txActive = false;

    uint32_t frames = 0u, underruns = 0u, encodeUs = 0u;
    dmrTxVoice_stats(&frames, &underruns, &encodeUs);
    (void)frames;
    (void)underruns;
    (void)encodeUs;
    (void)txStart;
    (void)txSilent;
    YLOG("ysf tx off: %u frames, %lu ms; speech %lu frames, %u silent, "
         "encode up to %lu us",
         txSeq, (unsigned long)(getTick() - txStart), (unsigned long)frames,
         txSilent, (unsigned long)encodeUs);
}

static bool txNextFrame(const rtxStatus_t *rtx)
{
    /* Key released (or VOX quiet): flush remaining speech and roger beep,
     * then transmit 2 Terminator frames */
    if (!txFinishing && !txKeyed(rtx)) {
#ifdef CONFIG_ROGER_BEEP
        static uint16_t tones[ROGER_BEEP_MAX_FRAMES];
        size_t n = rogerBeep_frames(state.settings.rogerBeep, tones,
                                    ROGER_BEEP_MAX_FRAMES);
        dmrTxVoice_finish(tones, n);
#else
        dmrTxVoice_finish(NULL, 0);
#endif
        txFinishing = true;
        txFinishStart = getTick();
    }

    if (txSeq < YSF_TX_HEADERS) {
        ysfTx_headerFrame(txFrame, &txCall);
    } else if (!txEnding) {
        if (!dmrTxVoice_frames49(txAmbe)) {
            ysfTx_silence(txAmbe);
            txSilent++;
        }
        ysfTx_dnFrame(txFrame, &txCall, (uint8_t)(txVoice % 6u), txAmbe);
        txVoice++;
        if (txFinishing
            && (dmrTxVoice_drained()
                || (getTick() - txFinishStart > TX_FINISH_MAX_MS))) {
            txEnding = true;
        }
    } else if (txLeft > 0u) {
        ysfTx_termFrame(txFrame, &txCall);
        txLeft--;
    } else {
        return false;
    }

    txSeq++;
    return true;
}

static bool txNext(const rtxStatus_t *rtx)
{
    if (txHalf == 0u && !txNextFrame(rtx))
        return false;
    if (txIdle == NULL) {
        txFailed = true;
        return false;
    }
    ysfMod_half(&txMod, &txFrame[480u * txHalf], txIdle);
    if (!outputStream_sync(txStream, true)) {
        txFailed = true;
        return false;
    }
    txIdle = outputStream_getIdleBuffer(txStream);
    txHalf ^= 1u;
    return true;
}
#endif /* CONFIG_YSF_TX */

OpMode_YSF::OpMode_YSF()
    : enabled(false)
    , startRx(false)
    , dataErrors(0)
    , settle(SETTLE_SAMPLES)
    , freq(0)
    , basebandPath(-1)
    , basebandId(-1)
{
}

OpMode_YSF::~OpMode_YSF()
{
    disable();
}

void OpMode_YSF::reset()
{
    settle = SETTLE_SAMPLES;
    ysfSpeech_drop();
    ysfDemod_reset(&receiver.demod);
    ysfLink_reset(&receiver.link);
    ysf_statusReset(freq);

    struct ysfFilter f;
    ysf_getFilter(&f);
    ysfLink_setDgIdFilter(&receiver.link, f.dgIdFilter);

    callMuted = false;
    wasLocked = false;

#ifdef CONFIG_TETRA_LOG
    loggedSrc[0] = '\0';
    loggedDst[0] = '\0';
    loggedDt = 0xFFu;
    loggedDgId = 0xFFu;
    if (freq != 0u)
        YLOG("ysf start on %s", mhz(freq));
    lastSignalLog = getTick();
#endif
}

static uint16_t lastChannelSeq;

void OpMode_YSF::enable()
{
    /* PSRAM is NOLOAD (not zeroed at boot): clear explicitly on enable */
    memset(&receiver, 0, sizeof(receiver));
    ysfDemod_init(&receiver.demod, onDemodFrame, NULL);
    ysfLink_init(&receiver.link, &linkCallbacks, NULL);

    freq = 0u;
    lastChannelSeq = 0u;
    reset();
    enabled = true;
    startRx = true;
#ifdef CONFIG_YSF_TX
    startTx = false;
    txFailed = false;
#endif
    ysfSpeech_start();

#ifdef __ZEPHYR__
    if (!rxPrioRaised) {
        rxPrio = k_thread_priority_get(k_current_get());
        k_thread_priority_set(k_current_get(), (rxPrio > YSF_RX_PRIORITY) ?
                                                   YSF_RX_PRIORITY :
                                                   rxPrio);
        rxPrioRaised = true;
    }
#endif
}

void OpMode_YSF::disable()
{
    if (!enabled)
        return;
    enabled = false;
    startRx = false;
#ifdef CONFIG_YSF_TX
    startTx = false;
    txFailed = false;
    if (txActive || txStream >= 0 || txPath >= 0) {
        txEnd();
        platform_ledOff(RED);
    }
#if defined(CONFIG_VOX) && defined(CONFIG_DMR_TX)
    dmrTxVoxOff();
#endif
#endif
#ifdef __ZEPHYR__
    if (rxPrioRaised) {
        k_thread_priority_set(k_current_get(), rxPrio);
        rxPrioRaised = false;
    }
#endif
    ysfSpeech_stop();
    stopSampling();
    radio_disableRtx();
    ysfDemod_reset(&receiver.demod);
    ysfLink_reset(&receiver.link);
    ysf_statusReset(0u);
}

bool OpMode_YSF::startSampling()
{
    if (basebandId >= 0 || basebandPath >= 0)
        stopSampling();
    basebandPath = audioPath_request(SOURCE_RTX, SINK_MCU, PRIO_RX);
    if (basebandPath < 0)
        return false;
    basebandId = audioStream_start(basebandPath, baseband, 2 * HALF_SAMPLES,
                                   YSF_SAMPLE_RATE,
                                   STREAM_INPUT | BUF_CIRC_DOUBLE);
    if (basebandId < 0) {
        stopSampling();
        return false;
    }
    return true;
}

void OpMode_YSF::stopSampling()
{
    if (basebandId >= 0)
        audioStream_terminate(basebandId);
    if (basebandPath >= 0)
        audioPath_release(basebandPath);
    basebandId = -1;
    basebandPath = -1;
}

void OpMode_YSF::pollControls(long long now)
{
    struct ysfFilter f;
    ysf_getFilter(&f);
    ysfLink_setDgIdFilter(&receiver.link, f.dgIdFilter);

    if (ysf_takeSkip()) {
        if (ysf_statusActive())
            callMuted = true;
        ysfSpeech_drop();
        ysf_statusCallEnd(now, true);
        (void)ysf_takeSkip();
    }
}

void OpMode_YSF::update(rtxStatus_t *const rtx, const bool newCfg)
{
#ifndef CONFIG_YSF_TX
    (void)newCfg;
#endif
    switch (rtx->opStatus) {
        case OFF:
            radio_disableRtx();
#ifdef CONFIG_YSF_TX
            if (txWanted(rtx)) {
                rtx->opStatus = TX;
                startTx = true;
                return;
            }
#endif
            if (startRx) {
                rtx->opStatus = RX;
                return;
            }
            sleepFor(0, 30);
            return;

        case RX:
#ifdef CONFIG_YSF_TX
            if (txWanted(rtx)) {
                stopSampling();
                ysfSpeech_drop();
                ysfDemod_reset(&receiver.demod);
                ysfLink_reset(&receiver.link);
                ysf_statusReset(freq);
                wasLocked = false;
                rtx->opStatus = TX;
                startTx = true;
                return;
            }
#endif
            break;

#ifdef CONFIG_YSF_TX
        case TX:
            if (rtx->txDisable
                || (!startTx && newCfg && rtx->txFrequency != txFreq)) {
                startTx = false;
                txFailed = true;
                if (txActive) {
                    txEnd();
                    ysfSpeech_start();
                    platform_ledOff(RED);
                }
                rtx->opStatus = OFF;
                startRx = true;
                settle = SETTLE_SAMPLES;
                return;
            }
            if (startTx) {
                startTx = false;
#if defined(CONFIG_ROGER_BEEP) && defined(CONFIG_DMR_TX)
                /* Not for VOX: it would delay the start of what is said */
                if (txByPtt)
                    dmrTxTalkPermit(state.settings.talkPermit);
#endif
                platform_ledOn(RED);
                if (!txBegin(rtx)) {
                    YLOG("ysf tx: no output stream");
                    txFailed = true;
                    txEnd();
                    ysfSpeech_start();
                    platform_ledOff(RED);
                    rtx->opStatus = OFF;
                    startRx = true;
                    settle = SETTLE_SAMPLES;
                    return;
                }
            }
            if (!txNext(rtx)) {
                txEnd();
                ysfSpeech_start();
                platform_ledOff(RED);
                rtx->opStatus = OFF;
                startRx = true;
                settle = SETTLE_SAMPLES;
            }
            return;
#endif

        default:
            rtx->opStatus = OFF;
            startRx = true;
            return;
    }

    if (startRx) {
        if (!startSampling()) {
            sleepFor(0, 10);
            return;
        }
        radio_enableRx();
        startRx = false;
    }

    if (rtx->rxFrequency != freq || rtx->channelSeq != lastChannelSeq) {
        freq = rtx->rxFrequency;
        lastChannelSeq = rtx->channelSeq;
        reset();
    }
    rxHz = freq;

    if (audioPath_getStatus(basebandPath) != PATH_OPEN) {
        sleepFor(0, 10);
        return;
    }

    dataBlock_t block = inputStream_getData(basebandId);
    if (block.data == NULL) {
        if (dataErrors++ == 0u) {
            ysfDemod_reset(&receiver.demod);
            ysfLink_reset(&receiver.link);
            YLOG("ysf samples lost: resync");
        } else {
            sleepFor(0, 10);
        }
        return;
    }
    dataErrors = 0u;

    long long now = getTick();
    pollControls(now);

    if (settle > 0u) {
        settle -= (block.len < settle) ? block.len : settle;
        return;
    }

#if defined(__ZEPHYR__) && defined(CONFIG_TETRA_LOG)
    uint32_t startCyc = k_cycle_get_32();
#endif
    ysfDemod_feed(&receiver.demod, block.data, block.len);
#if defined(__ZEPHYR__) && defined(CONFIG_TETRA_LOG)
    busyCycles += k_cycle_get_32() - startCyc;
    busySamples += (uint32_t)block.len;
#endif

    now = getTick();
    ysfLink_tick(&receiver.link, now);

    bool locked = ysfDemod_locked(&receiver.demod);
    uint16_t symErr = ysfDemod_symbolError(&receiver.demod);
    bool inv = ysfDemod_inverted(&receiver.demod);
    uint32_t good = ysfLink_goodFrames(&receiver.link);
    uint32_t bad = ysfLink_badFrames(&receiver.link);

    if (locked != wasLocked) {
        wasLocked = locked;
        YLOG(locked ? "ysf locked" : "ysf lock lost");
    }

    ysf_statusSignal(locked, symErr, inv, good, bad);

#ifdef CONFIG_TETRA_LOG
    if (now - lastSignalLog >= LOG_SIGNAL_MS) {
        lastSignalLog = now;
        unsigned load = 0u;
#ifdef __ZEPHYR__
        if (busySamples != 0u) {
            uint64_t sampleCycles = (uint64_t)busySamples
                                  * sys_clock_hw_cycles_per_sec()
                                  / YSF_SAMPLE_RATE;
            load = (unsigned)((uint64_t)busyCycles * 100u / sampleCycles);
        }
        busyCycles = 0u;
        busySamples = 0u;
#endif
        YLOG("ysf signal %d dBm, %s, err %u%%, frames %lu ok %lu bad%s, "
             "cpu %u%%",
             radio_getRssi(), locked ? "locked" : "no lock", (unsigned)symErr,
             (unsigned long)good, (unsigned long)bad, inv ? ", inv" : "",
             load);
#ifdef CONFIG_YSF_VOICE
        uint32_t frames, errors, played, busy, decodeUs;
        ysfSpeech_stats(&frames, &errors, &played, &busy, &decodeUs);
        if (frames != 0u) {
            YLOG("ysf speech: %lu frames, %lu errs, %lu played, %lu busy, "
                 "max %lu us",
                 (unsigned long)frames, (unsigned long)errors,
                 (unsigned long)played, (unsigned long)busy,
                 (unsigned long)decodeUs);
        }
#endif
    }
#endif /* CONFIG_TETRA_LOG */
}

#endif /* CONFIG_YSF */
