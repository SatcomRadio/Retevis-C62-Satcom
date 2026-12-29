/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "interfaces/platform.h"
#include "interfaces/cps_io.h"
#include "interfaces/delays.h"
#include <stdio.h>
#include <stdint.h>
#include "ui/ui_default.h"
#include <string.h>
#include "ui/ui_strings.h"
#include "core/airband.h"
#include "core/utils.h"
#include "ui/utils.h"
#include "rtx/rtx.h"
/* Their channel routing getters, in every build */
#include "protocols/DMR/DmrTx.h"
#include "protocols/NXDN/NxdnTx.h"
#include "protocols/P25/P25Tx.h"
#ifdef CONFIG_CHLIST
#include "core/chlist.h"
#endif
#ifdef CONFIG_MEMCH
#include "core/memch.h"
#endif
#ifdef CONFIG_DMR_RX
#include "protocols/DMR/DmrStatus.h"
#endif
#ifdef CONFIG_NXDN_RX
#include "protocols/NXDN/NxdnStatus.h"
#endif
#ifdef CONFIG_P25
#include "protocols/P25/P25Status.h"
#endif
#ifdef CONFIG_YSF
#include "protocols/YSF/YsfStatus.h"
#include "protocols/YSF/YsfTx.h"
#endif

/* Room left on the top bar between its left part (status, lock) and its
 * right part (signal, battery), set by _ui_drawMainTop() */
static uint16_t topFreeLeft, topFreeRight = CONFIG_SCREEN_WIDTH;

#ifdef CONFIG_TETRA
#include "protocols/TETRA/TetraIds.h"
#include "protocols/TETRA/TetraStatus.h"
#include "protocols/TETRA/TetraCallRec.h"
#include "protocols/TETRA/TetraSpeech.h"
#ifdef CONFIG_TETRA_CALLREC
#include "protocols/TETRA/TetraCallStore.h"
#endif

/* An SDS text stays on the main screen this long */
#define TETRA_SDS_SHOW_MS 30000
/* After a move to another cell, its location is highlighted this long */
#define TETRA_CELL_SHOW_MS 5000

/* Colours of the TETRA screens, from the design system (ui_default.h) */
static const color_t tetraGroup = UI_INIT_ACCENT;   /* Talkgroups */
static const color_t tetraPlace = UI_INIT_RX;       /* Cells */
static const color_t tetraStation = UI_INIT_TEXT;   /* Stations */
static const color_t tetraVoice = UI_INIT_RX;       /* Speech heard */
static const color_t tetraTalk = UI_INIT_RX;        /* Talk timer */
static const color_t tetraMuted = UI_INIT_TEXT_2;   /* Secondary */
static const color_t tetraWarn = UI_INIT_WARN;      /* Attention */
static const color_t tetraText = UI_INIT_TEXT;      /* SDS text */

/* The meter: a traffic light */
static const color_t tetraGood = UI_INIT_RX;
static const color_t tetraFair = UI_INIT_WARN;
static const color_t tetraPoor = UI_INIT_TX;

/**
 * Traffic light colour of a reading: green from good, yellow from fair,
 * red below.
 */
static color_t _ui_tetraTraffic(unsigned value, unsigned good, unsigned fair)
{
    if (value >= good)
        return tetraGood;
    if (value >= fair)
        return tetraFair;
    return tetraPoor;
}

/* On the red alarm screen everything is white */
static bool tetraAlarmScreen;

static color_t _ui_tetraColor(color_t c)
{
    return tetraAlarmScreen ? color_white : c;
}

/**
 * Width of a text in pixels. gfx_getTextWidth() stops counting at the
 * screen width, so a text a little too wide would seem to fit: measure it
 * a few letters at a time.
 */
static uint16_t _ui_tetraTextWidth(fontSize_t font, const char *text)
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

/**
 * An SSI as text: its name from the built-in list, else the number after
 * a prefix.
 *
 * @return false if the SSI is not known (0).
 */
static bool _ui_tetraSsiText(char *buf, size_t len, const char *prefix,
                             uint32_t ssi)
{
    if (ssi == 0)
        return false;
    if (!tetraIds_nameOf(ssi, buf, len))
        snprintf(buf, len, "%s%lu", prefix, (unsigned long)ssi);
    return true;
}

/**
 * Draw a radio mast sending a signal, as a symbol of the line font, at the
 * left of a line: a tower, a dot at its top and two arcs on either side.
 */
static void _ui_tetraDrawTower(point_t pos, color_t color)
{
    static const char *const tower[] = {
        ".#.........#.",
        "#..#.....#..#",
        "#.#..###..#.#",
        "#.#..###..#.#",
        "#..#..#..#..#",
        ".#....#....#.",
        ".....#.#.....",
        ".....#.#.....",
        "....#####....",
        "....#...#....",
        "...#.....#...",
        "...#.....#...",
        "..#.......#..",
    };
    const size_t rows = sizeof(tower) / sizeof(tower[0]);

    for (size_t y = 0; y < rows; y++) {
        for (size_t x = 0; tower[y][x] != '\0'; x++) {
            if (tower[y][x] != '#')
                continue;
            point_t px = { (uint16_t)(pos.x + x),
                           (uint16_t)(pos.y - rows + 1 + y) };
            gfx_setPixel(px, color);
        }
    }
}

/**
 * Draw a loudspeaker, as a symbol of the line font, at the left of a line.
 */
static void _ui_tetraDrawSpeaker(point_t pos, fontSize_t font, color_t color)
{
    int16_t cy = pos.y - gfx_getFontHeight(font) / 2;
    int16_t x = pos.x;

    point_t body = { (uint16_t)x, (uint16_t)(cy - 2) };
    gfx_drawRect(body, 3, 5, color, true);
    for (int i = 0; i < 4; i++) {
        point_t a = { (uint16_t)(x + 3 + i), (uint16_t)(cy - 2 - i) };
        point_t b = { (uint16_t)(x + 3 + i), (uint16_t)(cy + 2 + i) };
        gfx_drawLine(a, b, color);
    }
    // Two sound waves
    for (int w = 0; w < 2; w++) {
        int16_t wx = x + 9 + 3 * w;
        int16_t r = 2 + 2 * w;
        point_t a = { (uint16_t)wx, (uint16_t)(cy - r) };
        point_t b = { (uint16_t)wx, (uint16_t)(cy + r) };
        gfx_drawLine(a, b, color);
        point_t ta = { (uint16_t)(wx - 1), (uint16_t)(cy - r - 1) };
        point_t ba = { (uint16_t)(wx - 1), (uint16_t)(cy + r + 1) };
        gfx_setPixel(ta, color);
        gfx_setPixel(ba, color);
    }
}

/**
 * Print two pieces of text centred together on a line, each in its colour.
 */
static void _ui_print2(point_t pos, fontSize_t font, const char *a,
                       color_t ca, const char *b, color_t cb)
{
    uint16_t wa = _ui_tetraTextWidth(font, a);
    uint16_t wb = _ui_tetraTextWidth(font, b);
    int x = ((int)CONFIG_SCREEN_WIDTH - wa - wb) / 2;

    pos.x = (uint16_t)(x < 0 ? 0 : x);
    gfx_print(pos, font, TEXT_ALIGN_LEFT, _ui_tetraColor(ca), "%s", a);
    pos.x += wa;
    gfx_print(pos, font, TEXT_ALIGN_LEFT, _ui_tetraColor(cb), "%s", b);
}

/**
 * Check whether a TETRA call takes over the main screen.
 */
static bool _ui_tetraCallShown(const struct tetraStatus *ts)
{
    return ts->sync && ts->call;
}

/* Line 1 in VFO mode: signal figures instead of the last call heard */
static bool tetraShowSignal;

/**
 * Switch line 1 between the last call heard and the signal figures.
 */
void _ui_tetraToggleLine1(void)
{
    tetraShowSignal = !tetraShowSignal;
}

/**
 * Format a time since, e.g. 45s, 12m, 3h.
 */
static void _ui_tetraAge(char *buf, size_t len, long long ms)
{
    long long s = ms / 1000;

    if (s < 60)
        snprintf(buf, len, "%llds", s);
    else if (s < 3600)
        snprintf(buf, len, "%lldm", s / 60);
    else
        snprintf(buf, len, "%lldh", s / 3600);
}

/**
 * Print "prefix name suffix" into out, shortening the name until the text
 * fits a width in pixels.
 */
static void _ui_tetraFit(char *out, size_t len, fontSize_t font,
                         uint16_t width, const char *prefix, const char *name,
                         const char *suffix)
{
    int n = (int)strlen(name);

    for (;;) {
        snprintf(out, len, "%s%.*s%s", prefix, n, name, suffix);
        if (n == 0 || _ui_tetraTextWidth(font, out) <= width)
            return;
        n--;
        while (n > 0 && name[n - 1] == ' ')
            n--;
    }
}

/**
 * Name of a talkgroup or radio from the built-in list, or its number.
 */
static void _ui_tetraSsiName(char *buf, size_t len, uint32_t ssi, bool group)
{
    if (!tetraIds_nameOf(ssi, buf, len))
        snprintf(buf, len, "%s%lu", group ? "G " : "", (unsigned long)ssi);
}

/**
 * Name of a cell: the name of its location area from the built-in list,
 * else the channel of the list on its main carrier if there is only one
 * (without a trailing carrier number), else the location area.
 */
static void _ui_tetraCellName(uint16_t laNum, uint32_t dlFreq, char *buf,
                              size_t len)
{
    const char *la = tetraIds_laName(laNum);

    if (la != NULL) {
        snprintf(buf, len, "%s", la);
        return;
    }

    channel_t ch;
    unsigned matches = 0;
    for (uint16_t i = 0; cps_readChannel(&ch, i) == 0; i++) {
        if (ch.mode != OPMODE_TETRA || ch.rx_frequency != dlFreq)
            continue;
        if (matches++ == 0)
            snprintf(buf, len, "%s", ch.name);
    }

    if (matches == 1) {
        size_t n = strlen(buf);
        if (n > 2 && buf[n - 2] == ' ' && buf[n - 1] >= '0' && buf[n - 1] <= '9')
            buf[n - 2] = '\0';
        return;
    }

    snprintf(buf, len, "LA %u", laNum);
}

/**
 * @return true if an identity was called as a group, in the current call
 * or a recent one.
 */
static bool _ui_tetraIsGroup(uint32_t ssi)
{
    struct tetraStatus ts;
    tetra_getStatus(&ts);

    if (ts.call && ts.callDst == ssi)
        return ts.callGroup;
    for (uint8_t i = 0; i < ts.recent.count; i++) {
        if (ts.recent.entry[i].dst == ssi)
            return ts.recent.entry[i].group;
    }
    return false;
}

/**
 * TETRA direct mode: how the channel is relayed, and the network.
 */
static void _ui_formatDmo(char *buf, size_t len, const struct tetraStatus *ts)
{
    static const char *const relays[] = { "Direct", "Repeater", "Gateway",
                                          "Rep/Gate" };
    if (ts->relay == 0)
        snprintf(buf, len, "DMO %s", relays[0]);
    else
        snprintf(buf, len, "%s %u", relays[ts->relay & 3], ts->relayAddr);
}

/**
 * Where the radio is: the name of the current cell, or the network before
 * the cell is known; in direct mode, how the channel is relayed.
 */
static void _ui_tetraLocation(const struct tetraStatus *ts, char *buf,
                              size_t len)
{
    if (ts->dmo)
        _ui_formatDmo(buf, len, ts);
    else if (ts->sysinfo)
        _ui_tetraCellName(ts->la, ts->dlFreq, buf, len);
    else
        snprintf(buf, len, "%u-%u", ts->mcc, ts->mnc);
}

/**
 * Name of the channel on a frequency: the selected channel, else the first
 * of the list.
 *
 * @return false if there is none.
 */
static bool _ui_tetraChannelName(uint32_t freq, char *buf, size_t len)
{
    channel_t ch;

    // Channels can share a frequency: the selected one first
    if (last_state.channel.rx_frequency == freq
        && last_state.channel.name[0] != '\0') {
        snprintf(buf, len, "%s", last_state.channel.name);
        return true;
    }

    for (uint16_t i = 0; cps_readChannel(&ch, i) == 0; i++) {
        if (ch.rx_frequency == freq) {
            snprintf(buf, len, "%s", ch.name);
            return true;
        }
    }
    return false;
}

/**
 * Draw a right arrow, like a letter of a font of the given height, from
 * the left end of its baseline.
 *
 * @return its width.
 */
static uint16_t _ui_tetraDrawArrow(point_t pos, uint8_t height, color_t color)
{
    uint16_t size = height * 2 / 3;
    uint16_t half = size / 2;
    int16_t mid = pos.y - (height * 2 / 5);

    for (int t = -1; t <= 1; t++) {
        point_t a = { pos.x, (uint16_t)(mid + t) };
        point_t b = { (uint16_t)(pos.x + size), (uint16_t)(mid + t) };
        gfx_drawLine(a, b, color);
        point_t tip = { (uint16_t)(pos.x + size + t), (uint16_t)mid };
        point_t up = { (uint16_t)(pos.x + size - half + t),
                       (uint16_t)(mid - half) };
        point_t down = { (uint16_t)(pos.x + size - half + t),
                         (uint16_t)(mid + half) };
        gfx_drawLine(up, tip, color);
        gfx_drawLine(down, tip, color);
    }
    return size + 2;
}

/**
 * Print a large line of text, centred: a prefix (or a right arrow if it is
 * NULL), then the text, each in its colour, in the largest font up to the
 * given one that fits between the line symbols on either side.
 */
static void _ui_tetraBigLine(point_t pos, fontSize_t largest,
                             const char *prefix, color_t cp,
                             const char *text, color_t ct)
{
    static const fontSize_t fonts[] = { FONT_SIZE_16PT, FONT_SIZE_12PT,
                                        FONT_SIZE_10PT, FONT_SIZE_8PT };
    uint16_t room = CONFIG_SCREEN_WIDTH - 2 * (layout.horizontal_pad
                                               + gfx_getFontHeight(layout.line2_font)
                                               + 2);
    fontSize_t font = FONT_SIZE_8PT;
    uint16_t wp = 0, wt = 0;
    uint8_t height = 0;

    for (size_t i = 0; i < sizeof(fonts) / sizeof(fonts[0]); i++) {
        if (fonts[i] > largest)
            continue;
        font = fonts[i];
        height = gfx_getFontHeight(font);
        wp = (prefix != NULL) ? _ui_tetraTextWidth(font, prefix)
                              : height * 2 / 3 + 2
                                    + _ui_tetraTextWidth(font, " ");
        wt = _ui_tetraTextWidth(font, text);
        if (wp + wt <= room)
            break;
    }

    int x = ((int)CONFIG_SCREEN_WIDTH - wp - wt) / 2;
    pos.x = (uint16_t)(x < 0 ? 0 : x);
    if (prefix != NULL)
        gfx_print(pos, font, TEXT_ALIGN_LEFT, _ui_tetraColor(cp), "%s",
                  prefix);
    else
        _ui_tetraDrawArrow(pos, height, _ui_tetraColor(cp));
    pos.x += wp;
    gfx_print(pos, font, TEXT_ALIGN_LEFT, _ui_tetraColor(ct), "%s", text);
}

/**
 * TETRA main screen when no call is shown: the station large, with the
 * frequency, channel, previous station or channel being tried below it in
 * small grey text.
 *
 * @param memory: memory mode, where the channel number is shown.
 */
static void _ui_drawTetraIdle(const struct tetraStatus *ts, bool memory)
{
    point_t big = layout.line3_pos;
    point_t small = layout.line4_pos;
    char where[CPS_STR_SIZE], text[48], freqStr[16], channel[12] = "";
    uint32_t freq = (ts->tunedHz != 0) ? ts->tunedHz
                                       : last_state.channel.rx_frequency;

#if CONFIG_SCREEN_HEIGHT > 127
    big.y -= 6;
    small.y = 88;
#endif

    snprintf(freqStr, sizeof(freqStr), "%lu.%05lu",
             (unsigned long)(freq / 1000000),
             (unsigned long)(freq % 1000000 / 10));
    if (memory)
        snprintf(channel, sizeof(channel), "Ch %u  ",
                 last_state.channel_number);
    uint16_t width = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;

    if (!ts->sync) {
        // The channel being tried, with clear signal/sync diagnosis
        _ui_tetraBigLine(big, FONT_SIZE_16PT, "T ", tetraMuted,
                         ts->searching ? "scanning" : "searching",
                         ts->searching ? tetraWarn : tetraMuted);
        if (ts->searching) {
            if (_ui_tetraChannelName(freq, where, sizeof(where)))
                _ui_tetraFit(text, sizeof(text), layout.line4_font, width, "",
                             where, "");
            else
                snprintf(text, sizeof(text), "%s%s", channel, freqStr);
        } else if (last_state.rssi <= -115) {
            snprintf(text, sizeof(text), "No signal (%ld dBm)",
                     (long)last_state.rssi);
        } else if (ts->phaseErr > 0 && ts->phaseErr < 100) {
            snprintf(text, sizeof(text), "Syncing (err %u%%)",
                     (unsigned)ts->phaseErr);
        } else {
            snprintf(text, sizeof(text), "Signal %ld dBm, no TETRA",
                     (long)last_state.rssi);
        }
        gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER, tetraMuted,
                  "%s", text);
        return;
    }

    _ui_tetraDrawTower(big, tetraPlace);

    /* Direct mode: no cell; how the channel is relayed, and its address */
    if (ts->dmo) {
        _ui_formatDmo(text, sizeof(text), ts);
        _ui_tetraBigLine(big, FONT_SIZE_16PT, "T ", tetraMuted, text,
                         tetraStation);
        gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER, tetraMuted,
                  "%s%s", channel, freqStr);
        return;
    }

    if (!ts->sysinfo) {
        snprintf(text, sizeof(text), "%u-%u CC %u", ts->mcc, ts->mnc,
                 ts->colourCode);
        _ui_tetraBigLine(big, FONT_SIZE_16PT, "T ", tetraMuted, text,
                         tetraStation);
        gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER, tetraMuted,
                  "%s%s", channel, freqStr);
        return;
    }

    // Just moved to another cell: an arrow to it, highlighted, and where
    // from
    bool moved = (ts->cellChanged != 0)
              && (getTick() - ts->cellChanged < TETRA_CELL_SHOW_MS);

    _ui_tetraLocation(ts, where, sizeof(where));
    if (moved) {
        _ui_tetraBigLine(big, FONT_SIZE_16PT, NULL, tetraVoice, where, tetraVoice);
        char prev[CPS_STR_SIZE];
        _ui_tetraCellName(ts->prevLa, ts->prevDlFreq, prev, sizeof(prev));
        if (ts->prevDlFreq != 0)
            _ui_tetraFit(text, sizeof(text), layout.line4_font, width,
                         "from ", prev, "");
        else
            snprintf(text, sizeof(text), "%s%s", channel, freqStr);
    } else {
        _ui_tetraBigLine(big, FONT_SIZE_16PT, "T ", tetraMuted, where,
                         tetraStation);
        snprintf(text, sizeof(text), "%s%s", channel, freqStr);
    }

    // Looking for a better signal (long 0), still on this cell meanwhile
    if (ts->searching && !moved) {
        gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER, tetraWarn,
                  "scanning");
        return;
    }

    // Encrypted cell: a badge on the right, the line kept clear of it
    uint16_t right = CONFIG_SCREEN_WIDTH - UI_MARGIN;
    if (ts->airEncryption) {
        static uint32_t lastEncFreq;
        static uint16_t lastEncLa;
        if ((ts->dlFreq != lastEncFreq) || (ts->la != lastEncLa)) {
            lastEncFreq = ts->dlFreq;
            lastEncLa = ts->la;
            ui_toast("Cell encrypted (no audio)", 3000, UI_TOAST_WARN);
        }
        right = _ui_drawBadgeRight(CONFIG_SCREEN_WIDTH - UI_MARGIN,
                                   (int16_t)(small.y - UI_PILL_H + 2), "ENC",
                                   UI_BADGE_WARN) - UI_GAP;
    }

    uint16_t tw = _ui_tetraTextWidth(layout.line4_font, text);
    int x = ((int)CONFIG_SCREEN_WIDTH - (int)tw) / 2;
    if (x + (int)tw > (int)right)
        x = (int)right - (int)tw;
    if (x < UI_MARGIN)
        x = UI_MARGIN;
    small.x = (int16_t)x;
    gfx_print(small, layout.line4_font, TEXT_ALIGN_LEFT, tetraMuted, "%s",
              text);
}

/**
 * TETRA cell or call information: from line 1 to line 4 during a call,
 * else the station large and the frequency below it.
 *
 * @param memory: memory mode, where the channel number is shown.
 */
static void _ui_drawTetraInfo(bool memory)
{
    struct tetraStatus ts;
    tetra_getStatus(&ts);

    if (_ui_tetraCallShown(&ts)) {
        /*
         * Four lines of call information: the called group large, then
         * who talks, where and for how long, kept clear of the meter
         */
        point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
        point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
        l1.y = 35;
        l2.y = 53;
        l3.y = 70;
        l4.y = 88;
#endif
        char text[32];

        // Called group or individual
        point_t sym = l1;
        sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
                  - gfx_getFontHeight(layout.line1_font)) / 2;
        gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT,
                       _ui_tetraColor(tetraGroup), SYMBOL_CALL_RECEIVED);
        if (!_ui_tetraSsiText(text, sizeof(text), ts.callGroup ? "G " : "",
                              ts.callDst))
            snprintf(text, sizeof(text), "%s-", ts.callGroup ? "G " : "");
        _ui_tetraBigLine(l1, FONT_SIZE_12PT, "", tetraGroup, text,
                         tetraGroup);

        // Talking party
        gfx_drawSymbol(l2, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                       _ui_tetraColor(tetraMuted), SYMBOL_CALL_MADE);
        if (_ui_tetraSsiText(text, sizeof(text), "", ts.talker))
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER,
                      _ui_tetraColor(tetraStation), "%s", text);
        else
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER,
                      _ui_tetraColor(tetraMuted), "unknown");

        // Cell, and the traffic carrier the call was followed to, small
        char where[CPS_STR_SIZE];
        _ui_tetraLocation(&ts, where, sizeof(where));
        _ui_tetraDrawTower(l3, _ui_tetraColor(tetraPlace));
        if (ts.followHz != 0) {
            char carrier[16];
            snprintf(carrier, sizeof(carrier), " %lu.%04lu",
                     (unsigned long)(ts.followHz / 1000000),
                     (unsigned long)(ts.followHz % 1000000 / 100));
            // Centred if it can be, else from the right of the symbol
            uint16_t left = layout.horizontal_pad
                          + gfx_getFontHeight(layout.line3_font) + 4;
            uint16_t wc = _ui_tetraTextWidth(FONT_SIZE_6PT, carrier);
            _ui_tetraFit(text, sizeof(text), layout.line3_font,
                         CONFIG_SCREEN_WIDTH - left - layout.horizontal_pad
                             - wc,
                         "", where, "");
            uint16_t wt = _ui_tetraTextWidth(layout.line3_font, text);
            int x = ((int)CONFIG_SCREEN_WIDTH - wt - wc) / 2;
            point_t pos = { (uint16_t)(x < left ? left : x), l3.y };
            gfx_print(pos, layout.line3_font, TEXT_ALIGN_LEFT,
                      _ui_tetraColor(tetraStation), "%s", text);
            pos.x += wt;
            gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                      _ui_tetraColor(tetraMuted), "%s", carrier);
        } else {
            gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER,
                      _ui_tetraColor(tetraStation), "%s", where);
        }

        // Call state
        if (ts.callEncrypted) {
            gfx_drawSymbol(l4, layout.line4_symbol_size, TEXT_ALIGN_LEFT,
                           _ui_tetraColor(tetraWarn), SYMBOL_LOCK);
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER,
                      _ui_tetraColor(tetraWarn), "Encrypted");
        } else if (ts.voice) {
            // Length of the current transmission
            long long talk = (getTick() - ts.txStart) / 1000;
            _ui_tetraDrawSpeaker(l4, layout.line4_font,
                                 _ui_tetraColor(tetraTalk));
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER,
                      _ui_tetraColor(tetraTalk), "%lld:%02lld",
                      talk / 60, talk % 60);
        } else {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER,
                      _ui_tetraColor(tetraMuted), "Idle");
        }
        return;
    }

    _ui_drawTetraIdle(&ts, memory);
}

/**
 * TETRA line 1, when no call is shown: the last SDS, its sender named and
 * its text scrolling, else the last call heard or the demodulator figures.
 */
static void _ui_drawTetraLine1(ui_state_t *ui_state)
{
    struct tetraStatus ts;
    tetra_getStatus(&ts);

    if (_ui_tetraCallShown(&ts))
        return;

    long long now = getTick();
    if (ts.sdsSrc != 0 && now - ts.sdsTime < TETRA_SDS_SHOW_MS) {
        // Sender named as in the calls, held on the left, in white
        char sender[24], label[32];
        uint16_t width = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
        _ui_tetraSsiName(sender, sizeof(sender), ts.sdsSrc, false);
        _ui_tetraFit(label, sizeof(label), layout.line1_font, width / 2, "",
                     sender, ":");
        uint16_t wl = _ui_tetraTextWidth(layout.line1_font, label)
                    + _ui_tetraTextWidth(layout.line1_font, " ");
        point_t pos = layout.line1_pos;
        gfx_print(pos, layout.line1_font, TEXT_ALIGN_LEFT, tetraStation, "%s",
                  label);

        // The text scrolls in yellow in the rest of the line: as many
        // letters as fit, about, then trimmed to fit
        char text[72], msg[32];
        uint16_t room = width - wl;
        size_t window = room / _ui_tetraTextWidth(layout.line1_font, "0");
        if (window > sizeof(msg) - 1)
            window = sizeof(msg) - 1;
        if (window < 1)
            window = 1;
        snprintf(text, sizeof(text), "%s   ", ts.sds);
        scrollTextPeek(text, msg, window + 1,
                       ui_state->m17_meta_text_scroll_position);
        if (now - ui_state->m17_meta_text_last_scroll_tick >= 100) {
            scrollTextAdvance(text, window + 1,
                              &ui_state->m17_meta_text_scroll_position);
            ui_state->m17_meta_text_last_scroll_tick = now;
        }
        size_t n = strlen(msg);
        while (n > 0 && _ui_tetraTextWidth(layout.line1_font, msg) > room)
            msg[--n] = '\0';
        pos.x += wl;
        gfx_print(pos, layout.line1_font, TEXT_ALIGN_LEFT, tetraText, "%s",
                  msg);
        return;
    }

    ui_state->m17_meta_text_scroll_position = 0;

    // The last call heard (Settings > TETRA > Last call), unless switched
    // to the signal figures
    if (!tetraShowSignal && last_state.settings.tetraLastCallOff)
        return;
    if (!tetraShowSignal && ts.recent.count > 0) {
        const struct tetraCallEntry *e = &ts.recent.entry[0];
        uint32_t ssi = (e->dst != 0) ? e->dst : e->src;
        char name[24], age[16], suffix[24];
        _ui_tetraSsiName(name, sizeof(name), ssi, (e->dst != 0) && e->group);
        _ui_tetraAge(age, sizeof(age), now - e->time);
        snprintf(suffix, sizeof(suffix), " %s ago", age);

        uint16_t width = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
        uint16_t ws = _ui_tetraTextWidth(layout.line1_font, suffix);
        uint16_t wn = _ui_tetraTextWidth(layout.line1_font, name);
        if (wn + ws <= width) {
            // The name in the talkgroup colour, the age in grey, centred
            _ui_print2(layout.line1_pos, layout.line1_font, name, tetraGroup,
                       suffix, tetraMuted);
            return;
        }

        // Too long: the age held on the right, the name scrolling in the
        // rest of the line, from the start again for another call
        static uint32_t scrollSsi;
        static size_t scrollPos;
        static long long scrollTick;
        if (ssi != scrollSsi) {
            scrollSsi = ssi;
            scrollPos = 0;
            scrollTick = now;
        }
        uint16_t room = width - ws;
        // As many letters as fit, by the name's own average letter width
        size_t window = (size_t)room * strlen(name) / wn;
        char shown[24];
        if (window > sizeof(shown) - 1)
            window = sizeof(shown) - 1;
        if (window < 1)
            window = 1;
        scrollTextPeek(name, shown, window + 1, scrollPos);
        if (now - scrollTick >= 250) {
            scrollTextAdvance(name, window + 1, &scrollPos);
            scrollTick = now;
        }
        size_t n = strlen(shown);
        while (n > 0 && _ui_tetraTextWidth(layout.line1_font, shown) > room)
            shown[--n] = '\0';

        point_t pos = layout.line1_pos;
        pos.x = layout.horizontal_pad;
        gfx_print(pos, layout.line1_font, TEXT_ALIGN_LEFT,
                  _ui_tetraColor(tetraGroup), "%s", shown);
        pos.x = layout.horizontal_pad + width - ws;
        gfx_print(pos, layout.line1_font, TEXT_ALIGN_LEFT,
                  _ui_tetraColor(tetraMuted), "%s", suffix);
        return;
    }

    /*
     * Phase error, carrier offset, lost sample blocks, resyncs: shortened
     * until it fits, as the counters grow (gfx_print() does not clip)
     */
    char demod[4][40];
    snprintf(demod[0], sizeof(demod[0]), "e%u%% %+dHz o%u r%u", ts.phaseErr,
             ts.carrierHz, ts.overruns, ts.resyncs);
    snprintf(demod[1], sizeof(demod[1]), "e%u%% %+d o%u r%u", ts.phaseErr,
             ts.carrierHz, ts.overruns, ts.resyncs);
    snprintf(demod[2], sizeof(demod[2]), "e%u%% %+dHz", ts.phaseErr,
             ts.carrierHz);
    snprintf(demod[3], sizeof(demod[3]), "e%u%%", ts.phaseErr);
    size_t i = 0;
    while (i < 3
           && gfx_getTextWidth(layout.line1_font, demod[i])
                  > CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad)
        i++;
    gfx_print(layout.line1_pos, layout.line1_font, TEXT_ALIGN_CENTER,
              tetraMuted, "%s", demod[i]);
}

/**
 * TETRA main screen, in VFO or memory mode: the call, else line 1 and the
 * station.
 */
static void _ui_drawTetraMain(ui_state_t *ui_state, bool memory)
{
    _ui_drawTetraInfo(memory);
    _ui_drawTetraLine1(ui_state);
}

#ifdef CONFIG_TETRA_CALLREC
/** A day of the year as "Nov 19" */
static void _ui_tetraDate(char *buf, size_t len, uint16_t year, uint16_t day)
{
    static const char *names[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                     "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    static const uint8_t days[12] = { 31, 28, 31, 30, 31, 30,
                                      31, 31, 30, 31, 30, 31 };
    bool leap = (year % 4 == 0) && (year % 100 != 0 || year % 400 == 0);
    unsigned m = 0;

    while (m < 11) {
        unsigned d = days[m] + (m == 1 && leap);
        if (day < d)
            break;
        day -= d;
        m++;
    }
    snprintf(buf, len, "%s %u", names[m], day + 1);
}

/**
 * How long ago a saved call was heard, if it was today: from when it was
 * recorded if that was since power on, else from the network's clock.
 *
 * @return false if not known, or a day or more ago.
 */
static bool _ui_tetraSavedAge(char *buf, size_t len,
                              const struct callStoreInfo *ci)
{
    long long tick;
    long long s = -1;

    if (tetraCallRec_heardAt(ci->seq, &tick)) {
        s = (getTick() - tick) / 1000;
    } else if (ci->year != 0) {
        uint16_t year, day;
        uint32_t sec;
        bool local;
        if (tetraStatus_timeNow(&year, &day, &sec, &local)) {
            long long days = (long long)day - ci->dayOfYear;
            if (year == ci->year + 1)
                days += (ci->year % 4 == 0) ? 366 : 365;
            else if (year != ci->year)
                return false;
            s = days * 86400 + (long long)sec - ci->secOfDay;
        }
    }
    if (s < 0 || s >= 86400)
        return false;

    if (s < 60)
        snprintf(buf, len, "just now");
    else if (s < 3600)
        snprintf(buf, len, "%lld min ago", s / 60);
    else
        snprintf(buf, len, "%lld h ago", s / 3600);
    return true;
}

#endif

/** Format HH:MM from network clock for a past event ageMs ago */
static bool _ui_tetraClockHm(char *buf, size_t len, long long ageMs)
{
    uint16_t yr, dy;
    uint32_t sec;
    bool loc;
    if ((ageMs < 0) || (ageMs >= 86400000LL)
        || !tetraStatus_timeNow(&yr, &dy, &sec, &loc))
        return false;
    int32_t s = ((int32_t)sec - (int32_t)(ageMs / 1000LL)) % 86400;
    if (s < 0)
        s += 86400;
    snprintf(buf, len, "%02lu:%02lu", (unsigned long)(s / 3600),
             (unsigned long)((s / 60) % 60));
    return true;
}

/**
 * Recent calls, newest first.
 */
/* One list of the calls heard and saved, rebuilt when drawn */
#ifdef CONFIG_UI_CALLS_SECTION
static struct uiCall callList[UI_CALLS_MAX]
    __attribute__((section(CONFIG_UI_CALLS_SECTION)));
#else
static struct uiCall callList[UI_CALLS_MAX];
#endif

/* The mode whose calls are listed */
static uint8_t callsMode = OPMODE_TETRA;
#ifdef UI_CALL_HISTORY
/* In ui.c: the mode * (-1) or # (+1) goes to */
extern uint8_t _ui_historyNeighbour(uint8_t mode, int dir);
#endif

void _ui_callListMode(uint8_t mode)
{
    callsMode = mode;
}

uint8_t _ui_callListModeGet(void)
{
    return callsMode;
}

/** Calls of a mode other than TETRA: RAM recent (DMR/NXDN) + saved calls */
static uint16_t _ui_callListOther(struct uiCall *out, uint16_t max)
{
    uint16_t n = 0;

#ifdef CONFIG_DMR_RX
    if (callsMode == OPMODE_DMR) {
        struct dmrStatus ds;
        dmr_getStatus(&ds);
        for (uint8_t i = 0; i < ds.nRecent && n < max; i++) {
            const struct dmrStatusCall *rc = &ds.recent[i];
            struct uiCall *c = &out[n++];
            memset(c, 0, sizeof(*c));
            c->mode = OPMODE_DMR;
            c->dst = rc->call.ids ? rc->call.dst : 0;
            c->src = rc->call.ids ? rc->call.src : 0;
            c->group = rc->call.group;
            c->encrypted = rc->call.encrypted && !rc->decrypted;
            c->voice = true;
            c->recent = (int8_t)i;
            c->tick = rc->last;
            c->first = rc->start;
        }
    }
#endif
#ifdef CONFIG_NXDN_RX
    if (callsMode == OPMODE_NXDN) {
        struct nxdnStatus ns;
        nxdn_getStatus(&ns);
        for (uint8_t i = 0; i < ns.nRecent && n < max; i++) {
            const struct nxdnStatusCall *rc = &ns.recent[i];
            struct uiCall *c = &out[n++];
            memset(c, 0, sizeof(*c));
            c->mode = OPMODE_NXDN;
            c->dst = rc->call.ids ? rc->call.dst : 0;
            c->src = rc->call.ids ? rc->call.src : 0;
            c->group = rc->call.group;
            c->encrypted = (rc->call.cipher != 0);
            c->voice = true;
            c->recent = (int8_t)i;
            c->tick = rc->last;
            c->first = rc->start;
        }
    }
#endif

#ifdef CONFIG_TETRA_CALLREC
    uint16_t recent = n;
    uint16_t count = callStore_count();
    for (uint16_t k = 0; k < count && n < max; k++) {
        struct callStoreInfo ci;
        if (!callStore_info(k, &ci))
            break;
        if (callStore_mode(&ci) != callsMode)
            continue;
        long long tick = 0;
        bool heard = tetraCallRec_heardAt(ci.seq, &tick);
        struct uiCall *c = NULL;
        for (uint16_t r = 0; heard && r < recent && c == NULL; r++) {
            struct uiCall *m = &out[r];
            if (!m->saved && m->dst == ci.dst && tick >= m->first - 5000
                && tick <= m->tick + 5000)
                c = m;
        }
        if (c == NULL) {
            c = &out[n++];
            memset(c, 0, sizeof(*c));
            c->mode = callsMode;
            c->dst = ci.dst;
            c->src = ci.talkers[0];
            if (callsMode == OPMODE_M17) {
                c->dstHi = ci.la;
                c->srcHi = (uint16_t)ci.talkers[1];
            }
            c->group = (ci.flags & CALLSTORE_GROUP) != 0;
            c->voice = true;
            c->recent = -1;
            c->tick = heard ? tick : 0;
        }
        if (c->src == 0)
            c->src = ci.talkers[0];
        c->saved = true;
        c->seq = ci.seq;
        c->frames = ci.frames;
        c->year = ci.year;
        c->day = ci.dayOfYear;
        c->sec = ci.secOfDay;
    }
#endif

    for (uint16_t i = 1; i < n; i++) {
        struct uiCall t = out[i];
        uint16_t j = i;
        while (j > 0 && out[j - 1].tick < t.tick) {
            out[j] = out[j - 1];
            j--;
        }
        out[j] = t;
    }
    return n;
}

/** An M17 callsign from its base 40 code; "ALL" for none */
static void _ui_m17Callsign(char *buf, size_t len, uint64_t code)
{
    static const char alphabet[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-/.";
    size_t i = 0;
    if (code == 0 || code >= 0xEE6B28000000ull) {
        snprintf(buf, len, "ALL");
        return;
    }
    while (code > 0 && i + 1 < len) {
        buf[i++] = alphabet[code % 40];
        code /= 40;
    }
    buf[i] = '\0';
}

/**
 * A party of a call as shown, by its mode: the called one (dst) or the one
 * who talked. TETRA and DMR by name from the channel list, M17 by callsign,
 * FM by channel name or frequency.
 */
static void _ui_callParty(char *buf, size_t len, const struct uiCall *c,
                          bool dst)
{
    uint32_t id = dst ? c->dst : c->src;
    switch (c->mode) {
        case OPMODE_FM:
            buf[0] = '\0';
            if (!dst || id == 0)
                return;
#ifdef CONFIG_CHLIST
            for (size_t i = 0; i < chlist_channelCount(); i++) {
                struct chlistChannel ch;
                if (chlist_channel(i, &ch) && ch.mode == OPMODE_FM
                    && ch.rxHz == id) {
                    snprintf(buf, len, "%s", ch.name);
                    return;
                }
            }
#endif
            snprintf(buf, len, "%lu.%05lu", (unsigned long)(id / 1000000),
                     (unsigned long)(id % 1000000 / 10));
            return;
        case OPMODE_M17:
            _ui_m17Callsign(buf, len,
                            id | ((uint64_t)(dst ? c->dstHi : c->srcHi)
                                  << 32));
            return;
        case OPMODE_DMR:
        case OPMODE_NXDN: {
#ifdef CONFIG_CHLIST
            const char *name = (c->mode == OPMODE_NXDN)
                                   ? chlist_nxdnName((uint16_t)id)
                                   : chlist_dmrName(id);
            if (name != NULL) {
                snprintf(buf, len, "%s", name);
                return;
            }
#endif
            snprintf(buf, len, "%s%lu", (dst && c->group) ? "TG " : "",
                     (unsigned long)id);
            return;
        }
        default:
            _ui_tetraSsiName(buf, len, id, dst && c->group);
            return;
    }
}

/** The mode of a calls list, as shown */
static const char *_ui_callModeName(uint8_t mode)
{
    switch (mode) {
        case OPMODE_FM:
            return "FM";
        case OPMODE_DMR:
            return "DMR";
        case OPMODE_M17:
            return "M17";
        case OPMODE_NXDN:
            return "NXDN";
#ifdef CONFIG_P25
        case OPMODE_P25:
            return "P25";
#endif
#ifdef CONFIG_YSF
        case OPMODE_YSF:
            return "YSF";
#endif
#ifdef CONFIG_DSTAR
        case OPMODE_DSTAR:
            return "D-STAR";
#endif
        default:
            return "TETRA";
    }
}

uint16_t _ui_callList(struct uiCall *out, uint16_t max)
{
    if (callsMode == OPMODE_NONE)
        return 0; /* No mode's calls are saved */
    if (callsMode != OPMODE_TETRA)
        return _ui_callListOther(out, max);
    struct tetraStatus ts;
    uint16_t n = 0;

    tetra_getStatus(&ts);
    for (uint8_t i = 0; i < ts.recent.count && n < max; i++) {
        const struct tetraCallEntry *e = &ts.recent.entry[i];
        struct uiCall *c = &out[n++];
        memset(c, 0, sizeof(*c));
        c->mode = OPMODE_TETRA;
        c->dst = e->dst;
        c->src = e->src;
        c->group = e->group;
        c->encrypted = e->encrypted;
        c->voice = e->voice;
        c->recent = (int8_t)i;
        c->tick = e->time;
        c->first = e->first;
        c->heard = e->heard;
    }

#ifdef CONFIG_TETRA_CALLREC
    uint16_t recent = n;
    uint16_t count = callStore_count();
    for (uint16_t k = 0; k < count && n < max; k++) {
        struct callStoreInfo ci;
        if (!callStore_info(k, &ci))
            break;
        // The other modes' saved calls are in their call history pages
        if (callStore_mode(&ci) != OPMODE_TETRA)
            continue;

        // Heard since power on: the same call as a recent one of that
        // talkgroup then, if there is one
        long long tick = 0;
        bool heard = tetraCallRec_heardAt(ci.seq, &tick);
        struct uiCall *c = NULL;
        for (uint16_t r = 0; heard && r < recent && c == NULL; r++) {
            struct uiCall *m = &out[r];
            if (!m->saved && m->dst == ci.dst && tick >= m->first - 5000
                && tick <= m->tick + 5000)
                c = m;
        }
        if (c == NULL) {
            c = &out[n++];
            memset(c, 0, sizeof(*c));
            c->mode = OPMODE_TETRA;
            c->dst = ci.dst;
            c->group = (ci.flags & CALLSTORE_GROUP) != 0;
            c->voice = true;
            c->recent = -1;
            c->tick = heard ? tick : 0;
        }
        if (c->src == 0)
            c->src = ci.talkers[0];
        c->saved = true;
        c->seq = ci.seq;
        c->frames = ci.frames;
        c->year = ci.year;
        c->day = ci.dayOfYear;
        c->sec = ci.secOfDay;
    }
#endif

    // Newest first; the saved calls of before power on keep their order
    for (uint16_t i = 1; i < n; i++) {
        struct uiCall t = out[i];
        uint16_t j = i;
        while (j > 0 && out[j - 1].tick < t.tick) {
            out[j] = out[j - 1];
            j--;
        }
        out[j] = t;
    }
    return n;
}

bool _ui_callAt(uint16_t n, struct uiCall *out)
{
    uint16_t count = _ui_callList(callList, UI_CALLS_MAX);
    if (n >= count)
        return false;
    *out = callList[n];
    return true;
}

uint16_t _ui_callCount(void)
{
    return _ui_callList(callList, UI_CALLS_MAX);
}

/**
 * When a call was heard: "2m ago" since power on, else the network's date
 * and time it was saved, "Nov 19 14:02".
 */
static void _ui_callWhen(char *buf, size_t len, const struct uiCall *c,
                         long long now)
{
    if (c->tick != 0) {
        char age[16], hm[8];
        if (_ui_tetraClockHm(hm, sizeof(hm), now - c->tick)) {
            _ui_tetraAge(age, sizeof(age), now - c->tick);
            snprintf(buf, len, "%s %s", hm, age);
            return;
        }
        _ui_tetraAge(age, sizeof(age), now - c->tick);
        snprintf(buf, len, "%s ago", age);
        return;
    }
#ifdef CONFIG_TETRA_CALLREC
    // Saved today: how long ago, from the network's clock
    struct callStoreInfo ci;
    memset(&ci, 0, sizeof(ci));
    ci.seq = c->seq;
    ci.year = c->year;
    ci.dayOfYear = c->day;
    ci.secOfDay = c->sec;
    if (c->saved && _ui_tetraSavedAge(buf, len, &ci))
        return;
    if (c->year != 0) {
        char date[10];
        _ui_tetraDate(date, sizeof(date), c->year, c->day);
        snprintf(buf, len, "%s %02lu:%02lu", date,
                 (unsigned long)(c->sec / 3600),
                 (unsigned long)(c->sec / 60 % 60));
        return;
    }
#endif
    snprintf(buf, len, "earlier");
}

/**
 * The calls, laid out as the saved calls: on each the name and, for a
 * recorded one, its length; below it when and who talked. Short 0 in T
 * mode, or Menu > Saved calls.
 */
void _ui_drawTetraRecent(ui_state_t *ui_state)
{
#if CONFIG_SCREEN_HEIGHT > 127
    const uint16_t rowH = 24;
    const uint16_t line1Off = 11;
    const uint16_t line2Off = 21;
    const fontSize_t subFont = FONT_SIZE_6PT;
#else
    const uint16_t rowH = (uint16_t)(layout.menu_h + 7);
    const uint16_t line1Off = 8;
    const uint16_t line2Off = 15;
    const fontSize_t subFont = FONT_SIZE_5PT;
#endif
    uint16_t count = _ui_callList(callList, UI_CALLS_MAX);
    uint32_t playSeq = 0;
    uint16_t played = 0, length = 0;
    bool playing = false;
#ifdef CONFIG_TETRA_CALLREC
    playing = tetraCallRec_playing(&playSeq, &played, &length);
#endif

    if (callsMode == OPMODE_NONE) {
        _ui_drawHeader("Calls", 0, 0);
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  UI_COLOR_TEXT, "No mode is saving");
        gfx_print(layout.line3_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  UI_COLOR_TEXT, "any calls");
        point_t hint = layout.line4_pos;
        gfx_print(hint, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_TEXT_3,
                  "Turn on Save calls in");
        hint.y += 12;
        gfx_print(hint, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_TEXT_3,
                  "a mode's settings");
        return;
    }

    if (count > 0 && ui_state->menu_selected >= count)
        ui_state->menu_selected = (uint8_t)(count - 1);
    uint16_t sel = ui_state->menu_selected;

    if (playing) {
        char ptitle[24];
        snprintf(ptitle, sizeof(ptitle), "Playing %u:%02u/%u:%02u",
                 played / 60, played % 60, length / 60, length % 60);
        gfx_clearScreen();
        _ui_drawTopBar();
        point_t tp = { UI_MARGIN, UI_TOPBAR_BASE };
        gfx_print(tp, layout.top_font, TEXT_ALIGN_LEFT, UI_COLOR_RX, "%s",
                  ptitle);
        if (count > 1) {
            char cnt[12];
            snprintf(cnt, sizeof(cnt), "%u/%u", (unsigned)(sel + 1),
                     (unsigned)count);
            point_t cp = { UI_MARGIN, UI_TOPBAR_BASE_S };
            gfx_print(cp, FONT_SIZE_6PT, TEXT_ALIGN_RIGHT, UI_COLOR_TEXT_3,
                      "%s", cnt);
        }
    } else {
        char title[20];
        snprintf(title, sizeof(title), "%s calls", _ui_callModeName(callsMode));
        _ui_drawHeader(title, sel, count);
    }

    bool hasHint = false;
    char hintLeft[12] = "";
    char hintRight[12] = "";
#ifdef UI_CALL_HISTORY
    if (_ui_historyNeighbour(callsMode, 1) != callsMode) {
        hasHint = true;
        snprintf(hintLeft, sizeof(hintLeft), "*%s",
                 _ui_callModeName(_ui_historyNeighbour(callsMode, -1)));
        snprintf(hintRight, sizeof(hintRight), "%s#",
                 _ui_callModeName(_ui_historyNeighbour(callsMode, 1)));
    }
#endif

    if (count == 0) {
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  UI_COLOR_TEXT_2, "None yet");
#ifdef CONFIG_TETRA_CALLREC
        if (callsMode == OPMODE_TETRA && !last_state.settings.tetraSaveCalls) {
            gfx_print(layout.line3_pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                      UI_COLOR_TEXT_3, "To keep calls, turn on");
            gfx_print(layout.line4_pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                      UI_COLOR_TEXT_3, "Settings > TETRA > Save");
        }
#endif
        if (hasHint)
            _ui_drawHintBar(hintLeft, NULL, hintRight);
        return;
    }

    int16_t bottom = hasHint ? UI_HINTBAR_Y : UI_SCREEN_H;
    uint16_t rows = (uint16_t)((bottom - UI_LIST_Y) / rowH);
    if (rows == 0)
        rows = 1;
    bool hasScroll = count > rows;
    uint16_t first = _ui_listFirst(sel, rows, count);
    int16_t top = UI_LIST_Y;
    uint16_t rightPad = (uint16_t)(UI_MARGIN + (hasScroll ? UI_SCROLLBAR_W : 0));
    long long now = getTick();

    for (uint16_t n = first; n < count && n < first + rows; n++) {
        const struct uiCall *c = &callList[n];
        bool selected = (n == sel);
        bool on = playing && c->saved && c->seq == playSeq;
        bool isAlarm = c->mode == OPMODE_TETRA
                    && (tetraIds_isAlarm(c->dst) || tetraIds_isAlarm(c->src));
        color_t rowInk = _ui_drawListRowH(top, rowH, selected, false,
                                          hasScroll);
#ifdef CONFIG_PIX_FMT_RGB565
        color_t ink = on      ? UI_COLOR_RX
                    : isAlarm ? UI_COLOR_TX
                              : rowInk;
        color_t small = selected ? UI_COLOR_TEXT_2 : UI_COLOR_TEXT_3;
#else
        color_t ink = rowInk;
        color_t small = rowInk;
#endif
        char name[24], when[24], who[24], len[12], fitted[32];
        int16_t y1 = (int16_t)(top + line1Off);
        int16_t y2 = (int16_t)(top + line2Off);

        // A recorded call: its length on the right, green while it plays
        uint16_t room = (uint16_t)(CONFIG_SCREEN_WIDTH - UI_MARGIN - rightPad);
        if (c->saved) {
            uint32_t sec = (uint32_t)((uint64_t)c->frames
                                      * callStore_slotUs(c->mode) / 1000000);
            snprintf(len, sizeof(len), "%lu:%02lu", (unsigned long)(sec / 60),
                     (unsigned long)(sec % 60));
            uint16_t lw = _ui_tetraTextWidth(FONT_SIZE_6PT, len);
            point_t rp = { (int16_t)(CONFIG_SCREEN_WIDTH - rightPad - lw), y1 };
#ifdef CONFIG_PIX_FMT_RGB565
            color_t durCol = on ? UI_COLOR_RX : UI_COLOR_ACCENT;
#else
            color_t durCol = rowInk;
#endif
            gfx_print(rp, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, durCol, "%s", len);
            if (room > lw + UI_GAP)
                room -= (uint16_t)(lw + UI_GAP);
            else
                room = 0;
        }

        point_t left = { UI_MARGIN, y1 };
        if (c->encrypted) {
#if CONFIG_SCREEN_HEIGHT > 127
            point_t lp = { left.x, (int16_t)(top + 3) };
            gfx_drawLockIcon(lp,
#ifdef CONFIG_PIX_FMT_RGB565
                             UI_COLOR_WARN
#else
                             rowInk
#endif
                             );
            uint16_t lock = 7 + 3;
#else
            gfx_drawSymbol(left, layout.line1_symbol_size, TEXT_ALIGN_LEFT,
                           rowInk, SYMBOL_LOCK);
            uint16_t lock = gfx_getFontHeight(layout.menu_font) + 2;
#endif
            left.x += lock;
            room = (room > lock) ? (uint16_t)(room - lock) : 0;
        }
        if (c->mode == OPMODE_TETRA) {
            uint32_t ssi = (c->dst != 0) ? c->dst : c->src;
            bool ign = (ssi != 0) && tetraIds_isIgnored(ssi);
            bool sv = (ssi != 0) && tetraIds_isSaved(ssi);
            if (ign || sv) {
                const char *tag = ign ? "X " : "S ";
#ifdef CONFIG_PIX_FMT_RGB565
                color_t tc = ign ? UI_COLOR_TX : UI_COLOR_RX;
#else
                color_t tc = rowInk;
#endif
                gfx_print(left, layout.menu_font, TEXT_ALIGN_LEFT, tc, "%s",
                          tag);
                uint16_t tw = _ui_tetraTextWidth(layout.menu_font, tag);
                left.x += tw;
                room = (room > tw) ? (uint16_t)(room - tw) : 0;
            }
        }
        _ui_callParty(name, sizeof(name), c,
                      c->dst != 0 || c->mode == OPMODE_M17);
        _ui_tetraFit(fitted, sizeof(fitted), layout.menu_font, room, "", name,
                     "");
        gfx_print(left, layout.menu_font, TEXT_ALIGN_LEFT, ink, "%s", fitted);

        // When, and who talked
        _ui_callWhen(when, sizeof(when), c, now);
        who[0] = '\0';
        if (c->mode == OPMODE_M17 && (c->src != 0 || c->srcHi != 0))
            _ui_callParty(who, sizeof(who), c, false);
        else if (c->src != 0 && c->dst != 0)
            _ui_callParty(who, sizeof(who), c, false);
        else if (c->encrypted)
            snprintf(who, sizeof(who), "encrypted");
        char subLine[56];
        if (who[0] != '\0')
            snprintf(subLine, sizeof(subLine), "%s  %s", when, who);
        else
            snprintf(subLine, sizeof(subLine), "%s", when);
        _ui_tetraFit(fitted, sizeof(fitted), subFont,
                     (uint16_t)(CONFIG_SCREEN_WIDTH - UI_MARGIN - rightPad),
                     "", subLine, "");
        point_t sub = { UI_MARGIN, y2 };
        gfx_print(sub, subFont, TEXT_ALIGN_LEFT, small, "%s", fitted);
        top += (int16_t)rowH;
    }

    if (hasScroll)
        _ui_drawScrollbar(first, rows, count, bottom);
    if (hasHint)
        _ui_drawHintBar(hintLeft, NULL, hintRight);
}

/**
 * @return the identity to hold: the shown call's talkgroup, or its radio
 * for a call between radios, else the last call heard. 0 if none.
 */
uint32_t _ui_tetraHoldCandidate(void)
{
    struct tetraStatus ts;
    tetra_getStatus(&ts);

    if (_ui_tetraCallShown(&ts)) {
        if (ts.callDst != 0 && (ts.callGroup || tetraIds_name(ts.callDst)))
            return ts.callDst;
        return ts.talker != 0 ? ts.talker : ts.callDst;
    }

    if (ts.recent.count > 0) {
        const struct tetraCallEntry *e = &ts.recent.entry[0];
        return e->dst != 0 ? e->dst : e->src;
    }

    return 0;
}

/**
 * @return true while a TETRA call is heard: the screen stays on (and the dim
 * and standby timers start again). Only a call whose speech plays: on a busy
 * network the calls filtered out come every few seconds, and the screen
 * never dimmed or went to sleep.
 */
bool _ui_tetraCallActive(void)
{
    struct tetraStatus ts;

    if (last_state.channel.mode != OPMODE_TETRA)
        return false;
    tetra_getStatus(&ts);
#ifdef CONFIG_TETRA_SPEECH
    return _ui_tetraCallShown(&ts) && tetraSpeech_playing();
#else
    return _ui_tetraCallShown(&ts);
#endif
}

/**
 * One call in detail: who was called, who talked, how often and when it was
 * heard, and whether it is saved; a saved one plays from here.
 */
void _ui_drawTetraRecentDetail(ui_state_t *ui_state)
{
    struct uiCall c;
    char name[24], text[40], age[24];
    long long now = getTick();

    if (!_ui_callAt(ui_state->menu_selected, &c)) {
        _ui_drawHeader("Call", 0, 0);
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  UI_COLOR_TEXT_2, "Gone");
        return;
    }

    // Top bar: playing, a delete waiting, or what the call was
    uint32_t playSeq = 0;
    uint16_t played = 0, length = 0;
    bool playing = false;
    gfx_clearScreen();
    _ui_drawTopBar();
    point_t tp = { UI_MARGIN, UI_TOPBAR_BASE };
#ifdef CONFIG_TETRA_CALLREC
    playing = tetraCallRec_playing(&playSeq, &played, &length)
           && c.saved && playSeq == c.seq;
    if (!playing && ui_state->saved_delete_armed)
        gfx_print(tp, layout.top_font, TEXT_ALIGN_LEFT, UI_COLOR_WARN,
                  "Hold green: delete");
    else
#endif
    if (playing) {
        gfx_print(tp, layout.top_font, TEXT_ALIGN_LEFT, UI_COLOR_RX,
                  "Playing %u:%02u/%u:%02u", played / 60, played % 60,
                  length / 60, length % 60);
    } else {
        const char *kind = (c.mode == OPMODE_FM || c.mode == OPMODE_M17)
                         ? "Call"
                         : (c.dst == 0) ? "Call"
                         : c.group      ? "Group call"
                                        : "Radio call";
        gfx_print(tp, layout.top_font, TEXT_ALIGN_LEFT, UI_COLOR_TEXT, "%s",
                  kind);
        _ui_drawBadgeRight(CONFIG_SCREEN_WIDTH - UI_MARGIN,
                           (int16_t)((UI_TOPBAR_H - UI_PILL_H) / 2),
                           _ui_callModeName(c.mode), UI_BADGE_ACCENT);
    }

    // Called talkgroup or radio, large
    point_t l1 = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y = 37;
#endif
    point_t sym = l1;
    sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
              - gfx_getFontHeight(layout.line1_font)) / 2;
    gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT, tetraGroup,
                   SYMBOL_CALL_RECEIVED);
    if (c.dst != 0 || c.mode == OPMODE_M17)
        _ui_callParty(text, sizeof(text), &c, true);
    else
        snprintf(text, sizeof(text), "-");
    _ui_tetraBigLine(l1, FONT_SIZE_12PT, "", tetraGroup, text, tetraGroup);

    // Who talked
    point_t l2 = layout.line2_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l2.y = 57;
#endif
    if (c.mode == OPMODE_FM) {
        /* FM: no one named; the frequency, under a channel's name */
        if (c.dst != 0 && (text[0] < '0' || text[0] > '9'))
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, UI_COLOR_TEXT,
                      "%lu.%05lu MHz", (unsigned long)(c.dst / 1000000),
                      (unsigned long)(c.dst % 1000000 / 10));
    } else if (c.src != 0 || (c.mode == OPMODE_M17 && c.srcHi != 0)) {
        gfx_drawSymbol(l2, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                       UI_COLOR_TEXT_2, SYMBOL_CALL_MADE);
        _ui_callParty(name, sizeof(name), &c, false);
        gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, UI_COLOR_TEXT,
                  "%s", name);
    } else {
        gfx_drawSymbol(l2, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                       UI_COLOR_TEXT_3, SYMBOL_CALL_MADE);
        gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, tetraMuted,
                  "unknown");
    }

    // How often and when; then saved, or when first heard
    point_t l3 = layout.line3_pos;
    point_t l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l3.y = 77;
    l4.y = 95;
#endif
    _ui_callWhen(age, sizeof(age), &c, now);
    if (c.heard != 0)
        gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, tetraVoice,
                  "Heard %ux, %s", c.heard, age);
    else if (c.recent >= 0)
        gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER,
                  c.encrypted ? tetraWarn : tetraMuted, "%s, %s",
                  c.encrypted ? "Encrypted" : "No voice", age);
    else
        gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, tetraMuted, "%s",
                  age);

    if (c.saved) {
        uint32_t sec = (uint32_t)((uint64_t)c.frames
                                  * callStore_slotUs(c.mode) / 1000000);
        gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, UI_COLOR_RX,
                  "Saved, %lu:%02lu", (unsigned long)(sec / 60),
                  (unsigned long)(sec % 60));
    } else if (c.first != 0) {
        _ui_tetraAge(age, sizeof(age), now - c.first);
        gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, tetraMuted,
                  "First %s ago", age);
    }

    // What the keys do here
    const char *keys;
    if (c.mode == OPMODE_DMR || c.mode == OPMODE_NXDN)
        keys = c.saved
             ? (playing ? "OK:stop  #:TX TG" : "OK:play  #:TX TG")
             : "OK/#:TX TG  ESC:back";
    else if (c.mode != OPMODE_TETRA)
        keys = playing ? "OK:stop   ESC:back" : "OK:play   ESC:back";
    else if (c.saved)
        keys = playing ? "OK:stop *:ign #:save" : "OK:play *:ign #:save";
    else
        keys = "OK:hold *:ign #:save";
    _ui_drawHintBar(NULL, keys, NULL);
}

/**
 * One labelled row of the TETRA meter on an alarm screen (white on dark red)
 * or a small display: label left, segmented bar right.
 */
static void _ui_drawTetraAlarmRow(int16_t top, const char *label,
                                  uint16_t value, uint16_t max)
{
    static const color_t alarmTrack = { 110, 20, 20, 255 };
    const int16_t meterX = 24;
    uint16_t width = (uint16_t)(UI_SCREEN_W - UI_MARGIN - meterX);
    point_t lp = { UI_MARGIN, (int16_t)(top + 7) };
    point_t mp = { meterX, (int16_t)(top + 2) };

    gfx_printBuffer(lp, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, color_white, label);
    gfx_drawRoundRect(mp, width, 5, 1, alarmTrack, true);
    if (max == 0 || value == 0)
        return;
    uint16_t fw = (value >= max) ? width
                : (uint16_t)(((uint32_t)width * value + max / 2) / max);
    if (fw == 0)
        fw = 1;
    for (uint16_t x = 0; x < fw; x += 4) {
        uint16_t sw = (uint16_t)((fw - x < 3) ? fw - x : 3);
        point_t s = { (int16_t)(mp.x + x), mp.y };
        gfx_drawRect(s, sw, 5, color_white, true);
    }
}

/**
 * The TETRA meter: speaker volume (when readable), signal strength and
 * decoding quality, matching the mode meters of ui_modes.c.
 */
static void _ui_drawTetraMeter(point_t pos, uint16_t width, uint16_t height,
                               rssi_t rssi, uint8_t volume)
{
    struct tetraStatus ts;
    tetra_getStatus(&ts);

    // Decoding quality: full at 10% phase error or better, empty at 45%,
    // where decoding fails
    unsigned quality = 0;
    if (ts.sync && ts.phaseErr < 45)
        quality = (ts.phaseErr <= 10) ? 255
                                      : (45 - ts.phaseErr) * 255 / 35;
    unsigned slevel = rssiToSlevel(rssi);

#if CONFIG_SCREEN_HEIGHT > 127
    (void)pos;
    (void)width;
    (void)height;
    int16_t row2 = (int16_t)(UI_SCREEN_H - 12);
    int16_t row1 = (int16_t)(row2 - 10);
#ifdef CONFIG_VOLUME_NOT_READ
    (void)volume;
    if (!tetraAlarmScreen)
        _ui_drawDivider((int16_t)(row1 - 3), UI_MARGIN,
                        (int16_t)(UI_SCREEN_W - UI_MARGIN - 1));
#else
    int16_t row0 = (int16_t)(row1 - 10);
    if (tetraAlarmScreen) {
        _ui_drawTetraAlarmRow(row0, "VOL", volume, 255);
    } else {
        _ui_drawDivider((int16_t)(row0 - 3), UI_MARGIN,
                        (int16_t)(UI_SCREEN_W - UI_MARGIN - 1));
        _ui_drawLabeledMeter(row0, "VOL", volume, 255, UI_COLOR_TEXT_3);
    }
#endif
    if (tetraAlarmScreen) {
        _ui_drawTetraAlarmRow(row1, "SIG", (uint16_t)slevel, 11);
        _ui_drawTetraAlarmRow(row2, "DEC", (uint16_t)quality, 255);
    } else {
        _ui_drawLabeledMeter(row1, "SIG", (uint16_t)slevel, 11,
                             _ui_tetraTraffic(slevel, 7, 4));
        _ui_drawLabeledMeter(row2, "DEC", (uint16_t)quality, 255,
                             _ui_tetraTraffic(quality, 170, 90));
    }
#else
    (void)volume;
    const uint16_t gap = 2;
    uint16_t labelW = (uint16_t)(gfx_getTextWidth(FONT_SIZE_5PT, "SIG") + 3);
    uint16_t barH = (height > gap) ? (uint16_t)((height - gap) / 2) : 2;
    uint16_t barW = (width > labelW) ? (uint16_t)(width - labelW) : 4;
    point_t lp = { pos.x, (int16_t)(pos.y + barH) };
    point_t bp = { (int16_t)(pos.x + labelW), pos.y };
    gfx_printBuffer(lp, FONT_SIZE_5PT, TEXT_ALIGN_LEFT,
                    _ui_tetraColor(UI_COLOR_TEXT_3), "SIG");
    _ui_drawMeter(bp, barW, barH, (uint16_t)slevel, 11,
                  _ui_tetraColor(_ui_tetraTraffic(slevel, 7, 4)), 3);
    bp.y += (int16_t)(barH + gap);
    lp.y = (int16_t)(bp.y + barH);
    gfx_printBuffer(lp, FONT_SIZE_5PT, TEXT_ALIGN_LEFT,
                    _ui_tetraColor(UI_COLOR_TEXT_3), "DEC");
    _ui_drawMeter(bp, barW, barH, (uint16_t)quality, 255,
                  _ui_tetraColor(_ui_tetraTraffic(quality, 170, 90)), 3);
#endif
}

/**
 * During a call to or from an alarm talkgroup, paint the screen red.
 */
static void _ui_drawTetraAlarm(void)
{
    static const color_t alarmRed = { 160, 24, 24, 255 };
    struct tetraStatus ts;

    tetraAlarmScreen = false;
    if (last_state.channel.mode != OPMODE_TETRA)
        return;
    tetra_getStatus(&ts);
    tetraAlarmScreen = _ui_tetraCallShown(&ts) && ts.callAlarm;
    if (tetraAlarmScreen) {
        point_t origin = { 0, 0 };
        gfx_drawRect(origin, CONFIG_SCREEN_WIDTH, CONFIG_SCREEN_HEIGHT,
                     alarmRed, true);
    }
}
#endif

/**
 * Check whether the current mode shows a call instead of the frequency.
 * TETRA draws its own main screen.
 */
static bool _ui_callShown(void)
{
#ifdef CONFIG_M17
    rtxStatus_t status = rtx_getCurrentStatus();
    if ((status.opMode == OPMODE_M17) && status.lsfOk)
        return true;
#endif
    return false;
}

void _ui_drawMainBackground()
{
    // The top bar and its hairline (the meters need no frame)
    _ui_drawTopBar();
}

/* Top of the badges of the top bar: centred in it */
#define TOP_BADGE_Y ((UI_TOPBAR_H - UI_PILL_H) / 2)

uint16_t _ui_mainTopFreeLeft(void)
{
    return topFreeLeft;
}

uint16_t _ui_mainTopFreeRight(void)
{
    return topFreeRight;
}

/**
 * The context badge of the top bar (NAC, DG, zone...), against its right
 * part: without its prefix if short of room, then shortened with "..".
 * The free zone shrinks by it.
 */
__attribute__((unused))
static void _ui_topBadge(const char *prefix, const char *name, uint8_t kind)
{
#if CONFIG_SCREEN_HEIGHT > 127
    fontSize_t font = FONT_SIZE_6PT;
#else
    fontSize_t font = FONT_SIZE_5PT;
#endif
    int room = (int)topFreeRight - (int)topFreeLeft;
    char text[40];

    if (room < 16)
        return;
    snprintf(text, sizeof(text), "%s%s", prefix, name);
    if ((int)_ui_pillWidth(font, text) > room)
        snprintf(text, sizeof(text), "%s", name);
#if CONFIG_SCREEN_HEIGHT > 127
    if ((int)_ui_pillWidth(font, text) > room)
        font = FONT_SIZE_5PT;
#endif
    size_t len = strlen(text);
    while (len > 2 && (int)_ui_pillWidth(font, text) > room) {
        text[--len] = '\0';
        text[len - 1] = '.';
        text[len - 2] = '.';
    }
    if ((int)_ui_pillWidth(font, text) > room)
        return;
#if CONFIG_SCREEN_HEIGHT > 127
    if (font == FONT_SIZE_5PT) {
        uint16_t w = _ui_pillWidth(font, text);
        uint16_t h = _ui_pillHeight(font);
        point_t p = { (int16_t)(topFreeRight - w),
                      (int16_t)((UI_TOPBAR_H - h) / 2) };
        color_t ink = (kind == UI_BADGE_ACCENT) ? UI_COLOR_ACCENT
                    : (kind == UI_BADGE_RX)     ? UI_COLOR_RX
                    : (kind == UI_BADGE_TX)     ? UI_COLOR_TX
                    : (kind == UI_BADGE_WARN)   ? UI_COLOR_WARN
                    : (kind == UI_BADGE_BRAND)  ? UI_COLOR_BRAND
                                                : UI_COLOR_TEXT_2;
#ifdef CONFIG_PIX_FMT_RGB565
        color_t fill = (kind == UI_BADGE_NEUTRAL) ? UI_COLOR_SURFACE_2
                                                  : _ui_tint(ink, 48);
        _ui_drawPill(p, font, text, ink, fill, false);
#else
        _ui_drawPill(p, font, text, ink, color_black, true);
#endif
        topFreeRight = (p.x > UI_GAP) ? (uint16_t)(p.x - UI_GAP) : 0;
        return;
    }
#endif
    uint16_t x = _ui_drawBadgeRight((int16_t)topFreeRight, TOP_BADGE_Y, text,
                                    kind);
    topFreeRight = (x > UI_GAP) ? (uint16_t)(x - UI_GAP) : 0;
}

/**
 * A status badge on the left of the top bar, after the lock and the torch.
 */
__attribute__((unused))
static void _ui_topFlag(const char *text, uint8_t kind)
{
#if CONFIG_SCREEN_HEIGHT > 127
    const fontSize_t font = FONT_SIZE_6PT;
#else
    const fontSize_t font = FONT_SIZE_5PT;
#endif
    uint16_t w = _ui_pillWidth(font, text);
    if (topFreeLeft + w > topFreeRight)
        return;
    point_t p = { (int16_t)topFreeLeft, TOP_BADGE_Y };
    _ui_drawBadge(p, text, kind);
    topFreeLeft += w + UI_GAP;
}

#if CONFIG_SCREEN_HEIGHT > 127
/**
 * The battery: a rounded outline filled to the charge.
 *
 * @return the x where it starts.
 */
static uint16_t _ui_drawTopBatteryIcon(uint16_t right, uint8_t charge)
{
    const uint16_t w = 20, h = 10;
    point_t p = { (int16_t)(right - 2 - w), (int16_t)((UI_TOPBAR_H - h) / 2) };

    if (charge > 100)
        charge = 100;
    gfx_drawBatteryIcon(p, w, h, charge, UI_COLOR_TEXT_2,
                        _ui_batteryColor(charge, last_state.charging));
    return (uint16_t)p.x;
}

/**
 * The percentage, right-aligned, in the small font of the badges.
 *
 * @return the x where it starts.
 */
static uint16_t _ui_drawTopPercent(uint16_t right, uint8_t charge)
{
    char text[6];

    if (charge > 100)
        charge = 100;
    if (last_state.charging)
        snprintf(text, sizeof(text), "CHG");
    else
        snprintf(text, sizeof(text), "%u%%", charge);
    uint16_t w = gfx_getTextWidth(FONT_SIZE_6PT, text);
    point_t p = { (int16_t)(right - w), UI_TOPBAR_BASE_S };
    color_t col = last_state.charging ? UI_COLOR_ACCENT
                : (charge < 20)       ? UI_COLOR_TX
                                      : UI_COLOR_TEXT_2;
    gfx_print(p, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, col, "%s", text);
    return (uint16_t)p.x;
}

/**
 * A wide battery with the charge written in it: a tinted fill to the
 * charge, the number over it.
 *
 * @return the x where it starts.
 */
static uint16_t _ui_drawBatteryPercent(uint16_t right, uint8_t charge)
{
    const uint16_t h = 12;
    char text[5];

    if (charge > 100)
        charge = 100;
    if (last_state.charging)
        snprintf(text, sizeof(text), "CHG");
    else
        snprintf(text, sizeof(text), "%u", charge);
    uint16_t tw = gfx_getTextWidth(FONT_SIZE_6PT, text);
    uint16_t w = (tw + 10 > 26) ? (uint16_t)(tw + 10) : 26;
    color_t col = _ui_batteryColor(charge, last_state.charging);
    point_t body = { (int16_t)(right - 2 - w),
                     (int16_t)((UI_TOPBAR_H - h) / 2) };

    gfx_drawRoundRect(body, w, h, 2, UI_COLOR_TEXT_2, false);
    point_t tip = { (int16_t)(body.x + w), (int16_t)(body.y + 4) };
    gfx_drawRect(tip, 2, 4, UI_COLOR_TEXT_2, true);

    /* The fill, inside a one pixel gap */
    uint16_t inner = (uint16_t)(w - 4);
    uint16_t fw = (uint16_t)((inner * charge + 50) / 100);
    if (charge > 0 && fw == 0)
        fw = 1;
    if (fw > 0) {
        point_t f = { (int16_t)(body.x + 2), (int16_t)(body.y + 2) };
        gfx_drawRoundRect(f, fw, (uint16_t)(h - 4), 1, _ui_tint(col, 120),
                          true);
    }

    /* The number in the middle: light ink reads on the tint and on the
     * empty part alike; red when low */
    point_t t = { (int16_t)(body.x + (w - tw) / 2 + 1),
                  (int16_t)(body.y + 9) };
    color_t ink = (!last_state.charging && charge < 20) ? UI_COLOR_TX
                                                         : UI_COLOR_TEXT;
    gfx_print(t, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, ink, "%s", text);
    return (uint16_t)body.x;
}

#ifdef CONFIG_TORCH
/**
 * The torch: a small lamp sending light upwards, in gold.
 */
static void _ui_drawTorchIcon(point_t pos)
{
    static const char *const lamp[] = {
        "#..#..#",
        ".#.#.#.",
        ".......",
        "#######",
        ".#####.",
        "..###..",
        "..#.#..",
        "..###..",
        "..###..",
    };
    const color_t gold = UI_COLOR_BRAND;

    for (size_t y = 0; y < sizeof(lamp) / sizeof(lamp[0]); y++) {
        for (size_t x = 0; lamp[y][x] != '\0'; x++) {
            if (lamp[y][x] != '#')
                continue;
            point_t px = { (int16_t)(pos.x + x), (int16_t)(pos.y + y) };
            gfx_setPixel(px, gold);
        }
    }
}
#endif
#endif

void _ui_drawMainTop(ui_state_t * ui_state)
{
    _ui_drawTopBar();
    topFreeLeft = UI_MARGIN;
    topFreeRight = CONFIG_SCREEN_WIDTH - UI_MARGIN;

    /*
     * Left: the clock, the keypad lock and the torch
     */
#ifdef CONFIG_RTC
    {
        datetime_t local_time = utcToLocalTime(last_state.time,
                                               last_state.settings.utc_timezone);
        char clock[12];
        snprintf(clock, sizeof(clock), "%02u:%02u",
                 (unsigned)local_time.hour % 24u,
                 (unsigned)local_time.minute % 60u);
#if CONFIG_SCREEN_HEIGHT > 127
        point_t p = { (int16_t)topFreeLeft, UI_TOPBAR_BASE };
        gfx_print(p, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, UI_COLOR_TEXT, "%s",
                  clock);
        topFreeLeft += gfx_getTextWidth(FONT_SIZE_8PT, clock) + UI_GAP;
#else
        point_t p = { (int16_t)topFreeLeft, UI_TOPBAR_BASE_S };
        gfx_print(p, layout.top_font, TEXT_ALIGN_LEFT, UI_COLOR_TEXT, "%s",
                  clock);
        topFreeLeft += gfx_getTextWidth(layout.top_font, clock) + UI_GAP;
#endif
    }
#endif

#if CONFIG_SCREEN_HEIGHT > 127
    if (ui_state->input_locked == true) {
        point_t p = { (int16_t)topFreeLeft, (int16_t)((UI_TOPBAR_H - 9) / 2) };
        gfx_drawLockIcon(p, UI_COLOR_TEXT);
        topFreeLeft += 7 + UI_GAP;
    }
#ifdef CONFIG_TORCH
    if (ui_state->torch_on) {
        point_t p = { (int16_t)topFreeLeft, (int16_t)((UI_TOPBAR_H - 9) / 2) };
        _ui_drawTorchIcon(p);
        topFreeLeft += 7 + UI_GAP;
    }
#endif
#else
    if (ui_state->input_locked == true) {
        point_t p = { (int16_t)topFreeLeft, layout.top_pos.y };
        gfx_drawSymbol(p, layout.top_symbol_size, TEXT_ALIGN_LEFT,
                       UI_COLOR_TEXT, SYMBOL_LOCK);
        topFreeLeft += gfx_getFontHeight(layout.top_font) + UI_GAP;
    }
#endif

#ifndef CONFIG_UI_FM_SCREEN
    // Dual watch (the FM screen of ui_modes.c shows its own)
    if ((last_state.channel.mode == OPMODE_FM)
        && last_state.settings.dwEnabled
        && (last_state.settings.dwFreq > 0)) {
        if (ui_state->dw_holding)
            _ui_topFlag("DW RX", UI_BADGE_RX);
        else
            _ui_topFlag("DW", UI_BADGE_WARN);
    }
#endif

    /*
     * Right: the battery, as set
     */
    uint16_t right = CONFIG_SCREEN_WIDTH - UI_MARGIN;
#ifdef CONFIG_BAT_NONE
    // If the radio has no built-in battery, print input voltage
    {
        char volts[8];
        snprintf(volts, sizeof(volts), "%u.%uV", last_state.v_bat / 1000,
                 (last_state.v_bat % 1000) / 100);
        uint16_t w = gfx_getTextWidth(layout.top_font, volts);
        point_t p = { (int16_t)(right - w), layout.top_pos.y };
        gfx_print(p, layout.top_font, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_2, "%s",
                  volts);
        right = (uint16_t)p.x;
    }
#elif CONFIG_SCREEN_HEIGHT > 127
    uint8_t charge = last_state.charge;
    switch (last_state.settings.batteryStyle) {
        case BATTERY_ICON:
            right = _ui_drawTopBatteryIcon(right, charge);
            break;
        case BATTERY_PERCENT:
            right = _ui_drawTopPercent(right, charge);
            break;
        case BATTERY_PERCENT_IN_ICON:
            right = _ui_drawBatteryPercent(right, charge);
            break;
        default:
            right = _ui_drawTopBatteryIcon(right, charge);
            right = _ui_drawTopPercent(right - 3, charge);
            break;
    }
#else
    // print battery icon on top bar, use 4 px padding
    uint16_t bat_width = CONFIG_SCREEN_WIDTH / 9;
    uint16_t bat_height = layout.top_h - (layout.status_v_pad * 2);
    point_t bat_pos = { (int16_t)(right - bat_width), layout.status_v_pad };
    gfx_drawBattery(bat_pos, bat_width, bat_height, last_state.charge);
    right = (uint16_t)bat_pos.x;
#endif
    topFreeRight = (right > UI_GAP + 1) ? (uint16_t)(right - UI_GAP - 1) : 0;

    /*
     * Beside the battery, the context of the mode: its talkgroup filter or
     * held talkgroup, access code, group, or the zone of the channel
     */
    uint16_t modeBadgeRight = topFreeRight;
#ifdef CONFIG_TETRA
    if (last_state.channel.mode == OPMODE_TETRA) {
        char tgName[24] = "";
        if (tetraIds_held() != 0) {
            _ui_tetraSsiName(tgName, sizeof(tgName), tetraIds_held(),
                             _ui_tetraIsGroup(tetraIds_held()));
            _ui_topBadge("Hold ", tgName, UI_BADGE_WARN);
        } else if (tetraIds_filterCount() > 1) {
            size_t filter = tetraIds_selectedFilter();
            snprintf(tgName, sizeof(tgName), "%s",
                     tetraIds_filterName(filter));
            _ui_topBadge("TG ", tgName,
                         (filter == 0) ? UI_BADGE_NEUTRAL : UI_BADGE_WARN);
        }
    }
#endif
#ifdef CONFIG_NXDN_RX
    if (last_state.channel.mode == OPMODE_NXDN) {
        uint8_t effRan = nxdn_chRan(&last_state.channel);
        if (effRan != 0) {
            char ran[8];
            snprintf(ran, sizeof(ran), "%u", (unsigned)(effRan - 1u));
            _ui_topBadge("RAN ", ran, UI_BADGE_NEUTRAL);
        }
    }
#endif
#ifdef CONFIG_P25
    if (last_state.channel.mode == OPMODE_P25) {
        char p25Top[20] = "";
        uint16_t held = p25Status_heldTg();
        uint16_t effNac = p25_chNac(&last_state.channel);
        if (held != 0) {
            const char *alias = NULL;
#ifdef CONFIG_CHLIST
            alias = chlist_p25TgName(held, NULL);
#endif
            if (alias != NULL && alias[0] != '\0')
                snprintf(p25Top, sizeof(p25Top), "%.14s", alias);
            else
                snprintf(p25Top, sizeof(p25Top), "%u", (unsigned)held);
            _ui_topBadge("Hold ", p25Top, UI_BADGE_WARN);
        } else if (effNac != 0) {
            snprintf(p25Top, sizeof(p25Top), "%03X",
                     (unsigned)((effNac - 1u) & 0x0FFFu));
            _ui_topBadge("NAC ", p25Top, UI_BADGE_NEUTRAL);
        }
    }
#endif
#ifdef CONFIG_YSF
    if (last_state.channel.mode == OPMODE_YSF) {
        uint8_t effDg = ysfRx_effectiveDgId(&last_state.channel);
        if (effDg != 0 && effDg <= 99u) {
            char dg[4];
            snprintf(dg, sizeof(dg), "%02u", (unsigned)effDg);
            _ui_topBadge("DG ", dg, UI_BADGE_NEUTRAL);
        }
    }
#endif
#ifdef CONFIG_MEMCH
    // Memory mode on a zone channel: show the current zone when the mode
    // has not placed a conflicting badge in the top bar
    bool hasModeTop = (topFreeRight != modeBadgeRight);
#ifdef CONFIG_DMR_RX
    if (last_state.channel.mode == OPMODE_DMR) {
        hasModeTop = (dmrStatus_heldTg() != 0)
                  || (dmr_chSlot(&last_state.channel) != 0)
                  || (dmr_chRxCc(&last_state.channel) != 0);
    }
#endif
    if ((last_state.ui_screen == MAIN_MEM) && !last_state.bank_enabled
        && !hasModeTop
        && ((int32_t)last_state.channel_index >= _ui_zoneBase())) {
        char zone[MEMCH_NAME_LEN + 1];
        memch_zoneName(memch_zone(), zone, sizeof(zone));
        if (zone[0] != '\0')
            _ui_topBadge("", zone, UI_BADGE_NEUTRAL);
    }
#else
    (void)modeBadgeRight;
#endif
}

void _ui_drawBankChannel()
{
    uint16_t b = (last_state.bank_enabled) ? last_state.bank : 0;
#if CONFIG_SCREEN_HEIGHT > 127
    char num[12];
    char name[16];
    snprintf(num, sizeof(num), "%u-%03u", (unsigned)b,
             (unsigned)last_state.channel_number);
    snprintf(name, sizeof(name), "%.12s", last_state.channel.name);
    uint16_t bw = _ui_pillWidth(FONT_SIZE_6PT, num);
    uint16_t nw = gfx_getTextWidth(layout.line1_font, name);
    uint16_t total = (uint16_t)(bw + (nw > 0 ? UI_GAP + nw : 0));
    int16_t x = (int16_t)(((int)CONFIG_SCREEN_WIDTH - (int)total) / 2);
    if (x < UI_MARGIN)
        x = UI_MARGIN;
    point_t bp = { x, 21 };
    _ui_drawBadge(bp, num, UI_BADGE_ACCENT);
    if (nw > 0) {
        point_t np = { (int16_t)(x + bw + UI_GAP), 31 };
        gfx_print(np, layout.line1_font, TEXT_ALIGN_LEFT, UI_COLOR_TEXT, "%s",
                  name);
    }
#else
    gfx_print(layout.line1_pos, layout.line1_font, TEXT_ALIGN_CENTER,
              UI_COLOR_TEXT, "%01d-%03d: %.12s",
              b, last_state.channel_number, last_state.channel.name);
#endif
}

const char* _ui_getToneEnabledString(bool tone_tx_enable, bool tone_rx_enable,
        bool use_abbreviation)
{
    const char *strings[2][4] = {
        {
            currentLanguage->None,
            currentLanguage->Encode,
            currentLanguage->Decode,
            currentLanguage->Both,
        }, {
            "N",
            "T",
            "R",
            "B"
        }
    };


    uint8_t index = (tone_rx_enable << 1) | (tone_tx_enable);
    return strings[use_abbreviation][index];
}

#if CONFIG_SCREEN_HEIGHT > 127
/**
 * Draw a centred row of up to four 6 pt badges on the generic main screen.
 */
static void _ui_drawBadgeRow(int16_t top, const char *const *texts,
                             const uint8_t *kinds, size_t count)
{
    uint16_t widths[4];
    uint16_t total = 0;

    if (count > 4)
        count = 4;
    for (size_t i = 0; i < count; i++) {
        widths[i] = _ui_pillWidth(FONT_SIZE_6PT, texts[i]);
        total += widths[i];
        if (i > 0)
            total += UI_GAP;
    }
    int16_t x = (int16_t)(((int)CONFIG_SCREEN_WIDTH - (int)total) / 2);
    if (x < UI_MARGIN)
        x = UI_MARGIN;
    for (size_t i = 0; i < count; i++) {
        if (x + (int16_t)widths[i] > CONFIG_SCREEN_WIDTH - UI_MARGIN)
            break;
        point_t p = { x, top };
        _ui_drawBadge(p, texts[i], kinds[i]);
        x += (int16_t)(widths[i] + UI_GAP);
    }
}
#endif

void _ui_drawModeInfo(ui_state_t* ui_state)
{
    char bw_str[8] = { 0 };
#if CONFIG_SCREEN_HEIGHT > 127
    int16_t badgeTop = (last_state.ui_screen == MAIN_MEM) ? 37 : 26;
#endif

    switch(last_state.channel.mode)
    {
        case OPMODE_FM:
        {
            // Get Bandwidth string
            bool am = airband_isAm(last_state.channel.rx_frequency);
            if(am)
                sniprintf(bw_str, sizeof(bw_str), "AM");
            else if(last_state.channel.bandwidth == BW_12_5)
                sniprintf(bw_str, sizeof(bw_str), "NFM");
            else if(last_state.channel.bandwidth == BW_25)
                sniprintf(bw_str, sizeof(bw_str), "FM");
            else
                sniprintf(bw_str, sizeof(bw_str), "FM");

            bool tone_tx_enable = !am && last_state.channel.fm.txToneEn;
            bool tone_rx_enable = !am && last_state.channel.fm.rxToneEn;
#if CONFIG_SCREEN_HEIGHT > 127
            const char *texts[4];
            uint8_t kinds[4];
            size_t n = 0;
            char toneBuf[20];
            char shiftBuf[16];
            char pwrBuf[16];

            texts[n] = bw_str;
            kinds[n++] = UI_BADGE_ACCENT;

            if (tone_tx_enable || tone_rx_enable) {
                char toneStr[12];
                _ui_toneName(toneStr, sizeof(toneStr),
                             last_state.channel.fm.txTone,
                             last_state.channel.txDcs,
                             last_state.channel.txDcsInv);
                sniprintf(toneBuf, sizeof(toneBuf), "%s %s", toneStr,
                          _ui_getToneEnabledString(tone_tx_enable,
                                                   tone_rx_enable, true));
                texts[n] = toneBuf;
                kinds[n++] = UI_BADGE_NEUTRAL;
            }

            int32_t shift = (int32_t)(last_state.channel.tx_frequency
                                      - last_state.channel.rx_frequency);
            if (shift != 0) {
                int32_t a = (shift < 0) ? -shift : shift;
                char sign = (shift < 0) ? '-' : '+';
                if (a >= 1000000)
                    sniprintf(shiftBuf, sizeof(shiftBuf), "%c%ld.%ldM", sign,
                              (long)(a / 1000000),
                              (long)(a % 1000000 / 100000));
                else
                    sniprintf(shiftBuf, sizeof(shiftBuf), "%c%ldk", sign,
                              (long)(a / 1000));
                texts[n] = shiftBuf;
                kinds[n++] = UI_BADGE_WARN;
            }

            if (last_state.channel.rx_only || am) {
                texts[n] = "RX";
                kinds[n++] = UI_BADGE_NEUTRAL;
            } else if (last_state.channel.power > 0) {
                uint32_t mw = last_state.channel.power;
                if (mw % 1000 == 0)
                    sniprintf(pwrBuf, sizeof(pwrBuf), "%luW",
                              (unsigned long)(mw / 1000));
                else
                    sniprintf(pwrBuf, sizeof(pwrBuf), "%lu.%luW",
                              (unsigned long)(mw / 1000),
                              (unsigned long)(mw % 1000 / 100));
                texts[n] = pwrBuf;
                kinds[n++] = UI_BADGE_NEUTRAL;
            }
            _ui_drawBadgeRow(badgeTop, texts, kinds, n);
#else
            if (tone_tx_enable || tone_rx_enable)
            {
                char toneStr[12];
                _ui_toneName(toneStr, sizeof(toneStr),
                             last_state.channel.fm.txTone,
                             last_state.channel.txDcs,
                             last_state.channel.txDcsInv);
                gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                          UI_COLOR_TEXT_2, "%s %s %s", bw_str, toneStr,
                          _ui_getToneEnabledString(tone_tx_enable, tone_rx_enable, true));
            }
            else
            {
                gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                          UI_COLOR_TEXT_2, "%s", bw_str);
            }
#endif
            break;
        }

        case OPMODE_DMR:
#if CONFIG_SCREEN_HEIGHT > 127
        {
            const char *texts[1] = { "DMR" };
            uint8_t kinds[1] = { UI_BADGE_ACCENT };
            _ui_drawBadgeRow(badgeTop, texts, kinds, 1);
            break;
        }
#else
            gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                      UI_COLOR_TEXT_2, "DMR TG%s", "");
            break;
#endif

        #ifdef CONFIG_M17
        case OPMODE_M17:
        {
            rtxStatus_t rtxStatus = rtx_getCurrentStatus();

            if(rtxStatus.lsfOk)
            {
                // Destination address
                gfx_drawSymbol(layout.line2_pos, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                               UI_COLOR_ACCENT, SYMBOL_CALL_RECEIVED);

                gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                          UI_COLOR_ACCENT, "%s", rtxStatus.M17_dst);

                // Source address
                gfx_drawSymbol(layout.line1_pos, layout.line1_symbol_size, TEXT_ALIGN_LEFT,
                               UI_COLOR_TEXT_2, SYMBOL_CALL_MADE);

                gfx_print(layout.line1_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                          UI_COLOR_TEXT, "%s", rtxStatus.M17_src);

                // RF link (if present)
                if(rtxStatus.M17_link[0] != '\0')
                {
                    gfx_drawSymbol(layout.line4_pos, layout.line3_symbol_size, TEXT_ALIGN_LEFT,
                                   UI_COLOR_TEXT_3, SYMBOL_ACCESS_POINT);

                    gfx_print(layout.line4_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                              UI_COLOR_TEXT_2, "%s", rtxStatus.M17_link);
                }

                // Meta text (if present)
                if(rtxStatus.M17_meta_text[0] != '\0')
                {
                    char msg[14];

                    scrollTextPeek(rtxStatus.M17_meta_text, msg, sizeof(msg),
                                   ui_state->m17_meta_text_scroll_position);
                    long long now = getTick();
                    if(now - ui_state->m17_meta_text_last_scroll_tick >= 100)
                    {
                        scrollTextAdvance(rtxStatus.M17_meta_text, sizeof(msg),
                                          &ui_state->m17_meta_text_scroll_position);
                        ui_state->m17_meta_text_last_scroll_tick = now;
                    }
                    gfx_print(layout.line3_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                              UI_COLOR_TEXT_2, "%s", msg);
                }
                // Reflector (if present)
                else if(rtxStatus.M17_refl[0] != '\0')
                {
                    gfx_drawSymbol(layout.line3_pos, layout.line4_symbol_size, TEXT_ALIGN_LEFT,
                                   UI_COLOR_TEXT_3, SYMBOL_NETWORK);

                    gfx_print(layout.line3_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                              UI_COLOR_TEXT_2, "%s", rtxStatus.M17_refl);
                }

                if(rtxStatus.M17_meta_text[0] == '\0')
                {
                    ui_state->m17_meta_text_scroll_position = 0;
                }
            }
            else
            {
                const char *dst = NULL;
                if(ui_state->edit_mode)
                {
                    dst = ui_state->new_callsign;
                }
                else
                {
                    if(strnlen(rtxStatus.destination_address, 10) == 0)
                        dst = currentLanguage->broadcast;
                    else
                        dst = rtxStatus.destination_address;
                }

#if CONFIG_SCREEN_HEIGHT > 127
                char dstBuf[16];
                sniprintf(dstBuf, sizeof(dstBuf), "#%.12s", dst);
                const char *texts[2] = { "M17", dstBuf };
                uint8_t kinds[2] = { UI_BADGE_ACCENT,
                                     ui_state->edit_mode ? UI_BADGE_WARN
                                                         : UI_BADGE_NEUTRAL };
                _ui_drawBadgeRow(badgeTop, texts, kinds, 2);
#else
                gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                          ui_state->edit_mode ? UI_COLOR_WARN : UI_COLOR_TEXT_2,
                          "M17 #%s", dst);
#endif
            }
            break;
        }
        #endif

        #ifdef CONFIG_TETRA
        case OPMODE_TETRA:
            // Drawn by _ui_drawTetraMain()
            break;
        #endif
    }
}

void _ui_drawFrequency()
{
    bool tx = platform_getPttStatus();
    bool rx = !tx && rtx_rxSquelchOpen();
    freq_t freq = tx ? last_state.channel.tx_frequency
                     : last_state.channel.rx_frequency;
    char freq_str[16] = { 0 };
    sniprintf(freq_str, sizeof(freq_str), "%03lu.%05lu",
              (unsigned long)(freq / 1000000lu),
              (unsigned long)((freq % 1000000lu) / 10));

    size_t len = strlen(freq_str);
    char main_str[16] = { 0 };
    char small_str[3] = { 0 };
    strncpy(main_str, freq_str, len - 2);
    strncpy(small_str, freq_str + len - 2, 2);

    fontSize_t small_font = FONT_SIZE_5PT;
    if (layout.line3_large_font > FONT_SIZE_6PT)
        small_font = (fontSize_t)(layout.line3_large_font - 2);

    color_t mainCol = tx ? UI_COLOR_TX : (rx ? UI_COLOR_RX : UI_COLOR_TEXT);
    color_t smallCol = tx ? UI_COLOR_TX : (rx ? UI_COLOR_RX : UI_COLOR_TEXT_2);

    uint16_t main_width = gfx_getTextWidth(layout.line3_large_font, main_str);
    uint16_t small_width = gfx_getTextWidth(small_font, small_str);
    uint16_t total_width = (uint16_t)(main_width + small_width);
    int16_t start_x = (int16_t)((CONFIG_SCREEN_WIDTH - total_width) / 2);
    int16_t y = layout.line3_large_pos.y;
#if CONFIG_SCREEN_HEIGHT > 127
    y = 73;
#endif

    point_t main_pos = { start_x, y };
    gfx_print(main_pos, layout.line3_large_font, TEXT_ALIGN_LEFT, mainCol,
              "%s", main_str);

    point_t small_pos = { (int16_t)(start_x + main_width), y };
    gfx_print(small_pos, small_font, TEXT_ALIGN_LEFT, smallCol, "%s",
              small_str);

#if CONFIG_SCREEN_HEIGHT > 127
    point_t sub = { 0, 88 };
    if (tx) {
        gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_TX,
                  "Transmitting");
    } else if (rx) {
        uint8_t s = rssiToSlevel(last_state.rssi);
        if (s > 9)
            gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_RX,
                      "Receiving  S9+%u0", (unsigned)(s - 9));
        else
            gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_RX,
                      "Receiving  S%u", (unsigned)s);
    } else if (last_state.ui_screen == MAIN_VFO) {
        uint32_t step = freq_steps[last_state.step_index];
        if (step % 1000 == 0)
            gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_TEXT_3,
                      "VFO  step %luk", (unsigned long)(step / 1000));
        else
            gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_TEXT_3,
                      "VFO  step %lu.%02luk", (unsigned long)(step / 1000),
                      (unsigned long)(step % 1000 / 10));
    }
#endif
}

void _ui_drawVFOMiddleInput(ui_state_t* ui_state)
{
    // Add inserted number to string, skipping "Rx: "/"Tx: " and "."
    uint8_t insert_pos = ui_state->input_position + 3;
    if(ui_state->input_position > 3) insert_pos += 1;
    char input_char = ui_state->input_number + '0';
    point_t rxPos = layout.line2_pos;
    point_t txPos = layout.line3_large_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    rxPos.y = 52;
    txPos.y = 80;
#endif

    if(ui_state->input_set == SET_RX)
    {
        if(ui_state->input_position == 0)
        {
            gfx_print(rxPos, layout.input_font, TEXT_ALIGN_CENTER,
                      UI_COLOR_WARN, ">Rx:%03lu.%04lu",
                      (unsigned long)ui_state->new_rx_frequency/1000000,
                      (unsigned long)(ui_state->new_rx_frequency%1000000)/100);
        }
        else
        {
            if(ui_state->input_position == 1)
                strcpy(ui_state->new_rx_freq_buf, ">Rx:___.____");
            ui_state->new_rx_freq_buf[insert_pos] = input_char;
            gfx_print(rxPos, layout.input_font, TEXT_ALIGN_CENTER,
                      UI_COLOR_WARN, ui_state->new_rx_freq_buf);
        }
        gfx_print(txPos, layout.input_font, TEXT_ALIGN_CENTER,
                  UI_COLOR_TEXT_2, " Tx:%03lu.%04lu",
                  (unsigned long)last_state.channel.tx_frequency/1000000,
                  (unsigned long)(last_state.channel.tx_frequency%1000000)/100);
    }
    else if(ui_state->input_set == SET_TX)
    {
        gfx_print(rxPos, layout.input_font, TEXT_ALIGN_CENTER,
                  UI_COLOR_TEXT_2, " Rx:%03lu.%04lu",
                  (unsigned long)ui_state->new_rx_frequency/1000000,
                  (unsigned long)(ui_state->new_rx_frequency%1000000)/100);
        if(ui_state->input_position == 0)
        {
            gfx_print(txPos, layout.input_font, TEXT_ALIGN_CENTER,
                      UI_COLOR_WARN, ">Tx:%03lu.%04lu",
                      (unsigned long)ui_state->new_rx_frequency/1000000,
                      (unsigned long)(ui_state->new_rx_frequency%1000000)/100);
        }
        else
        {
            if(ui_state->input_position == 1)
                strcpy(ui_state->new_tx_freq_buf, ">Tx:___.____");
            ui_state->new_tx_freq_buf[insert_pos] = input_char;
            gfx_print(txPos, layout.input_font, TEXT_ALIGN_CENTER,
                      UI_COLOR_WARN, ui_state->new_tx_freq_buf);
        }
    }
}

#if CONFIG_SCREEN_HEIGHT > 127 && defined(CONFIG_PIX_FMT_RGB565)
/**
 * Graduated 11-segment S-meter (S1..S9, +10, +20) with RX/TX semantics,
 * optional squelch threshold tick and crisp 5 pt scale labels.
 */
static void _ui_drawModernSmeter(rssi_t rssi, uint8_t squelch, uint8_t volume,
                                 uint8_t mic_level, bool showSquelch)
{
    const bool tx = platform_getPttStatus();
    const uint8_t segs = 11;
    const uint16_t segW = 12;
    const uint16_t gap = 1;
    const uint16_t totalW = (uint16_t)(segs * segW + (segs - 1) * gap);
    const int16_t x0 = (int16_t)((UI_SCREEN_W - totalW) / 2);
    const int16_t barY = 107;
    const uint16_t barH = 7;

    _ui_drawDivider(94, UI_MARGIN, (int16_t)(UI_SCREEN_W - UI_MARGIN - 1));

#ifndef CONFIG_VOLUME_NOT_READ
    {
        point_t vp = { x0, 99 };
        _ui_drawMeter(vp, totalW, 3, volume, 255, UI_COLOR_TEXT_3, 0);
    }
#else
    (void)volume;
#endif

    uint8_t lit = tx ? (uint8_t)((mic_level * segs + 127) / 255)
                     : rssiToSlevel(rssi);
    if (lit > segs)
        lit = segs;

    for (uint8_t i = 0; i < segs; i++) {
        point_t sp = { (int16_t)(x0 + i * (segW + gap)), barY };
        color_t col = UI_COLOR_TRACK;
        if (i < lit) {
            if (tx)
                col = (i >= 9) ? UI_COLOR_TX
                    : (i >= 6) ? UI_COLOR_WARN
                               : UI_COLOR_RX;
            else
                col = (i >= 10) ? UI_COLOR_TX
                    : (i >= 9)  ? UI_COLOR_WARN
                    : (i >= 4)  ? UI_COLOR_RX
                                : UI_COLOR_ACCENT;
        }
        gfx_drawRoundRect(sp, segW, barH, 1, col, true);
    }

    if (!tx && showSquelch && squelch > 0) {
        uint8_t mark = rssiToSlevel(sql_levelToDbm(squelch));
        if (mark > 0 && mark <= segs) {
            point_t mp = { x0, barY };
            _ui_drawMeterTick(mp, totalW, barH, mark, segs, UI_COLOR_WARN);
        }
    }

    // Scale labels below the meter
    const int16_t scaleY = 123;
    if (tx) {
        point_t lp = { x0, scaleY };
        gfx_printBuffer(lp, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, UI_COLOR_TX,
                        "TX MIC");
        uint16_t rw = gfx_getTextWidth(FONT_SIZE_5PT, "PEAK");
        point_t rp = { (int16_t)(x0 + totalW - rw), scaleY };
        gfx_printBuffer(rp, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_3,
                        "PEAK");
    } else {
        static const struct {
            uint8_t seg;
            const char *txt;
        } marks[] = {
            { 0, "S1" }, { 2, "3" }, { 4, "5" },
            { 6, "7" },  { 8, "9" }, { 10, "+20" },
        };
        for (size_t m = 0; m < sizeof(marks) / sizeof(marks[0]); m++) {
            uint16_t tw = gfx_getTextWidth(FONT_SIZE_5PT, marks[m].txt);
            int16_t cx = (int16_t)(x0 + marks[m].seg * (segW + gap)
                                   + (segW - tw) / 2);
            if (cx < x0)
                cx = x0;
            if (cx + (int16_t)tw > x0 + (int16_t)totalW)
                cx = (int16_t)(x0 + totalW - tw);
            color_t mc = (marks[m].seg >= 10) ? UI_COLOR_TX
                       : (marks[m].seg == 8)  ? UI_COLOR_TEXT_2
                                              : UI_COLOR_TEXT_3;
            point_t tp = { cx, scaleY };
            gfx_printBuffer(tp, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, mc,
                            marks[m].txt);
        }
    }
}
#endif

void _ui_drawMainBottom()
{
    // Squelch bar
    rssi_t   rssi = last_state.rssi;
    uint8_t  squelch = state_sqlLevel(&last_state);
    uint8_t  volume = last_state.volume;
    uint16_t meter_width = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
    uint16_t meter_height = layout.bottom_h;
    point_t meter_pos = { layout.horizontal_pad,
                          CONFIG_SCREEN_HEIGHT - meter_height - layout.bottom_pad};
    uint8_t mic_level = platform_getMicLevel();
    switch(last_state.channel.mode)
    {
        case OPMODE_FM:
#if CONFIG_SCREEN_HEIGHT > 127 && defined(CONFIG_PIX_FMT_RGB565)
            _ui_drawModernSmeter(rssi, squelch, volume, mic_level, true);
#else
            gfx_drawSmeter(meter_pos,
                           meter_width,
                           meter_height,
                           rssi,
                           squelch,
                           volume,
                           true,
                           yellow_fab413);
#endif
            break;
        case OPMODE_DMR:
#if CONFIG_SCREEN_HEIGHT > 127 && defined(CONFIG_PIX_FMT_RGB565)
            _ui_drawModernSmeter(rssi, 0, volume, mic_level, false);
#else
            gfx_drawSmeterLevel(meter_pos,
                                meter_width,
                                meter_height,
                                rssi,
                                mic_level,
                                volume,
                                true);
#endif
            break;
        #ifdef CONFIG_M17
        case OPMODE_M17:
#if CONFIG_SCREEN_HEIGHT > 127 && defined(CONFIG_PIX_FMT_RGB565)
            _ui_drawModernSmeter(rssi, 0, volume, mic_level, false);
#else
            gfx_drawSmeterLevel(meter_pos,
                                meter_width,
                                meter_height,
                                rssi,
                                mic_level,
                                volume,
                                true);
#endif
            break;
        #endif
        #ifdef CONFIG_TETRA
        case OPMODE_TETRA:
            _ui_drawTetraMeter(meter_pos, meter_width, meter_height, rssi,
                               volume);
            (void) mic_level;
            break;
        #endif
    }
    (void) meter_pos;
    (void) meter_width;
    (void) meter_height;
}

#ifdef CONFIG_UI_FM_SCREEN
extern void _ui_drawFmMain(ui_state_t *ui_state, bool memory);
#ifdef CONFIG_M17
extern void _ui_drawM17Main(ui_state_t *ui_state, bool memory);
#endif
#endif
#ifdef CONFIG_DMR_RX
extern void _ui_drawDmrMain(ui_state_t *ui_state, bool memory);
#endif
#ifdef CONFIG_NXDN_RX
extern void _ui_drawNxdnMain(ui_state_t *ui_state, bool memory);
#endif
#ifdef CONFIG_P25
extern void _ui_drawP25Main(ui_state_t *ui_state, bool memory);
#endif
#ifdef CONFIG_YSF
extern void _ui_drawYsfMain(ui_state_t *ui_state, bool memory);
#endif
#ifdef CONFIG_DSTAR
extern void _ui_drawDstarMain(ui_state_t *ui_state, bool memory);
#endif

/**
 * Main screens drawn by ui_modes.c: FM, M17, DMR, NXDN, P25 and YSF.
 *
 * @return true if drawn.
 */
static bool _ui_drawModeMain(ui_state_t *ui_state, bool memory)
{
    switch(last_state.channel.mode)
    {
        #ifdef CONFIG_UI_FM_SCREEN
        case OPMODE_FM:
            _ui_drawFmMain(ui_state, memory);
            return true;
        #endif
        #ifdef CONFIG_DMR_RX
        case OPMODE_DMR:
            _ui_drawDmrMain(ui_state, memory);
            return true;
        #endif
        #ifdef CONFIG_NXDN_RX
        case OPMODE_NXDN:
            _ui_drawNxdnMain(ui_state, memory);
            return true;
        #endif
        #ifdef CONFIG_P25
        case OPMODE_P25:
            _ui_drawP25Main(ui_state, memory);
            return true;
        #endif
        #ifdef CONFIG_YSF
        case OPMODE_YSF:
            _ui_drawYsfMain(ui_state, memory);
            return true;
        #endif
        #ifdef CONFIG_DSTAR
        case OPMODE_DSTAR:
            _ui_drawDstarMain(ui_state, memory);
            return true;
        #endif
        #if defined(CONFIG_UI_FM_SCREEN) && defined(CONFIG_M17)
        case OPMODE_M17:
            _ui_drawM17Main(ui_state, memory);
            return true;
        #endif
        default:
            (void) ui_state;
            (void) memory;
            return false;
    }
}

void _ui_drawMainVFO(ui_state_t* ui_state)
{
    gfx_clearScreen();
    #ifdef CONFIG_TETRA
    _ui_drawTetraAlarm();
    #endif
    _ui_drawMainTop(ui_state);
    #ifdef CONFIG_TETRA
    if(last_state.channel.mode == OPMODE_TETRA)
    {
        _ui_drawTetraMain(ui_state, false);
        _ui_drawMainBottom();
        return;
    }
    #endif
    if(_ui_drawModeMain(ui_state, false))
        return;
    _ui_drawModeInfo(ui_state);

    // Show VFO frequency unless the mode shows a call (M17 LSF)
    if(_ui_callShown() == false)
        _ui_drawFrequency();

    _ui_drawMainBottom();
}

/**
 * Where the entry overlays go: the big line of the main screen and the
 * small line under it (y 0 if there is none).
 */
static void _ui_entryLines(point_t *big, point_t *small)
{
#ifdef CONFIG_UI_FM_SCREEN
    *big = layout.line3_pos;
    *small = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    big->y -= 6; /* As the big line of the FM and T screens */
    small->y = 88;
#endif
#else
    *big = layout.line3_large_pos;
    small->x = 0;
    small->y = 0;
#endif
}

/**
 * Erase the band of an entry overlay: from above the big line to under the
 * small line, so nothing of the screen below shows through.
 *
 * @return the baseline of the hint line under the big line, 0 if none.
 */
static int16_t _ui_entryClear(point_t big, point_t small, fontSize_t font)
{
    uint8_t cap = gfx_getCapHeight(font);
    int16_t top = (int16_t)(big.y - cap - 3);
    int16_t bottom = (small.y != 0) ? (int16_t)(small.y + 4)
                                    : (int16_t)(big.y + 4);
    if (top < UI_CONTENT_Y)
        top = UI_CONTENT_Y;
    point_t box = { 0, top };
    gfx_drawRect(box, CONFIG_SCREEN_WIDTH, (uint16_t)(bottom - top),
                 UI_COLOR_BG, true);
    return small.y;
}

/**
 * The caret of an entry: a bar under a digit place, amber where the next
 * digit goes, faint where the others will.
 */
static void _ui_entrySlot(point_t pos, uint16_t wd, bool next)
{
#if CONFIG_SCREEN_HEIGHT > 127
    const uint16_t h = next ? 3 : 2;
#else
    const uint16_t h = 1;
#endif
    point_t bar = { (int16_t)(pos.x + 2), (int16_t)(pos.y + 2) };
    gfx_drawRect(bar, (uint16_t)(wd - 4), h,
                 next ? UI_COLOR_WARN : UI_COLOR_TEXT_3, true);
}

#ifdef CONFIG_UI_FM_SCREEN
/**
 * The frequency being typed, in place of the big line of the VFO screen:
 * the digits typed so far in the edit colour, a bar under each place still
 * to type (amber under the next one), and "MHz" under it.
 */
static void _ui_drawFreqEntry(const ui_state_t *ui_state)
{
#if CONFIG_SCREEN_HEIGHT > 127
    const fontSize_t font = FONT_SIZE_16PT;
#else
    const fontSize_t font = layout.line3_large_font;
#endif
    point_t pos, small;
    _ui_entryLines(&pos, &small);
    uint16_t wd = gfx_getTextWidth(font, "0");
    uint16_t wp = gfx_getTextWidth(font, ".");
    int16_t hint = _ui_entryClear(pos, small, font);

    uint32_t place = 100;
    for (uint8_t i = 1; i < FREQ_DIGITS; i++)
        place *= 10;

    int x = ((int)CONFIG_SCREEN_WIDTH - FREQ_DIGITS * wd - wp) / 2;
    pos.x = (int16_t)(x < 0 ? 0 : x);
    for (uint8_t i = 1; i <= FREQ_DIGITS; i++) {
        if (i == 4) {
            gfx_print(pos, font, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_2, ".");
            pos.x += wp;
        }
        if (i <= ui_state->input_position)
            gfx_print(pos, font, TEXT_ALIGN_LEFT, UI_COLOR_WARN, "%u",
                      (unsigned)(ui_state->new_rx_frequency / place % 10));
        else
            _ui_entrySlot(pos, wd, i == ui_state->input_position + 1);
        pos.x += wd;
        place /= 10;
    }

    if (hint != 0) {
        point_t h = { 0, hint };
        gfx_print(h, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_TEXT_3,
                  "Enter MHz");
    }
}
#endif

void _ui_drawMainVFOInput(ui_state_t* ui_state)
{
#ifdef CONFIG_UI_FM_SCREEN
    // The VFO screen as it is, the frequency being typed over it
    _ui_drawMainVFO(ui_state);
    _ui_drawFreqEntry(ui_state);
    return;
#endif
    gfx_clearScreen();
    _ui_drawMainTop(ui_state);
    _ui_drawVFOMiddleInput(ui_state);
    _ui_drawMainBottom();
}

/**
 * The memory channel number being typed, in place of the big line: "CH"
 * small, the digits typed in the edit colour, and the caret after them.
 */
static void _ui_drawChannelEntry(const ui_state_t *ui_state)
{
    if (ui_state->ch_entry_digits == 0)
        return;

#if CONFIG_SCREEN_HEIGHT > 127
    const fontSize_t font = FONT_SIZE_16PT;
    const fontSize_t label = FONT_SIZE_8PT;
#else
    const fontSize_t font = layout.line3_large_font;
    const fontSize_t label = FONT_SIZE_6PT;
#endif
    point_t pos, small;
    _ui_entryLines(&pos, &small);
    int16_t hint = _ui_entryClear(pos, small, font);

    char digits[8];
    snprintf(digits, sizeof(digits), "%u", ui_state->ch_entry);
    uint16_t wl = gfx_getTextWidth(label, "CH");
    uint16_t wn = gfx_getTextWidth(font, digits);
    uint16_t wd = gfx_getTextWidth(font, "0");
    uint16_t total = (uint16_t)(wl + UI_GAP + wn + wd);
    int x = ((int)CONFIG_SCREEN_WIDTH - (int)total) / 2;

    pos.x = (int16_t)(x < 0 ? 0 : x);
    gfx_print(pos, label, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_2, "CH");
    pos.x += wl + UI_GAP;
    gfx_print(pos, font, TEXT_ALIGN_LEFT, UI_COLOR_WARN, "%s", digits);
    pos.x += wn;
    _ui_entrySlot(pos, wd, true);

    if (hint != 0) {
        point_t h = { 0, hint };
        gfx_print(h, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_TEXT_3,
                  "Go to channel");
    }
}

void _ui_drawMainMEM(ui_state_t* ui_state)
{
    gfx_clearScreen();
    #ifdef CONFIG_TETRA
    _ui_drawTetraAlarm();
    #endif
    _ui_drawMainTop(ui_state);
    #ifdef CONFIG_TETRA
    if(last_state.channel.mode == OPMODE_TETRA)
    {
        _ui_drawTetraMain(ui_state, true);
        _ui_drawMainBottom();
        _ui_drawChannelEntry(ui_state);
        return;
    }
    #endif
    if(_ui_drawModeMain(ui_state, true))
    {
        _ui_drawChannelEntry(ui_state);
        return;
    }
    _ui_drawModeInfo(ui_state);

    // Show channel data unless the mode shows a call (M17 LSF)
    if(_ui_callShown() == false)
    {
        _ui_drawBankChannel();
        _ui_drawFrequency();
    }

    _ui_drawMainBottom();
    _ui_drawChannelEntry(ui_state);
}
