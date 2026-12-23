/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/YSF/YsfSpeech.h"

#if defined(CONFIG_YSF_VOICE) && defined(__ZEPHYR__)

#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <mbelib-neo/mbelib.h>
#include "hwconfig.h"
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "core/replay.h"
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "rtx/rtx.h"

/* lib/mbelib-neo/openrtx_alloc.c: shared DTCM scratchpad, PSRAM stacks/FIFO,
 * and one-time PSRAM DCT cache reset (mutually exclusive with DMR/P25) */
void mbe_openrtxInitOnce(void);

#define FRAME_SAMPLES    160 /* 20 ms at 8 kHz */
#define QUEUE_FRAMES     16  /* 320 ms: >3 YSF 100 ms frames (5 VCH each) */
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

#ifdef CONFIG_YSF_SECTION
#define YSF_LARGE __attribute__((section(CONFIG_YSF_SECTION)))
#else
#define YSF_LARGE
#endif

/* Verify binary layout compatibility between ysfSoftBit and mbe_soft_bit */
_Static_assert(sizeof(struct ysfSoftBit) == sizeof(mbe_soft_bit),
               "ysfSoftBit size must match mbe_soft_bit");
_Static_assert(offsetof(struct ysfSoftBit, bit)
                   == offsetof(mbe_soft_bit, bit),
               "ysfSoftBit.bit offset must match mbe_soft_bit.bit");
_Static_assert(offsetof(struct ysfSoftBit, conf)
                   == offsetof(mbe_soft_bit, reliability),
               "ysfSoftBit.conf offset must match mbe_soft_bit.reliability");

extern mbe_parms mbeDtcmCur, mbeDtcmPrev, mbeDtcmEnh;
extern float mbeDtcmAout[FRAME_SAMPLES];
extern void mbe_openrtxLock(void);
extern void mbe_openrtxUnlock(void);
extern uint8_t mbeOpenrtxThreadStack[THREAD_STACK];
extern k_thread_stack_t mbeOpenrtxWriterStack[];
extern const size_t mbeOpenrtxWriterStackSize;
extern int16_t mbeOpenrtxPcmFifo[PCM_FIFO * FRAME_SAMPLES];

enum {
    CODEC_GROUP_NONE = 0,
    CODEC_GROUP_AMBE = 1,
    CODEC_GROUP_IMBE = 2,
};

static pthread_mutex_t queueMutex = PTHREAD_MUTEX_INITIALIZER;
static struct ysfVoiceData queue[QUEUE_FRAMES] YSF_LARGE;
static unsigned queueHead;
static unsigned queueCount;

struct gainState {
    float peaks[GAIN_PEAKS];
    unsigned pos;
    float gain;
};
static struct gainState live;
static stream_sample_t pcm[2 * FRAME_SAMPLES];
static uint8_t lastCodecGroup;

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

static struct k_mutex fifoMutex;
static unsigned fifoHead;
static unsigned fifoTail;
static volatile uint32_t dropGen;
static volatile bool dropRequest;

static volatile pathId writerPath;
static volatile bool writerStop;
static volatile bool writerDone;
static struct k_thread writer;

static unsigned queued(void)
{
    pthread_mutex_lock(&queueMutex);
    unsigned n = queueCount;
    pthread_mutex_unlock(&queueMutex);
    return n;
}

static bool popFrame(struct ysfVoiceData *out)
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
    for (unsigned i = 0u; i < FRAME_SAMPLES; i++)
        a[i] *= NEO_SCALE;
    float k = frameGain(g, a);
    for (unsigned i = 0u; i < FRAME_SAMPLES; i++) {
        float v = a[i] * k;
        out[i] = (v > 32767.0f)  ? 32767 :
                 (v < -32768.0f) ? -32768 :
                                   (stream_sample_t)v;
    }
}

static void resetVocoder(void)
{
    mbe_openrtxLock();
    mbe_initMbeParms(&mbeDtcmCur, &mbeDtcmPrev, &mbeDtcmEnh);
    mbe_openrtxUnlock();
    lastCodecGroup = CODEC_GROUP_NONE;
}

static void decodeFrame(struct ysfVoiceData *f, stream_sample_t *out)
{
    uint8_t group = CODEC_GROUP_NONE;
    if (f->codec == YSF_CODEC_AMBE2450_D || f->codec == YSF_CODEC_AMBE3600)
        group = CODEC_GROUP_AMBE;
    else if (f->codec == YSF_CODEC_IMBE7200)
        group = CODEC_GROUP_IMBE;
    else {
        memset(out, 0, FRAME_SAMPLES * sizeof(*out));
        return;
    }

    bool codecChanged = (lastCodecGroup != CODEC_GROUP_NONE)
                     && (lastCodecGroup != group);
    lastCodecGroup = group;

    mbe_process_result res;
    memset(&res, 0, sizeof(res));

    uint32_t start = k_cycle_get_32();
    int errs = 0;

    mbe_openrtxLock();
    /* Reset vocoder state whenever switching between AMBE and IMBE */
    if (codecChanged)
        mbe_initMbeParms(&mbeDtcmCur, &mbeDtcmPrev, &mbeDtcmEnh);
    switch (f->codec) {
        case YSF_CODEC_AMBE2450_D: {
            for (unsigned i = 0u; i < 49u; i++)
                f->u.ambe_d[i] = (char)(f->u.ambe_d[i] & 1);
            /* Heavy tribit corruption (>= 12 of 27 tribits disagreed): pass
             * total_errors = 4 so mbelib repeats cleanly and mutes on streak;
             * below that, scale errors gently so majority-voted speech plays */
            res.total_errors = (f->errs >= 12u) ? 4 : (int)(f->errs / 4u);
            errs = mbe_processAmbe2450Dataf(mbeDtcmAout, &res, f->u.ambe_d,
                                            &mbeDtcmCur, &mbeDtcmPrev,
                                            &mbeDtcmEnh);
            /* Mute false tone frames triggered by bit errors */
            if ((res.flags & MBE_PROCESS_FLAG_TONE) && f->errs >= 4u)
                memset(mbeDtcmAout, 0, sizeof(mbeDtcmAout));
            if (f->errs > 0u)
                statErrors += (uint32_t)f->errs;
            break;
        }

        case YSF_CODEC_AMBE3600: {
            char ambeD[49];
            mbe_soft_bit soft[4][24];
            memcpy(soft, f->u.ambeFr, sizeof(soft));
            for (unsigned i = 0u; i < 4u; i++) {
                for (unsigned j = 0u; j < 24u; j++)
                    soft[i][j].bit &= 1u;
            }
            errs = mbe_processAmbe3600x2450SoftFramef(
                mbeDtcmAout, &res, (const mbe_soft_bit (*)[24])soft, ambeD,
                &mbeDtcmCur, &mbeDtcmPrev, &mbeDtcmEnh);
            if ((res.flags & MBE_PROCESS_FLAG_TONE) && res.total_errors >= 2)
                memset(mbeDtcmAout, 0, sizeof(mbeDtcmAout));
            if (errs > 0)
                statErrors += (uint32_t)errs;
            break;
        }

        case YSF_CODEC_IMBE7200: {
            char imbeD[88];
            mbe_soft_bit soft[8][23];
            memcpy(soft, f->u.imbeFr, sizeof(soft));
            for (unsigned i = 0u; i < 8u; i++) {
                for (unsigned j = 0u; j < 23u; j++)
                    soft[i][j].bit &= 1u;
            }
            errs = mbe_processImbe7200x4400SoftFramef(
                mbeDtcmAout, &res, (const mbe_soft_bit (*)[23])soft, imbeD,
                &mbeDtcmCur, &mbeDtcmPrev, &mbeDtcmEnh);
            if (errs > 0)
                statErrors += (uint32_t)errs;
            break;
        }

        default:
            memset(mbeDtcmAout, 0, sizeof(mbeDtcmAout));
            break;
    }
    if (errs < 0)
        memset(out, 0, FRAME_SAMPLES * sizeof(*out));
    else
        toPcm(&live, mbeDtcmAout, out);
    mbe_openrtxUnlock();

    uint32_t us = k_cyc_to_us_floor32(k_cycle_get_32() - start);
    if (us > statDecodeUs)
        statDecodeUs = us;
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

    struct ysfVoiceData f;
    if (count >= PCM_FIFO || !popFrame(&f))
        return false;

    stream_sample_t tmp[FRAME_SAMPLES];
    decodeFrame(&f, tmp);

    k_mutex_lock(&fifoMutex, K_FOREVER);
    if (dropRequest || gen != dropGen) {
        k_mutex_unlock(&fifoMutex);
        return false;
    }
    memcpy(&mbeOpenrtxPcmFifo[slot * FRAME_SAMPLES], tmp, sizeof(tmp));
    fifoHead++;
    k_mutex_unlock(&fifoMutex);
#ifdef CONFIG_REPLAY
    replay_record(OPMODE_YSF, tmp, FRAME_SAMPLES);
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
        bool played = false;
        k_mutex_lock(&fifoMutex, K_FOREVER);
        if (fifoHead != fifoTail) {
            memcpy(out,
                   &mbeOpenrtxPcmFifo[(fifoTail % PCM_FIFO) * FRAME_SAMPLES],
                   FRAME_SAMPLES * sizeof(*out));
            fifoTail++;
            played = true;
        }
        k_mutex_unlock(&fifoMutex);
        if (played)
            statPlayed++;
        else
            memset(out, 0, FRAME_SAMPLES * sizeof(*out));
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
    k_thread_name_set(&writer, "ysfspk");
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

    resetVocoder();
    memset(&live, 0, sizeof(live));
    live.gain = GAIN_START;
    dropRequest = false;
    k_mutex_lock(&fifoMutex, K_FOREVER);
    fifoHead = 0u;
    fifoTail = 0u;
    dropGen++;
    k_mutex_unlock(&fifoMutex);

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
            resetVocoder();
            memset(&live, 0, sizeof(live));
            live.gain = GAIN_START;
        }
        if (decodeOne()) {
            lastSound = getTick();
            continue;
        }
        unsigned waiting = queued();
        if (waiting == 0u && fifoCount() == 0u
            && getTick() - lastSound >= IDLE_TIMEOUT_MS)
            break;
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
    k_thread_priority_set(k_current_get(), YSF_SPEECH_PRIORITY);
    while (!stopRequest) {
        if (dropRequest) {
            dropRequest = false;
            flushQueue();
        }
        if (queued() >= PREBUFFER_FRAMES)
            playBurst();
        else
            sleepFor(0, 10);
    }
    return NULL;
}

void ysfSpeech_start(void)
{
    if (running)
        return;

    flushQueue();
    k_mutex_init(&fifoMutex);
    stopRequest = false;
    dropRequest = false;
    lastCodecGroup = CODEC_GROUP_NONE;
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

void ysfSpeech_stop(void)
{
    if (!running)
        return;

    stopRequest = true;
    pthread_join(thread, NULL);
    running = false;
    free(sramStack);
    sramStack = NULL;
}

void ysfSpeech_frame(const struct ysfVoiceData *voice)
{
    if (!running || voice == NULL || voice->codec == YSF_CODEC_NONE)
        return;

    pthread_mutex_lock(&queueMutex);
    if (queueCount == QUEUE_FRAMES) {
        queueHead = (queueHead + 1u) % QUEUE_FRAMES;
        queueCount--;
    }
    queue[(queueHead + queueCount) % QUEUE_FRAMES] = *voice;
    queueCount++;
    statFrames++;
    pthread_mutex_unlock(&queueMutex);
}

void ysfSpeech_drop(void)
{
    if (!running)
        return;
    flushQueue();
    resetFifo();
    dropRequest = true;
}

void ysfSpeech_stats(uint32_t *frames, uint32_t *errors, uint32_t *played,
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

#else /* CONFIG_YSF_VOICE && __ZEPHYR__ */

#include <stddef.h>

void ysfSpeech_start(void)
{
}

void ysfSpeech_stop(void)
{
}

void ysfSpeech_frame(const struct ysfVoiceData *voice)
{
    (void)voice;
}

void ysfSpeech_drop(void)
{
}

void ysfSpeech_stats(uint32_t *frames, uint32_t *errors, uint32_t *played,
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

#endif /* CONFIG_YSF_VOICE && __ZEPHYR__ */
