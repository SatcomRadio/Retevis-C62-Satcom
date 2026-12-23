/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Transmitting from the computer (PC link, pclink_c62.h: "@p", "@a"): the
 * computer's PTT keys the radio as its own would, and in FM the computer's
 * microphone goes to the transmitter instead of the radio's: 8 kHz samples,
 * through a ring here, out on a stream to SINK_RTX (the codec brings them
 * to 48 kHz; the BK4819 adds its FM processing and the CTCSS).
 *
 * Safety: the PTT drops by itself when audio stops coming for
 * TX_FAILSAFE_MS (a closed page, a pulled cable), and after TX_MAX_MS.
 */

#include <stdbool.h>
#include <string.h>
#include <zephyr/kernel.h>
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "core/state.h"
#include "rtx/rtx.h"
#include "interfaces/remote_audio.h"
#include "pclink_c62.h"

#define TX_RATE 8000
#define TX_HALF 160    /* 20 ms a block */
#define TX_RING 4096   /* 0.5 s */
#define TX_PREFILL 960 /* 120 ms kept ahead, for the cable's unevenness */
#define TX_FAILSAFE_MS 500
/* From the key-up, the first audio may take this long (the page starting
 * its microphone, the radio keying up) */
#define TX_FIRST_AUDIO_MS 1500
#define TX_MAX_MS 180000
#define FEED_STACK_SIZE 2048
/* Above the OpenRTX threads, which never yield to each other (no time
 * slicing): a block missed is a gap on the air */
#define FEED_PRIORITY (K_LOWEST_APPLICATION_THREAD_PRIO - 2)

static int16_t ring[TX_RING] __attribute__((section(".psram_section")));
static volatile uint32_t ringHead; /* Written by the log sender (commands) */
static volatile uint32_t ringTail; /* Written by the feeder */

static volatile bool keyed;
static bool readPrimed; /* remoteAudio_read(): the prefill is there */
/* A read waits this long for its samples, the first one TX_PREFILL longer */
#define READ_WAIT_MS 60
static volatile int64_t keyStart;
static volatile int64_t lastAudio;
static volatile bool audioCame; /* Some audio since the key-up */

static volatile bool feeding;
static volatile bool reading;
static volatile bool stopFeed;
static stream_sample_t txBuffer[2 * TX_HALF];

static struct k_thread feeder;
Z_KERNEL_STACK_DEFINE_IN(feederStack, FEED_STACK_SIZE,
                         __attribute__((section(".psram_section"))));
static struct k_sem feedStart;
static struct k_sem feedIdle;
static bool started;

void pclink_txKey(bool on)
{
    int64_t now = k_uptime_get();
    if (on && !keyed) {
        if (!__atomic_load_n(&feeding, __ATOMIC_ACQUIRE)
            && !__atomic_load_n(&reading, __ATOMIC_ACQUIRE))
            __atomic_store_n(&ringTail,
                             __atomic_load_n(&ringHead, __ATOMIC_ACQUIRE),
                             __ATOMIC_RELEASE);
        readPrimed = false;
        keyStart = now;
        lastAudio = now;
        audioCame = false;
        keyed = true;
    } else if (!on) {
        keyed = false;
    }
}

void pclink_txAudio(const int16_t *samples, size_t n)
{
    if (!keyed)
        return;
    lastAudio = k_uptime_get();
    audioCame = true;
    uint32_t head = __atomic_load_n(&ringHead, __ATOMIC_RELAXED);
    uint32_t tail = __atomic_load_n(&ringTail, __ATOMIC_ACQUIRE);
    for (size_t i = 0; i < n && head - tail < TX_RING; i++)
        ring[head++ % TX_RING] = samples[i];
    __atomic_store_n(&ringHead, head, __ATOMIC_RELEASE);
}

bool pclink_remotePtt(void)
{
    if (!keyed)
        return false;
    int64_t now = k_uptime_get();
    int64_t quiet = audioCame ? TX_FAILSAFE_MS : TX_FIRST_AUDIO_MS;
    if (now - lastAudio > quiet || now - keyStart > TX_MAX_MS) {
        keyed = false;
        return false;
    }
    /* The modes that send the computer's speech; the others would send the
     * radio's own microphone (use active rtx.opMode so APRS/Pager overrides
     * are not bypassed). */
    uint8_t mode = rtx_getCurrentStatus().opMode;
#if defined(CONFIG_DMR_TX) && defined(CONFIG_DMR_VOICE)                        \
    && defined(CONFIG_DMR_TX_VOICE)
    if (mode == OPMODE_DMR)
        return true;
#endif
#if defined(CONFIG_NXDN_TX) && defined(CONFIG_DMR_VOICE)                       \
    && defined(CONFIG_DMR_TX_VOICE)
    if (mode == OPMODE_NXDN)
        return true;
#endif
#if defined(CONFIG_P25_TX) && defined(CONFIG_P25_TX_VOICE)
    if (mode == OPMODE_P25)
        return true;
#endif
#if defined(CONFIG_YSF_TX) && defined(CONFIG_YSF_VOICE)                        \
    && defined(CONFIG_DMR_TX_VOICE)
    if (mode == OPMODE_YSF)
        return true;
#endif
#if defined(CONFIG_DSTAR_TX) && defined(CONFIG_DSTAR_TX_VOICE)
    if (mode == OPMODE_DSTAR)
        return true;
#endif
    return mode == OPMODE_FM;
}

bool remoteAudio_active(void)
{
    return pclink_remotePtt();
}

void remoteAudio_startTx(void)
{
    if (!started)
        return;
    /* Wait for any previous feed() teardown to finish before re-arming */
    if (__atomic_load_n(&feeding, __ATOMIC_ACQUIRE)) {
        if (!stopFeed)
            return;
        k_sem_take(&feedIdle, K_MSEC(500));
        if (__atomic_load_n(&feeding, __ATOMIC_ACQUIRE))
            return;
    } else {
        k_sem_take(&feedIdle, K_NO_WAIT);
    }
    stopFeed = false;
    __atomic_store_n(&feeding, true, __ATOMIC_RELEASE);
    k_sem_give(&feedStart);
}

void remoteAudio_stopTx(void)
{
    stopFeed = true;
    if (started && __atomic_load_n(&feeding, __ATOMIC_ACQUIRE)) {
        if (k_sem_take(&feedIdle, K_MSEC(500)) == 0)
            k_sem_give(&feedIdle);
    }
}

void remoteAudio_read(int16_t *samples, size_t n)
{
    __atomic_store_n(&reading, true, __ATOMIC_RELEASE);
    int64_t deadline = k_uptime_get() + READ_WAIT_MS;
    size_t want = readPrimed ? n : TX_PREFILL;
    if (!readPrimed)
        deadline += TX_PREFILL * 1000 / TX_RATE;
    uint32_t tail = __atomic_load_n(&ringTail, __ATOMIC_RELAXED);
    while ((__atomic_load_n(&ringHead, __ATOMIC_ACQUIRE) - tail) < want
           && k_uptime_get() < deadline)
        k_msleep(5);
    if ((__atomic_load_n(&ringHead, __ATOMIC_ACQUIRE) - tail) >= want)
        readPrimed = true;

    size_t got = 0;
    while (got < n && __atomic_load_n(&ringHead, __ATOMIC_ACQUIRE) != tail)
        samples[got++] = ring[tail++ % TX_RING];
    __atomic_store_n(&ringTail, tail, __ATOMIC_RELEASE);
    __atomic_store_n(&reading, false, __ATOMIC_RELEASE);
    /* Ran dry: silence, and the prefill again before the next */
    if (got < n)
        readPrimed = false;
    while (got < n)
        samples[got++] = 0;
}

/**
 * The stream to the transmitter, for one transmission: the ring's samples,
 * once TX_PREFILL of them are there, else silence.
 */
static void feed(void)
{
    pathId path = audioPath_request(SOURCE_MCU, SINK_RTX, PRIO_TX);
    if (path < 0)
        return;
    memset(txBuffer, 0, sizeof(txBuffer));
    streamId stream = audioStream_start(path, txBuffer, 2 * TX_HALF, TX_RATE,
                                        STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (stream < 0) {
        audioPath_release(path);
        return;
    }

    bool primed = false;
    while (!stopFeed) {
        stream_sample_t *out = outputStream_getIdleBuffer(stream);
        if (out == NULL)
            break;
        uint32_t tail = __atomic_load_n(&ringTail, __ATOMIC_RELAXED);
        uint32_t head = __atomic_load_n(&ringHead, __ATOMIC_ACQUIRE);
        for (size_t i = 0; i < TX_HALF; i++) {
            uint32_t avail = head - tail;
            if (!primed && avail >= TX_PREFILL)
                primed = true;
            if (primed && avail == 0)
                primed = false; /* Ran dry: wait for the prefill again */
            out[i] = primed ? ring[tail++ % TX_RING] : 0;
        }
        __atomic_store_n(&ringTail, tail, __ATOMIC_RELEASE);
        if (!outputStream_sync(stream, true))
            break;
    }
    audioStream_stop(stream);
    audioPath_release(path);
}

static void feederMain(void *a, void *b, void *c)
{
    (void)a;
    (void)b;
    (void)c;
    for (;;) {
        k_sem_take(&feedStart, K_FOREVER);
        feed();
        __atomic_store_n(&feeding, false, __ATOMIC_RELEASE);
        k_sem_give(&feedIdle);
    }
}

void pclink_txInit(void)
{
    if (started)
        return;
    k_sem_init(&feedStart, 0, 1);
    k_sem_init(&feedIdle, 1, 1);
    k_thread_create(&feeder, feederStack, K_THREAD_STACK_SIZEOF(feederStack),
                    feederMain, NULL, NULL, NULL, FEED_PRIORITY, 0, K_NO_WAIT);
    k_thread_name_set(&feeder, "pctx");
    started = true;
}
