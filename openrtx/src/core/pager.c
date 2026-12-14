/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <pthread.h>
#include <string.h>
#include "hwconfig.h"
#include "core/pager.h"
#include "interfaces/delays.h"
#include "interfaces/platform.h"

#ifdef CONFIG_PAGER

/* The log: in PSRAM on the C62 (not zeroed at boot: only the entries
 * counted below are read) */
#ifdef CONFIG_PAGER_SECTION
#define PAGER_MEMORY __attribute__((section(CONFIG_PAGER_SECTION)))
#else
#define PAGER_MEMORY
#endif

/* ponytail: one lock for everything; pages arrive a few a second at most */
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static bool requested;
static uint32_t session;
static uint32_t generation;
static uint32_t freqCache;
static uint8_t protoCache = PAGER_FLEX;
static uint16_t afLevel;
static uint16_t speedCache[PAGER_PROTO_NUM];

static const uint16_t speeds[PAGER_PROTO_NUM][PAGER_SPEED_NUM] = {
    [PAGER_POCSAG] = { 0, 512, 1200, 2400 },
    [PAGER_FLEX] = { 0, 1600, 3200, 6400 },
};

static pager_entry_t logRing[PAGER_LOG_MAX] PAGER_MEMORY;
static uint8_t logHead; /* Next slot written */
static uint8_t logCount;
static uint32_t rxTotal;

void pager_start(void)
{
    pthread_mutex_lock(&mutex);
    requested = true;
    session++;
    generation++;
    pthread_mutex_unlock(&mutex);
}

void pager_stop(void)
{
    pthread_mutex_lock(&mutex);
    requested = false;
    session++;
    generation++;
    pthread_mutex_unlock(&mutex);
}

bool pager_requested(void)
{
    return pager_state(NULL);
}

bool pager_state(uint32_t *outSession)
{
    pthread_mutex_lock(&mutex);
    bool req = requested;
    if (outSession != NULL)
        *outSession = session;
    pthread_mutex_unlock(&mutex);
    return req;
}

uint8_t pager_protocol(void)
{
    return __atomic_load_n(&protoCache, __ATOMIC_ACQUIRE);
}

void pager_setProtocol(uint8_t proto)
{
    if (proto >= PAGER_PROTO_NUM)
        proto = PAGER_FLEX;
    __atomic_store_n(&protoCache, proto, __ATOMIC_RELEASE);
}

uint16_t pager_speedAt(uint8_t proto, uint8_t idx)
{
    if (proto >= PAGER_PROTO_NUM || idx >= PAGER_SPEED_NUM)
        return 0;
    return speeds[proto][idx];
}

uint16_t pager_speed(uint8_t proto)
{
    if (proto >= PAGER_PROTO_NUM)
        return 0;
    return __atomic_load_n(&speedCache[proto], __ATOMIC_ACQUIRE);
}

void pager_setSpeed(uint8_t proto, uint16_t baud)
{
    if (proto >= PAGER_PROTO_NUM)
        return;
    uint16_t ok = 0;
    for (uint8_t i = 1; i < PAGER_SPEED_NUM; i++)
        if (speeds[proto][i] == baud)
            ok = baud;
    __atomic_store_n(&speedCache[proto], ok, __ATOMIC_RELEASE);
}

uint32_t pager_frequency(void)
{
    uint32_t hz = __atomic_load_n(&freqCache, __ATOMIC_ACQUIRE);
    return (hz != 0) ? hz : PAGER_DEFAULT_FREQ;
}

void pager_setFrequency(uint32_t freq)
{
    __atomic_store_n(&freqCache, freq, __ATOMIC_RELEASE);
}

bool pager_freqValid(uint32_t hz)
{
    const hwInfo_t *hw = platform_getHwInfo();
    if (hw == NULL)
        return false;
    /* hwInfo_t frequencies are in MHz */
    if (hw->vhf_band && hz >= hw->vhf_minFreq * 1000000U
        && hz <= hw->vhf_maxFreq * 1000000U)
        return true;
    return hw->uhf_band && hz >= hw->uhf_minFreq * 1000000U
        && hz <= hw->uhf_maxFreq * 1000000U;
}

void pager_logAdd(const pager_msg_t *msg)
{
    pthread_mutex_lock(&mutex);
    pager_entry_t *e = &logRing[logHead];
    e->msg = *msg;
    e->msg.text[PAGER_TEXT_MAX - 1] = '\0';
    e->tick = (uint32_t)getTick();
    logHead = (logHead + 1) % PAGER_LOG_MAX;
    if (logCount < PAGER_LOG_MAX)
        logCount++;
    rxTotal++;
    generation++;
    pthread_mutex_unlock(&mutex);
}

uint8_t pager_logCount(void)
{
    pthread_mutex_lock(&mutex);
    uint8_t n = logCount;
    pthread_mutex_unlock(&mutex);
    return n;
}

bool pager_logGet(uint8_t idx, pager_entry_t *out)
{
    pthread_mutex_lock(&mutex);
    bool ok = idx < logCount;
    if (ok)
        *out = logRing[(logHead + PAGER_LOG_MAX - 1 - idx) % PAGER_LOG_MAX];
    pthread_mutex_unlock(&mutex);
    return ok;
}

uint32_t pager_rxTotal(void)
{
    pthread_mutex_lock(&mutex);
    uint32_t n = rxTotal;
    pthread_mutex_unlock(&mutex);
    return n;
}

uint32_t pager_generation(void)
{
    pthread_mutex_lock(&mutex);
    uint32_t g = generation;
    pthread_mutex_unlock(&mutex);
    return g;
}

void pager_setAfLevel(uint8_t peak, uint8_t rms)
{
    __atomic_store_n(&afLevel, (uint16_t)((peak << 8) | rms),
                     __ATOMIC_RELEASE);
}

void pager_getAfLevel(uint8_t *peak, uint8_t *rms)
{
    uint16_t level = __atomic_load_n(&afLevel, __ATOMIC_ACQUIRE);
    *peak = (uint8_t)(level >> 8);
    *rms = (uint8_t)level;
}

#endif /* CONFIG_PAGER */
