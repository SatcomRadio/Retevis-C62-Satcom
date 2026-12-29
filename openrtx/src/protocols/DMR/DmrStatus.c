/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <pthread.h>
#include <string.h>
#if defined(__has_include)
#if __has_include("hwconfig.h")
#include "hwconfig.h"
#endif
#endif
#ifdef CONFIG_CHLIST
#include "core/chlist.h"
#endif
#ifdef CONFIG_DMR_RX
#include "core/state.h"
#endif
#ifdef CONFIG_DMR_VOICE
#include "protocols/DMR/DmrSpeech.h"
#endif
#include "protocols/DMR/DmrStatus.h"

static pthread_mutex_t statusMutex = PTHREAD_MUTEX_INITIALIZER;
static struct dmrStatus status;
static volatile uint8_t slotFilter;
static volatile uint8_t ccFilter;
static volatile uint32_t heldTg;
static char slotAlias[3][DMR_ALIAS_LEN];
static char recentAlias[DMR_STATUS_RECENT][DMR_ALIAS_LEN];

void dmr_getStatus(struct dmrStatus *out)
{
    pthread_mutex_lock(&statusMutex);
    *out = status;
    pthread_mutex_unlock(&statusMutex);
}

const struct dmrStatusCall *dmr_shownCall(const struct dmrStatus *s,
                                          long long now)
{
#ifdef CONFIG_DMR_VOICE
    uint8_t followed = dmrSpeech_followedSlot();
    if (followed <= 2u && s->slot[followed].active)
        return &s->slot[followed];
#endif

    const struct dmrStatusCall *best = NULL;

    for (int i = 0; i < 3; i++) {
        const struct dmrStatusCall *c = &s->slot[i];
        if (c->active && (best == NULL || c->start > best->start))
            best = c;
    }
    if (best != NULL)
        return best;

    if (s->nRecent > 0 && !s->recentStopped
        && now - s->recent[0].last < DMR_STATUS_HANG_MS)
        return &s->recent[0];
    return NULL;
}

/* A call stopped on the keypad, by timeslot (0 for a single transmitter):
 * hidden and silent until it ends */
static bool stopped[3];

void dmrStatus_reset(uint32_t freq)
{
    pthread_mutex_lock(&statusMutex);
    struct dmrStatusCall recent[DMR_STATUS_RECENT];
    uint8_t nRecent = status.nRecent;
    memcpy(recent, status.recent, sizeof(recent));
    memset(&status, 0, sizeof(status));
    /* The recent calls stay: they are history */
    memcpy(status.recent, recent, sizeof(recent));
    status.nRecent = nRecent;
    status.tunedHz = freq;
    memset(stopped, 0, sizeof(stopped));
    memset(slotAlias, 0, sizeof(slotAlias));
    pthread_mutex_unlock(&statusMutex);
}

void dmrStatus_setFilter(uint8_t slots, uint8_t colourCode)
{
    slotFilter = (slots <= DMR_SLOTS_2) ? slots : DMR_SLOTS_BOTH;
    ccFilter = (colourCode <= 16) ? colourCode : 0;
}

void dmrStatus_holdTg(uint32_t tg)
{
    heldTg = tg & 0x00ffffffu;
}

uint32_t dmrStatus_heldTg(void)
{
    return heldTg;
}

void dmrStatus_setAlias(uint8_t slot, const char *alias)
{
    if (slot > 2u)
        return;
    pthread_mutex_lock(&statusMutex);
    if (alias == NULL) {
        slotAlias[slot][0] = '\0';
    } else {
        strncpy(slotAlias[slot], alias, DMR_ALIAS_LEN - 1u);
        slotAlias[slot][DMR_ALIAS_LEN - 1u] = '\0';
    }
    pthread_mutex_unlock(&statusMutex);
}

bool dmr_getAlias(uint8_t slot, char *buf, size_t len)
{
    if (buf == NULL || len == 0u)
        return false;
    buf[0] = '\0';
    if (slot > 2u)
        return false;
    pthread_mutex_lock(&statusMutex);
    strncpy(buf, slotAlias[slot], len - 1u);
    buf[len - 1u] = '\0';
    pthread_mutex_unlock(&statusMutex);
    return buf[0] != '\0';
}

bool dmr_getRecentAlias(uint8_t idx, char *buf, size_t len)
{
    if (buf == NULL || len == 0u)
        return false;
    buf[0] = '\0';
    pthread_mutex_lock(&statusMutex);
    if (idx < status.nRecent) {
        strncpy(buf, recentAlias[idx], len - 1u);
        buf[len - 1u] = '\0';
    }
    pthread_mutex_unlock(&statusMutex);
    return buf[0] != '\0';
}

static bool wantedTgAllowed(const struct dmrCall *c)
{
    uint32_t hold = heldTg;

    if (c->ids && c->group && c->dst != 0u) {
        if (hold != 0u && c->dst != hold)
            return false;
#ifdef CONFIG_CHLIST
        uint8_t fl = chlist_dmrFlags(c->dst);
        if ((fl & (uint8_t)(CHLIST_DMR_BLOCK >> 24)) != 0u)
            return false;
#ifdef CONFIG_DMR_RX
        if (state.settings.dmrTgListedOnly && chlist_dmrName(c->dst) == NULL)
            return false;
#endif
#endif
    } else if (hold != 0u && c->ids && !c->group) {
        return false;
    }
    return true;
}

static bool wantedCheck(const struct dmrCall *c, bool decrypted)
{
    uint8_t slots = slotFilter;
    uint8_t cc = ccFilter;

    /* A single transmitter has no timeslot to filter on */
    if (slots != DMR_SLOTS_BOTH && c->slot != 0 && c->slot != slots)
        return false;
    if (cc != 0 && c->colourCode != cc - 1)
        return false;
    if (!wantedTgAllowed(c))
        return false;
#ifdef CONFIG_DMR_RX
    if (state.settings.dmrHideEnc && c->encrypted && !decrypted)
        return false;
#else
    (void)decrypted;
#endif
    return true;
}

bool dmrStatus_wanted(const struct dmrCall *c)
{
    uint8_t si = (c->slot <= 2u) ? c->slot : 0u;
    return wantedCheck(c, status.slot[si].decrypted);
}

void dmrStatus_setDecrypted(uint8_t slot, bool decrypted)
{
    if (slot > 2u)
        return;
    pthread_mutex_lock(&statusMutex);
    struct dmrStatusCall *s = &status.slot[slot];
    s->decrypted = decrypted;
    if (decrypted && !s->active && !stopped[slot] && s->call.encrypted
        && wantedCheck(&s->call, true))
        s->active = true;
    pthread_mutex_unlock(&statusMutex);
}

/** Add a call that ended to the recent ones, newest first */
static void addRecent(const struct dmrStatusCall *c)
{
    struct dmrStatusCall e = *c;
    uint8_t si = (c->call.slot <= 2u) ? c->call.slot : 0u;

    e.active = false;
    /* The same call again (talk and pause) replaces its entry */
    for (uint8_t i = 0; i < status.nRecent; i++) {
        const struct dmrCall *o = &status.recent[i].call;
        if (o->ids && e.call.ids && o->dst == e.call.dst && o->src == e.call.src
            && o->group == e.call.group) {
            memmove(&status.recent[i], &status.recent[i + 1],
                    (status.nRecent - i - 1) * sizeof(status.recent[0]));
            memmove(&recentAlias[i], &recentAlias[i + 1],
                    (status.nRecent - i - 1) * sizeof(recentAlias[0]));
            status.nRecent--;
            break;
        }
    }
    if (status.nRecent == DMR_STATUS_RECENT)
        status.nRecent--;
    memmove(&status.recent[1], &status.recent[0],
            status.nRecent * sizeof(status.recent[0]));
    memmove(&recentAlias[1], &recentAlias[0],
            status.nRecent * sizeof(recentAlias[0]));
    status.recent[0] = e;
    memcpy(recentAlias[0], slotAlias[si], DMR_ALIAS_LEN);
    status.nRecent++;
    status.recentStopped = false;
}

bool dmrStatus_stopCall(long long now)
{
    pthread_mutex_lock(&statusMutex);
    int best = -1;
#ifdef CONFIG_DMR_VOICE
    uint8_t followed = dmrSpeech_followedSlot();
    if (followed <= 2u && status.slot[followed].active)
        best = (int)followed;
#endif
    if (best < 0) {
        for (int i = 0; i < 3; i++) {
            const struct dmrStatusCall *c = &status.slot[i];
            if (c->active && (best < 0 || c->start > status.slot[best].start))
                best = i;
        }
    }
    if (best >= 0) {
        struct dmrStatusCall *s = &status.slot[best];
        stopped[best] = true;
        s->last = now;
        s->active = false;
        addRecent(s);
        status.recentStopped = true;
    } else if (status.nRecent > 0 && !status.recentStopped
               && now - status.recent[0].last < DMR_STATUS_HANG_MS) {
        /* Ended, still shown (and its speech playing out): hidden */
        status.recentStopped = true;
        best = 0;
    }
    pthread_mutex_unlock(&statusMutex);
    return best >= 0;
}

uint32_t dmrStatus_startReply(long long now)
{
    pthread_mutex_lock(&statusMutex);
    uint32_t to = (now - status.callerLast < DMR_REPLY_MS) ? status.caller : 0;
    status.replyTo = to;
    pthread_mutex_unlock(&statusMutex);
    return to;
}

bool dmrStatus_onEvent(const struct dmrEvent *ev, long long now)
{
    bool wanted = true;

    pthread_mutex_lock(&statusMutex);
    switch (ev->type) {
        case DMR_EV_LOCK:
            status.locked = ev->u.lock.locked;
            status.sync = ev->u.lock.sync;
            if (!status.locked)
                status.ccKnown = false;
            break;

        case DMR_EV_CALL: {
            const struct dmrCall *c = &ev->u.call.call;
            uint8_t si = (c->slot <= 2u) ? c->slot : 0u;
            struct dmrStatusCall *s = &status.slot[si];
            status.ccKnown = true;
            status.colourCode = c->colourCode;
            if (ev->u.call.what == DMR_CALL_START) {
                s->decrypted = false;
                slotAlias[si][0] = '\0';
            }
            if (ev->u.call.what == DMR_CALL_END)
                s->call.ids = false; /* No voice of it comes any more */
            wanted = wantedCheck(c, s->decrypted);
            /* Stopped on the keypad: until it ends, or another starts */
            if (stopped[si]) {
                if (ev->u.call.what == DMR_CALL_START) {
                    stopped[si] = false;
                } else {
                    if (ev->u.call.what == DMR_CALL_END)
                        stopped[si] = false;
                    wanted = false;
                    break;
                }
            }
            if (!wanted) {
                /*
                 * Hidden: keep its metadata, for its voice bursts to be
                 * judged by, and so that dmrStatus_setDecrypted(slot, true)
                 * can reveal a decrypted call once its PI header and channel
                 * key match.
                 */
                if (ev->u.call.what == DMR_CALL_END) {
                    s->decrypted = false;
                } else {
                    s->call = *c;
                    if (ev->u.call.what == DMR_CALL_START)
                        s->start = now;
                    s->last = now;
                }
                s->active = false;
                break;
            }
#ifdef CONFIG_DMR_RX
            /* The time to reply runs from its last event, the end */
            if (c->ids && !c->group && state.settings.dmrTxId != 0u
                && c->dst == state.settings.dmrTxId) {
                status.caller = c->src;
                status.callerLast = now;
            }
#endif
            switch (ev->u.call.what) {
                case DMR_CALL_START:
                    s->call = *c;
                    s->start = now;
                    s->last = now;
                    s->active = true;
                    break;
                case DMR_CALL_UPDATE:
                    if (!s->active)
                        s->start = now;
                    s->call = *c;
                    s->last = now;
                    s->active = true;
                    break;
                case DMR_CALL_END:
                    if (!s->active) {
                        s->decrypted = false;
                        break;
                    }
                    s->call = *c;
                    s->last = now;
                    s->active = false;
                    addRecent(s);
                    s->call.ids = false;
                    s->decrypted = false;
                    break;
            }
            break;
        }

        case DMR_EV_VOICE: {
            /* Played if its call would be shown: an unknown colour code
             * is the one heard last */
            uint8_t slots = slotFilter;
            uint8_t cc = ccFilter;
            uint8_t slot = ev->u.voice.slot;
            uint8_t si = (slot <= 2u) ? slot : 0u;
            uint8_t vcc = ev->u.voice.colourCode;
            if (vcc == 0xff && status.ccKnown)
                vcc = status.colourCode;
            if (slots != DMR_SLOTS_BOTH && slot != 0 && slot != slots)
                wanted = false;
            if (cc != 0 && vcc != 0xff && vcc != cc - 1)
                wanted = false;
            if (stopped[si])
                wanted = false;
            /* Shown and played by the same rule, which can change during
             * the call (hold) */
            struct dmrStatusCall *s = &status.slot[si];
            if (s->call.ids && !stopped[si]) {
                s->active = wantedCheck(&s->call, s->decrypted);
                if (!wantedTgAllowed(&s->call))
                    wanted = false;
            }
            break;
        }

        case DMR_EV_DATA:
            status.ccKnown = true;
            status.colourCode = ev->u.data.colourCode;
            status.lastData = now;
            status.lastDataType = ev->u.data.dataType;
            status.lastDataSlot = ev->u.data.slot;
            break;

        case DMR_EV_ALIAS: {
            uint8_t si = (ev->u.alias.slot <= 2u) ? ev->u.alias.slot : 0u;
            if (stopped[si])
                wanted = false;
            break;
        }
    }
    pthread_mutex_unlock(&statusMutex);

    return wanted;
}

void dmrStatus_setDemod(float symbolError, bool inverted, uint32_t good,
                        uint32_t bad)
{
    pthread_mutex_lock(&statusMutex);
    float pct = symbolError * 100.0f;
    status.symbolError = (uint16_t)((pct > 999.0f) ? 999.0f : pct);
    status.inverted = inverted;
    status.goodBursts = good;
    status.badBursts = bad;
    pthread_mutex_unlock(&statusMutex);
}
