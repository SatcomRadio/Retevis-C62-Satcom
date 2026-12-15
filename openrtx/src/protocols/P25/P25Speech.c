/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/P25Speech.h"

#if defined(CONFIG_P25_VOICE) && defined(__ZEPHYR__)

#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <mbelib-neo/mbelib.h>
#include "hwconfig.h"
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "core/replay.h"
#include "core/state.h"
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "rtx/rtx.h"

/* lib/mbelib-neo/openrtx_alloc.c: shared DTCM scratchpad, PSRAM stacks/FIFO,
 * and one-time PSRAM DCT cache reset (mutually exclusive with DmrSpeech) */
void mbe_openrtxInitOnce(void);

#define FRAME_SAMPLES    160 /* 20 ms at 8 kHz */
#define QUEUE_FRAMES     18  /* 360 ms: two LDU voice superframes */
#define PREBUFFER_FRAMES 3   /* 60 ms prebuffer before speaker start */
#define IDLE_TIMEOUT_MS  160 /* Release speaker cleanly after 160 ms idle */
#define THREAD_STACK     (48 * 1024)
#define SRAM_STACK       (30 * 1024)

/* mbelib-neo float output is int16 / 7; scale and apply gentle peak AGC */
#define NEO_SCALE  7.0f
#define GAIN_START 1.0f
#define GAIN_MAX   4.0f
#define GAIN_PEAK  24000.0f
#define GAIN_PEAKS 25

#define PCM_FIFO        12
#define PCM_PREFILL     2
#define WRITER_PRIORITY (K_LOWEST_APPLICATION_THREAD_PRIO - 4)

#define ALERT_FRAMES 150  /* 3 s */
#define ALERT_SWITCH 12   /* Frames per tone */
#define ALERT_LEVEL  9000 /* Peak */

#ifdef CONFIG_P25_SECTION
#define P25_LARGE __attribute__((section(CONFIG_P25_SECTION)))
#else
#define P25_LARGE
#endif

extern mbe_parms mbeDtcmCur, mbeDtcmPrev, mbeDtcmEnh;
extern float mbeDtcmAout[FRAME_SAMPLES];
extern void mbe_openrtxLock(void);
extern void mbe_openrtxUnlock(void);
extern uint8_t mbeOpenrtxThreadStack[THREAD_STACK];
extern k_thread_stack_t mbeOpenrtxWriterStack[];
extern const size_t mbeOpenrtxWriterStackSize;
extern int16_t mbeOpenrtxPcmFifo[PCM_FIFO * FRAME_SAMPLES];

struct p25SpeechFrame {
    struct p25SoftBit f[8][23];
};

static pthread_mutex_t queueMutex = PTHREAD_MUTEX_INITIALIZER;
static struct p25SpeechFrame queue[QUEUE_FRAMES] P25_LARGE;
static unsigned queueHead;
static unsigned queueCount;

struct gainState {
    float peaks[GAIN_PEAKS];
    unsigned pos;
    float gain;
};
static struct gainState live;
static stream_sample_t pcm[2 * FRAME_SAMPLES];

static volatile uint32_t statFrames;
static volatile uint32_t statErrors;
static volatile uint32_t statPlayed;
static volatile uint32_t statBusy;
static volatile uint32_t statDecodeUs;

static void *sramStack;
static pthread_t thread;
static pthread_attr_t attr;
static volatile bool running;
static volatile bool stopRequest;

static K_MUTEX_DEFINE(fifoMutex);
static volatile unsigned fifoHead;
static volatile unsigned fifoTail;
static volatile uint32_t dropGen;
static volatile bool dropRequest;

static volatile pathId writerPath;
static volatile bool writerStop;
static volatile bool writerDone;
static struct k_thread writer;

static volatile uint16_t alertFrames;
static uint32_t alertPhase;

static unsigned queued(void)
{
    pthread_mutex_lock(&queueMutex);
    unsigned n = queueCount;
    pthread_mutex_unlock(&queueMutex);
    return n;
}

static bool popFrame(struct p25SpeechFrame *out)
{
    bool ok = false;
    pthread_mutex_lock(&queueMutex);
    if (queueCount > 0u) {
        *out = queue[queueHead];
        queueHead = (queueHead + 1u) % QUEUE_FRAMES;
        queueCount--;
        ok = true;
    }
    pthread_mutex_unlock(&queueMutex);
    return ok;
}

static void flushQueue(void)
{
    pthread_mutex_lock(&queueMutex);
    queueHead = 0u;
    queueCount = 0u;
    pthread_mutex_unlock(&queueMutex);
}

static float frameGain(struct gainState *g, const float *in)
{
    float max = 0.0f;
    for (unsigned i = 0u; i < FRAME_SAMPLES; i++) {
        float a = fabsf(in[i]);
        if (a > max)
            max = a;
    }
    g->peaks[g->pos] = max;
    g->pos = (g->pos + 1u) % GAIN_PEAKS;
    for (unsigned i = 0u; i < GAIN_PEAKS; i++) {
        if (g->peaks[i] > max)
            max = g->peaks[i];
    }

    float want = (max > 0.0f) ? (GAIN_PEAK / max) : GAIN_MAX;
    if (want > GAIN_MAX)
        want = GAIN_MAX;
    if (want < g->gain)
        g->gain = want;
    else if (want > 1.05f * g->gain)
        g->gain *= 1.05f;
    else
        g->gain = want;
    return g->gain;
}

static void toPcm(struct gainState *g, float *a, stream_sample_t *out)
{
    static const float boostTbl[4] = { 1.0f, 1.41421356f, 2.0f, 2.0f };
    float boost = boostTbl[state.settings.digRxBoost & 3u];
    for (unsigned i = 0u; i < FRAME_SAMPLES; i++)
        a[i] *= NEO_SCALE;
    float k = frameGain(g, a) * boost;
    for (unsigned i = 0u; i < FRAME_SAMPLES; i++) {
        float v = a[i] * k;
        out[i] = (v > 32767.0f)  ? 32767 :
                 (v < -32768.0f) ? -32768 :
                                   (stream_sample_t)v;
    }
}

static void decodeFrame(const struct p25SpeechFrame *fr, stream_sample_t *out)
{
    mbe_soft_bit soft[8][23];
    mbe_process_result result;
    char imbeD[88];

    memset(soft, 0, sizeof(soft));
    for (unsigned i = 0u; i < 8u; i++) {
        for (unsigned j = 0u; j < 23u; j++) {
            soft[i][j].bit = (uint8_t)(fr->f[i][j].bit & 1u);
            soft[i][j].reliability = fr->f[i][j].conf;
        }
    }
    memset(&result, 0, sizeof(result));

    uint32_t start = k_cycle_get_32();
    mbe_openrtxLock();
    int errs = mbe_processImbe7200x4400SoftFramef(
        mbeDtcmAout, &result, soft, imbeD, &mbeDtcmCur, &mbeDtcmPrev,
        &mbeDtcmEnh);
    toPcm(&live, mbeDtcmAout, out);
    mbe_openrtxUnlock();
    uint32_t us = k_cyc_to_us_floor32(k_cycle_get_32() - start);
    if (us > statDecodeUs)
        statDecodeUs = us;
    if (errs > 0)
        statErrors += (uint32_t)errs;
}

static int32_t alertSine(uint32_t phase)
{
    static const int16_t sine[16] = {
        0, 383, 707, 924, 1000, 924, 707, 383,
        0, -383, -707, -924, -1000, -924, -707, -383
    };
    return sine[phase >> 28];
}

static bool mixAlert(stream_sample_t *out)
{
    uint16_t left = alertFrames;
    if (left == 0u)
        return false;

    unsigned n = ALERT_FRAMES - left;
    uint32_t hz = ((n / ALERT_SWITCH) % 2u == 0u) ? 960u : 640u;
    uint32_t inc = (uint32_t)(((uint64_t)hz << 32) / 8000u);
    for (unsigned i = 0u; i < FRAME_SAMPLES; i++) {
        int32_t v = out[i] + (alertSine(alertPhase) * ALERT_LEVEL) / 1000;
        alertPhase += inc;
        out[i] = (v > 32767) ? 32767 : (v < -32768) ? -32768 : (int16_t)v;
    }
    alertFrames = (uint16_t)(left - 1u);
    return true;
}

static unsigned fifoCount(void)
{
    k_mutex_lock(&fifoMutex, K_FOREVER);
    unsigned n = fifoHead - fifoTail;
    k_mutex_unlock(&fifoMutex);
    return n;
}

static void resetFifo(void)
{
    k_mutex_lock(&fifoMutex, K_FOREVER);
    fifoTail = fifoHead;
    dropGen++;
    k_mutex_unlock(&fifoMutex);
}

static bool decodeOne(void)
{
    k_mutex_lock(&fifoMutex, K_FOREVER);
    unsigned count = fifoHead - fifoTail;
    unsigned slot = fifoHead % PCM_FIFO;
    uint32_t gen = dropGen;
    k_mutex_unlock(&fifoMutex);

    struct p25SpeechFrame fr;
    if (count >= PCM_FIFO || !popFrame(&fr))
        return false;

    stream_sample_t tmp[FRAME_SAMPLES];
    decodeFrame(&fr, tmp);

    k_mutex_lock(&fifoMutex, K_FOREVER);
    if (dropRequest || gen != dropGen) {
        k_mutex_unlock(&fifoMutex);
        return false;
    }
    memcpy(&mbeOpenrtxPcmFifo[slot * FRAME_SAMPLES], tmp, sizeof(tmp));
    fifoHead++;
    k_mutex_unlock(&fifoMutex);
#ifdef CONFIG_REPLAY
    replay_record(OPMODE_P25, tmp, FRAME_SAMPLES);
#endif
    return true;
}

static void writeSpeaker(void)
{
    memset(pcm, 0, sizeof(pcm));
    streamId stream = audioStream_start(writerPath, pcm, 2 * FRAME_SAMPLES,
                                        8000, STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (stream < 0)
        return;
    outputStream_sync(stream, false);

    while (!writerStop && audioPath_getStatus(writerPath) == PATH_OPEN) {
        stream_sample_t *out = outputStream_getIdleBuffer(stream);
        if (out == NULL)
            break;
        k_mutex_lock(&fifoMutex, K_FOREVER);
        if (fifoHead != fifoTail) {
            memcpy(out,
                   &mbeOpenrtxPcmFifo[(fifoTail % PCM_FIFO) * FRAME_SAMPLES],
                   FRAME_SAMPLES * sizeof(*out));
            fifoTail++;
            k_mutex_unlock(&fifoMutex);
            statPlayed++;
        } else {
            k_mutex_unlock(&fifoMutex);
            memset(out, 0, FRAME_SAMPLES * sizeof(*out));
        }
        mixAlert(out);
        if (!outputStream_sync(stream, true))
            break;
    }
    audioStream_stop(stream);
}

static void writerMain(void *a, void *b, void *c)
{
    (void)a;
    (void)b;
    (void)c;
    writeSpeaker();
    writerDone = true;
}

static void writerStart(void)
{
    k_thread_create(&writer, mbeOpenrtxWriterStack, mbeOpenrtxWriterStackSize,
                    writerMain, NULL, NULL, NULL, WRITER_PRIORITY, 0,
                    K_NO_WAIT);
    k_thread_name_set(&writer, "p25spk");
}

static void writerJoin(void)
{
    k_thread_join(&writer, K_FOREVER);
}

static void playBurst(void)
{
    pathId path = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_RX);
    if (audioPath_getStatus(path) != PATH_OPEN) {
        statBusy++;
        audioPath_release(path);
        flushQueue();
        sleepFor(0, 100);
        return;
    }

    mbe_openrtxLock();
    mbe_initMbeParms(&mbeDtcmCur, &mbeDtcmPrev, &mbeDtcmEnh);
    mbe_openrtxUnlock();
    memset(&live, 0, sizeof(live));
    live.gain = GAIN_START;
    k_mutex_lock(&fifoMutex, K_FOREVER);
    fifoHead = 0u;
    fifoTail = 0u;
    dropGen++;
    k_mutex_unlock(&fifoMutex);
    dropRequest = false;

    for (unsigned i = 0u; i < PCM_PREFILL; i++)
        decodeOne();

    writerPath = path;
    writerStop = false;
    writerDone = false;
    writerStart();
    platform_ledOn(GREEN);

    long long lastSound = getTick();
    while (!stopRequest && !writerDone
           && audioPath_getStatus(path) == PATH_OPEN) {
        if (dropRequest) {
            dropRequest = false;
            flushQueue();
            resetFifo();
            mbe_openrtxLock();
            mbe_initMbeParms(&mbeDtcmCur, &mbeDtcmPrev, &mbeDtcmEnh);
            mbe_openrtxUnlock();
            memset(&live, 0, sizeof(live));
            live.gain = GAIN_START;
        }
        if (decodeOne()) {
            lastSound = getTick();
            continue;
        }
        unsigned waiting = queued();
        if (waiting == 0u && fifoCount() == 0u && alertFrames == 0u
            && getTick() - lastSound >= IDLE_TIMEOUT_MS)
            break;
        if (alertFrames != 0u)
            lastSound = getTick();
        sleepFor(0, (waiting > 0u) ? 2 : 5);
    }

    writerStop = true;
    writerJoin();
    audioPath_release(path);
    platform_ledOff(GREEN);
}

static void *playback(void *arg)
{
    (void)arg;
    k_thread_priority_set(k_current_get(), P25_SPEECH_PRIORITY);
    while (!stopRequest) {
        if (dropRequest) {
            dropRequest = false;
            flushQueue();
        }
        if (queued() >= PREBUFFER_FRAMES || alertFrames != 0u)
            playBurst();
        else
            sleepFor(0, 10);
    }
    return NULL;
}

void p25Speech_start(void)
{
    if (running)
        return;

    flushQueue();
    stopRequest = false;
    dropRequest = false;
    alertFrames = 0u;
    mbe_openrtxInitOnce();

    pthread_attr_init(&attr);
    sramStack = malloc(SRAM_STACK);
    if (sramStack != NULL)
        pthread_attr_setstack(&attr, sramStack, SRAM_STACK);
    else
        pthread_attr_setstack(&attr, mbeOpenrtxThreadStack, THREAD_STACK);
    running = (pthread_create(&thread, &attr, playback, NULL) == 0);
    if (!running) {
        free(sramStack);
        sramStack = NULL;
    }
}

void p25Speech_stop(void)
{
    if (!running)
        return;

    stopRequest = true;
    pthread_join(thread, NULL);
    running = false;
    free(sramStack);
    sramStack = NULL;
}

void p25Speech_frame(const struct p25SoftBit imbeFr[8][23])
{
    if (!running || imbeFr == NULL)
        return;

    pthread_mutex_lock(&queueMutex);
    if (queueCount == QUEUE_FRAMES) {
        queueHead = (queueHead + 1u) % QUEUE_FRAMES;
        queueCount--;
    }
    struct p25SpeechFrame *q =
        &queue[(queueHead + queueCount) % QUEUE_FRAMES];
    memcpy(q->f, imbeFr, sizeof(q->f));
    queueCount++;
    statFrames++;
    pthread_mutex_unlock(&queueMutex);
}

void p25Speech_drop(void)
{
    if (!running)
        return;
    flushQueue();
    resetFifo();
    dropRequest = true;
}

void p25Speech_alert(void)
{
    if (running)
        alertFrames = ALERT_FRAMES;
}

void p25Speech_stats(uint32_t *frames, uint32_t *errors, uint32_t *played,
                     uint32_t *busy, uint32_t *decodeUs)
{
    if (frames != NULL)
        *frames = statFrames;
    if (errors != NULL)
        *errors = statErrors;
    if (played != NULL)
        *played = statPlayed;
    if (busy != NULL)
        *busy = statBusy;
    if (decodeUs != NULL)
        *decodeUs = statDecodeUs;
}

#else /* CONFIG_P25_VOICE && __ZEPHYR__ */

#include <stddef.h>

void p25Speech_start(void)
{
}

void p25Speech_stop(void)
{
}

void p25Speech_frame(const struct p25SoftBit imbeFr[8][23])
{
    (void)imbeFr;
}

void p25Speech_drop(void)
{
}

void p25Speech_alert(void)
{
}

void p25Speech_stats(uint32_t *frames, uint32_t *errors, uint32_t *played,
                     uint32_t *busy, uint32_t *decodeUs)
{
    if (frames != NULL)
        *frames = 0u;
    if (errors != NULL)
        *errors = 0u;
    if (played != NULL)
        *played = 0u;
    if (busy != NULL)
        *busy = 0u;
    if (decodeUs != NULL)
        *decodeUs = 0u;
}

#endif /* CONFIG_P25_VOICE && __ZEPHYR__ */
