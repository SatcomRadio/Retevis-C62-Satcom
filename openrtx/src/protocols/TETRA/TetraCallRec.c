/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "hwconfig.h"
#include "protocols/TETRA/TetraCallRec.h"

#if defined(CONFIG_TETRA_CALLREC) && defined(CONFIG_TETRA_SPEECH)

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <openacelp.h>
#include "codec2.h"
#include "core/audio_path.h"
#include "core/replay.h"
#include "protocols/DMR/DmrSpeech.h"
#include "core/audio_stream.h"
#include "interfaces/delays.h"
#include "protocols/TETRA/TetraIds.h"
#include "protocols/TETRA/TetraStatus.h"

#define WRITER_STACK 2048
/* mbelib and Codec2 need more than the ACELP decoder: in PSRAM, as the
 * other big stacks */
#define PLAYER_STACK 32768
/* Frame slots read from the store at a time */
#define PLAY_CHUNK 33
/* Codec2 3200: samples of a frame, 20 ms */
#define C2_SAMPLES 160
/*
 * FM: 3-bit ADPCM at 8 kHz (a sign and a 2-bit magnitude per sample), so a
 * slot of 48 samples (6 ms) is 18 bytes
 */
#define FM_SLOT_SAMPLES (CALLSTORE_FRAME_BYTES * 8 / 3)
/* An FM over is saved on its own: a pause this long ends it */
#define FM_END_MS 1500

#ifdef CONFIG_TETRA_CALLREC_SECTION
#define CALLREC_MEMORY __attribute__((section(CONFIG_TETRA_CALLREC_SECTION)))
#else
#define CALLREC_MEMORY
#endif

/*
 * Two buffers: one records the call under way while the other, a call
 * over, is written to flash.
 */
static uint8_t
    frames[2][CALLREC_MAX_FRAMES * CALLSTORE_FRAME_BYTES] CALLREC_MEMORY;

static uint64_t playerStack[PLAYER_STACK / 8] CALLREC_MEMORY;

/* The other modes (under mutex) */
static struct replayTag tagNow; /* Who is talking */
static uint8_t recMode;         /* Mode of the call recording */
static uint8_t halfSlot[9];     /* A slot's first frame */
static bool halfFull;
static int16_t adpcmPred;       /* FM: the ADPCM coder's state */
static int8_t adpcmIndex;

static uint8_t fmSlot[CALLSTORE_FRAME_BYTES];
static unsigned fmFill; /* Samples in fmSlot */

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static volatile bool enabled;      /* TETRA calls saved */
static volatile uint8_t saveMode;  /* Of TETRA: enum callRecMode */
static volatile uint8_t saveModes; /* The others: bit (1 << mode) each */
static bool wanted(uint32_t dst);
static bool recording;             /* A call in buffer cur */
static unsigned cur;               /* Buffer recording */
static struct callStoreInfo info;  /* Of the call recording */
static uint16_t callId;            /* Of the call recording */
static long long lastFrame;        /* Tick of its last frame */
static long long firstFrame;       /* Tick of its first frame */
static long long pendingFirst;     /* Of the call to write */
/* Calls saved since power on, and when they started: for "5 min ago" */
#define SESSION_CALLS 64
static struct {
    uint32_t seq;
    long long tick;
} session[SESSION_CALLS];
static unsigned sessionNext;
static bool pending; /* Buffer !cur holds a call to write */
static struct callStoreInfo pendingInfo;
static volatile bool writing;

static pthread_t writer;
static bool writerUp;

/* Player */
static volatile uint32_t playSeq; /* Call asked for, 0: none */
static volatile uint8_t playReq;  /* Changes on each request */
static volatile bool playing;
static volatile uint32_t playingSeq;
static volatile uint16_t playedSec, lengthSec;
static pthread_t player;
static bool playerUp;
static oa_dec_t decoder;
static stream_sample_t pcm[2 * OA_FRAME_SAMPLES];
static uint8_t chunk[PLAY_CHUNK * CALLSTORE_FRAME_BYTES];

static void pack(uint8_t *out, const uint8_t *bits, uint8_t bfi)
{
    memset(out, 0, CALLSTORE_FRAME_BYTES);
    for (unsigned i = 0; i < OA_FRAME_BITS; i++) {
        if (bits[i])
            out[i / 8] |= (uint8_t)(1u << (i % 8));
    }
    if (bfi)
        out[CALLSTORE_FRAME_BYTES - 1] |= 0x80;
}

static uint8_t unpack(uint8_t *bits, const uint8_t *in)
{
    for (unsigned i = 0; i < OA_FRAME_BITS; i++)
        bits[i] = (in[i / 8] >> (i % 8)) & 1;
    return (in[CALLSTORE_FRAME_BYTES - 1] & 0x80) ? 1 : 0;
}

/** The call recording is over: hand it to the writer (under mutex) */
static void finish(void)
{
    if (recording && info.frames >= CALLREC_MIN_FRAMES && !pending) {
        pendingInfo = info;
        pendingFirst = firstFrame;
        pending = true;
        cur ^= 1;
    }
    recording = false;
}

static void addTalker(uint32_t talker)
{
    if (talker == 0)
        return;
    for (unsigned i = 0; i < CALLSTORE_TALKERS; i++) {
        if (info.talkers[i] == talker)
            return;
        if (info.talkers[i] == 0) {
            info.talkers[i] = talker;
            return;
        }
    }
}

void tetraCallRec_frame(const uint8_t *bits, uint8_t bfi)
{
    uint16_t id, la;
    uint32_t dst, talker;
    bool group;

    if (!enabled)
        return;

    bool known = tetraStatus_callNow(&id, &dst, &talker, &group, &la);
    long long now = getTick();

    pthread_mutex_lock(&mutex);
    bool another = recording
                && (recMode != OPMODE_TETRA || (known && id != callId)
                    || now - lastFrame > CALLREC_END_MS);
    if (another)
        finish();

    if (!recording) {
        if (pending || !wanted(dst)) {
            /* Both buffers busy, or a call not to keep */
            pthread_mutex_unlock(&mutex);
            return;
        }
        memset(&info, 0, sizeof(info));
        info.dst = dst;
        info.la = la;
        info.flags = (uint8_t)((OPMODE_TETRA << CALLSTORE_MODE_SHIFT)
                               | (group ? CALLSTORE_GROUP : 0));
        recMode = OPMODE_TETRA;
        bool local;
        if (tetraStatus_timeNow(&info.year, &info.dayOfYear, &info.secOfDay,
                                &local)) {
            if (local)
                info.flags |= CALLSTORE_LOCAL_TIME;
        } else {
            info.year = 0;
        }
        callId = id;
        firstFrame = now;
        recording = true;
    }

    if (info.dst == 0)
        info.dst = dst;
    addTalker(talker);
    if (info.frames < CALLREC_MAX_FRAMES) {
        pack(&frames[cur][info.frames * CALLSTORE_FRAME_BYTES], bits, bfi);
        info.frames++;
    }
    lastFrame = now;
    pthread_mutex_unlock(&mutex);
}

/* ---- The other modes: Codec2 3200 ---- */

/** An M17 callsign coded in base 40, as M17 sends it (0: none) */
static uint64_t callsignCode(const char *cs)
{
    static const char alphabet[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-/.";
    uint64_t code = 0;
    size_t len = strnlen(cs, 9);
    while (len > 0 && cs[len - 1] == ' ')
        len--;
    for (size_t i = len; i-- > 0;) {
        const char *at = strchr(alphabet, cs[i]);
        unsigned v = (at != NULL && cs[i] != '\0') ? (unsigned)(at - alphabet) :
                                                     0;
        code = code * 40 + v;
    }
    return code;
}

/** Whether calls of this mode are saved */
static bool modeSaved(uint8_t mode)
{
    return (saveModes & (1u << mode)) != 0;
}

/** Whether speech of this mode belongs to the call recording (mutex) */
static bool sameCall(uint8_t mode, const struct replayTag *t, long long now)
{
    uint32_t end = (mode == OPMODE_FM) ? FM_END_MS : CALLREC_END_MS;
    if (!recording || recMode != mode || now - lastFrame > end)
        return false;
    if (t->mode != mode)
        return true;
    switch (mode) {
        case OPMODE_FM:
            return info.dst == 0 || t->hz == 0 || t->hz == info.dst;
        case OPMODE_M17: {
            uint64_t src = callsignCode(t->from);
            uint64_t was = info.talkers[0] | ((uint64_t)info.talkers[1] << 32);
            return src == 0 || was == 0 || src == was;
        }
        default:
            return !t->ids || info.dst == 0 || t->dst == info.dst;
    }
}

/** What is known of a call, from its tag (mutex) */
static void nameCall(uint8_t mode, const struct replayTag *t)
{
    if (t->mode != mode)
        return;
    switch (mode) {
        case OPMODE_FM:
            if (info.dst == 0)
                info.dst = t->hz;
            break;
        case OPMODE_M17:
            if (info.talkers[0] == 0 && info.talkers[1] == 0) {
                uint64_t src = callsignCode(t->from);
                uint64_t dst = callsignCode(t->to);
                info.talkers[0] = (uint32_t)src;
                info.talkers[1] = (uint32_t)(src >> 32);
                info.dst = (uint32_t)dst;
                info.la = (uint16_t)(dst >> 32);
            }
            break;
        default:
            if (t->ids) {
                if (info.dst == 0) {
                    info.dst = t->dst;
                    if (t->group)
                        info.flags |= CALLSTORE_GROUP;
                }
                addTalker(t->src);
            }
            break;
    }
}

/**
 * Speech of a mode arrives (mutex): the call recording goes on, or another
 * starts. @return false if it cannot be kept (both buffers busy).
 */
static bool callFor(uint8_t mode)
{
    long long now = getTick();
    struct replayTag t = tagNow;

    if (recording && !sameCall(mode, &t, now))
        finish();
    if (!recording) {
        if (pending)
            return false;
        memset(&info, 0, sizeof(info));
        info.flags = (uint8_t)(mode << CALLSTORE_MODE_SHIFT);
        bool local;
        if (tetraStatus_timeNow(&info.year, &info.dayOfYear, &info.secOfDay,
                                &local)) {
            if (local)
                info.flags |= CALLSTORE_LOCAL_TIME;
        } else {
            info.year = 0;
        }
        recMode = mode;
        firstFrame = now;
        halfFull = false;
        fmFill = 0;
        adpcmPred = 0;
        adpcmIndex = 0;
        recording = true;
    }
    nameCall(mode, &t);
    lastFrame = now;
    return true;
}

/** Add a full slot to the call recording (mutex) */
static void addSlot(const uint8_t *slot)
{
    if (info.frames < CALLREC_MAX_FRAMES) {
        memcpy(&frames[cur][info.frames * CALLSTORE_FRAME_BYTES], slot,
               CALLSTORE_FRAME_BYTES);
        info.frames++;
    }
}

/**
 * A coded frame of a mode's call (mutex): two make a slot, the first at 0,
 * the second at `second`.
 */
static void codedFrame(uint8_t mode, const uint8_t *frame, size_t len,
                       size_t second)
{
    if (!callFor(mode))
        return;
    if (!halfFull) {
        memcpy(halfSlot, frame, len);
        halfFull = true;
        return;
    }
    halfFull = false;
    uint8_t slot[CALLSTORE_FRAME_BYTES];
    memset(slot, 0, sizeof(slot));
    memcpy(slot, halfSlot, len);
    memcpy(slot + second, frame, len);
    addSlot(slot);
}

void callRec_codec2(const uint8_t *frame)
{
    if (!modeSaved(OPMODE_M17))
        return;
    pthread_mutex_lock(&mutex);
    codedFrame(OPMODE_M17, frame, CALLSTORE_CODEC2_BYTES,
               CALLSTORE_CODEC2_BYTES);
    pthread_mutex_unlock(&mutex);
}

void callRec_ambe(uint8_t mode, const char *ambeD)
{
    if ((mode != OPMODE_DMR && mode != OPMODE_NXDN) || !modeSaved(mode))
        return;
    uint8_t packed[CALLSTORE_AMBE_BYTES];
    memset(packed, 0, sizeof(packed));
    for (unsigned i = 0; i < CALLSTORE_AMBE_BITS; i++)
        if (ambeD[i] & 1)
            packed[i / 8] |= (uint8_t)(0x80 >> (i % 8));
    pthread_mutex_lock(&mutex);
    codedFrame(mode, packed, CALLSTORE_AMBE_BYTES, 9);
    pthread_mutex_unlock(&mutex);
}

void callRec_tag(const struct replayTag *tag)
{
    pthread_mutex_lock(&mutex);
    tagNow = *tag;
    pthread_mutex_unlock(&mutex);
}

/* IMA ADPCM (Interactive Multimedia Association, 1992) */
static const int16_t adpcmStep[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,
    19,    21,    23,    25,    28,    31,    34,    37,    41,    45,
    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
    130,   143,   157,   173,   190,   209,   230,   253,   279,   307,
    337,   371,   408,   449,   494,   544,   598,   658,   724,   796,
    876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
    2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,
    5894,  6484,  7132,  7845,  8630,  9493,  10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};
/* 3-bit: the magnitude's step, and how the step index moves with it */
static const int8_t adpcmIndexStep[4] = { -1, -1, 2, 4 };

/**
 * One 3-bit ADPCM code: the sample predicted from it, the state moved on.
 * The sign is bit 2; the magnitude m (bits 1 and 0) adds (2m+1)/4 of the
 * step.
 */
static int16_t adpcmStepState(uint8_t code, int16_t *pred, int8_t *index)
{
    int32_t step = adpcmStep[*index];
    uint32_t m = code & 3;
    int32_t diff = ((2 * m + 1) * step) >> 2;
    int32_t p = *pred + ((code & 4) ? -diff : diff);
    if (p > 32767)
        p = 32767;
    if (p < -32768)
        p = -32768;
    *pred = (int16_t)p;
    int idx = *index + adpcmIndexStep[m];
    *index = (int8_t)((idx < 0) ? 0 : (idx > 88) ? 88 : idx);
    return *pred;
}

static uint8_t adpcmEncode(int16_t sample, int16_t *pred, int8_t *index)
{
    int32_t step = adpcmStep[*index];
    int32_t diff = sample - *pred;
    uint8_t code = 0;
    if (diff < 0) {
        code = 4;
        diff = -diff;
    }
    /* Nearest magnitude: 0.25, 0.75, 1.25, 1.75 of a step */
    uint32_t m = (uint32_t)(2 * diff) / (uint32_t)step;
    if (m > 3)
        m = 3;
    code |= (uint8_t)m;
    adpcmStepState(code, pred, index); /* The decoder's state, followed */
    return code;
}

void callRec_pcm(uint8_t mode, const int16_t *pcm, size_t n)
{
    /* Only FM: DMR and NXDN hand their decoded bits over (callRec_ambe()),
     * M17 its Codec2 frames, TETRA its ACELP frames */
    if (mode != OPMODE_FM || !modeSaved(OPMODE_FM) || n == 0)
        return;
    pthread_mutex_lock(&mutex);
    if (callFor(OPMODE_FM)) {
        for (size_t i = 0; i < n; i++) {
            uint8_t code = adpcmEncode(pcm[i], &adpcmPred, &adpcmIndex);
            if (fmFill == 0)
                memset(fmSlot, 0, sizeof(fmSlot));
            /* The 3 bits, most significant first */
            for (unsigned b = 0; b < 3; b++) {
                unsigned bit = fmFill * 3 + b;
                if ((code >> (2 - b)) & 1)
                    fmSlot[bit / 8] |= (uint8_t)(0x80 >> (bit % 8));
            }
            if (++fmFill == FM_SLOT_SAMPLES) {
                addSlot(fmSlot);
                fmFill = 0;
            }
        }
    }
    pthread_mutex_unlock(&mutex);
}

static void *writeCalls(void *arg)
{
    (void)arg;

    for (;;) {
        pthread_mutex_lock(&mutex);
        uint32_t endMs = (recMode == OPMODE_FM) ? FM_END_MS : CALLREC_END_MS;
        if (recording && getTick() - lastFrame > endMs)
            finish();
        bool work = pending;
        struct callStoreInfo saving = pendingInfo;
        unsigned buf = cur ^ 1;
        writing = work;
        pthread_mutex_unlock(&mutex);

        if (work) {
            int ret = callStore_save(&saving, frames[buf]);
            pthread_mutex_lock(&mutex);
            if (ret == 0) {
                session[sessionNext % SESSION_CALLS].seq = saving.seq;
                session[sessionNext % SESSION_CALLS].tick = pendingFirst;
                sessionNext++;
            }
            pending = false;
            writing = false;
            pthread_mutex_unlock(&mutex);
        } else {
            sleepFor(0, 500);
        }
    }
    return NULL;
}

/** Start a thread with a stack of its own */
static bool spawn(pthread_t *t, size_t size, void *(*fn)(void *))
{
    pthread_attr_t attr;

    pthread_attr_init(&attr);
#ifdef __ZEPHYR__
    void *stack = malloc(size);
    if (stack == NULL)
        return false;
    pthread_attr_setstack(&attr, stack, size);
#else
    pthread_attr_setstacksize(&attr, size);
#endif
    bool ok = pthread_create(t, &attr, fn, NULL) == 0;
#ifdef __ZEPHYR__
    if (!ok)
        free(stack);
#endif
    return ok;
}

/** Start a thread on a stack given */
static bool spawnOn(pthread_t *t, void *stack, size_t size, void *(*fn)(void *))
{
    pthread_attr_t attr;

    pthread_attr_init(&attr);
#ifdef __ZEPHYR__
    pthread_attr_setstack(&attr, stack, size);
#else
    (void)stack;
    pthread_attr_setstacksize(&attr, size);
#endif
    return pthread_create(t, &attr, fn, NULL) == 0;
}

void tetraCallRec_enable(uint8_t mode)
{
    bool on = mode != CALLREC_OFF && mode < CALLREC_MODES;
    if (on && !writerUp)
        writerUp = spawn(&writer, WRITER_STACK, writeCalls);
    saveMode = on ? mode : CALLREC_OFF;
    enabled = on && writerUp;
}

void callRec_saveModes(uint8_t modes)
{
    if (modes != 0 && !writerUp)
        writerUp = spawn(&writer, WRITER_STACK, writeCalls);
    saveModes = writerUp ? modes : 0;
}

/** Whether a call to this talkgroup is to be saved, by the mode */
static bool wanted(uint32_t dst)
{
    switch (saveMode) {
        case CALLREC_ALL:
            return true;
        case CALLREC_MARKED:
            return dst != 0 && (tetraIds_isSaved(dst) || tetraIds_isAlarm(dst));
        case CALLREC_FILTER:
            return dst != 0
                && (tetraIds_inFilter(dst, tetraIds_selectedFilter())
                    || tetraIds_isAlarm(dst));
        default:
            return false;
    }
}

bool tetraCallRec_heardAt(uint32_t seq, long long *tick)
{
    bool found = false;

    pthread_mutex_lock(&mutex);
    for (unsigned i = 0; i < SESSION_CALLS && i < sessionNext; i++) {
        if (session[i].seq == seq) {
            *tick = session[i].tick;
            found = true;
        }
    }
    pthread_mutex_unlock(&mutex);
    return found;
}

bool tetraCallRec_busy(void)
{
    return recording || writing;
}

/** Play one saved call, until its end, a new request or a call heard */
static void playCall(uint32_t seq, uint8_t req)
{
    struct callStoreInfo ci;
    uint32_t total = 0;

    for (uint16_t n = 0; callStore_info(n, &ci); n++) {
        if (ci.seq == seq) {
            total = ci.frames;
            break;
        }
    }
    if (total == 0)
        return;
    uint8_t mode = callStore_mode(&ci);
    uint32_t slotUs = callStore_slotUs(mode);
    bool ambe = (mode == OPMODE_DMR) || (mode == OPMODE_NXDN);
    struct CODEC2 *c2 = NULL;
    if (mode == OPMODE_M17) {
        c2 = codec2_create(CODEC2_MODE_3200);
        if (c2 == NULL)
            return;
    }
    if (ambe)
        dmrSpeech_replayStart();
    int16_t pred = 0; /* FM: the ADPCM decoder */
    int8_t index = 0;

    stream_sample_t *fmOut = NULL;
    unsigned fmPos = 0;

    /*
     * Above the received audio: a live call does not cut the playback off,
     * it is only shown and logged meanwhile
     */
    pathId path = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_PROMPT);
    if (audioPath_getStatus(path) != PATH_OPEN) {
        audioPath_release(path);
        if (c2 != NULL)
            codec2_destroy(c2);
        return;
    }
    /* Half the buffer a frame: 240 samples of ACELP, 160 of the others */
    size_t half = (mode == OPMODE_TETRA) ? OA_FRAME_SAMPLES : C2_SAMPLES;
    memset(pcm, 0, sizeof(pcm));
    streamId stream = audioStream_start(path, pcm, 2 * half, 8000,
                                        STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (stream < 0) {
        audioPath_release(path);
        if (c2 != NULL)
            codec2_destroy(c2);
        return;
    }

    oa_dec_init(&decoder, &oa_tables_tetra);
    playingSeq = seq;
    lengthSec = (uint16_t)((uint64_t)total * slotUs / 1000000);
    playedSec = 0;
    playing = true;
    outputStream_sync(stream, false);

    uint8_t bits[OA_FRAME_BITS];
    uint32_t pos = 0;
    while (pos < total && playReq == req && playSeq == seq
           && audioPath_getStatus(path) == PATH_OPEN) {
        int got = callStore_read(seq, pos, chunk, PLAY_CHUNK);
        if (got <= 0)
            break;
        for (int i = 0; i < got && playReq == req; i++) {
            const uint8_t *slot = &chunk[i * CALLSTORE_FRAME_BYTES];
            if (mode == OPMODE_TETRA) {
                stream_sample_t *out = outputStream_getIdleBuffer(stream);
                if (out == NULL)
                    break;
                uint8_t bfi = unpack(bits, slot);
                oa_dec_frame(&decoder, bits, bfi, out);
                outputStream_sync(stream, true);
                continue;
            }
            if (mode == OPMODE_FM) {
                /* 48 ADPCM samples, into buffers of 160 */
                for (unsigned k = 0; k < FM_SLOT_SAMPLES; k++) {
                    if (fmOut == NULL) {
                        fmOut = outputStream_getIdleBuffer(stream);
                        if (fmOut == NULL)
                            break;
                        fmPos = 0;
                    }
                    uint8_t code = 0;
                    for (unsigned b = 0; b < 3; b++) {
                        unsigned bit = k * 3 + b;
                        code =
                            (uint8_t)((code << 1)
                                      | ((slot[bit / 8] >> (7 - bit % 8)) & 1));
                    }
                    fmOut[fmPos++] = adpcmStepState(code, &pred, &index);
                    if (fmPos == C2_SAMPLES) {
                        outputStream_sync(stream, true);
                        fmOut = NULL;
                    }
                }
                continue;
            }
            /* Two frames: AMBE+2 bits, or Codec2 */
            for (unsigned f = 0; f < 2; f++) {
                stream_sample_t *out = outputStream_getIdleBuffer(stream);
                if (out == NULL)
                    break;
                if (ambe) {
                    char bits[CALLSTORE_AMBE_BITS];
                    const uint8_t *p = slot + f * 9;
                    for (unsigned b = 0; b < CALLSTORE_AMBE_BITS; b++)
                        bits[b] = (char)((p[b / 8] >> (7 - b % 8)) & 1);
                    dmrSpeech_replayFrame(bits, out);
                } else {
                    codec2_decode(c2, out, slot + f * CALLSTORE_CODEC2_BYTES);
                }
                outputStream_sync(stream, true);
            }
        }
        pos += (uint32_t)got;
        playedSec = (uint16_t)((uint64_t)pos * slotUs / 1000000);
    }

    audioStream_stop(stream);
    audioPath_release(path);
    if (c2 != NULL)
        codec2_destroy(c2);
    playing = false;
}

static void *playCalls(void *arg)
{
    (void)arg;
    uint8_t done = 0;

    for (;;) {
        uint8_t req = playReq;
        uint32_t seq = playSeq;
        if (req != done && seq != 0) {
            done = req;
            playCall(seq, req);
            if (playReq == req)
                playSeq = 0;
        } else {
            sleepFor(0, 20);
        }
    }
    return NULL;
}

void tetraCallRec_play(uint32_t seq)
{
    if (!playerUp)
        playerUp = spawnOn(&player, playerStack, sizeof(playerStack),
                           playCalls);
    playSeq = seq;
    playReq++;
}

void tetraCallRec_stop(void)
{
    playSeq = 0;
    playReq++;
}

bool tetraCallRec_playing(uint32_t *seq, uint16_t *played, uint16_t *length)
{
    *seq = playingSeq;
    *played = playedSec;
    *length = lengthSec;
    return playing;
}

#endif /* CONFIG_TETRA_CALLREC && CONFIG_TETRA_SPEECH */
