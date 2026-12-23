/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <math.h>
#include <string.h>
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/crc.h>
#include <csk6_cm33/include/cache.h>
#include <lsf.h>
#include "core/factory_nr.h"
#include "core/rx_nr.h"
#include "core/rx_nr_fir.h"
#include "factory_nr_c62.h"

/* platform.c */
extern int c62_dspResult;

/* The DSP's program is under 0x72000 bytes. The rest of its 1 MB partition is
 * free, and has the data if it was flashed with it (nr_image.py). */
#define IMAGE_ADDR                             \
    (DT_REG_ADDR(DT_CHOSEN(zephyr_flash)) +    \
     DT_REG_ADDR(DT_CHOSEN(lsf_dsp_firmware)) + 0x72000)
#define IMAGE_MAX (0x100000 - 0x72000)
#define IMAGE_MAGIC 0x31524e46 /* "FNR1" */

struct image {
    uint32_t magic;
    uint32_t size; /* Of all that follows this header */
    uint32_t crc;  /* And its CRC-32 */
    uint32_t addon, addonSize;
    uint32_t net, netSize;
    uint32_t tables, tablesSize;
};

/*
 * The top of the DSP's 2 MB of PSRAM, which its heap, growing from the end of
 * its program, does not reach: nr_dsp.c checks that. It has these addresses
 * too, and nr_addon.py that of the add-on.
 */
#define NET_ADDR 0x30170000
#define NET_MAX 0x80000
#define INPUT_ADDR 0x301f0000
#define ADDON_ADDR 0x301f4000
#define ADDON_MAX 0x8000
BUILD_ASSERT(NET_ADDR + NET_MAX <= INPUT_ADDR);
BUILD_ASSERT(INPUT_ADDR + FACNR_IN + 256 <= ADDON_ADDR);
BUILD_ASSERT(FACNR_IN % 256 == 0);

/* The end of the DSP's heap, as its program keeps it, and where it is too
 * close to the network */
#define HEAP_END (*(volatile uint32_t *)0x300802b4)
#define HEAP_LIMIT 0x60150000

/* Where the DSP leaves the network's result, in its fast memory */
#define RESULT_ADDR (0x28000000 + 0x4e300)

/* DSP services and what is set of each, as in LISTENAI's SDK */
#define THINKER_SERVICE 1
#define THINKER_INPUT 0
#define THINKER_OUTPUT 1
#define THINKER_MODEL 2
#define WASM_SERVICE 2
#define WASM_APP 0

/* All of them, in order: the library halts on a list with a gap */
static LsfPropertyConfig thinkerProps[] = {
    { .property_id = THINKER_INPUT,
      .flag = LSF_PROPERTY_FLAG_SYNC | LSF_PROPERTY_FLAG_SET_ONLY,
      .type = LSF_PROPERTY_TYPE_PTR },
    { .property_id = THINKER_OUTPUT,
      .flag = LSF_PROPERTY_FLAG_SYNC | LSF_PROPERTY_FLAG_GET_ONLY,
      .type = LSF_PROPERTY_TYPE_PTR },
    { .property_id = THINKER_MODEL,
      .flag = LSF_PROPERTY_FLAG_SYNC | LSF_PROPERTY_FLAG_SET_ONLY,
      .type = LSF_PROPERTY_TYPE_PTR },
};
static LsfPropertyConfig wasmProps[] = {
    { .property_id = WASM_APP,
      .flag = LSF_PROPERTY_FLAG_SYNC | LSF_PROPERTY_FLAG_SET_ONLY,
      .type = LSF_PROPERTY_TYPE_PTR },
};

/* Loading, the thread shares the time with the screen's, so that nothing can
 * stop it; at work it comes right after the audio worker */
#define PRIORITY_LOAD K_LOWEST_APPLICATION_THREAD_PRIO
#define PRIORITY_WORK K_PRIO_PREEMPT(6)

#define PSRAM __attribute__((section(".psram_section")))
static K_THREAD_STACK_DEFINE(stack, 4096);
static struct k_thread thread;
static K_SEM_DEFINE(work, 0, K_SEM_MAX_LIMIT);
static struct facNrStatus status;
static bool started;

/* Sound at 16 kHz, a step to a block. The audio worker fills blocks[put] and
 * the thread takes blocks[take]; the count of both only goes up. */
#define BLOCKS 3
#define OUT_SIZE (4 * FACNR_STEP) /* A power of 2 */
#define DECIMATE 3
#define IN_TAPS RX_NR_FIR_TAPS
#define OUT_TAPS DIV_ROUND_UP(RX_NR_FIR_TAPS, DECIMATE)
/* Silence before the first result, for the next ones to be this much later */
#define MARGIN 160
/* Too slow: off until it is reset, if more than one step in LATE_COST is
 * dropped, LATE_MAX at most in a short time */
#define LATE_COST 16
#define LATE_MAX (4 * LATE_COST)

static float blocks[BLOCKS][FACNR_STEP] PSRAM;
static uint32_t blockRun[BLOCKS]; /* The reset each belongs to */
static volatile uint32_t put, take;
static float out[OUT_SIZE] PSRAM;
static volatile uint32_t outPut, outTake;
static volatile uint32_t run; /* Resets */
static struct k_spinlock lock;

/* Of the audio worker */
static struct {
    float inHist[2 * IN_TAPS]; /* Newest first, twice over */
    float outHist[2 * OUT_TAPS];
    uint8_t inPos, outPos, phase;
    uint16_t fill;
    uint16_t late; /* Up by LATE_COST each step lost, down by 1 if not */
    uint16_t wait; /* Of MARGIN */
    bool playing;
} at;

bool c62_facNrPresent(void)
{
    const struct image *im = (const struct image *)IMAGE_ADDR;

    return c62_dspResult == 0 && im->magic == IMAGE_MAGIC
        && im->size <= IMAGE_MAX - sizeof(*im) && im->netSize <= NET_MAX
        && im->addonSize <= ADDON_MAX && im->tablesSize == FACNR_TABLES;
}

/** Hand memory to a DSP service and wait for its answer */
static int32_t give(int service, int property, uint32_t addr, uint32_t size)
{
    LsfVariant var;

    LsfVariant_init(&var);
    var.variant_type = type_pointer;
    var.u.pointer.pAddr = (void *)addr;
    var.u.pointer.size = size;
    return lsf_set(service, property, &var);
}

static void copy(uint32_t to, const void *from, size_t size)
{
    memcpy((void *)to, from, size);
    dcache_clean_range(to, to + size);
}

/** @return 0, or what failed: 1 to 9 << 20 are of nr_dsp.c */
static int32_t load(void)
{
    const struct image *im = (const struct image *)IMAGE_ADDR;
    const uint8_t *base = (const uint8_t *)im;

    if (crc32_ieee(base + sizeof(*im), im->size) != im->crc)
        return 0x10 << 20;

    /* Where the DSP's heap ends, if what is read there can be that */
    uint32_t line = (uint32_t)&HEAP_END & ~31u;
    dcache_invalidate_range(line, line + 32);
    uint32_t end = HEAP_END;
    if (end > HEAP_LIMIT && end <= 0x60400000)
        return 0x11 << 20;

    lsf_import_properties(THINKER_SERVICE, thinkerProps,
                          ARRAY_SIZE(thinkerProps));
    lsf_import_properties(WASM_SERVICE, wasmProps, ARRAY_SIZE(wasmProps));
    copy(NET_ADDR, base + im->net, im->netSize);
    copy(ADDON_ADDR, base + im->addon, im->addonSize);
    facNr_init(base + im->tables);
    if (give(WASM_SERVICE, WASM_APP, ADDON_ADDR, im->addonSize) != 0)
        return 0x12 << 20;
    return give(THINKER_SERVICE, THINKER_MODEL, NET_ADDR, im->netSize);
}

/** The step in blocks[n], and its result to out if it is still wanted */
static int32_t step(unsigned int n, bool first)
{
    static float pcm[FACNR_STEP] PSRAM;
    static int8_t result[FACNR_OUT] PSRAM;
    uint32_t from = k_cycle_get_32();

    if (first)
        facNr_reset();
    facNr_before(blocks[n], (int8_t *)INPUT_ADDR);
    dcache_clean_range(INPUT_ADDR, INPUT_ADDR + FACNR_IN);

    uint32_t dsp = k_cycle_get_32();
    int32_t ret = give(THINKER_SERVICE, THINKER_INPUT, INPUT_ADDR,
                       FACNR_IN | (first ? 1 : 0));
    if (ret != 0)
        return ret;
    dsp = k_cyc_to_us_floor32(k_cycle_get_32() - dsp);

    dcache_invalidate_range(RESULT_ADDR, RESULT_ADDR + FACNR_OUT);
    memcpy(result, (const void *)RESULT_ADDR, FACNR_OUT);
    facNr_after(result, pcm);

    k_spinlock_key_t key = k_spin_lock(&lock);
    if (blockRun[n] == run && outPut - outTake <= OUT_SIZE - FACNR_STEP) {
        uint32_t to = outPut;
        for (unsigned int i = 0; i < FACNR_STEP; i++)
            out[(to + i) % OUT_SIZE] = pcm[i];
        outPut = to + FACNR_STEP;
    }
    k_spin_unlock(&lock, key);

    uint32_t us = k_cyc_to_us_floor32(k_cycle_get_32() - from);
    status.dspUs += ((int32_t)dsp - (int32_t)status.dspUs) / 8;
    if (status.steps == 0)
        status.dspUs = dsp;
    status.totalUs = MAX(status.totalUs, us);
    status.steps++;
    return 0;
}

static void worker(void *a, void *b, void *c)
{
    (void)a;
    (void)b;
    (void)c;

    int32_t ret = load();
    if (ret != 0) {
        status.error = ret;
        status.state = FACNR_FAILED;
        return;
    }
    status.state = FACNR_READY;
    k_thread_priority_set(k_current_get(), PRIORITY_WORK);

    uint32_t last = run - 1;
    for (;;) {
        k_sem_take(&work, K_FOREVER);
        if (take == put)
            continue;
        unsigned int n = take % BLOCKS;
        /* A block of before the last reset is of no use */
        if (blockRun[n] == run) {
            ret = step(n, blockRun[n] != last);
            last = blockRun[n];
            if (ret != 0) {
                status.error = ret;
                status.state = FACNR_FAILED;
                return;
            }
        }
        take++;
    }
}

void c62_facNrLoad(void)
{
    if (started || !c62_facNrPresent())
        return;
    started = true;
    status.state = FACNR_LOADING;
    k_thread_create(&thread, stack, K_THREAD_STACK_SIZEOF(stack), worker, NULL,
                    NULL, NULL, PRIORITY_LOAD, 0, K_NO_WAIT);
    k_thread_name_set(&thread, "factory_nr");
}

void c62_facNrStatus(struct facNrStatus *s)
{
    *s = status;
    if (!started)
        s->state = c62_facNrPresent() ? FACNR_IDLE : FACNR_ABSENT;
}

void c62_facNrReset(void)
{
    k_spinlock_key_t key = k_spin_lock(&lock);
    run++;
    outTake = outPut;
    k_spin_unlock(&lock, key);
    memset(&at, 0, sizeof(at));
}

/** The next sample at 16 kHz of what was cleaned, or silence */
static float nextOut(void)
{
    uint32_t ready = outPut - outTake;

    if (!at.playing) {
        if (ready < FACNR_STEP)
            return 0.0f;
        if (++at.wait < MARGIN)
            return 0.0f;
        at.wait = 0;
        at.playing = true;
    }
    if (ready == 0) {
        at.playing = false;
        return 0.0f;
    }
    float v = out[outTake % OUT_SIZE];
    outTake++;
    return v;
}

/** Take a sample at 16 kHz */
static void nextIn(float v)
{
    if (at.fill == 0 && put - take >= BLOCKS) {
        /* No room: this step is lost */
        at.fill = FACNR_STEP + 1;
        at.late += LATE_COST;
        status.late++;
    }
    if (at.fill > FACNR_STEP) {
        if (++at.fill > 2 * FACNR_STEP)
            at.fill = 0;
        return;
    }
    blocks[put % BLOCKS][at.fill] = v;
    if (++at.fill == FACNR_STEP) {
        at.fill = 0;
        if (at.late > 0)
            at.late--;
        blockRun[put % BLOCKS] = run;
        compiler_barrier();
        put++;
        k_sem_give(&work);
    }
}

bool c62_facNrProcess(int16_t *samples, size_t count, size_t stride)
{
    if (status.state != FACNR_READY || at.late >= LATE_MAX)
        return false;

    for (size_t n = 0; n < count; n++) {
        int16_t *s = &samples[n * stride];

        at.inPos = (at.inPos == 0) ? IN_TAPS - 1 : at.inPos - 1;
        at.inHist[at.inPos] = at.inHist[at.inPos + IN_TAPS] =
            (float)*s / 32768.0f;
        if (at.phase == 0) {
            const float *x = &at.inHist[at.inPos];
            float y = 0.0f;
            for (unsigned int i = 0; i < IN_TAPS; i++)
                y += x[i] * rxNr_fir[i];
            nextIn(y);
            at.outPos = (at.outPos == 0) ? OUT_TAPS - 1 : at.outPos - 1;
            at.outHist[at.outPos] = at.outHist[at.outPos + OUT_TAPS] =
                nextOut();
        }

        const float *h = &at.outHist[at.outPos];
        float y = 0.0f;
        for (unsigned int i = at.phase; i < IN_TAPS; i += DECIMATE)
            y += *h++ * rxNr_fir[i];
        y *= DECIMATE * 32768.0f;
        at.phase = (at.phase + 1) % DECIMATE;
        *s = (y > 32767.0f)  ? 32767
           : (y < -32768.0f) ? -32768
                             : (int16_t)lroundf(y);
    }
    return true;
}
