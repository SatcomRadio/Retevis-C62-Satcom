/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include "hwconfig.h"
#include "core/aprs.h"
#include "interfaces/delays.h"

#ifdef CONFIG_APRS

#define APRS_TOCALL        "APZ062"
#define APRS_OUT_RETRY_MAX 4
#define APRS_MSG_RETRIES   3
#define APRS_MSG_RETRY_MS  30000U
#define APRS_ACK_DEDUP_MS  10000U

/* The heard list, raw frames and TX queue: in PSRAM on the C62 (not zeroed
 * at boot: only the entries counted below are read) */
#ifdef CONFIG_APRS_SECTION
#define APRS_MEMORY __attribute__((section(CONFIG_APRS_SECTION)))
#else
#define APRS_MEMORY
#endif

/* aprs_design.md: the default (Australia) first */
const aprs_preset_t aprs_presets[] = {
    { "Australia", 145175000 },   { "N. America", 144390000 },
    { "Europe", 144800000 },      { "New Zealand", 144575000 },
    { "China", 144640000 },       { "Japan", 144660000 },
    { "Brazil", 145570000 },      { "Argentina", 144930000 },
    { "Philippines", 144740000 }, { "ISS", 145825000 },
    { "UHF R1", 432500000 },
};
const uint8_t aprs_nPresets = sizeof(aprs_presets) / sizeof(aprs_presets[0]);

struct frame {
    uint16_t len;
    uint8_t data[AX25_MAX_FRAME];
};

/*
 * ponytail: one lock for everything; frames arrive a few a second at most
 */
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static uint32_t freqCache;
static bool requested;
static bool txActive;
static uint32_t generation;
static uint32_t session;

static aprs_station_t heard[APRS_HEARD_MAX] APRS_MEMORY;
static uint8_t nHeard;
static uint32_t rxTotal;

static struct frame raw[APRS_RAW_MAX] APRS_MEMORY;
static uint32_t rawSeq; /* Of the newest frame, 0 for none yet */

static struct frame txq[APRS_TXQ_MAX] APRS_MEMORY;
static uint8_t txHead, txCount;
static uint32_t txTotal;
static uint32_t txDropped;

/* Cached own callsign / SSID / path (set by UI; never locks state_mutex) */
static char myCall[10];
static char myBaseCall[7];
static uint8_t myEffSsid;
static uint8_t myPathIdx;

/* Last digipeater that echoed our own transmitted frame */
static char lastDigi[11];
static uint32_t digiSeq;

/* Message inbox/outbox ring and 3-retry outgoing queue in PSRAM */
static aprs_msg_t msgRing[APRS_MSG_MAX] APRS_MEMORY;
static uint32_t msgAckTick[APRS_MSG_MAX] APRS_MEMORY;
static uint8_t msgCount;
static uint32_t msgGen;
static uint16_t outMsgSeq;

struct outRetry {
    bool active;
    char to[10];
    char msgId[6];
    uint8_t retriesLeft;
    uint32_t nextRetryMs;
    uint16_t frameLen;
    uint8_t frame[AX25_MAX_FRAME];
};

static struct outRetry outRetries[APRS_OUT_RETRY_MAX] APRS_MEMORY;
static bool retriesInited;

/* Built by the rtx thread, outside the lock (always memset before use) */
static aprs_station_t work APRS_MEMORY;

static char toUpperAscii(char c)
{
    return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
}

static bool strEqCI(const char *a, const char *b)
{
    if (a == NULL || b == NULL)
        return false;
    while (*a != '\0' && *b != '\0') {
        if (toUpperAscii(*a++) != toUpperAscii(*b++))
            return false;
    }
    return *a == *b;
}

static bool strHasPrefixCI(const char *s, const char *prefix)
{
    if (s == NULL || prefix == NULL)
        return false;
    while (*prefix != '\0') {
        if (*s == '\0' || toUpperAscii(*s++) != toUpperAscii(*prefix++))
            return false;
    }
    return true;
}

uint8_t aprs_effectiveSsid(uint8_t setting)
{
    if (setting == 0u)
        return 7u;
    if (setting <= 15u)
        return setting;
    if (setting == 16u)
        return 0u;
    return 7u;
}

/*
 * Parse a callsign with optional "-SSID" (0..15). Rejects empty, >6-char base,
 * non-alnum base, invalid SSID suffix, and placeholder "N0CALL".
 */
static bool parseCallSsid(const char *s, char baseOut[7], bool *hasEmbedded,
                          uint8_t *embeddedSsid)
{
    if (s == NULL || s[0] == ' ' || s[0] == '\0')
        return false;

    size_t len = strlen(s);
    while (len > 0u && s[len - 1u] == ' ')
        len--;
    if (len == 0u)
        return false;

    const char *dash = memchr(s, '-', len);
    size_t baseLen = (dash != NULL) ? (size_t)(dash - s) : len;
    if (baseLen == 0u || baseLen > 6u)
        return false;

    char base[7];
    for (size_t i = 0u; i < baseLen; i++) {
        char c = toUpperAscii(s[i]);
        bool ok = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (!ok)
            return false;
        base[i] = c;
    }
    base[baseLen] = '\0';

    if (strcmp(base, "N0CALL") == 0)
        return false;

    bool emb = false;
    uint8_t embVal = 0u;
    if (dash != NULL) {
        size_t sLen = len - baseLen - 1u;
        if (sLen < 1u || sLen > 2u)
            return false;
        unsigned val = 0u;
        for (size_t i = 0u; i < sLen; i++) {
            char c = dash[1u + i];
            if (c < '0' || c > '9')
                return false;
            val = val * 10u + (unsigned)(c - '0');
        }
        if (val > 15u)
            return false;
        emb = true;
        embVal = (uint8_t)val;
    }

    if (baseOut != NULL)
        memcpy(baseOut, base, baseLen + 1u);
    if (hasEmbedded != NULL)
        *hasEmbedded = emb;
    if (embeddedSsid != NULL)
        *embeddedSsid = embVal;
    return true;
}

static uint8_t resolveSsid(uint8_t setting, bool hasEmbedded,
                           uint8_t embeddedSsid)
{
    if (setting == 0u && hasEmbedded)
        return embeddedSsid;
    return aprs_effectiveSsid(setting);
}

static void formatCallSsid(char out[10], const char *base, uint8_t ssid)
{
    if (ssid > 0u)
        snprintf(out, 10u, "%s-%u", base, (unsigned)ssid);
    else
        snprintf(out, 10u, "%s", base);
}

void aprs_setMyCall(const char *call, uint8_t ssid)
{
    char base[7];
    bool hasEmb = false;
    uint8_t embSsid = 0u;
    bool ok = parseCallSsid(call, base, &hasEmb, &embSsid);

    pthread_mutex_lock(&mutex);
    if (ok) {
        uint8_t eff = resolveSsid(ssid, hasEmb, embSsid);
        memcpy(myBaseCall, base, sizeof(myBaseCall));
        myEffSsid = eff;
        formatCallSsid(myCall, base, eff);
    } else {
        myCall[0] = '\0';
        myBaseCall[0] = '\0';
        myEffSsid = 0u;
    }
    generation++;
    pthread_mutex_unlock(&mutex);
}

void aprs_setPath(uint8_t pathIdx)
{
    pthread_mutex_lock(&mutex);
    myPathIdx = (pathIdx < APRS_PATH_COUNT) ? pathIdx : 0u;
    generation++;
    pthread_mutex_unlock(&mutex);
}

bool aprs_lastDigi(char out[11], uint32_t *seq)
{
    pthread_mutex_lock(&mutex);
    if (seq != NULL)
        *seq = digiSeq;
    if (out != NULL)
        memcpy(out, lastDigi, sizeof(lastDigi));
    bool has = (digiSeq != 0u && lastDigi[0] != '\0');
    pthread_mutex_unlock(&mutex);
    return has;
}

void aprs_setFrequency(uint32_t freq)
{
    __atomic_store_n(&freqCache, freq, __ATOMIC_RELEASE);
}

uint32_t aprs_frequency(void)
{
    uint32_t hz = __atomic_load_n(&freqCache, __ATOMIC_ACQUIRE);
    return (hz != 0) ? hz : aprs_presets[0].freq;
}

bool aprs_txAllowed(uint32_t hz)
{
    return (hz >= 144000000U && hz <= 148000000U)
        || (hz >= 420000000U && hz <= 450000000U);
}

void aprs_start(void)
{
    pthread_mutex_lock(&mutex);
    rxTotal = 0;
    txHead = 0;
    txCount = 0;
    txDropped = 0;
    lastDigi[0] = '\0';
    digiSeq = 0;
    memset(outRetries, 0, sizeof(outRetries));
    retriesInited = true;
    requested = true;
    session++;
    generation++;
    pthread_mutex_unlock(&mutex);
}

void aprs_stop(void)
{
    pthread_mutex_lock(&mutex);
    requested = false;
    txHead = 0;
    txCount = 0;
    memset(outRetries, 0, sizeof(outRetries));
    retriesInited = true;
    session++;
    generation++;
    pthread_mutex_unlock(&mutex);
}

bool aprs_requested(void)
{
    pthread_mutex_lock(&mutex);
    bool req = requested;
    pthread_mutex_unlock(&mutex);
    return req;
}

uint32_t aprs_session(void)
{
    pthread_mutex_lock(&mutex);
    uint32_t s = session;
    pthread_mutex_unlock(&mutex);
    return s;
}

bool aprs_state(uint32_t *outSession)
{
    pthread_mutex_lock(&mutex);
    bool req = requested;
    if (outSession != NULL)
        *outSession = session;
    pthread_mutex_unlock(&mutex);
    return req;
}

static bool txQueueLocked(const uint8_t *frame, size_t len)
{
    if (frame == NULL || len < 15u || len > AX25_MAX_FRAME)
        return false;
    if (!aprs_txAllowed(aprs_frequency()))
        return false;
    if (!requested || txCount >= APRS_TXQ_MAX)
        return false;

    struct frame *t = &txq[(txHead + txCount) % APRS_TXQ_MAX];
    t->len = (uint16_t)len;
    memcpy(t->data, frame, len);
    txCount++;
    generation++;
    return true;
}

static bool isGenericDigi(const char *digi)
{
    return strHasPrefixCI(digi, "WIDE") || strHasPrefixCI(digi, "RELAY")
        || strHasPrefixCI(digi, "TRACE");
}

static void handleIncomingMsgLocked(const char *sender,
                                    const aprs_info_t *info, uint32_t nowMs)
{
    if (myCall[0] == '\0' || sender[0] == '\0')
        return;
    /* Never auto-ACK or inbox bulletins / NWS alerts */
    if (strHasPrefixCI(info->name, "BLN") || strHasPrefixCI(info->name, "NWS"))
        return;
    if (!strEqCI(info->name, myCall))
        return;

    /* ACK or REJ for one of our outgoing messages */
    if (info->isAck || info->isRej) {
        if (retriesInited && info->msgId[0] != '\0') {
            for (size_t i = 0u; i < APRS_OUT_RETRY_MAX; i++) {
                if (outRetries[i].active
                    && strEqCI(outRetries[i].to, sender)
                    && strcmp(outRetries[i].msgId, info->msgId) == 0) {
                    outRetries[i].active = false;
                }
            }
        }
        if (info->isAck && info->msgId[0] != '\0') {
            for (uint8_t i = 0u; i < msgCount; i++) {
                if (msgRing[i].outgoing
                    && strEqCI(msgRing[i].to, sender)
                    && strcmp(msgRing[i].msgId, info->msgId) == 0) {
                    if (!msgRing[i].acked) {
                        msgRing[i].acked = true;
                        msgGen++;
                    }
                    break;
                }
            }
        }
        return;
    }

    /* Dedup on (sender, msgId) when a message ID is present */
    int dupIdx = -1;
    if (info->msgId[0] != '\0') {
        for (uint8_t i = 0u; i < msgCount; i++) {
            if (!msgRing[i].outgoing && strEqCI(msgRing[i].from, sender)
                && strcmp(msgRing[i].msgId, info->msgId) == 0) {
                dupIdx = (int)i;
                break;
            }
        }
    }

    bool sendAck = false;
    if (dupIdx >= 0) {
        if ((nowMs - msgAckTick[dupIdx]) >= APRS_ACK_DEDUP_MS) {
            msgAckTick[dupIdx] = nowMs;
            sendAck = true;
        }
    } else {
        uint8_t shift = (msgCount < APRS_MSG_MAX) ? msgCount
                                                  : (APRS_MSG_MAX - 1u);
        if (shift > 0u) {
            memmove(&msgRing[1], &msgRing[0], shift * sizeof(msgRing[0]));
            memmove(&msgAckTick[1], &msgAckTick[0],
                    shift * sizeof(msgAckTick[0]));
        }
        if (msgCount < APRS_MSG_MAX)
            msgCount++;

        aprs_msg_t *m = &msgRing[0];
        memset(m, 0, sizeof(*m));
        strncpy(m->from, sender, sizeof(m->from) - 1u);
        strncpy(m->to, myCall, sizeof(m->to) - 1u);
        strncpy(m->text, info->text, sizeof(m->text) - 1u);
        strncpy(m->msgId, info->msgId, sizeof(m->msgId) - 1u);
        m->rxTick = nowMs;
        m->outgoing = false;
        m->acked = (info->msgId[0] != '\0');
        m->unread = true;
        msgAckTick[0] = nowMs;
        msgGen++;
        sendAck = (info->msgId[0] != '\0');
    }

    if (sendAck && requested && myBaseCall[0] != '\0'
        && aprs_txAllowed(aprs_frequency())) {
        char senderUp[10];
        size_t slen = 0u;
        while (slen < 9u && sender[slen] != '\0') {
            senderUp[slen] = toUpperAscii(sender[slen]);
            slen++;
        }
        senderUp[slen] = '\0';

        char ackInfo[24];
        snprintf(ackInfo, sizeof(ackInfo), ":%-9.9s:ack%s", senderUp,
                 info->msgId);

        ax25_addr_t digis[AX25_MAX_DIGIS];
        size_t nDigis = aprs_pathDigis(myPathIdx, digis);
        uint8_t ackFrame[AX25_MAX_FRAME];
        size_t ackLen = ax25_encodeUiPath(APRS_TOCALL, 0u, myBaseCall,
                                          myEffSsid, digis, nDigis, ackInfo,
                                          ackFrame, sizeof(ackFrame));
        if (ackLen > 0u)
            (void)txQueueLocked(ackFrame, ackLen);
    }
}

void aprs_rxFrame(const uint8_t *frame, size_t len)
{
    ax25_frame_t f;
    bool ui = (len <= AX25_MAX_FRAME) && ax25_decode(frame, len, &f);

    if (ui) {
        char innerSrc[10];
        memset(&work, 0, sizeof(work));
        aprs_parseFrameEx(&f, &work.info, innerSrc);
        const char *srcCall = (innerSrc[0] != '\0') ? innerSrc : f.src;
        strncpy(work.call, srcCall, sizeof(work.call) - 1u);
        work.call[sizeof(work.call) - 1u] = '\0';
        ax25_toTnc2(&f, work.tnc2, sizeof(work.tnc2));
        work.lastHeard = (uint32_t)getTick();
        work.count = 1;
    }

    pthread_mutex_lock(&mutex);

    /* Every frame goes to the PC link, UI frame or not (unmodified bytes) */
    if (len <= AX25_MAX_FRAME) {
        rawSeq++;
        struct frame *r = &raw[rawSeq % APRS_RAW_MAX];
        r->len = (uint16_t)len;
        memcpy(r->data, frame, len);
    }
    rxTotal++;

    bool ownDigiEcho = false;
    if (ui && !work.info.viaIgate && myCall[0] != '\0'
        && strEqCI(f.src, myCall)) {
        int lastAny = -1;
        int lastSpecific = -1;
        for (uint8_t i = 0u; i < f.nDigi; i++) {
            size_t dlen = strlen(f.digi[i]);
            if (dlen > 0u && f.digi[i][dlen - 1u] == '*') {
                lastAny = (int)i;
                if (!isGenericDigi(f.digi[i]))
                    lastSpecific = (int)i;
            }
        }
        if (lastAny >= 0) {
            int pick = (lastSpecific >= 0) ? lastSpecific : lastAny;
            size_t dlen = strlen(f.digi[pick]);
            if (dlen > 0u && f.digi[pick][dlen - 1u] == '*')
                dlen--;
            if (dlen >= sizeof(lastDigi))
                dlen = sizeof(lastDigi) - 1u;
            memcpy(lastDigi, f.digi[pick], dlen);
            lastDigi[dlen] = '\0';
            digiSeq++;
            ownDigiEcho = true;
        }
    }

    if (ui && !ownDigiEcho) {
        /* Most recent first: the station moves (or comes in) at the top */
        uint8_t i = 0;
        while (i < nHeard && strcmp(heard[i].call, work.call) != 0)
            i++;
        if (i < nHeard)
            work.count = heard[i].count + 1;
        else if (nHeard < APRS_HEARD_MAX)
            nHeard++;
        else
            i = APRS_HEARD_MAX - 1; /* The oldest is dropped */
        memmove(&heard[1], &heard[0], i * sizeof(heard[0]));
        heard[0] = work;

        if (work.info.type == APRS_MESSAGE)
            handleIncomingMsgLocked(work.call, &work.info, work.lastHeard);
    }

    generation++;
    pthread_mutex_unlock(&mutex);
}

uint8_t aprs_heardCount(void)
{
    pthread_mutex_lock(&mutex);
    uint8_t n = nHeard;
    pthread_mutex_unlock(&mutex);
    return n;
}

bool aprs_heardGet(uint8_t idx, aprs_station_t *out)
{
    pthread_mutex_lock(&mutex);
    bool ok = idx < nHeard;
    if (ok)
        *out = heard[idx];
    pthread_mutex_unlock(&mutex);
    return ok;
}

uint32_t aprs_rxTotal(void)
{
    pthread_mutex_lock(&mutex);
    uint32_t n = rxTotal;
    pthread_mutex_unlock(&mutex);
    return n;
}

uint32_t aprs_generation(void)
{
    pthread_mutex_lock(&mutex);
    uint32_t g = generation;
    pthread_mutex_unlock(&mutex);
    return g;
}

size_t aprs_rawNext(uint32_t *seq, uint8_t *buf, size_t bufSize)
{
    size_t len = 0;

    pthread_mutex_lock(&mutex);
    uint32_t oldest = (rawSeq > APRS_RAW_MAX) ? rawSeq - APRS_RAW_MAX + 1 : 1;
    uint32_t want = *seq + 1;
    /* Fell behind, or a number from before a restart: the oldest kept */
    if (want < oldest || *seq > rawSeq)
        want = oldest;
    if (want <= rawSeq) {
        const struct frame *r = &raw[want % APRS_RAW_MAX];
        len = (r->len < bufSize) ? r->len : bufSize;
        memcpy(buf, r->data, len);
        *seq = want;
    }
    pthread_mutex_unlock(&mutex);

    return len;
}

bool aprs_txQueue(const uint8_t *frame, size_t len)
{
    /* At least the two addresses and the control byte */
    if (frame == NULL || len < 15 || len > AX25_MAX_FRAME)
        return false;
    if (!aprs_txAllowed(aprs_frequency()))
        return false;

    pthread_mutex_lock(&mutex);
    bool ok = requested && txCount < APRS_TXQ_MAX;
    if (ok) {
        struct frame *t = &txq[(txHead + txCount) % APRS_TXQ_MAX];
        t->len = (uint16_t)len;
        memcpy(t->data, frame, len);
        txCount++;
        generation++;
    }
    pthread_mutex_unlock(&mutex);

    return ok;
}

static const char *const beaconMsgs[APRS_BEACON_MSG_COUNT] = {
    "Ultra 62 handheld",
    "QRV VFO MHz",
    "Monitoring APRS",
    "Portable / SOTA",
    "Mobile",
    "Custom comment",
};

static const uint32_t beaconIntervalsMs[APRS_BEACON_INTERVAL_COUNT] = {
    0U,
    600000U,
    1200000U,
    1800000U,
    3600000U,
};

static const char *const beaconIntervalNames[APRS_BEACON_INTERVAL_COUNT] = {
    "Off",
    "10 min",
    "20 min",
    "30 min",
    "60 min",
};

typedef struct {
    const char *name;
    char table;
    char code;
} symbolPreset_t;

static const symbolPreset_t symbolPresets[APRS_SYMBOL_COUNT] = {
    { "Walker", '/', '[' },
    { "Car",    '/', '>' },
    { "House",  '/', '-' },
    { "Truck",  '/', 'k' },
    { "Bike",   '/', 'b' },
    { "Moto",   '/', '<' },
    { "Camp",   '/', ';' },
    { "Digi",   '/', '#' },
};

typedef struct {
    const char *name;
    uint8_t nDigis;
    ax25_addr_t digis[2];
} pathPreset_t;

static const pathPreset_t pathPresets[APRS_PATH_COUNT] = {
    { "WIDE1-1",         1u, { { "WIDE1", 1u }, { NULL, 0u } } },
    { "WIDE1-1,WIDE2-1", 2u, { { "WIDE1", 1u }, { "WIDE2", 1u } } },
    { "WIDE2-1",         1u, { { "WIDE2", 1u }, { NULL, 0u } } },
    { "ARISS",           1u, { { "ARISS", 0u }, { NULL, 0u } } },
    { "Direct",          0u, { { NULL, 0u },    { NULL, 0u } } },
};

const char *aprs_beaconMsgName(uint8_t idx)
{
    if (idx >= APRS_BEACON_MSG_COUNT)
        idx = 0;
    return beaconMsgs[idx];
}

void aprs_formatBeaconMsg(uint8_t idx, uint32_t vfoHz, const char *comment,
                          char *out, size_t outSize)
{
    if (out == NULL || outSize == 0u)
        return;
    if (idx >= APRS_BEACON_MSG_COUNT)
        idx = 0u;

    if (idx == 1u) {
        if (vfoHz != 0u && vfoHz != aprs_frequency()) {
            uint32_t khz = (vfoHz + 500u) / 1000u;
            snprintf(out, outSize, "QRV %lu.%03lu MHz",
                     (unsigned long)(khz / 1000u),
                     (unsigned long)(khz % 1000u));
        } else {
            snprintf(out, outSize, "Monitoring APRS");
        }
        return;
    }

    if (idx == 5u) {
        if (comment != NULL) {
            const char *p = comment;
            while (*p == ' ')
                p++;
            size_t len = strlen(p);
            while (len > 0u && p[len - 1u] == ' ')
                len--;
            if (len > 0u) {
                if (len >= outSize)
                    len = outSize - 1u;
                size_t n = 0u;
                for (size_t i = 0u; i < len; i++) {
                    unsigned char c = (unsigned char)p[i];
                    if (c >= 0x20u && c < 0x7Fu)
                        out[n++] = (char)c;
                }
                out[n] = '\0';
                if (n > 0u)
                    return;
            }
        }
        snprintf(out, outSize, "Ultra 62 handheld");
        return;
    }

    snprintf(out, outSize, "%s", beaconMsgs[idx]);
}

uint32_t aprs_beaconIntervalMs(uint8_t idx)
{
    if (idx >= APRS_BEACON_INTERVAL_COUNT)
        return 0U;
    return beaconIntervalsMs[idx];
}

const char *aprs_beaconIntervalName(uint8_t idx)
{
    if (idx >= APRS_BEACON_INTERVAL_COUNT)
        idx = 0;
    return beaconIntervalNames[idx];
}

const char *aprs_symbolName(uint8_t idx)
{
    if (idx >= APRS_SYMBOL_COUNT)
        idx = 0u;
    return symbolPresets[idx].name;
}

void aprs_symbolChars(uint8_t idx, char *table, char *code)
{
    if (idx >= APRS_SYMBOL_COUNT)
        idx = 0u;
    if (table != NULL)
        *table = symbolPresets[idx].table;
    if (code != NULL)
        *code = symbolPresets[idx].code;
}

const char *aprs_pathName(uint8_t idx)
{
    if (idx >= APRS_PATH_COUNT)
        idx = 0u;
    return pathPresets[idx].name;
}

size_t aprs_pathDigis(uint8_t idx, ax25_addr_t out[AX25_MAX_DIGIS])
{
    if (idx >= APRS_PATH_COUNT)
        idx = 0u;
    size_t n = pathPresets[idx].nDigis;
    if (out != NULL) {
        for (size_t i = 0u; i < n; i++)
            out[i] = pathPresets[idx].digis[i];
    }
    return n;
}

enum aprsTxResult aprs_sendBeaconEx(const char *callsign, uint8_t ssid,
                                    uint8_t msgIdx, int32_t latE4,
                                    int32_t lonE4, uint8_t symbolIdx,
                                    uint8_t pathIdx, uint32_t vfoHz,
                                    const char *comment)
{
    if (!aprs_requested())
        return APRS_TX_OFF;

    char baseCall[7];
    bool hasEmb = false;
    uint8_t embSsid = 0u;
    if (!parseCallSsid(callsign, baseCall, &hasEmb, &embSsid))
        return APRS_TX_BAD;
    if ((latE4 < -900000) || (latE4 > 900000)
        || (lonE4 < -1800000) || (lonE4 > 1800000))
        return APRS_TX_BAD;
    if (!aprs_txAllowed(aprs_frequency()))
        return APRS_TX_BAND;

    uint8_t effSsid = resolveSsid(ssid, hasEmb, embSsid);

    char msg[48];
    aprs_formatBeaconMsg(msgIdx, vfoHz, comment, msg, sizeof(msg));

    char symTable = '/';
    char symCode = '[';
    aprs_symbolChars(symbolIdx, &symTable, &symCode);

    char info[96];
    if (latE4 != 0 || lonE4 != 0) {
        uint32_t absLat = (latE4 < 0) ? (uint32_t)(-latE4) : (uint32_t)latE4;
        uint32_t absLon = (lonE4 < 0) ? (uint32_t)(-lonE4) : (uint32_t)lonE4;
        uint32_t latD = absLat / 10000U;
        uint32_t latHmin = ((absLat % 10000U) * 6U + 5U) / 10U;
        uint32_t lonD = absLon / 10000U;
        uint32_t lonHmin = ((absLon % 10000U) * 6U + 5U) / 10U;
        /* '=' indicates APRS messaging capable (auto-ACK supported) */
        snprintf(info, sizeof(info), "=%02u%02u.%02u%c%c%03u%02u.%02u%c%c%s",
                 (unsigned)latD, (unsigned)(latHmin / 100U),
                 (unsigned)(latHmin % 100U), (latE4 < 0) ? 'S' : 'N', symTable,
                 (unsigned)lonD, (unsigned)(lonHmin / 100U),
                 (unsigned)(lonHmin % 100U), (lonE4 < 0) ? 'W' : 'E', symCode,
                 msg);
    } else {
        snprintf(info, sizeof(info), ">%s", msg);
    }

    ax25_addr_t digis[AX25_MAX_DIGIS];
    size_t nDigis = aprs_pathDigis(pathIdx, digis);

    uint8_t frame[AX25_MAX_FRAME];
    size_t len = ax25_encodeUiPath(APRS_TOCALL, 0u, baseCall, effSsid, digis,
                                   nDigis, info, frame, sizeof(frame));
    if (len == 0u)
        return APRS_TX_BAD;

    if (!aprs_txQueue(frame, len))
        return aprs_requested() ? APRS_TX_FULL : APRS_TX_OFF;

    return APRS_TX_OK;
}

enum aprsTxResult aprs_sendBeacon(const char *callsign, uint8_t ssid,
                                  uint8_t msgIdx, int32_t latE4,
                                  int32_t lonE4)
{
    return aprs_sendBeaconEx(callsign, ssid, msgIdx, latE4, lonE4, 0u, 0u, 0u,
                             NULL);
}

bool aprs_distBrg(int32_t lat1E4, int32_t lon1E4,
                  int32_t lat2E4, int32_t lon2E4,
                  uint32_t *distTenthsKm, char brg[4])
{
    if ((lat1E4 == 0 && lon1E4 == 0) || (lat2E4 == 0 && lon2E4 == 0))
        return false;
    if (lat1E4 < -900000 || lat1E4 > 900000 || lat2E4 < -900000
        || lat2E4 > 900000 || lon1E4 < -1800000 || lon1E4 > 1800000
        || lon2E4 < -1800000 || lon2E4 > 1800000)
        return false;

    const float degToRad = 0.0174532925f;
    const float kmPerDeg = 111.195f;

    float dLat = (float)(lat2E4 - lat1E4) * 1.0e-4f;
    float dLon = (float)(lon2E4 - lon1E4) * 1.0e-4f;
    if (dLon > 180.0f)
        dLon -= 360.0f;
    else if (dLon < -180.0f)
        dLon += 360.0f;

    float midLatRad = (float)(lat1E4 + lat2E4) * 0.5e-4f * degToRad;
    float dx = dLon * cosf(midLatRad) * kmPerDeg;
    float dy = dLat * kmPerDeg;
    float distKm = sqrtf(dx * dx + dy * dy);

    if (distTenthsKm != NULL)
        *distTenthsKm = (uint32_t)(distKm * 10.0f + 0.5f);

    if (brg != NULL) {
        static const char *const compass[8] = {
            "N", "NE", "E", "SE", "S", "SW", "W", "NW",
        };
        if (distKm < 0.05f) {
            brg[0] = '-';
            brg[1] = '\0';
        } else {
            float ang = atan2f(dx, dy) * (180.0f / 3.14159265f);
            if (ang < 0.0f)
                ang += 360.0f;
            unsigned sector = ((unsigned)(ang + 22.5f) / 45u) & 7u;
            strcpy(brg, compass[sector]);
        }
    }

    return true;
}

uint8_t aprs_msgCount(void)
{
    pthread_mutex_lock(&mutex);
    uint8_t n = msgCount;
    pthread_mutex_unlock(&mutex);
    return n;
}

bool aprs_msgGet(uint8_t idx, aprs_msg_t *out)
{
    if (out == NULL)
        return false;
    pthread_mutex_lock(&mutex);
    bool ok = idx < msgCount;
    if (ok)
        *out = msgRing[idx];
    pthread_mutex_unlock(&mutex);
    return ok;
}

uint8_t aprs_msgUnread(void)
{
    uint8_t n = 0u;
    pthread_mutex_lock(&mutex);
    for (uint8_t i = 0u; i < msgCount; i++) {
        if (msgRing[i].unread)
            n++;
    }
    pthread_mutex_unlock(&mutex);
    return n;
}

void aprs_msgMarkRead(void)
{
    pthread_mutex_lock(&mutex);
    bool changed = false;
    for (uint8_t i = 0u; i < msgCount; i++) {
        if (msgRing[i].unread) {
            msgRing[i].unread = false;
            changed = true;
        }
    }
    if (changed) {
        msgGen++;
        generation++;
    }
    pthread_mutex_unlock(&mutex);
}

uint32_t aprs_msgGen(void)
{
    pthread_mutex_lock(&mutex);
    uint32_t g = msgGen;
    pthread_mutex_unlock(&mutex);
    return g;
}

enum aprsTxResult aprs_sendMessage(const char *to, const char *text)
{
    if (!aprs_requested())
        return APRS_TX_OFF;
    if (!aprs_txAllowed(aprs_frequency()))
        return APRS_TX_BAND;
    if (to == NULL || text == NULL)
        return APRS_TX_BAD;

    /* Normalise addressee (1..9 printable non-space chars, uppercase) */
    while (*to == ' ')
        to++;
    char toUp[10];
    size_t toLen = 0u;
    while (to[toLen] != '\0' && toLen < 9u) {
        char c = toUpperAscii(to[toLen]);
        if (c == ' ')
            break;
        if (c < 0x21 || c >= 0x7F)
            return APRS_TX_BAD;
        toUp[toLen++] = c;
    }
    if (toLen == 0u)
        return APRS_TX_BAD;
    toUp[toLen] = '\0';
    if (toLen > 2u && toUp[toLen - 2u] == '-' && toUp[toLen - 1u] == '0')
        toUp[toLen - 2u] = '\0';

    /* Sanitise message text (1..67 chars; APRS forbids '{', '|', '~') */
    char clean[68];
    size_t tLen = 0u;
    for (size_t i = 0u; text[i] != '\0' && tLen < 67u; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c < 0x20u || c >= 0x7Fu || c == '{' || c == '|' || c == '~')
            continue;
        clean[tLen++] = (char)c;
    }
    while (tLen > 0u && clean[tLen - 1u] == ' ')
        tLen--;
    if (tLen == 0u)
        return APRS_TX_BAD;
    clean[tLen] = '\0';

    uint32_t nowMs = (uint32_t)getTick();

    pthread_mutex_lock(&mutex);
    if (!requested) {
        pthread_mutex_unlock(&mutex);
        return APRS_TX_OFF;
    }
    if (myBaseCall[0] == '\0') {
        pthread_mutex_unlock(&mutex);
        return APRS_TX_BAD;
    }

    outMsgSeq = (uint16_t)((outMsgSeq % 999u) + 1u);
    char id[6];
    snprintf(id, sizeof(id), "%u", (unsigned)outMsgSeq);

    char info[96];
    snprintf(info, sizeof(info), ":%-9.9s:%s{%s", toUp, clean, id);

    ax25_addr_t digis[AX25_MAX_DIGIS];
    size_t nDigis = aprs_pathDigis(myPathIdx, digis);
    uint8_t frame[AX25_MAX_FRAME];
    size_t frameLen = ax25_encodeUiPath(APRS_TOCALL, 0u, myBaseCall, myEffSsid,
                                        digis, nDigis, info, frame,
                                        sizeof(frame));
    if (frameLen == 0u) {
        pthread_mutex_unlock(&mutex);
        return APRS_TX_BAD;
    }
    if (!txQueueLocked(frame, frameLen)) {
        pthread_mutex_unlock(&mutex);
        return requested ? APRS_TX_FULL : APRS_TX_OFF;
    }

    /* Record in ring */
    uint8_t shift = (msgCount < APRS_MSG_MAX) ? msgCount : (APRS_MSG_MAX - 1u);
    if (shift > 0u) {
        memmove(&msgRing[1], &msgRing[0], shift * sizeof(msgRing[0]));
        memmove(&msgAckTick[1], &msgAckTick[0], shift * sizeof(msgAckTick[0]));
    }
    if (msgCount < APRS_MSG_MAX)
        msgCount++;
    aprs_msg_t *m = &msgRing[0];
    memset(m, 0, sizeof(*m));
    strncpy(m->from, myCall, sizeof(m->from) - 1u);
    strncpy(m->to, toUp, sizeof(m->to) - 1u);
    strncpy(m->text, clean, sizeof(m->text) - 1u);
    strncpy(m->msgId, id, sizeof(m->msgId) - 1u);
    m->rxTick = nowMs;
    m->outgoing = true;
    m->acked = false;
    m->unread = false;
    msgAckTick[0] = nowMs;
    msgGen++;

    /* Schedule up to APRS_MSG_RETRIES automatic retries */
    if (!retriesInited) {
        memset(outRetries, 0, sizeof(outRetries));
        retriesInited = true;
    }
    size_t slot = 0u;
    for (size_t i = 0u; i < APRS_OUT_RETRY_MAX; i++) {
        if (!outRetries[i].active) {
            slot = i;
            break;
        }
        if ((int32_t)(outRetries[i].nextRetryMs - outRetries[slot].nextRetryMs)
            < 0)
            slot = i;
    }
    struct outRetry *r = &outRetries[slot];
    r->active = true;
    strncpy(r->to, toUp, sizeof(r->to) - 1u);
    r->to[sizeof(r->to) - 1u] = '\0';
    strncpy(r->msgId, id, sizeof(r->msgId) - 1u);
    r->msgId[sizeof(r->msgId) - 1u] = '\0';
    r->retriesLeft = APRS_MSG_RETRIES;
    r->nextRetryMs = nowMs + APRS_MSG_RETRY_MS;
    r->frameLen = (uint16_t)frameLen;
    memcpy(r->frame, frame, frameLen);

    pthread_mutex_unlock(&mutex);
    return APRS_TX_OK;
}

size_t aprs_txNext(uint8_t *buf, size_t bufSize)
{
    size_t len = 0;
    uint32_t nowMs = (uint32_t)getTick();

    pthread_mutex_lock(&mutex);
    if (requested && txCount == 0 && retriesInited) {
        for (size_t i = 0u; i < APRS_OUT_RETRY_MAX; i++) {
            struct outRetry *r = &outRetries[i];
            if (!r->active)
                continue;
            if ((int32_t)(nowMs - r->nextRetryMs) < 0)
                continue;
            if (r->retriesLeft == 0u) {
                r->active = false;
                continue;
            }
            if (txQueueLocked(r->frame, r->frameLen)) {
                r->retriesLeft--;
                if (r->retriesLeft == 0u)
                    r->active = false;
                else
                    r->nextRetryMs = nowMs + APRS_MSG_RETRY_MS;
                break;
            } else if (!aprs_txAllowed(aprs_frequency())) {
                r->active = false;
            }
        }
    }
    if (requested && txCount > 0) {
        const struct frame *t = &txq[txHead];
        if (buf != NULL && t->len <= bufSize) {
            len = t->len;
            memcpy(buf, t->data, len);
        }
        txHead = (txHead + 1) % APRS_TXQ_MAX;
        txCount--;
        generation++;
    }
    pthread_mutex_unlock(&mutex);

    return len;
}

uint32_t aprs_txTotal(void)
{
    pthread_mutex_lock(&mutex);
    uint32_t n = txTotal;
    pthread_mutex_unlock(&mutex);
    return n;
}

void aprs_txDrop(void)
{
    pthread_mutex_lock(&mutex);
    txDropped++;
    generation++;
    pthread_mutex_unlock(&mutex);
}

uint32_t aprs_txDropped(void)
{
    pthread_mutex_lock(&mutex);
    uint32_t n = txDropped;
    pthread_mutex_unlock(&mutex);
    return n;
}

bool aprs_txActive(void)
{
    pthread_mutex_lock(&mutex);
    bool on = txActive;
    pthread_mutex_unlock(&mutex);
    return on;
}

void aprs_setTxActive(bool on)
{
    pthread_mutex_lock(&mutex);
    txActive = on;
    if (on)
        txTotal++; /* Counted when keyed: a frame can still be dropped */
    generation++;
    pthread_mutex_unlock(&mutex);
}

#endif /* CONFIG_APRS */

static uint16_t afLevel; /* Peak << 8 | RMS, percent */

void aprs_setAfLevel(uint8_t peak, uint8_t rms)
{
    __atomic_store_n(&afLevel, (uint16_t)((peak << 8) | rms),
                     __ATOMIC_RELEASE);
}

void aprs_getAfLevel(uint8_t *peak, uint8_t *rms)
{
    uint16_t level = __atomic_load_n(&afLevel, __ATOMIC_ACQUIRE);
    *peak = (uint8_t)(level >> 8);
    *rms = (uint8_t)level;
}
