/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "rtx/OpMode_DSTAR.hpp"

#ifdef CONFIG_DSTAR

#include <stdio.h>
#include <string.h>
#ifdef __ZEPHYR__
#include <zephyr/kernel.h>
#endif
#include "hwconfig.h"
#include "core/replay.h"
#include "core/state.h"
#include "core/ui.h"
#include "core/utils.h"
#include "interfaces/audio.h"
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "interfaces/radio.h"
#include "protocols/DSTAR/DstarDemod.h"
#include "protocols/DSTAR/DstarFec.h"
#include "protocols/DSTAR/DstarLink.h"
#include "protocols/DSTAR/DstarSpeech.h"
#include "protocols/DSTAR/DstarStatus.h"
#ifdef CONFIG_DSTAR_TX
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "protocols/DMR/DmrTxVoice.h"
#include "protocols/M17/DSP.hpp"
#include "protocols/DSTAR/DstarTx.h"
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
#define DSTAR_SAMPLE_RATE 48000
#define HALF_SAMPLES      1440

/* Samples dropped after start or retune (100 ms at 48 kHz) */
#define SETTLE_SAMPLES 4800

/* Signal summary in the log this often, ms */
#define LOG_SIGNAL_MS 10000

#ifdef CONFIG_TETRA_LOG
#define DLOG(...) tetraLog_printf(getTick(), __VA_ARGS__)
#else
#define DLOG(...) \
    do {          \
    } while (0)
#endif

/* Share DMR's 48 kHz baseband DMA buffer when DMR RX is built */
#ifdef CONFIG_DMR_RX
extern int16_t dmrBaseband[2 * HALF_SAMPLES];
#define baseband dmrBaseband
#else
static int16_t dstarBaseband[2 * HALF_SAMPLES];
#define baseband dstarBaseband
#endif

#ifdef CONFIG_DSTAR_SECTION
#define DSTAR_LARGE __attribute__((section(CONFIG_DSTAR_SECTION)))
#else
#define DSTAR_LARGE
#endif

static struct {
    struct dstarDemod demod;
    struct dstarLink link;
} receiver DSTAR_LARGE;

static uint32_t rxHz;
static bool callMuted;
static bool wasLocked;

#if defined(__ZEPHYR__) && defined(CONFIG_TETRA_LOG)
static uint32_t busyCycles;
static uint32_t busySamples;
#endif
#ifdef CONFIG_TETRA_LOG
static long long lastSignalLog;
static char loggedMy[DSTAR_CALL_MAX];
static char loggedUr[DSTAR_CALL_MAX];
static char loggedText[DSTAR_TEXT_MAX];
#endif

#ifdef __ZEPHYR__
static int rxPrio;
static bool rxPrioRaised;
#endif

static void copyField(char *dst, size_t dstSize, const char *src)
{
    if (dst == NULL || dstSize == 0u)
        return;
    size_t n = 0u;
    if (src != NULL) {
        while (n + 1u < dstSize && src[n] != '\0')
            n++;
        if (n > 0u)
            memcpy(dst, src, n);
    }
    dst[n] = '\0';
}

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

static void logCallEvent(const struct dstarCallInfo *c, bool isStart)
{
    if (c == NULL)
        return;

    if (!isStart && strcmp(c->my, loggedMy) == 0 && strcmp(c->ur, loggedUr) == 0
        && strcmp(c->text, loggedText) == 0)
        return;

    copyField(loggedMy, sizeof(loggedMy), c->my);
    copyField(loggedUr, sizeof(loggedUr), c->ur);
    copyField(loggedText, sizeof(loggedText), c->text);

    DLOG("dstar %s %s/%s -> %s%s%s", isStart ? "call" : "update",
         (c->my[0] != '\0') ? c->my : "?",
         (c->my2[0] != '\0') ? c->my2 : "",
         (c->ur[0] != '\0') ? c->ur : "CQCQCQ",
         (c->text[0] != '\0') ? " : " : "",
         (c->text[0] != '\0') ? c->text : "");
}
#endif /* CONFIG_TETRA_LOG */

static void updateReplayTag(const struct dstarCallInfo *c)
{
#ifdef CONFIG_REPLAY
    struct replayTag tag;
    memset(&tag, 0, sizeof(tag));
    tag.mode = OPMODE_DSTAR;
    tag.hz = rxHz;
    copyField(tag.channel, sizeof(tag.channel), state.channel.name);
    if (c != NULL) {
        copyField(tag.from, sizeof(tag.from), c->my);
        copyField(tag.to, sizeof(tag.to), c->ur);
    }
    replay_setTag(&tag);
#else
    (void)c;
    (void)rxHz;
    (void)copyField;
#endif
}

static void onDemodHeader(const int8_t soft660[DSTAR_HDR_BITS], uint16_t symErr,
                          bool inverted, void *ctx)
{
    (void)symErr;
    (void)inverted;
    (void)ctx;
    dstarLink_header(&receiver.link, soft660, getTick());
}

static void onDemodVoiceFrame(const uint8_t frame12[DSTAR_DV_FRAME_BYTES],
                              bool isSync, uint16_t symErr, bool inverted,
                              void *ctx)
{
    (void)symErr;
    (void)inverted;
    (void)ctx;
    dstarLink_voiceFrame(&receiver.link, frame12, isSync, getTick());
}

static void onDemodEot(void *ctx)
{
    (void)ctx;
    dstarLink_eot(&receiver.link, getTick());
}

static const struct dstarDemodCallbacks demodCallbacks = {
    onDemodHeader,
    onDemodVoiceFrame,
    onDemodEot,
};

static void onVoice(const uint8_t ambe9[DSTAR_DV_VOICE_BYTES], void *ctx)
{
    (void)ctx;
    if (callMuted || ambe9 == NULL)
        return;
    dstarSpeech_frame(ambe9);
}

static void onCallStart(const struct dstarCallInfo *call, void *ctx)
{
    (void)ctx;
    callMuted = false;
    dstarStatus_callStart(call, getTick());
    updateReplayTag(call);
#ifdef CONFIG_TETRA_LOG
    logCallEvent(call, true);
#endif
}

static void onCallUpdate(const struct dstarCallInfo *call, void *ctx)
{
    (void)ctx;
    if (callMuted)
        return;
    dstarStatus_callUpdate(call, getTick());
    updateReplayTag(call);
#ifdef CONFIG_TETRA_LOG
    logCallEvent(call, false);
#endif
}

static void onCallEnd(const struct dstarCallInfo *call, void *ctx)
{
    (void)ctx;
    bool wasMuted = callMuted;
    callMuted = false;
    if (!wasMuted) {
        long long now = getTick();
        if (call != NULL)
            dstarStatus_callUpdate(call, now);
        dstarStatus_callEnd(now, false);
    }
#ifdef CONFIG_TETRA_LOG
    loggedMy[0] = '\0';
    loggedUr[0] = '\0';
    loggedText[0] = '\0';
    DLOG("dstar call end");
#endif
}

static const struct dstarLinkCallbacks linkCallbacks = {
    onVoice,
    onCallStart,
    onCallUpdate,
    onCallEnd,
};

#ifdef CONFIG_DSTAR_TX
/*
 * D-STAR DV 4800 baud GMSK (BT = 0.5) transmission:
 * on PTT or VOX, sends 64-bit preamble + 15-bit frame sync + 660-bit radio
 * header, followed by 96-bit DV voice frames (AMBE 3600x2400 from DmrTxVoice
 * or silence + Data Sync every 21st frame + slow-data embedded header / text),
 * then the 120-bit End-of-TX terminator once speech + roger beep have drained.
 */
#define TX_FINISH_MAX_MS 3000
#define TX_BIT_FIFO_SIZE 1024u
#define TX_BIT_FIFO_MASK (TX_BIT_FIFO_SIZE - 1u)
/* D-STAR GMSK deviation +-1200 Hz, scaled from M17's +-2400 Hz (OpMode_DMR.cpp) */
#define M17_RRC_GAIN   23000.0f
#define DSTAR_OVER_M17 (1200.0f / 2400.0f)

#ifdef CONFIG_DMR_TX
extern int16_t dmrTxBuffer[2 * DMR_MOD_PERIOD_SAMPLES];
static_assert(DSTAR_MOD_FRAME_SAMPLES <= DMR_MOD_PERIOD_SAMPLES,
              "D-STAR voice frames fit in DMR's transmit buffer");
#define txBuffer dmrTxBuffer
#else
static int16_t dstarTxBuffer[2 * DSTAR_MOD_FRAME_SAMPLES] DSTAR_LARGE
    __attribute__((aligned(4)));
#define txBuffer dstarTxBuffer
#endif

static struct dstarMod txMod;
static struct dstarTxCall txCall;
static uint8_t txHdrBytes[DSTAR_HDR_BYTES];
static uint8_t txBitFifo[TX_BIT_FIFO_SIZE];
static unsigned txBitHead;
static unsigned txBitCount;
static uint32_t txVoice;  /* Voice frames built in this call */
static uint32_t txSilent; /* Voice frames sent with silence */
static uint32_t txBitsSent; /* Bits synced to audio output */
static bool txHeaderSent; /* Full radio header transmitted */
static bool txOneShotActive; /* One-shot UR override used for this TX */
static bool txUrCommand;  /* UR ended in a col-8 command (U/I/E/L) */
static bool txFinishing;  /* Key released: draining speech + roger beep */
static bool txEnding;     /* Ready to enqueue EOT */
static bool txEotQueued;  /* EOT and tail flush already queued */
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

static void txFifoReset(void)
{
    txBitHead  = 0u;
    txBitCount = 0u;
}

static void txFifoPush(const uint8_t *bits, size_t n)
{
    for (size_t i = 0u; i < n && txBitCount < TX_BIT_FIFO_SIZE; i++) {
        txBitFifo[(txBitHead + txBitCount) & TX_BIT_FIFO_MASK] =
            (uint8_t)(bits[i] & 1u);
        txBitCount++;
    }
}

static size_t txFifoPop(uint8_t *out, size_t n)
{
    size_t got = (n < txBitCount) ? n : txBitCount;
    for (size_t i = 0u; i < got; i++) {
        out[i] = txBitFifo[txBitHead];
        txBitHead = (txBitHead + 1u) & TX_BIT_FIFO_MASK;
    }
    txBitCount -= (unsigned)got;
    return got;
}

static bool txKeyed(const rtxStatus_t *rtx)
{
    (void)rtx;
    bool ptt = platform_getPttStatus();
    bool vox = false;
#if defined(CONFIG_VOX) && defined(CONFIG_DMR_TX)
    vox = dmrTxVox(rtx, dstarDemod_locked(&receiver.demod));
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
    for (size_t i = 0u; i < M17::rrc_taps_48k.size(); i += DSTAR_MOD_SPS)
        dc += M17::rrc_taps_48k[i];
    float dev = 3.0f * M17_RRC_GAIN * dc * DSTAR_OVER_M17;
#ifdef CONFIG_TX_BASEBAND_INVERT
    /* The modulator inverts on C62, as for M17, DMR, NXDN, P25, and YSF */
    dev = -dev;
#endif
    dstarMod_init(&txMod, dev);

    memset(&txCall, 0, sizeof(txCall));
    txCall.flag2 = 0u;
    txCall.flag3 = 0u;

    /* Split callsign on '/' into MY (8) and MY2 (4), else MY2 = "" */
    const char *slash = strchr(state.settings.callsign, '/');
    if (slash != NULL) {
        char myBuf[10];
        size_t n = (size_t)(slash - state.settings.callsign);
        if (n >= sizeof(myBuf))
            n = sizeof(myBuf) - 1u;
        memcpy(myBuf, state.settings.callsign, n);
        myBuf[n] = '\0';
        dstarTx_callsign8(myBuf, "N0CALL  ", txCall.my);
        dstarTx_ext4(slash + 1, txCall.my2);
    } else {
        dstarTx_callsign8(state.settings.callsign, "N0CALL  ", txCall.my);
        dstarTx_ext4("", txCall.my2);
    }

    /* One-shot UR override takes precedence over settings.dstarTxUr */
    char urOneShot[9];
    txOneShotActive = dstarStatus_getOneShotUr(urOneShot);
    const char *urSrc = txOneShotActive ? urOneShot : state.settings.dstarTxUr;
    char urNorm[9];
    if (urSrc != NULL) {
        const char *p = urSrc;
        while (*p == ' ')
            p++;
        size_t ulen = 0u;
        while (p[ulen] != '\0' && ulen < 8u)
            ulen++;
        while (ulen > 0u && p[ulen - 1u] == ' ')
            ulen--;
        if (ulen == 1u) {
            char cmd = p[0];
            if (cmd >= 'a' && cmd <= 'z')
                cmd = (char)(cmd - 'a' + 'A');
            if (cmd == 'U' || cmd == 'I' || cmd == 'E') {
                memset(urNorm, ' ', 8u);
                urNorm[7] = cmd;
                urNorm[8] = '\0';
                urSrc = urNorm;
            }
        }
    }
    dstarTx_callsign8(urSrc, "CQCQCQ  ", txCall.ur);
    txUrCommand = (txCall.ur[7] == 'U' || txCall.ur[7] == 'I'
                   || txCall.ur[7] == 'E' || txCall.ur[7] == 'L');

    /* RPT1 (or from the channel name), RPT2 (or RPT1 + G). The RPT
     * settings are the VFO's routing: a memory channel uses its name. */
    const bool vfo = ui_vfoMode();
    dstarTx_resolveRpt(vfo ? state.settings.dstarTxRpt1 : "",
                       vfo ? state.settings.dstarTxRpt2 : "",
                       vfo ? "" : state.channel.name, txCall.rpt1, txCall.rpt2);

    /* JARL D-STAR §4.2.2.1: Flag 1 bit 6 (0x40) = Repeater Communication */
    bool isRpt = dstarTx_isRpt(txCall.rpt1);
    txCall.flag1 = isRpt ? 0x40u : 0x00u;

    const char *txt = state.settings.M17_meta_text;
    dstarTx_text20((txt[0] != '\0') ? txt : "Ultra 62 C62", txCall.text);
    dstarTx_buildHeaderBytes(txHdrBytes, &txCall);

    txFifoReset();
    static uint8_t hdrBits[DSTAR_TX_HEADER_BITS];
    size_t nHdr = dstarTx_headerBits(hdrBits, &txCall);
    txFifoPush(hdrBits, nHdr);

    txVoice      = 0u;
    txSilent     = 0u;
    txBitsSent   = 0u;
    txHeaderSent = false;
    txFinishing  = false;
    txEnding     = false;
    txEotQueued  = false;
    txStart      = getTick();
    txFreq       = rtx->txFrequency;
    txActive     = true;

#ifdef __ZEPHYR__
    if (!txPrioRaised) {
        txPrio = k_thread_priority_get(k_current_get());
        k_thread_priority_set(k_current_get(), txPrio - 1);
        txPrioRaised = true;
    }
#endif

    memset(txBuffer, 0, sizeof(txBuffer));
    /* Release shared PSRAM speech stack/DTCM before starting TX encoder */
    dstarSpeech_stop();
    bool voice = dmrTxVoice_startDstar();
    (void)voice;

    radio_enableTx();
    txPath = audioPath_request(SOURCE_MCU, SINK_RTX, PRIO_TX);
    if (txPath < 0)
        return false;
    txStream = audioStream_start(txPath, txBuffer,
                                 2 * DSTAR_MOD_FRAME_SAMPLES, DSTAR_MOD_RATE,
                                 STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (txStream < 0)
        return false;
    txIdle = outputStream_getIdleBuffer(txStream);
    if (txIdle == NULL)
        return false;

    DLOG("dstar tx on %s: %.8s/%.4s -> %.8s, %s", mhz(rtx->txFrequency),
         txCall.my, txCall.my2, txCall.ur, voice ? "speech" : "silence");
    return true;
}

static void txEnd(void)
{
    if (txStream >= 0)
        audioStream_stop(txStream);
    if (txPath >= 0)
        audioPath_release(txPath);
    txStream = -1;
    txPath   = -1;
    txIdle   = NULL;
    radio_disableRtx();
    dmrTxVoice_stop();
#ifdef __ZEPHYR__
    if (txPrioRaised) {
        k_thread_priority_set(k_current_get(), txPrio);
        txPrioRaised = false;
    }
#endif
    txActive = false;

    if (txHeaderSent) {
        if (txOneShotActive) {
            dstarStatus_clearOneShotUr();
        } else if (txUrCommand) {
            pthread_mutex_lock(&state_mutex);
            memcpy(state.settings.dstarTxUr, "CQCQCQ", 7u);
            pthread_mutex_unlock(&state_mutex);
        }
    }
    txOneShotActive = false;
    txUrCommand     = false;
    txHeaderSent    = false;

    uint32_t frames = 0u, underruns = 0u, encodeUs = 0u;
    dmrTxVoice_stats(&frames, &underruns, &encodeUs);
    (void)frames;
    (void)underruns;
    (void)encodeUs;
    (void)txStart;
    (void)txSilent;
    DLOG("dstar tx off: %lu frames, %lu ms; speech %lu frames, %lu silent, "
         "encode up to %lu us",
         (unsigned long)txVoice, (unsigned long)(getTick() - txStart),
         (unsigned long)frames, (unsigned long)txSilent,
         (unsigned long)encodeUs);
}

static bool txNext(const rtxStatus_t *rtx)
{
    if (txIdle == NULL)
        return false;

    /* Key released (or VOX quiet): flush remaining speech and roger beep */
    if (!txFinishing && !txKeyed(rtx)) {
#ifdef CONFIG_ROGER_BEEP
        static uint16_t tones[ROGER_BEEP_MAX_FRAMES];
        size_t n = rogerBeep_frames(state.settings.rogerBeep, tones,
                                    ROGER_BEEP_MAX_FRAMES);
        dmrTxVoice_finish(tones, n);
#else
        dmrTxVoice_finish(NULL, 0);
#endif
        txFinishing   = true;
        txFinishStart = getTick();
    }

    while (txBitCount < DSTAR_TX_VOICE_BITS && !txEotQueued) {
        if (!txEnding) {
            uint8_t ambe9[DSTAR_DV_VOICE_BYTES];
            if (!dmrTxVoice_framesDstar(ambe9)) {
                dstarTx_silence(ambe9);
                txSilent++;
            }
            uint8_t vBits[DSTAR_TX_VOICE_BITS];
            dstarTx_voiceFrameBits(vBits, ambe9, txHdrBytes, &txCall, txVoice);
            txFifoPush(vBits, DSTAR_TX_VOICE_BITS);
            txVoice++;

            if (txFinishing
                && (dmrTxVoice_drained()
                    || (getTick() - txFinishStart > TX_FINISH_MAX_MS))) {
                txEnding = true;
            }
        } else {
            uint8_t eotBits[DSTAR_TX_EOT_BITS];
            size_t nEot = dstarTx_eotBits(eotBits);
            txFifoPush(eotBits, nEot);
            /* Flush 8 zero bits so the 41-tap GMSK FIR drains the full EOT */
            static const uint8_t tailFlush[8] = { 0 };
            txFifoPush(tailFlush, sizeof(tailFlush));
            txEotQueued = true;
        }
    }

    if (txBitCount == 0u)
        return false;

    uint8_t chunk[DSTAR_TX_VOICE_BITS];
    memset(chunk, 0, sizeof(chunk));
    (void)txFifoPop(chunk, DSTAR_TX_VOICE_BITS);

    dstarMod_bits(&txMod, chunk, DSTAR_TX_VOICE_BITS, txIdle);
    if (!outputStream_sync(txStream, true))
        return false;
    txBitsSent += DSTAR_TX_VOICE_BITS;
    if (txBitsSent >= DSTAR_TX_HEADER_BITS)
        txHeaderSent = true;
    txIdle = outputStream_getIdleBuffer(txStream);
    return true;
}
#endif /* CONFIG_DSTAR_TX */

OpMode_DSTAR::OpMode_DSTAR()
    : enabled(false)
    , startRx(false)
    , dataErrors(0)
    , settle(SETTLE_SAMPLES)
    , freq(0)
    , basebandPath(-1)
    , basebandId(-1)
{
}

OpMode_DSTAR::~OpMode_DSTAR()
{
    disable();
}

void OpMode_DSTAR::reset()
{
    settle = SETTLE_SAMPLES;
    dstarSpeech_drop();
    dstarDemod_reset(&receiver.demod);
    dstarLink_reset(&receiver.link);
    dstarStatus_reset(freq);

    callMuted = false;
    wasLocked = false;

#ifdef CONFIG_TETRA_LOG
    loggedMy[0]   = '\0';
    loggedUr[0]   = '\0';
    loggedText[0] = '\0';
    if (freq != 0u)
        DLOG("dstar start on %s", mhz(freq));
    lastSignalLog = getTick();
#endif
}

static uint16_t lastChannelSeq;

void OpMode_DSTAR::enable()
{
    /* PSRAM is NOLOAD (not zeroed at boot): clear explicitly on enable */
    memset(&receiver, 0, sizeof(receiver));
    dstarDemod_init(&receiver.demod, &demodCallbacks, NULL);
    dstarLink_init(&receiver.link, &linkCallbacks, NULL);

    freq = 0u;
    lastChannelSeq = 0u;
    reset();
    enabled = true;
    startRx = true;
#ifdef CONFIG_DSTAR_TX
    startTx  = false;
    txFailed = false;
#endif
    dstarSpeech_start();

#ifdef __ZEPHYR__
    if (!rxPrioRaised) {
        rxPrio = k_thread_priority_get(k_current_get());
        k_thread_priority_set(k_current_get(), (rxPrio > DSTAR_RX_PRIORITY) ?
                                                   DSTAR_RX_PRIORITY :
                                                   rxPrio);
        rxPrioRaised = true;
    }
#endif
}

void OpMode_DSTAR::disable()
{
    if (!enabled)
        return;
    enabled = false;
    startRx = false;
#ifdef CONFIG_DSTAR_TX
    startTx  = false;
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
    dstarSpeech_stop();
    stopSampling();
    radio_disableRtx();
    dstarDemod_reset(&receiver.demod);
    dstarLink_reset(&receiver.link);
    dstarStatus_reset(0u);
}

bool OpMode_DSTAR::startSampling()
{
    basebandPath = audioPath_request(SOURCE_RTX, SINK_MCU, PRIO_RX);
    if (basebandPath < 0)
        return false;
    basebandId = audioStream_start(basebandPath, baseband, 2 * HALF_SAMPLES,
                                   DSTAR_SAMPLE_RATE,
                                   STREAM_INPUT | BUF_CIRC_DOUBLE);
    if (basebandId < 0) {
        stopSampling();
        return false;
    }
    return true;
}

void OpMode_DSTAR::stopSampling()
{
    if (basebandId >= 0)
        audioStream_terminate(basebandId);
    if (basebandPath >= 0)
        audioPath_release(basebandPath);
    basebandId   = -1;
    basebandPath = -1;
}

void OpMode_DSTAR::pollControls(long long now)
{
    if (dstarStatus_takeSkip()) {
        if (dstarStatus_active())
            callMuted = true;
        dstarSpeech_drop();
        dstarStatus_callEnd(now, true);
        (void)dstarStatus_takeSkip();
    }
}

void OpMode_DSTAR::update(rtxStatus_t *const rtx, const bool newCfg)
{
#ifndef CONFIG_DSTAR_TX
    (void)newCfg;
#endif
    switch (rtx->opStatus) {
        case OFF:
            radio_disableRtx();
#ifdef CONFIG_DSTAR_TX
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
#ifdef CONFIG_DSTAR_TX
            if (txWanted(rtx)) {
                stopSampling();
                dstarSpeech_drop();
                dstarDemod_reset(&receiver.demod);
                dstarLink_reset(&receiver.link);
                dstarStatus_reset(freq);
                wasLocked = false;
                rtx->opStatus = TX;
                startTx = true;
                return;
            }
#endif
            break;

#ifdef CONFIG_DSTAR_TX
        case TX:
            if (rtx->txDisable || (!startTx && newCfg && rtx->txFrequency != txFreq)) {
                startTx  = false;
                txFailed = true;
                if (txActive) {
                    txEnd();
                    dstarSpeech_start();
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
                    DLOG("dstar tx: no output stream");
                    txFailed = true;
                    txEnd();
                    dstarSpeech_start();
                    platform_ledOff(RED);
                    rtx->opStatus = OFF;
                    startRx = true;
                    settle = SETTLE_SAMPLES;
                    return;
                }
            }
            if (!txNext(rtx)) {
                if (!txEotQueued)
                    txFailed = true;
                txEnd();
                dstarSpeech_start();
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
            dstarDemod_reset(&receiver.demod);
            dstarLink_reset(&receiver.link);
            DLOG("dstar samples lost: resync");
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
    dstarDemod_feed(&receiver.demod, block.data, block.len);
#if defined(__ZEPHYR__) && defined(CONFIG_TETRA_LOG)
    busyCycles += k_cycle_get_32() - startCyc;
    busySamples += (uint32_t)block.len;
#endif

    now = getTick();
    dstarLink_tick(&receiver.link, now);

    bool locked     = dstarDemod_locked(&receiver.demod);
    uint16_t symErr = dstarDemod_symbolError(&receiver.demod);
    bool inv        = dstarDemod_inverted(&receiver.demod);
    uint32_t good   = dstarLink_goodFrames(&receiver.link);
    uint32_t bad    = dstarLink_badFrames(&receiver.link);

    if (locked != wasLocked) {
        wasLocked = locked;
        DLOG(locked ? "dstar locked" : "dstar lock lost");
    }

    dstarStatus_signal(locked, symErr, inv, good, bad);

#ifdef CONFIG_TETRA_LOG
    if (now - lastSignalLog >= LOG_SIGNAL_MS) {
        lastSignalLog = now;
        unsigned load = 0u;
#ifdef __ZEPHYR__
        if (busySamples != 0u) {
            uint64_t sampleCycles = (uint64_t)busySamples
                                  * sys_clock_hw_cycles_per_sec()
                                  / DSTAR_SAMPLE_RATE;
            load = (unsigned)((uint64_t)busyCycles * 100u / sampleCycles);
        }
        busyCycles  = 0u;
        busySamples = 0u;
#endif
        DLOG("dstar signal %d dBm, %s, err %u%%, frames %lu ok %lu bad%s, "
             "cpu %u%%",
             radio_getRssi(), locked ? "locked" : "no lock", (unsigned)symErr,
             (unsigned long)good, (unsigned long)bad, inv ? ", inv" : "",
             load);
#ifdef CONFIG_DSTAR_VOICE
        uint32_t frames, errors, played, busy, decodeUs;
        dstarSpeech_stats(&frames, &errors, &played, &busy, &decodeUs);
        if (frames != 0u) {
            DLOG("dstar speech: %lu frames, %lu errs, %lu played, %lu busy, "
                 "max %lu us",
                 (unsigned long)frames, (unsigned long)errors,
                 (unsigned long)played, (unsigned long)busy,
                 (unsigned long)decodeUs);
        }
#endif
    }
#endif /* CONFIG_TETRA_LOG */
}

#endif /* CONFIG_DSTAR */
