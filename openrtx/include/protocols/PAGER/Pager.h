/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef PAGER_H
#define PAGER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Pager receive: POCSAG (512 / 1200 / 2400 baud 2-FSK) and FLEX (1600 /
 * 3200 baud, 2-FSK and 4-FSK). Hardware independent, no heap.
 *
 * Input to both decoders is the FM discriminator output (flat, not
 * de-emphasized), PAGER_SAMPLE_RATE mono signed 16 bit. The level, the DC
 * offset (receiver frequency error) and the polarity are not known: the
 * decoders track level and offset and accept either polarity.
 */

#define PAGER_SAMPLE_RATE 24000
#define PAGER_TEXT_MAX    200 /**< Message text with NUL: longer is cut */

enum pagerProto {
    PAGER_POCSAG = 0,
    PAGER_FLEX,
    PAGER_PROTO_NUM
};

enum pagerType {
    PAGER_TONE = 0, /**< Address only, no text */
    PAGER_NUMERIC,
    PAGER_ALPHA,
    PAGER_BINARY    /**< Anything else: text holds a hex dump */
};

typedef struct {
    uint8_t  proto;   /**< enum pagerProto */
    uint8_t  type;    /**< enum pagerType */
    uint8_t  func;    /**< POCSAG function 0..3; FLEX page type code */
    uint16_t baud;    /**< Bit rate: 512/1200/2400, FLEX 1600/3200/6400 */
    uint32_t address; /**< POCSAG RIC (21 bit) or FLEX capcode */
    char     text[PAGER_TEXT_MAX]; /**< Printable ASCII, NUL terminated */
} pager_msg_t;

typedef void (*pager_msgCb)(const pager_msg_t *msg, void *ctx);

/* Decoder states. Opaque to callers, sized for a static allocation. */
typedef struct {
    uint32_t priv[280];
} pocsag_t;

typedef struct {
    uint32_t priv[400];
} flex_t;

/** Reset the POCSAG decoder. */
void pocsag_init(pocsag_t *d);

/**
 * Feed samples; cb is called (from inside this call) once for every
 * message completed. The baud rate is detected, not set.
 */
void pocsag_process(pocsag_t *d, const int16_t *samples, size_t n,
                    pager_msgCb cb, void *ctx);

/**
 * Fix the speed, or detect it. Kept until the next pocsag_init().
 *
 * @param baud: 512, 1200 or 2400; 0 (the default) detects it.
 */
void pocsag_setBaud(pocsag_t *d, uint16_t baud);

/** Reset the FLEX decoder. */
void flex_init(flex_t *d);

/** As pocsag_process(), for FLEX. */
void flex_process(flex_t *d, const int16_t *samples, size_t n,
                  pager_msgCb cb, void *ctx);

/**
 * Fix the speed, or follow each frame's own. Kept until the next
 * flex_init(). Fixed: frames at another speed are ignored, and 3200 takes
 * 2-FSK and 4-FSK alike.
 *
 * @param baud: bit rate 1600, 3200 or 6400; 0 (the default) follows the
 *              frame.
 */
void flex_setBaud(flex_t *d, uint16_t baud);

#ifdef __cplusplus
}
#endif

#endif /* PAGER_H */
