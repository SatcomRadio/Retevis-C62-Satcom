/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/audio_stream.h"
#include "core/audio_codec.h"
#include <pthread.h>
#include "core/threads.h"
// codec2 system library has a weird include prefix
#if defined(PLATFORM_LINUX)
#include <codec2/codec2.h>
#else
#include "codec2.h"
#endif
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#ifdef __ZEPHYR__
#include <zephyr/posix/time.h>
#else
#include <time.h>
#endif
#include "core/dsp.h"
#include "hwconfig.h"
#ifdef CONFIG_REPLAY
#include "core/replay.h"
#include "rtx/rtx.h"
#ifdef CONFIG_TETRA_CALLREC
#include "protocols/TETRA/TetraCallRec.h"
#endif
#endif

#define BUF_SIZE 4
#define CODEC2_FRAME_SAMPLES 160 /* Samples per codec2 3200-mode frame */
#define DMA_BUF_SAMPLES (CODEC2_FRAME_SAMPLES * 2) /* Double-buffered DMA */

#ifndef CONFIG_MIC_GAIN
#define CONFIG_MIC_GAIN 1
#endif

#ifndef CONFIG_MIC_OVERSAMPLE
#define CONFIG_MIC_OVERSAMPLE 1
#endif

static pathId audioPath;

static uint8_t initCnt = 0;
static bool running;
static bool threadCreated;

static bool reqStop;
static pthread_t codecThread;
static pthread_attr_t codecAttr;
static pthread_mutex_t data_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t init_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wakeup_cond = PTHREAD_COND_INITIALIZER;

static uint8_t readPos;
static uint8_t writePos;
static uint8_t numElements;
static uint64_t dataBuffer[BUF_SIZE];

static void *encodeFunc(void *arg);
static void *decodeFunc(void *arg);
static bool startThread(const pathId path, void *(*func)(void *));
static void stopThreadLocked(void);

void codec_init()
{
    pthread_mutex_lock(&init_mutex);
    initCnt += 1;
    if (initCnt > 1) {
        pthread_mutex_unlock(&init_mutex);
        return;
    }

    running = false;
    threadCreated = false;
    readPos = 0;
    writePos = 0;
    numElements = 0;
    pthread_mutex_unlock(&init_mutex);
}

void codec_terminate()
{
    pthread_mutex_lock(&init_mutex);
    if (initCnt > 0)
        initCnt -= 1;

    if (initCnt > 0) {
        pthread_mutex_unlock(&init_mutex);
        return;
    }

    if (running || threadCreated)
        stopThreadLocked();
    pthread_mutex_unlock(&init_mutex);
}

bool codec_startEncode(const pathId path)
{
    return startThread(path, encodeFunc);
}

bool codec_startDecode(const pathId path)
{
    return startThread(path, decodeFunc);
}

void codec_stop(const pathId path)
{
    pthread_mutex_lock(&init_mutex);
    if ((running || threadCreated) && audioPath == path)
        stopThreadLocked();
    pthread_mutex_unlock(&init_mutex);
}

bool codec_running()
{
    return running;
}

int codec_popFrame(uint8_t *frame, const bool blocking)
{
    if (running == false)
        return -EPERM;

    uint64_t element;

    // No data available and non-blocking call: just return false.
    if ((numElements == 0) && (blocking == false))
        return -EAGAIN;

    // Blocking call: wait with a bounded timeout so RTX can never deadlock if
    // the encoder stalls or exits unexpectedly.
    pthread_mutex_lock(&data_mutex);
#ifndef _MIOSIX
    if ((numElements == 0) && running) {
        struct timespec ts;
#ifdef __ZEPHYR__
        clock_gettime(CLOCK_MONOTONIC, &ts);
#else
        clock_gettime(CLOCK_REALTIME, &ts);
#endif
        ts.tv_nsec += 200000000L; /* 200 ms */
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec += 1;
            ts.tv_nsec -= 1000000000L;
        }
        while ((numElements == 0) && running) {
            int wret = pthread_cond_timedwait(&wakeup_cond, &data_mutex, &ts);
            if (wret != 0)
                break;
        }
    }
#else
    while ((numElements == 0) && running) {
        pthread_cond_wait(&wakeup_cond, &data_mutex);
    }
#endif

    if (numElements == 0) {
        bool stillRunning = running;
        pthread_mutex_unlock(&data_mutex);
        return stillRunning ? -ETIMEDOUT : -EPERM;
    }

    element = dataBuffer[readPos];
    readPos = (readPos + 1) % BUF_SIZE;
    numElements -= 1;
    pthread_mutex_unlock(&data_mutex);

    // Do memcpy after mutex unlock to reduce execution time spent inside the
    // critical section
    memcpy(frame, &element, 8);

    return 0;
}

int codec_pushFrame(const uint8_t *frame, const bool blocking)
{
    if (running == false)
        return -EPERM;

    // Copy data to a temporary variable before mutex lock to reduce execution
    // time spent inside the critical section
    uint64_t element;
    memcpy(&element, frame, 8);

    // No space available and non-blocking call: return
    if ((numElements >= BUF_SIZE) && (blocking == false))
        return -EAGAIN;

    // Blocking call: wait until there is some free space (bounded on non-Miosix)
    pthread_mutex_lock(&data_mutex);
#ifndef _MIOSIX
    if ((numElements >= BUF_SIZE) && running) {
        struct timespec ts;
#ifdef __ZEPHYR__
        clock_gettime(CLOCK_MONOTONIC, &ts);
#else
        clock_gettime(CLOCK_REALTIME, &ts);
#endif
        ts.tv_nsec += 200000000L; /* 200 ms */
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec += 1;
            ts.tv_nsec -= 1000000000L;
        }
        while ((numElements >= BUF_SIZE) && running) {
            int wret = pthread_cond_timedwait(&wakeup_cond, &data_mutex, &ts);
            if (wret != 0)
                break;
        }
    }
#else
    while ((numElements >= BUF_SIZE) && running) {
        pthread_cond_wait(&wakeup_cond, &data_mutex);
    }
#endif

    if (running == false) {
        pthread_mutex_unlock(&data_mutex);
        return -EPERM;
    }
    if (numElements >= BUF_SIZE) {
        pthread_mutex_unlock(&data_mutex);
        return -ETIMEDOUT;
    }

    // There is free space, push data into the queue
    dataBuffer[writePos] = element;
    writePos = (writePos + 1) % BUF_SIZE;
    numElements += 1;

    pthread_mutex_unlock(&data_mutex);
    return 0;
}

static void *encodeFunc(void *arg)
{
    streamId iStream;
    pathId iPath = *((pathId *)arg);
    struct CODEC2 *codec2 = NULL;
    stream_sample_t *adcBuf = NULL;
    struct dcBlock dcBlock;
#if !defined(CONFIG_MIC_FIR)
    struct decimatorState decimator;
#elif defined(CONFIG_CODEC2_STACK_SECTION)
    // Not on the stack, codec2 needs most of it: 1.5 kB of filter
    static struct firDecimatorState decimator
        __attribute__((section(CONFIG_CODEC2_STACK_SECTION), aligned(4)));
#else
    static struct firDecimatorState decimator;
#endif

    codec2 = codec2_create(CODEC2_MODE_3200);
    if (codec2 == NULL)
        goto exit;

#ifdef CONFIG_CODEC2_STACK_SECTION
    // In that section, as the stack: the heap is kept for codec2_create()
    static stream_sample_t micBuf[DMA_BUF_SAMPLES * CONFIG_MIC_OVERSAMPLE]
        __attribute__((section(CONFIG_CODEC2_STACK_SECTION), aligned(4)));
    adcBuf = micBuf;
#else
    // Allocate on the heap, as the stack isn't big enough for oversampling
    // above 2 or so.
    adcBuf = malloc(DMA_BUF_SAMPLES * CONFIG_MIC_OVERSAMPLE
                    * sizeof(stream_sample_t));
    if (adcBuf == NULL)
        goto exit;
#endif

    iStream = audioStream_start(iPath, adcBuf,
                                DMA_BUF_SAMPLES * CONFIG_MIC_OVERSAMPLE,
                                8000 * CONFIG_MIC_OVERSAMPLE,
                                STREAM_INPUT | BUF_CIRC_DOUBLE);
    if (iStream < 0)
        goto exit;

    dsp_resetState(dcBlock);
#ifdef CONFIG_MIC_FIR
    dsp_firDecimatorInit(&decimator, CONFIG_MIC_OVERSAMPLE);
#else
    dsp_resetState(decimator);
#endif

    while (reqStop == false) {
        // Invalid audio path, quit
        if (audioPath_getStatus(iPath) != PATH_OPEN)
            break;

        dataBlock_t audio = inputStream_getData(iStream);
        if (audio.data == NULL || audio.len == 0)
            break;

        // Each inputStream_getData call returns exactly
        // CODEC2_FRAME_SAMPLES * CONFIG_MIC_OVERSAMPLE raw samples
        // (one half of the double-buffered DMA transfer).  Decimate
        // through a low-pass FIR (CONFIG_MIC_FIR) or by averaging each
        // group of CONFIG_MIC_OVERSAMPLE samples.
        size_t outIdx = 0;
        for (size_t i = 0; i < audio.len; i++) {
            int16_t sample = audio.data[i];

#ifdef CONFIG_MIC_FIR
            if (!dsp_firDecimator(&decimator, &sample))
                continue;
#elif CONFIG_MIC_OVERSAMPLE > 1
            if (!dsp_decimator(&decimator, &sample, CONFIG_MIC_OVERSAMPLE))
                continue;
#endif

            sample = dsp_dcBlockFilter(&dcBlock, sample);
            int32_t scaled = (int32_t)sample * CONFIG_MIC_GAIN;
#ifdef CONFIG_MIC_FIR
            // Peaks rounded off, not cut flat
            scaled = dsp_softClip(scaled);
#else
            if (scaled > 32767)
                scaled = 32767;
            else if (scaled < -32768)
                scaled = -32768;
#endif
            audio.data[outIdx++] = (int16_t)scaled;
        }

        // CODEC2 encodes 160 speech samples (20 ms), into 8 bytes: here we
        // write the new encoded data into a buffer of 16 bytes, writing the
        // first half and then the second one, sequentially.
        // Data ready flag is rised once all the 16 bytes contain new data.
        uint64_t frame = 0;
        codec2_encode(codec2, ((uint8_t *)&frame), audio.data);

        pthread_mutex_lock(&data_mutex);

        // If buffer is full erase the oldest frame
        if (numElements >= BUF_SIZE) {
            readPos = (readPos + 1) % BUF_SIZE;
        }

        dataBuffer[writePos] = frame;
        writePos = (writePos + 1) % BUF_SIZE;

        if (numElements == 0)
            pthread_cond_signal(&wakeup_cond);

        if (numElements < BUF_SIZE)
            numElements += 1;

        pthread_mutex_unlock(&data_mutex);
    }

    audioStream_terminate(iStream);

exit:
    if (codec2 != NULL)
        codec2_destroy(codec2);
#ifndef CONFIG_CODEC2_STACK_SECTION
    free(adcBuf);
#endif

    pthread_mutex_lock(&data_mutex);
    running = false;
    pthread_cond_broadcast(&wakeup_cond);
    pthread_mutex_unlock(&data_mutex);
    return NULL;
}

static void *decodeFunc(void *arg)
{
    streamId oStream;
    pathId oPath = *((pathId *)arg);
    int16_t audioBuf[DMA_BUF_SAMPLES];
    struct CODEC2 *codec2 = NULL;

    codec2 = codec2_create(CODEC2_MODE_3200);
    if (codec2 == NULL)
        goto exit;

    // Open output stream
    memset(audioBuf, 0x00, DMA_BUF_SAMPLES * sizeof(stream_sample_t));
    oStream = audioStream_start(oPath, audioBuf, DMA_BUF_SAMPLES, 8000,
                                STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (oStream < 0)
        goto exit;

    // Ensure that thread start is correctly synchronized with the output
    // stream to avoid having the decode function writing in a memory area
    // being read at the same time by the output stream system causing cracking
    // noises at speaker output. Behaviour observed on both Module17 and MD-UV380
    outputStream_sync(oStream, false);

    while (reqStop == false) {
        // Invalid path, quit
        if (audioPath_getStatus(oPath) != PATH_OPEN)
            break;

        // Try popping data from the queue
        uint64_t frame = 0;
        bool newData = false;

        pthread_mutex_lock(&data_mutex);

        if (numElements != 0) {
            frame = dataBuffer[readPos];
            readPos = (readPos + 1) % BUF_SIZE;
            if (numElements >= BUF_SIZE)
                pthread_cond_signal(&wakeup_cond);

            numElements -= 1;
            newData = true;
        }

        pthread_mutex_unlock(&data_mutex);

        stream_sample_t *audioBuf = outputStream_getIdleBuffer(oStream);
        if (audioBuf == NULL)
            break;

        if (newData) {
            codec2_decode(codec2, audioBuf, ((uint8_t *)&frame));
#ifdef CONFIG_REPLAY
            // M17 speech kept for the instant replay and the call history
            replay_record(OPMODE_M17, audioBuf, CODEC2_FRAME_SAMPLES);
#endif
#ifdef CONFIG_TETRA_CALLREC
            // And saved as received, with the calls of the other modes
            callRec_codec2((const uint8_t *)&frame);
#endif

#ifdef PLATFORM_MD3x0
            // Bump up volume a little bit, as on MD3x0 is quite low
            for (size_t i = 0; i < CODEC2_FRAME_SAMPLES; i++)
                audioBuf[i] *= 2;
#endif

        } else {
            memset(audioBuf, 0x00, CODEC2_FRAME_SAMPLES * sizeof(int16_t));
        }

        outputStream_sync(oStream, true);
    }

    // Stop stream and wait until its effective termination
    audioStream_stop(oStream);

exit:
    if (codec2 != NULL)
        codec2_destroy(codec2);

    pthread_mutex_lock(&data_mutex);
    running = false;
    pthread_cond_broadcast(&wakeup_cond);
    pthread_mutex_unlock(&data_mutex);
    return NULL;
}

static bool startThread(const pathId path, void *(*func)(void *))
{
    // Bad incoming path
    if (audioPath_getStatus(path) != PATH_OPEN)
        return false;

    // Handle access contention when starting the codec thread to ensure that
    // only one call at a time can effectively start the thread.
    pthread_mutex_lock(&init_mutex);
    if (running) {
        // Same path as before, path open, codec already running: all good.
        if (path == audioPath) {
            pthread_mutex_unlock(&init_mutex);
            return true;
        }

        // New path takes over the current one only if it has an higher priority
        // or the current one is closed/suspended.
        pathInfo_t newPath = audioPath_getInfo(path);
        pathInfo_t curPath = audioPath_getInfo(audioPath);
        if ((curPath.status == PATH_OPEN) && (curPath.prio >= newPath.prio)) {
            pthread_mutex_unlock(&init_mutex);
            return false;
        } else {
            stopThreadLocked();
        }
    } else if (threadCreated) {
        // Join any prior thread that exited on error before reusing its stack.
        stopThreadLocked();
    }

    running = true;
    audioPath = path;
    readPos = 0;
    writePos = 0;
    numElements = 0;
    reqStop = false;

    pthread_attr_init(&codecAttr);

#if defined(_MIOSIX)
    // Set stack size of CODEC2 thread to 16kB.
    pthread_attr_setstacksize(&codecAttr, CODEC2_THREAD_STKSIZE);

    // Set priority of CODEC2 thread to the maximum one, the same of RTX thread.
    struct sched_param param;
    param.sched_priority = THREAD_PRIO_HIGH;
    pthread_attr_setschedparam(&codecAttr, &param);
#elif defined(__ZEPHYR__) && defined(CONFIG_CODEC2_STACK_SECTION)
    // A fixed stack in that section (on the C62, PSRAM): taken from the heap
    // it left too little there for codec2_create()
    static uint8_t codec_thread_stack[CODEC2_THREAD_STKSIZE]
        __attribute__((section(CONFIG_CODEC2_STACK_SECTION), aligned(8)));
    pthread_attr_setstack(&codecAttr, codec_thread_stack,
                          CODEC2_THREAD_STKSIZE);
#elif defined(__ZEPHYR__)
    // Allocate and set the stack for CODEC2 thread
    void *codec_thread_stack = malloc(CODEC2_THREAD_STKSIZE * sizeof(uint8_t));
    if (codec_thread_stack == NULL) {
        running = false;
        pthread_mutex_unlock(&init_mutex);
        return false;
    }
    pthread_attr_setstack(&codecAttr, codec_thread_stack,
                          CODEC2_THREAD_STKSIZE);
#endif

    // Start thread (pthread_create returns positive errno on failure)
    int ret = pthread_create(&codecThread, &codecAttr, func, &audioPath);
    if (ret != 0) {
        running = false;
#if defined(__ZEPHYR__) && !defined(CONFIG_CODEC2_STACK_SECTION)
        free(codec_thread_stack);
#endif
        pthread_mutex_unlock(&init_mutex);
        return false;
    }

    threadCreated = true;
    pthread_mutex_unlock(&init_mutex);
    return true;
}

static void stopThreadLocked(void)
{
    reqStop = true;
    pthread_mutex_lock(&data_mutex);
    pthread_cond_broadcast(&wakeup_cond);
    pthread_mutex_unlock(&data_mutex);

    if (threadCreated) {
        pthread_join(codecThread, NULL);
        threadCreated = false;
#if defined(__ZEPHYR__) && !defined(CONFIG_CODEC2_STACK_SECTION)
        void *addr = NULL;
        size_t size = 0;

        pthread_attr_getstack(&codecAttr, &addr, &size);
        free(addr);
#endif
    }
    running = false;
}
