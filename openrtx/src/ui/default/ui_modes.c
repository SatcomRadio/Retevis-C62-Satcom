/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Main screens of FM (CONFIG_UI_FM_SCREEN) and of DMR receive
 * (CONFIG_DMR_RX), drawn like the TETRA ones: the station large, what is
 * heard above it, and a meter of labelled bars at the bottom. For colour
 * screens of 128 lines or more.
 */

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "ui/ui_default.h"
#include "ui/utils.h"
#include "ui/ui_strings.h"

#if defined(CONFIG_UI_FM_SCREEN) || defined(CONFIG_DMR_RX) \
    || defined(CONFIG_NXDN_RX) || defined(CONFIG_P25) || defined(CONFIG_YSF) \
    || defined(CONFIG_DSTAR) || defined(CONFIG_SCAN) || defined(CONFIG_APRS) \
    || defined(CONFIG_PAGER) || defined(CONFIG_SPECTRUM) \
    || defined(CONFIG_BCAST_FM) || defined(CONFIG_FAST_COPY)

#include "core/airband.h"
#include "core/utils.h"
#ifdef CONFIG_TX_BAND_CHECK
#include "interfaces/radio.h"
#endif
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "rtx/rtx.h"
#include "interfaces/audio.h"
#include "core/bcast.h"
#include "core/dtmf.h"
#include "core/replay.h"
#ifdef CONFIG_FAST_COPY
#include "core/fast_copy.h"
#endif
#ifdef CONFIG_SPECTRUM
#include "core/spectrum.h"
#endif
#ifdef CONFIG_APRS
#include "core/aprs.h"
#endif
#ifdef CONFIG_PAGER
#include "core/pager.h"
#endif
#ifdef CONFIG_CHLIST
#include "core/chlist.h"
#endif
#ifdef CONFIG_DMR_RX
#include "protocols/DMR/DmrStatus.h"
#ifdef CONFIG_NXDN_RX
#include "protocols/NXDN/NxdnStatus.h"
#endif
#endif
#ifdef CONFIG_P25
#include "protocols/P25/P25Status.h"
#endif
/* Their channel routing getters, in every build */
#include "protocols/DMR/DmrTx.h"
#include "protocols/NXDN/NxdnTx.h"
#include "protocols/P25/P25Tx.h"
#ifdef CONFIG_YSF
#include "protocols/YSF/YsfStatus.h"
#include "protocols/YSF/YsfTx.h"
#endif
#ifdef CONFIG_DSTAR
#include "protocols/DSTAR/DstarStatus.h"
#ifdef CONFIG_DSTAR_TX
#include "protocols/DSTAR/DstarTx.h"
#endif
#endif
#ifdef UI_CALL_HISTORY
#include "protocols/TETRA/TetraCallStore.h"
#endif

/* Free horizontal span of the main top bar (exported by ui_main.c) */
extern uint16_t _ui_mainTopFreeLeft(void);
extern uint16_t _ui_mainTopFreeRight(void);

#if defined(CONFIG_UI_FM_SCREEN) || defined(CONFIG_DMR_RX) \
    || defined(CONFIG_NXDN_RX) || defined(CONFIG_P25) || defined(CONFIG_YSF) \
    || defined(CONFIG_DSTAR) || defined(CONFIG_BCAST_FM) \
    || defined(CONFIG_SCAN)
/** Traffic light colour of a reading (delegates to design system) */
static color_t _ui_mdTraffic(unsigned value, unsigned good, unsigned fair)
{
    return _ui_levelColor((uint16_t)value, (uint16_t)good, (uint16_t)fair);
}
#endif

/**
 * Width of a text in pixels, measured a few letters at a time:
 * gfx_getTextWidth() stops counting at the screen width.
 */
static uint16_t _ui_mdTextWidth(fontSize_t font, const char *text)
{
    char part[5];
    uint16_t width = 0;
    size_t len = strlen(text);

    for (size_t i = 0; i < len; i += sizeof(part) - 1) {
        snprintf(part, sizeof(part), "%s", text + i);
        width += gfx_getTextWidth(font, part);
    }
    return width;
}

#if defined(CONFIG_UI_FM_SCREEN) || defined(CONFIG_DMR_RX) \
    || defined(CONFIG_NXDN_RX) || defined(CONFIG_P25) || defined(CONFIG_YSF) \
    || defined(CONFIG_DSTAR) || defined(CONFIG_APRS) \
    || defined(CONFIG_FAST_COPY) || defined(CONFIG_BCAST_FM) \
    || defined(CONFIG_SCAN)
/** Shorten a text, in place, until it fits in width pixels */
static void _ui_mdFit(char *text, fontSize_t font, uint16_t width)
{
    size_t n = strlen(text);

    while (n > 0 && _ui_mdTextWidth(font, text) > width)
        text[--n] = '\0';
}
#endif

#if defined(CONFIG_UI_FM_SCREEN) || defined(CONFIG_DMR_RX) \
    || defined(CONFIG_NXDN_RX) || defined(CONFIG_P25) || defined(CONFIG_YSF) \
    || defined(CONFIG_DSTAR) || defined(CONFIG_FAST_COPY) \
    || defined(CONFIG_BCAST_FM)
/**
 * A large line, centred: an optional prefix in its colour, then the text,
 * in the largest font up to the given one that fits the screen, less a
 * margin on each side.
 */
/* Columns a shrunken large line is drawn in, to look bold (_ui_mdBigLine) */
#define BIG_BOLD_WIDTH 2

static void _ui_mdBigLine(point_t pos, fontSize_t largest, uint16_t margin,
                          const char *prefix, color_t cp, const char *text,
                          color_t ct)
{
    static const fontSize_t fonts[] = { FONT_SIZE_16PT, FONT_SIZE_12PT,
                                        FONT_SIZE_10PT, FONT_SIZE_8PT };
    uint16_t room = (uint16_t)(UI_SCREEN_W - 2 * (UI_MARGIN + margin));
    fontSize_t font = FONT_SIZE_8PT;
    uint16_t wp = 0, wt = 0;
    char fitted[40];

    /*
     * A text that does not fit the largest font takes a smaller one, drawn
     * a few times a pixel apart: as heavy as the largest (the fonts have no
     * bold), a pixel wider
     */
    uint16_t bold = 0;
    snprintf(fitted, sizeof(fitted), "%s", text);
    for (size_t i = 0; i < sizeof(fonts) / sizeof(fonts[0]); i++) {
        if (fonts[i] > largest)
            continue;
        font = fonts[i];
        bold = (font < largest) ? BIG_BOLD_WIDTH - 1 : 0;
        wp = (prefix != NULL) ? _ui_mdTextWidth(font, prefix) : 0;
        wt = _ui_mdTextWidth(font, fitted) + bold;
        if (wp + wt <= room)
            break;
    }
    if (wp + wt > room) {
        _ui_mdFit(fitted, font, (room > wp + bold) ? room - wp - bold : 0);
        wt = _ui_mdTextWidth(font, fitted) + bold;
    }

    int x = ((int)UI_SCREEN_W - wp - wt) / 2;
    pos.x = (int16_t)(x < 0 ? 0 : x);
    if (prefix != NULL)
        gfx_print(pos, font, TEXT_ALIGN_LEFT, cp, "%s", prefix);
    pos.x += (int16_t)wp;
    gfx_print(pos, font, TEXT_ALIGN_LEFT, ct, "%s", fitted);
    if (bold) {
        /* Two columns, two rows: strokes about as thick as the largest font's */
        point_t at = pos;
        for (uint16_t dy = 0; dy <= 1; dy++) {
            for (uint16_t dx = 0; dx < BIG_BOLD_WIDTH; dx++) {
                if (dx == 0 && dy == 0)
                    continue;
                at.x = (int16_t)(pos.x + dx);
                at.y = (int16_t)(pos.y + dy);
                gfx_print(at, font, TEXT_ALIGN_LEFT, ct, "%s", fitted);
            }
        }
    }
}
#endif

#if defined(CONFIG_UI_FM_SCREEN) || defined(CONFIG_DMR_RX) \
    || defined(CONFIG_NXDN_RX) || defined(CONFIG_P25) || defined(CONFIG_YSF) \
    || defined(CONFIG_DSTAR) || defined(CONFIG_FAST_COPY) \
    || defined(CONFIG_BCAST_FM) || defined(CONFIG_SCAN)
/** One badge in a horizontal badge strip */
struct mdBadge {
    char text[28];
    uint8_t kind;
};

/**
 * Draw a centred row of badges at top y, auto-fitting to UI_SCREEN_W -
 * 2 * UI_MARGIN so pills never overflow or collide.
 */
static void _ui_mdBadgeRow(int16_t top, struct mdBadge *b, size_t n)
{
#if CONFIG_SCREEN_HEIGHT > 127
    const fontSize_t font = FONT_SIZE_6PT;
#else
    const fontSize_t font = FONT_SIZE_5PT;
#endif
    const uint16_t maxW = (uint16_t)(UI_SCREEN_W - 2 * UI_MARGIN);

    if (n == 0)
        return;

    /* Pass 1: strip " ago" if row is too wide */
    for (;;) {
        uint16_t total = 0;
        for (size_t i = 0; i < n; i++)
            total += _ui_pillWidth(font, b[i].text) + ((i > 0) ? UI_GAP : 0);
        if (total <= maxW)
            break;

        bool trimmed = false;
        for (size_t i = 0; i < n; i++) {
            char *ago = strstr(b[i].text, " ago");
            if (ago != NULL) {
                *ago = '\0';
                trimmed = true;
            }
        }
        if (trimmed)
            continue;

        if (n <= 1) {
            uint16_t pad = (uint16_t)(_ui_pillHeight(font) / 3 + 1);
            uint16_t textRoom = (maxW > 2 * pad) ? (uint16_t)(maxW - 2 * pad) : 0;
            _ui_mdFit(b[0].text, font, textRoom);
            break;
        }
        /* Prefer keeping badge 0 (mode) and any WARN/TX badge at the tail */
        if (n > 2 && (b[n - 1].kind == UI_BADGE_WARN
                      || b[n - 1].kind == UI_BADGE_TX)) {
            memmove(&b[n - 2], &b[n - 1], sizeof(b[0]));
        }
        n--;
    }

    uint16_t total = 0;
    for (size_t i = 0; i < n; i++)
        total += _ui_pillWidth(font, b[i].text) + ((i > 0) ? UI_GAP : 0);

    int x = ((int)UI_SCREEN_W - (int)total) / 2;
    if (x < UI_MARGIN)
        x = UI_MARGIN;
    for (size_t i = 0; i < n; i++) {
        point_t p = { (int16_t)x, top };
        uint16_t w = _ui_drawBadge(p, b[i].text, b[i].kind);
        x += (int)(w + UI_GAP);
    }
}
#endif

#if defined(CONFIG_UI_FM_SCREEN) || defined(CONFIG_DMR_RX)
/**
 * Draw a compact badge inside the main top bar's free zone, advancing x.
 * Skips the badge if it would cross right.
 */
static uint16_t _ui_mdTopBadge(uint16_t x, uint16_t right, const char *text,
                               uint8_t kind)
{
#if CONFIG_SCREEN_HEIGHT > 127
    const fontSize_t font = FONT_SIZE_6PT;
    const int16_t top = 2;
#else
    const fontSize_t font = FONT_SIZE_5PT;
    const int16_t top = 1;
#endif
    uint16_t w = _ui_pillWidth(font, text);
    if (x + w > right)
        return x;
    point_t p = { (int16_t)x, top };
    _ui_drawBadge(p, text, kind);
    return (uint16_t)(x + w + UI_GAP);
}
#endif

#if defined(CONFIG_UI_FM_SCREEN)
/** Format S-level as amateur-radio S0..S9, S9+10, S9+20 */
static void _ui_mdSlevelStr(char *buf, size_t len, unsigned slevel)
{
    if (slevel <= 9u)
        snprintf(buf, len, "S%u", slevel);
    else if (slevel == 10u)
        snprintf(buf, len, "S9+10");
    else
        snprintf(buf, len, "S9+20");
}
#endif

#if defined(CONFIG_DMR_RX)
/** Pieces of a line of text, each in its colour */
struct mdPiece {
    char text[24];
    color_t color;
};

/** Print pieces centred on a line, two spaces apart */
static void _ui_mdPieces(point_t pos, fontSize_t font, const struct mdPiece *p,
                         size_t n)
{
    uint16_t gap = _ui_mdTextWidth(font, "  ");
    uint16_t total = 0;

    for (size_t i = 0; i < n; i++)
        total += _ui_mdTextWidth(font, p[i].text) + ((i > 0) ? gap : 0);

    int x = ((int)UI_SCREEN_W - total) / 2;
    pos.x = (int16_t)(x < 0 ? 0 : x);
    for (size_t i = 0; i < n; i++) {
        if (i > 0)
            pos.x += (int16_t)gap;
        gfx_print(pos, font, TEXT_ALIGN_LEFT, p[i].color, "%s", p[i].text);
        pos.x += (int16_t)_ui_mdTextWidth(font, p[i].text);
    }
}
#endif

#if defined(CONFIG_UI_FM_SCREEN) || defined(CONFIG_DMR_RX) \
    || defined(CONFIG_NXDN_RX) || defined(CONFIG_P25) || defined(CONFIG_YSF) \
    || defined(CONFIG_DSTAR)
/** Format compact power string ("5W" / "2.5W" / "RX only") */
static void _ui_mdPowerStr(char *buf, size_t len, const channel_t *ch)
{
    if (ch->rx_only) {
        snprintf(buf, len, "RX only");
        return;
    }
    uint32_t mw = ch->power;
    if (mw % 1000u == 0)
        snprintf(buf, len, "%luW", (unsigned long)(mw / 1000u));
    else
        snprintf(buf, len, "%lu.%luW", (unsigned long)(mw / 1000u),
                 (unsigned long)(mw % 1000u / 100u));
}
#endif

/*
 * The microphone's level for its bar, in decibels as a recording meter:
 * speech sits far below full scale (peaks of 1500 to 5000 of 32767 logged,
 * -27 to -16 dB), and on a straight scale the bar barely moved. Empty at
 * MIC_BAR_FLOOR_DB, full at MIC_BAR_TOP_DB below full scale: normal speech
 * fills it about half to nine tenths.
 */
#if defined(CONFIG_UI_FM_SCREEN) || defined(CONFIG_DMR_TX) \
    || defined(CONFIG_NXDN_TX) || defined(CONFIG_P25_TX) \
    || defined(CONFIG_YSF_TX) || defined(CONFIG_DSTAR_TX)
#define MIC_BAR_FLOOR_DB 44.0f
#define MIC_BAR_TOP_DB 14.0f

static unsigned _ui_micBar(void)
{
    unsigned level = platform_getMicLevel(); /* Peak / 128, 0 to 255 */
    if (level == 0)
        return 0;
    float db = 20.0f * log10f((float)level / 255.0f);
    float bar = (db + MIC_BAR_FLOOR_DB) / (MIC_BAR_FLOOR_DB - MIC_BAR_TOP_DB)
              * 255.0f;
    return (bar <= 0.0f) ? 0 : (bar >= 255.0f) ? 255 : (unsigned)bar;
}
#endif

#if defined(CONFIG_UI_FM_SCREEN) || defined(CONFIG_DMR_RX) \
    || defined(CONFIG_NXDN_RX) || defined(CONFIG_P25) || defined(CONFIG_YSF) \
    || defined(CONFIG_DSTAR) || defined(CONFIG_BCAST_FM)
/**
 * Bottom meter block matching the TETRA meter in ui_main.c:
 * bottom-anchored 10 px labelled segmented rows with a hairline above.
 *
 * @param mark: on the first reading, a squelch tick at this value (0: none).
 */
static void _ui_mdMeter(const char *l1, unsigned v1, unsigned max1, color_t c1,
                        unsigned mark, const char *l2, unsigned v2,
                        unsigned max2, color_t c2)
{
    int16_t row2 = (int16_t)(UI_SCREEN_H - 12);
    int16_t row1 = (int16_t)(row2 - 10);
#ifdef CONFIG_VOLUME_NOT_READ
    _ui_drawDivider((int16_t)(row1 - 3), UI_MARGIN,
                    (int16_t)(UI_SCREEN_W - UI_MARGIN - 1));
#else
    int16_t row0 = (int16_t)(row1 - 10);
    _ui_drawDivider((int16_t)(row0 - 3), UI_MARGIN,
                    (int16_t)(UI_SCREEN_W - UI_MARGIN - 1));
    _ui_drawLabeledMeter(row0, "VOL", last_state.volume, 255, UI_COLOR_TEXT_3);
#endif
    _ui_drawLabeledMeter(row1, l1, (uint16_t)v1, (uint16_t)max1, c1);
    if (mark > 0 && mark <= max1) {
        point_t mp = { 24, (int16_t)(row1 + 2) };
        _ui_drawMeterTick(mp, (uint16_t)(UI_SCREEN_W - UI_MARGIN - 24), 5,
                          (uint16_t)mark, (uint16_t)max1, UI_COLOR_WARN);
    }
    _ui_drawLabeledMeter(row2, l2, (uint16_t)v2, (uint16_t)max2, c2);
}
#endif

/** A frequency as text, MHz with 5 decimals */
static void _ui_mdFreq(char *buf, size_t len, uint32_t hz)
{
    snprintf(buf, len, "%lu.%05lu", (unsigned long)(hz / 1000000),
             (unsigned long)(hz % 1000000 / 10));
}

#if defined(CONFIG_UI_FM_SCREEN) || defined(CONFIG_DMR_RX) \
    || defined(CONFIG_NXDN_RX) || defined(CONFIG_P25) || defined(CONFIG_YSF) \
    || defined(CONFIG_DSTAR) || defined(CONFIG_SCAN)
/**
 * A frequency on the big line: MHz with 3 decimals in the big font, the last
 * 2 digits (10 Hz) smaller in a softer ink, all centred.
 */
static void _ui_mdBigFreq(point_t pos, uint32_t hz, color_t mainCol,
                          color_t tailCol)
{
    char big[12], small[4];
    snprintf(big, sizeof(big), "%lu.%03lu", (unsigned long)(hz / 1000000),
             (unsigned long)(hz % 1000000 / 1000));
    snprintf(small, sizeof(small), "%02lu", (unsigned long)(hz % 1000 / 10));

    uint16_t wb = _ui_mdTextWidth(FONT_SIZE_16PT, big);
    uint16_t ws = _ui_mdTextWidth(FONT_SIZE_10PT, small);
    int x = ((int)UI_SCREEN_W - wb - ws - 2) / 2;
    pos.x = (int16_t)(x < 0 ? 0 : x);
    gfx_print(pos, FONT_SIZE_16PT, TEXT_ALIGN_LEFT, mainCol, "%s", big);
    pos.x += (int16_t)(wb + 2);
    gfx_print(pos, FONT_SIZE_10PT, TEXT_ALIGN_LEFT, tailCol, "%s", small);
}
#endif

#if defined(CONFIG_UI_FM_SCREEN) || defined(CONFIG_DMR_RX) \
    || defined(CONFIG_NXDN_RX) || defined(CONFIG_P25) || defined(CONFIG_YSF) \
    || defined(CONFIG_DSTAR)
/**
 * The line below the big one, centred. When it ends with a frequency (MHz
 * with 5 decimals, "Ch 3  146.52000"), its last 2 digits are smaller.
 */
static void _ui_mdSmallLine(point_t pos, color_t color, const char *text)
{
    const fontSize_t font = layout.line4_font;
    const fontSize_t tail = FONT_SIZE_6PT;
    size_t n = strlen(text);
    bool freq = (n >= 9) && (text[n - 6] == '.');
    for (size_t i = n - 5; freq && i < n; i++)
        freq = (text[i] >= '0') && (text[i] <= '9');
    if (!freq) {
        char fitted[64];
        snprintf(fitted, sizeof(fitted), "%s", text);
        _ui_mdFit(fitted, font, (uint16_t)(UI_SCREEN_W - 2 * UI_MARGIN));
        gfx_print(pos, font, TEXT_ALIGN_CENTER, color, "%s", fitted);
        return;
    }

    char head[64];
    snprintf(head, sizeof(head), "%.*s", (int)(n - 2), text);
    uint16_t wh = _ui_mdTextWidth(font, head);
    uint16_t wt = _ui_mdTextWidth(tail, text + n - 2);
    int x = ((int)UI_SCREEN_W - wh - wt - 1) / 2;
    pos.x = (int16_t)(x < 0 ? 0 : x);
    gfx_print(pos, font, TEXT_ALIGN_LEFT, color, "%s", head);
    pos.x += (int16_t)(wh + 1);
    gfx_print(pos, tail, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_3, "%s", text + n - 2);
}

/**
 * Centred status sub-line: a compact pill badge followed by text.
 * Falls back to _ui_mdSmallLine() when badge is NULL.
 */
static void _ui_mdStatusLine(point_t pos, const char *badge, uint8_t badgeKind,
                             const char *text, color_t textCol)
{
    if (badge == NULL || badge[0] == '\0') {
        _ui_mdSmallLine(pos, textCol, text);
        return;
    }
#if CONFIG_SCREEN_HEIGHT > 127
    const fontSize_t bFont = FONT_SIZE_6PT;
    fontSize_t tFont = FONT_SIZE_8PT;
    int16_t bTop = (int16_t)(pos.y - 11);
#else
    const fontSize_t bFont = FONT_SIZE_5PT;
    fontSize_t tFont = FONT_SIZE_6PT;
    int16_t bTop = (int16_t)(pos.y - 8);
#endif
    uint16_t maxW = (uint16_t)(UI_SCREEN_W - 2 * UI_MARGIN);
    uint16_t bw = _ui_pillWidth(bFont, badge);
    char fitted[48];
    snprintf(fitted, sizeof(fitted), "%s", (text != NULL) ? text : "");
    uint16_t tw = (fitted[0] != '\0') ? _ui_mdTextWidth(tFont, fitted) : 0;
    if (tw > 0 && bw + UI_GAP + tw > maxW && tFont > FONT_SIZE_6PT) {
        tFont = FONT_SIZE_6PT;
        tw = _ui_mdTextWidth(tFont, fitted);
    }
    if (tw > 0 && bw + UI_GAP + tw > maxW) {
        uint16_t room = (maxW > bw + UI_GAP) ? (uint16_t)(maxW - bw - UI_GAP) : 0;
        _ui_mdFit(fitted, tFont, room);
        tw = _ui_mdTextWidth(tFont, fitted);
    }
    uint16_t total = (tw > 0) ? (uint16_t)(bw + UI_GAP + tw) : bw;
    int x = ((int)UI_SCREEN_W - (int)total) / 2;
    if (x < UI_MARGIN)
        x = UI_MARGIN;
    point_t bp = { (int16_t)x, bTop };
    _ui_drawBadge(bp, badge, badgeKind);
    if (tw > 0) {
        point_t tp = { (int16_t)(x + bw + UI_GAP), pos.y };
        gfx_print(tp, tFont, TEXT_ALIGN_LEFT, textCol, "%s", fitted);
    }
}

/**
 * While scanning: "Up  Ch 3" (memory mode) or "Up"/"Down"/"Paused" for the
 * sub-line badge strip.
 *
 * @return false when not scanning.
 */
static bool _ui_mdScanText(const ui_state_t *ui_state, bool memory, char *text,
                           size_t len)
{
#ifdef CONFIG_SCAN
    if (!ui_state->scan_on)
        return false;
    const char *what = ui_state->scan_stopped   ? "Paused" :
                       (ui_state->scan_dir > 0) ? "Up" :
                                                  "Down";
    if (memory)
        snprintf(text, len, "%s  Ch %u", what, last_state.channel_number);
    else
        snprintf(text, len, "%s", what);
    return true;
#else
    (void)ui_state;
    (void)memory;
    (void)text;
    (void)len;
    return false;
#endif
}
#endif

#if defined(CONFIG_DMR_RX) || defined(CONFIG_NXDN_RX) \
    || defined(CONFIG_P25) || defined(CONFIG_YSF) || defined(CONFIG_DSTAR)
/**
 * Unified digital active-call card (RX & TX) for DMR, NXDN, P25, YSF, D-STAR.
 * Occupies y = 20..89 cleanly between the top bar (0..16) and meters (93..125).
 */
static void _ui_mdCallCard(const char *statusBadge, uint8_t statusKind,
                           const char *rightText, color_t rightCol,
                           color_t railCol, const char *hero, color_t heroCol,
                           const char *subPrefix, const char *subText,
                           color_t subCol, const char *metaText,
                           color_t metaCol)
{
#if CONFIG_SCREEN_HEIGHT > 127
    const int16_t cx = UI_MARGIN - 1;
    const uint16_t cw = (uint16_t)(UI_SCREEN_W - 2 * cx);
    const int16_t cy = UI_CONTENT_Y + 3; /* 20 */
    const uint16_t ch = 70;              /* 20..89 */
    const int16_t innerL = (int16_t)(cx + 6);
    const int16_t innerR = (int16_t)(cx + cw - 5);
    const uint16_t innerW = (uint16_t)(innerR - innerL);

    point_t cpos = { cx, cy };
    _ui_drawCard(cpos, cw, ch);
#ifdef CONFIG_PIX_FMT_RGB565
    point_t rail = { (int16_t)(cx + 1), (int16_t)(cy + 3) };
    gfx_drawRect(rail, UI_RAIL_W, (uint16_t)(ch - 6), railCol, true);
#else
    (void)railCol;
#endif

    /* Row 1: status badge left, duration / tag right */
    point_t bpos = { innerL, (int16_t)(cy + 3) };
    uint16_t bw = _ui_drawBadge(bpos, statusBadge, statusKind);
    if (rightText != NULL && rightText[0] != '\0') {
        uint16_t rw = _ui_mdTextWidth(FONT_SIZE_6PT, rightText);
        if (innerL + bw + UI_GAP + rw <= innerR) {
            point_t rp = { (int16_t)(innerR - rw), (int16_t)(cy + 12) };
            gfx_print(rp, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, rightCol, "%s",
                      rightText);
        }
    }

    /* Row 2: hero TG / callsign */
    point_t hpos = { 0, (int16_t)(cy + 33) }; /* baseline 53 */
    _ui_mdBigLine(hpos, FONT_SIZE_12PT, 6, NULL, heroCol, hero, heroCol);

    /* Row 3: source / target with optional muted prefix */
    if (subText != NULL && subText[0] != '\0') {
        fontSize_t sfont = FONT_SIZE_8PT;
        uint16_t pw = (subPrefix != NULL) ? _ui_mdTextWidth(sfont, subPrefix) : 0;
        char fitted[40];
        snprintf(fitted, sizeof(fitted), "%s", subText);
        uint16_t sw = _ui_mdTextWidth(sfont, fitted);
        if (pw + sw > innerW) {
            sfont = FONT_SIZE_6PT;
            pw = (subPrefix != NULL) ? _ui_mdTextWidth(sfont, subPrefix) : 0;
            sw = _ui_mdTextWidth(sfont, fitted);
        }
        if (pw + sw > innerW) {
            _ui_mdFit(fitted, sfont, (innerW > pw) ? (uint16_t)(innerW - pw) : 0);
            sw = _ui_mdTextWidth(sfont, fitted);
        }
        int sx = ((int)UI_SCREEN_W - (int)(pw + sw)) / 2;
        if (sx < innerL)
            sx = innerL;
        point_t sp = { (int16_t)sx, (int16_t)(cy + 48) }; /* baseline 68 */
        if (subPrefix != NULL && subPrefix[0] != '\0') {
            gfx_print(sp, sfont, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_3, "%s",
                      subPrefix);
            sp.x += (int16_t)pw;
        }
        gfx_print(sp, sfont, TEXT_ALIGN_LEFT, subCol, "%s", fitted);
    }

    /* Row 4: hairline + technical metadata footer */
    _ui_drawDivider((int16_t)(cy + 53), innerL, (int16_t)(innerR - 1));
    if (metaText != NULL && metaText[0] != '\0') {
        char mfit[48];
        snprintf(mfit, sizeof(mfit), "%s", metaText);
        _ui_mdFit(mfit, FONT_SIZE_6PT, innerW);
        point_t mp = { 0, (int16_t)(cy + 65) }; /* baseline 85 */
        gfx_print(mp, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, metaCol, "%s", mfit);
    }
#else
    (void)statusBadge;
    (void)statusKind;
    (void)rightText;
    (void)rightCol;
    (void)railCol;
    gfx_print(layout.line1_pos, layout.line1_font, TEXT_ALIGN_CENTER, heroCol,
              "%s", hero);
    if (subText != NULL)
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  subCol, "%s%s", subPrefix ? subPrefix : "", subText);
    if (metaText != NULL)
        gfx_print(layout.line3_pos, layout.line3_font, TEXT_ALIGN_CENTER,
                  metaCol, "%s", metaText);
#endif
}
#endif

/** Big and small line positions, aligned with _ui_drawFreqEntry() on 128px */
static void _ui_mdLines(point_t *big, point_t *small)
{
    *big = layout.line3_pos;
    *small = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    big->y -= 6;  /* baseline 71: exact match for _ui_drawFreqEntry() */
    small->y = 88;
#endif
}

#if defined(CONFIG_DMR_RX) || defined(CONFIG_APRS) || defined(CONFIG_P25) \
    || defined(CONFIG_YSF) || defined(CONFIG_DSTAR) || defined(CONFIG_PAGER) \
    || defined(CONFIG_NXDN_RX)
/** How long ago, short: 12s, 4m, 2h */
static void _ui_mdAge(char *buf, size_t len, long long ms)
{
    if (ms < 0)
        ms = 0;
    unsigned long s = (ms > 359999000LL) ? 359999UL
                                         : (unsigned long)(ms / 1000);
    if (s < 60u)
        snprintf(buf, len, "%lus", s);
    else if (s < 3600u)
        snprintf(buf, len, "%lum", s / 60u);
    else
        snprintf(buf, len, "%luh", s / 3600u);
}
#endif

#if defined(CONFIG_SPECTRUM) || defined(CONFIG_APRS) || defined(CONFIG_SCAN) \
    || defined(CONFIG_PAGER)
extern void _ui_drawMenuListValue(
    ui_state_t *ui_state, uint8_t selected,
    int (*getCurrentEntry)(char *buf, uint8_t max_len, uint8_t index),
    int (*getCurrentValue)(char *buf, uint8_t max_len, uint8_t index));
extern void _ui_drawMenuListValueMax(
    ui_state_t *ui_state, uint8_t selected, uint8_t max_rows,
    int (*getCurrentEntry)(char *buf, uint8_t max_len, uint8_t index),
    int (*getCurrentValue)(char *buf, uint8_t max_len, uint8_t index));
#endif

#ifdef CONFIG_UI_FM_SCREEN

/**
 * The FM settings in effect as a centred badge strip: mode, tone, shift,
 * power/callsign warning, and channel width.
 */
static void _ui_drawFmInfo(bool rx, bool tx)
{
    const channel_t *ch = &last_state.channel;
    struct mdBadge b[5];
    size_t n = 0;
    char t[10], r[10];
    bool am = airband_isAm(ch->rx_frequency); /* Receive only, no tones */

    bool rxOnly = ch->rx_only || am;
#ifdef CONFIG_TX_BAND_CHECK
    rxOnly = rxOnly || !radio_txFreqAllowed(ch->tx_frequency);
#endif

    snprintf(b[n].text, sizeof(b[n].text), am ? "AM" : "FM");
    b[n++].kind = tx ? UI_BADGE_TX : (rx ? UI_BADGE_RX : UI_BADGE_ACCENT);

    snprintf(b[n].text, sizeof(b[n].text), "%s",
             (ch->bandwidth == BW_12_5) ? "12.5k" : "25k");
    b[n++].kind = UI_BADGE_NEUTRAL;

    if (am) {
        /* No tones or shift, and no transmission */
        snprintf(b[n].text, sizeof(b[n].text), "RX");
        b[n++].kind = UI_BADGE_NEUTRAL;
        _ui_mdBadgeRow((int16_t)(UI_CONTENT_Y + 6), b, n);
        return;
    }

    _ui_toneName(t, sizeof(t), ch->fm.txTone, ch->txDcs, ch->txDcsInv);
    _ui_toneName(r, sizeof(r), ch->fm.rxTone, ch->rxDcs, ch->rxDcsInv);
    bool same = (ch->fm.txTone == ch->fm.rxTone) && (ch->txDcs == ch->rxDcs)
             && (!ch->txDcs || ch->txDcsInv == ch->rxDcsInv);
    if (am)
        b[n].text[0] = '\0';
    else if (ch->fm.txToneEn && ch->fm.rxToneEn && same)
        snprintf(b[n].text, sizeof(b[n].text), "%s%s", ch->txDcs ? "" : "TSQ ",
                 t);
    else if (ch->fm.txToneEn && ch->fm.rxToneEn)
        snprintf(b[n].text, sizeof(b[n].text), "T%s R%s", t, r);
    else if (ch->fm.txToneEn)
        snprintf(b[n].text, sizeof(b[n].text), "T %s", t);
    else if (ch->fm.rxToneEn)
        snprintf(b[n].text, sizeof(b[n].text), "R %s", r);
    else
        b[n].text[0] = '\0';
    if (b[n].text[0] != '\0')
        b[n++].kind = UI_BADGE_ACCENT;

    /* Repeater shift, in MHz, or kHz under 1 MHz */
    int32_t shift = (int32_t)(ch->tx_frequency - ch->rx_frequency);
    if (shift != 0) {
        int32_t a = (shift < 0) ? -shift : shift;
        char sign = (shift < 0) ? '-' : '+';
        if (a >= 1000000)
            snprintf(b[n].text, sizeof(b[n].text), "%c%ld.%ldM", sign,
                     (long)(a / 1000000), (long)(a % 1000000 / 100000));
        else
            snprintf(b[n].text, sizeof(b[n].text), "%c%ldk", sign,
                     (long)(a / 1000));
        b[n++].kind = UI_BADGE_WARN;
    }

    if (rxOnly) {
        snprintf(b[n].text, sizeof(b[n].text), "RX");
        b[n++].kind = UI_BADGE_NEUTRAL;
    } else if (!callsign_isSet(last_state.settings.callsign)) {
        snprintf(b[n].text, sizeof(b[n].text), "Set call");
        b[n++].kind = UI_BADGE_WARN;
    } else {
        _ui_mdPowerStr(b[n].text, sizeof(b[n].text), ch);
        b[n++].kind = UI_BADGE_NEUTRAL;
    }

    _ui_mdBadgeRow((int16_t)(UI_CONTENT_Y + 6), b, n);
}

/**
 * FM main screen: badge strip, hero frequency or channel name, status
 * sub-line, and segmented SIG / SQL (or MIC) meters.
 */
void _ui_drawFmMain(ui_state_t *ui_state, bool memory)
{
    const channel_t *ch = &last_state.channel;
    rtxStatus_t rtx = rtx_getCurrentStatus();
    /* PTT, or VOX */
    bool tx = (rtx.opStatus == TX);
    bool rx = !tx && rtx_rxSquelchOpen();
    color_t color = tx ? UI_COLOR_TX : (rx ? UI_COLOR_RX : UI_COLOR_TEXT);
    color_t tail = (tx || rx) ? _ui_tint(color, 185) : UI_COLOR_TEXT_2;
    point_t big, small;
    char text[40], freq[16];

    _ui_mdLines(&big, &small);
    _ui_drawFmInfo(rx, tx);

    /* Reverse / VOX / Dual-Watch badges in the top bar's free zone */
    uint16_t fx = _ui_mainTopFreeLeft();
    uint16_t fr = _ui_mainTopFreeRight();
    if (last_state.reverse && (ch->tx_frequency != ch->rx_frequency))
        fx = _ui_mdTopBadge(fx, fr, "REV", UI_BADGE_WARN);
#ifdef CONFIG_VOX
    if (last_state.settings.voxLevel != 0)
        fx = _ui_mdTopBadge(fx, fr, "VOX", UI_BADGE_WARN);
#endif
    if (last_state.settings.dwEnabled && last_state.settings.dwFreq > 0) {
        if (ui_state->dw_holding)
            fx = _ui_mdTopBadge(fx, fr, "DW RX", UI_BADGE_RX);
        else
            fx = _ui_mdTopBadge(fx, fr, "DW", UI_BADGE_WARN);
    }
    (void)fx;

    bool rev = last_state.reverse && (ch->tx_frequency != ch->rx_frequency);
    freq_t rxShow = ui_state->dw_holding ? last_state.settings.dwFreq
                  : rev                  ? ch->tx_frequency
                                         : ch->rx_frequency;
    freq_t txShow = rev ? ch->rx_frequency : ch->tx_frequency;
    _ui_mdFreq(freq, sizeof(freq), tx ? txShow : rxShow);
    if (memory) {
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, color, ch->name, color);
        snprintf(text, sizeof(text), "Ch %u  %s", last_state.channel_number,
                 freq);
    } else {
        _ui_mdBigFreq(big, tx ? txShow : rxShow, color, tail);
        if (ch->tx_frequency != ch->rx_frequency) {
            char other[16];
            _ui_mdFreq(other, sizeof(other), tx ? rxShow : txShow);
            snprintf(text, sizeof(text), "%s %s", tx ? "RX" : "TX", other);
        } else {
            uint32_t step = freq_steps[last_state.step_index];
            if (step % 1000 == 0)
                snprintf(text, sizeof(text), "VFO  step %luk",
                         (unsigned long)(step / 1000));
            else
                snprintf(text, sizeof(text), "VFO  step %lu.%02luk",
                         (unsigned long)(step / 1000),
                         (unsigned long)(step % 1000 / 10));
        }
    }

    /* Status sub-line */
    const char *badge = NULL;
    uint8_t badgeKind = UI_BADGE_NEUTRAL;
    color_t smallColor = UI_COLOR_TEXT_2;
    if (tx) {
        badge = "TX";
        badgeKind = UI_BADGE_TX;
        smallColor = UI_COLOR_TX;
        if (memory)
            snprintf(text, sizeof(text), "%s", freq);
        else
            snprintf(text, sizeof(text), "Transmitting");
#ifdef CONFIG_DTMF
        if (dtmf_sent()[0] != '\0') {
            const char *keys = dtmf_sent();
            size_t n = strlen(keys);
            badge = "DTMF";
            snprintf(text, sizeof(text), "%s",
                     (n > 10) ? keys + n - 10 : keys);
        }
#endif
    } else if (rx) {
#ifdef CONFIG_SCAN
        if (ui_state->scan_on) {
            char sbuf[10];
            _ui_mdSlevelStr(sbuf, sizeof(sbuf), rssiToSlevel(last_state.rssi));
            badge = "SCAN";
            badgeKind = UI_BADGE_RX;
            smallColor = UI_COLOR_RX;
            if (memory)
                snprintf(text, sizeof(text), "Ch %u  %s",
                         last_state.channel_number, sbuf);
            else
                snprintf(text, sizeof(text), "RX  %s", sbuf);
        } else
#endif
        {
            badge = "RX";
            badgeKind = UI_BADGE_RX;
            smallColor = UI_COLOR_RX;
            _ui_mdSlevelStr(text, sizeof(text), rssiToSlevel(last_state.rssi));
        }
    } else if (_ui_mdScanText(ui_state, memory, text, sizeof(text))) {
        badge = "SCAN";
        badgeKind = UI_BADGE_WARN;
        smallColor = UI_COLOR_WARN;
    }
    _ui_mdStatusLine(small, badge, badgeKind, text, smallColor);

    /* Signal with squelch tick, and SQL or MIC */
    uint8_t sql = state_sqlLevel(&last_state);
    unsigned slevel = rssiToSlevel(last_state.rssi);
    unsigned mark = (sql == 0) ? 0 : rssiToSlevel(sql_levelToDbm(sql));
    if (tx)
        _ui_mdMeter("SIG", slevel, 11, _ui_mdTraffic(slevel, 7, 4), mark, "MIC",
                    _ui_micBar(), 255, UI_COLOR_TX);
    else
        _ui_mdMeter("SIG", slevel, 11,
                    rx ? UI_COLOR_RX : _ui_mdTraffic(slevel, 7, 4), mark, "SQL",
                    sql, 15, UI_COLOR_WARN);
}

#ifdef CONFIG_M17
/**
 * M17 main screen: badge strip (M17, CAN, destination, power), hero frequency
 * or active caller callsign, status/metatext sub-line, and SIG + DEC/MIC.
 */
void _ui_drawM17Main(ui_state_t *ui_state, bool memory)
{
    const channel_t *ch = &last_state.channel;
    rtxStatus_t rtx = rtx_getCurrentStatus();
    bool tx = (rtx.opStatus == TX);
    bool call = !tx && rtx.lsfOk;
    point_t big, small;
    char text[64], freq[16];
    const char *dst = (strnlen(rtx.destination_address, 10) == 0) ?
                          currentLanguage->broadcast :
                          rtx.destination_address;

    _ui_mdLines(&big, &small);

    /* Badge strip: mode, CAN, destination, power */
    struct mdBadge b[4];
    size_t n = 0;
    snprintf(b[n].text, sizeof(b[n].text), "M17");
    b[n++].kind = tx ? UI_BADGE_TX : (call ? UI_BADGE_RX : UI_BADGE_ACCENT);
    snprintf(b[n].text, sizeof(b[n].text), "CAN %u",
             last_state.channel.m17.rxCan);
    b[n++].kind = UI_BADGE_NEUTRAL;
    snprintf(b[n].text, sizeof(b[n].text), "to %s", dst);
    b[n++].kind = UI_BADGE_ACCENT;
    if (ch->rx_only) {
        snprintf(b[n].text, sizeof(b[n].text), "RX");
        b[n++].kind = UI_BADGE_NEUTRAL;
    } else if (!callsign_isSet(last_state.settings.callsign)) {
        snprintf(b[n].text, sizeof(b[n].text), "Set call");
        b[n++].kind = UI_BADGE_WARN;
    } else {
        _ui_mdPowerStr(b[n].text, sizeof(b[n].text), ch);
        b[n++].kind = UI_BADGE_NEUTRAL;
    }
    _ui_mdBadgeRow((int16_t)(UI_CONTENT_Y + 6), b, n);

    _ui_mdFreq(freq, sizeof(freq), tx ? ch->tx_frequency : ch->rx_frequency);
    const char *badge = NULL;
    uint8_t badgeKind = UI_BADGE_NEUTRAL;
    color_t smallColor = UI_COLOR_TEXT_2;

    if (ui_state->edit_mode) {
        /* # : the destination being typed inside an amber focus pill */
#if CONFIG_SCREEN_HEIGHT > 127
        point_t box = { UI_MARGIN, 46 };
        uint16_t bw = (uint16_t)(UI_SCREEN_W - 2 * UI_MARGIN);
        gfx_drawRoundRect(box, bw, 30, UI_RADIUS,
                          _ui_tint(UI_COLOR_WARN, 24), true);
        gfx_drawRoundRect(box, bw, 30, UI_RADIUS, UI_COLOR_WARN, false);
#endif
        snprintf(text, sizeof(text), "%s_", ui_state->new_callsign);
        _ui_mdBigLine(big, FONT_SIZE_12PT, 4, "To ", UI_COLOR_TEXT_3, text,
                      UI_COLOR_WARN);
        snprintf(text, sizeof(text), "OK:Set  ESC:Cancel");
        smallColor = UI_COLOR_TEXT_3;
    } else if (call) {
        bool enc = (rtx.opStatus == RX) && (rtx.m17Enc != 0);
        color_t callCol = enc ? UI_COLOR_WARN : UI_COLOR_RX;
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, callCol, rtx.M17_src,
                      callCol);
        smallColor = callCol;
        if (enc) {
            badge = "ENC";
            badgeKind = UI_BADGE_WARN;
            snprintf(text, sizeof(text), "Encrypted");
        } else if (rtx.M17_meta_text[0] != '\0') {
            /* The text sent with the call, scrolling */
            char msg[22];
            scrollTextPeek(rtx.M17_meta_text, msg, sizeof(msg),
                           ui_state->m17_meta_text_scroll_position);
            long long now = getTick();
            if (now - ui_state->m17_meta_text_last_scroll_tick >= 150) {
                scrollTextAdvance(rtx.M17_meta_text, sizeof(msg),
                                  &ui_state->m17_meta_text_scroll_position);
                ui_state->m17_meta_text_last_scroll_tick = now;
            }
            snprintf(text, sizeof(text), "%s", msg);
            smallColor = UI_COLOR_ACCENT;
        } else if (rtx.M17_link[0] != '\0') {
            snprintf(text, sizeof(text), "to %s via %s", rtx.M17_dst,
                     rtx.M17_link);
        } else if (rtx.M17_refl[0] != '\0') {
            snprintf(text, sizeof(text), "to %s  %s", rtx.M17_dst,
                     rtx.M17_refl);
        } else {
            char sbuf[8];
            _ui_mdSlevelStr(sbuf, sizeof(sbuf), rssiToSlevel(last_state.rssi));
            badge = "RX";
            badgeKind = UI_BADGE_RX;
            snprintf(text, sizeof(text), "to %s  %s", rtx.M17_dst, sbuf);
        }
    } else {
        if (rtx.M17_meta_text[0] == '\0')
            ui_state->m17_meta_text_scroll_position = 0;
        color_t color = tx ? UI_COLOR_TX : UI_COLOR_TEXT;
        color_t tail = tx ? _ui_tint(color, 185) : UI_COLOR_TEXT_2;
        if (memory) {
            _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, color, ch->name, color);
            snprintf(text, sizeof(text), "Ch %u  %s", last_state.channel_number,
                     freq);
        } else {
            _ui_mdBigFreq(big, tx ? ch->tx_frequency : ch->rx_frequency, color,
                          tail);
            uint32_t step = freq_steps[last_state.step_index];
            if (step % 1000 == 0)
                snprintf(text, sizeof(text), "VFO  step %luk",
                         (unsigned long)(step / 1000));
            else
                snprintf(text, sizeof(text), "VFO  step %lu.%02luk",
                         (unsigned long)(step / 1000),
                         (unsigned long)(step % 1000 / 10));
        }
        if (tx) {
            badge = "TX";
            badgeKind = UI_BADGE_TX;
            snprintf(text, sizeof(text), "to %s", dst);
            smallColor = UI_COLOR_TX;
        }
    }
    if (!tx && !call && _ui_mdScanText(ui_state, memory, text, sizeof(text))) {
        badge = "SCAN";
        badgeKind = UI_BADGE_WARN;
        smallColor = UI_COLOR_WARN;
    }
    _ui_mdStatusLine(small, badge, badgeKind, text, smallColor);

    unsigned slevel = rssiToSlevel(last_state.rssi);
    if (tx) {
        _ui_mdMeter("SIG", slevel, 11, _ui_mdTraffic(slevel, 7, 4), 0, "MIC",
                    _ui_micBar(), 255, UI_COLOR_TX);
    } else {
        unsigned dec = 0;
        if (call)
            dec = (rtx.m17BitErr >= 64u) ? 0u
                                         : (255u - (unsigned)rtx.m17BitErr * 4u);
        _ui_mdMeter("SIG", slevel, 11,
                    call ? UI_COLOR_RX : _ui_mdTraffic(slevel, 7, 4), 0, "DEC",
                    dec, 255, _ui_mdTraffic(dec, 170, 90));
    }
}
#endif

#endif /* CONFIG_UI_FM_SCREEN */

#ifdef CONFIG_FAST_COPY
/**
 * Fast copy: what it is doing, and what it found. A screen of its own, from
 * a long * in FM.
 */
void _ui_drawFastCopy(ui_state_t *ui_state)
{
    (void)ui_state;
    struct fastCopyResult r;
    char freq[16];

    fastCopy_get(&r);
    _ui_drawHeader("Fast Copy", 0, 0);

    point_t cpos = { UI_MARGIN, (int16_t)(UI_CONTENT_Y + 6) };
    uint16_t cw = (uint16_t)(UI_SCREEN_W - 2 * UI_MARGIN);
    uint16_t ch = (uint16_t)(UI_HINTBAR_Y - cpos.y - 6);
    _ui_drawCard(cpos, cw, ch);

    point_t big = { 0, (int16_t)(cpos.y + 52) };
    point_t sub = { 0, (int16_t)(cpos.y + 72) };

    if (r.state == FAST_COPY_FREQ || r.state == FAST_COPY_OFF) {
        struct mdBadge b[1];
        snprintf(b[0].text, sizeof(b[0].text), "LISTENING");
        b[0].kind = r.timedOut ? UI_BADGE_TX : UI_BADGE_ACCENT;
        _ui_mdBadgeRow((int16_t)(cpos.y + 10), b, 1);

        _ui_mdBigLine(big, FONT_SIZE_12PT, 6, NULL, UI_COLOR_TEXT_2,
                      "Key nearby TX", UI_COLOR_TEXT_2);
        gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                  r.timedOut ? UI_COLOR_TX : UI_COLOR_TEXT_3, "%s",
                  r.timedOut ? "Nothing heard yet" : "Hold PTT near antenna");
        _ui_drawHintBar(NULL, NULL, "ESC Stop");
        return;
    }

    _ui_mdFreq(freq, sizeof(freq), fastCopy_channel(r.hz));

    if (r.state == FAST_COPY_TONE) {
        struct mdBadge b[1];
        snprintf(b[0].text, sizeof(b[0].text), "FREQ LOCK");
        b[0].kind = UI_BADGE_RX;
        _ui_mdBadgeRow((int16_t)(cpos.y + 10), b, 1);

        _ui_mdBigLine(big, FONT_SIZE_16PT, 6, NULL, UI_COLOR_TEXT, freq,
                      UI_COLOR_TEXT);
        gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_ACCENT,
                  "Reading tone...");
        _ui_drawHintBar(NULL, NULL, "ESC Stop");
        return;
    }

    struct mdBadge b[2];
    snprintf(b[0].text, sizeof(b[0].text), "COPIED");
    b[0].kind = UI_BADGE_RX;
    if (!r.toneFound) {
        snprintf(b[1].text, sizeof(b[1].text), "No tone");
        b[1].kind = UI_BADGE_NEUTRAL;
    } else if (r.tone & RTX_TONE_DCS) {
        snprintf(b[1].text, sizeof(b[1].text), "D%03o%c", r.tone & 0x1ff,
                 (r.tone & RTX_TONE_DCS_INV) ? 'I' : 'N');
        b[1].kind = UI_BADGE_ACCENT;
    } else {
        snprintf(b[1].text, sizeof(b[1].text), "CTCSS %u.%u", r.tone / 10,
                 r.tone % 10);
        b[1].kind = UI_BADGE_ACCENT;
    }
    _ui_mdBadgeRow((int16_t)(cpos.y + 10), b, 2);

    _ui_mdBigLine(big, FONT_SIZE_16PT, 6, NULL, UI_COLOR_RX, freq, UI_COLOR_RX);
    gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_TEXT_3,
              "Ready to tune or save");
    _ui_drawHintBar("OK VFO", "# Save", "ESC Exit");
}

#endif

#ifdef CONFIG_SPECTRUM
/* Distance between the points of the spectrum view at each zoom, Hz: the
 * view is SPECTRUM_BINS of them wide */
static const uint32_t spectrumSteps[SPECTRUM_ZOOMS] = {
    2500, 5000, 6250, 12500, 25000, 50000, 100000, 250000,
};

uint32_t _ui_spectrumStep(uint8_t zoom)
{
    return spectrumSteps[(zoom < SPECTRUM_ZOOMS) ? zoom : SPECTRUM_ZOOM_START];
}

int _ui_spectrumPeak(const struct spectrumSweep *s)
{
    int best = -1;

    if (s->count == 0)
        return -1;
    for (int i = 0; i < SPECTRUM_BINS; i++) {
        if (s->rssi[i] == SPECTRUM_NONE)
            continue;
        if (best < 0 || s->rssi[i] > s->rssi[best])
            best = i;
    }
    return best;
}

/** A distance in Hz as text: 12.5k, 1M, 2.5M */
static void _ui_specHz(char *buf, size_t len, uint32_t hz)
{
    if (hz >= 1000000 && hz % 1000000 == 0)
        snprintf(buf, len, "%luM", (unsigned long)(hz / 1000000));
    else if (hz >= 1000000)
        snprintf(buf, len, "%lu.%luM", (unsigned long)(hz / 1000000),
                 (unsigned long)(hz % 1000000 / 100000));
    else if (hz % 1000 == 0)
        snprintf(buf, len, "%luk", (unsigned long)(hz / 1000));
    else if (hz % 100 == 0)
        snprintf(buf, len, "%lu.%luk", (unsigned long)(hz / 1000),
                 (unsigned long)(hz % 1000 / 100));
    else
        snprintf(buf, len, "%lu.%02luk", (unsigned long)(hz / 1000),
                 (unsigned long)(hz % 1000 / 10));
}

/*
 * Scale of the graph and the waterfall, tracked across sweeps so it holds
 * still: the noise floor (a low percentile of each sweep) drops fast and
 * rises slowly, the top jumps up to a new peak and sinks slowly. Levels
 * within SPEC_GATE of the floor are noise: the background in the waterfall.
 */
#define SPEC_SPAN 30 /* Least dB from the floor to the top */
#define SPEC_GATE 6  /* dB above the floor still drawn as background */
#define SPEC_LONE 6  /* dB above the gate a lone waterfall pixel needs */
#define SPEC_BASE 2  /* dB under the floor at the bottom of the graph */
#define SPEC_RISE 16 /* Floor rise and top fall: 1/n of the way a sweep */
#define SPEC_DROP 2  /* Floor drop: 1/n of the way a sweep */

static int32_t specFloor = -125 * 16;             /* dBm * 16 */
static int32_t specTop = (-125 + SPEC_SPAN) * 16; /* dBm * 16 */
static int16_t specBar[SPECTRUM_BINS];            /* Graph levels, dBm * 4 */
#ifdef CONFIG_SPECTRUM_SECTION
static int16_t specPeakHold[SPECTRUM_BINS]
    __attribute__((section(CONFIG_SPECTRUM_SECTION)));
#else
static int16_t specPeakHold[SPECTRUM_BINS];
#endif

void _ui_spectrumPeakClear(void)
{
    for (int i = 0; i < SPECTRUM_BINS; i++)
        specPeakHold[i] = SPECTRUM_NONE;
}

/** Follow a new sweep: the scale, and the graph (reset: a new view) */
static void _ui_specTrack(const int16_t *v, bool reset)
{
    int16_t sorted[SPECTRUM_BINS];
    int n = 0;

    for (int i = 0; i < SPECTRUM_BINS; i++) {
        if (v[i] == SPECTRUM_NONE)
            continue;
        int j = n++;
        for (; j > 0 && sorted[j - 1] > v[i]; j--)
            sorted[j] = sorted[j - 1];
        sorted[j] = v[i];
    }
    if (n == 0)
        return;

    int32_t f = sorted[n / 3] * 16;
    if (reset)
        specFloor = f;
    else
        specFloor += (f - specFloor)
                   / ((f < specFloor) ? SPEC_DROP : SPEC_RISE);

    int32_t t = sorted[n - 1] * 16;
    if (t < specFloor + SPEC_SPAN * 16)
        t = specFloor + SPEC_SPAN * 16;
    if (reset || t > specTop)
        specTop = t;
    else
        specTop += (t - specTop) / SPEC_RISE;

    /* The graph: up at once to a signal, otherwise halfway a sweep, which
     * also averages the noise into an even low field */
    int16_t gate = (int16_t)(specFloor / 16 + SPEC_GATE);
    for (int i = 0; i < SPECTRUM_BINS; i++) {
        int16_t x = (int16_t)(((v[i] == SPECTRUM_NONE) ? -160 : v[i]) * 4);
        if (reset || (v[i] > gate && x > specBar[i]))
            specBar[i] = x;
        else
            specBar[i] += (x - specBar[i]) / 2;
    }
}

/* Waterfall colours: the background (noise), then from the gate to the top
 * dark blue, blue, cyan, green, yellow, orange, red; white above the top */
static const color_t wfColours[16] = {
    { 0, 0, 0, 255 },       { 0, 0, 110, 255 },   { 0, 0, 170, 255 },
    { 0, 40, 230, 255 },    { 0, 110, 255, 255 }, { 0, 180, 255, 255 },
    { 0, 240, 240, 255 },   { 0, 255, 150, 255 }, { 0, 255, 60, 255 },
    { 170, 255, 0, 255 },   { 255, 220, 0, 255 }, { 255, 150, 0, 255 },
    { 255, 70, 0, 255 },    { 255, 0, 0, 255 },   { 255, 128, 128, 255 },
    { 255, 255, 255, 255 },
};

/**
 * Colours of a waterfall row. A level over the gate with nothing over it
 * beside it in frequency, nor in time on both sides (newer, older: the
 * sweeps either side, or NULL; each row holds the max of two sweeps, so a
 * lone spike is in two rows), is a noise spike unless SPEC_LONE stronger:
 * background.
 */
static void _ui_wfRow(const int16_t *newer, const int16_t *row,
                      const int16_t *older, uint8_t *out)
{
    int16_t gate = (int16_t)(specFloor / 16 + SPEC_GATE);
    int16_t span = (int16_t)(specTop / 16 - gate);

    for (int i = 0; i < SPECTRUM_BINS; i++) {
        int16_t v = row[i];
        out[i] = 0;
        if (v <= gate)
            continue;
        if (v < gate + SPEC_LONE && !(i > 0 && row[i - 1] > gate)
            && !(i < SPECTRUM_BINS - 1 && row[i + 1] > gate)
            && !((newer || older) && (!newer || newer[i] > gate)
                 && (!older || older[i] > gate)))
            continue;
        int k = 1 + (v - gate) * 13 / span;
        out[i] = (k > 15) ? 15 : (uint8_t)k;
    }
}

/**
 * Spectrum view: the cursor's frequency and signal above, a bar for each
 * point, the waterfall of the last sweeps (newest at the top), the edges
 * below, and a line at the cursor. From side key + 0 in FM.
 */
void _ui_drawSpectrum(ui_state_t *ui_state)
{
    static struct spectrumSweep s;
    uint32_t step = _ui_spectrumStep(ui_state->spec_zoom);
    uint32_t half = step * (SPECTRUM_BINS / 2);
    char freq[16], text[12];

    spectrum_get(&s);
    gfx_clearScreen();

    rssi_t sql = sql_levelToDbm(state_sqlLevel(&last_state));
    bool silent = spectrum_sqlOnNoise(state_sqlLevel(&last_state),
                                      last_state.channel.rx_frequency);

    /* The graph, two pixels a point */
    const uint16_t topBarH = 14;
    const uint16_t top = 16, bottom = 52, wfTop = 56;
    const uint16_t barW = UI_SCREEN_W / SPECTRUM_BINS;
    const uint16_t left = (UI_SCREEN_W - barW * SPECTRUM_BINS) / 2;
    bool current = (s.count > 0) && (s.center == ui_state->spec_center)
                && (s.step == step);

    /* Cursor bin index */
    uint32_t cur =
        (ui_state->spec_cursor - (ui_state->spec_center - half) + step / 2)
        / step;
    if (cur >= SPECTRUM_BINS)
        cur = SPECTRUM_BINS - 1;

    /* Follow each new sweep of this view once */
    static uint32_t seen, seenCenter, seenStep;
    static bool have; /* Bars of a sweep since the view opened */
    if (s.count == 0)
        have = false;
    if (current && s.count != seen) {
        bool reset = (s.center != seenCenter || s.step != seenStep
                      || s.count < seen || s.count == 1);
        _ui_specTrack(s.rssi, reset);
        if (reset)
            _ui_spectrumPeakClear();
        if (ui_state->spec_peak_hold) {
            for (int i = 0; i < SPECTRUM_BINS; i++) {
                if (s.rssi[i] != SPECTRUM_NONE
                    && (specPeakHold[i] == SPECTRUM_NONE
                        || s.rssi[i] > specPeakHold[i]))
                    specPeakHold[i] = s.rssi[i];
            }
        }
        seen = s.count;
        seenCenter = s.center;
        seenStep = s.step;
        have = true;
    }
    int32_t moved = (int32_t)(seenCenter - ui_state->spec_center);
    bool bars = have && (seenStep == step) && (moved % (int32_t)step == 0);
    int32_t shift = moved / (int32_t)step; /* Bins, old to new */

    /* Compact instrument header bar (y = 0..13, hairline at y = 14) */
    point_t hdrBg = { 0, 0 };
    gfx_drawRect(hdrBg, UI_SCREEN_W, topBarH, UI_COLOR_SURFACE, true);
    _ui_drawDivider((int16_t)topBarH, 0, (int16_t)(UI_SCREEN_W - 1));

    _ui_mdFreq(freq, sizeof(freq), ui_state->spec_cursor);
    point_t pos = { 4, 10 };
    gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, UI_COLOR_TEXT, "%s", freq);

    int dispDbm = (int)last_state.rssi;
    if (silent && bars && current && (s.rssi[cur] != SPECTRUM_NONE))
        dispDbm = (int)s.rssi[cur];
    char dbmStr[12];
    snprintf(dbmStr, sizeof(dbmStr), "%ddBm", dispDbm);
    uint16_t dbmW = _ui_mdTextWidth(FONT_SIZE_6PT, dbmStr);
    point_t rpos = { (int16_t)(UI_SCREEN_W - 4 - dbmW), 10 };
    gfx_print(rpos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_2, "%s",
              dbmStr);

    /* Centre status pill (RX / PK / SQ) */
    char stTag[12];
    color_t stInk = UI_COLOR_TEXT_2;
    color_t stFill = UI_COLOR_SURFACE_2;
    if (spectrum_listening()) {
        snprintf(stTag, sizeof(stTag), "RX");
        stInk = UI_COLOR_RX;
        stFill = _ui_tint(UI_COLOR_RX, 56);
    } else if (ui_state->spec_peak_hold) {
        snprintf(stTag, sizeof(stTag), "PK");
        stInk = UI_COLOR_WARN;
        stFill = _ui_tint(UI_COLOR_WARN, 56);
    } else if (silent) {
        snprintf(stTag, sizeof(stTag), "SQ%u", state_sqlLevel(&last_state));
        stInk = UI_COLOR_WARN;
        stFill = _ui_tint(UI_COLOR_WARN, 48);
    } else {
        snprintf(stTag, sizeof(stTag), "SQ%u", state_sqlLevel(&last_state));
    }
    uint16_t fEnd = (uint16_t)(4 + _ui_mdTextWidth(FONT_SIZE_6PT, freq) + 3);
    uint16_t stW = _ui_pillWidth(FONT_SIZE_5PT, stTag);
    if (fEnd + stW + 3 <= (uint16_t)rpos.x) {
        point_t sp = { (int16_t)((fEnd + rpos.x - stW) / 2), 2 };
        _ui_drawPill(sp, FONT_SIZE_5PT, stTag, stInk, stFill, false);
    }

    /* Subtle mid-gridline in the spectrum plot */
    point_t mid = { (int16_t)left, (int16_t)((top + bottom) / 2) };
    gfx_drawRect(mid, (uint16_t)(barW * SPECTRUM_BINS), 1, UI_COLOR_TRACK,
                 true);

    if (!bars) {
        point_t wait = { 0, (int16_t)((top + bottom) / 2 + 3) };
        gfx_print(wait, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_TEXT_3,
                  "Scanning...");
    }

    /* The graph, from a little under the noise floor to the top */
    int32_t lo4 = (specFloor / 16 - SPEC_BASE) * 4;
    int32_t span4 = specTop / 4 - lo4;
    rssi_t barSql = (silent || sql < SPECTRUM_SQL_FLOOR_DBM)
                  ? SPECTRUM_SQL_FLOOR_DBM : sql;
    for (int i = 0; bars && i < SPECTRUM_BINS; i++) {
        int32_t x = i + shift;
        if (x < 0 || x >= SPECTRUM_BINS)
            continue;
        int32_t d = specBar[i] - lo4;
        if (d > 0) {
            if (d > span4)
                d = span4;
            uint16_t h = (uint16_t)(d * (bottom - top) / span4);
            if (h > 0) {
                color_t c = (specBar[i] / 4 > barSql) ? UI_COLOR_RX
                                                      : UI_COLOR_ACCENT;
                point_t bar = { (int16_t)(left + barW * x),
                                (int16_t)(bottom - h) };
                gfx_drawRect(bar, barW, h, c, true);
            }
        }
        if (ui_state->spec_peak_hold && (specPeakHold[i] != SPECTRUM_NONE)) {
            int32_t dp = (int32_t)specPeakHold[i] * 4 - lo4;
            if (dp > 0) {
                if (dp > span4)
                    dp = span4;
                uint16_t hp = (uint16_t)(dp * (bottom - top) / span4);
                point_t pk = { (int16_t)(left + barW * x),
                               (int16_t)(bottom - hp) };
                gfx_drawRect(pk, barW, 1, UI_COLOR_TEXT, true);
            }
        }
    }
    if (bars) {
        point_t stPos = { 2, (int16_t)(top + 6) };
        gfx_print(stPos, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_3,
                  "%ld", (long)(specTop / 16));
        point_t sfPos = { 2, (int16_t)(bottom - 3) };
        gfx_print(sfPos, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_3,
                  "%ld", (long)(specFloor / 16));
    }

    /* The axis, a tick at each quarter */
    point_t base = { (int16_t)left, (int16_t)bottom };
    gfx_drawRect(base, (uint16_t)(barW * SPECTRUM_BINS), 1, UI_COLOR_HAIRLINE,
                 true);
    for (int i = 0; i <= SPECTRUM_BINS; i += SPECTRUM_BINS / 4) {
        uint16_t x = (uint16_t)(left + barW * ((i < SPECTRUM_BINS) ? i : i - 1));
        point_t t = { (int16_t)x, (int16_t)(bottom + 1) };
        gfx_drawRect(t, 1, (i == SPECTRUM_BINS / 2) ? 3 : 2, UI_COLOR_TEXT_3,
                     true);
    }

    /* The waterfall, a pixel a sweep, on the graph's scale; each row with
     * the sweeps either side of it to tell noise spikes from signals, and a
     * rectangle for each run of a colour to keep the display list short */
    static int16_t rows[3][SPECTRUM_BINS];
    int16_t *newer = NULL, *row = rows[0], *older = rows[1];
    uint8_t colour[SPECTRUM_BINS];
    bool more = spectrum_waterfallRow(0, row);
    for (unsigned age = 0; more && age < SPECTRUM_WF_ROWS; age++) {
        more = spectrum_waterfallRow(age + 1, older);
        _ui_wfRow(newer, row, more ? older : NULL, colour);
        int run = 0;
        uint8_t runC = colour[0];
        for (int i = 1; i <= SPECTRUM_BINS; i++) {
            uint8_t c = (i < SPECTRUM_BINS) ? colour[i] : 0xff;
            if (c == runC)
                continue;
            if (runC != 0) {
                point_t r = { (int16_t)(left + barW * run),
                              (int16_t)(wfTop + age) };
                gfx_drawRect(r, (uint16_t)(barW * (i - run)), 1,
                             wfColours[runC], true);
            }
            run = i;
            runC = c;
        }
        int16_t *spare = newer ? newer : rows[2];
        newer = row;
        row = older;
        older = spare;
    }

    /* The cursor, through the graph and the waterfall */
    point_t ca = { (int16_t)(left + barW * cur), (int16_t)top };
    point_t cb = { ca.x, (int16_t)(wfTop + SPECTRUM_WF_ROWS - 1) };
    gfx_drawLine(ca, cb, UI_COLOR_WARN);

    /* Footer bar: fLo, Span, fHi */
    point_t fbar = { 0, UI_HINTBAR_Y };
    gfx_drawRect(fbar, UI_SCREEN_W, UI_HINTBAR_H, UI_COLOR_SURFACE, true);
    _ui_drawDivider(UI_HINTBAR_Y, 0, (int16_t)(UI_SCREEN_W - 1));

    uint32_t fLo = spectrum_binHz(ui_state->spec_center, step, 0);
    uint32_t fHi = spectrum_binHz(ui_state->spec_center, step,
                                  SPECTRUM_BINS - 1);
    char loStr[12], hiStr[12];
    snprintf(loStr, sizeof(loStr), "%lu.%03lu",
             (unsigned long)(fLo / 1000000),
             (unsigned long)(fLo % 1000000 / 1000));
    snprintf(hiStr, sizeof(hiStr), "%lu.%03lu",
             (unsigned long)(fHi / 1000000),
             (unsigned long)(fHi % 1000000 / 1000));
    _ui_specHz(text, sizeof(text), step * SPECTRUM_BINS);

    point_t fl = { 4, (int16_t)(UI_SCREEN_H - 3) };
    gfx_print(fl, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_2, "%s", loStr);
    uint16_t hiW = _ui_mdTextWidth(FONT_SIZE_5PT, hiStr);
    point_t fh = { (int16_t)(UI_SCREEN_W - 4 - hiW), (int16_t)(UI_SCREEN_H - 3) };
    gfx_print(fh, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_2, "%s", hiStr);
    point_t fc = { 0, (int16_t)(UI_SCREEN_H - 3) };
    gfx_print(fc, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, UI_COLOR_ACCENT, "%s",
              text);
}

/* Menu > Band scope: what the spectrum view shows, then Start */
static const char *specItems[] = { "Center", "Bandwidth", "Step", "Start" };
static const ui_state_t *specUi; /* Set by _ui_drawSpectrumMenu() */

static int _ui_specItem(char *buf, uint8_t len, uint8_t index)
{
    if (index >= 4)
        return -1;
    snprintf(buf, len, "%s", specItems[index]);
    return 0;
}

static int _ui_specValue(char *buf, uint8_t len, uint8_t index)
{
    const ui_state_t *ui = specUi;

    switch (index) {
        case 0:
            if (!ui->edit_mode || ui->menu_selected != 0)
                _ui_mdFreq(buf, len, ui->spec_center);
            else
                _ui_freqTyped(buf, ui);
            return 0;
        case 1:
            _ui_specHz(buf, len,
                       _ui_spectrumStep(ui->spec_zoom) * SPECTRUM_BINS);
            return 0;
        case 2:
            if (ui->spec_step_index == 0)
                snprintf(buf, len, "Auto");
            else
                _ui_specHz(buf, len,
                           freq_steps[(ui->spec_step_index - 1u) % n_freq_steps]);
            return 0;
        case 3:
            buf[0] = '\0';
            return 0;
    }
    return -1;
}

void _ui_drawSpectrumMenu(ui_state_t *ui_state)
{
    specUi = ui_state;
    _ui_drawHeader("Band Scope", ui_state->menu_selected, 4);
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected, _ui_specItem,
                          _ui_specValue);
}
#endif

#ifdef CONFIG_APRS
/** Sleek amber-focused inline editor card for APRS text/coord fields */
static void _ui_aprsEditCard(const char *label, const char *value, bool cursor,
                             const char *hintL, const char *hintC,
                             const char *hintR)
{
    _ui_drawHeader("APRS", 0, 0);

    point_t lp = { UI_MARGIN, (int16_t)(UI_CONTENT_Y + 18) };
    gfx_print(lp, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_2, "%s", label);

    point_t bp = { UI_MARGIN, (int16_t)(UI_CONTENT_Y + 26) };
    uint16_t bw = (uint16_t)(UI_SCREEN_W - 2 * UI_MARGIN);
    uint16_t bh = 36;
#ifdef CONFIG_PIX_FMT_RGB565
    gfx_drawRoundRect(bp, bw, bh, UI_RADIUS, _ui_tint(UI_COLOR_WARN, 24), true);
    gfx_drawRoundRect(bp, bw, bh, UI_RADIUS, UI_COLOR_WARN, false);
#else
    gfx_drawRect(bp, bw, bh, color_white, false);
#endif

    char disp[60];
    snprintf(disp, sizeof(disp), "%s%s", value, cursor ? "_" : "");
    fontSize_t font = FONT_SIZE_12PT;
    uint16_t room = (uint16_t)(bw - 12);
    if (_ui_mdTextWidth(font, disp) > room)
        font = FONT_SIZE_8PT;
    if (_ui_mdTextWidth(font, disp) > room)
        font = FONT_SIZE_6PT;
    if (_ui_mdTextWidth(font, disp) > room)
        _ui_mdFit(disp, font, room);

    uint8_t cap = gfx_getCapHeight(font);
    point_t vp = { 0, (int16_t)(bp.y + (bh + cap) / 2 - 1) };
    gfx_print(vp, font, TEXT_ALIGN_CENTER, UI_COLOR_TEXT, "%s", disp);

    _ui_drawHintBar(hintL, hintC, hintR);
}

/* Menu > APRS: Start first, then radio & beacon settings (enum aprsMenuItems) */
static const char *aprsItems[APRS_M_NUM] = {
    "Start", "Preset", "Custom", "Call", "SSID", "Position",
    "Symbol", "Path", "Message", "Auto Bcn"
};
static const ui_state_t *aprsUi; /* Set by _ui_drawAprsMenu() */

/* By aprs_type_t */
static const char *aprsTypes[] = { "Other",  "Pos",  "Status", "Msg",
                                   "Object", "Item", "Mic-E" };

int _ui_aprsPreset(void)
{
    for (int i = 0; i < aprs_nPresets; i++)
        if (aprs_presets[i].freq == aprs_frequency())
            return i;
    return -1;
}

static const char *_ui_aprsSymLookup(char tbl, char code)
{
    if (tbl == '/') {
        switch (code) {
            case '[': return "HT/Runner";
            case '>': return "Car";
            case '-': return "House";
            case '#': return "Digipeater";
            case 'r': return "Repeater";
            case 'b': return "Bicycle";
            case 'v': return "Van";
            case 'u': return "Truck";
            case 'k': return "Pickup";
            case 'j': return "Jeep";
            case 's': return "Boat";
            case 'Y': return "Yacht";
            case '\'': return "Aircraft";
            case 'O': return "Balloon";
            case '_': return "Weather";
            case 'n': return "Node";
            case 'I': return "TCP/IP";
            case 'a': return "Ambulance";
            case 'f': return "Fire";
            case '!': return "Police";
            default: break;
        }
    } else if (tbl == '\\') {
        switch (code) {
            case '#': return "Digipeater";
            case '&': return "IGate";
            case 'K': return "Kenwood";
            case 'u': return "Truck";
            case 'v': return "Van";
            default: break;
        }
    }
    return NULL;
}

static int _ui_aprsItem(char *buf, uint8_t len, uint8_t index)
{
    if (index >= APRS_M_NUM)
        return -1;
    snprintf(buf, len, "%s", aprsItems[index]);
    return 0;
}

static int _ui_aprsValue(char *buf, uint8_t len, uint8_t index)
{
    int p = _ui_aprsPreset();

    switch (index) {
        case APRS_M_START:
            snprintf(buf, len, "RX/TX");
            return 0;
        case APRS_M_PRESET:
            snprintf(buf, len, "%s", (p < 0) ? "Custom" : aprs_presets[p].name);
            return 0;
        case APRS_M_CUSTOM:
            if (aprsUi->edit_mode && aprsUi->menu_selected == APRS_M_CUSTOM)
                _ui_freqTyped(buf, aprsUi);
            else
                _ui_mdFreq(buf, len, aprs_frequency());
            return 0;
        case APRS_M_CALL:
            snprintf(buf, len, "%s",
                     callsign_isSet(last_state.settings.callsign)
                         ? last_state.settings.callsign
                         : "Not set");
            return 0;
        case APRS_M_SSID: {
            uint8_t s = last_state.settings.aprsSsid;
            if (s == 0)
                snprintf(buf, len, "-7 (def)");
            else if (s >= 16)
                snprintf(buf, len, "None");
            else
                snprintf(buf, len, "-%u", (unsigned)s);
            return 0;
        }
        case APRS_M_POS: {
            int32_t lat = last_state.settings.aprsLatE4;
            int32_t lon = last_state.settings.aprsLonE4;
            if (lat == 0 && lon == 0) {
                snprintf(buf, len, "Not set");
            } else {
                uint32_t al = (uint32_t)(lat < 0 ? -lat : lat);
                uint32_t ao = (uint32_t)(lon < 0 ? -lon : lon);
                snprintf(buf, len, "%c%lu.%lu %c%lu.%lu",
                         lat < 0 ? 'S' : 'N',
                         (unsigned long)(al / 10000u),
                         (unsigned long)((al / 1000u) % 10u),
                         lon < 0 ? 'W' : 'E',
                         (unsigned long)(ao / 10000u),
                         (unsigned long)((ao / 1000u) % 10u));
            }
            return 0;
        }
        case APRS_M_SYM:
            snprintf(buf, len, "%s",
                     aprs_symbolName(last_state.settings.aprsSymbol));
            return 0;
        case APRS_M_PATH:
            snprintf(buf, len, "%s",
                     aprs_pathName(last_state.settings.aprsPath));
            return 0;
        case APRS_M_MSG:
            snprintf(buf, len, "%s",
                     aprs_beaconMsgName(last_state.settings.aprsBeaconMsg));
            return 0;
        case APRS_M_AUTO_BCN:
            snprintf(buf, len, "%s",
                     aprs_beaconIntervalName(last_state.settings.aprsBeaconInt));
            return 0;
    }
    return -1;
}

void _ui_drawAprsMenu(ui_state_t *ui_state)
{
    aprsUi = ui_state;
    if (ui_state->edit_mode && (ui_state->menu_selected == APRS_M_CALL)) {
        _ui_aprsEditCard("Callsign", ui_state->new_callsign, true, "OK Save",
                         NULL, "ESC Back");
        return;
    }
    if (ui_state->edit_mode && (ui_state->menu_selected == APRS_M_POS)) {
        _ui_aprsEditCard(ui_state->aprs_pos_field == 0 ? "Latitude (deg)"
                                                       : "Longitude (deg)",
                         ui_state->aprs_pos_buf, true, "* Sign", "# .",
                         "OK Next");
        return;
    }
    if (ui_state->edit_mode && ui_state->edit_meta_text
        && (ui_state->menu_selected == APRS_M_MSG)) {
        _ui_aprsEditCard("Beacon comment", ui_state->new_meta_text, false,
                         "OK Save", NULL, "ESC Back");
        return;
    }
    _ui_drawHeader("APRS", ui_state->menu_selected, APRS_M_NUM);
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected, _ui_aprsItem,
                          _ui_aprsValue);
}

/* Heard list rows: the callsign, then how long ago and what it sent */
static int _ui_aprsCall(char *buf, uint8_t len, uint8_t index)
{
    aprs_station_t st;
    if (!aprs_heardGet(index, &st))
        return -1;
    snprintf(buf, len, "%s", st.call);
    return 0;
}

static int _ui_aprsAgeType(char *buf, uint8_t len, uint8_t index)
{
    aprs_station_t st;
    char age[8];
    if (!aprs_heardGet(index, &st))
        return -1;
    _ui_mdAge(age, sizeof(age), (uint32_t)getTick() - st.lastHeard);
    snprintf(buf, len, "%s %s", age,
             (st.info.type <= APRS_MICE) ? aprsTypes[st.info.type] : "?");
    return 0;
}

/* Redrawn with every status event (10 a second): new frames and the ages */
void _ui_drawAprsList(ui_state_t *ui_state)
{
    char freq[16], title[44];
    uint32_t txTotal = aprs_txTotal();
    uint8_t unread = aprs_msgUnread();
    uint8_t heard = aprs_heardCount();

    _ui_mdFreq(freq, sizeof(freq), aprs_frequency());
    if (aprs_txActive())
        snprintf(title, sizeof(title), "%s", freq);
    else if (txTotal > 0)
        snprintf(title, sizeof(title), "%s r%lu t%lu", freq,
                 (unsigned long)aprs_rxTotal(), (unsigned long)txTotal);
    else
        snprintf(title, sizeof(title), "%s rx %lu", freq,
                 (unsigned long)aprs_rxTotal());

    _ui_drawHeader(title, 0, 0);
    int16_t rxRight = (int16_t)(UI_SCREEN_W - UI_MARGIN);
    if (aprs_txActive()) {
        rxRight = (int16_t)(_ui_drawBadgeRight(rxRight, 2, "TX", UI_BADGE_TX)
                            - UI_GAP);
    }
    if (unread > 0) {
        char ub[8];
        snprintf(ub, sizeof(ub), "M%u", (unsigned)unread);
        _ui_drawBadgeRight(rxRight, 2, ub, UI_BADGE_RX);
    }

    if (heard == 0) {
        uint8_t peak, rms;
        aprs_getAfLevel(&peak, &rms);
        point_t cpos = { UI_MARGIN, (int16_t)(UI_CONTENT_Y + 8) };
        uint16_t cw = (uint16_t)(UI_SCREEN_W - 2 * UI_MARGIN);
        uint16_t ch = (uint16_t)(UI_HINTBAR_Y - cpos.y - 8);
        _ui_drawCard(cpos, cw, ch);

        point_t bp = { (int16_t)((UI_SCREEN_W
                                  - _ui_pillWidth(FONT_SIZE_6PT, "LISTENING"))
                                 / 2),
                       (int16_t)(cpos.y + 10) };
        _ui_drawBadge(bp, "LISTENING", UI_BADGE_ACCENT);

        point_t sub = { 0, (int16_t)(cpos.y + 38) };
        gfx_print(sub, FONT_SIZE_8PT, TEXT_ALIGN_CENTER, UI_COLOR_TEXT_2,
                  "Waiting for packets");

        point_t af = { (int16_t)(cpos.x + 10), (int16_t)(cpos.y + 56) };
        gfx_print(af, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_3, "AF");
        point_t m1 = { (int16_t)(cpos.x + 26), (int16_t)(cpos.y + 51) };
        _ui_drawMeter(m1, (uint16_t)(cw - 36), 5, rms, 100, UI_COLOR_ACCENT, 3);

        point_t pk = { (int16_t)(cpos.x + 10), (int16_t)(cpos.y + 69) };
        gfx_print(pk, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_3, "PK");
        point_t m2 = { (int16_t)(cpos.x + 26), (int16_t)(cpos.y + 64) };
        _ui_drawMeter(m2, (uint16_t)(cw - 36), 5, peak, 100,
                      _ui_levelColor(peak, 75, 25), 3);
    } else {
        uint8_t rows = (uint8_t)UI_LIST_ROWS(UI_HINTBAR_Y);
        _ui_drawMenuListValueMax(ui_state, ui_state->menu_selected,
                                 (rows > 0) ? rows : 1, _ui_aprsCall,
                                 _ui_aprsAgeType);
    }

    if (!aprs_txActive()) {
        char msgHint[16];
        snprintf(msgHint, sizeof(msgHint), "* Msg(%u)",
                 (unsigned)aprs_msgCount());
        if (last_state.settings.aprsBeaconInt > 0)
            _ui_drawHintBar("# Bcn", msgHint,
                            aprs_beaconIntervalName(
                                last_state.settings.aprsBeaconInt));
        else
            _ui_drawHintBar("# Bcn", NULL, msgHint);
    }
}

/** Micro-degrees as degrees with 4 decimals */
static void _ui_aprsDeg(char *buf, size_t len, int32_t udeg)
{
    uint32_t a = (udeg < 0) ? 0u - (uint32_t)udeg : (uint32_t)udeg;
    snprintf(buf, len, "%s%lu.%04lu", (udeg < 0) ? "-" : "",
             (unsigned long)(a / 1000000), (unsigned long)(a % 1000000 / 100));
}

/** Advance buffer offset n by snprintf return r, clamped to cap - 1 */
static size_t _ui_aprsAdvance(size_t n, int r, size_t cap)
{
    if (r <= 0)
        return n;
    size_t add = (size_t)r;
    if (add >= cap - n)
        return cap - 1;
    return n + add;
}

/** One station: path, position, dist/bearing, symbol, Mic-E, text, raw frame */
void _ui_drawAprsDetail(ui_state_t *ui_state)
{
    static aprs_station_t st;
    static char text[512];
    bool found = false;
    char lat[16], lon[16];
    size_t n = 0;

    for (uint8_t i = 0; !found && aprs_heardGet(i, &st); i++)
        found = (strcmp(st.call, ui_state->aprs_call) == 0);

    _ui_drawHeader(ui_state->aprs_call, 0, 0);
    if (found && st.info.emergency)
        _ui_drawBadgeRight((int16_t)(UI_SCREEN_W - UI_MARGIN), 2, "EMERG",
                           UI_BADGE_TX);

    if (!found) {
        gfx_print(layout.line3_pos, layout.line3_font, TEXT_ALIGN_CENTER,
                  UI_COLOR_TEXT_3, "No longer in list");
        _ui_drawHintBar(NULL, NULL, "ESC Back");
        return;
    }

    text[0] = '\0';
    if (st.info.emergency) {
        int r = snprintf(text + n, sizeof(text) - n, "!!! EMERGENCY !!!\n");
        n = _ui_aprsAdvance(n, r, sizeof(text));
    } else if (st.info.micEStatus[0] != '\0') {
        int r = snprintf(text + n, sizeof(text) - n, "Status: %s\n",
                         st.info.micEStatus);
        n = _ui_aprsAdvance(n, r, sizeof(text));
    }
    if (st.count > 0) {
        int r = snprintf(text + n, sizeof(text) - n, "Heard %ux\n",
                         (unsigned)st.count);
        n = _ui_aprsAdvance(n, r, sizeof(text));
    }
    /* TNC2 is SRC>DST,DIGI,...:info: the path is between > and : */
    const char *path = strchr(st.tnc2, '>');
    const char *end = path ? strchr(path, ':') : NULL;
    if (path && end) {
        int r = snprintf(text + n, sizeof(text) - n, "Path %.*s\n",
                         (int)(end - path - 1), path + 1);
        n = _ui_aprsAdvance(n, r, sizeof(text));
    }
    if (st.info.hasPos) {
        _ui_aprsDeg(lat, sizeof(lat), st.info.lat);
        _ui_aprsDeg(lon, sizeof(lon), st.info.lon);
        int r = snprintf(text + n, sizeof(text) - n, "Pos %s %s\n", lat, lon);
        n = _ui_aprsAdvance(n, r, sizeof(text));
        uint32_t dist10 = 0;
        char brg[4];
        if (aprs_distBrg(last_state.settings.aprsLatE4,
                         last_state.settings.aprsLonE4,
                         st.info.lat / 100, st.info.lon / 100,
                         &dist10, brg)) {
            r = snprintf(text + n, sizeof(text) - n, "Dist %lu.%lu km %s\n",
                         (unsigned long)(dist10 / 10u),
                         (unsigned long)(dist10 % 10u), brg);
            n = _ui_aprsAdvance(n, r, sizeof(text));
        }
    }
    if (st.info.hasSpeedCourse) {
        int r = snprintf(text + n, sizeof(text) - n, "Spd %u km/h  %03u deg\n",
                         (unsigned)st.info.speedKmh,
                         (unsigned)st.info.courseDeg);
        n = _ui_aprsAdvance(n, r, sizeof(text));
    }
    {
        const char *symName = _ui_aprsSymLookup(st.info.symTable,
                                                st.info.symCode);
        int r;
        if (symName != NULL)
            r = snprintf(text + n, sizeof(text) - n, "%s  %s (%c%c)\n",
                         (st.info.type <= APRS_MICE) ? aprsTypes[st.info.type]
                                                     : "?",
                         symName,
                         st.info.symTable ? st.info.symTable : ' ',
                         st.info.symCode ? st.info.symCode : ' ');
        else
            r = snprintf(text + n, sizeof(text) - n, "%s  sym %c%c\n",
                         (st.info.type <= APRS_MICE) ? aprsTypes[st.info.type]
                                                     : "?",
                         st.info.symTable ? st.info.symTable : ' ',
                         st.info.symCode ? st.info.symCode : ' ');
        n = _ui_aprsAdvance(n, r, sizeof(text));
    }
    if (st.info.name[0] != '\0') {
        int r = snprintf(text + n, sizeof(text) - n, "%s\n", st.info.name);
        n = _ui_aprsAdvance(n, r, sizeof(text));
    }
    if (st.info.text[0] != '\0') {
        int r = snprintf(text + n, sizeof(text) - n, "%s\n", st.info.text);
        n = _ui_aprsAdvance(n, r, sizeof(text));
    }
    snprintf(text + n, sizeof(text) - n, "\n%s", st.tnc2);

    /* Scrolled by whole lines, no further than the last one */
    fontSize_t font = layout.message_font;
    uint16_t maxX = (uint16_t)(UI_SCREEN_W - UI_MARGIN - UI_SCROLLBAR_W);
    int16_t clipTop = (int16_t)(UI_CONTENT_Y + 3);
    int16_t clipBot = (int16_t)(UI_HINTBAR_Y - 2);
    int16_t lineH = (int16_t)gfx_measureText(font, "", 0, maxX, SIZE_MAX);
    int16_t textH = (int16_t)gfx_measureText(font, text, UI_MARGIN, maxX,
                                             SIZE_MAX);
    int16_t visH = (int16_t)(clipBot - clipTop + 1);
    int16_t over = (int16_t)(textH - visH);
    int16_t maxScroll = (over > 0 && lineH > 0) ? (int16_t)((over + lineH - 1) / lineH)
                                                : 0;
    if (ui_state->aprs_scroll > maxScroll)
        ui_state->aprs_scroll = (uint8_t)maxScroll;

    point_t pos = { UI_MARGIN,
                    (int16_t)(clipTop + gfx_getFontHeight(font)
                              - ui_state->aprs_scroll * lineH) };
    gfx_printBufferClipped(pos, font, TEXT_ALIGN_LEFT, UI_COLOR_TEXT, text,
                           maxX, clipTop, clipBot);
    if (maxScroll > 0 && lineH > 0) {
        uint16_t visLines = (uint16_t)(visH / lineH);
        uint16_t totLines = (uint16_t)((textH + lineH - 1) / lineH);
        _ui_drawScrollbar(ui_state->aprs_scroll, visLines > 0 ? visLines : 1,
                          totLines, UI_HINTBAR_Y);
    }
    _ui_drawHintBar("UP/DN Scroll", NULL, "ESC Back");
}

/** APRS Messages inbox/outbox + canned reply picker */
void _ui_drawAprsMsgs(ui_state_t *ui_state)
{
    uint8_t count = aprs_msgCount();

    if (ui_state->aprs_reply_open) {
        static const char *const replies[4] = {
            "QSL", "73", "On my way", "QRV (VFO MHz)"
        };
        _ui_drawHeader("Quick Reply", ui_state->aprs_reply_sel, 4);
        for (uint8_t i = 0; i < 4; i++) {
            char label[24];
            snprintf(label, sizeof(label), "%s", replies[i]);
            _ui_drawListItem((int16_t)(UI_LIST_Y + i * UI_ROW_H), label, NULL,
                             i == ui_state->aprs_reply_sel, false, false);
        }
        _ui_drawHintBar("OK Send", NULL, "ESC Cancel");
        return;
    }

    if (count == 0) {
        _ui_drawHeader("APRS Msgs", 0, 0);
        gfx_print(layout.line3_pos, layout.line3_font, TEXT_ALIGN_CENTER,
                  UI_COLOR_TEXT_3, "No messages");
        _ui_drawHintBar(NULL, NULL, "ESC Back");
        return;
    }

    if (ui_state->aprs_msg_sel >= count)
        ui_state->aprs_msg_sel = (uint8_t)(count - 1u);

    _ui_drawHeader("APRS Msgs", ui_state->aprs_msg_sel, count);

    const uint16_t rowH = 32;
    uint16_t rows = (uint16_t)((UI_HINTBAR_Y - UI_LIST_Y) / rowH);
    if (rows == 0)
        rows = 1;
    bool hasScroll = (count > rows);
    uint16_t first = _ui_listFirst(ui_state->aprs_msg_sel, rows, count);
    int16_t left = (int16_t)(UI_MARGIN + 2);
    int16_t right = (int16_t)(UI_SCREEN_W - UI_MARGIN
                              - (hasScroll ? UI_SCROLLBAR_W : 0));

    for (uint8_t i = (uint8_t)first; i < count && i < first + rows; i++) {
        aprs_msg_t m;
        if (!aprs_msgGet(i, &m))
            break;
        int16_t top = (int16_t)(UI_LIST_Y + (i - first) * rowH);
        bool sel = (i == ui_state->aprs_msg_sel);
        color_t ink = _ui_drawListRowH(top, rowH, sel, false, hasScroll);

        char head[24], body[72];
        snprintf(head, sizeof(head), "%s%s", m.outgoing ? ">" : "<",
                 m.outgoing ? m.to : m.from);
#ifdef CONFIG_PIX_FMT_RGB565
        color_t headCol = m.outgoing ? UI_COLOR_ACCENT : UI_COLOR_RX;
#else
        color_t headCol = ink;
#endif
        point_t p1 = { left, (int16_t)(top + 13) };
        gfx_print(p1, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, headCol, "%s", head);
        if (m.outgoing) {
            const char *ack = m.acked ? "ACK" : "...";
            uint16_t aw = _ui_mdTextWidth(FONT_SIZE_6PT, ack);
            point_t pa = { (int16_t)(right - aw), (int16_t)(top + 12) };
#ifdef CONFIG_PIX_FMT_RGB565
            color_t ackCol = m.acked ? UI_COLOR_RX : UI_COLOR_TEXT_3;
#else
            color_t ackCol = ink;
#endif
            gfx_print(pa, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, ackCol, "%s", ack);
        }

        snprintf(body, sizeof(body), "%s", m.text);
        _ui_mdFit(body, FONT_SIZE_6PT, (uint16_t)(right - left));
        point_t p2 = { left, (int16_t)(top + 26) };
#ifdef CONFIG_PIX_FMT_RGB565
        color_t subCol = sel ? UI_COLOR_TEXT_2 : UI_COLOR_TEXT_3;
#else
        color_t subCol = ink;
#endif
        gfx_print(p2, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, subCol, "%s", body);
        (void)ink;
    }
    if (hasScroll)
        _ui_drawScrollbar(first, rows, count, UI_HINTBAR_Y);
    _ui_drawHintBar("OK Reply", NULL, "ESC Back");
}
#endif

#ifdef CONFIG_BCAST_FM
/**
 * Broadcast FM radio: the station large, what is happening below it, and
 * its signal. From Menu > FM radio.
 */
void _ui_drawBcast(ui_state_t *ui_state)
{
    struct bcastStatus st;
    point_t big, small;
    char text[32];

    bcast_get(&st);
    _ui_drawHeader("FM Radio", 0, 0);
    _ui_mdLines(&big, &small);

    if (last_state.channel.mode != OPMODE_FM) {
        point_t cpos = { UI_MARGIN, (int16_t)(UI_CONTENT_Y + 12) };
        uint16_t cw = (uint16_t)(UI_SCREEN_W - 2 * UI_MARGIN);
        _ui_drawCard(cpos, cw, 74);
        struct mdBadge b[1];
        snprintf(b[0].text, sizeof(b[0].text), "FM ONLY");
        b[0].kind = UI_BADGE_WARN;
        _ui_mdBadgeRow((int16_t)(cpos.y + 10), b, 1);
        _ui_mdBigLine(big, FONT_SIZE_12PT, 8, NULL, UI_COLOR_TEXT_2,
                      "Switch to FM", UI_COLOR_TEXT_2);
        gfx_print(small, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_TEXT_3,
                  "Side + 5 changes mode");
        return;
    }

    uint32_t hz = (st.state != BCAST_OFF) ?
                      st.hz :
                      (uint32_t)last_state.settings.bcastFreq * 100000u;
    uint16_t unit = (uint16_t)(hz / 100000u);

    /* Preset badge in top bar right if matched */
    for (int i = 0; i < BCAST_PRESETS; i++) {
        if (last_state.settings.bcastPreset[i] == unit) {
            char pb[8];
            snprintf(pb, sizeof(pb), "P%d", i + 1);
            _ui_drawBadgeRight((int16_t)(UI_SCREEN_W - UI_MARGIN), 2, pb,
                               UI_BADGE_BRAND);
            break;
        }
    }

    /* Badge strip: typing / note / seeking / WFM */
    struct mdBadge b[2];
    size_t n = 0;
    long long now = getTick();
    if (ui_state->bcast_digits[0] != '\0') {
        snprintf(b[n].text, sizeof(b[n].text), "Go to %s_",
                 ui_state->bcast_digits);
        b[n++].kind = UI_BADGE_WARN;
    } else if (ui_state->bcast_note != NULL
               && now - ui_state->bcast_note_tick < 1500) {
        snprintf(b[n].text, sizeof(b[n].text), "%s", ui_state->bcast_note);
        b[n++].kind = UI_BADGE_BRAND;
    } else if (st.state == BCAST_SEEKING) {
        snprintf(b[n].text, sizeof(b[n].text), "SEEKING...");
        b[n++].kind = UI_BADGE_WARN;
    } else {
        snprintf(b[n].text, sizeof(b[n].text), "WFM");
        b[n++].kind = UI_BADGE_ACCENT;
        snprintf(b[n].text, sizeof(b[n].text), "87.5-108");
        b[n++].kind = UI_BADGE_NEUTRAL;
    }
    _ui_mdBadgeRow((int16_t)(UI_CONTENT_Y + 6), b, n);

    snprintf(text, sizeof(text), "%u.%u MHz", unit / 10, unit % 10);
    color_t c = (st.state == BCAST_SEEKING || st.channelBusy) ? UI_COLOR_TEXT_2
                                                              : UI_COLOR_TEXT;
    _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, c, text, c);

    /* Below: the channel when heard instead, else key hint */
    if (st.channelBusy) {
        bool tx = rtx_getCurrentStatus().opStatus == TX;
        _ui_mdStatusLine(small, tx ? "TX" : "RX",
                         tx ? UI_BADGE_TX : UI_BADGE_RX,
                         last_state.channel.name,
                         tx ? UI_COLOR_TX : UI_COLOR_RX);
    } else {
        gfx_print(small, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_TEXT_3,
                  "Hold ^v:Seek   1-9:Save");
    }

    unsigned rssi = st.rssi;
    _ui_mdMeter("SIG", rssi, 80, _ui_mdTraffic(rssi, 40, 20), 0, "SNR", st.snr,
                15, UI_COLOR_ACCENT);
}
#endif

#ifdef CONFIG_REPLAY
static const char *_ui_replayModeTag(uint8_t mode)
{
    switch (mode) {
        case OPMODE_FM:    return "FM";
        case OPMODE_DMR:   return "DMR";
        case OPMODE_M17:   return "M17";
        case OPMODE_TETRA: return "TET";
        case OPMODE_NXDN:  return "NXD";
        case OPMODE_P25:   return "P25";
        case OPMODE_YSF:   return "YSF";
        case OPMODE_DSTAR: return "DST";
        default:           return "";
    }
}

/**
 * Instant replay playing: a gold transport banner over the top bar with a
 * play icon, clip index, elapsed/total seconds, and mode/TG info.
 */
void _ui_drawReplay(void)
{
    struct replayStatus r;

    replay_get(&r);
    if (!r.playing)
        return;

    point_t origin = { 0, 0 };
    gfx_drawRect(origin, UI_SCREEN_W, UI_TOPBAR_H, UI_COLOR_BRAND, true);
    _ui_drawDivider(UI_TOPBAR_H, 0, (int16_t)(UI_SCREEN_W - 1));

    /* Small vector play triangle on the left */
    for (int i = 0; i < 4; i++) {
        point_t t = { (int16_t)(5 + i), (int16_t)(4 + i) };
        gfx_drawRect(t, 1, (uint16_t)(8 - 2 * i), UI_COLOR_BG, true);
    }

    point_t pos = { 0, UI_TOPBAR_BASE_S };
    struct replayInfo ri;
    if (replay_info(r.index, &ri)) {
        const char *m = _ui_replayModeTag(ri.tag.mode);
        if (ri.tag.ids && ri.tag.dst != 0)
            gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_BG,
                      "%s TG%lu %u/%u %u/%us", m, (unsigned long)ri.tag.dst,
                      (unsigned)r.index, (unsigned)r.count,
                      (unsigned)r.played, (unsigned)r.length);
        else if (m[0] != '\0')
            gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_BG,
                      "Rpl %s %u/%u %u/%us", m, (unsigned)r.index,
                      (unsigned)r.count, (unsigned)r.played, (unsigned)r.length);
        else
            gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_BG,
                      "Replay %u/%u %us/%us", (unsigned)r.index,
                      (unsigned)r.count, (unsigned)r.played, (unsigned)r.length);
    } else {
        gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_BG,
                  "Replay %u/%u %us/%us", (unsigned)r.index, (unsigned)r.count,
                  (unsigned)r.played, (unsigned)r.length);
    }
}
#endif

#ifdef CONFIG_SCAN
/* Menu > Range scan: Lower, Upper, Step, Start */
static const char *rscanItems[] = { "Lower", "Upper", "Step", "Start" };
static const ui_state_t *rscanUi;

static void _ui_rscanStepStr(char *buf, size_t len, uint32_t hz)
{
    if (hz % 1000u == 0)
        snprintf(buf, len, "%luk", (unsigned long)(hz / 1000u));
    else if (hz % 100u == 0)
        snprintf(buf, len, "%lu.%luk", (unsigned long)(hz / 1000u),
                 (unsigned long)(hz % 1000u / 100u));
    else
        snprintf(buf, len, "%lu.%02luk", (unsigned long)(hz / 1000u),
                 (unsigned long)(hz % 1000u / 10u));
}

static int _ui_rscanMenuItem(char *buf, uint8_t len, uint8_t index)
{
    if (index >= 4)
        return -1;
    snprintf(buf, len, "%s", rscanItems[index]);
    return 0;
}

static int _ui_rscanMenuValue(char *buf, uint8_t len, uint8_t index)
{
    const ui_state_t *ui = rscanUi;
    uint32_t lo = last_state.settings.scanRangeLo ? last_state.settings.scanRangeLo
                                                  : 144000000U;
    uint32_t hi = last_state.settings.scanRangeHi ? last_state.settings.scanRangeHi
                                                  : 148000000U;
    uint8_t si = (last_state.settings.scanRangeStep < n_freq_steps)
                     ? last_state.settings.scanRangeStep
                     : 4;
    switch (index) {
        case 0:
            if (ui->edit_mode && ui->menu_selected == 0)
                _ui_freqTyped(buf, ui);
            else
                _ui_mdFreq(buf, len, lo);
            return 0;
        case 1:
            if (ui->edit_mode && ui->menu_selected == 1)
                _ui_freqTyped(buf, ui);
            else
                _ui_mdFreq(buf, len, hi);
            return 0;
        case 2:
            _ui_rscanStepStr(buf, len, freq_steps[si]);
            return 0;
        case 3:
            buf[0] = '\0';
            return 0;
    }
    return -1;
}

void _ui_drawRangeScanMenu(ui_state_t *ui_state)
{
    rscanUi = ui_state;
    _ui_drawHeader("Range Scan", ui_state->menu_selected, 4);
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected, _ui_rscanMenuItem,
                          _ui_rscanMenuValue);
}

void _ui_drawRangeScan(ui_state_t *ui_state)
{
    char stepStr[12], sqTag[8];

    _ui_drawHeader("Range Scan", 0, 0);
    snprintf(sqTag, sizeof(sqTag), "SQ%u",
             (unsigned)state_sqlLevel(&last_state));
    _ui_drawBadgeRight((int16_t)(UI_SCREEN_W - UI_MARGIN), 2, sqTag,
                       UI_BADGE_NEUTRAL);

    /* Status & range badge strip */
    uint32_t lo = last_state.settings.scanRangeLo;
    uint32_t hi = last_state.settings.scanRangeHi;
    uint8_t si = (last_state.settings.scanRangeStep < n_freq_steps)
                     ? last_state.settings.scanRangeStep
                     : 4;
    _ui_rscanStepStr(stepStr, sizeof(stepStr), freq_steps[si]);

    struct mdBadge b[2];
    snprintf(b[0].text, sizeof(b[0].text), "%s",
             ui_state->rscan_busy
                 ? "BUSY"
                 : ((ui_state->rscan_dir < 0) ? "SCAN DN" : "SCAN UP"));
    b[0].kind = ui_state->rscan_busy ? UI_BADGE_RX : UI_BADGE_WARN;
    snprintf(b[1].text, sizeof(b[1].text), "%lu.%lu-%lu.%lu %s",
             (unsigned long)(lo / 1000000U),
             (unsigned long)(lo % 1000000U / 100000U),
             (unsigned long)(hi / 1000000U),
             (unsigned long)(hi % 1000000U / 100000U), stepStr);
    b[1].kind = UI_BADGE_NEUTRAL;
    _ui_mdBadgeRow((int16_t)(UI_CONTENT_Y + 5), b, 2);

    /* Hero current frequency */
    point_t big = { 0, 66 };
    color_t fCol = ui_state->rscan_busy ? UI_COLOR_RX : UI_COLOR_TEXT;
    color_t fTail = ui_state->rscan_busy ? _ui_tint(UI_COLOR_RX, 185)
                                         : UI_COLOR_TEXT_2;
    _ui_mdBigFreq(big, last_state.channel.rx_frequency, fCol, fTail);

    /* Detected CTCSS/DCS tone badge */
    if (ui_state->rscan_tone != 0) {
        struct mdBadge tb[1];
        if (ui_state->rscan_tone & RTX_TONE_DCS)
            snprintf(tb[0].text, sizeof(tb[0].text), "DCS %03o%c",
                     (unsigned)(ui_state->rscan_tone & 0x1ffu),
                     (ui_state->rscan_tone & RTX_TONE_DCS_INV) ? 'I' : 'N');
        else
            snprintf(tb[0].text, sizeof(tb[0].text), "CTCSS %u.%u",
                     (unsigned)(ui_state->rscan_tone / 10u),
                     (unsigned)(ui_state->rscan_tone % 10u));
        tb[0].kind = UI_BADGE_ACCENT;
        _ui_mdBadgeRow(75, tb, 1);
    } else if (ui_state->rscan_busy) {
        point_t nt = { 0, 84 };
        gfx_print(nt, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_TEXT_3,
                  "No tone");
    }

    /* Segmented RSSI bar + squelch tick + dBm readout above hint bar */
    _ui_drawDivider(94, UI_MARGIN, (int16_t)(UI_SCREEN_W - UI_MARGIN - 1));
    char dbm[16];
    snprintf(dbm, sizeof(dbm), "%lddBm", (long)last_state.rssi);
    uint16_t dbmW = _ui_mdTextWidth(FONT_SIZE_5PT, dbm);
    int16_t dbmX = (int16_t)(UI_SCREEN_W - UI_MARGIN - dbmW);
    point_t lbl = { UI_MARGIN, 107 };
    gfx_print(lbl, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_3, "SIG");

    point_t mp = { 24, 102 };
    uint16_t barW = (dbmX > 24 + UI_GAP + 16)
                        ? (uint16_t)(dbmX - 24 - UI_GAP)
                        : 40;
    unsigned slevel = rssiToSlevel(last_state.rssi);
    uint8_t sql = state_sqlLevel(&last_state);
    unsigned mark = (sql == 0) ? 0 : rssiToSlevel(sql_levelToDbm(sql));
    _ui_drawMeter(mp, barW, 5, (uint16_t)slevel, 11,
                  ui_state->rscan_busy ? UI_COLOR_RX
                                       : _ui_mdTraffic(slevel, 7, 4),
                  3);
    if (mark > 0 && mark <= 11)
        _ui_drawMeterTick(mp, barW, 5, (uint16_t)mark, 11, UI_COLOR_WARN);

    point_t dbPos = { dbmX, 107 };
    gfx_print(dbPos, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_2, "%s",
              dbm);

    _ui_drawHintBar("UP/DN Skip", NULL, "OK Use");
}
#endif /* CONFIG_SCAN */

#if defined(CONFIG_DMR_RX) || defined(CONFIG_P25) || defined(CONFIG_YSF) \
    || defined(CONFIG_DSTAR)
/** Length of a time as m:ss */
static void _ui_mdDuration(char *buf, size_t len, long long ms)
{
    if (ms < 0)
        ms = 0;
    unsigned long s = (ms > 359999000LL) ? 359999UL
                                         : (unsigned long)(ms / 1000);
    snprintf(buf, len, "%lu:%02lu", s / 60u, s % 60u);
}
#endif

#ifdef CONFIG_DMR_RX

/**
 * A DMR ID or talkgroup as shown: its name from the channel list's DMR
 * contacts, else its number.
 */
static void _ui_mdId(char *buf, size_t len, uint32_t id)
{
    const char *name = NULL;
#ifdef CONFIG_CHLIST
    name = chlist_dmrName(id);
#endif
    if (name != NULL)
        snprintf(buf, len, "%s", name);
    else
        snprintf(buf, len, "%lu", (unsigned long)id);
}

/** Who a call is to: TG 3020, or the radio called */
static void _ui_mdCallDst(char *buf, size_t len, const struct dmrCall *c)
{
    char id[24];

    if (!c->ids) {
        snprintf(buf, len, "Voice");
        return;
    }
    _ui_mdId(id, sizeof(id), c->dst);
    snprintf(buf, len, "%s %s", c->group ? "TG" : "To", id);
}

/** The timeslot of a call as text */
static const char *_ui_mdSlotName(uint8_t slot)
{
    switch (slot) {
        case 1:
            return "TS1";
        case 2:
            return "TS2";
        default:
            return "Simplex";
    }
}

/** The DMR filters & held TG in the main top bar's free zone */
static void _ui_drawDmrTop(const ui_state_t *ui_state)
{
    (void)ui_state;
    char text[24] = "";
    uint32_t held = dmrStatus_heldTg();
    uint8_t slots = dmr_chSlot(&last_state.channel);
    uint8_t cc = dmr_chRxCc(&last_state.channel);

    if (held != 0) {
        char id[16];
        _ui_mdId(id, sizeof(id), held);
        snprintf(text, sizeof(text), "Hold %.8s", id);
    } else {
        if (slots == 0 && cc == 0)
            return;
        if (slots != 0)
            snprintf(text, sizeof(text), "TS%u", slots);
        if (cc != 0) {
            size_t n = strlen(text);
            snprintf(text + n, sizeof(text) - n, "%sCC%u", (n > 0) ? " " : "",
                     cc - 1);
        }
    }
    _ui_mdTopBadge(_ui_mainTopFreeLeft(), _ui_mainTopFreeRight(), text,
                   UI_BADGE_WARN);
}

/** The DMR meter: volume, signal and decoding quality */
/*
 * The DMR signal level: the strongest of the last half second. A DMR mobile
 * sends one timeslot in two, 30 ms on and 30 off, and each reading of the
 * level falls on one or the other: the meter jumped between full and empty.
 */
#define DMR_RSSI_HOLD_MS 500
#define DMR_RSSI_SAMPLES 16

static float _ui_dmrRssi(void)
{
    static float level[DMR_RSSI_SAMPLES];
    static long long at[DMR_RSSI_SAMPLES];
    static unsigned pos;
    long long now = getTick();

    level[pos] = last_state.rssi;
    at[pos] = now;
    pos = (pos + 1) % DMR_RSSI_SAMPLES;

    float max = last_state.rssi;
    for (unsigned i = 0; i < DMR_RSSI_SAMPLES; i++) {
        if (at[i] != 0 && (now - at[i]) <= DMR_RSSI_HOLD_MS && level[i] > max)
            max = level[i];
    }
    return max;
}

static void _ui_drawDmrMeter(const struct dmrStatus *ds)
{
    unsigned slevel = rssiToSlevel(_ui_dmrRssi());
    unsigned quality = 0;

    /* Full at 12% symbol error or better, empty at 40% */
    if (ds->locked && ds->symbolError < 40)
        quality = (ds->symbolError <= 12) ? 255 :
                                            (40 - ds->symbolError) * 255 / 28;
    _ui_mdMeter("SIG", slevel, 11, _ui_mdTraffic(slevel, 7, 4), 0, "DEC",
                quality, 255, _ui_mdTraffic(quality, 170, 90));
}

#ifdef CONFIG_DMR_TX
/**
 * While transmitting DMR: unified call card with TG/PC, source ID,
 * channel/freq + CC, encryption status, and duration; PWR + MIC meters.
 */
static void _ui_drawDmrTx(bool memory, long long since)
{
    const channel_t *ch = &last_state.channel;
    char hero[32], src[24], meta[40], freq[16], dur[16];

    bool encrypted = false;
#ifdef CONFIG_CHLIST
    uint8_t key[5], keyId;
    encrypted = memory && !last_state.bank_enabled
             && (last_state.channel_index < chlist_channelCount())
             && chlist_dmrKey(last_state.channel_index, key, &keyId);
#endif

    struct dmrStatus ds;
    dmr_getStatus(&ds);
    /* Back to who called this radio, or the channel's own call */
    char id[24];
    _ui_mdId(id, sizeof(id), ds.replyTo ? ds.replyTo : dmrTx_chTalkgroup(ch));
    bool priv = (ds.replyTo != 0) || dmrTx_chPrivate(ch);
    snprintf(hero, sizeof(hero), "%s %s", priv ? "PC" : "TG", id);

    _ui_mdId(src, sizeof(src), dmrTx_radioId(last_state.settings.dmrTxId));

    _ui_mdFreq(freq, sizeof(freq), ch->tx_frequency);
    uint8_t txCc = dmrTx_chColourCode(ch, last_state.settings.dmrTxCcFollowRx,
                                      ds.ccKnown ? ds.colourCode : -1);
    snprintf(meta, sizeof(meta), "%s  CC %u", memory ? ch->name : freq, txCc);

    _ui_mdDuration(dur, sizeof(dur), getTick() - since);
    _ui_mdCallCard(encrypted ? "ENC TX" : "DMR TX",
                   encrypted ? UI_BADGE_WARN : UI_BADGE_TX, dur,
                   encrypted ? UI_COLOR_WARN : UI_COLOR_TX,
                   encrypted ? UI_COLOR_WARN : UI_COLOR_TX, hero, UI_COLOR_TX,
                   "from ", src, UI_COLOR_TEXT, meta, UI_COLOR_TEXT_2);

    _ui_mdMeter("PWR", ch->power / 100, UI_POWER_MAX, UI_COLOR_TX, 0, "MIC",
                _ui_micBar(), 255, UI_COLOR_TX);
}
#endif

void _ui_drawDmrMain(ui_state_t *ui_state, bool memory)
{
    struct dmrStatus ds;
    long long now = getTick();
    char text[40], freq[16];

#ifdef CONFIG_DMR_TX
    static bool wasTx;
    static long long txSince;
    bool tx = (rtx_getCurrentStatus().opStatus == TX);
    if (tx && !wasTx)
        txSince = now;
    wasTx = tx;
    if (tx) {
        _ui_drawDmrTx(memory, txSince);
        return;
    }
#endif

    dmr_getStatus(&ds);
    _ui_drawDmrTop(ui_state);

    const struct dmrStatusCall *sc = dmr_shownCall(&ds, now);
    if (sc != NULL) {
        const struct dmrCall *c = &sc->call;
        char hero[32], src[32], meta[40], dur[16] = "";
        bool emergency = c->ids && (c->options & DMR_OPT_EMERGENCY);
        bool privToMe = c->ids && !c->group
                     && (last_state.settings.dmrTxId != 0)
                     && (c->dst == last_state.settings.dmrTxId);

        _ui_mdCallDst(hero, sizeof(hero), c);

        char alias[32] = "";
        if (dmr_getAlias(c->slot, alias, sizeof(alias)))
            snprintf(src, sizeof(src), "%s", alias);
        else if (c->ids)
            _ui_mdId(src, sizeof(src), c->src);
        else
            snprintf(src, sizeof(src), "unknown");

        uint8_t other = (c->slot == 1) ? 2 : (c->slot == 2) ? 1 : 0;
        bool otherAct = (other != 0) && ds.slot[other].active;
        if (otherAct)
            snprintf(meta, sizeof(meta), "%s  CC %u  [TS%u]",
                     _ui_mdSlotName(c->slot), c->colourCode, (unsigned)other);
        else
            snprintf(meta, sizeof(meta), "%s  CC %u%s", _ui_mdSlotName(c->slot),
                     c->colourCode, c->lateEntry ? "  late" : "");

        const char *stBadge = "ENDED";
        uint8_t stKind = UI_BADGE_NEUTRAL;
        color_t railCol = UI_COLOR_TEXT_3;
        color_t rightCol = UI_COLOR_TEXT_2;
        if (emergency) {
            stBadge = "EMERG";
            stKind = UI_BADGE_TX;
            railCol = UI_COLOR_TX;
            rightCol = UI_COLOR_TX;
        } else if (c->encrypted && sc->decrypted) {
            stBadge = "DECRYPT";
            stKind = UI_BADGE_RX;
            railCol = UI_COLOR_RX;
            rightCol = UI_COLOR_RX;
        } else if (c->encrypted) {
            stBadge = "ENC";
            stKind = UI_BADGE_WARN;
            railCol = UI_COLOR_WARN;
            rightCol = UI_COLOR_WARN;
        } else if (privToMe) {
            stBadge = sc->active ? "PRIV RX" : "REPLY PTT";
            stKind = UI_BADGE_RX;
            railCol = UI_COLOR_RX;
            rightCol = UI_COLOR_RX;
        } else if (sc->active) {
            stBadge = "RX VOICE";
            stKind = UI_BADGE_RX;
            railCol = UI_COLOR_RX;
            rightCol = UI_COLOR_WARN;
        }
        if (sc->active)
            _ui_mdDuration(dur, sizeof(dur), now - sc->start);

        _ui_mdCallCard(stBadge, stKind, dur, rightCol, railCol, hero,
                       emergency ? UI_COLOR_TX : UI_COLOR_ACCENT,
                       (c->ids || alias[0] != '\0') ? "from " : NULL, src,
                       (c->ids || alias[0] != '\0') ? UI_COLOR_TEXT
                                                    : UI_COLOR_TEXT_3,
                       meta, UI_COLOR_RX);
        _ui_drawDmrMeter(&ds);
        return;
    }

    /* Idle view: badge strip, hero freq/channel, status/slot sub-line, meter */
    point_t big, small;
    _ui_mdLines(&big, &small);

    struct mdBadge b[5];
    size_t n = 0;
    snprintf(b[n].text, sizeof(b[n].text), "DMR");
    b[n++].kind = UI_BADGE_ACCENT;

    bool recentData = (ds.lastData != 0) && ((now - ds.lastData) < 1500)
                   && (ds.lastDataType != DMR_DT_IDLE);
    if (recentData) {
        if (ds.lastDataType == DMR_DT_CSBK)
            snprintf(b[n].text, sizeof(b[n].text), "CSBK");
        else
            snprintf(b[n].text, sizeof(b[n].text), "Data TS%u",
                     (unsigned)(ds.lastDataSlot ? ds.lastDataSlot : 1));
        b[n++].kind = UI_BADGE_ACCENT;
    } else if (ds.nRecent > 0) {
        char age[16];
        if (ds.recent[0].call.ids)
            _ui_mdId(b[n].text, sizeof(b[n].text), ds.recent[0].call.src);
        else
            _ui_mdCallDst(b[n].text, sizeof(b[n].text), &ds.recent[0].call);
        b[n++].kind = UI_BADGE_NEUTRAL;
        _ui_mdAge(age, sizeof(age), now - ds.recent[0].last);
        snprintf(b[n].text, sizeof(b[n].text), "%s ago", age);
        b[n++].kind = UI_BADGE_NEUTRAL;
    } else if (ds.locked) {
        if (ds.sync == DMR_SYNC_BS) {
            snprintf(b[n].text, sizeof(b[n].text), "T1* T2*");
            b[n++].kind = UI_BADGE_RX;
        } else {
            snprintf(b[n].text, sizeof(b[n].text), "Simplex");
            b[n++].kind = UI_BADGE_NEUTRAL;
        }
    }
    if (ds.locked && ds.ccKnown && n < 5) {
        bool ccDiff = false;
#ifdef CONFIG_DMR_TX
        uint8_t txCc = dmrTx_chColourCode(&last_state.channel,
                                          last_state.settings.dmrTxCcFollowRx,
                                          ds.colourCode);
        ccDiff = !last_state.channel.rx_only && (ds.colourCode != txCc);
#endif
        if (ccDiff) {
            snprintf(b[n].text, sizeof(b[n].text), "CC%u!=", ds.colourCode);
            b[n++].kind = UI_BADGE_WARN;
        } else {
            snprintf(b[n].text, sizeof(b[n].text), "CC %u", ds.colourCode);
            b[n++].kind = UI_BADGE_RX;
        }
    }
    _ui_mdBadgeRow((int16_t)(UI_CONTENT_Y + 6), b, n);

    uint32_t hz = (ds.tunedHz != 0) ? ds.tunedHz :
                                      last_state.channel.rx_frequency;
    _ui_mdFreq(freq, sizeof(freq), hz);

    if (memory)
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, UI_COLOR_TEXT,
                      last_state.channel.name, UI_COLOR_TEXT);
    else
        _ui_mdBigFreq(big, hz, UI_COLOR_TEXT, UI_COLOR_TEXT_2);

    if (_ui_mdScanText(ui_state, memory, text, sizeof(text))) {
        _ui_mdStatusLine(small, "SCAN", UI_BADGE_WARN, text, UI_COLOR_WARN);
    } else if (ds.locked && ds.sync == DMR_SYNC_BS) {
        struct mdPiece p[2];
        size_t pn = 0;
        for (uint8_t t = 1; t <= 2; t++) {
            snprintf(p[pn].text, sizeof(p[pn].text), "TS%u %s", t,
                     ds.slot[t].active ? "call" : "idle");
            p[pn++].color = ds.slot[t].active ? UI_COLOR_WARN : UI_COLOR_TEXT_3;
        }
        _ui_mdPieces(small, layout.line4_font, p, pn);
    } else {
        color_t sCol = UI_COLOR_TEXT_2;
        const char *badge = NULL;
        uint8_t bKind = UI_BADGE_NEUTRAL;
#ifdef CONFIG_DMR_TX
        if (last_state.channel.rx_only) {
            snprintf(text, sizeof(text), memory ? "Ch%u RX only" : "RX only",
                     last_state.channel_number);
        } else if (last_state.settings.dmrTxId == 0) {
            snprintf(text, sizeof(text), memory ? "Ch%u Set ID" : "Set ID",
                     last_state.channel_number);
            sCol = UI_COLOR_WARN;
        } else {
            char pwr[10];
            _ui_mdPowerStr(pwr, sizeof(pwr), &last_state.channel);
            if (memory)
                snprintf(text, sizeof(text), "Ch%u %s%lu %s",
                         last_state.channel_number,
                         dmrTx_chPrivate(&last_state.channel) ? "PC" : "TG",
                         (unsigned long)dmrTx_chTalkgroup(&last_state.channel),
                         pwr);
            else
                snprintf(text, sizeof(text), "%s%lu  %s",
                         dmrTx_chPrivate(&last_state.channel) ? "PC" : "TG",
                         (unsigned long)dmrTx_chTalkgroup(&last_state.channel),
                         pwr);
        }
#else
        if (memory)
            snprintf(text, sizeof(text), "Ch %u  %s", last_state.channel_number,
                     freq);
        else
            snprintf(text, sizeof(text), "RX only");
#endif
#ifdef CONFIG_CHLIST
        uint8_t key[5], keyId;
        if (memory && !last_state.bank_enabled
            && (last_state.channel_index < chlist_channelCount())
            && chlist_dmrKey(last_state.channel_index, key, &keyId)) {
            badge = "KEY";
            bKind = UI_BADGE_WARN;
        }
#endif
        _ui_mdStatusLine(small, badge, bKind, text, sCol);
    }

    _ui_drawDmrMeter(&ds);
}

#endif /* CONFIG_DMR_RX */

#ifdef CONFIG_NXDN_RX
/** Who an NXDN call is to: TG 100, or the unit called */
static void _ui_nxdnCallDst(char *buf, size_t len, const struct nxdnCall *c)
{
    const char *name = NULL;
#ifdef CONFIG_CHLIST
    if (c->ids)
        name = chlist_nxdnName(c->dst);
#endif
    if (!c->ids)
        snprintf(buf, len, "Voice");
    else if (name != NULL)
        snprintf(buf, len, "%s", name);
    else
        snprintf(buf, len, "%s %u", c->group ? "TG" : "To", c->dst);
}

/** An NXDN unit as shown: its name from the list (NXDN_ID), else ID n */
static void _ui_nxdnUnit(char *buf, size_t len, uint16_t id)
{
    const char *name = NULL;
#ifdef CONFIG_CHLIST
    name = chlist_nxdnName(id);
#endif
    if (name != NULL)
        snprintf(buf, len, "%s", name);
    else
        snprintf(buf, len, "ID %u", id);
}

static const char *_ui_nxdnCipher(uint8_t cipher)
{
    switch (cipher) {
        case NXDN_CIPHER_SCRAMBLER:
            return "SCRAM";
        case NXDN_CIPHER_DES:
            return "DES";
        case NXDN_CIPHER_AES:
            return "AES";
        default:
            return "ENC";
    }
}

/** The NXDN meter: volume, signal and decoding quality, as DMR's */
static void _ui_drawNxdnMeter(const struct nxdnStatus *ns)
{
    unsigned slevel = rssiToSlevel(last_state.rssi);
    unsigned quality = 0;

    if (ns->locked && ns->symbolError < 40)
        quality = (ns->symbolError <= 12) ? 255 :
                                            (40 - ns->symbolError) * 255 / 28;
    _ui_mdMeter("SIG", slevel, 11, _ui_mdTraffic(slevel, 7, 4), 0, "DEC",
                quality, 255, _ui_mdTraffic(quality, 170, 90));
}

#ifdef CONFIG_NXDN_TX
static void _ui_drawNxdnTx(bool memory, long long since)
{
    const channel_t *ch = &last_state.channel;
    char hero[32], src[24], meta[40], freq[16], dur[16];

    uint16_t tg = nxdnTx_chTalkgroup(ch);
    const char *name = NULL;
#ifdef CONFIG_CHLIST
    name = chlist_nxdnName(tg);
#endif
    if (name != NULL)
        snprintf(hero, sizeof(hero), "%s", name);
    else
        snprintf(hero, sizeof(hero), "TG %u", tg);

    _ui_nxdnUnit(src, sizeof(src), nxdnTx_unitId(last_state.settings.nxdnTxId));
    _ui_mdFreq(freq, sizeof(freq), ch->tx_frequency);
    snprintf(meta, sizeof(meta), "%s  RAN %u", memory ? ch->name : freq,
             nxdnTx_chRan(ch));
    _ui_mdDuration(dur, sizeof(dur), getTick() - since);

    _ui_mdCallCard("NXDN TX", UI_BADGE_TX, dur, UI_COLOR_TX, UI_COLOR_TX, hero,
                   UI_COLOR_TX, "from ", src, UI_COLOR_TEXT, meta,
                   UI_COLOR_TEXT_2);

    _ui_mdMeter("PWR", ch->power / 100, UI_POWER_MAX, UI_COLOR_TX, 0, "MIC",
                _ui_micBar(), 255, UI_COLOR_TX);
}
#endif

void _ui_drawNxdnMain(ui_state_t *ui_state, bool memory)
{
    struct nxdnStatus ns;
    long long now = getTick();
    char text[40], freq[16];

#ifdef CONFIG_NXDN_TX
    static bool wasTx;
    static long long txSince;
    bool tx = (rtx_getCurrentStatus().opStatus == TX);
    if (tx && !wasTx)
        txSince = now;
    wasTx = tx;
    if (tx) {
        _ui_drawNxdnTx(memory, txSince);
        return;
    }
#endif

    nxdn_getStatus(&ns);

    const struct nxdnStatusCall *sc = nxdn_shownCall(&ns, now);
    if (sc != NULL) {
        const struct nxdnCall *c = &sc->call;
        char hero[32], src[24], meta[40], dur[16] = "";
        bool emergency = c->ids && c->emergency;

        _ui_nxdnCallDst(hero, sizeof(hero), c);
        if (c->ids)
            _ui_nxdnUnit(src, sizeof(src), c->src);
        else
            snprintf(src, sizeof(src), "unknown");

        if (ns.followHz != 0) {
            _ui_mdFreq(freq, sizeof(freq), ns.followHz);
            snprintf(meta, sizeof(meta), "RAN %u  %s", c->ran, freq);
        } else if (c->ranKnown) {
            snprintf(meta, sizeof(meta), "NXDN  RAN %u%s", c->ran,
                     c->lateEntry ? "  late" : "");
        } else {
            snprintf(meta, sizeof(meta), "NXDN%s",
                     c->lateEntry ? "  late" : "");
        }

        const char *stBadge = "ENDED";
        uint8_t stKind = UI_BADGE_NEUTRAL;
        color_t railCol = UI_COLOR_TEXT_3;
        color_t rightCol = UI_COLOR_TEXT_2;
        if (emergency) {
            stBadge = "EMERG";
            stKind = UI_BADGE_TX;
            railCol = UI_COLOR_TX;
            rightCol = UI_COLOR_TX;
        } else if (c->ids && c->cipher != NXDN_CIPHER_NONE) {
            stBadge = _ui_nxdnCipher(c->cipher);
            stKind = UI_BADGE_WARN;
            railCol = UI_COLOR_WARN;
            rightCol = UI_COLOR_WARN;
        } else if (sc->active) {
            stBadge = "RX VOICE";
            stKind = UI_BADGE_RX;
            railCol = UI_COLOR_RX;
            rightCol = UI_COLOR_WARN;
        }
        if (sc->active)
            _ui_mdDuration(dur, sizeof(dur), now - sc->start);

        _ui_mdCallCard(stBadge, stKind, dur, rightCol, railCol, hero,
                       emergency ? UI_COLOR_TX : UI_COLOR_ACCENT,
                       c->ids ? "from " : NULL, src,
                       c->ids ? UI_COLOR_TEXT : UI_COLOR_TEXT_3, meta,
                       UI_COLOR_RX);
        _ui_drawNxdnMeter(&ns);
        return;
    }

    /* Idle view */
    point_t big, small;
    _ui_mdLines(&big, &small);

    struct mdBadge b[4];
    size_t n = 0;
    snprintf(b[n].text, sizeof(b[n].text), ns.control ? "NXDN CC" : "NXDN");
    b[n++].kind = ns.control ? UI_BADGE_RX : UI_BADGE_ACCENT;
    if (ns.nRecent > 0) {
        char age[16];
        if (ns.recent[0].call.ids)
            _ui_nxdnUnit(b[n].text, sizeof(b[n].text), ns.recent[0].call.src);
        else
            snprintf(b[n].text, sizeof(b[n].text), "Voice");
        b[n++].kind = UI_BADGE_NEUTRAL;
        _ui_mdAge(age, sizeof(age), now - ns.recent[0].last);
        snprintf(b[n].text, sizeof(b[n].text), "%s ago", age);
        b[n++].kind = UI_BADGE_NEUTRAL;
    } else if (ns.locked) {
        snprintf(b[n].text, sizeof(b[n].text), "Carrier");
        b[n++].kind = UI_BADGE_NEUTRAL;
    }
    if (ns.locked && ns.ranKnown && n < 4) {
        snprintf(b[n].text, sizeof(b[n].text), "RAN %u", ns.ran);
        b[n++].kind = UI_BADGE_RX;
    }
    _ui_mdBadgeRow((int16_t)(UI_CONTENT_Y + 6), b, n);

    uint32_t hz = (ns.tunedHz != 0) ? ns.tunedHz :
                                      last_state.channel.rx_frequency;
    _ui_mdFreq(freq, sizeof(freq), hz);

    if (memory)
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, UI_COLOR_TEXT,
                      last_state.channel.name, UI_COLOR_TEXT);
    else
        _ui_mdBigFreq(big, hz, UI_COLOR_TEXT, UI_COLOR_TEXT_2);

    if (_ui_mdScanText(ui_state, memory, text, sizeof(text))) {
        _ui_mdStatusLine(small, "SCAN", UI_BADGE_WARN, text, UI_COLOR_WARN);
    } else {
        color_t sCol = UI_COLOR_TEXT_2;
#ifdef CONFIG_NXDN_TX
        if (last_state.channel.rx_only) {
            snprintf(text, sizeof(text), memory ? "Ch%u RX only" : "RX only",
                     last_state.channel_number);
        } else if (last_state.settings.nxdnTxId == 0) {
            snprintf(text, sizeof(text), memory ? "Ch%u Set ID" : "Set ID",
                     last_state.channel_number);
            sCol = UI_COLOR_WARN;
        } else {
            char pwr[10];
            _ui_mdPowerStr(pwr, sizeof(pwr), &last_state.channel);
            uint16_t tg = nxdnTx_chTalkgroup(&last_state.channel);
            if (memory)
                snprintf(text, sizeof(text), "Ch%u TG%u %s",
                         last_state.channel_number, (unsigned)tg, pwr);
            else
                snprintf(text, sizeof(text), "TG%u  %s", (unsigned)tg, pwr);
        }
#else
        if (memory)
            snprintf(text, sizeof(text), "Ch %u  %s", last_state.channel_number,
                     freq);
        else
            snprintf(text, sizeof(text), "RX only");
#endif
        _ui_mdSmallLine(small, sCol, text);
    }

    _ui_drawNxdnMeter(&ns);
}
#endif /* CONFIG_NXDN_RX */

#ifdef CONFIG_P25

/** Format a P25 call destination (TG alias/number or unit ID) */
static void _ui_p25CallDst(char *buf, size_t len, const struct p25Call *c)
{
    const char *name = NULL;

    if (!c->ids) {
        snprintf(buf, len, "Voice");
        return;
    }
    if (c->group) {
#ifdef CONFIG_CHLIST
        name = chlist_p25TgName(c->tgid, NULL);
#endif
        if (name != NULL)
            snprintf(buf, len, "%s", name);
        else
            snprintf(buf, len, "TG %u", (unsigned)c->tgid);
    } else {
#ifdef CONFIG_CHLIST
        name = chlist_p25RidName(c->dst);
#endif
        if (name != NULL)
            snprintf(buf, len, "%s", name);
        else
            snprintf(buf, len, "To %lu", (unsigned long)c->dst);
    }
}

/** Format a P25 source radio ID (alias from P25X or numeric ID) */
static void _ui_p25Src(char *buf, size_t len, uint32_t rid)
{
    const char *name = NULL;
#ifdef CONFIG_CHLIST
    name = chlist_p25RidName(rid);
#endif
    if (name != NULL)
        snprintf(buf, len, "%s", name);
    else
        snprintf(buf, len, "ID %lu", (unsigned long)rid);
}

/** P25 meter: SIG (S-level) and DEC (symbol error quality), traffic light */
static void _ui_drawP25Meter(const struct p25Status *ps)
{
    unsigned slevel = rssiToSlevel(last_state.rssi);
    unsigned quality = 0;

    if (ps->locked && ps->symbolError < 40u)
        quality = (ps->symbolError <= 12u)
                      ? 255u
                      : (40u - ps->symbolError) * 255u / 28u;
    _ui_mdMeter("SIG", slevel, 11, _ui_mdTraffic(slevel, 7, 4), 0, "DEC",
                quality, 255, _ui_mdTraffic(quality, 170, 90));
}

#ifdef CONFIG_P25_TX
static void _ui_drawP25Tx(bool memory, long long since)
{
    const channel_t *ch = &last_state.channel;
    char hero[24], src[24], meta[44], freq[16], dur[16];

    snprintf(hero, sizeof(hero), "TG %u", (unsigned)p25Tx_chTalkgroup(ch));
    uint32_t rid = p25Tx_radioId(last_state.settings.p25TxId,
                                 last_state.settings.dmrTxId);
    snprintf(src, sizeof(src), "ID %lu", (unsigned long)rid);
    _ui_mdFreq(freq, sizeof(freq), ch->tx_frequency);
    snprintf(meta, sizeof(meta), "%s  NAC %03X", memory ? ch->name : freq,
             (unsigned)p25Tx_effectiveNac(ch));
    _ui_mdDuration(dur, sizeof(dur), getTick() - since);

    _ui_mdCallCard("P25 TX", UI_BADGE_TX, dur, UI_COLOR_TX, UI_COLOR_TX, hero,
                   UI_COLOR_TX, "from ", src, UI_COLOR_TEXT, meta,
                   UI_COLOR_TEXT_2);

    _ui_mdMeter("PWR", ch->power / 100, UI_POWER_MAX, UI_COLOR_TX, 0, "MIC",
                _ui_micBar(), 255, UI_COLOR_TX);
}
#endif

void _ui_drawP25Main(ui_state_t *ui_state, bool memory)
{
    static struct p25Status ps;
    long long now = getTick();
    char text[40], freq[16];

#ifdef CONFIG_P25_TX
    static bool wasTx;
    static long long txSince;
    bool tx = (rtx_getCurrentStatus().opStatus == TX);
    if (tx && !wasTx)
        txSince = now;
    wasTx = tx;
    if (tx) {
        (void)ui_state;
        _ui_drawP25Tx(memory, txSince);
        return;
    }
#endif

    p25_getStatus(&ps);

    const struct p25StatusCall *sc = p25_shownCall(&ps, now);
    if (sc != NULL) {
        const struct p25Call *c = &sc->call;
        char hero[32], src[28], meta[40], stTag[24], dur[16] = "";

        if (c->group && ps.patchMember != 0) {
            const char *mname = NULL;
#ifdef CONFIG_CHLIST
            mname = chlist_p25TgName(ps.patchMember, NULL);
#endif
            if (mname != NULL)
                snprintf(hero, sizeof(hero), "%s (P)", mname);
            else
                snprintf(hero, sizeof(hero), "TG %u (P)",
                         (unsigned)ps.patchMember);
        } else {
            _ui_p25CallDst(hero, sizeof(hero), c);
        }

        bool hasSrc = c->ids && c->src != 0;
        if (hasSrc)
            _ui_p25Src(src, sizeof(src), c->src);
        else
            snprintf(src, sizeof(src), "unknown");

        uint16_t nacVal = c->nacKnown ? c->nac : ps.nac;
        bool hasNac = c->nacKnown || ps.nacKnown;
        if (ps.trunked && ps.vcHz != 0) {
            snprintf(freq, sizeof(freq), "%lu.%04lu",
                     (unsigned long)(ps.vcHz / 1000000u),
                     (unsigned long)(ps.vcHz % 1000000u / 100u));
            if (hasNac)
                snprintf(meta, sizeof(meta), "VC %s  NAC %03X", freq,
                         (unsigned)(nacVal & 0x0FFFu));
            else
                snprintf(meta, sizeof(meta), "VC %s", freq);
        } else if (hasNac) {
            snprintf(meta, sizeof(meta), "P25  NAC %03X",
                     (unsigned)(nacVal & 0x0FFFu));
        } else {
            snprintf(meta, sizeof(meta), "P25");
        }

        uint8_t stKind = UI_BADGE_NEUTRAL;
        color_t railCol = UI_COLOR_TEXT_3;
        color_t rightCol = UI_COLOR_TEXT_2;
        if (c->emergency && c->encrypted) {
            snprintf(stTag, sizeof(stTag), "EMERG %s",
                     p25Status_algName(c->algId));
            stKind = UI_BADGE_TX;
            railCol = UI_COLOR_TX;
            rightCol = UI_COLOR_TX;
        } else if (c->emergency) {
            snprintf(stTag, sizeof(stTag), "EMERG");
            stKind = UI_BADGE_TX;
            railCol = UI_COLOR_TX;
            rightCol = UI_COLOR_TX;
        } else if (c->encrypted) {
            const char *alg = p25Status_algName(c->algId);
            if (c->keyId != 0)
                snprintf(stTag, sizeof(stTag), "ENC %s", alg);
            else if (strcmp(alg, "ENC") == 0 || strcmp(alg, "CLR") == 0)
                snprintf(stTag, sizeof(stTag), "ENC");
            else
                snprintf(stTag, sizeof(stTag), "ENC %s", alg);
            stKind = UI_BADGE_WARN;
            railCol = UI_COLOR_WARN;
            rightCol = UI_COLOR_WARN;
            if (c->keyId != 0)
                snprintf(dur, sizeof(dur), "k%04X", (unsigned)c->keyId);
        } else if (sc->active) {
            snprintf(stTag, sizeof(stTag), "RX VOICE");
            stKind = UI_BADGE_RX;
            railCol = UI_COLOR_RX;
            rightCol = UI_COLOR_WARN;
        } else {
            snprintf(stTag, sizeof(stTag), "ENDED");
        }
        if (sc->active && dur[0] == '\0')
            _ui_mdDuration(dur, sizeof(dur), now - sc->start);

        _ui_mdCallCard(stTag, stKind, dur, rightCol, railCol, hero,
                       c->emergency ? UI_COLOR_TX : UI_COLOR_ACCENT,
                       hasSrc ? "from " : NULL, src,
                       hasSrc ? UI_COLOR_TEXT : UI_COLOR_TEXT_3, meta,
                       UI_COLOR_RX);
        _ui_drawP25Meter(&ps);
        return;
    }

    /* Idle or control channel view */
    point_t big, small;
    _ui_mdLines(&big, &small);

    struct mdBadge b[4];
    size_t n = 0;
    if (ps.trunked) {
        if (ps.trunkState == P25_TRUNK_VC_ACQUIRE
            || ps.trunkState == P25_TRUNK_VC_ACTIVE) {
            snprintf(b[n].text, sizeof(b[n].text), "VC");
            b[n++].kind = UI_BADGE_WARN;
        } else if (ps.trunkState == P25_TRUNK_CC_HUNT) {
            snprintf(b[n].text, sizeof(b[n].text), "P25T CC");
            b[n++].kind = UI_BADGE_WARN;
        } else {
            snprintf(b[n].text, sizeof(b[n].text), "P25T CC");
            b[n++].kind = ps.ccLocked ? UI_BADGE_RX : UI_BADGE_ACCENT;
        }
        if (ps.ccLocked) {
            snprintf(b[n].text, sizeof(b[n].text), "CC %u%%",
                     (unsigned)ps.ccQuality);
            b[n++].kind = (ps.ccQuality >= 70u) ? UI_BADGE_RX
                        : (ps.ccQuality >= 35u) ? UI_BADGE_WARN
                                                : UI_BADGE_TX;
        }
    } else {
        snprintf(b[n].text, sizeof(b[n].text), "P25");
        b[n++].kind = UI_BADGE_ACCENT;
        if (ps.nRecent > 0) {
            char age[16];
            _ui_p25CallDst(b[n].text, sizeof(b[n].text), &ps.recent[0].call);
            b[n++].kind = UI_BADGE_NEUTRAL;
            _ui_mdAge(age, sizeof(age), now - ps.recent[0].last);
            snprintf(b[n].text, sizeof(b[n].text), "%s ago", age);
            b[n++].kind = UI_BADGE_NEUTRAL;
        } else if (ps.locked) {
            snprintf(b[n].text, sizeof(b[n].text), "Carrier");
            b[n++].kind = UI_BADGE_NEUTRAL;
        }
    }
    if (ps.nacKnown && n < 4) {
        snprintf(b[n].text, sizeof(b[n].text), "NAC %03X",
                 (unsigned)(ps.nac & 0x0FFFu));
        b[n++].kind = UI_BADGE_NEUTRAL;
    }
    _ui_mdBadgeRow((int16_t)(UI_CONTENT_Y + 6), b, n);

    uint32_t hz = (ps.tunedHz != 0) ? ps.tunedHz
                                    : last_state.channel.rx_frequency;
    _ui_mdFreq(freq, sizeof(freq), hz);

    if (memory)
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, UI_COLOR_TEXT,
                      last_state.channel.name, UI_COLOR_TEXT);
    else
        _ui_mdBigFreq(big, hz, UI_COLOR_TEXT, UI_COLOR_TEXT_2);

    if (_ui_mdScanText(ui_state, memory, text, sizeof(text))) {
        _ui_mdStatusLine(small, "SCAN", UI_BADGE_WARN, text, UI_COLOR_WARN);
    } else if (ps.trunked && ps.lastMiss.reason != P25_MISS_NONE
               && (now - ps.lastMiss.tickMs) < 3000) {
        const struct p25GrantMiss *m = &ps.lastMiss;
        switch (m->reason) {
            case P25_MISS_TDMA:
                snprintf(text, sizeof(text), "%u Ph2", (unsigned)m->tgid);
                break;
            case P25_MISS_BAND:
                snprintf(text, sizeof(text), "%u %lu.%02lu band",
                         (unsigned)m->tgid,
                         (unsigned long)(m->freqHz / 1000000u),
                         (unsigned long)(m->freqHz % 1000000u / 10000u));
                break;
            case P25_MISS_ENC:
                snprintf(text, sizeof(text), "%u ENC", (unsigned)m->tgid);
                break;
            case P25_MISS_NOIDEN:
                snprintf(text, sizeof(text), "%u no IDEN", (unsigned)m->tgid);
                break;
            case P25_MISS_NOFOLLOW:
                snprintf(text, sizeof(text), "%u -> %lu.%03lu",
                         (unsigned)m->tgid,
                         (unsigned long)(m->freqHz / 1000000u),
                         (unsigned long)(m->freqHz % 1000000u / 1000u));
                break;
            default:
                snprintf(text, sizeof(text), "%u skipped", (unsigned)m->tgid);
                break;
        }
        _ui_mdStatusLine(small, "SKIP", UI_BADGE_WARN, text, UI_COLOR_WARN);
    } else if (ps.trunked && ps.sysId != 0) {
        if (ps.siteId != 0 || ps.rfssId != 0)
            snprintf(text, sizeof(text), "%03X  %u-%u",
                     (unsigned)(ps.sysId & 0x0FFFu), (unsigned)ps.rfssId,
                     (unsigned)ps.siteId);
        else
            snprintf(text, sizeof(text), "%03X",
                     (unsigned)(ps.sysId & 0x0FFFu));
        _ui_mdStatusLine(small, "SYS", UI_BADGE_ACCENT, text, UI_COLOR_RX);
    } else {
        color_t sCol = UI_COLOR_TEXT_2;
#ifdef CONFIG_P25_TX
        if (ps.trunked || last_state.channel.rx_only) {
            snprintf(text, sizeof(text), memory ? "Ch%u RX only" : "RX only",
                     last_state.channel_number);
        } else if (last_state.settings.p25TxId == 0
                   && last_state.settings.dmrTxId == 0) {
            snprintf(text, sizeof(text), memory ? "Ch%u Set ID" : "Set ID",
                     last_state.channel_number);
            sCol = UI_COLOR_WARN;
        } else {
            char pwr[10];
            _ui_mdPowerStr(pwr, sizeof(pwr), &last_state.channel);
            if (memory)
                snprintf(text, sizeof(text), "Ch%u TG%u %03X %s",
                         last_state.channel_number,
                         (unsigned)p25Tx_chTalkgroup(&last_state.channel),
                         (unsigned)p25Tx_effectiveNac(&last_state.channel),
                         pwr);
            else
                snprintf(text, sizeof(text), "TG%u  %03X  %s",
                         (unsigned)p25Tx_chTalkgroup(&last_state.channel),
                         (unsigned)p25Tx_effectiveNac(&last_state.channel),
                         pwr);
        }
#else
        if (memory)
            snprintf(text, sizeof(text), "Ch %u  %s", last_state.channel_number,
                     freq);
        else
            snprintf(text, sizeof(text), "RX only");
#endif
        _ui_mdSmallLine(small, sCol, text);
    }

    _ui_drawP25Meter(&ps);
}

static const char *_ui_p25MissName(uint8_t reason)
{
    switch (reason) {
        case P25_MISS_NOIDEN:   return "no IDEN";
        case P25_MISS_BAND:     return "out of band";
        case P25_MISS_TDMA:     return "Phase 2";
        case P25_MISS_ENC:      return "encrypted";
        case P25_MISS_NOFOLLOW: return "follow off";
        case P25_MISS_FILTER:   return "filtered";
        default:                return NULL;
    }
}

/**
 * Recent P25 calls, newest first: Enter toggles detail card, # holds TG,
 * * toggles lockout (shown as L/O badge).
 */
void _ui_drawP25Recent(ui_state_t *ui_state)
{
    static struct p25Status ps;
    long long now = getTick();

    p25_getStatus(&ps);

    if (ps.nRecent == 0) {
        _ui_drawHeader("P25 Calls", 0, 0);
        gfx_print(layout.line3_pos, layout.line3_font, TEXT_ALIGN_CENTER,
                  UI_COLOR_TEXT_3, "None yet");
        _ui_drawHintBar(NULL, NULL, "ESC Back");
        return;
    }

    if (ui_state->menu_selected >= ps.nRecent)
        ui_state->menu_selected = (uint8_t)(ps.nRecent - 1u);

    _ui_drawHeader("P25 Calls", ui_state->menu_selected, ps.nRecent);

    if (ui_state->p25_recent_detail) {
        const struct p25StatusCall *r = &ps.recent[ui_state->menu_selected];
        char dst[24], src[24], dur[16], freq[16], val[32];
        bool lo = p25Status_isLockedOut(r->call.tgid);

        _ui_p25CallDst(dst, sizeof(dst), &r->call);
        if (r->call.ids && r->call.src != 0)
            _ui_p25Src(src, sizeof(src), r->call.src);
        else
            snprintf(src, sizeof(src), "unknown");
        _ui_mdDuration(dur, sizeof(dur),
                       (r->last > r->start) ? (r->last - r->start) : 0);

        point_t cpos = { UI_MARGIN, (int16_t)(UI_CONTENT_Y + 4) };
        uint16_t cw = (uint16_t)(UI_SCREEN_W - 2 * UI_MARGIN);
        uint16_t ch = (uint16_t)(UI_HINTBAR_Y - cpos.y - 4);
        _ui_drawCard(cpos, cw, ch);

        int16_t lx = (int16_t)(cpos.x + 6);
        int16_t rx = (int16_t)(cpos.x + cw - 6);
        int16_t y = (int16_t)(cpos.y + 15);
        gfx_print((point_t){ lx, y }, FONT_SIZE_8PT, TEXT_ALIGN_LEFT,
                  lo ? UI_COLOR_TX : UI_COLOR_ACCENT, "%s", dst);
        if (lo)
            _ui_drawBadgeRight(rx, (int16_t)(cpos.y + 4), "L/O", UI_BADGE_TX);
        _ui_drawDivider((int16_t)(cpos.y + 19), lx, (int16_t)(rx - 1));

        y = (int16_t)(cpos.y + 31);
        gfx_print((point_t){ lx, y }, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                  UI_COLOR_TEXT_3, "Source");
        uint16_t vw = _ui_mdTextWidth(FONT_SIZE_6PT, src);
        gfx_print((point_t){ (int16_t)(rx - vw), y }, FONT_SIZE_6PT,
                  TEXT_ALIGN_LEFT, UI_COLOR_TEXT, "%s", src);

        y += 12;
        gfx_print((point_t){ lx, y }, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                  UI_COLOR_TEXT_3, r->call.nacKnown ? "NAC / Dur" : "Duration");
        if (r->call.nacKnown)
            snprintf(val, sizeof(val), "%03X  %s",
                     (unsigned)(r->call.nac & 0x0FFFu), dur);
        else
            snprintf(val, sizeof(val), "%s", dur);
        vw = _ui_mdTextWidth(FONT_SIZE_6PT, val);
        gfx_print((point_t){ (int16_t)(rx - vw), y }, FONT_SIZE_6PT,
                  TEXT_ALIGN_LEFT, UI_COLOR_TEXT_2, "%s", val);

        y += 12;
        gfx_print((point_t){ lx, y }, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                  UI_COLOR_TEXT_3, "Audio");
        if (r->call.encrypted)
            snprintf(val, sizeof(val), "%s k%04X",
                     p25Status_algName(r->call.algId), (unsigned)r->call.keyId);
        else
            snprintf(val, sizeof(val), "Clear");
        vw = _ui_mdTextWidth(FONT_SIZE_6PT, val);
        gfx_print((point_t){ (int16_t)(rx - vw), y }, FONT_SIZE_6PT,
                  TEXT_ALIGN_LEFT,
                  r->call.encrypted ? UI_COLOR_WARN : UI_COLOR_RX, "%s", val);

        if (r->vcHz != 0) {
            y += 12;
            _ui_mdFreq(freq, sizeof(freq), r->vcHz);
            gfx_print((point_t){ lx, y }, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                      UI_COLOR_TEXT_3, "Voice Ch");
            vw = _ui_mdTextWidth(FONT_SIZE_6PT, freq);
            gfx_print((point_t){ (int16_t)(rx - vw), y }, FONT_SIZE_6PT,
                      TEXT_ALIGN_LEFT, UI_COLOR_TEXT_2, "%s", freq);
        }
        const char *miss = _ui_p25MissName(r->missReason);
        if (miss != NULL) {
            y += 12;
            gfx_print((point_t){ lx, y }, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                      UI_COLOR_TEXT_3, "Missed");
            vw = _ui_mdTextWidth(FONT_SIZE_6PT, miss);
            gfx_print((point_t){ (int16_t)(rx - vw), y }, FONT_SIZE_6PT,
                      TEXT_ALIGN_LEFT, UI_COLOR_WARN, "%s", miss);
        }

        _ui_drawHintBar("# Hold", "* L/O", "ESC Back");
        return;
    }

    const uint16_t rowH = 32;
    uint16_t rows = (uint16_t)((UI_HINTBAR_Y - UI_LIST_Y) / rowH);
    if (rows == 0)
        rows = 1;
    bool hasScroll = (ps.nRecent > rows);
    uint16_t first = _ui_listFirst(ui_state->menu_selected, rows, ps.nRecent);
    int16_t left = (int16_t)(UI_MARGIN + 2);
    int16_t right = (int16_t)(UI_SCREEN_W - UI_MARGIN
                              - (hasScroll ? UI_SCROLLBAR_W : 0));

    for (uint8_t i = (uint8_t)first; i < ps.nRecent && i < first + rows; i++) {
        const struct p25StatusCall *r = &ps.recent[i];
        int16_t top = (int16_t)(UI_LIST_Y + (i - first) * rowH);
        bool sel = (i == ui_state->menu_selected);
        bool lo = (r->call.tgid != 0) && p25Status_isLockedOut(r->call.tgid);
        char dst[28], age[16], line[44];

        color_t ink = _ui_drawListRowH(top, rowH, sel, false, hasScroll);

        _ui_p25CallDst(dst, sizeof(dst), &r->call);
        if (lo) {
            size_t dn = strlen(dst);
            snprintf(dst + dn, sizeof(dst) - dn, " [L/O]");
        }
        _ui_mdAge(age, sizeof(age), now - r->last);
        uint16_t ageW = _ui_mdTextWidth(FONT_SIZE_6PT, age);
        uint16_t avail = (right > left + ageW + UI_GAP)
                             ? (uint16_t)(right - left - ageW - UI_GAP)
                             : 0;
        _ui_mdFit(dst, FONT_SIZE_8PT, avail);

#ifdef CONFIG_PIX_FMT_RGB565
        color_t col = r->call.emergency ? UI_COLOR_TX
                    : lo                ? UI_COLOR_TX
                    : r->call.encrypted ? UI_COLOR_WARN
                                        : (sel ? UI_COLOR_TEXT : UI_COLOR_ACCENT);
        color_t ageCol = sel ? UI_COLOR_TEXT_2 : UI_COLOR_TEXT_3;
        color_t subCol = sel ? UI_COLOR_TEXT_2 : UI_COLOR_TEXT_3;
#else
        color_t col = ink;
        color_t ageCol = ink;
        color_t subCol = ink;
#endif
        point_t p1 = { left, (int16_t)(top + 13) };
        gfx_print(p1, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, col, "%s", dst);
        point_t pa = { (int16_t)(right - ageW), (int16_t)(top + 12) };
        gfx_print(pa, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, ageCol, "%s", age);

        if (r->call.ids && r->call.src != 0) {
            char src[24];
            _ui_p25Src(src, sizeof(src), r->call.src);
            if (r->call.encrypted) {
                const char *alg = p25Status_algName(r->call.algId);
                snprintf(line, sizeof(line), "%s  ENC %s", src, alg);
            } else if (r->call.nacKnown) {
                snprintf(line, sizeof(line), "%s  NAC %03X", src,
                         (unsigned)(r->call.nac & 0x0FFFu));
            } else {
                snprintf(line, sizeof(line), "%s", src);
            }
        } else if (r->call.encrypted) {
            snprintf(line, sizeof(line), "ENC %s",
                     p25Status_algName(r->call.algId));
        } else if (r->call.nacKnown) {
            snprintf(line, sizeof(line), "NAC %03X",
                     (unsigned)(r->call.nac & 0x0FFFu));
        } else {
            snprintf(line, sizeof(line), "P25");
        }
        _ui_mdFit(line, FONT_SIZE_6PT, (uint16_t)(right - left));
        point_t p2 = { left, (int16_t)(top + 26) };
        gfx_print(p2, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, subCol, "%s", line);
        (void)ink;
    }
    if (hasScroll)
        _ui_drawScrollbar(first, rows, ps.nRecent, UI_HINTBAR_Y);
    _ui_drawHintBar("OK Info", "# Hold", "* L/O");
}

#endif /* CONFIG_P25 */

#ifdef CONFIG_YSF

/** Check whether a YSF callsign field holds a real callsign (not empty/stars) */
static bool _ui_ysfHasCall(const char *s)
{
    if (s == NULL || s[0] == '\0')
        return false;
    for (size_t i = 0; s[i] != '\0'; i++) {
        if (s[i] != '*' && s[i] != ' ')
            return true;
    }
    return false;
}

/** YSF Data Type tag for the main screen */
static const char *_ui_ysfDtName(uint8_t dt)
{
    switch (dt) {
        case YSF_DT_VD1:
            return "DN1";
        case YSF_DT_DATA_FR:
            return "DATA";
        case YSF_DT_VD2:
            return "DN";
        case YSF_DT_VOICE_FR:
            return "VW";
        default:
            return "YSF";
    }
}

/** Compact YSF Data Type tag for the recent calls list */
static const char *_ui_ysfDtShort(uint8_t dt)
{
    switch (dt) {
        case YSF_DT_VD1:
            return "DN1";
        case YSF_DT_DATA_FR:
            return "DA";
        case YSF_DT_VD2:
            return "DN";
        case YSF_DT_VOICE_FR:
            return "VW";
        default:
            return "YSF";
    }
}

/** YSF meter: SIG (S-level) and DEC (symbol error quality), traffic light */
static void _ui_drawYsfMeter(const struct ysfStatus *ys)
{
    unsigned slevel = rssiToSlevel(last_state.rssi);
    unsigned quality = 0;

    if (ys->locked && ys->symbolError < 40u)
        quality = (ys->symbolError <= 12u)
                      ? 255u
                      : (40u - ys->symbolError) * 255u / 28u;
    _ui_mdMeter("SIG", slevel, 11, _ui_mdTraffic(slevel, 7, 4), 0, "DEC",
                quality, 255, _ui_mdTraffic(quality, 170, 90));
}

/**
 * Yaesu System Fusion (YSF) main screen (160x128 RGB565).
 * During a call: source callsign large, destination or repeater path,
 * voice/data mode tag + DG-ID, and Voice/Data duration or Ended badge.
 * When idle: last heard callsign / DG-ID filter, frequency or channel name
 * large, listening/locked status, and SIG + DEC meters.
 */
#ifdef CONFIG_YSF_TX
static void _ui_drawYsfTx(bool memory, long long since)
{
    const channel_t *ch = &last_state.channel;
    char freq[16], call[11], rid[6], sub[28], dur[16];

    ysfTx_callsign(last_state.settings.callsign, call);
    call[10] = '\0';
    for (int i = 9; i >= 0 && call[i] == ' '; i--)
        call[i] = '\0';

    ysfTx_radioId(last_state.settings.ysfRadioId, rid);
    rid[5] = '\0';

    snprintf(sub, sizeof(sub), "ID %s  DG %02u", rid,
             (unsigned)ysfTx_effectiveDgId(&last_state.channel));
    _ui_mdFreq(freq, sizeof(freq), ch->tx_frequency);
    _ui_mdDuration(dur, sizeof(dur), getTick() - since);

    _ui_mdCallCard("YSF DN TX", UI_BADGE_TX, dur, UI_COLOR_TX, UI_COLOR_TX,
                   call, UI_COLOR_TX, NULL, sub, UI_COLOR_TEXT,
                   memory ? ch->name : freq, UI_COLOR_TEXT_2);

    _ui_mdMeter("PWR", ch->power / 100, UI_POWER_MAX, UI_COLOR_TX, 0, "MIC",
                _ui_micBar(), 255, UI_COLOR_TX);
}
#endif

void _ui_drawYsfMain(ui_state_t *ui_state, bool memory)
{
#ifdef CONFIG_YSF_SECTION
    static struct ysfStatus ys __attribute__((section(CONFIG_YSF_SECTION)));
#else
    static struct ysfStatus ys;
#endif
    long long now = getTick();
    char text[40], freq[16];

#ifdef CONFIG_YSF_TX
    static bool wasTx;
    static long long txSince;
    bool tx = (rtx_getCurrentStatus().opStatus == TX);
    if (tx && !wasTx)
        txSince = now;
    wasTx = tx;
    if (tx) {
        (void)ui_state;
        _ui_drawYsfTx(memory, txSince);
        return;
    }
#endif

    ysf_getStatus(&ys);

    const struct ysfStatusCall *sc = ysf_shownCall(&ys, now);
    if (sc != NULL) {
        const struct ysfCallInfo *c = &sc->call;
        char sub[24], meta[40], dur[16] = "";
        const char *srcStr = _ui_ysfHasCall(c->src) ? c->src : "YSF";
        const char *subPrefix = "-> ";

        if (_ui_ysfHasCall(c->dst) && strcmp(c->dst, "ALL") != 0) {
            snprintf(sub, sizeof(sub), "%s", c->dst);
        } else if (_ui_ysfHasCall(c->down)) {
            subPrefix = "via ";
            snprintf(sub, sizeof(sub), "%s", c->down);
        } else if (_ui_ysfHasCall(c->up)) {
            subPrefix = "via ";
            snprintf(sub, sizeof(sub), "%s", c->up);
        } else {
            snprintf(sub, sizeof(sub), "ALL");
        }

        if (c->radioId[0] != '\0')
            snprintf(meta, sizeof(meta), "%s  DG %02u  ID %s",
                     _ui_ysfDtName(c->dt), (unsigned)c->dgId, c->radioId);
        else
            snprintf(meta, sizeof(meta), "%s  DG-ID %02u",
                     _ui_ysfDtName(c->dt), (unsigned)c->dgId);

        bool isData = (c->dt == YSF_DT_DATA_FR);
        const char *stBadge = "ENDED";
        uint8_t stKind = UI_BADGE_NEUTRAL;
        color_t railCol = UI_COLOR_TEXT_3;
        color_t rightCol = UI_COLOR_TEXT_2;
        if (sc->active) {
            stBadge = isData ? "RX DATA" : "RX VOICE";
            stKind = isData ? UI_BADGE_ACCENT : UI_BADGE_RX;
            railCol = isData ? UI_COLOR_ACCENT : UI_COLOR_RX;
            rightCol = isData ? UI_COLOR_ACCENT : UI_COLOR_WARN;
            _ui_mdDuration(dur, sizeof(dur), now - sc->start);
        }

        _ui_mdCallCard(stBadge, stKind, dur, rightCol, railCol, srcStr,
                       UI_COLOR_ACCENT, subPrefix, sub, UI_COLOR_TEXT, meta,
                       UI_COLOR_RX);
        _ui_drawYsfMeter(&ys);
        return;
    }

    /* Idle view */
    point_t big, small;
    _ui_mdLines(&big, &small);

    struct mdBadge b[4];
    size_t n = 0;
    snprintf(b[n].text, sizeof(b[n].text), "YSF");
    b[n++].kind = UI_BADGE_ACCENT;
    if (ys.nRecent > 0) {
        char age[16];
        const char *lastSrc = _ui_ysfHasCall(ys.recent[0].call.src)
                                  ? ys.recent[0].call.src
                                  : "YSF";
        snprintf(b[n].text, sizeof(b[n].text), "%s", lastSrc);
        b[n++].kind = UI_BADGE_NEUTRAL;
        _ui_mdAge(age, sizeof(age), now - ys.recent[0].last);
        snprintf(b[n].text, sizeof(b[n].text), "%s ago", age);
        b[n++].kind = UI_BADGE_NEUTRAL;
    } else if (ys.locked) {
        snprintf(b[n].text, sizeof(b[n].text), "Locked");
        b[n++].kind = UI_BADGE_RX;
    }
    if (n < 4) {
        uint8_t rxDg = ysfRx_effectiveDgId(&last_state.channel);
        uint8_t txDg = ysfTx_effectiveDgId(&last_state.channel);
        snprintf(b[n].text, sizeof(b[n].text), "DG %02u/%02u",
                 (unsigned)(rxDg % 100u), (unsigned)(txDg % 100u));
        /* Sent on another DG-ID than heard: this badge is always drawn */
        b[n++].kind = (rxDg != txDg) ? UI_BADGE_WARN :
                      (rxDg != 0)    ? UI_BADGE_RX :
                                       UI_BADGE_NEUTRAL;
    }
    _ui_mdBadgeRow((int16_t)(UI_CONTENT_Y + 6), b, n);

    uint32_t hz = (ys.tunedHz != 0) ? ys.tunedHz
                                    : last_state.channel.rx_frequency;
    _ui_mdFreq(freq, sizeof(freq), hz);

    if (memory)
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, UI_COLOR_TEXT,
                      last_state.channel.name, UI_COLOR_TEXT);
    else
        _ui_mdBigFreq(big, hz, UI_COLOR_TEXT, UI_COLOR_TEXT_2);

    if (_ui_mdScanText(ui_state, memory, text, sizeof(text))) {
        _ui_mdStatusLine(small, "SCAN", UI_BADGE_WARN, text, UI_COLOR_WARN);
    } else {
        color_t sCol = UI_COLOR_TEXT_2;
#ifdef CONFIG_YSF_TX
        if (last_state.channel.rx_only) {
            snprintf(text, sizeof(text), memory ? "Ch%u RX only" : "RX only",
                     last_state.channel_number);
        } else if (!callsign_isSet(last_state.settings.callsign)) {
            snprintf(text, sizeof(text),
                     memory ? "Ch%u Set call" : "Set callsign",
                     last_state.channel_number);
            sCol = UI_COLOR_WARN;
        } else {
            char pwr[10];
            _ui_mdPowerStr(pwr, sizeof(pwr), &last_state.channel);
            if (memory)
                snprintf(text, sizeof(text), "Ch%u  %s  %s",
                         last_state.channel_number, last_state.settings.callsign,
                         pwr);
            else
                snprintf(text, sizeof(text), "%s  %s",
                         last_state.settings.callsign, pwr);
        }
#else
        if (memory)
            snprintf(text, sizeof(text), "Ch %u  %s", last_state.channel_number,
                     freq);
        else
            snprintf(text, sizeof(text), "RX only");
#endif
        _ui_mdSmallLine(small, sCol, text);
    }

    _ui_drawYsfMeter(&ys);
}

/**
 * Recent YSF calls, newest first: Enter sets RX+TX DG-ID.
 */
void _ui_drawYsfRecent(ui_state_t *ui_state)
{
#ifdef CONFIG_YSF_SECTION
    static struct ysfStatus ys __attribute__((section(CONFIG_YSF_SECTION)));
#else
    static struct ysfStatus ys;
#endif
    long long now = getTick();

    ysf_getStatus(&ys);

    if (ys.nRecent == 0) {
        _ui_drawHeader("YSF Calls", 0, 0);
        gfx_print(layout.line3_pos, layout.line3_font, TEXT_ALIGN_CENTER,
                  UI_COLOR_TEXT_3, "None yet");
        _ui_drawHintBar(NULL, NULL, "ESC Back");
        return;
    }

    if (ui_state->menu_selected >= ys.nRecent)
        ui_state->menu_selected = (uint8_t)(ys.nRecent - 1u);

    _ui_drawHeader("YSF Calls", ui_state->menu_selected, ys.nRecent);

    const uint16_t rowH = 32;
    uint16_t rows = (uint16_t)((UI_HINTBAR_Y - UI_LIST_Y) / rowH);
    if (rows == 0)
        rows = 1;
    bool hasScroll = (ys.nRecent > rows);
    uint16_t first = _ui_listFirst(ui_state->menu_selected, rows, ys.nRecent);
    int16_t left = (int16_t)(UI_MARGIN + 2);
    int16_t right = (int16_t)(UI_SCREEN_W - UI_MARGIN
                              - (hasScroll ? UI_SCROLLBAR_W : 0));

    for (uint8_t i = (uint8_t)first; i < ys.nRecent && i < first + rows; i++) {
        const struct ysfStatusCall *r = &ys.recent[i];
        int16_t top = (int16_t)(UI_LIST_Y + (i - first) * rowH);
        bool sel = (i == ui_state->menu_selected);
        char age[16], head[20], line[40];
        const char *src = _ui_ysfHasCall(r->call.src) ? r->call.src : "YSF";

        color_t ink = _ui_drawListRowH(top, rowH, sel, false, hasScroll);

        _ui_mdAge(age, sizeof(age), now - r->last);
        uint16_t ageW = _ui_mdTextWidth(FONT_SIZE_6PT, age);
        snprintf(head, sizeof(head), "%s", src);
        uint16_t avail = (right > left + ageW + UI_GAP)
                             ? (uint16_t)(right - left - ageW - UI_GAP)
                             : 0;
        _ui_mdFit(head, FONT_SIZE_8PT, avail);

#ifdef CONFIG_PIX_FMT_RGB565
        color_t hCol = sel ? UI_COLOR_TEXT : UI_COLOR_ACCENT;
        color_t sCol = sel ? UI_COLOR_TEXT_2 : UI_COLOR_TEXT_3;
#else
        color_t hCol = ink;
        color_t sCol = ink;
#endif
        point_t p1 = { left, (int16_t)(top + 13) };
        gfx_print(p1, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, hCol, "%s", head);
        point_t pa = { (int16_t)(right - ageW), (int16_t)(top + 12) };
        gfx_print(pa, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, sCol, "%s", age);

        if (r->call.radioId[0] != '\0')
            snprintf(line, sizeof(line), "%s  DG %02u  ID %s",
                     _ui_ysfDtShort(r->call.dt), (unsigned)r->call.dgId,
                     r->call.radioId);
        else
            snprintf(line, sizeof(line), "%s  DG-ID %02u",
                     _ui_ysfDtShort(r->call.dt), (unsigned)r->call.dgId);
        _ui_mdFit(line, FONT_SIZE_6PT, (uint16_t)(right - left));
        point_t p2 = { left, (int16_t)(top + 26) };
        gfx_print(p2, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, sCol, "%s", line);
        (void)ink;
    }
    if (hasScroll)
        _ui_drawScrollbar(first, rows, ys.nRecent, UI_HINTBAR_Y);
    _ui_drawHintBar("OK Set DG", NULL, "ESC Back");
}

#endif /* CONFIG_YSF */

#ifdef CONFIG_DSTAR

/** Check whether a D-STAR callsign field holds non-space text */
static bool _ui_dstarHasCall(const char *s)
{
    if (s == NULL || s[0] == '\0')
        return false;
    for (size_t i = 0; s[i] != '\0'; i++) {
        if (s[i] != ' ')
            return true;
    }
    return false;
}

/** D-STAR meter: SIG (S-level) and DEC (symbol error quality), traffic light */
static void _ui_drawDstarMeter(const struct dstarStatus *ds)
{
    unsigned slevel = rssiToSlevel(last_state.rssi);
    unsigned quality = 0;

    if (ds->lock && ds->symErr < 40u)
        quality = (ds->symErr <= 12u) ? 255u
                                      : (40u - ds->symErr) * 255u / 28u;
    _ui_mdMeter("SIG", slevel, 11, _ui_mdTraffic(slevel, 7, 4), 0, "DEC",
                quality, 255, _ui_mdTraffic(quality, 170, 90));
}

#ifdef CONFIG_DSTAR_TX
static void _ui_drawDstarTx(bool memory, long long since)
{
    const channel_t *ch = &last_state.channel;
    char freq[16], my[9], ur[9], oneUr[9], rpt1[9], rpt2[9], meta[32], dur[16];

    dstarTx_callsign8(last_state.settings.callsign, "N0CALL  ", my);
    my[8] = '\0';
    for (int i = 7; i >= 0 && my[i] == ' '; i--)
        my[i] = '\0';

    if (dstarStatus_getOneShotUr(oneUr))
        dstarTx_callsign8(oneUr, "CQCQCQ  ", ur);
    else
        dstarTx_callsign8(last_state.settings.dstarTxUr, "CQCQCQ  ", ur);
    ur[8] = '\0';
    for (int i = 7; i >= 0 && ur[i] == ' '; i--)
        ur[i] = '\0';

    dstarTx_resolveRpt(ui_vfoMode() ? last_state.settings.dstarTxRpt1 : "",
                       ui_vfoMode() ? last_state.settings.dstarTxRpt2 : "",
                       last_state.channel.name,
                       rpt1, rpt2);
    rpt1[8] = '\0';
    for (int i = 7; i >= 0 && rpt1[i] == ' '; i--)
        rpt1[i] = '\0';

    rpt2[8] = '\0';
    for (int i = 7; i >= 0 && rpt2[i] == ' '; i--)
        rpt2[i] = '\0';

    if (rpt1[0] != '\0' && rpt2[0] != '\0') {
        snprintf(meta, sizeof(meta), "%s > %s", rpt1, rpt2);
    } else if (rpt1[0] != '\0') {
        snprintf(meta, sizeof(meta), "%s", rpt1);
    } else {
        _ui_mdFreq(freq, sizeof(freq), ch->tx_frequency);
        snprintf(meta, sizeof(meta), "%s", memory ? ch->name : freq);
    }

    _ui_mdDuration(dur, sizeof(dur), getTick() - since);
    _ui_mdCallCard("D-STAR TX", UI_BADGE_TX, dur, UI_COLOR_TX, UI_COLOR_TX, my,
                   UI_COLOR_TX, "-> ", ur[0] ? ur : "CQCQCQ", UI_COLOR_TEXT,
                   meta, UI_COLOR_TEXT_2);

    _ui_mdMeter("PWR", ch->power / 100, UI_POWER_MAX, UI_COLOR_TX, 0, "MIC",
                _ui_micBar(), 255, UI_COLOR_TX);
}
#endif

/**
 * D-STAR DV main screen (160x128 RGB565).
 * Uses static snapshot storage to keep UI thread stack usage tiny.
 */
void _ui_drawDstarMain(ui_state_t *ui_state, bool memory)
{
    static struct dstarStatus ds;
    long long now = getTick();
    char text[40], freq[16];

#ifdef CONFIG_DSTAR_TX
    static bool wasTx;
    static long long txSince;
    bool tx = (rtx_getCurrentStatus().opStatus == TX);
    if (tx && !wasTx)
        txSince = now;
    wasTx = tx;
    if (tx) {
        (void)ui_state;
        _ui_drawDstarTx(memory, txSince);
        return;
    }
#endif

    dstarStatus_get(&ds);

    const struct dstarStatusCall *sc = dstarStatus_shownCall(&ds, now);
    if (sc != NULL) {
        const struct dstarCallInfo *c = &sc->call;
        char myLine[16], urLine[16], meta[40], dur[16] = "";

        if (_ui_dstarHasCall(c->my) && _ui_dstarHasCall(c->my2))
            snprintf(myLine, sizeof(myLine), "%s/%s", c->my, c->my2);
        else if (_ui_dstarHasCall(c->my))
            snprintf(myLine, sizeof(myLine), "%s", c->my);
        else
            snprintf(myLine, sizeof(myLine), "D-STAR");

        if (_ui_dstarHasCall(c->ur))
            snprintf(urLine, sizeof(urLine), "%s", c->ur);
        else
            snprintf(urLine, sizeof(urLine), "CQCQCQ");

        bool hasText = (c->text[0] != '\0');
        bool hasRpt = _ui_dstarHasCall(c->rpt1) || _ui_dstarHasCall(c->rpt2);
        bool showText = hasText && (!hasRpt || (((now / 2000) & 1) == 0));
        if (showText) {
            snprintf(meta, sizeof(meta), "%s", c->text);
        } else if (_ui_dstarHasCall(c->rpt1) && _ui_dstarHasCall(c->rpt2)) {
            snprintf(meta, sizeof(meta), "%s / %s", c->rpt1, c->rpt2);
        } else if (_ui_dstarHasCall(c->rpt1)) {
            snprintf(meta, sizeof(meta), "via %s", c->rpt1);
        } else {
            uint32_t hz = (ds.tunedHz != 0) ? ds.tunedHz
                                            : last_state.channel.rx_frequency;
            _ui_mdFreq(freq, sizeof(freq), hz);
            snprintf(meta, sizeof(meta), "%s", freq);
        }

        const char *stBadge = "ENDED";
        uint8_t stKind = UI_BADGE_NEUTRAL;
        color_t railCol = UI_COLOR_TEXT_3;
        color_t rightCol = UI_COLOR_TEXT_2;
        if (sc->active) {
            stBadge = "RX VOICE";
            stKind = UI_BADGE_RX;
            railCol = UI_COLOR_RX;
            rightCol = UI_COLOR_WARN;
            _ui_mdDuration(dur, sizeof(dur), now - sc->start);
        }

        _ui_mdCallCard(stBadge, stKind, dur, rightCol, railCol, myLine,
                       UI_COLOR_ACCENT, "-> ", urLine, UI_COLOR_TEXT, meta,
                       showText ? UI_COLOR_ACCENT : UI_COLOR_RX);
        _ui_drawDstarMeter(&ds);
        return;
    }

    /* Idle view */
    point_t big, small;
    _ui_mdLines(&big, &small);

    struct mdBadge b[4];
    size_t n = 0;
    snprintf(b[n].text, sizeof(b[n].text), "D-STAR");
    b[n++].kind = UI_BADGE_ACCENT;
    char rpt1[9];
#ifdef CONFIG_DSTAR_TX
    char rpt2[8];
    dstarTx_resolveRpt(ui_vfoMode() ? last_state.settings.dstarTxRpt1 : "",
                       ui_vfoMode() ? last_state.settings.dstarTxRpt2 : "",
                       last_state.channel.name,
                       rpt1, rpt2);
    rpt1[8] = '\0';
#else
    memcpy(rpt1, last_state.settings.dstarTxRpt1, sizeof(rpt1));
    rpt1[8] = '\0';
#endif
    char oneUr[9] = "";
    bool hasCmd = dstarStatus_getOneShotUr(oneUr);
    if (hasCmd) {
        snprintf(b[n].text, sizeof(b[n].text), "CMD");
        b[n++].kind = UI_BADGE_WARN;
    }
    if (ds.nRecent > 0 && n < 3) {
        char age[16];
        const char *lastMy = _ui_dstarHasCall(ds.recent[0].call.my)
                                 ? ds.recent[0].call.my
                                 : "D-STAR";
        snprintf(b[n].text, sizeof(b[n].text), "%s", lastMy);
        b[n++].kind = UI_BADGE_NEUTRAL;
        if (n < 4) {
            _ui_mdAge(age, sizeof(age), now - ds.recent[0].last);
            snprintf(b[n].text, sizeof(b[n].text), "%s ago", age);
            b[n++].kind = UI_BADGE_NEUTRAL;
        }
    } else if (_ui_dstarHasCall(rpt1) && n < 4) {
        snprintf(b[n].text, sizeof(b[n].text), "%s", rpt1);
        b[n++].kind = UI_BADGE_RX;
    } else if (ds.lock && n < 4) {
        snprintf(b[n].text, sizeof(b[n].text), "Locked");
        b[n++].kind = UI_BADGE_RX;
    }
    _ui_mdBadgeRow((int16_t)(UI_CONTENT_Y + 6), b, n);

    uint32_t hz = (ds.tunedHz != 0) ? ds.tunedHz
                                    : last_state.channel.rx_frequency;
    _ui_mdFreq(freq, sizeof(freq), hz);

    if (memory)
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, UI_COLOR_TEXT,
                      last_state.channel.name, UI_COLOR_TEXT);
    else
        _ui_mdBigFreq(big, hz, UI_COLOR_TEXT, UI_COLOR_TEXT_2);

    if (_ui_mdScanText(ui_state, memory, text, sizeof(text))) {
        _ui_mdStatusLine(small, "SCAN", UI_BADGE_WARN, text, UI_COLOR_WARN);
    } else {
        color_t sCol = UI_COLOR_TEXT_2;
#ifdef CONFIG_DSTAR_TX
        if (last_state.channel.rx_only) {
            snprintf(text, sizeof(text), memory ? "Ch%u RX only" : "RX only",
                     last_state.channel_number);
        } else if (!callsign_isSet(last_state.settings.callsign)) {
            snprintf(text, sizeof(text),
                     memory ? "Ch%u Set call" : "Set callsign",
                     last_state.channel_number);
            sCol = UI_COLOR_WARN;
        } else if (hasCmd) {
            const char *disp = oneUr;
            while (*disp == ' ')
                disp++;
            snprintf(text, sizeof(text), "Next TX: %s", disp);
            sCol = UI_COLOR_WARN;
        } else {
            char pwr[10];
            _ui_mdPowerStr(pwr, sizeof(pwr), &last_state.channel);
            const char *ur = last_state.settings.dstarTxUr[0]
                                 ? last_state.settings.dstarTxUr : "CQCQCQ";
            if (memory)
                snprintf(text, sizeof(text), "Ch%u %s %s",
                         last_state.channel_number, ur, pwr);
            else
                snprintf(text, sizeof(text), "%s  %s", ur, pwr);
        }
#else
        if (memory)
            snprintf(text, sizeof(text), "Ch %u  %s", last_state.channel_number,
                     freq);
        else
            snprintf(text, sizeof(text), "RX only");
#endif
        _ui_mdSmallLine(small, sCol, text);
    }

    _ui_drawDstarMeter(&ds);
}

/**
 * Recent D-STAR calls, newest first: Enter sets one-shot reply UR.
 */
void _ui_drawDstarRecent(ui_state_t *ui_state)
{
    static struct dstarStatusCall r;
    uint8_t count = dstarStatus_recentCount();
    long long now = getTick();

    if (count == 0) {
        _ui_drawHeader("D-STAR Calls", 0, 0);
        gfx_print(layout.line3_pos, layout.line3_font, TEXT_ALIGN_CENTER,
                  UI_COLOR_TEXT_3, "None yet");
        _ui_drawHintBar(NULL, NULL, "ESC Back");
        return;
    }

    if (ui_state->menu_selected >= count)
        ui_state->menu_selected = (uint8_t)(count - 1u);

    _ui_drawHeader("D-STAR Calls", ui_state->menu_selected, count);

    const uint16_t rowH = 32;
    uint16_t rows = (uint16_t)((UI_HINTBAR_Y - UI_LIST_Y) / rowH);
    if (rows == 0)
        rows = 1;
    bool hasScroll = (count > rows);
    uint16_t first = _ui_listFirst(ui_state->menu_selected, rows, count);
    int16_t left = (int16_t)(UI_MARGIN + 2);
    int16_t right = (int16_t)(UI_SCREEN_W - UI_MARGIN
                              - (hasScroll ? UI_SCROLLBAR_W : 0));

    for (uint8_t i = (uint8_t)first; i < count && i < first + rows; i++) {
        if (!dstarStatus_recent(i, &r))
            break;
        int16_t top = (int16_t)(UI_LIST_Y + (i - first) * rowH);
        bool sel = (i == ui_state->menu_selected);
        char age[16], head[20], line[40];

        color_t ink = _ui_drawListRowH(top, rowH, sel, false, hasScroll);

        if (_ui_dstarHasCall(r.call.my) && _ui_dstarHasCall(r.call.my2))
            snprintf(head, sizeof(head), "%s/%s", r.call.my, r.call.my2);
        else if (_ui_dstarHasCall(r.call.my))
            snprintf(head, sizeof(head), "%s", r.call.my);
        else
            snprintf(head, sizeof(head), "D-STAR");

        _ui_mdAge(age, sizeof(age), now - r.last);
        uint16_t ageW = _ui_mdTextWidth(FONT_SIZE_6PT, age);
        uint16_t avail = (right > left + ageW + UI_GAP)
                             ? (uint16_t)(right - left - ageW - UI_GAP)
                             : 0;
        _ui_mdFit(head, FONT_SIZE_8PT, avail);

#ifdef CONFIG_PIX_FMT_RGB565
        color_t hCol = sel ? UI_COLOR_TEXT : UI_COLOR_ACCENT;
        color_t sCol = sel ? UI_COLOR_TEXT_2 : UI_COLOR_TEXT_3;
#else
        color_t hCol = ink;
        color_t sCol = ink;
#endif
        point_t p1 = { left, (int16_t)(top + 13) };
        gfx_print(p1, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, hCol, "%s", head);
        point_t pa = { (int16_t)(right - ageW), (int16_t)(top + 12) };
        gfx_print(pa, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, sCol, "%s", age);

        if (r.call.text[0] != '\0')
            snprintf(line, sizeof(line), "%s", r.call.text);
        else if (_ui_dstarHasCall(r.call.ur))
            snprintf(line, sizeof(line), "-> %s", r.call.ur);
        else
            snprintf(line, sizeof(line), "-> CQCQCQ");
        _ui_mdFit(line, FONT_SIZE_6PT, (uint16_t)(right - left));
        point_t p2 = { left, (int16_t)(top + 26) };
        gfx_print(p2, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, sCol, "%s", line);
        (void)ink;
    }
    if (hasScroll)
        _ui_drawScrollbar(first, rows, count, UI_HINTBAR_Y);
    _ui_drawHintBar("OK Reply", NULL, "ESC Back");
}

#endif /* CONFIG_DSTAR */

#endif /* CONFIG_UI_FM_SCREEN || CONFIG_DMR_RX || CONFIG_P25 || CONFIG_YSF || CONFIG_DSTAR || CONFIG_SCAN */

#ifdef UI_CALL_HISTORY
/** @return the number of calls saved of a mode (Menu > Saved calls) */
int _ui_historyCount(uint8_t mode)
{
    struct callStoreInfo ci;
    int n = 0;
    for (uint16_t i = 0; callStore_info(i, &ci); i++)
        if (callStore_mode(&ci) == mode)
            n++;
    return n;
}
#endif /* UI_CALL_HISTORY */

#ifdef CONFIG_PAGER
/* Menu > Pager (enum pagerMenuItems) */
static const char *pagerItems[PAGER_M_NUM] = { "Start", "Protocol", "Speed",
                                               "Freq" };
static const char *pagerProtos[PAGER_PROTO_NUM] = { "POCSAG", "FLEX" };
static const ui_state_t *pagerUi; /* Set by _ui_drawPagerMenu() */

static int _ui_pagerItem(char *buf, uint8_t len, uint8_t index)
{
    if (index >= PAGER_M_NUM)
        return -1;
    snprintf(buf, len, "%s", pagerItems[index]);
    return 0;
}

static int _ui_pagerValue(char *buf, uint8_t len, uint8_t index)
{
    uint8_t proto = pager_protocol();
    uint16_t baud = pager_speed(proto);

    switch (index) {
        case PAGER_M_START:
            snprintf(buf, len, "RX");
            return 0;
        case PAGER_M_PROTO:
            snprintf(buf, len, "%s", pagerProtos[proto]);
            return 0;
        case PAGER_M_SPEED:
            if (baud == 0)
                snprintf(buf, len, "Auto");
            else
                snprintf(buf, len, "%u", (unsigned)baud);
            return 0;
        case PAGER_M_FREQ:
            if (pagerUi->edit_mode && pagerUi->menu_selected == PAGER_M_FREQ)
                _ui_freqTyped(buf, pagerUi);
            else
                _ui_mdFreq(buf, len, pager_frequency());
            return 0;
    }
    return -1;
}

void _ui_drawPagerMenu(ui_state_t *ui_state)
{
    pagerUi = ui_state;
    _ui_drawHeader("Pager", ui_state->menu_selected, PAGER_M_NUM);
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected, _ui_pagerItem,
                          _ui_pagerValue);
}

/* Lines a log entry takes: its meta line, then its text wrapped */
static int16_t _ui_pagerLines(const pager_entry_t *e, uint16_t x,
                              uint16_t maxX, int16_t lineH)
{
    if (e->msg.text[0] == '\0')
        return 1;
    return (int16_t)(1 + gfx_measureText(FONT_SIZE_5PT, e->msg.text, x,
                                         maxX, SIZE_MAX)
                             / lineH);
}

/*
 * Pager live log: clean top bar with protocol badge, baud/freq & rx count,
 * live AF/PK card when empty, or scrollable wrapped messages with scrollbar.
 */
void _ui_drawPagerLog(ui_state_t *ui_state)
{
    /* By enum pagerType: tone, numeric, alphanumeric, binary */
    static const char types[] = "TNAB";
    const fontSize_t font = FONT_SIZE_5PT;
    const uint16_t x = UI_MARGIN - 2;
    const uint16_t maxX = (uint16_t)(UI_SCREEN_W - UI_SCROLLBAR_W - 2);
    const int16_t lineH = (int16_t)gfx_measureText(font, "", 0, maxX, SIZE_MAX);
    const int16_t fontH = gfx_getFontHeight(font);
    const int16_t top = (int16_t)(UI_CONTENT_Y + 2);
    const int16_t rows = (int16_t)((UI_SCREEN_H - top) / lineH);
    uint8_t proto = pager_protocol();
    uint16_t baud = pager_speed(proto);
    uint8_t n = pager_logCount();
    uint8_t peak, rms;
    char freq[16], spd[8], age[8], cnt[12];
    static pager_entry_t e;

    pager_getAfLevel(&peak, &rms);
    _ui_mdFreq(freq, sizeof(freq), pager_frequency());
    if (baud == 0)
        snprintf(spd, sizeof(spd), "Auto");
    else
        snprintf(spd, sizeof(spd), "%u", (unsigned)baud);

    gfx_clearScreen();
    _ui_drawTopBar();
    point_t pb = { 4, 2 };
    uint16_t pw = _ui_drawBadge(pb, pagerProtos[proto], UI_BADGE_ACCENT);
    point_t fp = { (int16_t)(4 + pw + 3), UI_TOPBAR_BASE_S };
    gfx_print(fp, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_2, "%s %s",
              spd, freq);
    snprintf(cnt, sizeof(cnt), "n%lu", (unsigned long)pager_rxTotal());
    uint16_t cw = _ui_mdTextWidth(FONT_SIZE_5PT, cnt);
    point_t cp = { (int16_t)(UI_SCREEN_W - 4 - cw), UI_TOPBAR_BASE_S };
    gfx_print(cp, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_3, "%s", cnt);

    if (n == 0) {
        ui_state->pager_scroll = 0;
        point_t cpos = { UI_MARGIN, (int16_t)(UI_CONTENT_Y + 10) };
        uint16_t cardW = (uint16_t)(UI_SCREEN_W - 2 * UI_MARGIN);
        uint16_t cardH = 82;
        _ui_drawCard(cpos, cardW, cardH);

        point_t bp = { (int16_t)((UI_SCREEN_W
                                  - _ui_pillWidth(FONT_SIZE_6PT, "LISTENING"))
                                 / 2),
                       (int16_t)(cpos.y + 10) };
        _ui_drawBadge(bp, "LISTENING", UI_BADGE_ACCENT);

        point_t sub = { 0, (int16_t)(cpos.y + 38) };
        gfx_print(sub, FONT_SIZE_8PT, TEXT_ALIGN_CENTER, UI_COLOR_TEXT_2,
                  "Waiting for pages");

        point_t af = { (int16_t)(cpos.x + 10), (int16_t)(cpos.y + 57) };
        gfx_print(af, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_3, "AF");
        point_t m1 = { (int16_t)(cpos.x + 26), (int16_t)(cpos.y + 52) };
        _ui_drawMeter(m1, (uint16_t)(cardW - 36), 5, rms, 100, UI_COLOR_ACCENT,
                      3);

        point_t pk = { (int16_t)(cpos.x + 10), (int16_t)(cpos.y + 70) };
        gfx_print(pk, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_3, "PK");
        point_t m2 = { (int16_t)(cpos.x + 26), (int16_t)(cpos.y + 65) };
        _ui_drawMeter(m2, (uint16_t)(cardW - 36), 5, peak, 100,
                      _ui_levelColor(peak, 75, 25), 3);
        return;
    }

    int16_t total = 0;
    for (uint8_t i = 0; i < n && pager_logGet(i, &e); i++)
        total += _ui_pagerLines(&e, x, maxX, lineH);
    int16_t maxScroll = (total > rows) ? (int16_t)(total - rows) : 0;
    if (ui_state->pager_scroll > maxScroll)
        ui_state->pager_scroll = (uint16_t)maxScroll;

    int16_t line = -(int16_t)ui_state->pager_scroll;
    for (uint8_t i = 0; i < n && line < rows && pager_logGet(i, &e); i++) {
        int16_t lines = _ui_pagerLines(&e, x, maxX, lineH);
        if (line + lines > 0) {
            point_t pos = { (int16_t)x,
                            (int16_t)(top + fontH + line * lineH) };
            _ui_mdAge(age, sizeof(age), (uint32_t)getTick() - e.tick);
            char meta[40];
            snprintf(meta, sizeof(meta), "%s %lu %c%u %u", age,
                     (unsigned long)e.msg.address,
                     (e.msg.type < 4) ? types[e.msg.type] : '?',
                     (unsigned)e.msg.func, (unsigned)e.msg.baud);
            gfx_printBufferClipped(pos, font, TEXT_ALIGN_LEFT, UI_COLOR_ACCENT,
                                   meta, maxX, top, UI_SCREEN_H - 1);
            pos.y += lineH;
            gfx_printBufferClipped(pos, font, TEXT_ALIGN_LEFT, UI_COLOR_TEXT,
                                   e.msg.text, maxX, top, UI_SCREEN_H - 1);
        }
        line += lines;
    }
    if (maxScroll > 0)
        _ui_drawScrollbar(ui_state->pager_scroll, (uint16_t)rows,
                          (uint16_t)total, UI_SCREEN_H);
}
#endif /* CONFIG_PAGER */
