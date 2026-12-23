/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The part of the factory noise reduction that runs on the C62's DSP, inside
 * its program: it loads the network in LISTENAI's thinker engine, runs it a
 * step at a time and keeps what it remembers from one to the next. The main
 * processor does the rest (platform/targets/c62/factory_nr_c62.c).
 *
 * The DSP's program has a WebAssembly runtime for additions like this, but
 * without its interpreter: it takes only code compiled ahead of time, for the
 * Xtensa. So this is plain machine code, linked at the one address the main
 * processor loads it at. nr_addon.py wraps it in that runtime's file format.
 * It calls the engine where it is in that one DSP program, after checking
 * that it is that program.
 */

#include <stddef.h>
#include <stdint.h>
#include "nr_tables.h" /* Made by nr_addon.py: sigmoid and tanh */

/* Memory, as factory_nr_c62.c has it */
#define NETWORK_AT 0x60170000

/* The engine's own fast memory. The network's layers use it up to
 * SHARED_END; what follows was laid out in it by nr_image.py */
#define ENGINE_RAM 0x5fe00000
#define ENGINE_RAM_SIZE (79 << 13)
#define HISTORY_AT (ENGINE_RAM + 0x79e00)

#define BLOCKS_MAX 10

struct block {
    uint32_t size;
    uint8_t dev, kind;
    uint64_t at;
};

struct data {
    uint32_t at;
    uint16_t dev, type;
    uint16_t zero;
    uint32_t scale; /* A float's bits: no need of its registers */
    uint32_t ndim;
    uint32_t dim[7];
};

struct tensor {
    uint8_t dev, kind;
    uint16_t type;
    int32_t memory;
    float scale;
    int32_t zero;
    uint32_t ndim;
    uint32_t dim[7];
    uint64_t at;
    uint64_t rest;
};

_Static_assert(sizeof(struct block) == 16, "tMemory of the engine");
_Static_assert(sizeof(struct data) == 48, "tData of the engine");
_Static_assert(sizeof(struct tensor) == 64, "tTensor of the engine");

/* How the engine knows a kind of layer */
struct layer {
    const char *(*name)(void);
    const char *(*group)(void);
    int32_t (*init)(void *, struct tensor **, int32_t, void *);
    int32_t (*fini)(void *, struct tensor **, int32_t);
    int32_t (*forward)(void *, struct tensor **, int32_t, void *);
};

#ifndef NR_HOST
/* Functions of the DSP program */
#define FN(at, type) ((type)(at))
#define INITIALIZE FN(0x6002bdd8, int32_t(*)(void))
#define MEMORY_PLAN \
    FN(0x6002be00, int32_t(*)(struct block *, int32_t *, uint32_t, uint64_t))
#define MODEL_INIT                                                        \
    FN(0x6002c0ec, int32_t(*)(uint64_t *, uint32_t, uint64_t,             \
                              struct block *, int32_t))
#define CREATE_EXECUTOR \
    FN(0x6002c90c, int32_t(*)(uint64_t, uint64_t *, struct block *, int32_t))
#define SET_INPUT FN(0x6002ceb0, int32_t(*)(uint64_t, int32_t, struct data *))
#define FORWARD FN(0x6002d050, int32_t(*)(uint64_t))
#define MALLOC FN(0x60053680, void *(*)(uint32_t))
#define MEMSET FN(0x6005c5f4, void *(*)(void *, int, uint32_t))
#define MEMCPY FN(0x6005c4a0, void *(*)(void *, const void *, uint32_t))
/* Wait for the weights of this layer, and start fetching the next one's */
#define NEXT_WEIGHTS FN(0x6002d4dc, void (*)(void *, int32_t))
/* Matrix product by the NPU: a (rows, n) by b (n, columns), 8 bits, to 32 */
#define PRODUCT                                                           \
    FN(0x60040718, int32_t(*)(const int8_t *, const int8_t *, int32_t *,  \
                              int32_t, int32_t, int32_t, int32_t))

/* The sum of the program's code that is called here, and around it */
static int rightProgram(void)
{
    static const uint32_t parts[][2] = { PROGRAM_PARTS };
    uint32_t sum = 0;

    for (uint32_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++)
        for (uint32_t *p = (uint32_t *)parts[i][0];
             p < (uint32_t *)parts[i][1]; p++)
            sum = (sum << 5 | sum >> 27) ^ *p;
    return sum == PROGRAM_SUM;
}

/* Handles are the inverted addresses of what they stand for */
static struct layer **layersOf(uint64_t model)
{
    return *(struct layer ***)(~(uint32_t)model + 44);
}
#endif

/* The kinds of layer in the network file that are done here. The last is a
 * stand-in, of a kind that the network does not use, for the GRUs over time;
 * GRU_KIND are those over frequency. */
enum { NORM_KIND = 6, GRU_KIND = 7, TANH_KIND = 10, MEMORY_KIND = 14 };
#define OWN_KINDS 4

static struct {
    uint64_t model, exec;
    struct block blocks[BLOCKS_MAX];
    struct data data;
    struct layer own[OWN_KINDS];
} state;

/* Which call failed, over its 20 bits of status */
static int32_t failed(int32_t stage, int32_t status)
{
    return (stage << 20) | (status & 0xfffff);
}

/** Held to the range of a signed number of bits + 1 bits */
#ifndef __XTENSA__
#define CLAMP(v, bits)                                           \
    ((v) > (1 << (bits)) - 1 ? (1 << (bits)) - 1                 \
                             : (v) < -(1 << (bits)) ? -(1 << (bits)) : (v))
#else
#define CLAMP(v, bits)                                                     \
    __extension__({                                                        \
        int32_t clamped;                                                   \
        __asm__("clamps %0, %1, " #bits : "=a"(clamped) : "a"(v));         \
        clamped;                                                           \
    })
#endif

/* By a table of -8 to 8 in steps of 1/256, from its middle; x has 10 bits
 * after the point, the result 15. The nearest step will do. */
static inline int32_t look(const int16_t *middle, int32_t x)
{
    return middle[CLAMP(x, 13) >> 2];
}

#define AT(type, t) ((type *)(uintptr_t)(t)->at)

/* What nr_image.py gives a layer of these */
static inline const uint8_t *attributes(const void *op)
{
    return (const uint8_t *)op + ((const uint16_t *)op)[1];
}

/*
 * A step of a GRU, with PyTorch's gates: a and b are the products of its input
 * and of its memory h, 3 for each unit, with 10 bits after the point; h has 7.
 */
static inline __attribute__((always_inline)) void
gateOf(const int16_t *a, const int16_t *b, int8_t *h, const int32_t hidden)
{
    const int16_t *sigmoid = nrSigmoid + NR_TABLE_MIDDLE;
    const int16_t *tanh = nrTanh + NR_TABLE_MIDDLE;

    for (int32_t j = hidden; j > 0; j--) {
        int32_t reset = look(sigmoid, a[0] + b[0]);
        int32_t keep = look(sigmoid, a[hidden] + b[hidden]);
        int32_t c = look(tanh, a[2 * hidden] + ((reset * b[2 * hidden]) >> 15));
        /* No 64 bit products: they would need a library. h goes from its 7
         * bits after the point to the 15 of the rest, and back. */
        int32_t v = c + (((keep >> 1) * (*h * 256 - c)) >> 14);
        v = (v + 128) >> 8;
        *h++ = (int8_t)CLAMP(v, 7);
        a++;
        b++;
    }
}

/* Faster with the size known to the compiler */
static void gate(const int16_t *a, const int16_t *b, int8_t *h, int32_t hidden)
{
    if (hidden == 64)
        gateOf(a, b, h, 64);
    else if (hidden == 96)
        gateOf(a, b, h, 96);
    else if (hidden == 16)
        gateOf(a, b, h, 16);
    else
        gateOf(a, b, h, hidden);
}

/*
 * A GRU over time, one step for each row, which is a band with a memory of its
 * own. The engine does the matrix products as layers before this one: t[0] of
 * the input and t[1] of the memory. t[2] is the memory, and t[3] and t[4] the
 * layer's outputs.
 */
static int32_t memoryGru(void *op, struct tensor **t, int32_t count,
                         void *fetches)
{
    int32_t rows = (int32_t)t[2]->dim[0];
    int32_t hidden = (int32_t)t[2]->dim[2];

    (void)op;
    (void)count;
    (void)fetches;
    for (int32_t r = 0; r < rows; r++)
        gate(AT(int16_t, t[0]) + 3 * hidden * r,
             AT(int16_t, t[1]) + 3 * hidden * r, AT(int8_t, t[2]) + hidden * r,
             hidden);
    MEMCPY(AT(void, t[3]), AT(void, t[2]), (uint32_t)(rows * hidden));
    MEMCPY(AT(void, t[4]), AT(void, t[2]), (uint32_t)(rows * hidden));
    return 0;
}

/*
 * A GRU over frequency, from nothing, a step for each band, up or down. t[0]
 * is the matrix product of the input, t[1] the weights of the memory, fetched
 * to t[5] with the biases, t[2], after them, t[3] the output and t[4] room to
 * work in. Attributes: whether up, and the bits that b has too many.
 */
static int32_t bandGru(void *op, struct tensor **t, int32_t count,
                       void *fetches)
{
    int32_t steps = (int32_t)t[3]->dim[1], hidden = (int32_t)t[3]->dim[2];
    int32_t up = attributes(op)[0], shift = attributes(op)[1];
    int32_t half = 1 << (shift - 1);
    const int8_t *weights = AT(const int8_t, t[5]);
    const int32_t *biases =
        (const int32_t *)(const void *)(weights + 3 * hidden * hidden);
    int32_t *sums = AT(int32_t, t[4]);
    int8_t *h = (int8_t *)(sums + 3 * hidden);
    int16_t *b = (int16_t *)(void *)(h + ((hidden + 7) & ~7));

    (void)count;
    NEXT_WEIGHTS(fetches, 0);
    for (int32_t j = 0; j < hidden; j++)
        h[j] = 0;
    for (int32_t n = 0; n < steps; n++) {
        int32_t s = up ? n : steps - 1 - n;
        int32_t r = PRODUCT(h, weights, sums, 1, hidden, 3 * hidden, 0);
        if (r != 0)
            return r;
        const int32_t *from = sums, *bias = biases;
        int16_t *to = b;
        for (int32_t j = 3 * hidden; j > 0; j--) {
            int32_t v = (*from++ + *bias++ + half) >> shift;
            *to++ = (int16_t)CLAMP(v, 15);
        }
        gate(AT(int16_t, t[0]) + 3 * hidden * s, b, h, hidden);
        int8_t *out = AT(int8_t, t[3]) + hidden * s;
        for (int32_t j = 0; j < hidden; j++)
            out[j] = h[j];
    }
    return 0;
}

/** The square root, rounded down */
static uint32_t squareRoot(uint32_t x)
{
    uint32_t root = 0;

    for (uint32_t bit = 1u << 30; bit != 0; bit >>= 2) {
        if (x >= root + bit) {
            x -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
    }
    return root;
}

/*
 * Layer normalisation of each row of t[0]: t[1] are the gains, with 15 bits
 * after the point, t[2] what is added, with 25, and t[3] the output.
 * Attributes: the bits after the point of the output, and what is added to the
 * variance, times the square of the length of a row.
 */
static int32_t normalise(void *op, struct tensor **t, int32_t count,
                         void *fetches)
{
    const int8_t *x = AT(const int8_t, t[0]);
    const int16_t *gain = AT(const int16_t, t[1]);
    const int32_t *add = AT(const int32_t, t[2]);
    int8_t *y = AT(int8_t, t[3]);
    int32_t shift = 25 - attributes(op)[0];
    uint32_t least = attributes(op)[1];
    int32_t rows = (int32_t)(t[0]->dim[0] * t[0]->dim[1]);
    int32_t n = (int32_t)t[0]->dim[2];

    (void)count;
    (void)fetches;
    int32_t half = 1 << (shift - 1);
    for (int32_t r = 0; r < rows; r++) {
        int32_t sum = 0, squares = 0;
        const int8_t *in = x;
        for (int32_t i = n; i > 0; i--) {
            int32_t v = *in++;
            sum += v;
            squares += v * v;
        }
        /* The deviation, times n, with 16 bits of it, and one over it */
        uint32_t v = (uint32_t)(n * squares - sum * sum) + least;
        int32_t up = 0;
        while (v < 1u << 30) {
            v <<= 2;
            up++;
        }
        uint32_t inverse = 0x80000000u / squareRoot(v); /* 2^15 to 2^16 */
        /*
         * (n * x - sum) / deviation is at most 10, and gets 11 bits after the
         * point by this factor, once shifted 14 down. Its two parts can pass
         * 32 bits, but not their difference.
         */
        uint32_t factor = ((inverse >> 1) << up) >> 5;
        uint32_t each = (uint32_t)n * factor;
        uint32_t less = (uint32_t)sum * factor - (1 << 13);
        const int16_t *g = gain;
        const int32_t *a = add;
        for (int32_t i = n; i > 0; i--) {
            int32_t q = (int32_t)((uint32_t)*x++ * each - less) >> 14;
            int32_t w = (((q * *g++) >> 1) + *a++ + half) >> shift;
            *y++ = (int8_t)CLAMP(w, 7);
        }
    }
    return 0;
}

/* Hyperbolic tangent: 16 bits, 12 after the point, to 8 bits, 7 after it */
static int32_t tangent(void *op, struct tensor **t, int32_t count,
                       void *fetches)
{
    const int16_t *x = AT(const int16_t, t[0]);
    int8_t *y = AT(int8_t, t[1]);
    uint32_t n = 1;

    (void)op;
    (void)count;
    (void)fetches;
    for (uint32_t i = 0; i < t[0]->ndim; i++)
        n *= t[0]->dim[i];
    for (; n > 0; n--) {
        int32_t v = (look(nrTanh + NR_TABLE_MIDDLE, *x++ >> 2) + 128) >> 8;
        *y++ = (int8_t)CLAMP(v, 7);
    }
    return 0;
}

/*
 * What the convolutions remember, two frames each, is kept where the network
 * reads it: after a step the last frame goes first, and the one the network
 * gives, at the second place here, last. The tenth is one frame, copied.
 */
static const struct {
    uint32_t from, size;
} histories[] = {
    { 0x53300, 0x1000 }, { 0x5a100, 0x1000 }, { 0x59100, 0x1000 },
    { 0x5b100, 0x600 },  { 0x56300, 0x600 },  { 0x56f00, 0x600 },
    { 0x4a300, 0x1000 }, { 0x48300, 0x1000 }, { 0x4c300, 0x1000 },
};
#define LAST_FROM 0x58d00
#define LAST_SIZE 0x400

static void remember(void)
{
    uint8_t *to = (uint8_t *)(uintptr_t)HISTORY_AT;

    for (uint32_t i = 0; i < sizeof(histories) / sizeof(histories[0]); i++) {
        uint32_t size = histories[i].size;
        MEMCPY(to, to + size, size);
        MEMCPY(to + size,
               (const void *)(uintptr_t)(ENGINE_RAM + histories[i].from),
               size);
        to += 2 * size;
    }
    MEMCPY(to, (const void *)(uintptr_t)(ENGINE_RAM + LAST_FROM), LAST_SIZE);
}

/* The memories of the GRUs come first */
#define MEMORIES_AT (ENGINE_RAM + 0x77800)
#define MEMORIES_SIZE (0x79e00 - 0x77800 + 0xe800)

static void forget(void)
{
    MEMSET((void *)(uintptr_t)MEMORIES_AT, 0, MEMORIES_SIZE);
}

/* The runtime wants one. Every function's first argument is its context. */
int32_t addon_main(void *env)
{
    (void)env;
    return 0;
}

/** Load the network, at that address, of that size. @return 0, or failed() */
int32_t addon_set_model(void *env, uint32_t at, uint32_t size)
{
    int32_t count = 0, r;
    uint32_t used = 0;

    (void)env;
#ifndef NR_HOST
    if (!rightProgram())
        return failed(9, 0);
#endif
    MEMSET(&state, 0, sizeof(state));
    r = INITIALIZE();
    if (r != 0)
        return failed(1, r);
    r = MEMORY_PLAN(state.blocks, &count, at, size);
    if (r != 0)
        return failed(2, r);
    if (count > BLOCKS_MAX)
        return failed(3, count);

    MEMSET((void *)(uintptr_t)ENGINE_RAM, 0, ENGINE_RAM_SIZE);
    for (int32_t i = 0; i < count; i++) {
        struct block *b = &state.blocks[i];
        if (b->at != 0 || b->size == 0)
            continue;
        if (b->dev == 2) {
            if (used + b->size > ENGINE_RAM_SIZE)
                return failed(3, 0x100 + i);
            b->at = ENGINE_RAM + used;
            used += (b->size + 63) & ~63u;
            continue;
        }
        uint32_t p = (uint32_t)(uintptr_t)MALLOC(b->size);
        if (p == 0)
            return failed(3, 0x200 + i);
        /* The heap knows no end: never into the network */
        if (p + b->size > NETWORK_AT)
            return failed(3, 0x300 + i);
        MEMSET((void *)(uintptr_t)p, 0, b->size);
        b->at = p;
    }

    r = MODEL_INIT(&state.model, at, size, state.blocks, count);
    if (r != 0)
        return failed(4, r);
    uint64_t exec;
    r = CREATE_EXECUTOR(state.model, &exec, state.blocks, count);
    if (r != 0)
        return failed(5, r);

    struct layer **layers = layersOf(state.model);
    const int32_t kinds[OWN_KINDS] = { NORM_KIND, GRU_KIND, TANH_KIND,
                                       MEMORY_KIND };
    for (int32_t i = 0; i < OWN_KINDS; i++) {
        struct layer *own = &state.own[i];
        MEMCPY(own, layers[kinds[i]], sizeof(*own));
        own->forward = i == 0   ? normalise
                       : i == 1 ? bandGru
                       : i == 2 ? tangent
                                : memoryGru;
        layers[kinds[i]] = own;
    }
    forget();
    state.exec = exec;
    return 0;
}

/**
 * A step: 16 channels of 3 frames of 256 bins, at that address. The result,
 * 16 channels of 2 frames, is left at 0x4e300 of the engine's memory, which
 * the main processor sees too.
 *
 * @param size: a multiple of 256; plus 1 to forget what came before first.
 * @return 0, or failed().
 */
int32_t addon_set_input(void *env, uint32_t at, uint32_t size)
{
    struct data *d = &state.data;
    int32_t r;

    (void)env;
    if (state.exec == 0)
        return failed(7, 0);
    if (size & 1)
        forget();
    d->at = at;
    d->dev = 0;
    d->type = 0x6901; /* int8 */
    d->zero = 0;
    d->scale = 0x40000000; /* 2 */
    d->ndim = 4;
    d->dim[0] = 1;
    d->dim[1] = 16;
    d->dim[2] = 3;
    d->dim[3] = 256;
    r = SET_INPUT(state.exec, 0, d);
    if (r != 0)
        return failed(6, r);
    r = FORWARD(state.exec);
    if (r != 0)
        return failed(8, r);
    remember();
    return 0;
}
