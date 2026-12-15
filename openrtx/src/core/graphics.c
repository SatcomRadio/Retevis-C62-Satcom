/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * This source file provides an  implementation for the graphics.h interface
 * It is suitable for both color, grayscale and B/W display
 */

#include "interfaces/display.h"
#include "hwconfig.h"
#include "core/graphics.h"
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#include <limits.h>
#include <stdio.h>
#include <math.h>
#include "core/utils.h"

#include "qrcode.h"

#include "fonts/adafruit/gfxfont.h"
#include "fonts/adafruit/TomThumb.h"
#include "fonts/adafruit/FreeSans6pt7b.h"
#include "fonts/adafruit/FreeSans8pt7b.h"
#include "fonts/adafruit/FreeSans9pt7b.h"
#include "fonts/adafruit/FreeSans10pt7b.h"
#include "fonts/adafruit/FreeSans12pt7b.h"
#include "fonts/adafruit/FreeSans16pt7b.h"
#include "fonts/adafruit/FreeSans18pt7b.h"
#include "fonts/adafruit/FreeSans24pt7b.h"
#include "fonts/adafruit/UbuntuRegular6pt7b.h"
#include "fonts/adafruit/UbuntuRegular8pt7b.h"
#include "fonts/adafruit/UbuntuRegular9pt7b.h"
#include "fonts/adafruit/UbuntuRegular10pt7b.h"
#include "fonts/adafruit/UbuntuRegular12pt7b.h"
#include "fonts/adafruit/UbuntuRegular16pt7b.h"
#include "fonts/adafruit/UbuntuRegular18pt7b.h"
#include "fonts/adafruit/UbuntuRegular24pt7b.h"

#include "fonts/symbols/Symbols5pt7b.h"
#include "fonts/symbols/Symbols6pt7b.h"
#include "fonts/symbols/Symbols8pt7b.h"

// Variable swap macro
#define DEG_RAD 0.017453292519943295769236907684886f
#define SIN(x) sinf((x) * DEG_RAD)
#define COS(x) cosf((x) * DEG_RAD)
#ifndef MIN
#define MIN(X, Y) (((X) < (Y)) ? (X) : (Y))
#endif

/**
 * Fonts, ordered by the fontSize_t enum.
 */
static const GFXfont fonts[] = {
    TomThumb,       // 5pt
#if defined FONT_FREE_SANS
    FreeSans6pt7b,  // 6pt
    FreeSans8pt7b,  // 8pt
    FreeSans9pt7b,  // 9pt
    FreeSans10pt7b, // 10pt
    FreeSans12pt7b, // 12pt
    FreeSans16pt7b, // 16pt
#elif defined FONT_UBUNTU_REGULAR
    UbuntuRegular6pt7b,  // 6pt
    UbuntuRegular8pt7b,  // 8pt
    UbuntuRegular9pt7b,  // 9pt
    UbuntuRegular10pt7b, // 10pt
    UbuntuRegular12pt7b, // 12pt
    UbuntuRegular16pt7b, // 16pt
#else
#error Unsupported font family!
#endif
    Symbols5pt7b, // 5pt
    Symbols6pt7b, // 6pt
    Symbols8pt7b  // 8pt
};

#ifdef CONFIG_PIX_FMT_RGB565

/* This specialization is meant for an RGB565 little endian pixel format.
 * Thus, to accomodate for the endianness, the fields in struct rgb565_t have to
 * be written in reversed order.
 *
 * For more details about endianness and bitfield structs see the following web
 * page: http://mjfrazer.org/mjfrazer/bitfields/
 */

#define PIXEL_T rgb565_t
#define FB_SIZE (CONFIG_SCREEN_HEIGHT * CONFIG_SCREEN_WIDTH)

typedef struct {
    uint16_t b : 5;
    uint16_t g : 6;
    uint16_t r : 5;
} rgb565_t;

#ifdef TARGET_C62
static inline rgb565_t _bswapRgb565(rgb565_t px)
{
    uint16_t raw;
    memcpy(&raw, &px, sizeof(raw));
    raw = __builtin_bswap16(raw);
    memcpy(&px, &raw, sizeof(px));
    return px;
}
#endif

static rgb565_t _true2highColor(color_t true_color)
{
    rgb565_t high_color;
    high_color.r = true_color.r >> 3;
    high_color.g = true_color.g >> 2;
    high_color.b = true_color.b >> 3;

#ifdef TARGET_C62
    return _bswapRgb565(high_color);
#else
    return high_color;
#endif
}

#elif defined CONFIG_PIX_FMT_BW

/**
 * This specialization is meant for black and white pixel format.
 * It is suitable for monochromatic displays with 1 bit per pixel,
 * it will have RGB and grayscale counterparts
 */

#define PIXEL_T uint8_t
#define FB_SIZE (((CONFIG_SCREEN_HEIGHT * CONFIG_SCREEN_WIDTH) / 8) + 1)

typedef enum {
    WHITE = 0,
    BLACK = 1,
} bw_t;

static bw_t _color2bw(color_t true_color)
{
    if (true_color.r == 0 && true_color.g == 0 && true_color.b == 0)
        return WHITE;
    else
        return BLACK;
}

#else
#error Please define a pixel format type into hwconfig.h or meson.build
#endif

#if defined(PLATFORM_LINUX)
static PIXEL_T framebuffer[FB_SIZE];
#elif defined(CONFIG_GFX_FB_SECTION)
static PIXEL_T __attribute__((section(CONFIG_GFX_FB_SECTION)))
framebuffer[FB_SIZE];
#else
static PIXEL_T __attribute__((section(".bss.fb"))) framebuffer[FB_SIZE];
#endif
/* Odd from the first change to the framebuffer until it is rendered: a
 * frame half drawn (gfx_frameSeq()) */
static volatile uint32_t fbSeq;
#define FB_TOUCH()        \
    do {                  \
        if (!(fbSeq & 1)) \
            fbSeq++;      \
    } while (0)
#define FB_DONE()      \
    do {               \
        if (fbSeq & 1) \
            fbSeq++;   \
    } while (0)

#ifdef CONFIG_GFX_DISPLAY_LIST
/*
 * The display list: each frame's drawing as calls (gfx_displayList()), for
 * a copy of the screen drawn elsewhere at any size. Built from
 * gfx_clearScreen() as the calls come; the calls inside another one (a
 * rectangle's pixels, a glyph's) are not recorded. Published at each
 * render. Items, little endian, colours as R, G, B, alpha:
 *   GFX_DL_RECT   i16 x, i16 y, u16 w, u16 h, u8 fill, colour
 *   GFX_DL_LINE   i16 x0, i16 y0, i16 x1, i16 y1, colour
 *   GFX_DL_CIRCLE i16 x, i16 y, u16 r, colour
 *   GFX_DL_PIXELS i16 x, i16 y, u16 count (a row), colour
 *   GFX_DL_TEXT   u8 font, u8 align, i16 x, i16 baseline, u16 width,
 *                 i16 clip top, i16 clip bottom, u16 right edge, colour,
 *                 u8 n, n characters: one line as drawn (x its left end,
 *                 width its pixels)
 */
#ifdef CONFIG_GFX_DL_SECTION
#define DL_STORE __attribute__((section(CONFIG_GFX_DL_SECTION)))
#else
#define DL_STORE
#endif
static uint8_t dlBuild[GFX_DL_MAX] DL_STORE;
static uint8_t dlPub[GFX_DL_MAX] DL_STORE;
static size_t dlLen, dlPubLen;
static bool dlFull, dlPubFull;
static bool renderedOnce;
static volatile uint32_t dlPubSeq;     /* Odd while being published */
static uint8_t dlDepth;                /* Inside a recorded call */
static size_t dlLastPixels = SIZE_MAX; /* Offset of the last pixel run */

static uint8_t *dlItem(uint8_t type, size_t n)
{
    if (dlFull || dlLen + 1 + n > GFX_DL_MAX) {
        dlFull = true;
        return NULL;
    }
    uint8_t *p = &dlBuild[dlLen];
    p[0] = type;
    dlLen += 1 + n;
    dlLastPixels = SIZE_MAX;
    return p + 1;
}

static uint8_t *dlPut16(uint8_t *p, int32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    return p + 2;
}

static uint8_t *dlColour(uint8_t *p, color_t c)
{
    p[0] = c.r;
    p[1] = c.g;
    p[2] = c.b;
    p[3] = c.alpha;
    return p + 4;
}

static void dlReset(void)
{
    dlLen = 0;
    dlFull = false;
    dlLastPixels = SIZE_MAX;
}

static void dlPublish(void)
{
    dlPubSeq++;
    memcpy(dlPub, dlBuild, dlLen);
    dlPubLen = dlLen;
    dlPubFull = dlFull;
    dlPubSeq++;
}

static void dlPixel(point_t pos, color_t c)
{
    /* The run before, one pixel to the left in the same colour: longer */
    if (dlLastPixels != SIZE_MAX) {
        uint8_t *q = &dlBuild[dlLastPixels + 1];
        int16_t x = (int16_t)(q[0] | (q[1] << 8));
        int16_t y = (int16_t)(q[2] | (q[3] << 8));
        uint16_t n = (uint16_t)(q[4] | (q[5] << 8));
        if (y == pos.y && x + n == pos.x && q[6] == c.r && q[7] == c.g
            && q[8] == c.b && q[9] == c.alpha) {
            dlPut16(&q[4], n + 1);
            return;
        }
    }
    size_t at = dlLen;
    uint8_t *p = dlItem(GFX_DL_PIXELS, 10);
    if (p == NULL)
        return;
    p = dlPut16(p, pos.x);
    p = dlPut16(p, pos.y);
    p = dlPut16(p, 1);
    dlColour(p, c);
    dlLastPixels = at;
}

int gfx_displayList(uint8_t *buf, size_t cap, uint32_t *seq)
{
    for (int tries = 0; tries < 3; tries++) {
        uint32_t s = dlPubSeq;
        if (s & 1)
            continue;
        *seq = s;
        if (dlPubFull || dlPubLen > cap)
            return GFX_DL_NONE;
        size_t n = dlPubLen;
        memcpy(buf, dlPub, n);
        if (dlPubSeq == s)
            return (int)n;
    }
    return GFX_DL_BUSY;
}

#define DL_ENTER() ((void)dlDepth++)
#define DL_LEAVE() ((void)dlDepth--)
#else
#define DL_ENTER() ((void)0)
#define DL_LEAVE() ((void)0)
#endif

static char text[32];

void gfx_init()
{
    display_init();

    // Clear framebuffer (may live in a NOLOAD section such as PSRAM) and text
    // buffer
    memset(framebuffer, 0x00, sizeof(framebuffer));
    memset(text, 0x00, 32);
#ifdef CONFIG_GFX_DISPLAY_LIST
    renderedOnce = false;
#endif
}

void gfx_terminate()
{
    display_terminate();
}

void gfx_renderRows(uint8_t startRow, uint8_t endRow)
{
    display_renderRows(startRow, endRow, framebuffer);
    FB_DONE();
}

static volatile uint32_t renders;
void gfx_render()
{
#ifdef CONFIG_GFX_DISPLAY_LIST
    if (renderedOnce && !dlFull && !dlPubFull && dlLen == dlPubLen
        && memcmp(dlBuild, dlPub, dlLen) == 0) {
        FB_DONE();
        return;
    }
#endif
    display_render(framebuffer);
    renders++;
#ifdef CONFIG_GFX_DISPLAY_LIST
    dlPublish();
    renderedOnce = true;
#endif
    FB_DONE();
}

uint32_t gfx_frameSeq(void)
{
    return fbSeq;
}

const uint16_t *gfx_framebufferRgb565(void)
{
#ifdef CONFIG_PIX_FMT_RGB565
    return (const uint16_t *)framebuffer;
#else
    return NULL;
#endif
}

uint32_t gfx_renderCount(void)
{
    return renders;
}

void gfx_clearRows(uint8_t startRow, uint8_t endRow)
{
    if (endRow < startRow)
        return;
    if (endRow >= CONFIG_SCREEN_HEIGHT)
        endRow = CONFIG_SCREEN_HEIGHT - 1;

    FB_TOUCH();
#ifdef CONFIG_GFX_DISPLAY_LIST
    dlFull = true; /* Part of a frame: the list can't say it */
#endif
#ifdef CONFIG_PIX_FMT_RGB565
    // The rows to the theme background
    const rgb565_t bg = _true2highColor(GFX_COLOR_BG);
    size_t end = (size_t)(endRow + 1) * CONFIG_SCREEN_WIDTH;
    for (size_t i = (size_t)startRow * CONFIG_SCREEN_WIDTH; i < end; i++)
        framebuffer[i] = bg;
#else
    DL_ENTER();
    for (int16_t y = startRow; y <= endRow; y++) {
        for (int16_t x = 0; x < CONFIG_SCREEN_WIDTH; x++) {
            point_t pos = { x, y };
            gfx_setPixel(pos, GFX_COLOR_BG);
        }
    }
    DL_LEAVE();
#endif
}

void gfx_clearScreen()
{
    FB_TOUCH();
#ifdef CONFIG_GFX_DISPLAY_LIST
    dlReset();
#endif
#ifdef CONFIG_PIX_FMT_RGB565
    // The whole framebuffer to the theme background
    const color_t bgColor = GFX_COLOR_BG;
    const rgb565_t bg = _true2highColor(bgColor);
    for (size_t i = 0; i < FB_SIZE; i++)
        framebuffer[i] = bg;
#ifdef CONFIG_GFX_DISPLAY_LIST
    // The PC link copy starts black: give it the background as a rectangle
    if (bgColor.r != 0 || bgColor.g != 0 || bgColor.b != 0) {
        uint8_t *p = dlItem(GFX_DL_RECT, 13);
        if (p != NULL) {
            p = dlPut16(p, 0);
            p = dlPut16(p, 0);
            p = dlPut16(p, CONFIG_SCREEN_WIDTH);
            p = dlPut16(p, CONFIG_SCREEN_HEIGHT);
            *p++ = 1;
            dlColour(p, bgColor);
        }
    }
#endif
#else
    // Set the whole framebuffer to 0x00 = make the screen blank
    memset(framebuffer, 0x00, FB_SIZE * sizeof(PIXEL_T));
#endif
}

void gfx_fillScreen(color_t color)
{
    for (int16_t y = 0; y < CONFIG_SCREEN_HEIGHT; y++) {
        for (int16_t x = 0; x < CONFIG_SCREEN_WIDTH; x++) {
            point_t pos = { x, y };
            gfx_setPixel(pos, color);
        }
    }
}

inline void gfx_setPixel(point_t pos, color_t color)
{
    if (pos.x >= CONFIG_SCREEN_WIDTH || pos.y >= CONFIG_SCREEN_HEIGHT
        || pos.x < 0 || pos.y < 0)
        return; // off the screen
    FB_TOUCH();
#ifdef CONFIG_GFX_DISPLAY_LIST
    if (dlDepth == 0)
        dlPixel(pos, color);
#endif

#ifdef CONFIG_PIX_FMT_RGB565
    // Blend old pixel value and new one
    if (color.alpha < 255) {
        uint8_t alpha = color.alpha;
#ifdef TARGET_C62
        rgb565_t new_pixel = _bswapRgb565(_true2highColor(color));
        rgb565_t old_pixel =
            _bswapRgb565(framebuffer[pos.x + pos.y * CONFIG_SCREEN_WIDTH]);
#else
        rgb565_t new_pixel = _true2highColor(color);
        rgb565_t old_pixel = framebuffer[pos.x + pos.y * CONFIG_SCREEN_WIDTH];
#endif
        rgb565_t pixel;
        pixel.r = ((255 - alpha) * old_pixel.r + alpha * new_pixel.r) / 255;
        pixel.g = ((255 - alpha) * old_pixel.g + alpha * new_pixel.g) / 255;
        pixel.b = ((255 - alpha) * old_pixel.b + alpha * new_pixel.b) / 255;
#ifdef TARGET_C62
        framebuffer[pos.x + pos.y * CONFIG_SCREEN_WIDTH] = _bswapRgb565(pixel);
#else
        framebuffer[pos.x + pos.y * CONFIG_SCREEN_WIDTH] = pixel;
#endif
    } else {
        framebuffer[pos.x + pos.y * CONFIG_SCREEN_WIDTH] =
            _true2highColor(color);
    }
#elif defined CONFIG_PIX_FMT_BW
    // Ignore more than half transparent pixels
    if (color.alpha >= 128) {
        uint16_t cell = (pos.x + pos.y * CONFIG_SCREEN_WIDTH) / 8;
        uint16_t elem = (pos.x + pos.y * CONFIG_SCREEN_WIDTH) % 8;
        framebuffer[cell] &= ~(1 << elem);
        framebuffer[cell] |= (_color2bw(color) << elem);
    }
#endif
}

void gfx_drawLine(point_t start, point_t end, color_t color)
{
#ifdef CONFIG_GFX_DISPLAY_LIST
    if (dlDepth == 0) {
        uint8_t *p = dlItem(GFX_DL_LINE, 12);
        if (p != NULL) {
            p = dlPut16(p, start.x);
            p = dlPut16(p, start.y);
            p = dlPut16(p, end.x);
            p = dlPut16(p, end.y);
            dlColour(p, color);
        }
    }
#endif
    DL_ENTER();
    int16_t steep = abs(end.y - start.y) > abs(end.x - start.x);

    if (steep) {
        uint16_t tmp;
        // Swap start.x and start.y
        tmp = start.x;
        start.x = start.y;
        start.y = tmp;
        // Swap end.x and end.y
        tmp = end.x;
        end.x = end.y;
        end.y = tmp;
    }

    if (start.x > end.x) {
        uint16_t tmp;
        // Swap start.x and end.x
        tmp = start.x;
        start.x = end.x;
        end.x = tmp;
        // Swap start.y and end.y
        tmp = start.y;
        start.y = end.y;
        end.y = tmp;
    }

    int16_t dx, dy;
    dx = end.x - start.x;
    dy = abs(end.y - start.y);

    int16_t err = dx >> 1;
    int16_t ystep;

    if (start.y < end.y)
        ystep = 1;
    else
        ystep = -1;

    for (; start.x <= end.x; start.x++) {
        point_t pos = { start.y, start.x };
        if (steep)
            gfx_setPixel(pos, color);
        else
            gfx_setPixel(start, color);

        err -= dy;
        if (err < 0) {
            start.y += ystep;
            err += dx;
        }
    }
    DL_LEAVE();
}

void gfx_drawRect(point_t start, uint16_t width, uint16_t height, color_t color,
                  bool fill)
{
    if (width == 0)
        return;
    if (height == 0)
        return;
    uint16_t x_max = start.x + width - 1;
    uint16_t y_max = start.y + height - 1;
    bool perimeter = 0;
    if (x_max > (CONFIG_SCREEN_WIDTH - 1))
        x_max = CONFIG_SCREEN_WIDTH - 1;
    if (y_max > (CONFIG_SCREEN_HEIGHT - 1))
        y_max = CONFIG_SCREEN_HEIGHT - 1;
#ifdef CONFIG_GFX_DISPLAY_LIST
    if (dlDepth == 0) {
        uint8_t *p = dlItem(GFX_DL_RECT, 13);
        if (p != NULL) {
            p = dlPut16(p, start.x);
            p = dlPut16(p, start.y);
            p = dlPut16(p, (int32_t)x_max - start.x + 1);
            p = dlPut16(p, (int32_t)y_max - start.y + 1);
            *p++ = fill ? 1 : 0;
            dlColour(p, color);
        }
    }
#endif
    DL_ENTER();
    for (int16_t y = start.y; y <= y_max; y++) {
        for (int16_t x = start.x; x <= x_max; x++) {
            if (y == start.y || y == y_max || x == start.x || x == x_max)
                perimeter = 1;
            else
                perimeter = 0;
            // If fill is false, draw only rectangle perimeter
            if (fill || perimeter) {
                point_t pos = { x, y };
                gfx_setPixel(pos, color);
            }
        }
    }
    DL_LEAVE();
}

void gfx_drawCircle(point_t start, uint16_t r, color_t color)
{
#ifdef CONFIG_GFX_DISPLAY_LIST
    if (dlDepth == 0) {
        uint8_t *p = dlItem(GFX_DL_CIRCLE, 10);
        if (p != NULL) {
            p = dlPut16(p, start.x);
            p = dlPut16(p, start.y);
            p = dlPut16(p, r);
            dlColour(p, color);
        }
    }
#endif
    DL_ENTER();
    int16_t f = 1 - r;
    int16_t ddF_x = 1;
    int16_t ddF_y = -2 * r;
    int16_t x = 0;
    int16_t y = r;

    point_t pos = start;
    pos.y += r;
    gfx_setPixel(pos, color);
    pos.y -= 2 * r;
    gfx_setPixel(pos, color);
    pos.y += r;
    pos.x += r;
    gfx_setPixel(pos, color);
    pos.x -= 2 * r;
    gfx_setPixel(pos, color);

    while (x < y) {
        if (f >= 0) {
            y--;
            ddF_y += 2;
            f += ddF_y;
        }

        x++;
        ddF_x += 2;
        f += ddF_x;

        pos.x = start.x + x;
        pos.y = start.y + y;
        gfx_setPixel(pos, color);
        pos.x = start.x - x;
        pos.y = start.y + y;
        gfx_setPixel(pos, color);
        pos.x = start.x + x;
        pos.y = start.y - y;
        gfx_setPixel(pos, color);
        pos.x = start.x - x;
        pos.y = start.y - y;
        gfx_setPixel(pos, color);
        pos.x = start.x + y;
        pos.y = start.y + x;
        gfx_setPixel(pos, color);
        pos.x = start.x - y;
        pos.y = start.y + x;
        gfx_setPixel(pos, color);
        pos.x = start.x + y;
        pos.y = start.y - x;
        gfx_setPixel(pos, color);
        pos.x = start.x - y;
        pos.y = start.y - x;
        gfx_setPixel(pos, color);
    }
    DL_LEAVE();
}

/**
 * How far in from the side each of the first rows of a rounded corner
 * starts: a circle of the radius centred on a pixel, rounded outwards.
 *
 * @param radius: corner radius, 1 to 8.
 * @param inset: filled with radius values, the outermost row first.
 * @return rows that are set in (the others are flush with the side).
 */
static uint8_t _cornerInsets(uint8_t radius, uint8_t *inset)
{
    uint8_t rows = 0;

    if (radius == 1) {
        inset[0] = 1;
        return 1;
    }
    for (uint8_t i = 0; i < radius; i++) {
        int32_t dy = radius - i;
        int32_t s = (int32_t)radius * radius + radius - dy * dy;
        int32_t x = 0;
        while ((x + 1) * (x + 1) <= s)
            x++;
        inset[i] = (x >= radius) ? 0 : (uint8_t)(radius - x);
        if (inset[i] > 0)
            rows = i + 1;
    }
    return rows;
}

void gfx_drawRoundRect(point_t start, uint16_t width, uint16_t height,
                       uint8_t radius, color_t color, bool fill)
{
    uint8_t inset[8];
    uint16_t smaller = (width < height) ? width : height;

    if (width == 0 || height == 0)
        return;
    if (radius > smaller / 2)
        radius = (uint8_t)(smaller / 2);
    if (radius > 8)
        radius = 8;
    if (radius == 0) {
        gfx_drawRect(start, width, height, color, fill);
        return;
    }

    uint8_t rows = _cornerInsets(radius, inset);
    int16_t x = start.x, y = start.y;
    int16_t yb = (int16_t)(y + height - 1);

    if (fill) {
        // The corner rows, narrower, then one block between them
        for (uint8_t i = 0; i < rows; i++) {
            uint16_t w = (uint16_t)(width - 2 * inset[i]);
            point_t top = { (int16_t)(x + inset[i]), (int16_t)(y + i) };
            point_t bot = { (int16_t)(x + inset[i]), (int16_t)(yb - i) };
            gfx_drawRect(top, w, 1, color, true);
            if (bot.y != top.y)
                gfx_drawRect(bot, w, 1, color, true);
        }
        if (height > 2 * rows) {
            point_t mid = { x, (int16_t)(y + rows) };
            gfx_drawRect(mid, width, (uint16_t)(height - 2 * rows), color,
                         true);
        }
        return;
    }

    // Outline: top and bottom edges, the steps of each corner, the sides
    uint16_t edge = (uint16_t)(width - 2 * inset[0]);
    point_t top = { (int16_t)(x + inset[0]), y };
    point_t bot = { (int16_t)(x + inset[0]), yb };
    gfx_drawRect(top, edge, 1, color, true);
    gfx_drawRect(bot, edge, 1, color, true);
    for (uint8_t i = 1; i <= rows && i < height; i++) {
        uint8_t in = (i < rows) ? inset[i] : 0;
        uint8_t run = (inset[i - 1] > in) ? (uint8_t)(inset[i - 1] - in) : 1;
        point_t l = { (int16_t)(x + in), (int16_t)(y + i) };
        point_t r = { (int16_t)(x + width - in - run), (int16_t)(y + i) };
        gfx_drawRect(l, run, 1, color, true);
        gfx_drawRect(r, run, 1, color, true);
        l.y = r.y = (int16_t)(yb - i);
        gfx_drawRect(l, run, 1, color, true);
        gfx_drawRect(r, run, 1, color, true);
    }
    if (height > 2 * rows + 2) {
        uint16_t side = (uint16_t)(height - 2 * rows - 2);
        point_t l = { x, (int16_t)(y + rows + 1) };
        point_t r = { (int16_t)(x + width - 1), (int16_t)(y + rows + 1) };
        gfx_drawRect(l, 1, side, color, true);
        gfx_drawRect(r, 1, side, color, true);
    }
}

color_t gfx_blend(color_t fg, color_t bg, uint8_t amount)
{
#ifdef CONFIG_PIX_FMT_RGB565
    color_t out;
    out.r = (uint8_t)((fg.r * amount + bg.r * (255 - amount) + 127) / 255);
    out.g = (uint8_t)((fg.g * amount + bg.g * (255 - amount) + 127) / 255);
    out.b = (uint8_t)((fg.b * amount + bg.b * (255 - amount) + 127) / 255);
    out.alpha = 255;
    return out;
#else
    color_t out = (amount >= 128) ? fg : bg;
    out.alpha = 255;
    return out;
#endif
}

void gfx_drawBatteryIcon(point_t start, uint16_t width, uint16_t height,
                         uint8_t percentage, color_t outline, color_t fill)
{
    if (width < 8)
        width = 8;
    if (height < 6)
        height = 6;
    if (percentage > 100)
        percentage = 100;

    gfx_drawRoundRect(start, width, height, 1, outline, false);

    // The tip: a third of the height, at least 2 px, centred
    uint16_t tipH = (uint16_t)(height / 3);
    if (tipH < 2)
        tipH = 2;
    if ((height - tipH) % 2)
        tipH++;
    point_t tip = { (int16_t)(start.x + width),
                    (int16_t)(start.y + (height - tipH) / 2) };
    gfx_drawRect(tip, 2, tipH, outline, true);

    // The charge, inside a one pixel gap
    uint16_t inner = (uint16_t)(width - 4);
    uint16_t w = (uint16_t)((inner * percentage + 50) / 100);
    if (percentage > 0 && w == 0)
        w = 1;
    if (w > 0) {
        point_t f = { (int16_t)(start.x + 2), (int16_t)(start.y + 2) };
        gfx_drawRect(f, w, (uint16_t)(height - 4), fill, true);
    }
}

uint16_t gfx_drawSignalBars(point_t start, uint8_t height, uint8_t bars,
                            uint8_t lit, color_t on, color_t off)
{
    if (bars == 0)
        return 0;
    for (uint8_t b = 0; b < bars; b++) {
        uint16_t h = (uint16_t)((height * (b + 1u) + bars - 1u) / bars);
        if (h == 0)
            h = 1;
        point_t p = { (int16_t)(start.x + b * 3),
                      (int16_t)(start.y + height - h) };
        gfx_drawRect(p, 2, h, (b < lit) ? on : off, true);
    }
    return (uint16_t)(bars * 3 - 1);
}

void gfx_drawLockIcon(point_t start, color_t color)
{
    // Shackle: an arch three pixels wide on top of the body
    point_t arch = { (int16_t)(start.x + 2), start.y };
    gfx_drawRect(arch, 3, 1, color, true);
    point_t l = { (int16_t)(start.x + 1), (int16_t)(start.y + 1) };
    point_t r = { (int16_t)(start.x + 5), (int16_t)(start.y + 1) };
    gfx_drawRect(l, 1, 3, color, true);
    gfx_drawRect(r, 1, 3, color, true);
    // Body, with its keyhole in the background colour
    point_t body = { start.x, (int16_t)(start.y + 4) };
    gfx_drawRoundRect(body, 7, 5, 1, color, true);
    point_t hole = { (int16_t)(start.x + 3), (int16_t)(start.y + 5) };
    gfx_drawRect(hole, 1, 2, GFX_COLOR_BG, true);
}

void gfx_drawHLine(int16_t y, uint16_t height, color_t color)
{
    point_t start = { 0, y };
    gfx_drawRect(start, CONFIG_SCREEN_WIDTH, height, color, 1);
}

void gfx_drawVLine(int16_t x, uint16_t width, color_t color)
{
    point_t start = { x, 0 };
    gfx_drawRect(start, width, CONFIG_SCREEN_HEIGHT, color, 1);
}

/**
 * Compute the pixel size of the first text line
 * @param f: font used as the source of glyphs
 * @param text: the input text
 * @param length: the length of the input text, used for boundary checking
 * @param max_width: right-edge pixel limit for line measurement
 */
static inline uint16_t get_line_size(GFXfont f, const char *text,
                                     uint16_t length, uint16_t max_width)
{
    uint16_t line_size = 0;
    for (unsigned i = 0; i < length && text[i] != '\n' && text[i] != '\r';
         i++) {
        if (text[i] < f.first || text[i] > f.last)
            continue;
        GFXglyph glyph = f.glyph[text[i] - f.first];
        if (line_size + glyph.xAdvance <= max_width)
            line_size += glyph.xAdvance;
        else
            break;
    }

    return line_size;
}

/**
 * Compute the start x coordinate of a new line of given pixel size
 * @param alignment: enum representing the text alignment
 * @param line_size: the size of the current text line in pixels
 * @param startx: left-edge x position of the text block
 * @param max_width: right-edge pixel limit (width of the text region)
 */
static inline uint16_t get_reset_x(textAlign_t alignment, uint16_t line_size,
                                   uint16_t startx, uint16_t max_width)
{
    switch (alignment) {
        case TEXT_ALIGN_LEFT:
            return startx;
        case TEXT_ALIGN_CENTER:
            return (max_width - line_size) / 2;
        case TEXT_ALIGN_RIGHT:
            return max_width - line_size - startx;
    }

    return 0;
}

uint8_t gfx_getFontHeight(fontSize_t size)
{
    GFXfont f = fonts[size];
    GFXglyph glyph = f.glyph['|' - f.first];
    return glyph.height;
}

uint8_t gfx_getCapHeight(fontSize_t size)
{
    GFXfont f = fonts[size];
    if ('H' < f.first || 'H' > f.last)
        return gfx_getFontHeight(size);
    GFXglyph glyph = f.glyph['H' - f.first];
    return glyph.height;
}

uint16_t gfx_getTextWidth(fontSize_t size, const char *buf)
{
    GFXfont f = fonts[size];
    return get_line_size(f, buf, strlen(buf), CONFIG_SCREEN_WIDTH);
}

point_t gfx_printBuffer(point_t start, fontSize_t size, textAlign_t alignment,
                        color_t color, const char *buf)
{
    return gfx_printBufferClipped(start, size, alignment, color, buf,
                                  CONFIG_SCREEN_WIDTH, 0,
                                  CONFIG_SCREEN_HEIGHT - 1);
}

uint16_t gfx_measureText(fontSize_t size, const char *buf, uint16_t start_x,
                         uint16_t max_x, size_t char_count)
{
    GFXfont f = fonts[size];
    size_t len = strlen(buf);
    if (char_count < len)
        len = char_count;

    uint16_t cur_x = start_x;
    uint16_t cur_y = (uint16_t)f.yAdvance;

    for (unsigned i = 0; i < len; i++) {
        char c = buf[i];

        if (c == '\n') {
            cur_x = start_x;
            cur_y += (uint16_t)f.yAdvance;
            continue;
        } else if (c == '\r') {
            cur_x = start_x;
            continue;
        }

        if (c < f.first || c > f.last)
            continue;
        GFXglyph glyph = f.glyph[c - f.first];

        if (cur_x + glyph.xAdvance > max_x) {
            cur_x = start_x;
            cur_y += (uint16_t)f.yAdvance;
        }

        cur_x += glyph.xAdvance;
    }

    return cur_y;
}

int16_t gfx_scrollOffsetForCursor(fontSize_t size, const char *buf,
                                  size_t cursor_pos, uint16_t start_x,
                                  uint16_t max_x, int16_t visible_h)
{
    /* Measuring cursor_pos + 1 characters yields the y extent of the line the
     * cursor sits on, so guard the increment against wrapping. */
    size_t count = (cursor_pos == SIZE_MAX) ? SIZE_MAX : cursor_pos + 1;
    uint16_t cursor_y = gfx_measureText(size, buf, start_x, max_x, count);

    if ((int16_t)cursor_y > visible_h)
        return (int16_t)cursor_y - visible_h;

    return 0;
}

point_t gfx_printBufferClipped(point_t start, fontSize_t size,
                               textAlign_t alignment, color_t color,
                               const char *buf, uint16_t max_x,
                               int16_t clip_top_y, int16_t clip_bot_y)
{
    GFXfont f = fonts[size];

    size_t len = strlen(buf);

    uint16_t line_size = get_line_size(f, buf, (uint16_t)len, max_x);
    uint16_t max_line_size = line_size;
    uint16_t origin_x = start.x;
    uint16_t reset_x = get_reset_x(alignment, line_size, origin_x, max_x);
    start.x = reset_x;
    int16_t saved_start_y = start.y;
    uint16_t line_h = 0;
#ifdef CONFIG_GFX_DISPLAY_LIST
    /* Each line as drawn: where it starts, its characters, how wide */
    bool dlText = (dlDepth == 0);
    char dlChars[64];
    unsigned dlN = 0;
    int16_t dlX = (int16_t)start.x, dlY = start.y;
    uint16_t dlW = 0;
#define DL_TEXT_LINE()                                  \
    do {                                                \
        if (dlText && dlN > 0) {                        \
            uint8_t *p = dlItem(GFX_DL_TEXT, 19 + dlN); \
            if (p != NULL) {                            \
                *p++ = (uint8_t)size;                   \
                *p++ = (uint8_t)alignment;              \
                p = dlPut16(p, dlX);                    \
                p = dlPut16(p, dlY);                    \
                p = dlPut16(p, dlW);                    \
                p = dlPut16(p, clip_top_y);             \
                p = dlPut16(p, clip_bot_y);             \
                p = dlPut16(p, max_x);                  \
                p = dlColour(p, color);                 \
                *p++ = (uint8_t)dlN;                    \
                memcpy(p, dlChars, dlN);                \
            }                                           \
        }                                               \
        dlN = 0;                                        \
        dlW = 0;                                        \
    } while (0)
#else
#define DL_TEXT_LINE() ((void)0)
#endif
    DL_ENTER();

    for (unsigned i = 0; i < len; i++) {
        /* Even the topmost pixel of the next glyph falls below clip_bot_y. */
        if ((int16_t)(start.y - (int16_t)f.yAdvance) > clip_bot_y)
            break;

        char c = buf[i];

        /* Handle control characters before accessing the glyph table. */
        if (c == '\n') {
            DL_TEXT_LINE();
            if (line_size > max_line_size)
                max_line_size = line_size;
            line_size = get_line_size(f, &buf[i + 1], (uint16_t)(len - (i + 1)),
                                      max_x);
            if (alignment == TEXT_ALIGN_CENTER
                || alignment == TEXT_ALIGN_RIGHT) {
                start.x = reset_x = get_reset_x(alignment, line_size, origin_x,
                                                max_x);
            } else {
                start.x = reset_x;
            }
            start.y += f.yAdvance;
#ifdef CONFIG_GFX_DISPLAY_LIST
            dlX = (int16_t)start.x;
            dlY = start.y;
#endif
            continue;
        } else if (c == '\r') {
            DL_TEXT_LINE();
            start.x = reset_x;
#ifdef CONFIG_GFX_DISPLAY_LIST
            dlX = (int16_t)start.x;
#endif
            continue;
        }

        if (c < f.first || c > f.last)
            continue;
        GFXglyph glyph = f.glyph[c - f.first];
        uint8_t *bitmap = f.bitmap;

        uint16_t bo = glyph.bitmapOffset;
        uint8_t w = glyph.width, h = glyph.height;
        int8_t xo = glyph.xOffset, yo = glyph.yOffset;
        uint8_t xx, yy, bits = 0, bit = 0;
        line_h = h;

        /* Wrap when the glyph would exceed the right-edge limit. */
        if (start.x + glyph.xAdvance > max_x) {
            DL_TEXT_LINE();
            if (line_size > max_line_size)
                max_line_size = line_size;
            line_size = get_line_size(f, &buf[i], (uint16_t)(len - i), max_x);
            start.x = reset_x = get_reset_x(alignment, line_size, origin_x,
                                            max_x);
            start.y += f.yAdvance;
#ifdef CONFIG_GFX_DISPLAY_LIST
            dlX = (int16_t)start.x;
            dlY = start.y;
#endif
        }
#ifdef CONFIG_GFX_DISPLAY_LIST
        if (dlN == sizeof(dlChars)) {
            DL_TEXT_LINE();
            dlX = (int16_t)start.x;
        }
        dlChars[dlN++] = c;
        dlW += glyph.xAdvance;
#endif

        /* Draw pixels, suppressing those outside the clip window. */
        for (yy = 0; yy < h; yy++) {
            for (xx = 0; xx < w; xx++) {
                if (!(bit++ & 7))
                    bits = bitmap[bo++];

                if (bits & 0x80) {
                    int16_t px = (int16_t)(start.x + xo + xx);
                    int16_t py = (int16_t)(start.y + yo + yy);

                    if (py >= clip_top_y && py <= clip_bot_y && py >= 0
                        && px >= 0 && px < (int16_t)max_x) {
                        point_t pos = { (uint16_t)px, (uint16_t)py };
                        gfx_setPixel(pos, color);
                    }
                }

                bits <<= 1;
            }
        }

        start.x += glyph.xAdvance;
    }
    DL_TEXT_LINE();
    DL_LEAVE();
#undef DL_TEXT_LINE

    if (line_size > max_line_size)
        max_line_size = line_size;
    point_t text_size = { 0, 0 };
    text_size.x = max_line_size;
    text_size.y = (start.y - saved_start_y) + line_h;
    return text_size;
}

point_t gfx_print(point_t start, fontSize_t size, textAlign_t alignment,
                  color_t color, const char *fmt, ...)
{
    // Get format string and arguments from var char
    va_list ap;
    va_start(ap, fmt);
    vsniprintf(text, sizeof(text) - 1, fmt, ap);
    va_end(ap);

    return gfx_printBuffer(start, size, alignment, color, text);
}

point_t gfx_printLine(uint8_t cur, uint8_t tot, int16_t startY, int16_t endY,
                      int16_t startX, fontSize_t size, textAlign_t alignment,
                      color_t color, const char *fmt, ...)
{
    // Get format string and arguments from var char
    va_list ap;
    va_start(ap, fmt);
    vsniprintf(text, sizeof(text) - 1, fmt, ap);
    va_end(ap);

    // Estimate font height by reading the gliph | height
    uint8_t fontH = gfx_getFontHeight(size);

    // If endY is 0 set it to default value = CONFIG_SCREEN_HEIGHT
    if (endY == 0)
        endY = CONFIG_SCREEN_HEIGHT;

    // Calculate print coordinates
    int16_t height = endY - startY;
    // to print 2 lines we need 3 padding spaces
    int16_t gap = (height - (fontH * tot)) / (tot + 1);
    // We need a gap and a line height for each line
    int16_t printY = startY + (cur * (gap + fontH));

    point_t start = { startX, printY };
    return gfx_printBuffer(start, size, alignment, color, text);
}

// Print an error message to the center of the screen, in a rounded red
// (when possible) frame
void gfx_printError(const char *text, fontSize_t size)
{
    // 16 px box padding
    uint16_t box_padding = 16;
    color_t white = { 236, 240, 245, 255 };
    color_t red = { 246, 84, 76, 255 };
    point_t start = { 0, CONFIG_SCREEN_HEIGHT / 2 + 5 };

    // Print the error message
    point_t text_size = gfx_print(start, size, TEXT_ALIGN_CENTER, white, text);
    text_size.x += box_padding;
    text_size.y += box_padding;
    point_t box_start = { 0, 0 };
    box_start.x = (CONFIG_SCREEN_WIDTH / 2) - (text_size.x / 2);
    box_start.y = (CONFIG_SCREEN_HEIGHT / 2) - (text_size.y / 2);
    // Draw the error box
    gfx_drawRoundRect(box_start, text_size.x, text_size.y, 3, red, false);
}

point_t gfx_drawSymbol(point_t start, symbolSize_t size, textAlign_t alignment,
                       color_t color, symbol_t symbol)
{
    /*
     * Symbol tables come immediately after fonts in the general font table.
     * But, to prevent errors where symbol size is used instead of font size and
     * vice-versa, their enums are separate. The trickery below is used to put
     * together again the two enums in a single consecutive index.
     *
     * TODO: improve this.
     */
    int symSize = size + FONT_SIZE_NUM;
    char buffer[2] = { 0 };
    uint16_t origin_x = start.x;

    buffer[0] = (char)symbol;
    point_t adv = gfx_printBuffer(start, symSize, alignment, color, buffer);
    return (point_t){ origin_x + adv.x, start.y };
}

/*
 * Function to draw battery of arbitrary size
 * starting coordinates are relative to the top left point.
 *
 *  ****************       |
 * *                *      |
 * *  *******       *      |
 * *  *******       **     |
 * *  *******       **     | <-- Height (px)
 * *  *******       *      |
 * *                *      |
 *  ****************       |
 *
 * __________________
 *
 * ^
 * |
 *
 * Width (px)
 *
 */
void gfx_drawBattery(point_t start, uint16_t width, uint16_t height,
                     uint8_t percentage)
{
    color_t white = { 255, 255, 255, 255 };
    color_t black = GFX_COLOR_BG;

    // Cap percentage to 1
    percentage = (percentage > 100) ? 100 : percentage;

#ifdef CONFIG_PIX_FMT_RGB565
    color_t green = { 64, 214, 150, 255 };
    color_t yellow = { 250, 190, 50, 255 };
    color_t red = { 246, 84, 76, 255 };

    // Select color according to percentage
    color_t bat_color = yellow;
    if (percentage < 30)
        bat_color = red;
    else if (percentage > 60)
        bat_color = green;
#elif defined CONFIG_PIX_FMT_BW
    color_t bat_color = white;
#endif

    // Draw the battery outline
    gfx_drawRect(start, width, height, white, false);

    // Draw the battery fill
    point_t fill_start;
    fill_start.x = start.x + 2;
    fill_start.y = start.y + 2;
    int fillWidth = ((width - 4) * percentage) / 100;
    gfx_drawRect(fill_start, fillWidth, height - 4, bat_color, true);

    // Round corners
    point_t top_left = start;
    point_t top_right = start;
    point_t bottom_left = start;
    point_t bottom_right = start;

    top_right.x += width - 1;
    bottom_left.y += height - 1;
    bottom_right.x += width - 1;
    bottom_right.y += height - 1;

    gfx_setPixel(top_left, black);
    gfx_setPixel(top_right, black);
    gfx_setPixel(bottom_left, black);
    gfx_setPixel(bottom_right, black);

    // Draw the button
    point_t button_start;
    point_t button_end;

    button_start.x = start.x + width;
    button_start.y = start.y + height / 2 - (height / 8) - 1 + (height % 2);
    button_end.x = start.x + width;
    button_end.y = start.y + height / 2 + (height / 8);
    gfx_drawLine(button_start, button_end, white);
}

/*
 * Function to draw RSSI-meter of arbitrary size
 * starting coordinates are relative to the top left point.
 *
 * *     *     *     *     *     *     *     *      *      *      *|
 * ***********                 <-- Volume (optional)               |
 * ***************             <-- Squelch                         |
 * ***************                                                 |
 * ******************************************                      |
 * ******************************************    <- RSSI           |
 * ******************************************                      |  <-- Height (px)
 * ******************************************                      |
 * 1     2     3     4     5     6     7     8     9     +10    +20|
 * _________________________________________________________________
 *
 * ^
 * |
 *
 * Width (px)
 *
 */
void gfx_drawSmeter(point_t start, uint16_t width, uint16_t height, rssi_t rssi,
                    uint8_t squelch, uint8_t volume, bool drawVolume,
                    color_t color)
{
    color_t white = { 255, 255, 255, 255 };
    color_t yellow = { 250, 180, 19, 255 };
    color_t red = { 255, 0, 0, 255 };

    fontSize_t font = FONT_SIZE_5PT;
    uint8_t font_height = gfx_getFontHeight(font);
    uint16_t bar_height = (height - 3 - font_height);

    uint16_t bar_height_divider = drawVolume ? 7 : 6;

    // S-level marks and numbers
    for (int i = 0; i < 12; i++) {
        color_t color = (i % 3 == 0) ? yellow : white;
        color = (i > 9) ? red : color;
        point_t pixel_pos = start;
        pixel_pos.x += i * (width - 1) / 11;
        gfx_setPixel(pixel_pos, color);
        pixel_pos.y += height;
        if (i == 10) {
            pixel_pos.x -= 8;
            gfx_print(pixel_pos, font, TEXT_ALIGN_LEFT, color, "+%d", i);
        } else if (i == 11) {
            pixel_pos.x -= 10;
            gfx_print(pixel_pos, font, TEXT_ALIGN_LEFT, red, "+20");
        } else
            gfx_print(pixel_pos, font, TEXT_ALIGN_LEFT, color, "%d", i);
        if (i == 10) {
            pixel_pos.x += 8;
        }
    }

    uint16_t volume_height = drawVolume ? bar_height / bar_height_divider : 0;
    if (drawVolume) {
        // Speaker Volume Bar
        uint16_t volume_width = (width * volume) / 255;
        point_t volume_pos = { start.x, (uint8_t)(start.y + 2) };
        gfx_drawRect(volume_pos, volume_width, volume_height, white, true);
    }

    // Squelch bar
    uint16_t squelch_height = bar_height * 2 / bar_height_divider;
    uint16_t squelch_width = (width * squelch) / 15;
    point_t squelch_pos = { start.x, (uint8_t)(start.y + 2 + volume_height) };
    gfx_drawRect(squelch_pos, squelch_width, squelch_height, color, true);

    // RSSI bar
    uint16_t rssi_height = bar_height * 4 / bar_height_divider;
    uint16_t rssi_width = (rssiToSlevel(rssi) * (width - 1) / 11);
    point_t rssi_pos = { start.x, (uint8_t)(start.y + 2 + squelch_height
                                            + volume_height) };
    gfx_drawRect(rssi_pos, rssi_width, rssi_height, white, true);
}

/*
 * Function to draw RSSI-meter with level-meter of arbitrary size
 * Version without squelch bar for digital protocols
 * starting coordinates are relative to the top left point.
 *
 * ******************************************    <- volume         |
 * *             *                *               *               *|
 * ******************************************                      |
 * ******************************************    <- level          |
 * ******************************************                      |
 * ******************************************                      |
 * *             *                *               *               *|
 * ******************************************                      |  <-- Height (px)
 * ******************************************    <- RSSI           |
 * ******************************************                      |
 * ******************************************                      |
 * 1     2     3     4     5     6     7     8     9     +10    +20|
 * _________________________________________________________________
 *
 * ^
 * |
 *
 * Width (px)
 *
 */
void gfx_drawSmeterLevel(point_t start, uint16_t width, uint16_t height,
                         rssi_t rssi, uint8_t level, uint8_t volume,
                         bool drawVolume)
{
    static const smeterColors_t colors = {
        .volume = { 255, 255, 255, 255 },
        .level = { 0, 255, 0, 255 },
        .rssi = { 255, 255, 255, 255 },
        .marks = { 255, 255, 255, 255 },
        .majorMark = { 250, 180, 19, 255 },
        .overMark = { 255, 0, 0, 255 },
    };

    gfx_drawSmeterLevelColors(start, width, height, rssi, level, volume,
                              drawVolume, &colors);
}

void gfx_drawSmeterLevelColors(point_t start, uint16_t width, uint16_t height,
                               rssi_t rssi, uint8_t level, uint8_t volume,
                               bool drawVolume, const smeterColors_t *colors)
{
    color_t white = colors->marks;

    fontSize_t font = FONT_SIZE_5PT;
    uint8_t font_height = gfx_getFontHeight(font);
    uint16_t bar_height = (height - 6 - font_height);
    uint16_t bar_height_divider = drawVolume ? 7 : 6;

    uint16_t volume_height = drawVolume ? bar_height / bar_height_divider : 0;
    if (drawVolume) {
        // Speaker Volume Bar
        uint16_t volume_width = (width * volume) / 255;
        point_t volume_pos = start;
        gfx_drawRect(volume_pos, volume_width, volume_height, colors->volume,
                     true);
    }

    // Level meter marks
    for (int i = 0; i <= 4; i++) {
        point_t pixel_pos = { start.x, (uint8_t)(start.y + volume_height) };
        pixel_pos.x += i * (width - 1) / 4;
        gfx_setPixel(pixel_pos, white);
        pixel_pos.y += ((bar_height / bar_height_divider * 3) + 3);
        gfx_setPixel(pixel_pos, white);
    }
    // Level bar
    uint16_t level_height = bar_height * 3 / bar_height_divider;
    uint16_t level_width = (width * level) / 255;
    point_t level_pos = { start.x, (uint8_t)(start.y + 2 + volume_height) };
    gfx_drawRect(level_pos, level_width, level_height, colors->level, true);

    // RSSI bar
    uint16_t rssi_height = bar_height * 3 / bar_height_divider;
    uint16_t rssi_width = (rssiToSlevel(rssi) * (width - 1) / 11);
    point_t rssi_pos = { start.x, (uint8_t)(start.y + 5 + level_height
                                            + volume_height) };
    gfx_drawRect(rssi_pos, rssi_width, rssi_height, colors->rssi, true);
    // S-level marks and numbers
    for (int i = 0; i < 12; i++) {
        color_t color = (i % 3 == 0) ? colors->majorMark : white;
        color = (i > 9) ? colors->overMark : color;
        point_t pixel_pos = start;
        pixel_pos.x += i * (width - 1) / 11;
        pixel_pos.y += height;

        if (i == 10) {
            pixel_pos.x -= 8;
            gfx_print(pixel_pos, font, TEXT_ALIGN_LEFT, color, "+%d", i);
        } else if (i == 11) {
            pixel_pos.x -= 10;
            gfx_print(pixel_pos, font, TEXT_ALIGN_LEFT, colors->overMark,
                      "+20");
        } else
            gfx_print(pixel_pos, font, TEXT_ALIGN_LEFT, color, "%d", i);
        if (i == 10) {
            pixel_pos.x += 8;
        }
    }
}

/*
 * Function to draw GPS satellites snr bar graph of arbitrary size
 * starting coordinates are relative to the top left point.
 *
 * ****            |
 * ****      ****  |
 * **** **** ****  |  <-- Height (px)
 * **** **** ****  |
 * **** **** ****  |
 * **** **** ****  |
 *                 |
 *  N    N+1  N+2  |
 * __________________
 *
 * ^
 * |
 *
 * Width (px)
 *
 */
void gfx_drawGPSgraph(point_t start, uint16_t width, uint16_t height,
                      gpssat_t *sats, uint32_t active_sats)
{
    color_t white = { 255, 255, 255, 255 };
    color_t yellow = { 250, 180, 19, 255 };

    // SNR Bars and satellite identifiers
    uint8_t bar_width = (width - 26) / 12;
    uint8_t bar_height = 1;
    for (int i = 0; i < 12; i++) {
        bar_height = (height - 8) * sats[i].snr / 100 + 1;
        point_t bar_pos = start;
        bar_pos.x += 2 + i * (bar_width + 2);
        bar_pos.y += (height - 8) - bar_height;
        color_t bar_color = (active_sats & 1 << (sats[i].id - 1)) ? yellow :
                                                                    white;
        gfx_drawRect(bar_pos, bar_width, bar_height, bar_color, true);
        point_t id_pos = { bar_pos.x, (uint8_t)(start.y + height) };
        gfx_print(id_pos, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, bar_color, "%2d ",
                  sats[i].id);
    }
    uint8_t bars_width = 9 + 11 * (bar_width + 2);
    point_t left_line_end = start;
    point_t right_line_start = start;
    point_t right_line_end = start;

    left_line_end.y += height - 9;
    right_line_start.x += bars_width;
    right_line_end.x += bars_width;
    right_line_end.y += height - 9;

    gfx_drawLine(start, left_line_end, white);
    gfx_drawLine(right_line_start, right_line_end, white);
}

void gfx_drawGPScompass(point_t start, uint16_t radius, float deg, bool active)
{
    color_t white = { 255, 255, 255, 255 };
    color_t black = GFX_COLOR_BG;
    color_t yellow = { 250, 180, 19, 255 };

    // Compass circle
    point_t circle_pos = start;
    circle_pos.x += radius + 1;
    circle_pos.y += radius + 3;
    gfx_drawCircle(circle_pos, radius, white);
    point_t n_box = { (uint8_t)(start.x + radius - 5), start.y };
    gfx_drawRect(n_box, 13, 13, black, true);
    float needle_radius = radius - 4;
    if (active) {
        // Needle
        deg -= 90.0f;
        point_t p1 = { (uint8_t)(circle_pos.x + needle_radius * COS(deg)),
                       (uint8_t)(circle_pos.y + needle_radius * SIN(deg)) };
        point_t p2 = {
            (uint8_t)(circle_pos.x + needle_radius * COS(deg + 145.0f)),
            (uint8_t)(circle_pos.y + needle_radius * SIN(deg + 145.0f))
        };
        point_t p3 = {
            (uint8_t)(circle_pos.x + needle_radius / 2 * COS(deg + 180.0f)),
            (uint8_t)(circle_pos.y + needle_radius / 2 * SIN(deg + 180.0f))
        };
        point_t p4 = {
            (uint8_t)(circle_pos.x + needle_radius * COS(deg - 145.0f)),
            (uint8_t)(circle_pos.y + needle_radius * SIN(deg - 145.0f))
        };
        gfx_drawLine(p1, p2, yellow);
        gfx_drawLine(p2, p3, yellow);
        gfx_drawLine(p3, p4, yellow);
        gfx_drawLine(p4, p1, yellow);
    }
    // North indicator
    point_t n_pos = { (uint8_t)(start.x + radius - 3), (uint8_t)(start.y + 7) };
    gfx_print(n_pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, white, "N");
}

void gfx_plotData(point_t start, uint16_t width, uint16_t height,
                  const int16_t *data, size_t len)
{
    uint16_t horizontal_pos = start.x;
    color_t white = { 255, 255, 255, 255 };
    point_t prev_pos = { 0, 0 };
    point_t pos = { 0, 0 };
    bool first_iteration = true;
    for (size_t i = 0; i < len; i++) {
        horizontal_pos++;
        if (horizontal_pos > (start.x + width))
            break;
        pos.x = horizontal_pos;
        pos.y = start.y + (height / 2)
              + ((data[i] * 4) / (2 * SHRT_MAX) * height);
        if (pos.y > CONFIG_SCREEN_HEIGHT)
            pos.y = CONFIG_SCREEN_HEIGHT;
        if (!first_iteration)
            gfx_drawLine(prev_pos, pos, white);
        prev_pos = pos;
        if (first_iteration)
            first_iteration = false;
    }
}

void gfx_drawQrCodeString(color_t color, color_t background_color,
                          const char *data)
{
    gfx_drawQrCodeBytes(color, background_color, (uint8_t *)data, strlen(data));
}

static inline uint8_t computeQrCodeVersion()
{
    /*
     * Calculate the maximum qr code version based on screen size
     * A qr code is square, thus we first determine the smallest screen side
     * Then we divide this size by two to get two screen pixels per qr code pixel
     * Then we subtract 4 from this for a border araund the qr code
     * We then subtract 17 which is based on the minimum qr code size of 21
     * But because every version increases the size by 4, we want to get 1
     * from version 1, thus (21 - 17) /4 = 1
     */
    size_t minSize = MIN(CONFIG_SCREEN_WIDTH, CONFIG_SCREEN_HEIGHT);
    return ((minSize / 2) - 4 - 17) / 4;
}

void gfx_drawQrCodeBytes(color_t color, color_t background_color, uint8_t *data,
                         uint16_t length)
{
    uint8_t qrcode_version = computeQrCodeVersion();
    uint8_t qrcodeData[qrcode_getBufferSize(qrcode_version)];
    QRCode qrcode;

    qrcode_initBytes(&qrcode, qrcodeData, qrcode_version, 0, data, length);

    point_t start = { .x = 0, .y = 0 };
    uint16_t qrcode_length = qrcode.size;
    uint16_t pixel_size = MIN(CONFIG_SCREEN_WIDTH, CONFIG_SCREEN_HEIGHT)
                        / (qrcode_length + 2);
    uint16_t offset_left = (CONFIG_SCREEN_WIDTH - (pixel_size * qrcode_length))
                         / 2;
    uint16_t offset_top = (CONFIG_SCREEN_HEIGHT - (pixel_size * qrcode_length))
                        / 2;

    gfx_drawRect(start, CONFIG_SCREEN_WIDTH, CONFIG_SCREEN_HEIGHT,
                 background_color, true);

    for (int i = 0; i < qrcode_length; i++) {
        for (int j = 0; j < qrcode_length; j++) {
            point_t origin = { offset_left + i * pixel_size,
                               offset_top + j * pixel_size };

            color_t pixel_color = qrcode_getModule(&qrcode, i, j) ?
                                      color :
                                      background_color;
            gfx_drawRect(origin, pixel_size, pixel_size, pixel_color, 1);
        }
    }
}
