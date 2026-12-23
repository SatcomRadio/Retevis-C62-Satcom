/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "rtx/OpMode_P25.hpp"

#ifdef CONFIG_P25

#include <stdio.h>
#include <string.h>
#ifdef __ZEPHYR__
#include <zephyr/kernel.h>
#endif
#include "hwconfig.h"
#include "core/replay.h"
#include "core/state.h"
#include "rtx/rtx.h"
#ifdef CONFIG_CHLIST
#include "core/chlist.h"
#endif
#include "interfaces/audio.h"
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "interfaces/radio.h"
#include "protocols/P25/P25Link.h"
#include "protocols/P25/P25Speech.h"
#include "protocols/P25/P25Status.h"
#ifdef CONFIG_P25_TRUNK
#include "protocols/P25/P25Trunk.h"
#endif
#ifdef CONFIG_P25_TX
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "protocols/M17/DSP.hpp"
#include "protocols/P25/P25Tx.h"
#ifdef CONFIG_DMR_TX
#include "protocols/DMR/DmrMod.h"
#include "rtx/OpMode_DMR.hpp"
#endif
#if defined(CONFIG_DMR_TX) || defined(CONFIG_P25_TX_VOICE)
#include "protocols/DMR/DmrTxVoice.h"
#endif
#ifdef CONFIG_ROGER_BEEP
#include "core/roger_beep.h"
#endif
#endif
#ifdef CONFIG_TETRA_LOG
#include "protocols/TETRA/TetraLog.h"
#endif

/* 30 ms per half buffer at 48 kHz */
#define HALF_SAMPLES 1440

/* Samples dropped after mode start (100 ms) and fast retune (~35 ms) */
#define SETTLE_SAMPLES        (P25_DEMOD_IN_RATE / 10)
#define RETUNE_SETTLE_SAMPLES 1680

/* Signal summary in the log this often, ms */
#define LOG_SIGNAL_MS 10000

#ifdef CONFIG_TETRA_LOG
#define PLOG(...) tetraLog_printf(getTick(), __VA_ARGS__)
#else
#define PLOG(...) \
    do {          \
    } while (0)
#endif

/* Share DMR's 48 kHz baseband DMA buffer when DMR RX is built */
#ifdef CONFIG_DMR_RX
extern int16_t dmrBaseband[2 * HALF_SAMPLES];
#define baseband dmrBaseband
#else
static int16_t p25Baseband[2 * HALF_SAMPLES];
#define baseband p25Baseband
#endif

#ifdef CONFIG_P25_SECTION
#define P25_LARGE __attribute__((section(CONFIG_P25_SECTION)))
#else
#define P25_LARGE
#endif

static struct p25Link receiver P25_LARGE;
#ifdef CONFIG_P25_TRUNK
static struct p25Trunk trunk P25_LARGE;
static struct p25TrunkAction pendingAction;
#endif

static uint32_t rxHz;
static uint16_t lastNac;
static uint8_t lastP25Flags;
static uint8_t lastSiteIdx;
static rtxStatus_t *rtxCfg;
static struct p25Filter activeFilter;
static uint32_t stopsSeen;
#ifdef CONFIG_P25_TRUNK
static uint32_t tsbkBadSeen;
#endif
static bool callMuted;
static bool emergencyAlerted;
static bool encLogged;
static bool trunkSeen;
static bool cfgPending;

#if defined(__ZEPHYR__) && defined(CONFIG_TETRA_LOG)
static uint32_t busyCycles;
static uint32_t busySamples;
#endif
#ifdef CONFIG_TETRA_LOG
static long long lastSignalLog;
#ifdef CONFIG_P25_TRUNK
static uint32_t loggedWacn;
static uint16_t loggedSysId;
static uint8_t loggedRfss;
static uint8_t loggedSite;
#endif
static uint16_t loggedCallTg;
static uint32_t loggedCallSrc;
static uint8_t loggedCallAlg;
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
#endif

static void toStatusCall(const struct p25CallInfo *in, struct p25Call *out)
{
    memset(out, 0, sizeof(*out));
    out->nac       = in->nac;
    out->tgid      = in->tgid;
    out->dst       = in->dst;
    out->src       = in->src;
    out->algId     = in->algId;
    out->keyId     = in->keyId;
    out->mfid      = in->mfid;
    out->ids       = in->ids;
    out->group     = in->group;
    out->encrypted = in->encrypted || p25_algid_is_enc(in->algId);
    out->emergency = in->emergency;
    out->lateEntry = in->lateEntry;
    out->nacKnown  = in->nacKnown;
}

static void updateReplayTag(const struct p25Call *c)
{
#ifdef CONFIG_REPLAY
    struct replayTag tag;
    memset(&tag, 0, sizeof(tag));
    tag.mode = OPMODE_P25;
    tag.hz = rxHz;
    strncpy(tag.channel, state.channel.name, sizeof(tag.channel) - 1);
    tag.ids = c->ids;
    tag.group = c->group;
    tag.src = c->src;
    tag.dst = c->group ? c->tgid : c->dst;
    replay_setTag(&tag);
#else
    (void)c;
    (void)rxHz;
#endif
}

static bool nacMatchesFilter(uint16_t nac, bool nacKnown)
{
    if (activeFilter.nacFilter == 0u || !nacKnown)
        return true;
    uint16_t want = (uint16_t)(activeFilter.nacFilter - 1u);
    uint16_t got = nac & 0x0FFFu;
    if (want == 0xF7Eu || want == 0xF7Fu || got == 0xF7Eu || got == 0xF7Fu)
        return true;
    return got == want;
}

#ifdef CONFIG_TETRA_LOG
static void logCallEvent(const struct p25Call *c, bool isHdu)
{
    if (!isHdu && c->tgid == loggedCallTg && c->src == loggedCallSrc
        && c->algId == loggedCallAlg)
        return;

    loggedCallTg  = c->tgid;
    loggedCallSrc = c->src;
    loggedCallAlg = c->algId;

    const char *tgAlias = NULL;
    const char *ridAlias = NULL;
#ifdef CONFIG_CHLIST
    if (c->group && c->tgid != 0u) {
        uint16_t sysId = 0u;
#ifdef CONFIG_P25_TRUNK
        sysId = trunk.sysId;
#endif
        tgAlias = chlist_p25TgNameSys(c->tgid, sysId, NULL);
    }
    if (c->src != 0u)
        ridAlias = chlist_p25RidName(c->src);
#endif

    char ids[64] = "";
    if (c->ids) {
        if (c->group) {
            snprintf(ids, sizeof(ids), " TG %u%s%s from %lu%s%s", c->tgid,
                     tgAlias ? " (" : "", tgAlias ? tgAlias : "",
                     (unsigned long)c->src, ridAlias ? " " : "",
                     ridAlias ? ridAlias : "");
        } else {
            snprintf(ids, sizeof(ids), " UU %lu from %lu",
                     (unsigned long)c->dst, (unsigned long)c->src);
        }
    }

    PLOG("p25 NAC %03X %s%s%s%s%s", c->nac & 0x0FFFu,
         isHdu ? "HDU" : "call", ids,
         c->encrypted ? " ENC " : "",
         c->encrypted ? p25Status_algName(c->algId) : "",
         c->emergency ? " EMG" : "");
}

#ifdef CONFIG_P25_TRUNK
static void logSiteIfChanged(void)
{
    if (trunk.sysId == 0u)
        return;
    if (trunk.wacn == loggedWacn && trunk.sysId == loggedSysId
        && trunk.rfssId == loggedRfss && trunk.siteId == loggedSite)
        return;

    loggedWacn  = trunk.wacn;
    loggedSysId = trunk.sysId;
    loggedRfss  = trunk.rfssId;
    loggedSite  = trunk.siteId;
    PLOG("p25 site WACN %05lX SYS %03X RFSS %u SITE %u on %s",
         (unsigned long)trunk.wacn, trunk.sysId, trunk.rfssId, trunk.siteId,
         mhz(trunk.ccHz));
}
#endif
#endif /* CONFIG_TETRA_LOG */

#ifdef CONFIG_P25_TRUNK
#ifdef CONFIG_CHLIST
static bool p25AllowCb(uint16_t tgid, uint8_t *prio, void *ctx)
{
    (void)ctx;
    return chlist_p25TgAllowedSys(tgid, trunk.sysId, prio);
}
#endif

static bool p25BlockCb(uint16_t tgid, void *ctx)
{
    (void)ctx;
    if (p25Status_isLockedOut(tgid))
        return true;
#ifdef CONFIG_CHLIST
    return chlist_p25TgBlockedSys(tgid, trunk.sysId);
#else
    return false;
#endif
}

static void syncTrunkControls(void)
{
    p25TrunkAllowFn allowFn = NULL;
#ifdef CONFIG_CHLIST
    if (!activeFilter.monitorAll && chlist_p25TgHasAllow())
        allowFn = p25AllowCb;
#endif
    p25Trunk_setFilter(&trunk, allowFn, p25BlockCb, NULL);
    p25Trunk_setOptions(&trunk, activeFilter.follow, activeFilter.showEnc);
    static const uint32_t hangTbl[4] = { 1500u, 0u, 3000u, 5000u };
    uint32_t hangMs = hangTbl[state.settings.p25HangIdx & 3u];
    p25Trunk_setTuning(&trunk, hangMs, state.settings.p25EmergAny != 0u,
                       state.settings.p25FollowUu == 0u);
    p25Trunk_setHoldTg(&trunk, p25Status_heldTg());
}
#endif

static void onEvent(const struct p25Event *ev, void *ctx)
{
    (void)ctx;
    long long now = getTick();

    switch (ev->type) {
        case P25_EV_LOCK:
            PLOG("p25 locked");
            break;

        case P25_EV_LOST:
            p25Status_onTdu(now);
            callMuted = false;
            emergencyAlerted = false;
            encLogged = false;
#ifdef CONFIG_TETRA_LOG
            loggedCallTg = 0u;
            loggedCallSrc = 0u;
            loggedCallAlg = 0u;
#endif
            PLOG("p25 lock lost");
            break;

        case P25_EV_TSBK: {
            trunkSeen = true;
            if (!nacMatchesFilter(ev->nac, true))
                break;
#ifdef CONFIG_P25_TRUNK
            struct p25TrunkAction a = p25Trunk_onTsbk(&trunk, ev->tsbk, now);
#ifdef CONFIG_TETRA_LOG
            logSiteIfChanged();
#endif
            if (a.retune && !pendingAction.retune)
                pendingAction = a;
#endif
            break;
        }

        case P25_EV_MBT: {
            trunkSeen = true;
            if (!nacMatchesFilter(ev->nac, true))
                break;
#ifdef CONFIG_P25_TRUNK
            struct p25TrunkAction a = p25Trunk_onMbt(&trunk, ev->mbtHdr,
                                                     ev->mbtData,
                                                     ev->mbtBlocks, now);
#ifdef CONFIG_TETRA_LOG
            logSiteIfChanged();
#endif
            if (a.retune && !pendingAction.retune)
                pendingAction = a;
#endif
            break;
        }

        case P25_EV_HDU:
        case P25_EV_LC:
        case P25_EV_ES: {
            struct p25Call c;
            toStatusCall(&ev->call, &c);

            bool isNew = (ev->type == P25_EV_HDU);
            bool isTdulp = (ev->duid == P25_DUID_TDULC);
            if (isNew) {
                callMuted = false;
                emergencyAlerted = false;
                encLogged = false;
            }

#ifdef CONFIG_P25_TRUNK
            if (!isTdulp && p25Trunk_isVoice(&trunk)) {
                /* P25-06: immediate CC return if VC carries a different TG */
                if ((ev->type == P25_EV_HDU || ev->type == P25_EV_LC)
                    && c.ids && c.group && c.tgid != 0u
                    && trunk.activeGrant.valid && trunk.activeGrant.isGroup
                    && !p25Trunk_tgMatchesGrant(&trunk, c.tgid, now)) {
                    p25Speech_drop();
                    callMuted = true;
                    struct p25TrunkAction a =
                        p25Trunk_onVoiceMismatch(&trunk, now);
                    if (a.retune && !pendingAction.retune)
                        pendingAction = a;
                    break;
                }
                p25Trunk_onVoice(&trunk, now);
                if (trunk.activeGrant.valid) {
                    if (!c.ids) {
                        c.ids   = true;
                        c.group = trunk.activeGrant.isGroup;
                        c.tgid  = trunk.activeGrant.tgid;
                        c.dst   = trunk.activeGrant.isGroup
                                      ? trunk.activeGrant.tgid
                                      : trunk.activeGrant.dst;
                        c.src   = trunk.activeGrant.src;
                    }
                    c.emergency = c.emergency || trunk.activeGrant.emergency;
                    c.encrypted = c.encrypted || trunk.activeGrant.encrypted;
                }
            }
#endif

            bool isEnc = c.encrypted || p25_algid_is_enc(c.algId);
            if (isEnc) {
                p25Speech_drop();
                if (!encLogged) {
                    PLOG("p25 encrypted (%s): speech muted",
                         p25Status_algName(c.algId));
                    encLogged = true;
                }
#ifdef CONFIG_P25_TRUNK
                if (!isTdulp && p25Trunk_isVoice(&trunk)
                    && !activeFilter.showEnc) {
                    struct p25TrunkAction a = p25Trunk_onVoiceEnc(&trunk, now);
                    if (a.retune && !pendingAction.retune)
                        pendingAction = a;
                }
#endif
            }

            if (p25Status_onCall(&c, isNew, now)) {
                callMuted = false;
                updateReplayTag(&c);
#ifdef CONFIG_TETRA_LOG
                logCallEvent(&c, isNew);
#endif
                if (c.emergency && !emergencyAlerted && !isEnc) {
                    p25Speech_alert();
                    emergencyAlerted = true;
                }
            } else {
                callMuted = true;
            }
            break;
        }

        case P25_EV_TDU: {
            p25Status_onTdu(now);
            callMuted = false;
            emergencyAlerted = false;
            encLogged = false;
#ifdef CONFIG_TETRA_LOG
            loggedCallTg = 0u;
            loggedCallSrc = 0u;
            loggedCallAlg = 0u;
#endif
            PLOG("p25 TDU");
#ifdef CONFIG_P25_TRUNK
            if (p25Trunk_isVoice(&trunk)) {
                struct p25TrunkAction a = p25Trunk_onTdu(&trunk, now);
                if (a.retune && !pendingAction.retune)
                    pendingAction = a;
            }
#endif
            break;
        }
    }
}

static void onImbe(const struct p25SoftBit imbeFr[8][23], void *ctx)
{
    (void)ctx;

#ifdef CONFIG_P25_TRUNK
    if (pendingAction.retune)
        return;
    if (p25Trunk_isVoice(&trunk))
        p25Trunk_onVoice(&trunk, getTick());
#endif

    if (!receiver.call.encKnown)
        return;

    if (callMuted)
        return;

    struct p25Call c;
    toStatusCall(&receiver.call, &c);

#ifdef CONFIG_P25_TRUNK
    if (p25Trunk_isVoice(&trunk) && trunk.activeGrant.valid) {
        if (trunk.activeGrant.encrypted)
            c.encrypted = true;
    }
#endif

    if (c.encrypted || p25_algid_is_enc(c.algId))
        return;
    if (!p25Status_wanted(&c))
        return;

    p25Speech_frame(imbeFr);
}

#ifdef CONFIG_P25_TX
/*
 * Conventional P25 Phase 1 C4FM transmit (CONFIG_P25_TX): on PTT or VOX,
 * sends HDU -> LDU1 -> LDU2 -> ... -> TDU seamlessly in 240-dibit (50 ms)
 * chunks using Settings > P25 TX NAC / TG / Radio ID and IMBE speech
 * (DmrTxVoice.h, falling back to IMBE silence when unavailable or behind).
 * Blocked when rtx->txDisable or actively on a trunked control/voice channel.
 */
#define TX_FINISH_MAX_MS 3000
#define M17_RRC_GAIN     23000.0f
#define P25_OVER_M17     (1800.0f / 2400.0f)
#define TX_FIFO_SIZE     1280u
#define TX_TAIL_DIBITS   16u

#ifdef CONFIG_DMR_TX
extern int16_t dmrTxBuffer[2 * DMR_MOD_PERIOD_SAMPLES];
static_assert(P25_MOD_CHUNK_SAMPLES <= DMR_MOD_PERIOD_SAMPLES,
              "P25 chunks in DMR's transmit buffer");
#define txBuffer dmrTxBuffer
#else
static int16_t p25TxBuffer[2 * P25_MOD_CHUNK_SAMPLES] P25_LARGE
    __attribute__((aligned(4)));
#define txBuffer p25TxBuffer
#endif

enum p25TxPhase {
    TX_PHASE_HDU = 0,
    TX_PHASE_LDU1,
    TX_PHASE_LDU2,
    TX_PHASE_TDU,
    TX_PHASE_FLUSH
};

static struct p25Mod txMod;
static struct p25TxCall txCall;
static uint32_t txFreq;
static uint8_t txFifo[TX_FIFO_SIZE] P25_LARGE;
static uint8_t txFrameBuf[P25_TX_MAX_DIBITS] P25_LARGE;
static uint8_t txImbe[9][18] P25_LARGE;
static uint8_t txChunk[P25_MOD_CHUNK_DIBITS];
static unsigned txFifoHead;
static unsigned txFifoCount;
static enum p25TxPhase txPhase;
static long long txStart;
#ifdef CONFIG_TETRA_LOG
static unsigned txLdus;
static unsigned txSilent;
static unsigned txChunks;
#endif
static bool startTx;
static bool txActive;
static bool txFinishing;
#if defined(CONFIG_ROGER_BEEP) && defined(CONFIG_DMR_TX)
static bool txByPtt;
#endif
static long long txFinishStart;
static pathId txPath = -1;
static streamId txStream = -1;
static stream_sample_t *txIdle;
#ifdef __ZEPHYR__
static int txPrio;
static bool txPrioRaised;
#endif

static void txFifoReset(void)
{
    txFifoHead = 0u;
    txFifoCount = 0u;
}

static void txFifoPush(const uint8_t *dibits, size_t n)
{
    for (size_t i = 0u; i < n; i++) {
        if (txFifoCount >= TX_FIFO_SIZE)
            break;
        unsigned tail = txFifoHead + txFifoCount;
        if (tail >= TX_FIFO_SIZE)
            tail -= TX_FIFO_SIZE;
        txFifo[tail] = dibits[i];
        txFifoCount++;
    }
}

static size_t txFifoPop(uint8_t *out, size_t n)
{
    size_t got = (n < txFifoCount) ? n : txFifoCount;
    for (size_t i = 0u; i < got; i++) {
        out[i] = txFifo[txFifoHead];
        if (++txFifoHead >= TX_FIFO_SIZE)
            txFifoHead = 0u;
    }
    txFifoCount -= (unsigned)got;
    return got;
}

static bool txKeyed(const rtxStatus_t *rtx)
{
    bool ptt = platform_getPttStatus();
    bool vox = false;
#if defined(CONFIG_VOX) && defined(CONFIG_DMR_TX)
    bool rxBusy = receiver.locked;
#ifdef CONFIG_P25_TRUNK
    rxBusy = rxBusy || p25Trunk_isVoice(&trunk) || trunk.trunked
             || (trunk.state != P25_TRUNK_CONV);
#endif
    vox = dmrTxVox(rtx, rxBusy);
#endif
#if defined(CONFIG_ROGER_BEEP) && defined(CONFIG_DMR_TX)
    if ((rtx->opStatus != TX) && (ptt || vox))
        txByPtt = ptt;
#else
    (void)rtx;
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

    bool trunkBusy = trunkSeen || (receiver.tsbkGood > 0u);
    if (state.channel.mode == OPMODE_P25
        && (state.channel.p25.flags & CHLIST_P25_CH_SITE) != 0u)
        trunkBusy = true;
#ifdef CONFIG_P25_TRUNK
    trunkBusy = trunkBusy || p25Trunk_isVoice(&trunk) || trunk.trunked
                || (trunk.state != P25_TRUNK_CONV);
#endif
#ifdef CONFIG_CHLIST
    trunkBusy = trunkBusy
                || (chlist_p25SiteCcsForFreq(rtx->txFrequency, NULL, 0u) > 0u)
                || (chlist_p25SiteCcsForFreq(rtx->rxFrequency, NULL, 0u) > 0u);
#endif
    if (trunkBusy) {
        txFailed = true;
        rtx_setTxRefuse(TX_REFUSE_TRUNKED);
#ifdef CONFIG_DMR_TX
        dmrTxBonk();
#endif
        return false;
    }
    if (rtx->txDisable != 0u) {
        txFailed = true;
        rtx_setTxRefuse(TX_REFUSE_RX_ONLY);
#ifdef CONFIG_DMR_TX
        dmrTxBonk();
#endif
        return false;
    }
#ifndef C62_BENCH_TX_DEFAULTS
    if (state.settings.p25TxId == 0u && state.settings.dmrTxId == 0u) {
        txFailed = true;
        rtx_setTxRefuse(TX_REFUSE_NO_ID);
#ifdef CONFIG_DMR_TX
        dmrTxBonk();
#endif
        return false;
    }
#endif
    return true;
}

static void txFillImbe(void)
{
#if defined(CONFIG_DMR_TX) || defined(CONFIG_P25_TX_VOICE)
    if (!dmrTxVoice_framesImbe(txImbe)) {
        p25Tx_silence(txImbe);
#ifdef CONFIG_TETRA_LOG
        txSilent++;
#endif
    }
#else
    p25Tx_silence(txImbe);
#ifdef CONFIG_TETRA_LOG
    txSilent++;
#endif
#endif
}

static bool txVoiceDrained(void)
{
#if defined(CONFIG_DMR_TX) || defined(CONFIG_P25_TX_VOICE)
    return dmrTxVoice_drained();
#else
    return true;
#endif
}

static bool txBegin(const rtxStatus_t *rtx)
{
    txFreq = rtx->txFrequency;
    float dc = 0.0f;
    for (size_t i = 0; i < M17::rrc_taps_48k.size(); i += P25_MOD_SPS)
        dc += M17::rrc_taps_48k[i];
    float outer = 3.0f * M17_RRC_GAIN * dc * P25_OVER_M17;
#ifdef CONFIG_TX_BASEBAND_INVERT
    /* The modulator inverts, as for M17, DMR, and NXDN */
    outer = -outer;
#endif
    p25Mod_init(&txMod, outer);

    txCall.nac = p25Tx_effectiveNac(&state.channel);
    txCall.tg  = p25Tx_chTalkgroup(&state.channel);
    txCall.src = p25Tx_radioId(state.settings.p25TxId, state.settings.dmrTxId);

    txPhase = TX_PHASE_HDU;
    txStart = getTick();
#ifdef CONFIG_TETRA_LOG
    txLdus = 0u;
    txSilent = 0u;
    txChunks = 0u;
#endif
    txFinishing = false;
    txActive = true;
    txFifoReset();

#ifdef __ZEPHYR__
    /* Elevate above IMBE encoder thread so 50 ms TX chunks never underrun */
    if (!txPrioRaised) {
        txPrio = k_thread_priority_get(k_current_get());
        k_thread_priority_set(k_current_get(), txPrio - 1);
        txPrioRaised = true;
    }
#endif

    memset(txBuffer, 0, 2u * P25_MOD_CHUNK_SAMPLES * sizeof(int16_t));
    /* Release shared PSRAM speech stack/DTCM before starting TX encoder */
    p25Speech_stop();
    bool voice = false;
#if defined(CONFIG_DMR_TX) || defined(CONFIG_P25_TX_VOICE)
    voice = dmrTxVoice_startImbe();
#endif
    (void)voice;

    radio_enableTx();
    txPath = audioPath_request(SOURCE_MCU, SINK_RTX, PRIO_TX);
    if (txPath < 0)
        return false;
    txStream = audioStream_start(txPath, txBuffer, 2 * P25_MOD_CHUNK_SAMPLES,
                                 P25_MOD_RATE, STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (txStream < 0)
        return false;
    txIdle = outputStream_getIdleBuffer(txStream);
    if (txIdle == NULL)
        return false;
    PLOG("p25 tx on %s: NAC %03X TG %u from %lu, %s",
         mhz(rtx->txFrequency), txCall.nac & 0x0FFFu, txCall.tg,
         (unsigned long)txCall.src, voice ? "speech" : "silence");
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
    radio_disableRtx();
#if defined(CONFIG_DMR_TX) || defined(CONFIG_P25_TX_VOICE)
    dmrTxVoice_stop();
#endif
#ifdef __ZEPHYR__
    if (txPrioRaised) {
        k_thread_priority_set(k_current_get(), txPrio);
        txPrioRaised = false;
    }
#endif
    txActive = false;
#ifdef CONFIG_TETRA_LOG
    uint32_t frames = 0u, underruns = 0u, encodeUs = 0u;
#if defined(CONFIG_DMR_TX) || defined(CONFIG_P25_TX_VOICE)
    dmrTxVoice_stats(&frames, &underruns, &encodeUs);
#endif
    (void)underruns;
    PLOG("p25 tx off: %u LDUs, %u chunks, %lu ms; speech %lu frames, "
         "%u LDUs silent, encode up to %lu us",
         txLdus, txChunks, (unsigned long)(getTick() - txStart),
         (unsigned long)frames, txSilent, (unsigned long)encodeUs);
#endif
}

static bool txNext(const rtxStatus_t *rtx)
{
    if (!txFinishing && !txKeyed(rtx)) {
#if defined(CONFIG_DMR_TX) || defined(CONFIG_P25_TX_VOICE)
#ifdef CONFIG_ROGER_BEEP
        static uint16_t tones[ROGER_BEEP_MAX_FRAMES];
        size_t n = rogerBeep_frames(state.settings.rogerBeep, tones,
                                    ROGER_BEEP_MAX_FRAMES);
        dmrTxVoice_finish(tones, n);
#else
        dmrTxVoice_finish(NULL, 0);
#endif
#endif
        txFinishing = true;
        txFinishStart = getTick();
    }

    while (txFifoCount < P25_MOD_CHUNK_DIBITS && txPhase != TX_PHASE_FLUSH) {
        if (txPhase == TX_PHASE_HDU) {
            size_t n = p25Tx_hdu(txFrameBuf, &txCall);
            txFifoPush(txFrameBuf, n);
            txPhase = TX_PHASE_LDU1;
        } else if (txPhase == TX_PHASE_LDU1) {
            txFillImbe();
            size_t n = p25Tx_ldu1(txFrameBuf, &txCall, txImbe);
            txFifoPush(txFrameBuf, n);
#ifdef CONFIG_TETRA_LOG
            txLdus++;
#endif
            txPhase = TX_PHASE_LDU2;
        } else if (txPhase == TX_PHASE_LDU2) {
            txFillImbe();
            size_t n = p25Tx_ldu2(txFrameBuf, &txCall, txImbe);
            txFifoPush(txFrameBuf, n);
#ifdef CONFIG_TETRA_LOG
            txLdus++;
#endif
            if (txFinishing
                && (txVoiceDrained()
                    || (getTick() - txFinishStart > TX_FINISH_MAX_MS))) {
                txPhase = TX_PHASE_TDU;
            } else {
                txPhase = TX_PHASE_LDU1;
            }
        } else if (txPhase == TX_PHASE_TDU) {
            static const uint8_t tailZeros[TX_TAIL_DIBITS] = { 0 };
            size_t n = p25Tx_tdu(txFrameBuf, &txCall);
            txFifoPush(txFrameBuf, n);
            txFifoPush(tailZeros, sizeof(tailZeros));
            txPhase = TX_PHASE_FLUSH;
        }
    }

    if (txFifoCount == 0u)
        return false;

    size_t got = txFifoPop(txChunk, P25_MOD_CHUNK_DIBITS);
    if (got < P25_MOD_CHUNK_DIBITS)
        memset(&txChunk[got], 0, P25_MOD_CHUNK_DIBITS - got);

    if (txIdle == NULL) {
        txFailed = true;
        return false;
    }
    p25Mod_symbols(&txMod, txChunk, P25_MOD_CHUNK_DIBITS, txIdle);
    if (!outputStream_sync(txStream, true)) {
        txFailed = true;
        return false;
    }
    txIdle = outputStream_getIdleBuffer(txStream);
#ifdef CONFIG_TETRA_LOG
    txChunks++;
#endif
    return true;
}
#endif /* CONFIG_P25_TX */

OpMode_P25::OpMode_P25()
    : startRx(false)
    , dataErrors(0)
    , settle(SETTLE_SAMPLES)
    , freq(0)
    , homeFreq(0)
    , basebandPath(-1)
    , basebandId(-1)
{
}

OpMode_P25::~OpMode_P25()
{
    disable();
}

void OpMode_P25::reset()
{
    settle = SETTLE_SAMPLES;
    p25Speech_drop();
    p25Link_reset(&receiver);
    p25Status_reset(freq);

    p25Status_setMonitorAll(state.settings.p25MonitorAll != 0u);
    p25Status_getFilter(&activeFilter);
    stopsSeen = p25Status_stops();
#ifdef CONFIG_P25_TRUNK
    tsbkBadSeen = 0u;
#endif
    callMuted = false;
    emergencyAlerted = false;
    encLogged = false;
    trunkSeen = false;
    if (state.channel.mode == OPMODE_P25) {
        lastNac = state.channel.p25.rxNac;
        lastP25Flags = state.channel.p25.flags;
        lastSiteIdx = state.channel.p25.siteIdx;
    } else {
        lastNac = 0u;
        lastP25Flags = 0u;
        lastSiteIdx = 0xFFu;
    }

#ifdef CONFIG_P25_TRUNK
    memset(&pendingAction, 0, sizeof(pendingAction));
    p25Trunk_init(&trunk, freq);

    /* Supply hardware RX bands from platform_getHwInfo() (MHz -> Hz) */
    const hwInfo_t *hw = platform_getHwInfo();
    if (hw != NULL) {
        struct p25Band bands[P25_TRUNK_MAX_BANDS];
        uint8_t nBands = 0u;
        if (hw->vhf_band && hw->vhf_minFreq < hw->vhf_maxFreq) {
            bands[nBands].minHz = (uint32_t)hw->vhf_minFreq * 1000000u;
            bands[nBands].maxHz = (uint32_t)hw->vhf_maxFreq * 1000000u;
            nBands++;
        }
        if (hw->uhf_band && hw->uhf_minFreq < hw->uhf_maxFreq) {
            bands[nBands].minHz = (uint32_t)hw->uhf_minFreq * 1000000u;
            bands[nBands].maxHz = (uint32_t)hw->uhf_maxFreq * 1000000u;
            nBands++;
        }
        if (nBands > 0u)
            p25Trunk_setBands(&trunk, bands, nBands);
    }

#ifdef CONFIG_CHLIST
    if (freq != 0u) {
        uint32_t siteCcs[P25_TRUNK_MAX_CCS];
        size_t nSite = chlist_p25SiteCcsForFreq(freq, siteCcs,
                                                P25_TRUNK_MAX_CCS);
        if (nSite > 0u)
            p25Trunk_setSiteCcs(&trunk, siteCcs, (uint8_t)nSite);
    }
#endif

    syncTrunkControls();
    p25Status_setTrunk(&trunk, getTick());
#endif

#ifdef CONFIG_TETRA_LOG
#ifdef CONFIG_P25_TRUNK
    loggedWacn    = 0u;
    loggedSysId   = 0u;
    loggedRfss    = 0u;
    loggedSite    = 0u;
#endif
    loggedCallTg  = 0u;
    loggedCallSrc = 0u;
    loggedCallAlg = 0u;
    if (freq != 0u)
        PLOG("p25 start on %s", mhz(freq));
    lastSignalLog = getTick();
#endif
}

void OpMode_P25::enable()
{
    /* PSRAM is NOLOAD (not zeroed at boot): clear explicitly on enable */
    memset(&receiver, 0, sizeof(receiver));
#ifdef CONFIG_P25_TRUNK
    memset(&trunk, 0, sizeof(trunk));
    memset(&pendingAction, 0, sizeof(pendingAction));
#endif
    p25Link_init(&receiver, onEvent, onImbe, NULL);

    freq = 0u;
    homeFreq = 0u;
    lastNac = 0u;
    lastP25Flags = 0u;
    lastSiteIdx = 0xFFu;
    cfgPending = false;
    reset();
    startRx = true;
#ifdef CONFIG_P25_TX
    startTx = false;
    txActive = false;
    txFailed = false;
#endif
    p25Speech_start();

#ifdef __ZEPHYR__
    if (!rxPrioRaised) {
        rxPrio = k_thread_priority_get(k_current_get());
        k_thread_priority_set(k_current_get(), (rxPrio > P25_RX_PRIORITY) ?
                                                   P25_RX_PRIORITY :
                                                   rxPrio);
        rxPrioRaised = true;
    }
#endif
}

void OpMode_P25::disable()
{
    startRx = false;
#ifdef CONFIG_P25_TX
    startTx = false;
    txFailed = false;
    if (txActive) {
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
    p25Speech_stop();
    stopSampling();
    radio_disableRtx();
    platform_ledOff(GREEN);
    p25Link_reset(&receiver);
    p25Status_reset(0u);
}

bool OpMode_P25::startSampling()
{
    if (basebandId >= 0 || basebandPath >= 0)
        stopSampling();
    basebandPath = audioPath_request(SOURCE_RTX, SINK_MCU, PRIO_RX);
    if (basebandPath < 0)
        return false;
    basebandId = audioStream_start(basebandPath, baseband, 2 * HALF_SAMPLES,
                                   P25_DEMOD_IN_RATE,
                                   STREAM_INPUT | BUF_CIRC_DOUBLE);
    if (basebandId < 0) {
        stopSampling();
        return false;
    }
    return true;
}

void OpMode_P25::stopSampling()
{
    if (basebandId >= 0)
        audioStream_terminate(basebandId);
    if (basebandPath >= 0)
        audioPath_release(basebandPath);
    basebandId = -1;
    basebandPath = -1;
}

void OpMode_P25::retune(uint32_t hz)
{
    if (hz == 0u || rtxCfg == NULL)
        return;

    p25Speech_drop();
    p25Link_reset(&receiver);
#ifdef CONFIG_P25_TRUNK
    tsbkBadSeen = 0u;
#endif

    rtxCfg->rxFrequency = hz;
    radio_updateConfiguration();
    freq = hz;
    rxHz = hz;
    settle = RETUNE_SETTLE_SAMPLES;
    callMuted = false;
    emergencyAlerted = false;
    encLogged = false;
    trunkSeen = false;
}

void OpMode_P25::applyTrunkRetune(uint32_t hz, bool toVc, bool toCc,
                                  const char *reason, long long now)
{
    (void)reason;
#ifdef CONFIG_P25_TRUNK
    uint16_t ccNac = receiver.nac;
    bool ccNacKnown = receiver.nacKnown;

    retune(hz);

    if (toVc && trunk.activeGrant.valid) {
        struct p25Call c;
        memset(&c, 0, sizeof(c));
        c.nac       = ccNac;
        c.nacKnown  = ccNacKnown;
        c.tgid      = trunk.activeGrant.tgid;
        c.dst       = trunk.activeGrant.isGroup ? trunk.activeGrant.tgid
                                                : trunk.activeGrant.dst;
        c.src       = trunk.activeGrant.src;
        c.group     = trunk.activeGrant.isGroup;
        c.ids       = true;
        c.emergency = trunk.activeGrant.emergency;
        c.encrypted = trunk.activeGrant.encrypted;
        c.algId     = 0x80u;
        if (p25Status_onCall(&c, true, now))
            updateReplayTag(&c);

        PLOG("p25 grant %s %u from %lu -> %s (%s)",
             trunk.activeGrant.isGroup ? "TG" : "UU",
             trunk.activeGrant.isGroup ? trunk.activeGrant.tgid
                                       : (unsigned)trunk.activeGrant.dst,
             (unsigned long)trunk.activeGrant.src, mhz(hz),
             reason ? reason : "");
    } else if (toCc) {
        p25Status_onTdu(now);
        p25Trunk_ccReturned(&trunk, now);
        PLOG("p25 return CC %s (%s)", mhz(hz), reason ? reason : "");
    } else {
        PLOG("p25 hunt CC %s (%s)", mhz(hz), reason ? reason : "");
    }

    p25Status_setTrunk(&trunk, now);
#else
    (void)hz;
    (void)toVc;
    (void)toCc;
    (void)now;
#endif
}

bool OpMode_P25::pollControls(long long now)
{
    p25Status_setMonitorAll(state.settings.p25MonitorAll != 0u);
    p25Status_getFilter(&activeFilter);
#ifdef CONFIG_P25_TRUNK
    syncTrunkControls();
#endif

    uint32_t stops = p25Status_stops();
    if (stops != stopsSeen) {
        stopsSeen = stops;
        callMuted = true;
        p25Speech_drop();
#ifdef CONFIG_P25_TRUNK
        struct p25TrunkAction a = p25Trunk_onManualSkip(&trunk, now);
        if (a.retune) {
            applyTrunkRetune(a.targetHz, a.toVc, a.toCc, a.reason, now);
            return true;
        }
#else
        (void)now;
#endif
    }
    return false;
}

void OpMode_P25::update(rtxStatus_t *const rtx, const bool newCfg)
{
    if (newCfg)
        cfgPending = true;

    switch (rtx->opStatus) {
        case OFF:
            radio_disableRtx();
#ifdef CONFIG_P25_TX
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
#ifdef CONFIG_P25_TX
            if (txWanted(rtx)) {
                stopSampling();
                p25Speech_drop();
                p25Link_reset(&receiver);
                p25Status_onTdu(getTick());
#ifdef CONFIG_P25_TRUNK
                tsbkBadSeen = 0u;
#endif
                platform_ledOff(GREEN);
                settle = RETUNE_SETTLE_SAMPLES;
                rtx->opStatus = TX;
                startTx = true;
                return;
            }
#endif
            break;

#ifdef CONFIG_P25_TX
        case TX:
            if (rtx->txDisable
                || (!startTx && newCfg && rtx->txFrequency != txFreq)) {
                startTx = false;
                txFailed = true;
                if (txActive) {
                    txEnd();
                    p25Speech_start();
                    platform_ledOff(RED);
                }
                rtx->opStatus = OFF;
                startRx = true;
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
                    PLOG("p25 tx: no output stream");
                    txFailed = true;
                    txEnd();
                    p25Speech_start();
                    platform_ledOff(RED);
                    rtx->opStatus = OFF;
                    startRx = true;
                    return;
                }
            }
            if (!txNext(rtx)) {
                txEnd();
                p25Speech_start();
                platform_ledOff(RED);
                rtx->opStatus = OFF;
                startRx = true;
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

    rtxCfg = rtx;
    bool applyCfg = cfgPending;
    cfgPending = false;
    bool chChanged = (rtx->rxFrequency != homeFreq)
                  || (state.channel.mode == OPMODE_P25
                      && (state.channel.p25.rxNac != lastNac
                          || state.channel.p25.flags != lastP25Flags
                          || state.channel.p25.siteIdx != lastSiteIdx));
    if ((applyCfg || homeFreq == 0u) && chChanged) {
        homeFreq = rtx->rxFrequency;
        freq = homeFreq;
        reset();
#ifdef CONFIG_P25_TRUNK
        uint32_t tgt = p25Trunk_targetHz(&trunk);
        if (tgt != 0u && tgt != freq) {
            rtx->rxFrequency = tgt;
            radio_updateConfiguration();
            freq = tgt;
        }
#endif
    } else if (applyCfg && freq != 0u && rtx->rxFrequency != freq) {
        rtx->rxFrequency = freq;
        radio_updateConfiguration();
    }
    rxHz = freq;

    if (audioPath_getStatus(basebandPath) != PATH_OPEN) {
        sleepFor(0, 10);
        return;
    }

    dataBlock_t block = inputStream_getData(basebandId);
    if (block.data == NULL) {
        if (dataErrors++ == 0u) {
            p25Link_reset(&receiver);
            p25Status_onTdu(getTick());
#ifdef CONFIG_P25_TRUNK
            tsbkBadSeen = 0u;
#endif
            PLOG("p25 samples lost: resync");
        } else {
            sleepFor(0, 10);
        }
        return;
    }
    dataErrors = 0u;

    long long now = getTick();
    if (pollControls(now))
        return;

    if (settle > 0u) {
        settle -= (block.len < settle) ? block.len : settle;
        return;
    }

#if defined(__ZEPHYR__) && defined(CONFIG_TETRA_LOG)
    uint32_t startCyc = k_cycle_get_32();
#endif
    p25Link_feed(&receiver, block.data, block.len);
#if defined(__ZEPHYR__) && defined(CONFIG_TETRA_LOG)
    busyCycles += k_cycle_get_32() - startCyc;
    busySamples += (uint32_t)block.len;
#endif

    now = getTick();

#ifdef CONFIG_P25_TRUNK
    if (receiver.tsbkBad > tsbkBadSeen) {
        uint32_t delta = receiver.tsbkBad - tsbkBadSeen;
        tsbkBadSeen = receiver.tsbkBad;
        for (uint32_t i = 0u; i < delta; i++)
            p25Trunk_onTsbkBad(&trunk, now);
    }

    if (pendingAction.retune) {
        struct p25TrunkAction a = pendingAction;
        memset(&pendingAction, 0, sizeof(pendingAction));
        applyTrunkRetune(a.targetHz, a.toVc, a.toCc, a.reason, now);
    } else {
        struct p25TrunkAction a = p25Trunk_tick(&trunk, now);
        if (a.retune)
            applyTrunkRetune(a.targetHz, a.toVc, a.toCc, a.reason, now);
        else
            p25Status_setTrunk(&trunk, now);
    }
#endif

    p25Status_setLinkStats(receiver.locked, receiver.nacKnown, receiver.nac,
                           (float)receiver.symbolError * 0.01f,
                           receiver.inverted, receiver.goodFrames,
                           receiver.badFrames);

#ifdef CONFIG_TETRA_LOG
    if (now - lastSignalLog >= LOG_SIGNAL_MS) {
        lastSignalLog = now;
        unsigned load = 0u;
#ifdef __ZEPHYR__
        if (busySamples != 0u) {
            uint64_t sampleCycles = (uint64_t)busySamples
                                  * sys_clock_hw_cycles_per_sec()
                                  / P25_DEMOD_IN_RATE;
            load = (unsigned)((uint64_t)busyCycles * 100u / sampleCycles);
        }
        busyCycles = 0u;
        busySamples = 0u;
#endif
        PLOG("p25 signal %d dBm, %s, err %u%%, frames %lu ok %lu bad%s, "
             "cpu %u%%",
             radio_getRssi(), receiver.locked ? "locked" : "no lock",
             (unsigned)receiver.symbolError,
             (unsigned long)receiver.goodFrames,
             (unsigned long)receiver.badFrames,
             receiver.inverted ? ", inv" : "", load);
#ifdef CONFIG_P25_TRUNK
        if (trunk.trunked) {
            PLOG("p25 trunk st=%u CC %s (%u%%) SYS %03X S%u.%u",
                 (unsigned)trunk.state, mhz(trunk.ccHz),
                 (unsigned)p25Trunk_ccQuality(&trunk, now),
                 trunk.sysId, trunk.rfssId, trunk.siteId);
        }
#endif
#ifdef CONFIG_P25_VOICE
        uint32_t frames, errors, played, busy, decodeUs;
        p25Speech_stats(&frames, &errors, &played, &busy, &decodeUs);
        if (frames != 0u) {
            PLOG("p25 speech: %lu frames, %lu errs, %lu played, %lu busy, "
                 "max %lu us",
                 (unsigned long)frames, (unsigned long)errors,
                 (unsigned long)played, (unsigned long)busy,
                 (unsigned long)decodeUs);
        }
#endif
    }
#endif /* CONFIG_TETRA_LOG */

    if (p25Status_callShown(now))
        platform_ledOn(GREEN);
    else
        platform_ledOff(GREEN);
}

#endif /* CONFIG_P25 */
