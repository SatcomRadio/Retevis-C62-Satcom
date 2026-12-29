/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The graphical user interface (GUI) works by splitting the screen in
 * horizontal rows, with row height depending on vertical resolution.
 *
 * The general screen layout is composed by an upper status bar at the
 * top of the screen and a lower status bar at the bottom.
 * The central portion of the screen is filled by two big text/number rows
 * And a small row.
 *
 * Below is shown the row height for two common display densities.
 *
 *        160x128 display (MD380)            Recommended font size
 *      ┌─────────────────────────┐
 *      │  top_status_bar (16px)  │  8 pt (11 px) font with 2 px vertical padding
 *      │      top_pad (4px)      │  4 px padding
 *      │      Line 1 (20px)      │  8 pt (11 px) font with 4 px vertical padding
 *      │      Line 2 (20px)      │  8 pt (11 px) font with 4 px vertical padding
 *      │                         │
 *      │      Line 3 (40px)      │  16 pt (xx px) font with 6 px vertical padding
 *      │ RSSI+squelch bar (20px) │  20 px
 *      │      bottom_pad (4px)   │  4 px padding
 *      └─────────────────────────┘
 *
 *         128x64 display (GD-77)
 *      ┌─────────────────────────┐
 *      │  top_status_bar (11 px) │  6 pt (9 px) font with 1 px vertical padding
 *      │      top_pad (1px)      │  1 px padding
 *      │      Line 1 (10px)      │  6 pt (9 px) font without vertical padding
 *      │      Line 2 (10px)      │  6 pt (9 px) font with 2 px vertical padding
 *      │      Line 3 (18px)      │  12 pt (xx px) font with 0 px vertical padding
 *      │ RSSI+squelch bar (11px) │  11 px
 *      │      bottom_pad (1px)   │  1 px padding
 *      └─────────────────────────┘
 *
 *         128x48 display (RD-5R)
 *      ┌─────────────────────────┐
 *      │  top_status_bar (11 px) │  6 pt (9 px) font with 1 px vertical padding
 *      ├─────────────────────────┤  1 px line
 *      │      Line 2 (10px)      │  8 pt (11 px) font with 4 px vertical padding
 *      │      Line 3 (18px)      │  8 pt (11 px) font with 4 px vertical padding
 *      └─────────────────────────┘
 */

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <math.h>
#include "ui/ui_default.h"
#include "rtx/rtx.h"
#include "interfaces/platform.h"
#include "interfaces/display.h"
#include "interfaces/cps_io.h"
#include "interfaces/nvmem.h"
#include "interfaces/delays.h"
#include <string.h>
#include "core/airband.h"
#include "core/battery.h"
#include "core/input.h"
#include "core/utils.h"
#include "hwconfig.h"
#include "core/voicePromptUtils.h"
#include "core/beeps.h"
#include "core/roger_beep.h"
#include "core/vox.h"
#include "core/bcast.h"
#include "core/dtmf.h"
#include "core/replay.h"
#include "interfaces/audio.h"
#include "protocols/TETRA/TetraCallRec.h"
#ifdef CONFIG_FAST_COPY
#include "core/fast_copy.h"
#include "interfaces/radio.h"
#endif
#ifdef CONFIG_SPECTRUM
#include "core/spectrum.h"
#ifdef CONFIG_RX_NR
#include "core/rx_nr.h"
#endif
#endif
#ifdef CONFIG_APRS
#include "core/aprs.h"
#endif
#ifdef CONFIG_PAGER
#include "core/pager.h"
#endif
#ifdef CONFIG_MEMCH
#include "core/memch.h"
#endif
#ifdef CONFIG_M17
extern void m17_skipCall(void);
#endif
#ifdef CONFIG_TETRA
#include "protocols/TETRA/TetraConfig.h"
#include "protocols/TETRA/TetraIds.h"
#include "protocols/TETRA/TetraStatus.h"
#include "protocols/TETRA/TetraSpeech.h"
#endif
#ifdef CONFIG_DMR_RX
#include "protocols/DMR/DmrStatus.h"
#include "protocols/DMR/DmrSpeech.h"
#endif
#ifdef CONFIG_NXDN_RX
#include "protocols/NXDN/NxdnStatus.h"
#endif
/* Their channel routing getters, in every build */
#include "protocols/DMR/DmrTx.h"
#include "protocols/NXDN/NxdnTx.h"
#include "protocols/P25/P25Tx.h"
#ifdef CONFIG_P25
#include "protocols/P25/P25Status.h"
#include "protocols/P25/P25Speech.h"
#endif
#ifdef CONFIG_YSF
#include "protocols/YSF/YsfStatus.h"
#include "protocols/YSF/YsfSpeech.h"
#include "protocols/YSF/YsfTx.h"
#endif
#ifdef CONFIG_DSTAR
#include "protocols/DSTAR/DstarStatus.h"
#include "protocols/DSTAR/DstarSpeech.h"
#ifdef CONFIG_DSTAR_TX
#include "protocols/DSTAR/DstarTx.h"
#endif
#endif
#if defined(CONFIG_CHLIST) || defined(CONFIG_P25)
#include "core/chlist.h"
#endif
#ifdef CONFIG_CHEDITS
#include "core/chedits.h"
#endif
#if defined(CONFIG_TETRA) && defined(CONFIG_TETRA_LOG)
#include "protocols/TETRA/TetraLog.h"
#endif

/* UI main screen functions, their implementation is in "ui_main.c" */
extern void _ui_drawMainBackground();
extern void _ui_drawMainTop(ui_state_t* ui_state);
extern void _ui_drawVFOMiddle();
extern void _ui_drawMEMMiddle();
extern void _ui_drawVFOBottom();
extern void _ui_drawMEMBottom();
extern void _ui_drawMainVFO(ui_state_t* ui_state);
extern void _ui_drawMainVFOInput(ui_state_t* ui_state);
extern void _ui_drawMainMEM(ui_state_t* ui_state);
/* UI menu functions, their implementation is in "ui_menu.c" */
extern void _ui_drawMenuTop(ui_state_t* ui_state);
extern void _ui_drawMenuBank(ui_state_t* ui_state);
extern void _ui_drawMenuChannel(ui_state_t* ui_state);
/* In ui_menu.c: Menu > Channels by mode */
extern int _ui_channelOfMode(uint8_t mode, uint16_t n);
extern int _ui_channelModeAt(uint8_t n);
extern int _ui_channelModeIndex(uint8_t mode);
#ifdef CONFIG_GPS
extern void _ui_drawMenuGPS();
extern void _ui_drawSettingsGPS(ui_state_t* ui_state);
#endif
extern void _ui_drawSettingsAccessibility(ui_state_t* ui_state);
extern void _ui_drawMenuSettings(ui_state_t* ui_state);
extern void _ui_drawMenuBackupRestore(ui_state_t* ui_state);
extern void _ui_drawMenuBackup(ui_state_t* ui_state);
extern void _ui_drawMenuRestore(ui_state_t* ui_state);
extern void _ui_drawMenuInfo(ui_state_t* ui_state);
extern void _ui_drawMenuAbout(ui_state_t* ui_state);
#ifdef CONFIG_RTC
extern void _ui_drawSettingsTimeDate();
extern void _ui_drawSettingsTimeDateSet(ui_state_t* ui_state);
#endif
extern void _ui_drawSettingsDisplay(ui_state_t* ui_state);
extern void _ui_drawSettingsM17(ui_state_t* ui_state);
extern void _ui_drawSettingsFM(ui_state_t* ui_state);
extern void _ui_drawSettingsVoicePrompts(ui_state_t* ui_state);
extern void _ui_drawSettingsReset2Defaults(ui_state_t* ui_state);
extern void _ui_drawSettingsRadio(ui_state_t* ui_state);
extern void _ui_drawDwMenu(ui_state_t *ui_state);
#ifdef CONFIG_SCAN
extern void _ui_drawRangeScanMenu(ui_state_t *ui_state);
extern void _ui_drawRangeScan(ui_state_t *ui_state);
#endif
#ifdef CONFIG_MEMCH
extern void _ui_drawCheditZones(ui_state_t *ui_state);
extern void _ui_drawCheditZoneAct(ui_state_t *ui_state);
extern void _ui_drawCheditList(ui_state_t *ui_state);
extern void _ui_drawCheditAction(ui_state_t *ui_state);
extern void _ui_drawCheditForm(ui_state_t *ui_state);
#endif
extern bool _ui_drawMacroMenu(ui_state_t* ui_state);
extern void _ui_reset_menu_anouncement_tracking();
// TODO: get these from ui strings / currentLanguage
const char *menu_items[] =
{
    "Channels",
#ifdef CONFIG_MEMCH
    "Zone",
#endif
#ifndef CONFIG_CHLIST
    "Banks",
#endif
#ifdef CONFIG_MEMCH
    "Channel edit",
#endif
    "Dual watch",
#ifdef CONFIG_SPECTRUM
    "Band scope",
#endif
#ifdef CONFIG_SCAN
    "Range scan",
#endif
#ifdef CONFIG_APRS
    "APRS",
#endif
#ifdef CONFIG_PAGER
    "Pager",
#endif
    "Settings",
#ifdef CONFIG_BCAST_FM
    "FM radio",
#endif
#ifdef CONFIG_GPS
    "GPS",
#endif
#ifdef CONFIG_SELFTEST
    "Self test",
#endif
    "Info",
    "About"
};

const char *settings_items[] =
{
    "Display",
#ifdef CONFIG_RTC
    "Time & Date",
#endif
#ifdef CONFIG_GPS
    "GPS",
#endif
    "Radio",
    "Repeater",
#ifdef CONFIG_SCAN
    "Scan",
#endif
#ifdef CONFIG_M17
    "M17",
#endif
    "FM",
#ifdef CONFIG_TETRA
    "TETRA",
#endif
#ifdef CONFIG_DMR_RX
    "DMR",
#endif
#ifdef CONFIG_NXDN_RX
    "NXDN",
#endif
#ifdef CONFIG_P25
    "P25",
#endif
#ifdef CONFIG_YSF_TX
    "YSF",
#endif
#ifdef CONFIG_DSTAR
    "D-STAR",
#endif
    "Accessibility",
    "Default Settings"
};

const char *display_items[] =
{
#ifdef CONFIG_SCREEN_BRIGHTNESS
    "Brightness",
#endif
#ifdef CONFIG_SCREEN_CONTRAST
    "Contrast",
#endif
    "Screen off timer",
    "Dim timer",
    "Dim level",
    "Battery"
};

#ifdef CONFIG_GPS
const char *settings_gps_items[] =
{
    "GPS Enabled",
#ifdef CONFIG_RTC
    "GPS Set Time",
    "UTC Timezone"
#endif
};
#endif

const char *settings_radio_items[] =
{
    "Offset",
    "Direction",
    "Power",
    "Step",
    "TX timeout",
    "FM BCL",
#ifdef CONFIG_ROGER_BEEP
    "Talk permit",
    "Roger beep",
#endif
#ifdef CONFIG_VOX
    "VOX",
    "VOX delay",
#endif
#ifdef CONFIG_SCAN
    "Resume",
    "Modes",
    "Speed",
#endif
    "Dig RX boost",
    "Dig mic gain",
    "Startup snd",
    "Key beep",
    "P1 short",
    "P1 long",
    "P2 short",
    "P2 long",
};

const char * settings_m17_items[] =
{
    "Callsign",
    "Meta Txt",
    "CAN",
    "CAN RX Check",
#ifdef CONFIG_TETRA_CALLREC
    "Save calls",
#endif
};

const char* settings_fm_items[] =
{
    "Squelch",
#ifdef CONFIG_RX_NR
    "DNS RX",
#endif
    "Width",
    "TX tone",
    "RX tone",
    "TSQ (TX+RX)",
#ifdef CONFIG_DTMF
    "# in TX",
#endif
#ifdef CONFIG_TETRA_CALLREC
    "Save calls",
#endif
#ifdef CONFIG_RX_NR
    "AM DNS RX",
#endif
};

#ifdef CONFIG_DMR_RX
const char *settings_dmr_items[] =
{
    "TG filter",
    "Hide enc",
#ifdef CONFIG_DMR_TX
    "TX CC follow",
    "Radio ID",
    "Admit",
#endif
#ifdef CONFIG_TETRA_CALLREC
    "Save calls",
#endif
};
#endif

#ifdef CONFIG_NXDN_RX
const char *settings_nxdn_items[] =
{
    "Follow calls",
    "Encrypted",
#ifdef CONFIG_NXDN_TX
    "Unit ID",
    "Admit",
#endif
#ifdef CONFIG_TETRA_CALLREC
    "Save calls",
#endif
};
#endif

#ifdef CONFIG_P25
const char *settings_p25_items[] =
{
    "Trunk follow",
    "Encrypted",
    "TG list",
    "Clear lockouts",
    "Call hang",
    "Emerg override",
    "Private calls",
#ifdef CONFIG_P25_TX
    "Radio ID",
#endif
};
#endif

#ifdef CONFIG_YSF_TX
const char *settings_ysf_items[] =
{
    "Callsign",
    "Radio ID",
};
#endif

#ifdef CONFIG_DSTAR
const char *settings_dstar_items[] =
{
#ifdef CONFIG_DSTAR_TX
    "Callsign",
    "Hotspot",
    "UR",
    "RPT1",
    "RPT2",
    "TX text",
#else
    "Mode",
#endif
};
#endif

#ifdef CONFIG_TETRA
const char *settings_tetra_items[] =
{
    "Follow calls",
    "Late join",
    "Cell tracking",
    "Alarm beep",
    "Keep filter",
    "Last call",
#ifdef CONFIG_TETRA_CALLREC
    "Save calls",
#endif
#ifdef CONFIG_TETRA_AFC
    "Freq. correct",
#endif
    "Clear ignored",
};
#endif

const char * settings_accessibility_items[] =
{
    "Macro Latch",
    "Voice",
    "Phonetic"
};

const char *backup_restore_items[] =
{
    "Backup",
    "Restore"
};

const char *info_items[] =
{
    "",
    "Bat. Voltage",
    "Bat. Charge",
    "RSSI",
    "Used heap",
    "Band",
    "VHF",
    "UHF",
#ifndef PLATFORM_C62
    "Hw Version", /* The C62 has no revision to read */
#endif
#ifdef PLATFORM_TTWRPLUS
    "Radio",
    "Radio FW",
#endif
#ifdef TARGET_C62
    "Last crash",
#endif
};

const char *authors[] =
{
#if defined(CONFIG_TETRA) || defined(CONFIG_SPLASH_LOGO)
    "Ultra 62 by:",
    "RSV",
    "Super62 by:",
    "Jackson Zhou",
    "jkzhou.ca",
    "C62 & TETRA:",
    "SP5WWP",
    "OpenRTX by:",
#endif
    "Niccolo' IU2KIN",
    "Silvano IU2KWO",
    "Federico IU2NUO",
    "Fred IU2NRO",
    "Joseph VK7JS",
    "Morgan ON4MOD",
    "Marco DM4RCO"
};

static const char *symbols_ITU_T_E161[] =
{
    " 0",
    ",.?1",
    "abc2ABC",
    "def3DEF",
    "ghi4GHI",
    "jkl5JKL",
    "mno6MNO",
    "pqrs7PQRS",
    "tuv8TUV",
    "wxyz9WXYZ",
    "-/*",
    "#"
};

static const char *symbols_ITU_T_E161_callsign[] =
{
    "0 ",
    "1",
    "ABC2",
    "DEF3",
    "GHI4",
    "JKL5",
    "MNO6",
    "PQRS7",
    "TUV8",
    "WXYZ9",
    "-/",
    ""
};

static const char *symbols_ITU_T_E161_hex[] =
{
    "0",
    "1",
    "2ABC",
    "3DEF",
    "4",
    "5",
    "6",
    "7",
    "8",
    "9",
    "",
    ""
};

const char *_ui_progKeyName(uint8_t action)
{
    static const char *const names[PKEY_COUNT] = {
        "Default", "Torch", "Monitor", "Replay", "Scan", "Power",
        "Mode", "Scope", "Lock", "DualW", "None", "Zones"
    };
    return (action < PKEY_COUNT) ? names[action] : "Default";
}

// Calculate number of menu entries
const uint8_t menu_num = sizeof(menu_items)/sizeof(menu_items[0]);
const uint8_t settings_num = sizeof(settings_items)/sizeof(settings_items[0]);

/*
 * The Settings menu as shown: the modes' pages first, the one of the mode in
 * use at the top, then the rest
 */
static const uint8_t settingsModeItems[] = { S_FM,
#ifdef CONFIG_M17
                                             S_M17,
#endif
#ifdef CONFIG_TETRA
                                             S_TETRA,
#endif
#ifdef CONFIG_DMR_RX
                                             S_DMR,
#endif
#ifdef CONFIG_NXDN_RX
                                             S_NXDN,
#endif
#ifdef CONFIG_P25
                                             S_P25,
#endif
#ifdef CONFIG_YSF_TX
                                             S_YSF,
#endif
#ifdef CONFIG_DSTAR
                                             S_DSTAR,
#endif
                                           };
static const uint8_t settingsModeOf[] = { OPMODE_FM,
#ifdef CONFIG_M17
                                          OPMODE_M17,
#endif
#ifdef CONFIG_TETRA
                                          OPMODE_TETRA,
#endif
#ifdef CONFIG_DMR_RX
                                          OPMODE_DMR,
#endif
#ifdef CONFIG_NXDN_RX
                                          OPMODE_NXDN,
#endif
#ifdef CONFIG_P25
                                          OPMODE_P25,
#endif
#ifdef CONFIG_YSF_TX
                                          OPMODE_YSF,
#endif
#ifdef CONFIG_DSTAR
                                          OPMODE_DSTAR,
#endif
                                        };
static const uint8_t settingsOtherItems[] = { S_RADIO, S_REPEATER,
#ifdef CONFIG_SCAN
                                              S_SCAN,
#endif
                                              S_DISPLAY,
#ifdef CONFIG_RTC
                                              S_TIMEDATE,
#endif
#ifdef CONFIG_GPS
                                              S_GPS,
#endif
                                              S_ACCESSIBILITY,
                                              S_RESET2DEFAULTS };

uint8_t _ui_settingsItemAt(uint8_t row, uint8_t mode)
{
    const uint8_t nModes = sizeof(settingsModeItems);
    if(row >= nModes)
    {
        row -= nModes;
        return (row < sizeof(settingsOtherItems)) ? settingsOtherItems[row]
                                                  : S_RESET2DEFAULTS;
    }
    uint8_t first = 0;
    while((first < nModes) && (settingsModeOf[first] != mode))
        first++;
    if(first == nModes)
        return settingsModeItems[row];
    if(row == 0)
        return settingsModeItems[first];
    row--;
    if(row >= first)
        row++;
    return settingsModeItems[row];
}
const uint8_t display_num = sizeof(display_items)/sizeof(display_items[0]);
#ifdef CONFIG_GPS
const uint8_t settings_gps_num = sizeof(settings_gps_items)/sizeof(settings_gps_items[0]);
#endif
const uint8_t settings_radio_num = sizeof(settings_radio_items)/sizeof(settings_radio_items[0]);

/* Settings > Repeater: the first two items of Settings > Radio's list */
#define REPEATER_ROWS 2

/* Settings > Scan: the scan's items of Settings > Radio's list */
#ifdef CONFIG_SCAN
static const uint8_t scanItems[] = { R_SCAN_RESUME, R_SCAN_SPEED,
                                     R_SCAN_MODES };
#define SCAN_ROWS ((uint8_t)sizeof(scanItems))
#else
#define SCAN_ROWS 0
#endif

uint8_t _ui_radioItemAt(uint8_t screen, uint8_t row)
{
    if(screen == SETTINGS_REPEATER)
        return (row == 0) ? R_OFFSET : R_DIRECTION;
#ifdef CONFIG_SCAN
    if(screen == SETTINGS_SCAN)
        return (row < SCAN_ROWS) ? scanItems[row] : R_SCAN_MODES;
    if(row + REPEATER_ROWS >= R_SCAN_RESUME)
        row += SCAN_ROWS;
#endif
    return (uint8_t)(row + REPEATER_ROWS);
}

uint8_t _ui_radioRows(uint8_t screen)
{
    if(screen == SETTINGS_REPEATER)
        return REPEATER_ROWS;
#ifdef CONFIG_SCAN
    if(screen == SETTINGS_SCAN)
        return SCAN_ROWS;
#endif
    return (uint8_t)(settings_radio_num - REPEATER_ROWS - SCAN_ROWS);
}
#ifdef CONFIG_M17
const uint8_t settings_m17_num = sizeof(settings_m17_items)/sizeof(settings_m17_items[0]);
#endif
const uint8_t settings_fm_num = sizeof(settings_fm_items) / sizeof(settings_fm_items[0]);
#ifdef CONFIG_DMR_RX
const uint8_t settings_dmr_num = sizeof(settings_dmr_items) / sizeof(settings_dmr_items[0]);
#endif
#ifdef CONFIG_NXDN_RX
const uint8_t settings_nxdn_num = sizeof(settings_nxdn_items) / sizeof(settings_nxdn_items[0]);
#endif
#ifdef CONFIG_P25
const uint8_t settings_p25_num = sizeof(settings_p25_items) / sizeof(settings_p25_items[0]);
#endif
#ifdef CONFIG_YSF_TX
const uint8_t settings_ysf_num = sizeof(settings_ysf_items) / sizeof(settings_ysf_items[0]);
#endif
#ifdef CONFIG_DSTAR
const uint8_t settings_dstar_num = sizeof(settings_dstar_items) / sizeof(settings_dstar_items[0]);
#endif
const uint8_t settings_accessibility_num = sizeof(settings_accessibility_items)/sizeof(settings_accessibility_items[0]);
#ifdef CONFIG_TETRA
const uint8_t settings_tetra_num = sizeof(settings_tetra_items)/sizeof(settings_tetra_items[0]);
#endif
const uint8_t backup_restore_num = sizeof(backup_restore_items)/sizeof(backup_restore_items[0]);
const uint8_t info_num = sizeof(info_items)/sizeof(info_items[0]);
const uint8_t author_num = sizeof(authors)/sizeof(authors[0]);

const color_t color_black = {0, 0, 0, 255};
const color_t color_grey = {60, 60, 60, 255};
const color_t color_white = {255, 255, 255, 255};
const color_t yellow_fab413 = {250, 180, 19, 255};

/*
 * ===================== Design system: shared chrome ========================
 * (tokens and rules in ui_default.h)
 */

color_t _ui_tint(color_t c, uint8_t amount)
{
    return gfx_blend(c, UI_COLOR_BG, amount);
}

color_t _ui_levelColor(uint16_t value, uint16_t good, uint16_t fair)
{
    if (good >= fair) {
        if (value >= good)
            return UI_COLOR_RX;
        if (value >= fair)
            return UI_COLOR_WARN;
        return UI_COLOR_TX;
    }
    // Lower is better
    if (value <= good)
        return UI_COLOR_RX;
    if (value <= fair)
        return UI_COLOR_WARN;
    return UI_COLOR_TX;
}

color_t _ui_batteryColor(uint8_t charge, bool charging)
{
    if (charging)
        return UI_COLOR_ACCENT;
    if (charge < 20)
        return UI_COLOR_TX;
    if (charge < 50)
        return UI_COLOR_WARN;
    return UI_COLOR_RX;
}

/**
 * Width of a text in pixels, without the screen-width limit of
 * gfx_getTextWidth(): a few letters at a time.
 */
static uint16_t _ui_textWidth(fontSize_t font, const char *text)
{
    char part[9];
    uint16_t width = 0;
    size_t len = strlen(text);

    for (size_t i = 0; i < len; i += sizeof(part) - 1) {
        snprintf(part, sizeof(part), "%s", text + i);
        width += gfx_getTextWidth(font, part);
    }
    return width;
}

/** Shorten a text in place to fit a width, ending it with "..". */
static uint16_t _ui_fitText(char *text, fontSize_t font, uint16_t maxW)
{
    uint16_t w = _ui_textWidth(font, text);
    size_t len = strlen(text);

    if (w <= maxW)
        return w;
    while (len > 1 && w > maxW) {
        text[--len] = '\0';
        if (len >= 2) {
            text[len - 1] = '.';
            text[len - 2] = '.';
        }
        w = _ui_textWidth(font, text);
    }
    return w;
}

uint8_t _ui_printWrapped(point_t pos, fontSize_t font, color_t ink,
                         const char *text, uint16_t maxW, uint8_t lineH,
                         uint8_t maxLines, bool draw)
{
    char line[48];
    size_t len = 0;
    uint8_t lines = 0;
    const char *p = text;

    if (text == NULL || maxLines == 0)
        return 0;

    while (*p != '\0' && lines < maxLines) {
        // The next word, and the spaces before it
        const char *w = p;
        while (*w == ' ')
            w++;
        const char *e = w;
        while (*e != '\0' && *e != ' ' && *e != '\n')
            e++;

        char trial[48];
        size_t wlen = (size_t)(e - w);
        size_t tlen = len;
        memcpy(trial, line, len);
        if (tlen > 0 && wlen > 0 && tlen < sizeof(trial) - 1)
            trial[tlen++] = ' ';
        for (size_t i = 0; i < wlen && tlen < sizeof(trial) - 1; i++)
            trial[tlen++] = w[i];
        trial[tlen] = '\0';

        if (len > 0 && _ui_textWidth(font, trial) > maxW) {
            // The word starts the next line
            line[len] = '\0';
            if (draw) {
                point_t lp = { pos.x, (int16_t)(pos.y + lines * lineH) };
                gfx_printBuffer(lp, font, TEXT_ALIGN_LEFT, ink, line);
            }
            lines++;
            len = 0;
            p = w;
            continue;
        }
        if (len == 0 && _ui_textWidth(font, trial) > maxW) {
            // A word longer than the line: as much of it as fits
            size_t n = 1;
            char cut[48];
            while (n < wlen && n < sizeof(cut) - 1) {
                memcpy(cut, w, n + 1);
                cut[n + 1] = '\0';
                if (_ui_textWidth(font, cut) > maxW)
                    break;
                n++;
            }
            memcpy(line, w, n);
            len = n;
            p = w + n;
        } else {
            memcpy(line, trial, tlen);
            len = tlen;
            p = e;
        }
        if (*p == '\n' || *p == '\0' || len >= sizeof(line) - 1
            || (p != e)) {
            line[len] = '\0';
            if (draw && len > 0) {
                point_t lp = { pos.x, (int16_t)(pos.y + lines * lineH) };
                gfx_printBuffer(lp, font, TEXT_ALIGN_LEFT, ink, line);
            }
            if (len > 0 || *p == '\n')
                lines++;
            len = 0;
            if (*p == '\n')
                p++;
        }
    }
    return lines;
}

void _ui_drawDivider(int16_t y, int16_t x0, int16_t x1)
{
    if (x1 < x0)
        return;
    point_t p = { x0, y };
    gfx_drawRect(p, (uint16_t)(x1 - x0 + 1), 1, UI_COLOR_HAIRLINE, true);
}

void _ui_drawTopBar(void)
{
    point_t origin = { 0, 0 };
    gfx_drawRect(origin, UI_SCREEN_W, UI_TOPBAR_H, UI_COLOR_SURFACE, true);
    _ui_drawDivider(UI_TOPBAR_H, 0, UI_SCREEN_W - 1);
}

void _ui_drawHeader(const char *title, uint16_t index, uint16_t count)
{
#if CONFIG_SCREEN_HEIGHT > 127
    const fontSize_t titleFont = FONT_SIZE_8PT;
    const fontSize_t countFont = FONT_SIZE_6PT;
#else
    const fontSize_t titleFont = FONT_SIZE_6PT;
    const fontSize_t countFont = FONT_SIZE_5PT;
#endif
    char counter[12] = "";
    char name[40];
    uint16_t countW = 0;

    gfx_clearScreen();
    _ui_drawTopBar();

    if (count > 1) {
        snprintf(counter, sizeof(counter), "%u/%u",
                 (unsigned)((index < count) ? index + 1 : count),
                 (unsigned)count);
        countW = _ui_textWidth(countFont, counter);
        point_t cp = { (int16_t)(UI_SCREEN_W - UI_MARGIN - countW),
                       UI_TOPBAR_BASE };
        gfx_printBuffer(cp, countFont, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_3,
                        counter);
    }

    if (title == NULL || title[0] == '\0')
        return;
    snprintf(name, sizeof(name), "%s", title);
    uint16_t maxW = UI_SCREEN_W - 2 * UI_MARGIN
                  - ((countW > 0) ? countW + UI_GAP * 2 : 0);
    uint16_t titleW = _ui_fitText(name, titleFont, maxW);
    point_t tp = { UI_MARGIN, UI_TOPBAR_BASE };
    gfx_printBuffer(tp, titleFont, TEXT_ALIGN_LEFT, UI_COLOR_TEXT, name);

    // The title underlined in the accent, on the hairline
#ifdef CONFIG_PIX_FMT_RGB565
    if (titleW > 1) {
        point_t up = { UI_MARGIN, UI_TOPBAR_H };
        gfx_drawRect(up, (uint16_t)(titleW - 1), 1, UI_COLOR_ACCENT, true);
    }
#else
    (void)titleW;
#endif
}

color_t _ui_drawListRow(int16_t top, bool selected, bool editing,
                        bool scrollbar)
{
    return _ui_drawListRowH(top, UI_ROW_H, selected, editing, scrollbar);
}

color_t _ui_drawListRowH(int16_t top, uint16_t height, bool selected,
                         bool editing, bool scrollbar)
{
    if (!selected)
        return UI_COLOR_TEXT;

    const int16_t x0 = (UI_ROW_H > 12) ? 2 : 0;
    int16_t right = UI_SCREEN_W - x0 - (scrollbar ? UI_SCROLLBAR_W : 0);
    uint16_t w = (uint16_t)(right - x0);
    point_t p = { x0, top };
    uint16_t h = height;
    if (height > 12) {
        if (editing) {
            p.y = top;
            h = height;
        } else {
            p.y = (int16_t)(top + 1);
            h = (uint16_t)(height - 2);
        }
    }

#ifdef CONFIG_PIX_FMT_RGB565
    if (editing) {
        gfx_drawRoundRect(p, w, h, UI_RADIUS, _ui_tint(UI_COLOR_WARN, 36),
                          true);
        gfx_drawRoundRect(p, w, h, UI_RADIUS, UI_COLOR_WARN, false);
        return UI_COLOR_TEXT;
    }
    gfx_drawRoundRect(p, w, h, UI_RADIUS, UI_COLOR_SEL, true);
    // The accent rail, inset from the rounded corners
    point_t rail = { x0, (int16_t)(p.y + 3) };
    gfx_drawRect(rail, UI_RAIL_W, (uint16_t)(h - 6), UI_COLOR_ACCENT, true);
    return UI_COLOR_TEXT;
#else
    if (editing) {
        gfx_drawRect(p, w, h, color_white, false);
        return color_white;
    }
    gfx_drawRect(p, w, h, color_white, true);
    return color_black;
#endif
}

void _ui_drawListItem(int16_t top, char *label, const char *value,
                      bool selected, bool editing, bool scrollbar)
{
    const fontSize_t font = layout.menu_font;
    color_t ink = _ui_drawListRow(top, selected, editing, scrollbar);
#ifdef CONFIG_PIX_FMT_RGB565
    color_t valueInk = !selected ? UI_COLOR_TEXT_2
                     : editing   ? UI_COLOR_WARN
                                 : UI_COLOR_ACCENT;
#else
    color_t valueInk = ink;
#endif
    int16_t left = UI_MARGIN + ((UI_ROW_H > 12) ? 2 : 0);
    int16_t right = UI_SCREEN_W - UI_MARGIN
                  - (scrollbar ? UI_SCROLLBAR_W : 0);
    int16_t baseline = (int16_t)(top + UI_ROW_BASELINE);
    uint16_t avail = (uint16_t)(right - left);

    if (value == NULL || value[0] == '\0') {
        _ui_fitText(label, font, avail);
        point_t p = { left, baseline };
        gfx_printBuffer(p, font, TEXT_ALIGN_LEFT, ink, label);
        return;
    }

    fontSize_t valueFont = font;
    uint16_t labelW = _ui_textWidth(font, label);
    uint16_t valueW = _ui_textWidth(valueFont, value);
    if (labelW + UI_GAP + valueW > avail && valueFont > FONT_SIZE_6PT) {
        valueFont = (fontSize_t)(valueFont - 1);
        valueW = _ui_textWidth(valueFont, value);
    }
    if (valueW > avail)
        valueW = avail;
    if (labelW + UI_GAP + valueW > avail) {
        uint16_t room = (avail > valueW + UI_GAP)
                      ? (uint16_t)(avail - valueW - UI_GAP) : 0;
        _ui_fitText(label, font, room);
    }

    point_t lp = { left, baseline };
    gfx_printBuffer(lp, font, TEXT_ALIGN_LEFT, ink, label);
    point_t vp = { (int16_t)(right - valueW), baseline };
    gfx_printBufferClipped(vp, valueFont, TEXT_ALIGN_LEFT, valueInk, value,
                           (uint16_t)right, 0, UI_SCREEN_H - 1);
}

void _ui_drawScrollbar(uint16_t first, uint16_t visible, uint16_t total,
                       int16_t bottom)
{
    if (visible == 0 || total <= visible)
        return;

    const int16_t x = UI_SCREEN_W - 3;
    int16_t trackY = UI_LIST_Y + 1;
    int16_t trackH = (int16_t)(bottom - 2 - trackY);
    if (trackH < 8)
        return;

    point_t tp = { x, trackY };
    gfx_drawRoundRect(tp, 2, (uint16_t)trackH, 1, UI_COLOR_TRACK, true);

    int16_t thumbH = (int16_t)((int32_t)trackH * visible / total);
    if (thumbH < 6)
        thumbH = 6;
    if (thumbH > trackH)
        thumbH = trackH;
    uint16_t maxFirst = (uint16_t)(total - visible);
    if (first > maxFirst)
        first = maxFirst;
    int16_t thumbY = (int16_t)(trackY
                   + (int32_t)(trackH - thumbH) * first / maxFirst);
    point_t bp = { x, thumbY };
    gfx_drawRoundRect(bp, 2, (uint16_t)thumbH, 1, UI_COLOR_TEXT_3, true);
}

void _ui_drawHintBar(const char *left, const char *center, const char *right)
{
#if CONFIG_SCREEN_HEIGHT > 127
    const fontSize_t font = FONT_SIZE_6PT;
#else
    const fontSize_t font = FONT_SIZE_5PT;
#endif
    point_t bar = { 0, UI_HINTBAR_Y };
    gfx_drawRect(bar, UI_SCREEN_W, UI_HINTBAR_H, UI_COLOR_SURFACE, true);
    _ui_drawDivider(UI_HINTBAR_Y, 0, UI_SCREEN_W - 1);

    int16_t baseline = UI_SCREEN_H - 3;
    if (left != NULL && left[0] != '\0') {
        point_t p = { UI_MARGIN, baseline };
        gfx_printBuffer(p, font, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_2, left);
    }
    if (center != NULL && center[0] != '\0') {
        uint16_t w = _ui_textWidth(font, center);
        point_t p = { (int16_t)((UI_SCREEN_W - w) / 2), baseline };
        gfx_printBuffer(p, font, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_2, center);
    }
    if (right != NULL && right[0] != '\0') {
        uint16_t w = _ui_textWidth(font, right);
        point_t p = { (int16_t)(UI_SCREEN_W - UI_MARGIN - w), baseline };
        gfx_printBuffer(p, font, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_2, right);
    }
}

uint16_t _ui_pillHeight(fontSize_t font)
{
    return (uint16_t)(gfx_getCapHeight(font) + 4);
}

uint16_t _ui_pillWidth(fontSize_t font, const char *text)
{
    uint16_t h = _ui_pillHeight(font);
    uint16_t pad = (uint16_t)(h / 3 + 1);
    return (uint16_t)(_ui_textWidth(font, text) + 2 * pad - 1);
}

uint16_t _ui_drawPill(point_t pos, fontSize_t font, const char *text,
                      color_t ink, color_t fill, bool outline)
{
    uint16_t h = _ui_pillHeight(font);
    uint16_t pad = (uint16_t)(h / 3 + 1);
    uint16_t w = _ui_pillWidth(font, text);
    uint8_t radius = (uint8_t)((h >= 8) ? (h / 2 - 2) : 1);

    if (outline)
        gfx_drawRoundRect(pos, w, h, radius, ink, false);
    else
        gfx_drawRoundRect(pos, w, h, radius, fill, true);

    // TomThumb stands above its baseline, the others on it
    uint8_t cap = gfx_getCapHeight(font);
    int16_t baseline = (int16_t)(pos.y + 2 + cap - ((font == FONT_SIZE_5PT)
                                                    ? 0 : 1));
    point_t tp = { (int16_t)(pos.x + pad), baseline };
    gfx_printBuffer(tp, font, TEXT_ALIGN_LEFT, ink, text);
    return w;
}

uint16_t _ui_drawBadge(point_t pos, const char *text, uint8_t kind)
{
#if CONFIG_SCREEN_HEIGHT > 127
    const fontSize_t font = FONT_SIZE_6PT;
#else
    const fontSize_t font = FONT_SIZE_5PT;
#endif
    color_t ink;

    switch (kind) {
        case UI_BADGE_ACCENT:
            ink = UI_COLOR_ACCENT;
            break;
        case UI_BADGE_RX:
            ink = UI_COLOR_RX;
            break;
        case UI_BADGE_TX:
            ink = UI_COLOR_TX;
            break;
        case UI_BADGE_WARN:
            ink = UI_COLOR_WARN;
            break;
        case UI_BADGE_BRAND:
            ink = UI_COLOR_BRAND;
            break;
        case UI_BADGE_SOLID:
#ifdef CONFIG_PIX_FMT_RGB565
            return _ui_drawPill(pos, font, text, UI_COLOR_BG,
                                UI_COLOR_ACCENT, false);
#else
            return _ui_drawPill(pos, font, text, color_black, color_white,
                                false);
#endif
        default:
#ifdef CONFIG_PIX_FMT_RGB565
            return _ui_drawPill(pos, font, text, UI_COLOR_TEXT_2,
                                UI_COLOR_SURFACE_2, false);
#else
            return _ui_drawPill(pos, font, text, color_white, color_black,
                                true);
#endif
    }
#ifdef CONFIG_PIX_FMT_RGB565
    return _ui_drawPill(pos, font, text, ink, _ui_tint(ink, 48), false);
#else
    return _ui_drawPill(pos, font, text, ink, color_black, true);
#endif
}

uint16_t _ui_drawBadgeRight(int16_t right, int16_t top, const char *text,
                            uint8_t kind)
{
#if CONFIG_SCREEN_HEIGHT > 127
    const fontSize_t font = FONT_SIZE_6PT;
#else
    const fontSize_t font = FONT_SIZE_5PT;
#endif
    uint16_t w = _ui_pillWidth(font, text);
    point_t p = { (int16_t)(right - w), top };
    _ui_drawBadge(p, text, kind);
    return (uint16_t)p.x;
}

void _ui_drawMeter(point_t pos, uint16_t width, uint16_t height,
                   uint16_t value, uint16_t max, color_t fill,
                   uint8_t segment)
{
    if (width == 0 || height == 0)
        return;
    uint8_t radius = (height >= 4) ? 1 : 0;
#ifdef CONFIG_PIX_FMT_RGB565
    gfx_drawRoundRect(pos, width, height, radius, UI_COLOR_TRACK, true);
#else
    gfx_drawRect(pos, width, height, color_white, false);
#endif
    if (max == 0 || value == 0)
        return;
    uint16_t fw = (value >= max) ? width
                : (uint16_t)(((uint32_t)width * value + max / 2) / max);
    if (fw == 0)
        fw = 1;
    if (segment == 0) {
        gfx_drawRoundRect(pos, fw, height, radius, fill, true);
        return;
    }
    for (uint16_t x = 0; x < fw; x += (uint16_t)(segment + 1)) {
        uint16_t sw = (uint16_t)((fw - x < segment) ? fw - x : segment);
        point_t s = { (int16_t)(pos.x + x), pos.y };
        gfx_drawRect(s, sw, height, fill, true);
    }
}

void _ui_drawMeterTick(point_t pos, uint16_t width, uint16_t height,
                       uint16_t value, uint16_t max, color_t color)
{
    if (max == 0 || width == 0)
        return;
    if (value > max)
        value = max;
    int16_t x = (int16_t)(pos.x + ((uint32_t)(width - 1) * value) / max);
    point_t p = { x, (int16_t)(pos.y - 1) };
    gfx_drawRect(p, 1, (uint16_t)(height + 2), color, true);
}

void _ui_drawLabeledMeter(int16_t top, const char *label, uint16_t value,
                          uint16_t max, color_t fill)
{
    const int16_t meterX = 24;
    if (label != NULL && label[0] != '\0') {
        point_t lp = { UI_MARGIN, (int16_t)(top + 7) };
        gfx_printBuffer(lp, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_3,
                        label);
    }
    point_t mp = { meterX, (int16_t)(top + 2) };
    _ui_drawMeter(mp, (uint16_t)(UI_SCREEN_W - UI_MARGIN - meterX), 5, value,
                  max, fill, 3);
}

void _ui_drawCard(point_t pos, uint16_t width, uint16_t height)
{
    gfx_drawRoundRect(pos, width, height, UI_RADIUS, UI_COLOR_SURFACE, true);
    gfx_drawRoundRect(pos, width, height, UI_RADIUS, UI_COLOR_HAIRLINE, false);
}

void _ui_dimScreen(void)
{
#ifdef CONFIG_PIX_FMT_RGB565
    color_t veil = UI_COLOR_BG;
    veil.alpha = 176;
    point_t origin = { 0, 0 };
    gfx_drawRect(origin, UI_SCREEN_W, UI_SCREEN_H, veil, true);
#endif
}

void _ui_drawDialog(const char *title, const char *msg, uint8_t kind)
{
#if CONFIG_SCREEN_HEIGHT > 127
    const fontSize_t titleFont = FONT_SIZE_8PT;
    const fontSize_t msgFont = FONT_SIZE_6PT;
    const int16_t margin = 6, pad = 9, msgH = 13, titleH = 15;
    const int16_t titleCap = 11, msgCap = 8;
#else
    const fontSize_t titleFont = FONT_SIZE_6PT;
    const fontSize_t msgFont = FONT_SIZE_5PT;
    const int16_t margin = 2, pad = 3, msgH = 7, titleH = 9;
    const int16_t titleCap = 8, msgCap = 6;
#endif
    color_t titleInk;
    switch (kind) {
        case UI_BADGE_RX:
            titleInk = UI_COLOR_RX;
            break;
        case UI_BADGE_TX:
            titleInk = UI_COLOR_TX;
            break;
        case UI_BADGE_WARN:
            titleInk = UI_COLOR_WARN;
            break;
        case UI_BADGE_BRAND:
            titleInk = UI_COLOR_BRAND;
            break;
        case UI_BADGE_NEUTRAL:
            titleInk = UI_COLOR_TEXT;
            break;
        default:
            titleInk = UI_COLOR_ACCENT;
            break;
    }

    const int16_t x = margin;
    const int16_t w = UI_SCREEN_W - 2 * margin;
    const int16_t textX = (int16_t)(x + pad);
    const uint16_t textW = (uint16_t)(w - 2 * pad);
    point_t none = { 0, 0 };

    // Lines of each part, the card as tall as they need (up to the screen)
    uint8_t tLines = _ui_printWrapped(none, titleFont, titleInk, title, textW,
                                      (uint8_t)titleH, 2, false);
    int16_t room = (int16_t)(UI_SCREEN_H - 2 * margin - 2 * pad
                   - (tLines > 0 ? (tLines - 1) * titleH + titleCap + 6 : 0));
    uint8_t mMax = (room >= msgCap) ? (uint8_t)((room - msgCap) / msgH + 1)
                                    : 0;
    uint8_t mLines = _ui_printWrapped(none, msgFont, UI_COLOR_TEXT_2, msg,
                                      textW, (uint8_t)msgH, mMax, false);
    int16_t h = (int16_t)(2 * pad);
    if (tLines > 0)
        h += (int16_t)((tLines - 1) * titleH + titleCap);
    if (tLines > 0 && mLines > 0)
        h += 6;
    if (mLines > 0)
        h += (int16_t)((mLines - 1) * msgH + msgCap + 2);
    int16_t y = (int16_t)((UI_SCREEN_H - h) / 2);

    _ui_dimScreen();
    point_t card = { x, y };
    _ui_drawCard(card, (uint16_t)w, (uint16_t)h);
#ifdef CONFIG_PIX_FMT_RGB565
    // A short rule of the dialog's colour on the card's top edge
    point_t rule = { textX, y };
    gfx_drawRect(rule, 16, 2, titleInk, true);
#endif

    int16_t cursor = (int16_t)(y + pad);
    if (tLines > 0) {
        point_t tp = { textX, (int16_t)(cursor + titleCap - 1) };
        _ui_printWrapped(tp, titleFont, titleInk, title, textW,
                         (uint8_t)titleH, tLines, true);
        cursor += (int16_t)((tLines - 1) * titleH + titleCap + 6);
    }
    if (mLines > 0) {
        point_t mp = { textX, (int16_t)(cursor + msgCap - 1) };
        _ui_printWrapped(mp, msgFont, UI_COLOR_TEXT_2, msg, textW,
                         (uint8_t)msgH, mLines, true);
    }
}

layout_t layout;
state_t last_state;
bool macro_latched;
static ui_state_t ui_state;
static bool macro_menu = false;
static bool layout_ready = false;
static bool redraw_needed = true;

static bool standby = false;
static bool dimmed = false;
static long long last_event_tick = 0;

// UI event queue
static uint8_t evQueue_rdPos;
static uint8_t evQueue_wrPos;
static event_t evQueue[MAX_NUM_EVENTS];

/* Shared non-blocking status toast (UI thread) */
static char toastMsg[32];
static long long toastUntil = 0;
static uint8_t toastKind = UI_TOAST_INFO;

void ui_toast(const char *msg, uint16_t ms, uint8_t kind)
{
    if((msg == NULL) || (msg[0] == '\0'))
    {
        toastUntil = 0;
        toastMsg[0] = '\0';
        return;
    }
    snprintf(toastMsg, sizeof(toastMsg), "%s", msg);
    toastKind = kind;
    toastUntil = getTick() + (long long)ms;
    redraw_needed = true;
}

static void _ui_drawToast(void)
{
    if((toastMsg[0] == '\0') || (getTick() >= toastUntil))
        return;

    // A snackbar docked at the foot: covers the meters or hint bar under it,
    // its kind as a coloured rail and top edge
    color_t ink;
    switch(toastKind)
    {
        case UI_TOAST_OK:
            ink = UI_COLOR_RX;
            break;
        case UI_TOAST_WARN:
            ink = UI_COLOR_WARN;
            break;
        case UI_TOAST_ERR:
            ink = UI_COLOR_TX;
            break;
        default:
            ink = UI_COLOR_ACCENT;
            break;
    }
#if CONFIG_SCREEN_HEIGHT > 127
    const fontSize_t font = FONT_SIZE_6PT;
    const int16_t h = 18, pad = 10;
#else
    const fontSize_t font = FONT_SIZE_5PT;
    const int16_t h = 10, pad = 4;
#endif
    char msg[sizeof(toastMsg)];
    snprintf(msg, sizeof(msg), "%s", toastMsg);
    uint16_t tw = _ui_fitText(msg, font, (uint16_t)(UI_SCREEN_W - 2 * pad));
    point_t box = { 0, (int16_t)(UI_SCREEN_H - h) };
#ifdef CONFIG_PIX_FMT_RGB565
    gfx_drawRect(box, UI_SCREEN_W, (uint16_t)h,
                 gfx_blend(ink, UI_COLOR_SURFACE, 30), true);
    gfx_drawRect(box, UI_SCREEN_W, 1, gfx_blend(ink, UI_COLOR_SURFACE, 170),
                 true);
    point_t rail = { 0, (int16_t)(box.y + 1) };
    gfx_drawRect(rail, 3, (uint16_t)(h - 1), ink, true);
#else
    gfx_drawRect(box, UI_SCREEN_W, (uint16_t)h, UI_COLOR_BG, true);
    gfx_drawRect(box, UI_SCREEN_W, 1, UI_COLOR_HAIRLINE, true);
    (void)ink;
#endif
    uint8_t cap = gfx_getCapHeight(font);
    point_t txt = { (int16_t)((UI_SCREEN_W - tw) / 2),
                    (int16_t)(box.y + 1 + (h - 1 - cap) / 2 + cap
                              - ((font == FONT_SIZE_5PT) ? 0 : 1)) };
    gfx_printBuffer(txt, font, TEXT_ALIGN_LEFT, UI_COLOR_TEXT, msg);
}
/* Key-beep stop timer (20 ms 1200 Hz via platform_beepStart) */
static long long keyBeepStopTick = 0;

/* Track screen on fresh keydown to drop stale long_press/repeat (UI-04) */
static uint8_t keyDownScreen = 0;

/* External APRS start/stop request (ui_requestAprs) */
static volatile int8_t requestedAprs = -1;

void ui_requestAprs(bool on)
{
    requestedAprs = on ? 1 : 0;
    ui_pushEvent(EVENT_STATUS, 0);
}


static void _ui_calculateLayout(layout_t *layout)
{
    // Horizontal line height
    static const uint16_t hline_h = 1;
    // Compensate for fonts printing below the start position
    static const uint16_t text_v_offset = 1;

    // Calculate UI layout depending on vertical resolution
    // Tytera MD380, MD-UV380
    #if CONFIG_SCREEN_HEIGHT > 127

    // Height and padding shown in diagram at beginning of file
    static const uint16_t top_h = 16;
    static const uint16_t top_pad = 4;
    static const uint16_t line1_h = 20;
    static const uint16_t line2_h = 20;
    static const uint16_t line3_h = 20;
    static const uint16_t line3_large_h = 40;
    static const uint16_t line4_h = 20;
    static const uint16_t menu_h = 16;
    static const uint16_t bottom_h = 23;
    static const uint16_t bottom_pad = top_pad;
    static const uint16_t status_v_pad = 2;
    static const uint16_t small_line_v_pad = 2;
    static const uint16_t big_line_v_pad = 6;
    static const uint16_t horizontal_pad = 4;

    // Top bar font: 8 pt
    static const fontSize_t   top_font = FONT_SIZE_8PT;
    static const symbolSize_t top_symbol_size = SYMBOLS_SIZE_8PT;
    // Text line font: 8 pt
    static const fontSize_t line1_font = FONT_SIZE_8PT;
    static const symbolSize_t line1_symbol_size = SYMBOLS_SIZE_8PT;
    static const fontSize_t line2_font = FONT_SIZE_8PT;
    static const symbolSize_t line2_symbol_size = SYMBOLS_SIZE_8PT;
    static const fontSize_t line3_font = FONT_SIZE_8PT;
    static const symbolSize_t line3_symbol_size = SYMBOLS_SIZE_8PT;
    static const fontSize_t line4_font = FONT_SIZE_8PT;
    static const symbolSize_t line4_symbol_size = SYMBOLS_SIZE_8PT;
    // Message font
    const fontSize_t message_font = FONT_SIZE_6PT;
    // Frequency line font: 16 pt
    static const fontSize_t line3_large_font = FONT_SIZE_16PT;
    // Bottom bar font: 8 pt
    static const fontSize_t bottom_font = FONT_SIZE_8PT;
    // TimeDate/Frequency input font
    static const fontSize_t input_font = FONT_SIZE_12PT;
    // Menu font
    static const fontSize_t menu_font = FONT_SIZE_8PT;

    // Radioddity GD-77
    #elif CONFIG_SCREEN_HEIGHT > 63

    // Height and padding shown in diagram at beginning of file
    static const uint16_t top_h = 11;
    static const uint16_t top_pad = 1;
    static const uint16_t line1_h = 10;
    static const uint16_t line2_h = 10;
    static const uint16_t line3_h = 10;
    static const uint16_t line3_large_h = 16;
    static const uint16_t line4_h = 10;
    static const uint16_t menu_h = 10;
    static const uint16_t bottom_h = 15;
    static const uint16_t bottom_pad = 0;
    static const uint16_t status_v_pad = 1;
    static const uint16_t small_line_v_pad = 1;
    static const uint16_t big_line_v_pad = 0;
    static const uint16_t horizontal_pad = 4;

    // Top bar font: 6 pt
    static const fontSize_t   top_font = FONT_SIZE_6PT;
    static const symbolSize_t top_symbol_size = SYMBOLS_SIZE_6PT;
    // Middle line fonts: 5, 8, 8 pt
    static const fontSize_t line1_font = FONT_SIZE_6PT;
    static const symbolSize_t line1_symbol_size = SYMBOLS_SIZE_6PT;
    static const fontSize_t line2_font = FONT_SIZE_6PT;
    static const symbolSize_t line2_symbol_size = SYMBOLS_SIZE_6PT;
    static const fontSize_t line3_font = FONT_SIZE_6PT;
    static const symbolSize_t line3_symbol_size = SYMBOLS_SIZE_6PT;
    static const fontSize_t line3_large_font = FONT_SIZE_10PT;
    static const fontSize_t line4_font = FONT_SIZE_6PT;
    static const symbolSize_t line4_symbol_size = SYMBOLS_SIZE_6PT;
    // Message font
    const fontSize_t message_font = FONT_SIZE_6PT;
    // Bottom bar font: 6 pt
    static const fontSize_t bottom_font = FONT_SIZE_6PT;
    // TimeDate/Frequency input font
    static const fontSize_t input_font = FONT_SIZE_8PT;
    // Menu font
    static const fontSize_t menu_font = FONT_SIZE_6PT;

    // Radioddity RD-5R
    #elif CONFIG_SCREEN_HEIGHT > 47

    // Height and padding shown in diagram at beginning of file
    static const uint16_t top_h = 11;
    static const uint16_t top_pad = 1;
    static const uint16_t line1_h = 0;
    static const uint16_t line2_h = 10;
    static const uint16_t line3_h = 10;
    static const uint16_t line3_large_h = 18;
    static const uint16_t line4_h = 10;
    static const uint16_t menu_h = 10;
    static const uint16_t bottom_h = 0;
    static const uint16_t bottom_pad = 0;
    static const uint16_t status_v_pad = 1;
    static const uint16_t small_line_v_pad = 1;
    static const uint16_t big_line_v_pad = 0;
    static const uint16_t horizontal_pad = 4;

    // Top bar font: 6 pt
    static const fontSize_t   top_font = FONT_SIZE_6PT;
    static const symbolSize_t top_symbol_size = SYMBOLS_SIZE_6PT;
    // Middle line fonts: 16, 16
    static const fontSize_t line2_font = FONT_SIZE_6PT;
    static const fontSize_t line3_font = FONT_SIZE_6PT;
    static const fontSize_t line4_font = FONT_SIZE_6PT;
    static const fontSize_t line3_large_font = FONT_SIZE_12PT;
    // TimeDate/Frequency input font
    static const fontSize_t input_font = FONT_SIZE_8PT;
    // Menu font
    static const fontSize_t menu_font = FONT_SIZE_6PT;
    // Message font
    const fontSize_t message_font = FONT_SIZE_6PT;
    // Not present on this resolution
    static const fontSize_t line1_font = 0;
    static const fontSize_t bottom_font = 0;

    #else
    #error Unsupported vertical resolution!
    #endif

    // Calculate printing positions
    static const uint16_t top_pos   = top_h - status_v_pad - text_v_offset;
    static const uint16_t line1_pos = top_h + top_pad + line1_h - small_line_v_pad - text_v_offset;
    static const uint16_t line2_pos = top_h + top_pad + line1_h + line2_h - small_line_v_pad - text_v_offset;
    static const uint16_t line3_pos = top_h + top_pad + line1_h + line2_h + line3_h - small_line_v_pad - text_v_offset;
    static const uint16_t line4_pos = top_h + top_pad + line1_h + line2_h + line3_h + line4_h - small_line_v_pad - text_v_offset;
    static const uint16_t line3_large_pos = top_h + top_pad + line1_h + line2_h + line3_large_h - big_line_v_pad - text_v_offset;
    static const uint16_t bottom_pos = CONFIG_SCREEN_HEIGHT - bottom_pad - status_v_pad - text_v_offset;

    layout_t new_layout =
    {
        hline_h,
        top_h,
        line1_h,
        line2_h,
        line3_h,
        line3_large_h,
        line4_h,
        menu_h,
        bottom_h,
        bottom_pad,
        status_v_pad,
        horizontal_pad,
        text_v_offset,
        {horizontal_pad, top_pos},
        {horizontal_pad, line1_pos},
        {horizontal_pad, line2_pos},
        {horizontal_pad, line3_pos},
        {horizontal_pad, line3_large_pos},
        {horizontal_pad, line4_pos},
        {horizontal_pad, bottom_pos},
        top_font,
        top_symbol_size,
        line1_font,
        line1_symbol_size,
        line2_font,
        line2_symbol_size,
        line3_font,
        line3_symbol_size,
        line3_large_font,
        line4_font,
        line4_symbol_size,
        bottom_font,
        input_font,
        menu_font,
        message_font
    };

    memcpy(layout, &new_layout, sizeof(layout_t));
}

#if CONFIG_SCREEN_HEIGHT > 127
/** Print a line centred on the screen, cut short with ".." if too long. */
static void _ui_printCentered(int16_t baseline, fontSize_t font, color_t ink,
                              const char *text)
{
    char buf[48];
    snprintf(buf, sizeof(buf), "%s", text);
    uint16_t w = _ui_fitText(buf, font, UI_SCREEN_W - 2 * UI_MARGIN);
    point_t p = { (int16_t)((UI_SCREEN_W - w) / 2), baseline };
    gfx_printBuffer(p, font, TEXT_ALIGN_LEFT, ink, buf);
}
#endif

static void _ui_drawLowBatteryScreen()
{
    gfx_clearScreen();
#if CONFIG_SCREEN_HEIGHT > 127
    // A large battery, nearly empty: 2 px rounded outline, tip, red charge
    const uint16_t bw = 52, bh = 26;
    point_t bat = { (int16_t)((UI_SCREEN_W - bw - 3) / 2), 24 };
    gfx_drawRoundRect(bat, bw, bh, 4, UI_COLOR_TEXT_2, true);
    point_t in = { (int16_t)(bat.x + 2), (int16_t)(bat.y + 2) };
    gfx_drawRoundRect(in, bw - 4, bh - 4, 2, UI_COLOR_BG, true);
    point_t tip = { (int16_t)(bat.x + bw + 1), (int16_t)(bat.y + bh / 2 - 5) };
    gfx_drawRoundRect(tip, 3, 10, 1, UI_COLOR_TEXT_2, true);
    point_t charge = { (int16_t)(bat.x + 5), (int16_t)(bat.y + 5) };
    gfx_drawRoundRect(charge, 6, bh - 10, 1, UI_COLOR_TX, true);
    _ui_printCentered(78, FONT_SIZE_8PT, UI_COLOR_TX, "Low battery");
    _ui_printCentered(96, FONT_SIZE_6PT, UI_COLOR_TEXT_2,
                      currentLanguage->forEmergencyUse);
    _ui_drawHintBar(NULL, currentLanguage->pressAnyButton, NULL);
#else
    uint16_t bat_width = CONFIG_SCREEN_WIDTH / 2;
    uint16_t bat_height = CONFIG_SCREEN_HEIGHT / 3;
    point_t bat_pos = {CONFIG_SCREEN_WIDTH / 4, CONFIG_SCREEN_HEIGHT / 8};
    gfx_drawBattery(bat_pos, bat_width, bat_height, 10);
    point_t text_pos_0 = {0, CONFIG_SCREEN_HEIGHT / 2 + 6};
    point_t text_pos_1 = {0, CONFIG_SCREEN_HEIGHT * 2 / 3 + 4};
    point_t text_pos_2 = {0, CONFIG_SCREEN_HEIGHT * 2 / 3 + 18};

    gfx_print(text_pos_0, FONT_SIZE_8PT, TEXT_ALIGN_CENTER, UI_COLOR_TX,
              "LOW BATTERY");
    gfx_print(text_pos_1, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_TEXT,
              currentLanguage->forEmergencyUse);
    gfx_print(text_pos_2, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, UI_COLOR_TEXT_2,
              currentLanguage->pressAnyButton);
#endif
}
static freq_t _ui_freq_add_digit(freq_t freq, uint8_t pos, uint8_t number)
{
    freq_t coefficient = 100;
    for(uint8_t i=0; i < FREQ_DIGITS - pos; i++)
    {
        coefficient *= 10;
    }
    return freq += number * coefficient;
}

#ifdef CONFIG_RTC
static void _ui_timedate_add_digit(datetime_t *timedate, uint8_t pos,
                                   uint8_t number)
{
    vp_flush();
    vp_queueInteger(number);
    if (pos == 2 || pos == 4)
        vp_queuePrompt(PROMPT_SLASH);
    // just indicates separation of date and time.
    if (pos==6) // start of time.
        vp_queueString("hh:mm", vpAnnounceCommonSymbols|vpAnnounceLessCommonSymbols);
    if (pos == 8)
        vp_queuePrompt(PROMPT_COLON);
    vp_play();

    switch(pos)
    {
        // Set date
        case 1:
            timedate->date += number * 10;
            break;
        case 2:
            timedate->date += number;
            break;
        // Set month
        case 3:
            timedate->month += number * 10;
            break;
        case 4:
            timedate->month += number;
            break;
        // Set year
        case 5:
            timedate->year += number * 10;
            break;
        case 6:
            timedate->year += number;
            break;
        // Set hour
        case 7:
            timedate->hour += number * 10;
            break;
        case 8:
            timedate->hour += number;
            break;
        // Set minute
        case 9:
            timedate->minute += number * 10;
            break;
        case 10:
            timedate->minute += number;
            break;
    }
}
#endif

static bool _ui_freq_check_limits(freq_t freq)
{
    // The airband lies inside the C62's VHF range, but is receive only
    if(airband_isAm(freq))
        return false;

    bool valid = false;
    const hwInfo_t* hwinfo = platform_getHwInfo();
    if(hwinfo->vhf_band)
    {
        // hwInfo_t frequencies are in MHz
        if(freq >= (hwinfo->vhf_minFreq * 1000000) &&
           freq <= (hwinfo->vhf_maxFreq * 1000000))
        valid = true;
    }
    if(hwinfo->uhf_band)
    {
        // hwInfo_t frequencies are in MHz
        if(freq >= (hwinfo->uhf_minFreq * 1000000) &&
           freq <= (hwinfo->uhf_maxFreq * 1000000))
        valid = true;
    }
    return valid;
}

static bool _ui_freq_check_rx_limits(freq_t freq)
{
    if(_ui_freq_check_limits(freq))
        return true;
#if defined(TARGET_C62) || defined(PLATFORM_LINUX)
    // BK4819 wideband RX (e.g. 380-400 MHz TETRA, Fast Copy RX-only)
    if((freq >= 18000000u) && (freq <= 1300000000u))
        return true;
#endif
    return false;
}

/**
 * A frequency the VFO and the scans tune: the transmit bands and the airband
 * (core/airband.h, receive only).
 */
static bool _ui_freq_check_vfo(freq_t freq)
{
    return _ui_freq_check_limits(freq) || airband_isAm(freq);
}

/**
 * The transmit frequency of the VFO moved to rx: with the shift it had, but
 * simplex into and out of the airband, so no shift is made up there.
 */
static freq_t _ui_vfoTx(freq_t rx)
{
    if(airband_isAm(rx) || airband_isAm(state.channel.rx_frequency))
        return rx;
    return rx + (state.channel.tx_frequency - state.channel.rx_frequency);
}

/** @return true if the VFO may go to rx, transmitting on tx */
static bool _ui_vfoPairValid(freq_t rx, freq_t tx)
{
    if(airband_isAm(rx))
        return tx == rx;
    return _ui_freq_check_limits(rx) && _ui_freq_check_limits(tx);
}

bool _ui_channel_valid(const channel_t *channel)
{
    if(channel->rx_only || (channel->mode == OPMODE_TETRA)
       || airband_isAm(channel->rx_frequency))
        return _ui_freq_check_rx_limits(channel->rx_frequency);

    return _ui_freq_check_limits(channel->rx_frequency)
        && _ui_freq_check_limits(channel->tx_frequency);
}

/**
 * Set ch->rx_only consistently for a VFO channel from its mode and RX
 * frequency (airband, out-of-TX-band, TETRA, D-STAR without TX, P25 site).
 */
static void _ui_updateVfoRxOnly(channel_t *ch)
{
    bool rxOnly = airband_isAm(ch->rx_frequency)
               || !_ui_freq_check_limits(ch->rx_frequency)
               || (ch->mode == OPMODE_TETRA);
#ifdef CONFIG_DSTAR
#ifndef CONFIG_DSTAR_TX
    if(ch->mode == OPMODE_DSTAR)
        rxOnly = true;
#endif
#endif
#ifdef CONFIG_P25
    if((ch->mode == OPMODE_P25)
       && ((ch->p25.flags & CHLIST_P25_CH_SITE) != 0))
        rxOnly = true;
#endif
    ch->rx_only = rxOnly ? 1 : 0;
}

static bool _ui_drawDarkOverlay()
{
    // A heavy veil of the background: what is under it only just shows
    point_t origin = {0, 0};
#ifdef CONFIG_PIX_FMT_RGB565
    color_t veil = UI_COLOR_BG;
    veil.alpha = 226;
    gfx_drawRect(origin, CONFIG_SCREEN_WIDTH, CONFIG_SCREEN_HEIGHT, veil, true);
#else
    gfx_drawRect(origin, CONFIG_SCREEN_WIDTH, CONFIG_SCREEN_HEIGHT,
                 UI_COLOR_BG, true);
#endif
    return true;
}
#ifdef CONFIG_CHEDITS
/* The memory channel loaded, as loaded, to see it changed; -1 when what is in
 * use is not a stored channel (the VFO, or one put in another mode) */
static int32_t editedIndex = -1;
static channel_t editedChannel;
#endif

#ifdef CONFIG_MEMCH
int32_t _ui_zoneBase(void);
#endif

/**
 * The channel number shown in memory mode: for a zone channel, its 1-based
 * slot number in the active zone (1..100, matching Zx-N in Channel edit);
 * for a channel list or bank entry, its 1-based index.
 *
 * @param idx: its index in memory mode (in the bank, if one is active).
 */
static uint16_t _ui_channelDisplayNumber(int32_t idx)
{
#ifdef CONFIG_MEMCH
    if(!state.bank_enabled)
    {
        int32_t base = _ui_zoneBase();
        if(idx >= base)
        {
            int slot = memch_indexToSlot((uint16_t)(idx - base));
            if(slot >= 0)
                return (uint16_t)((slot % MEMCH_ZONE_SLOTS) + 1);
        }
    }
#endif
    return (uint16_t)(idx + 1);
}

/**
 * Resolve a typed channel number in memory mode to its memory index.
 * On a zone channel, matches the 1-based slot number in the active zone;
 * on a channel list or bank entry, matches its 1-based index.
 *
 * @return -1 if no channel exists at that number.
 */
static int32_t _ui_channelIndexFromNumber(uint16_t number)
{
    if(number == 0)
        return -1;
#ifdef CONFIG_MEMCH
    if(!state.bank_enabled)
    {
        int32_t base = _ui_zoneBase();
        if((int32_t)state.channel_index >= base)
        {
            if(number > MEMCH_ZONE_SLOTS)
                return -1;
            uint16_t slot =
                (uint16_t)(memch_zone() * MEMCH_ZONE_SLOTS + (number - 1u));
            int n = memch_slotToIndex(slot);
            return (n >= 0) ? (base + n) : -1;
        }
        return ((int32_t)(number - 1u) < base) ? (int32_t)(number - 1u) : -1;
    }
#endif
    return (int32_t)number - 1;
}

/**
 * Encode a memory-mode channel index for settings.memChannel persistence:
 * zone channels use MEMCH_PERSIST_FLAG | slot so external chlist or zone
 * edits never shift them; chlist/bank entries use 1-based index (1..0x7FFF).
 */
static uint16_t _ui_encodeMemChannel(int32_t idx)
{
    if(idx < 0)
        return 0;
#ifdef CONFIG_MEMCH
    if(!state.bank_enabled)
    {
        int32_t base = _ui_zoneBase();
        if(idx >= base)
        {
            int slot = memch_indexToSlot((uint16_t)(idx - base));
            if((slot >= 0) && ((uint16_t)slot < MEMCH_SLOTS))
                return (uint16_t)(MEMCH_PERSIST_FLAG | (uint16_t)slot);
            return 0;
        }
    }
#endif
    if((uint32_t)idx + 1u < 0x8000u)
        return (uint16_t)(idx + 1);
    return 0;
}

#if defined(CONFIG_SCAN) && defined(CONFIG_UI_FM_SCREEN)
static void _ui_memoryNoteLoaded(int32_t idx, uint8_t mode);
#endif

#ifdef CONFIG_DMR_RX
static void _ui_dmrApplySettings(void);
#endif
#ifdef CONFIG_NXDN_RX
static void _ui_nxdnApplySettings(void);
#endif
#ifdef CONFIG_P25
static void _ui_p25ApplySettings(void);
static void _ui_p25VfoFreqChanged(channel_t *ch);
#endif
#ifdef CONFIG_YSF
static void _ui_ysfApplySettings(void);
#endif

/** The receiver's filters from the channel in use, for its mode */
static void _ui_applyChannelFilters(void)
{
#ifdef CONFIG_DMR_RX
    if(state.channel.mode == OPMODE_DMR)
        _ui_dmrApplySettings();
#endif
#ifdef CONFIG_NXDN_RX
    if(state.channel.mode == OPMODE_NXDN)
        _ui_nxdnApplySettings();
#endif
#ifdef CONFIG_P25
    if(state.channel.mode == OPMODE_P25)
        _ui_p25ApplySettings();
#endif
#ifdef CONFIG_YSF
    if(state.channel.mode == OPMODE_YSF)
        _ui_ysfApplySettings();
#endif
}

#ifdef CONFIG_MEMCH
/**
 * @return the memory mode index of the current zone's first channel: after
 * the channel list's (core/memch.h).
 */
int32_t _ui_zoneBase(void)
{
#ifdef CONFIG_CHLIST
    return (int32_t)chlist_channelCount();
#else
    channel_t ch;
    int32_t n = 0;
    while((n < 4096) && (cps_readChannel(&ch, (uint16_t)n) != -1))
        n++;
    return n - (int32_t)memch_count();
#endif
}
#endif

static int _ui_fsm_loadChannel(int16_t channel_index, bool *sync_rtx)
{
    channel_t channel;
    int32_t selected_channel = channel_index;
    if(channel_index < 0)
        return -1;
    // If a bank is active, get index from current bank
    if(state.bank_enabled)
    {
        bankHdr_t bank = { 0 };
        cps_readBankHeader(&bank, state.bank);
        if(channel_index >= bank.ch_count)
            return -1;
        channel_index = cps_readBankData(state.bank, channel_index);
        if(channel_index < 0)
            return -1;
    }

    int result = cps_readChannel(&channel, channel_index);
    // Read successful and channel is valid
    if((result != -1) && _ui_channel_valid(&channel))
    {
#ifdef CONFIG_CHEDITS
        // What was changed of a list channel in the settings (core/chedits.h)
#ifdef CONFIG_MEMCH
        if(channel_index < _ui_zoneBase())
#endif
            chedits_apply((uint16_t)channel_index, &channel);
        editedIndex = channel_index;
        editedChannel = channel;
#endif
        // Set new channel index
        state.channel_index = selected_channel;
        state.channel_number = _ui_channelDisplayNumber(selected_channel);
#if defined(CONFIG_SCAN) && defined(CONFIG_UI_FM_SCREEN)
        _ui_memoryNoteLoaded(selected_channel, channel.mode);
#endif
        // Copy channel read to state
        state.channel = channel;
        state.reverse = false;
        _ui_applyChannelFilters();
        *sync_rtx = true;
        return result;
    }

    return -1;
}

#ifdef CONFIG_CHEDITS
/**
 * A memory channel changed in the settings (width, power, tones) since it
 * was loaded: kept for the next time (core/chedits.h). A list channel's
 * edits are kept apart, a saved channel is saved again. Never what is not an
 * edit of that channel: another mode, or the hops of the tools.
 */
static void _ui_noteChannelEdit(void)
{
    // Memory mode loads its channel again when the VFO is left
    if(state.ui_screen == MAIN_VFO)
        editedIndex = -1;
    if((editedIndex < 0) || (state.ui_screen == SPECTRUM)
       || (state.ui_screen == RANGE_SCAN)
       || (state.channel.mode != editedChannel.mode)
       || (state.channel.rx_frequency != editedChannel.rx_frequency)
       || (memcmp(&state.channel, &editedChannel, sizeof(channel_t)) == 0))
        return;

    channel_t base;
    size_t zoneBase = 0;
#ifdef CONFIG_MEMCH
    int32_t zb = _ui_zoneBase();
    zoneBase = (zb > 0) ? (size_t)zb : 0;
#elif defined(CONFIG_CHLIST)
    zoneBase = chlist_channelCount();
#endif
    if((size_t)editedIndex < zoneBase)
    {
        if(cps_readChannel(&base, editedIndex) != -1)
        {
            if(!chedits_note((uint16_t)editedIndex, &base, &state.channel))
                ui_toast("15 edits max - save to zone", 2500, UI_TOAST_WARN);
        }
    }
    else
    {
#ifdef CONFIG_MEMCH
        int slot = memch_nth((uint16_t)(editedIndex - zoneBase));
        if(slot >= 0)
            chedits_noteSaved((uint16_t)slot, &state.channel);
#endif
    }
    (void)base;
    editedChannel = state.channel;
}
#endif

#ifndef CONFIG_UI_FM_SCREEN
static void _ui_fsm_confirmVFOInput(bool *sync_rtx)
{
    vp_flush();
    // Switch to TX input
    if(ui_state.input_set == SET_RX)
    {
        ui_state.input_set = SET_TX;
        // Reset input position
        ui_state.input_position = 0;
        // announce the rx frequency just confirmed with Enter.
        vp_queueFrequency(ui_state.new_rx_frequency);
        // defer playing till the end.
        // indicate that the user has moved to the tx freq field.
        vp_announceInputReceiveOrTransmit(true, vpqDefault);
    }
    else if(ui_state.input_set == SET_TX)
    {
        // Save new frequency setting
        // If TX frequency was not set, TX = RX
        if((ui_state.new_tx_frequency == 0)
           || airband_isAm(ui_state.new_rx_frequency))
        {
            ui_state.new_tx_frequency = ui_state.new_rx_frequency;
        }
        // Apply new frequencies if they are valid
        if(_ui_vfoPairValid(ui_state.new_rx_frequency,
                            ui_state.new_tx_frequency))
        {
            state.channel.rx_frequency = ui_state.new_rx_frequency;
            state.channel.tx_frequency = ui_state.new_tx_frequency;
            _ui_updateVfoRxOnly(&state.channel);
#ifdef CONFIG_P25
            _ui_p25VfoFreqChanged(&state.channel);
#endif
            *sync_rtx = true;
            // force init to clear any prompts in progress.
            // defer play because play is called at the end of the function
            //due to above freq queuing.
            vp_announceFrequencies(state.channel.rx_frequency,
                                   state.channel.tx_frequency, vpqInit);
        }
        else
        {
            vp_announceError(vpqInit);
        }

        state.ui_screen = MAIN_VFO;
    }

    vp_play();
}
#endif

#ifdef CONFIG_TETRA
/* In ui_main.c */
extern void _ui_tetraToggleLine1(void);
extern void _ui_drawTetraRecent(ui_state_t *ui_state);
extern void _ui_drawSettingsTetra(ui_state_t *ui_state);
extern uint32_t _ui_tetraHoldCandidate(void);
extern void _ui_drawTetraRecentDetail(ui_state_t *ui_state);
extern bool _ui_tetraCallActive(void);

/**
 * Hand the TETRA settings (Settings > TETRA) to the receiver.
 */
static void _ui_tetraApplySettings(void)
{
    tetraConfig_set(!state.settings.tetraFollowOff,
                    !state.settings.tetraJoinOff,
                    !state.settings.tetraRoamOff,
                    !state.settings.tetraAlarmOff);
#ifdef CONFIG_TETRA_CALLREC
    tetraCallRec_enable(state.settings.tetraSaveCalls);
    callRec_saveModes(state.settings.saveModes);
#endif
}

#ifdef CONFIG_TETRA_CALLREC
/** Save calls of a mode on or off (each mode's settings page) */
static void _ui_toggleSaveMode(uint8_t mode)
{
    state.settings.saveModes ^= (uint8_t)(1u << mode);
    callRec_saveModes(state.settings.saveModes);
}
#endif

/**
 * Remember the talkgroup filter for the next power on. A held talkgroup
 * is not kept: the filter before it is.
 */
static void _ui_tetraRememberFilter(void)
{
    size_t filter = tetraIds_selectedFilter();

    if (filter < tetraIds_filterCount())
        state.settings.tetraFilter = (uint8_t)filter;
}

/**
 * Change a TETRA setting.
 *
 * @param item: enum settingsTetraItems.
 * @param on: new value.
 */
static void _ui_changeTetraSetting(uint8_t item, bool on)
{
    switch (item) {
        case T_FOLLOW:
            state.settings.tetraFollowOff = !on;
            break;
        case T_JOIN:
            state.settings.tetraJoinOff = !on;
            break;
        case T_ROAM:
            state.settings.tetraRoamOff = !on;
            break;
        case T_ALARM_BEEP:
            state.settings.tetraAlarmOff = !on;
            break;
        case T_KEEP_FILTER:
            state.settings.tetraFilterReset = !on;
            break;
        case T_LAST_CALL:
            state.settings.tetraLastCallOff = !on;
            break;
#ifdef CONFIG_TETRA_CALLREC
        case T_SAVE_CALLS:
            // Off, All, Marked, Filter: up the next, down the one before
            if (on && state.settings.tetraSaveCalls + 1 < CALLREC_MODES)
                state.settings.tetraSaveCalls++;
            else if (!on && state.settings.tetraSaveCalls > 0)
                state.settings.tetraSaveCalls--;
            break;
#endif
#ifdef CONFIG_TETRA_AFC
        case T_AFC:
            state.settings.tetraAfcOff = !on;
            break;
#endif
        case T_CLEAR_IGNORED:
            tetraIds_clearIgnored();
            ui_toast("Cleared ignored", 2000, UI_TOAST_OK);
            return;
        default:
            return;
    }
    _ui_tetraApplySettings();
}

/*
 * #, * or 0 pressed: its short action waits for the key to be released, so
 * that holding it for the long action does not do the short one first.
 */
static keyboard_t tetraPendingKey;

/**
 * Short press of # or *: next / previous talkgroup filter, or release a
 * held talkgroup. Of 0: recent calls. Of red: stop the call being heard,
 * or with none, search for the best signal.
 */
static void _ui_tetraShortKey(keyboard_t key)
{
    if(key == KEY_ESC)
    {
        struct tetraStatus ts;
        tetra_getStatus(&ts);
        /* A call shown, or its speech still playing out: stop it */
        if(ts.call || tetraSpeech_playing())
            tetraStatus_requestSkip();
        else
            tetraStatus_requestSearch();
    }
    else if(key == KEY_0)
    {
        ui_state.last_main_state = state.ui_screen;
        ui_state.menu_selected = 0;
        _ui_callListMode(OPMODE_TETRA);
        state.ui_screen = TETRA_RECENT;
    }
    else if(tetraIds_held() != 0)
        tetraIds_release();
    else if(tetraIds_filterCount() > 1)
        tetraIds_stepFilter((key == KEY_HASH) ? 1 : -1);

    _ui_tetraRememberFilter();
}

/**
 * TETRA keys on the main screens:
 * - # / *, on release: next / previous talkgroup filter, or release a held
 *   talkgroup;
 * - long #: hold the current or last heard talkgroup, or release it;
 * - long *: switch line 1 between the last call heard and the signal;
 * - 0, on release: recent calls;
 * - red on release: stop the call being heard (until it ends), else search
 *   the known carriers for the best signal; long 0: that search;
 * - long red: left to the screen, VFO / memory mode.
 *
 * @return true if the key was used.
 */
static bool _ui_tetraKeys(kbd_msg_t msg)
{
    if(state.channel.mode != OPMODE_TETRA)
    {
        tetraPendingKey = 0;
        return false;
    }

    // # or * released before its long press: do the short action
    if((tetraPendingKey != 0) && ((msg.keys & tetraPendingKey) == 0))
    {
        _ui_tetraShortKey(tetraPendingKey);
        tetraPendingKey = 0;
        if(msg.keys == 0)
            return true;
    }

    if(msg.long_press)
    {
        if(msg.keys & KEY_HASH)
        {
            tetraPendingKey = 0;
            if(tetraIds_held() != 0)
                tetraIds_release();
            else
                tetraIds_hold(_ui_tetraHoldCandidate());
            return true;
        }
        if(msg.keys & KEY_STAR)
        {
            tetraPendingKey = 0;
            _ui_tetraToggleLine1();
            return true;
        }
        if(msg.keys & KEY_0)
        {
            tetraPendingKey = 0;
            tetraStatus_requestSearch();
            return true;
        }
        // Long red: the screen switches VFO / memory mode
        if(msg.keys & KEY_ESC)
            tetraPendingKey = 0;
        return false;
    }

    if(msg.keys & KEY_HASH)
        tetraPendingKey = KEY_HASH;
    else if(msg.keys & KEY_ESC)
        tetraPendingKey = KEY_ESC;
    else if(msg.keys & KEY_STAR)
        tetraPendingKey = KEY_STAR;
    else if(msg.keys & KEY_0)
        tetraPendingKey = KEY_0;
    else
        return false;

    return true;
}
#endif

/*
 * Routing (talkgroup, colour code, timeslot, RAN, NAC) comes from the
 * channel in use alone: a memory channel's, or the VFO's own block. The
 * settings only seed the block of a VFO new to its mode, and are kept as
 * the VFO's routing, so that it is there again after a power cycle.
 */

void ui_vfoSeedYsfM17(channel_t *ch);

/**
 * The routing of a channel's mode from the settings (the seed); the rest of
 * its block as it is.
 */
static void _ui_seedRouting(channel_t *ch)
{
    const settings_t *s = &state.settings;

    switch(ch->mode)
    {
#ifdef CONFIG_DMR_RX
        case OPMODE_DMR:
        {
            uint8_t cc = (s->dmrColourCode != 0) ? s->dmrColourCode - 1 : 0;
            ch->dmr.txTg = s->dmrTxTg & 0xFFFFFFu;
            ch->dmr.dmr_timeslot = s->dmrSlotFilter;
            ch->dmr.rxColorCode = cc & 0x0Fu;
            ch->dmr.txColorCode = (s->dmrTxCc != 0) ? (s->dmrTxCc - 1) & 0x0Fu
                                                    : cc & 0x0Fu;
            ch->dmr.txFlags = (s->dmrTxPrivate ? DMR_CH_PRIVATE : 0)
                            | ((s->dmrSlotFilter != 0) ? DMR_CH_TS_SET : 0)
                            | ((s->dmrColourCode != 0) ? DMR_CH_CC_SET : 0);
            break;
        }
#endif
        case OPMODE_NXDN:
            ch->nxdn.ran = (s->nxdnRan <= 64) ? s->nxdnRan : 0;
            ch->nxdn.txTg = s->nxdnTxTg;
            break;
        case OPMODE_P25:
            ch->p25.rxNac = (s->p25Nac <= 4096) ? s->p25Nac : 0;
            ch->p25.txTg = s->p25TxTg;
            break;
        default:
            ui_vfoSeedYsfM17(ch);
            break;
    }
}

/**
 * A VFO block new to a mode: the mode's routing from the settings, nothing
 * left of another mode or channel. A P25 channel keeps its trunked site.
 *
 * @param ch: the channel, its frequencies already set.
 * @param mode: the mode it goes to.
 */
static void _ui_seedVfo(channel_t *ch, uint8_t mode)
{
    p25Info_t site = ch->p25;
    bool keepSite = (ch->mode == OPMODE_P25) && (mode == OPMODE_P25);

    /* The whole union, whatever its largest block */
    memset(&ch->fm, 0, sizeof(*ch) - offsetof(channel_t, fm));
    ch->mode = mode;
    if(mode == OPMODE_P25)
    {
        ch->p25.flags = keepSite ? site.flags : 0;
        ch->p25.siteIdx = keepSite ? site.siteIdx : 0xFF;
    }
    _ui_seedRouting(ch);
}

/**
 * On the VFO, its routing (state.channel) also kept in the settings: the
 * seed of _ui_seedVfo(). On a memory channel, a change stays until the
 * channel is loaded again.
 */
static void _ui_vfoToSeed(void)
{
    settings_t *s = &state.settings;
    const channel_t *ch = &state.channel;

    if(!ui_vfoMode())
        return;
    switch(ch->mode)
    {
#ifdef CONFIG_DMR_RX
        case OPMODE_DMR:
            s->dmrSlotFilter = dmr_chSlot(ch);
            s->dmrColourCode = dmr_chRxCc(ch);
            s->dmrTxCc = dmr_chFlag(ch, DMR_CH_CC_SET)
                             ? (uint8_t)((ch->dmr.txColorCode & 0x0Fu) + 1u)
                             : 0;
            s->dmrTxTg = ch->dmr.txTg;
            s->dmrTxPrivate = dmrTx_chPrivate(ch) ? 1 : 0;
            break;
#endif
        case OPMODE_NXDN:
            s->nxdnRan = nxdn_chRan(ch);
            s->nxdnTxRan = s->nxdnRan;
            s->nxdnTxTg = ch->nxdn.txTg;
            break;
        case OPMODE_P25:
            s->p25Nac = ch->p25.rxNac;
            s->p25TxNac = ch->p25.rxNac;
            s->p25TxTg = ch->p25.txTg;
            break;
        case OPMODE_YSF:
            s->ysfDgId = ch->ysf.rxDgId;
            s->ysfTxDgId = (ch->ysf.txDgId != 0) ? ch->ysf.txDgId - 1 : 0;
            break;
        case OPMODE_M17:
            s->m17_can = ch->m17.txCan;
            break;
        default:
            break;
    }
}

#ifdef CONFIG_DMR_RX
/* In ui_menu.c */
extern void _ui_drawSettingsDmr(ui_state_t *ui_state);
extern void _ui_drawSettingsNxdn(ui_state_t *ui_state);

/** Hand the channel's DMR filters (CC/TS, # and *) to the receiver */
static void _ui_dmrApplySettings(void)
{
    dmrStatus_setFilter(dmr_chSlot(&state.channel),
                        dmr_chRxCc(&state.channel));
}

#ifdef CONFIG_DMR_TX
/** An ID or talkgroup one up or down, from 1 to DMR_TX_ID_MAX around */
static uint32_t _ui_stepDmrId(uint32_t id, int step)
{
    if ((step < 0) && (id <= 1))
        return DMR_TX_ID_MAX;
    if ((step > 0) && (id >= DMR_TX_ID_MAX))
        return 1;
    return id + step;
}
#endif

/**
 * Change a DMR setting.
 *
 * @param item: enum settingsDmrItems.
 * @param step: +1 or -1.
 */
static void _ui_changeDmrSetting(uint8_t item, int step)
{
    switch (item) {
#ifdef CONFIG_DMR_TX
        case DMR_TX_CC_FOLLOW:
            state.settings.dmrTxCcFollowRx = !state.settings.dmrTxCcFollowRx;
            return;
        case DMR_TX_ID:
            state.settings.dmrTxId =
                _ui_stepDmrId(dmrTx_radioId(state.settings.dmrTxId), step);
            return;
        case DMR_ADMIT:
            state.settings.dmrAdmit =
                (uint8_t)((state.settings.dmrAdmit + 3 + step) % 3);
            return;
#endif
#ifdef CONFIG_TETRA_CALLREC
        case DMR_SAVE_CALLS:
            _ui_toggleSaveMode(OPMODE_DMR);
            return;
#endif
        case DMR_TG_FILTER:
            state.settings.dmrTgListedOnly = !state.settings.dmrTgListedOnly;
            return;
        case DMR_HIDE_ENC:
            state.settings.dmrHideEnc = !state.settings.dmrHideEnc;
            return;
        default:
            return;
    }
}

/** # on DMR: the channel's timeslot, both, 1, 2, around */
static void _ui_dmrStepSlot(void)
{
    uint8_t ts = (uint8_t)((dmr_chSlot(&state.channel) + 1) % 3);
    state.channel.dmr.dmr_timeslot = ts;
    if(ts != 0)
        state.channel.dmr.txFlags |= DMR_CH_TS_SET;
    else
        state.channel.dmr.txFlags &= (uint8_t)~DMR_CH_TS_SET;
    _ui_vfoToSeed();
    _ui_dmrApplySettings();
}

#if defined(CONFIG_DMR_TX) && defined(CONFIG_TETRA)
/**
 * The DMR channel in use calls id from now on (a memory channel until it
 * is loaded again).
 *
 * @return false, with a toast, when the channel in use is not DMR.
 */
static bool _ui_dmrCall(uint32_t id, bool priv)
{
    if(state.channel.mode != OPMODE_DMR)
    {
        ui_toast("Not on a DMR channel", 2000, UI_TOAST_WARN);
        return false;
    }
    state.channel.dmr.txTg = id & 0xFFFFFFu;
    if(priv)
        state.channel.dmr.txFlags |= DMR_CH_PRIVATE;
    else
        state.channel.dmr.txFlags &= (uint8_t)~DMR_CH_PRIVATE;
    _ui_vfoToSeed();
    return true;
}
#endif

#ifdef CONFIG_NXDN_RX
static void _ui_nxdnApplySettings(void)
{
    nxdnStatus_setFilter(nxdn_chRan(&state.channel),
                         state.settings.nxdnHideEnc,
                         !state.settings.nxdnNoFollow);
}

/**
 * Change an NXDN setting.
 *
 * @param item: enum settingsNxdnItems.
 * @param step: +1 or -1.
 */
static void _ui_changeNxdnSetting(uint8_t item, int step)
{
    switch (item) {
        case NXDN_FOLLOW:
            state.settings.nxdnNoFollow = !state.settings.nxdnNoFollow;
            break;
        case NXDN_ENCRYPTED:
            state.settings.nxdnHideEnc = !state.settings.nxdnHideEnc;
            break;
#ifdef CONFIG_NXDN_TX
        case NXDN_TX_ID:
            state.settings.nxdnTxId = (uint16_t)
                (nxdnTx_unitId(state.settings.nxdnTxId) + step);
            if (state.settings.nxdnTxId == 0)
                state.settings.nxdnTxId = (step > 0) ? 1 : 65535;
            return;
        case NXDN_ADMIT:
            state.settings.nxdnAdmit =
                (uint8_t)((state.settings.nxdnAdmit + 3 + step) % 3);
            return;
#endif
#ifdef CONFIG_TETRA_CALLREC
        case NXDN_SAVE_CALLS:
            _ui_toggleSaveMode(OPMODE_NXDN);
            return;
#endif
        default:
            return;
    }
    _ui_nxdnApplySettings();
}
#endif

#ifdef UI_CALL_HISTORY
/* In ui_modes.c: the call history */
extern int _ui_historyCount(uint8_t mode);

/* The modes with a call history, in the order * and # step through */
static const uint8_t historyModes[] = { OPMODE_FM, OPMODE_M17,
                                         #ifdef CONFIG_TETRA
                                         OPMODE_TETRA,
                                         #endif
                                         OPMODE_DMR,
                                         #ifdef CONFIG_NXDN_RX
                                         OPMODE_NXDN,
                                         #endif
                                       };
#define HISTORY_MODES (sizeof(historyModes) / sizeof(historyModes[0]))

/**
 * Whether a mode's calls page is shown: its calls are saved (its Save calls
 * setting), or for TETRA/DMR/NXDN the radio is in that mode or has recent
 * calls in RAM.
 */
bool _ui_historyShown(uint8_t mode)
{
#ifdef CONFIG_TETRA
    if (mode == OPMODE_TETRA)
        return (state.settings.tetraSaveCalls != 0)
            || (state.channel.mode == OPMODE_TETRA);
#endif
    if (mode == OPMODE_DMR) {
        if ((state.settings.saveModes & (1u << OPMODE_DMR)) != 0
            || state.channel.mode == OPMODE_DMR)
            return true;
        struct dmrStatus ds;
        dmr_getStatus(&ds);
        return ds.nRecent > 0;
    }
#ifdef CONFIG_NXDN_RX
    if (mode == OPMODE_NXDN) {
        if ((state.settings.saveModes & (1u << OPMODE_NXDN)) != 0
            || state.channel.mode == OPMODE_NXDN)
            return true;
        struct nxdnStatus ns;
        nxdn_getStatus(&ns);
        return ns.nRecent > 0;
    }
#endif
    return (state.settings.saveModes & (1u << mode)) != 0;
}

/**
 * The calls page * (-1) or # (+1) goes to from a mode's, skipping the
 * modes not shown; the mode itself if it is the only one
 */
uint8_t _ui_historyNeighbour(uint8_t mode, int dir)
{
    size_t m = 0;
    while (m < HISTORY_MODES && historyModes[m] != mode)
        m++;
    if (m == HISTORY_MODES)
        m = 0;
    for (size_t i = 1; i <= HISTORY_MODES; i++) {
        size_t n = (m + HISTORY_MODES * 2 + dir * (int)i) % HISTORY_MODES;
        if (_ui_historyShown(historyModes[n]))
            return historyModes[n];
    }
    return mode;
}

/**
 * The calls of a mode, laid out as TETRA's (the calls list screen)
 */
static void _ui_historyShow(uint8_t mode, uint8_t back)
{
    _ui_callListMode(mode);
    ui_state.history_back = back;
    ui_state.saved_delete_armed = false;
    ui_state.menu_selected = 0;
    state.ui_screen = TETRA_RECENT;
}

/**
 * 0 on a main screen: the calls of the mode in use, else of the first mode
 * whose calls are saved, else none (the page says how to save some)
 */
static void _ui_historyOpen(void)
{
    uint8_t mode = state.channel.mode;
    if (!_ui_historyShown(mode)) {
        mode = OPMODE_NONE;
        for (size_t m = 0; m < HISTORY_MODES; m++) {
            if (_ui_historyShown(historyModes[m])) {
                mode = historyModes[m];
                break;
            }
        }
    }
    ui_state.last_main_state = state.ui_screen;
    _ui_historyShow(mode, state.ui_screen);
}

#endif

/* Pending # key in DMR: short = cycle timeslot, long = hold TG */
static keyboard_t dmrPendingKey;

/**
 * DMR & NXDN keys on the main screens:
 * DMR:
 * - # short (on release): timeslot shown (both, TS1, TS2);
 * - # long: toggle talkgroup hold on current/last heard TG;
 * - *: lock RX colour code to heard CC, or any again;
 * - 0: recent calls;
 * NXDN:
 * - *: lock RX RAN to heard RAN, or any again;
 * - 0: recent calls;
 * Both:
 * - red during a call: stop it until it ends.
 */
static bool _ui_dmrKeys(kbd_msg_t msg)
{
    if((msg.keys & KEY_ESC) && !msg.long_press)
    {
        if((state.channel.mode == OPMODE_DMR)
           && dmrStatus_stopCall(getTick()))
        {
            dmrSpeech_drop();
            return true;
        }
#ifdef CONFIG_NXDN_RX
        if((state.channel.mode == OPMODE_NXDN)
           && nxdnStatus_stopCall(getTick()))
        {
            dmrSpeech_drop();
            return true;
        }
#endif
    }

#ifdef CONFIG_NXDN_RX
    if(state.channel.mode == OPMODE_NXDN)
    {
        dmrPendingKey = 0;
        if(msg.long_press)
            return false;
        if(msg.keys & KEY_STAR)
        {
            struct nxdnStatus ns;
            nxdn_getStatus(&ns);
            if(state.channel.nxdn.ran != 0)
            {
                state.channel.nxdn.ran = 0;
                ui_toast("RAN: Any", 1500, UI_TOAST_INFO);
            }
            else if(ns.ranKnown)
            {
                char t[20];
                state.channel.nxdn.ran = (uint8_t)((ns.ran & 0x3Fu) + 1u);
                snprintf(t, sizeof(t), "RAN lock %u", (unsigned)ns.ran);
                ui_toast(t, 1500, UI_TOAST_INFO);
            }
            _ui_vfoToSeed();
            _ui_nxdnApplySettings();
            return true;
        }
        if(msg.keys & KEY_0)
        {
            ui_state.last_main_state = state.ui_screen;
            ui_state.menu_selected = 0;
#ifdef UI_CALL_HISTORY
            _ui_historyOpen();
#elif defined(CONFIG_TETRA)
            _ui_callListMode(OPMODE_NXDN);
            state.ui_screen = TETRA_RECENT;
#endif
            return true;
        }
        return false;
    }
#endif

    if(state.channel.mode != OPMODE_DMR)
    {
        dmrPendingKey = 0;
        return false;
    }

    if((dmrPendingKey == KEY_HASH) && ((msg.keys & KEY_HASH) == 0))
    {
        dmrPendingKey = 0;
        _ui_dmrStepSlot();
        if(msg.keys == 0)
            return true;
    }

    if(msg.long_press)
    {
        if(msg.keys & KEY_HASH)
        {
            dmrPendingKey = 0;
            if(dmrStatus_heldTg() != 0)
            {
                dmrStatus_holdTg(0);
                ui_toast("TG hold off", 1500, UI_TOAST_INFO);
            }
            else
            {
                struct dmrStatus ds;
                dmr_getStatus(&ds);
                uint32_t tg = 0;
                const struct dmrStatusCall *sc = dmr_shownCall(&ds, getTick());
                if(sc != NULL && sc->call.ids && sc->call.group
                   && sc->call.dst != 0)
                    tg = sc->call.dst;
                else if(ds.nRecent > 0 && ds.recent[0].call.ids
                        && ds.recent[0].call.group && ds.recent[0].call.dst != 0)
                    tg = ds.recent[0].call.dst;
                if(tg != 0)
                {
                    char t[24];
                    dmrStatus_holdTg(tg);
                    snprintf(t, sizeof(t), "Hold TG %lu", (unsigned long)tg);
                    ui_toast(t, 1500, UI_TOAST_OK);
                }
            }
            return true;
        }
        return false;
    }

    if(msg.keys & KEY_HASH)
    {
        dmrPendingKey = KEY_HASH;
        return true;
    }
    if(msg.keys & KEY_STAR)
    {
        struct dmrStatus ds;
        dmr_getStatus(&ds);
        if(dmr_chFlag(&state.channel, DMR_CH_CC_SET))
        {
            state.channel.dmr.txFlags &= (uint8_t)~DMR_CH_CC_SET;
        }
        else if(ds.ccKnown)
        {
            state.channel.dmr.rxColorCode = ds.colourCode & 0x0Fu;
            state.channel.dmr.txColorCode = ds.colourCode & 0x0Fu;
            state.channel.dmr.txFlags |= DMR_CH_CC_SET;
        }
        _ui_vfoToSeed();
        _ui_dmrApplySettings();
        return true;
    }
    if(msg.keys & KEY_0)
    {
        ui_state.last_main_state = state.ui_screen;
        ui_state.menu_selected = 0;
#ifdef UI_CALL_HISTORY
        _ui_historyOpen();
#elif defined(CONFIG_TETRA)
        _ui_callListMode(OPMODE_DMR);
        state.ui_screen = TETRA_RECENT;
#endif
        return true;
    }
    return false;
}
#endif

#ifdef CONFIG_P25
/* In ui_modes.c and ui_menu.c */
extern void _ui_drawP25Recent(ui_state_t *ui_state);
extern void _ui_drawSettingsP25(ui_state_t *ui_state);

/**
 * Push the channel's P25 NAC, follow, and encrypted-call filter to
 * P25Status.
 */
static void _ui_p25ApplySettings(void)
{
    p25Status_setFilter(p25_chNac(&state.channel), !state.settings.p25NoFollow,
                        state.settings.p25ShowEnc != 0);
    p25Status_setMonitorAll(state.settings.p25MonitorAll != 0);
}

/**
 * Update P25 site metadata and rx_only after changing a VFO frequency.
 */
static void _ui_p25VfoFreqChanged(channel_t *ch)
{
    if (ch->mode != OPMODE_P25)
        return;

    ch->p25.flags &= (uint8_t)~CHLIST_P25_CH_SITE;
    ch->p25.siteIdx = 0xFFu;
    bool isSite = false;
#ifdef CONFIG_CHLIST
    isSite = (chlist_p25SiteCcsForFreq(ch->rx_frequency, NULL, 0u) > 0u);
#endif
    ch->rx_only = (isSite || airband_isAm(ch->rx_frequency)
                   || !_ui_freq_check_limits(ch->rx_frequency))
                      ? 1
                      : 0;
}

/**
 * Change a P25 setting.
 *
 * @param item: enum settingsP25Items.
 * @param step: +1 or -1.
 */
static void _ui_changeP25Setting(uint8_t item, int step)
{
    switch (item) {
        case P25_S_FOLLOW:
            state.settings.p25NoFollow = !state.settings.p25NoFollow;
            break;
        case P25_S_ENC:
            state.settings.p25ShowEnc = !state.settings.p25ShowEnc;
            break;
        case P25_S_TG_LIST:
            state.settings.p25MonitorAll = !state.settings.p25MonitorAll;
            break;
        case P25_S_CLEAR_LO:
            p25Status_clearLockouts();
            ui_toast("Cleared lockouts", 2000, UI_TOAST_OK);
            return;
        case P25_S_HANG:
            state.settings.p25HangIdx =
                (uint8_t)((state.settings.p25HangIdx + 4 + step) % 4);
            return;
        case P25_S_EMERG:
            state.settings.p25EmergAny = !state.settings.p25EmergAny;
            return;
        case P25_S_PRIV:
            state.settings.p25FollowUu = !state.settings.p25FollowUu;
            return;
#ifdef CONFIG_P25_TX
        case P25_S_TX_ID: {
            uint32_t id = p25Tx_radioId(state.settings.p25TxId,
                                        state.settings.dmrTxId);
            if (step < 0 && id <= 1)
                state.settings.p25TxId = 16777215u;
            else if (step > 0 && id >= 16777215u)
                state.settings.p25TxId = 1u;
            else
                state.settings.p25TxId = id + step;
            return;
        }
#endif
        default:
            return;
    }
    _ui_p25ApplySettings();
}

/* Pending # or * key in P25: short on release, long does lockout/site info */
static keyboard_t p25PendingKey;

static uint16_t _ui_p25TargetTg(void)
{
    struct p25Status ps;
    p25_getStatus(&ps);
    const struct p25StatusCall *sc = p25_shownCall(&ps, getTick());
    if (sc != NULL && sc->call.group && sc->call.tgid != 0)
        return sc->call.tgid;
    if (ps.nRecent > 0 && ps.recent[0].call.group && ps.recent[0].call.tgid != 0)
        return ps.recent[0].call.tgid;
    return 0;
}

/**
 * P25 keys on the main screens (called before KEY_ESC in VFO and MEM):
 * - RED (ESC): skip active call / return to CC; when idle, normal VFO/MEM.
 * - # short (release): toggle talkgroup hold on current/last group call.
 * - # long: toggle RAM lockout on current/last group call & skip it.
 * - * short (release): toggle NAC lock between Any and currently decoded NAC.
 * - * long: show site info toast (WACN/SYS/RFSS-Site/CCs).
 * - 0: open recent P25 calls screen.
 *
 * @return true if the key was consumed.
 */
static bool _ui_p25Keys(kbd_msg_t msg)
{
    if (state.channel.mode != OPMODE_P25) {
        p25PendingKey = 0;
        return false;
    }

    if ((p25PendingKey != 0) && ((msg.keys & p25PendingKey) == 0)) {
        keyboard_t pk = p25PendingKey;
        p25PendingKey = 0;
        if (pk == KEY_HASH) {
            if (p25Status_heldTg() != 0) {
                p25Status_holdTg(0);
                ui_toast("TG hold off", 1500, UI_TOAST_INFO);
            } else {
                uint16_t tg = _ui_p25TargetTg();
                if (tg != 0) {
                    char t[24];
                    p25Status_holdTg(tg);
                    snprintf(t, sizeof(t), "Hold TG %u", (unsigned)tg);
                    ui_toast(t, 1500, UI_TOAST_OK);
                }
            }
        } else if (pk == KEY_STAR) {
            struct p25Status ps;
            p25_getStatus(&ps);
            if (state.channel.p25.rxNac != 0) {
                state.channel.p25.rxNac = 0;
                ui_toast("NAC: Any", 1500, UI_TOAST_INFO);
            } else if (ps.nacKnown) {
                char t[20];
                state.channel.p25.rxNac = (uint16_t)((ps.nac & 0x0FFFu) + 1u);
                snprintf(t, sizeof(t), "NAC %03X", (unsigned)(ps.nac & 0x0FFFu));
                ui_toast(t, 1500, UI_TOAST_INFO);
            }
            _ui_vfoToSeed();
            _ui_p25ApplySettings();
        }
        if (msg.keys == 0)
            return true;
    }

    if (msg.long_press) {
        if (msg.keys & KEY_HASH) {
            p25PendingKey = 0;
            uint16_t tg = _ui_p25TargetTg();
            if (tg != 0) {
                char t[24];
                bool lo = p25Status_lockoutToggle(tg);
                if (lo) {
                    p25Status_stopCall(getTick());
                    p25Speech_drop();
                    snprintf(t, sizeof(t), "L/O TG %u", (unsigned)tg);
                    ui_toast(t, 2000, UI_TOAST_WARN);
                } else {
                    snprintf(t, sizeof(t), "Un-L/O TG %u", (unsigned)tg);
                    ui_toast(t, 1500, UI_TOAST_OK);
                }
            }
            return true;
        }
        if (msg.keys & KEY_STAR) {
            p25PendingKey = 0;
            struct p25Status ps;
            p25_getStatus(&ps);
            char info[32];
            size_t nCc = 0;
#ifdef CONFIG_CHLIST
            if (state.channel.p25.siteIdx != 0xFFu)
                nCc = chlist_p25SiteCcs(state.channel.p25.siteIdx, NULL, 0);
            else
                nCc = chlist_p25SiteCcsForFreq(state.channel.rx_frequency,
                                               NULL, 0);
#endif
            if (ps.trunked && ps.sysId != 0) {
                snprintf(info, sizeof(info), "%05lX/%03X %u-%u %uCC",
                         (unsigned long)(ps.wacn & 0xFFFFFu),
                         (unsigned)(ps.sysId & 0x0FFFu),
                         (unsigned)ps.rfssId, (unsigned)ps.siteId,
                         (unsigned)nCc);
            } else if (ps.nacKnown) {
                snprintf(info, sizeof(info), "Conv NAC %03X",
                         (unsigned)(ps.nac & 0x0FFFu));
            } else {
                snprintf(info, sizeof(info), "No P25 site");
            }
            ui_toast(info, 3500, UI_TOAST_INFO);
            return true;
        }
        return false;
    }

    if (msg.keys & KEY_ESC) {
        if (p25Status_stopCall(getTick())) {
            p25Speech_drop();
            return true;
        }
        return false;
    }
    if (msg.keys & KEY_HASH) {
        p25PendingKey = KEY_HASH;
        return true;
    }
    if (msg.keys & KEY_STAR) {
        p25PendingKey = KEY_STAR;
        return true;
    }
    if (msg.keys & KEY_0) {
        ui_state.last_main_state = state.ui_screen;
        ui_state.menu_selected = 0;
        ui_state.p25_recent_detail = false;
        state.ui_screen = P25_RECENT;
        return true;
    }
    return false;
}
#endif

#ifdef CONFIG_YSF
/* In ui_modes.c and ui_menu.c */
extern void _ui_drawYsfRecent(ui_state_t *ui_state);
extern void _ui_drawSettingsYsf(ui_state_t *ui_state);

/**
 * Push the effective YSF DG-ID filter to YsfStatus: the channel's own
 * rxDgId (0 = Any), never the settings.
 */
static void _ui_ysfApplySettings(void)
{
    struct ysfFilter f;
    f.dgIdFilter = ysfRx_effectiveDgId(&state.channel);
    ysf_setFilter(&f);
}

/**
 * Set the DG-IDs of the YSF channel in use. In VFO mode also the settings,
 * the seed of a new VFO block; a memory channel leaves them alone.
 *
 * @param rx: RX DG-ID, 0 = Any (above 99 counts as 0).
 * @param tx: TX DG-ID 0..99, or -1 to keep it.
 */
static void _ui_ysfSetDgIds(uint8_t rx, int tx)
{
    bool vfo = ui_vfoMode();
    if (state.channel.mode != OPMODE_YSF)
        return;
    if (rx > 99)
        rx = 0;
    state.channel.ysf.rxDgId = rx;
    if (vfo)
        state.settings.ysfDgId = rx;
    if (tx >= 0 && tx <= 99) {
        state.channel.ysf.txDgId = (tx != 0) ? (uint8_t)(tx + 1) : 0u;
        if (vfo)
            state.settings.ysfTxDgId = (uint8_t)tx;
    }
    _ui_ysfApplySettings();
}

/* Pending * key in YSF: short locks RX+TX DG-ID, long toggles RX only */
static keyboard_t ysfPendingKey;

static void _ui_ysfToggleDgId(bool alsoTx)
{
#ifdef CONFIG_YSF_SECTION
    static struct ysfStatus ys __attribute__((section(CONFIG_YSF_SECTION)));
#else
    static struct ysfStatus ys;
#endif
    ysf_getStatus(&ys);
    if (ysfRx_effectiveDgId(&state.channel) != 0) {
        _ui_ysfSetDgIds(0, alsoTx ? 0 : -1);
        ui_toast(alsoTx ? "DG-ID 00/00" : "RX DG-ID Any", 1500, UI_TOAST_INFO);
    } else {
        const struct ysfStatusCall *sc = ysf_shownCall(&ys, getTick());
        uint8_t heard = 0;
        if (sc != NULL && sc->call.dgId > 0u && sc->call.dgId <= 99u)
            heard = sc->call.dgId;
        else if (ys.lastDgId > 0u && ys.lastDgId <= 99u)
            heard = ys.lastDgId;
        else if (ys.nRecent > 0u && ys.recent[0].call.dgId > 0u
                 && ys.recent[0].call.dgId <= 99u)
            heard = ys.recent[0].call.dgId;
        if (heard != 0) {
            char t[24];
            _ui_ysfSetDgIds(heard, alsoTx ? heard : -1);
            if (alsoTx) {
                snprintf(t, sizeof(t), "DG-ID %02u/%02u", (unsigned)heard,
                         (unsigned)heard);
            } else {
                snprintf(t, sizeof(t), "RX DG-ID %02u", (unsigned)heard);
            }
            ui_toast(t, 1500, UI_TOAST_OK);
        }
    }
}

/**
 * YSF keys on the main screens (called before KEY_ESC in VFO and MEM):
 * - RED (ESC): skip active/hanging call; when idle, normal VFO/MEM switch.
 * - * short (release): lock/unlock both RX & TX DG-ID to heard DG-ID.
 * - * long: toggle RX DG-ID only.
 * - 0: open recent YSF calls screen.
 *
 * @return true if the key was consumed.
 */
static bool _ui_ysfKeys(kbd_msg_t msg)
{
    if (state.channel.mode != OPMODE_YSF) {
        ysfPendingKey = 0;
        return false;
    }

    if ((ysfPendingKey == KEY_STAR) && ((msg.keys & KEY_STAR) == 0)) {
        ysfPendingKey = 0;
        _ui_ysfToggleDgId(true);
        if (msg.keys == 0)
            return true;
    }

    if (msg.long_press) {
        if (msg.keys & KEY_STAR) {
            ysfPendingKey = 0;
            _ui_ysfToggleDgId(false);
            return true;
        }
        return false;
    }

    if (msg.keys & KEY_ESC) {
        if (ysf_statusActive()) {
            /* OpMode_YSF mutes the call, then ends it on the screen */
            ysf_requestSkip();
            ysfSpeech_drop();
            return true;
        }
        return false;
    }
    if (msg.keys & KEY_STAR) {
        ysfPendingKey = KEY_STAR;
        return true;
    }
    if (msg.keys & KEY_0) {
        ui_state.last_main_state = state.ui_screen;
        ui_state.menu_selected = 0;
        state.ui_screen = YSF_RECENT;
        return true;
    }
    return false;
}
#endif

/**
 * Seed a fresh VFO block of YSF or M17 from the settings (the last values
 * used in VFO mode). The block must already be zeroed; other modes are left
 * alone.
 *
 * @param ch: the VFO channel, its mode already set.
 */
void ui_vfoSeedYsfM17(channel_t *ch)
{
    (void)ch;
#ifdef CONFIG_YSF
    if (ch->mode == OPMODE_YSF) {
        uint8_t tx = state.settings.ysfTxDgId;
        ch->ysf.rxDgId = (state.settings.ysfDgId <= 99u)
                             ? state.settings.ysfDgId : 0u;
        ch->ysf.txDgId = (tx != 0u && tx <= 99u) ? (uint8_t)(tx + 1u) : 0u;
    }
#endif
#ifdef CONFIG_M17
    if (ch->mode == OPMODE_M17) {
        ch->m17.rxCan = state.settings.m17_can;
        ch->m17.txCan = state.settings.m17_can;
    }
#endif
}

#ifdef CONFIG_DSTAR
/* In ui_modes.c and ui_menu.c */
extern void _ui_drawDstarRecent(ui_state_t *ui_state);
extern void _ui_drawSettingsDstar(ui_state_t *ui_state);

#ifdef CONFIG_DSTAR_TX
static void _ui_dstarFormatRef(char out[9], uint8_t pfx, uint16_t num,
                               uint8_t mod, char cmd)
{
    static const char *const pfxs[3] = { "REF", "XRF", "DCS" };
    const char *p = pfxs[(pfx < 3u) ? pfx : 0u];
    uint16_t n = (num >= 1u && num <= 999u) ? num : 1u;
    char m = (mod >= 1u && mod <= 4u) ? (char)('A' + mod - 1u) : 'C';
    snprintf(out, 9, "%s%03u%c%c", p, (unsigned)n, m, cmd);
}

static void _ui_dstarApplyHotspot(void)
{
    if (!callsign_isSet(state.settings.callsign)) {
        ui_toast("Set callsign first", 2000, UI_TOAST_WARN);
        return;
    }
    /* RPT1 set here would override a repeater channel's own (its name) */
    if (!ui_vfoMode()) {
        ui_toast("Hotspot: VFO only", 2000, UI_TOAST_WARN);
        return;
    }
    char tmp[12];
    snprintf(tmp, sizeof(tmp), "%.6s B", state.settings.callsign);
    dstarTx_formatRpt(tmp, state.settings.dstarTxRpt1);
    snprintf(tmp, sizeof(tmp), "%.6s G", state.settings.callsign);
    dstarTx_formatRpt(tmp, state.settings.dstarTxRpt2);
    ui_toast("Hotspot B/G set", 2000, UI_TOAST_OK);
}
#endif

/* Pending * or # in D-STAR */
static keyboard_t dstarPendingKey;

/**
 * D-STAR keys on the main screens:
 * - RED (ESC): skip active call; when idle, normal VFO/MEM switch.
 * - * short (release): cycle UR between set UR / Link / Unlink / Info / Echo.
 * - * long: open compact reflector picker.
 * - # short (release): set one-shot reply UR to last heard station.
 * - # long: reset UR to CQCQCQ & clear one-shot.
 * - 0: open recent D-STAR calls screen.
 */
static bool _ui_dstarKeys(kbd_msg_t msg)
{
    if (state.channel.mode != OPMODE_DSTAR) {
        dstarPendingKey = 0;
        return false;
    }

    if ((dstarPendingKey != 0) && ((msg.keys & dstarPendingKey) == 0)) {
        keyboard_t pk = dstarPendingKey;
        dstarPendingKey = 0;
#ifdef CONFIG_DSTAR_TX
        if (pk == KEY_STAR) {
            static uint8_t urCycle = 0;
            char cmd[9] = "";
            /* No command pending (sent or cleared): start again at Link */
            if (!dstarStatus_getOneShotUr(cmd))
                urCycle = 0;
            urCycle = (uint8_t)((urCycle + 1u) % 5u);
            const char *label = "UR: CQCQCQ";
            char toastBuf[24];
            switch (urCycle) {
                case 0:
                    /* Back to the UR as set, a custom one kept */
                    dstarStatus_clearOneShotUr();
                    if (state.settings.dstarTxUr[0] != '\0') {
                        snprintf(toastBuf, sizeof(toastBuf), "UR: %.8s",
                                 state.settings.dstarTxUr);
                        label = toastBuf;
                    }
                    break;
                case 1:
                    _ui_dstarFormatRef(cmd, state.settings.dstarRefPrefix,
                                       state.settings.dstarRefNum,
                                       state.settings.dstarRefMod, 'L');
                    dstarStatus_setOneShotUr(cmd);
                    snprintf(toastBuf, sizeof(toastBuf), "Link %s", cmd);
                    label = toastBuf;
                    break;
                case 2:
                    dstarStatus_setOneShotUr("       U");
                    label = "Cmd: Unlink (U)";
                    break;
                case 3:
                    dstarStatus_setOneShotUr("       I");
                    label = "Cmd: Info (I)";
                    break;
                default:
                    dstarStatus_setOneShotUr("       E");
                    label = "Cmd: Echo (E)";
                    break;
            }
            ui_toast(label, 2000, UI_TOAST_INFO);
        } else if (pk == KEY_HASH) {
            struct dstarStatusCall r;
            if (dstarStatus_recent(0, &r) && r.call.my[0] != '\0') {
                char t[24];
                dstarStatus_setOneShotUr(r.call.my);
                snprintf(t, sizeof(t), "Reply: %.8s", r.call.my);
                ui_toast(t, 2000, UI_TOAST_OK);
            } else {
                ui_toast("No station heard", 1500, UI_TOAST_WARN);
            }
        }
#else
        (void)pk;
#endif
        if (msg.keys == 0)
            return true;
    }

    if (msg.long_press) {
#ifdef CONFIG_DSTAR_TX
        if (msg.keys & KEY_STAR) {
            dstarPendingKey = 0;
            ui_state.last_main_state = state.ui_screen;
            ui_state.dstar_ref_field = 0;
            ui_state.dstar_ref_prefix =
                (state.settings.dstarRefPrefix < 3u)
                    ? state.settings.dstarRefPrefix : 0u;
            ui_state.dstar_ref_num =
                (state.settings.dstarRefNum >= 1u
                 && state.settings.dstarRefNum <= 999u)
                    ? state.settings.dstarRefNum : 1u;
            ui_state.dstar_ref_mod =
                (state.settings.dstarRefMod >= 1u
                 && state.settings.dstarRefMod <= 4u)
                    ? state.settings.dstarRefMod : 3u;
            state.ui_screen = DSTAR_REF_PICK;
            return true;
        }
        if (msg.keys & KEY_HASH) {
            dstarPendingKey = 0;
            snprintf(state.settings.dstarTxUr,
                     sizeof(state.settings.dstarTxUr), "CQCQCQ");
            dstarStatus_clearOneShotUr();
            ui_toast("UR: CQCQCQ", 1500, UI_TOAST_INFO);
            return true;
        }
#endif
        return false;
    }

    if (msg.keys & KEY_ESC) {
        if (dstarStatus_active()) {
            dstarStatus_requestSkip();
            dstarSpeech_drop();
            return true;
        }
        return false;
    }
    if (msg.keys & KEY_STAR) {
        dstarPendingKey = KEY_STAR;
        return true;
    }
    if (msg.keys & KEY_HASH) {
        dstarPendingKey = KEY_HASH;
        return true;
    }
    if (msg.keys & KEY_0) {
        ui_state.last_main_state = state.ui_screen;
        ui_state.menu_selected = 0;
        state.ui_screen = DSTAR_RECENT;
        return true;
    }
    return false;
}
#endif

int _ui_handleToneSelectScroll(bool direction_up);

#ifdef CONFIG_SELFTEST
static void _ui_menuBack(uint8_t prev_state);

/** Open the self test on the parts page, running the checks */
static void _ui_selfTestOpen(void)
{
    ui_state.selftest_page = SELFTEST_PAGE_PARTS;
    ui_state.selftest_scroll = 0;
    ui_state.selftest_keys_seen = 0;
    ui_state.selftest_keys_last = 0;
    ui_state.selftest_keys_long = false;
    ui_state.selftest_count = (uint8_t)selftest_run(ui_state.selftest_items,
                                                    SELFTEST_ITEMS);
    state.ui_screen = SELF_TEST;
}

/** Go to a page of the self test */
static void _ui_selfTestPage(uint8_t page)
{
    // The microphone level is measured only while it is captured
    audio_setMicMonitor(page == SELFTEST_PAGE_LIVE);
    ui_state.selftest_page = page;
    ui_state.selftest_scroll = 0;
}

/**
 * Keys of the self test. Long red leaves, long * and # change page from
 * any page. On the keys page every other key is only shown. On the others
 * short red leaves too, * and # change page, up and down scroll, and green
 * runs the checks again.
 */
/* Red twice within this long leaves the keys page of the self test */
#define SELFTEST_RED_TWICE_MS 1500

static void _ui_selfTestKey(kbd_msg_t msg)
{
    uint8_t page = ui_state.selftest_page;

    if(msg.keys == 0)
        return;

    // A held key that changed page at its press does not change it again
    static bool paged;
    if(msg.long_press && paged)
        return;
    paged = false;

    if(page == SELFTEST_PAGE_KEYS)
    {
        ui_state.selftest_keys_seen |= msg.keys;
        ui_state.selftest_keys_last = msg.keys;
        ui_state.selftest_keys_long = msg.long_press;
    }

    bool keysPage = page == SELFTEST_PAGE_KEYS;
    bool pageKey = msg.long_press || !keysPage;

    // On the keys page red twice in a row also leaves: the first press is
    // tested as any key, the second soon after leaves
    static long long lastRed;
    if(keysPage && (msg.keys == KEY_ESC) && !msg.long_press)
    {
        long long now = getTick();
        if((lastRed != 0) && (now - lastRed) <= SELFTEST_RED_TWICE_MS)
            pageKey = true;
        lastRed = now;
    }
    else if(keysPage && (msg.keys != 0))
        lastRed = 0;

    if((msg.keys & KEY_ESC) && pageKey)
    {
        _ui_selfTestPage(SELFTEST_PAGE_PARTS);
        audio_setMicMonitor(false);
        _ui_menuBack(MENU_TOP);
    }
    else if((msg.keys & (KEY_HASH | KEY_STAR)) && pageKey)
    {
        uint8_t step = (msg.keys & KEY_HASH) ? 1 : SELFTEST_PAGES - 1;
        _ui_selfTestPage((page + step) % SELFTEST_PAGES);
        paged = !msg.long_press;
    }
    else if(keysPage || msg.long_press)
        return;
    else if(msg.keys & (KEY_UP | KNOB_LEFT))
    {
        if(ui_state.selftest_scroll > 0)
            ui_state.selftest_scroll--;
    }
    else if(msg.keys & (KEY_DOWN | KNOB_RIGHT))
        ui_state.selftest_scroll++;
    else if((msg.keys & KEY_ENTER) && page == SELFTEST_PAGE_PARTS)
        ui_state.selftest_count =
            (uint8_t)selftest_run(ui_state.selftest_items, SELFTEST_ITEMS);
}
#endif

/* Tone picker: digits typed to jump are forgotten after this long */
#define TONE_PICK_DIGITS_MS 2000

static bool _ui_fmSettingNeedsFmMode(uint8_t item)
{
    return (item == FM_WIDTH) || (item == FM_TX_TONE)
        || (item == FM_RX_TONE) || (item == FM_TSQ);
}

/**
 * Green on TX tone or RX tone in Settings > FM: the kinds of tone, on the
 * one in use.
 */
static void _ui_tonePickOpen(bool tx, bool both)
{
    if(state.channel.mode != OPMODE_FM)
    {
        ui_toast("FM mode only", 1500, UI_TOAST_WARN);
        return;
    }

    const channel_t *ch = &state.channel;

    ui_state.tone_pick_tx = tx;
    ui_state.tone_pick_both = both;
    ui_state.tone_pick_pos = (tx || both) ? _ui_tonePickPos(ch->fm.txToneEn,
                                                            ch->fm.txTone,
                                                            ch->txDcs,
                                                            ch->txDcsInv)
                                          : _ui_tonePickPos(ch->fm.rxToneEn,
                                                            ch->fm.rxTone,
                                                            ch->rxDcs,
                                                            ch->rxDcsInv);
    ui_state.tone_pick_kind = _ui_tonePickKind(ui_state.tone_pick_pos);
    ui_state.tone_pick_list = false;
    ui_state.tone_pick_digits[0] = '\0';
    state.ui_screen = TONE_PICK;
}

/** The choice selected becomes the channel's TX, RX, or both (TSQ) tone */
static void _ui_tonePickApply(bool both)
{
    if(state.channel.mode != OPMODE_FM)
        return;

    bool en, dcs, inv;
    uint8_t idx;

    _ui_tonePickGet(ui_state.tone_pick_pos, &en, &idx, &dcs, &inv);
    if(both || ui_state.tone_pick_both || ui_state.tone_pick_tx)
    {
        state.channel.fm.txToneEn = en;
        if(en)
        {
            state.channel.fm.txTone = idx;
            state.channel.txDcs = dcs;
            state.channel.txDcsInv = inv;
        }
    }
    if(both || ui_state.tone_pick_both || !ui_state.tone_pick_tx)
    {
        state.channel.fm.rxToneEn = en;
        if(en)
        {
            state.channel.fm.rxTone = idx;
            state.channel.rxDcs = dcs;
            state.channel.rxDcsInv = inv;
        }
    }
}

/** Open the list of a kind, on the choice in it if it has it */
static void _ui_tonePickList(uint8_t kind)
{
    ui_state.tone_pick_kind = kind;
    ui_state.tone_pick_list = true;
    ui_state.tone_pick_digits[0] = '\0';
    if(_ui_tonePickKind(ui_state.tone_pick_pos) != kind)
        ui_state.tone_pick_pos = _ui_tonePickStart(kind);
}

/**
 * Keys of the tone picker. On the kinds: up and down, green opens the kind's
 * list (Off is used at once), 1 to 3 open CTCSS, DCS and DCS inverted
 * straight away. In a list: up and down move one, * cycles kind, # applies
 * to both TX & RX (TSQ), numbers jump to the tone or code starting with them
 * (885 for 88.5, 2541 for 254.1, 023 for D023; one that no tone goes on with
 * starts again), green picks, red back to the kinds.
 */
static void _ui_tonePickKey(kbd_msg_t msg, bool *sync_rtx)
{
    uint8_t kinds = _ui_tonePickKinds();
    uint8_t kind = ui_state.tone_pick_kind;
    long long now = getTick();

    if((msg.keys == 0) || msg.long_press)
        return;

    if(!ui_state.tone_pick_list)
    {
        if(input_isNumberPressed(msg))
        {
            uint8_t k = input_getPressedNumber(msg);
            if((k > TP_KIND_OFF) && (k < kinds))
                _ui_tonePickList(k);
        }
        else if(msg.keys & (KEY_UP | KNOB_LEFT))
            ui_state.tone_pick_kind = (kind + kinds - 1) % kinds;
        else if(msg.keys & (KEY_DOWN | KNOB_RIGHT))
            ui_state.tone_pick_kind = (kind + 1) % kinds;
        else if(msg.keys & (KEY_ENTER | KEY_HASH))
        {
            if(kind != TP_KIND_OFF)
            {
                _ui_tonePickList(kind);
                return;
            }
            ui_state.tone_pick_pos = 0;
            _ui_tonePickApply((msg.keys & KEY_HASH) != 0);
            *sync_rtx = true;
            state.ui_screen = SETTINGS_FM;
        }
        else if(msg.keys & KEY_ESC)
            state.ui_screen = SETTINGS_FM;
        return;
    }

    uint16_t start = _ui_tonePickStart(kind);
    uint16_t count = _ui_tonePickEnd(kind) - start;
    uint16_t i = ui_state.tone_pick_pos - start;

    if(input_isNumberPressed(msg))
    {
        size_t n = strlen(ui_state.tone_pick_digits);
        if((now - ui_state.tone_pick_tick > TONE_PICK_DIGITS_MS)
           || (n + 1 >= sizeof(ui_state.tone_pick_digits)))
            n = 0;
        ui_state.tone_pick_digits[n] = '0' + input_getPressedNumber(msg);
        ui_state.tone_pick_digits[n + 1] = '\0';
        ui_state.tone_pick_tick = now;
        int found = _ui_tonePickFind(kind, ui_state.tone_pick_digits);
        if((found < 0) && (n > 0))
        {
            ui_state.tone_pick_digits[0] = ui_state.tone_pick_digits[n];
            ui_state.tone_pick_digits[1] = '\0';
            found = _ui_tonePickFind(kind, ui_state.tone_pick_digits);
        }
        if(found >= 0)
            ui_state.tone_pick_pos = (uint16_t)found;
        return;
    }

    ui_state.tone_pick_digits[0] = '\0';

    if(msg.keys & (KEY_UP | KNOB_LEFT))
        ui_state.tone_pick_pos = start + (i + count - 1) % count;
    else if(msg.keys & (KEY_DOWN | KNOB_RIGHT))
        ui_state.tone_pick_pos = start + (i + 1) % count;
    else if(msg.keys & KEY_STAR)
    {
        // Cycle tone kind (not Off)
        uint8_t lists = kinds - 1;
        uint8_t k = (uint8_t)((kind - 1 + 1) % lists);
        _ui_tonePickList((uint8_t)(k + 1));
    }
    else if(msg.keys & KEY_HASH)
    {
        // Apply tone to BOTH TX and RX (TSQ)
        _ui_tonePickApply(true);
        ui_toast("Applied TX+RX", 1500, UI_TOAST_OK);
        *sync_rtx = true;
        state.ui_screen = SETTINGS_FM;
    }
    else if(msg.keys & KEY_ENTER)
    {
        _ui_tonePickApply(false);
        *sync_rtx = true;
        state.ui_screen = SETTINGS_FM;
    }
    else if(msg.keys & KEY_ESC)
    {
        ui_state.tone_pick_list = false;
        ui_state.tone_pick_digits[0] = '\0';
    }
}

/* Transmit powers to choose from, mW, rising */
static const uint32_t ui_powers[] =
{
#ifdef PLATFORM_C62
    5000, 6000, 7000, 8000, 9000, 10000
#else
    1000, 2500, 5000
#endif
};
#define UI_POWERS (sizeof(ui_powers) / sizeof(ui_powers[0]))

/**
 * The next transmit power up or down.
 *
 * @param mw: power in use.
 * @param step: 1 up, -1 down.
 * @param wrap: past the last one start over, else stay.
 */
static uint32_t _ui_nextPower(uint32_t mw, int step, bool wrap)
{
    int i = 0;
    while((i < (int)UI_POWERS - 1) && (mw > ui_powers[i]))
        i++;
    i += step;
    if(i < 0)
        i = wrap ? (int)UI_POWERS - 1 : 0;
    else if(i >= (int)UI_POWERS)
        i = wrap ? 0 : (int)UI_POWERS - 1;
    return ui_powers[i];
}

/** Step the current channel's transmit power */
static void _ui_stepPower(int step)
{
    enum vpQueueFlags queueFlags = vp_getVoiceLevelQueueFlags();
    state.channel.power = _ui_nextPower(state.channel.power,
                                        (step > 0) ? 1 : -1, false);
    vp_announcePower(state.channel.power, queueFlags);
}

/**
 * Change a setting of Settings > Radio that steps (not the offset).
 *
 * @param item: enum settingsRadioItems.
 * @param step: +1 or -1.
 */
static void _ui_changeRadioSetting(uint8_t item, int step)
{
    switch (item) {
        case R_POWER:
            _ui_stepPower(step);
            break;
        case R_TX_TIMEOUT:
            state.settings.txTimeout =
                (uint8_t)((state.settings.txTimeout + 4 + step) % 4);
            break;
        case R_FM_BCL:
            state.settings.fmBcl =
                (uint8_t)((state.settings.fmBcl + 3 + step) % 3);
            break;
#ifdef CONFIG_ROGER_BEEP
        case R_TALK_PERMIT:
            state.settings.talkPermit =
                (uint8_t)((state.settings.talkPermit + TALK_PERMIT_STYLES + step)
                          % TALK_PERMIT_STYLES);
            break;
        case R_ROGER_BEEP:
            state.settings.rogerBeep =
                (uint8_t)((state.settings.rogerBeep + ROGER_BEEP_STYLES + step)
                          % ROGER_BEEP_STYLES);
            break;
#endif
#ifdef CONFIG_VOX
        case R_VOX:
            state.settings.voxLevel =
                (uint8_t)((state.settings.voxLevel + VOX_LEVELS + 1 + step)
                          % (VOX_LEVELS + 1));
            break;
        case R_VOX_DELAY:
            state.settings.voxDelay =
                (uint8_t)((state.settings.voxDelay + VOX_DELAYS + step)
                          % VOX_DELAYS);
            break;
#endif
#ifdef CONFIG_SCAN
        case R_SCAN_RESUME:
        {
            /* Shown shortest wait first, Stop last */
            static const uint8_t order[SCAN_RESUME_NUM] = {
                SCAN_RESUME_CARRIER, SCAN_RESUME_TIME_2S, SCAN_RESUME_TIME,
                SCAN_RESUME_TIME_10S, SCAN_RESUME_TIME_15S,
                SCAN_RESUME_TIME_30S, SCAN_RESUME_STOP
            };
            uint8_t r = state.settings.scanResume & SCAN_RESUME_MASK;
            uint8_t pos = 0;
            for(uint8_t i = 0; i < SCAN_RESUME_NUM; i++)
                if(order[i] == r)
                    pos = i;
            pos = (uint8_t)((pos + SCAN_RESUME_NUM + step) % SCAN_RESUME_NUM);
            state.settings.scanResume =
                (uint8_t)((state.settings.scanResume & ~SCAN_RESUME_MASK)
                          | order[pos]);
            break;
        }
        case R_SCAN_SPEED:
        {
            uint8_t sp = (state.settings.scanResume & SCAN_SPEED_MASK)
                       >> SCAN_SPEED_SHIFT;
            sp = (uint8_t)((sp + SCAN_SPEED_NUM + step) % SCAN_SPEED_NUM);
            state.settings.scanResume =
                (uint8_t)((state.settings.scanResume & ~SCAN_SPEED_MASK)
                          | (sp << SCAN_SPEED_SHIFT));
            break;
        }
        case R_SCAN_MODES:
            state.settings.scanAllModes = !state.settings.scanAllModes;
            break;
#endif
        case R_DIG_RX_BOOST:
            state.settings.digRxBoost =
                (uint8_t)((state.settings.digRxBoost + 3 + step) % 3);
            break;
        case R_DIG_MIC_GAIN:
            state.settings.digMicGain =
                (uint8_t)((state.settings.digMicGain + 4 + step) % 4);
            break;
        case R_STARTUP_SND:
            state.settings.startupSoundOff = !state.settings.startupSoundOff;
            break;
        case R_KEY_BEEP:
            state.settings.keyBeep = !state.settings.keyBeep;
            break;
        case R_P1_SHORT:
            state.settings.keyP1Short =
                (uint8_t)((state.settings.keyP1Short + PKEY_COUNT + step)
                          % PKEY_COUNT);
            break;
        case R_P1_LONG:
            state.settings.keyP1Long =
                (uint8_t)((state.settings.keyP1Long + PKEY_COUNT + step)
                          % PKEY_COUNT);
            break;
        case R_P2_SHORT:
            state.settings.keyP2Short =
                (uint8_t)((state.settings.keyP2Short + PKEY_COUNT + step)
                          % PKEY_COUNT);
            break;
        case R_P2_LONG:
            state.settings.keyP2Long =
                (uint8_t)((state.settings.keyP2Long + PKEY_COUNT + step)
                          % PKEY_COUNT);
            break;
        default:
            (void)step;
            break;
    }
}

static void _ui_changeFmSetting(uint8_t item, int step)
{
    if(_ui_fmSettingNeedsFmMode(item) && (state.channel.mode != OPMODE_FM))
    {
        ui_toast("FM mode only", 1500, UI_TOAST_WARN);
        return;
    }

    enum vpQueueFlags queueFlags = vp_getVoiceLevelQueueFlags();

    switch(item)
    {
        case FM_SQUELCH:
        {
            uint8_t sql = state_sqlLevel(&state);
            if((step < 0) && (sql > 0))
                state_setSqlLevel(&state, --sql);
            else if((step > 0) && (sql < SETTINGS_SQL_MAX))
                state_setSqlLevel(&state, ++sql);
            vp_announceSquelch(sql, queueFlags);
            break;
        }

#ifdef CONFIG_RX_NR
        case FM_NR_FM:
        case FM_NR_AM:
        {
            bool am = (item == FM_NR_AM);
            int most = audio_rxNrLevels();
            int level = settings_rxNr(&state.settings, am);
            // Set to one the radio no longer has the data of
            if(level > most)
                level = most;
            level += step;
            if((level >= 0) && (level <= most))
                settings_setRxNr(&state.settings, am, (uint8_t)level);
            break;
        }
#endif

        case FM_WIDTH:
            state.channel.bandwidth = (state.channel.bandwidth == BW_12_5)
                                    ? BW_25 : BW_12_5;
            vp_announceBandwidth(state.channel.bandwidth, queueFlags);
            break;

        case FM_TX_TONE: {
            uint8_t idx = state.channel.fm.txTone;
            bool dcs = state.channel.txDcs, inv = state.channel.txDcsInv;
            _ui_stepTone(&idx, &dcs, &inv, step);
            state.channel.fm.txTone = idx;
            state.channel.txDcs = dcs;
            state.channel.txDcsInv = inv;
            vp_announceCTCSS(state.channel.fm.rxToneEn,
                             state.channel.fm.rxTone,
                             state.channel.fm.txToneEn,
                             state.channel.fm.txTone, queueFlags);
            break;
        }

#ifdef CONFIG_DTMF
        case FM_TX_HASH:
            state.settings.txHash1750 = !state.settings.txHash1750;
            break;
#endif
#ifdef CONFIG_TETRA_CALLREC
        case FM_SAVE_CALLS:
            _ui_toggleSaveMode(OPMODE_FM);
            break;
#endif

        case FM_RX_TONE: {
            uint8_t idx = state.channel.fm.rxTone;
            bool dcs = state.channel.rxDcs, inv = state.channel.rxDcsInv;
            _ui_stepTone(&idx, &dcs, &inv, step);
            state.channel.fm.rxTone = idx;
            state.channel.rxDcs = dcs;
            state.channel.rxDcsInv = inv;
            vp_announceCTCSS(state.channel.fm.rxToneEn,
                             state.channel.fm.rxTone,
                             state.channel.fm.txToneEn,
                             state.channel.fm.txTone, queueFlags);
            break;
        }

        default:
            break;
    }
}

#if defined(CONFIG_SCAN) || defined(CONFIG_FAST_COPY)
static void _ui_rscanApplyToneToChannel(channel_t *ch, uint16_t tone)
{
    if(tone == 0)
    {
        ch->fm.rxToneEn = 0;
        ch->fm.txToneEn = 0;
        return;
    }

    uint8_t idx = 0;
    bool dcs = (tone & RTX_TONE_DCS) != 0;
    if(dcs)
    {
        for(uint8_t i = 0; i < DCS_CODE_NUM; i++)
        {
            if(dcs_code[i] == (tone & 0x1ffu))
                idx = i;
        }
    }
    else
    {
        uint16_t best = 0xffff;
        for(uint8_t i = 0; i < CTCSS_FREQ_NUM; i++)
        {
            uint16_t d = (ctcss_tone[i] > tone) ? (uint16_t)(ctcss_tone[i] - tone)
                                                : (uint16_t)(tone - ctcss_tone[i]);
            if(d < best)
            {
                best = d;
                idx = i;
            }
        }
    }
    bool inv = (tone & RTX_TONE_DCS_INV) != 0;
    ch->fm.rxToneEn = 1;
    ch->fm.txToneEn = 1;
    ch->fm.rxTone = idx;
    ch->fm.txTone = idx;
    ch->rxDcs = dcs ? 1 : 0;
    ch->txDcs = dcs ? 1 : 0;
    ch->rxDcsInv = (dcs && inv) ? 1 : 0;
    ch->txDcsInv = (dcs && inv) ? 1 : 0;
}
#endif

#ifdef CONFIG_FAST_COPY
/* In ui_modes.c */
extern void _ui_drawFastCopy(ui_state_t *ui_state);

/**
 * Long * in FM, on the main screens: fast copy, reading the frequency and
 * tone of a radio transmitting next to this one.
 *
 * @return true if the key was used.
 */
static bool _ui_fastCopyKey(kbd_msg_t msg)
{
    if((state.channel.mode != OPMODE_FM) || !msg.long_press
       || (msg.keys != KEY_STAR))
        return false;

    ui_state.last_main_state = state.ui_screen;
    fastCopy_start();
    state.ui_screen = FAST_COPY;
    return true;
}

/**
 * Copy what fast copy found into the VFO, and go to VFO mode.
 */
static void _ui_fastCopyApply(bool *sync_rtx)
{
    struct fastCopyResult r;
    fastCopy_get(&r);
    if(r.state != FAST_COPY_FOUND)
        return;

    // From memory mode: the VFO, which then takes the copy
    if(ui_state.last_main_state == MAIN_MEM)
        state.channel = state.vfo_channel;

    freq_t hz = fastCopy_channel(r.hz);
    state.channel.mode = OPMODE_FM;
    state.channel.rx_frequency = hz;
    state.channel.tx_frequency = hz;
    // Not in the airband, never transmitted on: the flag would stay set
    // when the VFO leaves it
    state.channel.rx_only = _ui_freq_check_vfo(hz) ? 0 : 1;
    _ui_rscanApplyToneToChannel(&state.channel, r.toneFound ? r.tone : 0);
    state.reverse = false;
    state.vfo_channel = state.channel;
    state.ui_screen = MAIN_VFO;
    state.txDisable = false;
    *sync_rtx = true;
}
#endif

#ifdef CONFIG_SCAN
/*
 * Scan, from a long 0: memory mode goes through the memory channels of the
 * mode in use (FM, M17, DMR or NXDN), or of all four (Settings > FM > Scan),
 * VFO mode steps the FM frequency through its band. It hops on each status
 * update (100 ms) while nothing is heard, and stops on a call: the squelch
 * open in FM, a call decoded in the digital modes. A digital channel with
 * no carrier is left at once; with one, the scan waits a little for a call.
 * T mode is left out: its control channel always transmits.
 */

/* After a hop, before the signal there counts: the rtx thread retunes and
 * the RSSI filter settles (Settings > Scan > Speed: fast, normal, slow) */
static const uint16_t scanSettleMs[SCAN_SPEED_NUM] = { 90, 250, 500 };
/* After a hop to another mode: the mode starts (audio, receiver) */
#define SCAN_SWITCH_SETTLE_MS 300
/* A carrier on a digital channel: how long to wait for a call there. DMR
 * names a call from its header, else from a voice superframe (360 ms) */
#define SCAN_DMR_MS 900
#define SCAN_DIGITAL_MS 600
/* A carrier for the digital modes with the squelch off */
#define SCAN_CARRIER_DBM (-120)
/* A carrier on a channel with a receive tone: how long to wait for the
 * tone before going on */
#define SCAN_TONE_MS 600
/* Status updates in a row with the squelch open before stopping */
#define SCAN_OPENS 2
/* Carrier resume: going on once nothing is heard for this long */
#define SCAN_CARRIER_MS 2000

/** @return the scan's resume (Settings > Scan > Resume), enum scanResume */
static uint8_t _ui_scanResume(void)
{
    uint8_t r = state.settings.scanResume & SCAN_RESUME_MASK;
    return (r < SCAN_RESUME_NUM) ? r : SCAN_RESUME_CARRIER;
}

/** @return how long a time resume waits after stopping, 0 if not one */
static long long _ui_scanTimeMs(void)
{
    static const uint16_t ms[SCAN_RESUME_NUM] = {
        0, 5000, 0, 2000, 10000, 15000, 30000
    };
    return ms[_ui_scanResume()];
}

/** @return the wait after a hop, before the signal there counts */
static long long _ui_scanSettleMs(void)
{
    uint8_t sp = (state.settings.scanResume & SCAN_SPEED_MASK)
               >> SCAN_SPEED_SHIFT;
    return scanSettleMs[(sp < SCAN_SPEED_NUM) ? sp : 0];
}

/**
 * @return the number of memory channels, in the bank if one is in use.
 */
static uint16_t _ui_scanChannelCount(void)
{
    if(state.bank_enabled)
    {
        bankHdr_t bank = { 0 };
        cps_readBankHeader(&bank, state.bank);
        return bank.ch_count;
    }

    channel_t ch;
    uint16_t n = 0;
    while((n < 4096) && (cps_readChannel(&ch, n) != -1))
        n++;
    return n;
}

/* Inside CONFIG_SCAN: it counts the channels with _ui_scanChannelCount() */
#ifdef CONFIG_UI_FM_SCREEN
#define UI_MEMORY_BY_MODE
#endif

#ifdef UI_MEMORY_BY_MODE
/**
 * Read a memory channel by its index in memory mode (in the bank, if one is
 * active), without selecting it.
 *
 * @return -1 if there is no such channel.
 */
static int _ui_readMemoryChannel(int32_t idx, channel_t *ch)
{
    if(state.bank_enabled)
    {
        bankHdr_t bank = { 0 };
        cps_readBankHeader(&bank, state.bank);
        if((idx < 0) || (idx >= bank.ch_count))
            return -1;
        idx = cps_readBankData(state.bank, idx);
    }

    return cps_readChannel(ch, idx);
}

/**
 * Half-open range [lo, hi) scoped to the active zone (if idx is in the zone),
 * the channel list (if idx is in chlist), or the active bank.
 */
static void _ui_memoryRange(int32_t idx, int32_t *lo, int32_t *hi)
{
    if(state.bank_enabled)
    {
        bankHdr_t bank = { 0 };
        cps_readBankHeader(&bank, state.bank);
        *lo = 0;
        *hi = bank.ch_count;
        return;
    }
#ifdef CONFIG_MEMCH
    int32_t base = _ui_zoneBase();
    int32_t total = base + (int32_t)memch_count();
    if((idx >= base) && (memch_count() > 0))
    {
        *lo = base;
        *hi = total;
    }
    else if(base > 0)
    {
        *lo = 0;
        *hi = base;
    }
    else
    {
        *lo = 0;
        *hi = total;
    }
#else
    (void)idx;
    *lo = 0;
    *hi = (int32_t)_ui_scanChannelCount();
#endif
}

/**
 * First valid memory channel of ANY mode in [lo, hi), starting at from and
 * stepping by dir (+1 or -1), wrapping cleanly within [lo, hi).
 */
static int32_t _ui_memoryChannelInRange(int32_t lo, int32_t hi,
                                        int32_t from, int dir)
{
    int32_t count = hi - lo;
    if(count <= 0)
        return -1;
    int32_t rel = ((from - lo) % count + count) % count;
    channel_t ch;

    for(int32_t tries = 0; tries < count; tries++)
    {
        int32_t idx = lo + ((rel + dir * tries) % count + count) % count;
        if((_ui_readMemoryChannel(idx, &ch) != -1) && _ui_channel_valid(&ch))
            return idx;
    }

    return -1;
}

/**
 * First valid memory channel of a given mode in [lo, hi), starting at from
 * and stepping by dir (+1 or -1), wrapping within [lo, hi).
 */
static int32_t _ui_memoryChannelOfModeInRange(int32_t lo, int32_t hi,
                                              int32_t from, int dir,
                                              uint8_t mode)
{
    int32_t count = hi - lo;
    if(count <= 0)
        return -1;
    int32_t rel = ((from - lo) % count + count) % count;
    channel_t ch;

    for(int32_t tries = 0; tries < count; tries++)
    {
        int32_t idx = lo + ((rel + dir * tries) % count + count) % count;
        if((_ui_readMemoryChannel(idx, &ch) != -1) && (ch.mode == mode)
           && _ui_channel_valid(&ch))
            return idx;
    }

    return -1;
}

/**
 * The first memory channel of a mode from one on, in a direction, wrapping
 * around across all memory channels.
 */
static int32_t _ui_memoryChannelOfMode(int32_t from, int dir, uint8_t mode)
{
    uint16_t count = _ui_scanChannelCount();
    return _ui_memoryChannelOfModeInRange(0, (int32_t)count, from, dir, mode);
}

/* Last memory channel used overall and per mode, -1 for none yet */
static int16_t lastMemoryIndex = -1;
static int16_t memoryIndexOfMode[OPMODE_DSTAR + 1] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1
};

static void _ui_memoryNoteLoaded(int32_t idx, uint8_t mode)
{
    lastMemoryIndex = (int16_t)idx;
    if(mode <= OPMODE_DSTAR)
        memoryIndexOfMode[mode] = (int16_t)idx;
}

static void _ui_memoryIndicesInvalidate(void)
{
    lastMemoryIndex = -1;
    for(size_t i = 0; i < sizeof(memoryIndexOfMode) / sizeof(memoryIndexOfMode[0]); i++)
        memoryIndexOfMode[i] = -1;
}

/* Last VFO of each mode: red keeps to the mode it is in, both ways */
static channel_t vfoOfMode[OPMODE_DSTAR + 1];
static bool vfoOfModeSet[OPMODE_DSTAR + 1];

static void _ui_vfoModeCacheReset(void)
{
    memset(vfoOfModeSet, 0, sizeof(vfoOfModeSet));
}

/**
 * The VFO to go back to from memory mode: the last one of the memory
 * channel's mode, else one on the memory channel's frequency in that mode.
 */
static void _ui_fsm_vfoOfMode(void)
{
    uint8_t mode = state.channel.mode;
    if((mode > OPMODE_DSTAR) || (state.vfo_channel.mode == mode))
        return;

    if(vfoOfModeSet[mode])
    {
        state.vfo_channel = vfoOfMode[mode];
        return;
    }

    state.vfo_channel = state.channel;
    state.vfo_channel.name[0] = '\0';
    _ui_seedVfo(&state.vfo_channel, mode);
    if(airband_isAm(state.vfo_channel.rx_frequency))
        state.vfo_channel.tx_frequency = state.vfo_channel.rx_frequency;
    _ui_updateVfoRxOnly(&state.vfo_channel);
}

/**
 * Memory mode from the VFO: enters MAIN_MEM whenever any valid channel exists.
 * Prefers the last active memory channel (if matching mode), then a matching-
 * mode channel in the active zone, then the last/first valid channel of ANY
 * mode in the active zone, then falls back to the channel list.
 *
 * @return as _ui_fsm_loadChannel(), -1 only when no valid channel exists.
 */
static int _ui_fsm_enterMemory(bool *sync_rtx)
{
    uint8_t mode = state.channel.mode;
    channel_t ch;

    /* Exact match to the channel we just left for VFO (same mode) */
    if((lastMemoryIndex >= 0)
       && (_ui_readMemoryChannel(lastMemoryIndex, &ch) != -1)
       && (ch.mode == mode) && _ui_channel_valid(&ch))
        return _ui_fsm_loadChannel(lastMemoryIndex, sync_rtx);

#ifdef CONFIG_MEMCH
    if(!state.bank_enabled)
    {
        int32_t base = _ui_zoneBase();
        int32_t total = base + (int32_t)memch_count();
        int32_t idx = -1;

        /* 1. Active zone: matching mode (from last-used), then last/any valid */
        if(total > base)
        {
            int32_t start = base;
            if((mode <= OPMODE_DSTAR) && (memoryIndexOfMode[mode] >= base)
               && (memoryIndexOfMode[mode] < total))
                start = memoryIndexOfMode[mode];
            idx = _ui_memoryChannelOfModeInRange(base, total, start, 1, mode);
            if((idx < 0) && (lastMemoryIndex >= base)
               && (lastMemoryIndex < total))
                idx = _ui_memoryChannelInRange(base, total, lastMemoryIndex, 1);
            if(idx < 0)
                idx = _ui_memoryChannelInRange(base, total, base, 1);
        }

        /* 2. Fallback to chlist if active zone has no valid channel */
        if((idx < 0) && (base > 0))
        {
            int32_t start = 0;
            if((mode <= OPMODE_DSTAR) && (memoryIndexOfMode[mode] >= 0)
               && (memoryIndexOfMode[mode] < base))
                start = memoryIndexOfMode[mode];
            idx = _ui_memoryChannelOfModeInRange(0, base, start, 1, mode);
            if((idx < 0) && (lastMemoryIndex >= 0) && (lastMemoryIndex < base))
                idx = _ui_memoryChannelInRange(0, base, lastMemoryIndex, 1);
            if(idx < 0)
                idx = _ui_memoryChannelInRange(0, base, 0, 1);
        }

        if(idx < 0)
            return -1;
        return _ui_fsm_loadChannel((int16_t)idx, sync_rtx);
    }
#endif

    int32_t count = (int32_t)_ui_scanChannelCount();
    int32_t from = state.channel_index;
    if((mode <= OPMODE_DSTAR) && (memoryIndexOfMode[mode] >= 0))
        from = memoryIndexOfMode[mode];

    int32_t idx = _ui_memoryChannelOfModeInRange(0, count, from, 1, mode);
    if((idx < 0) && (lastMemoryIndex >= 0) && (lastMemoryIndex < count))
        idx = _ui_memoryChannelInRange(0, count, lastMemoryIndex, 1);
    if(idx < 0)
        idx = _ui_memoryChannelInRange(0, count, 0, 1);
    if(idx < 0)
        return -1;

    return _ui_fsm_loadChannel((int16_t)idx, sync_rtx);
}

/**
 * Configure state.channel as a clean VFO channel in mode `to` on its current
 * rx_frequency, clearing any stale memory channel name.
 */
static void _ui_seedCleanVfo(uint8_t to)
{
    _ui_seedVfo(&state.channel, to);
    if((to != OPMODE_FM) && (to != OPMODE_TETRA))
        state.channel.bandwidth = BW_12_5;
    state.channel.tx_frequency = state.channel.rx_frequency;
    state.channel.name[0] = '\0';
    _ui_updateVfoRxOnly(&state.channel);
#ifdef CONFIG_P25
    if(to == OPMODE_P25)
        _ui_p25VfoFreqChanged(&state.channel);
#endif
    state.vfo_channel = state.channel;
}

/**
 * A mode change on the main screens goes to the new mode's own place:
 * - In memory mode: searches the current zone (or chlist, if on chlist) for a
 *   stored channel of mode `to`. If none exists, transitions cleanly to
 *   MAIN_VFO with cleared channel name so MAIN_MEM never shows a stale
 *   channel name under the wrong protocol.
 * - In VFO mode: restores the last VFO of mode `to`, else seeds from a stored
 *   channel of mode `to`, else keeps the current frequency in MAIN_VFO.
 */
static bool _ui_fsm_toModePlace(uint8_t from, uint8_t to, bool *sync_rtx)
{
    if((from > OPMODE_DSTAR) || (to > OPMODE_DSTAR))
        return false;
    if(from == to)
        return true;

    if(state.ui_screen == MAIN_MEM)
    {
        memoryIndexOfMode[from] = state.channel_index;
        lastMemoryIndex = state.channel_index;

        int32_t lo = 0, hi = 0;
        _ui_memoryRange(state.channel_index, &lo, &hi);
        int32_t start = ((memoryIndexOfMode[to] >= lo)
                         && (memoryIndexOfMode[to] < hi))
                            ? memoryIndexOfMode[to]
                            : lo;
        int32_t idx = _ui_memoryChannelOfModeInRange(lo, hi, start, 1, to);
        if(idx >= 0)
            return _ui_fsm_loadChannel((int16_t)idx, sync_rtx) != -1;

        /* No stored channel of target mode in this zone/list: switch cleanly
         * to MAIN_VFO for ALL modes (never keep a stale channel name). */
        if(vfoOfModeSet[to])
        {
            state.channel = vfoOfMode[to];
            state.channel.name[0] = '\0';
            state.vfo_channel = state.channel;
        }
        else
        {
            _ui_seedCleanVfo(to);
        }
        state.ui_screen = MAIN_VFO;
        ui_state.last_main_state = MAIN_VFO;
        _ui_applyChannelFilters();
        *sync_rtx = true;
        return true;
    }

    vfoOfMode[from] = state.channel;
    vfoOfModeSet[from] = true;
    if(vfoOfModeSet[to])
    {
        state.channel = vfoOfMode[to];
        state.channel.name[0] = '\0';
    }
    else
    {
        channel_t ch;
        int32_t idx = -1;
#ifdef CONFIG_MEMCH
        if(!state.bank_enabled)
        {
            int32_t base = _ui_zoneBase();
            int32_t total = base + (int32_t)memch_count();
            if(total > base)
                idx = _ui_memoryChannelOfModeInRange(base, total, base, 1, to);
            if((idx < 0) && (base > 0))
                idx = _ui_memoryChannelOfModeInRange(0, base, 0, 1, to);
        }
        else
#endif
        {
            idx = _ui_memoryChannelOfMode(0, 1, to);
        }
        if((idx < 0) || (_ui_readMemoryChannel(idx, &ch) == -1))
        {
            _ui_seedCleanVfo(to);
            _ui_applyChannelFilters();
            *sync_rtx = true;
            return true;
        }
        state.channel = ch;
        state.channel.name[0] = '\0';
        _ui_seedVfo(&state.channel, to);
        if(airband_isAm(state.channel.rx_frequency))
            state.channel.tx_frequency = state.channel.rx_frequency;
        _ui_updateVfoRxOnly(&state.channel);
    }
    state.vfo_channel = state.channel;
    _ui_applyChannelFilters();
    *sync_rtx = true;
    return true;
}

/**
 * At power on: the frequency kept from the last power off, if it is a
 * channel of another mode (T mode on GMRS 1, FM on a TETRA carrier, as kept
 * by firmware before modes had places of their own), is replaced by the
 * first channel of the mode in use.
 */
static void _ui_checkStartChannel(void)
{
    uint8_t mode = state.channel.mode;
    if((mode != OPMODE_FM) && (mode != OPMODE_TETRA))
        return;

    uint16_t count = _ui_scanChannelCount();
    bool own = false, other = false;
    channel_t ch;
    for(uint16_t i = 0; i < count; i++)
    {
        if(_ui_readMemoryChannel(i, &ch) == -1)
            break;
        if(ch.rx_frequency != state.channel.rx_frequency)
            continue;
        if(ch.mode == mode)
            own = true;
        else
            other = true;
    }
    if(!other || own)
        return;

    int32_t idx = _ui_memoryChannelOfMode(0, 1, mode);
    if((idx < 0) || (_ui_readMemoryChannel(idx, &ch) == -1))
        return;
    state.channel = ch;
    state.channel.name[0] = '\0';
    if(airband_isAm(state.channel.rx_frequency))
        state.channel.tx_frequency = state.channel.rx_frequency;
    _ui_updateVfoRxOnly(&state.channel);
    state.vfo_channel = state.channel;
}

/**
 * Up or down in memory mode: steps through all valid channels of the active
 * zone (or channel list/bank) regardless of protocol, wrapping cleanly.
 *
 * @param dir: +1 or -1.
 */
static void _ui_fsm_stepMemory(int dir, bool *sync_rtx)
{
    int32_t lo = 0, hi = 0;
    _ui_memoryRange(state.channel_index, &lo, &hi);
    int32_t idx = _ui_memoryChannelInRange(lo, hi,
                                           (int32_t)state.channel_index + dir,
                                           dir);
    if(idx >= 0)
        _ui_fsm_loadChannel((int16_t)idx, sync_rtx);
}
#endif /* UI_MEMORY_BY_MODE */

/** @return true if memory scan supports this mode (not TETRA) */
static bool _ui_scanModeSupported(uint8_t mode)
{
    switch(mode)
    {
        case OPMODE_FM:
        #ifdef CONFIG_M17
        case OPMODE_M17:
        #endif
        #ifdef CONFIG_DMR_RX
        case OPMODE_DMR:
        #endif
        #ifdef CONFIG_NXDN_RX
        case OPMODE_NXDN:
        #endif
        #ifdef CONFIG_P25
        case OPMODE_P25:
        #endif
        #ifdef CONFIG_YSF
        case OPMODE_YSF:
        #endif
        #ifdef CONFIG_DSTAR
        case OPMODE_DSTAR:
        #endif
            return true;
        default:
            return false;
    }
}

/** @return true for a mode whose channels the scan goes through */
static bool _ui_scanModeOk(uint8_t mode)
{
    if(state.ui_screen != MAIN_MEM)
        return mode == OPMODE_FM;
    if(!_ui_scanModeSupported(mode))
        return false;
    return state.settings.scanAllModes || (mode == ui_state.scan_mode);
}

/**
 * @return true while a call is heard: the squelch open in FM, a call
 * decoded in M17, DMR, NXDN, P25 and YSF.
 */
static bool _ui_scanHeard(void)
{
    switch(state.channel.mode)
    {
        #ifdef CONFIG_DMR_RX
        case OPMODE_DMR:
        {
            struct dmrStatus ds;
            dmr_getStatus(&ds);
            for(int i = 0; i < 3; i++)
                if(ds.slot[i].active)
                    return true;
            return false;
        }
        #endif
        #ifdef CONFIG_NXDN_RX
        case OPMODE_NXDN:
        {
            struct nxdnStatus ns;
            nxdn_getStatus(&ns);
            return ns.current.active;
        }
        #endif
        #ifdef CONFIG_P25
        case OPMODE_P25:
            return p25Status_active();
        #endif
        #ifdef CONFIG_YSF
        case OPMODE_YSF:
            return ysf_statusActive();
        #endif
        #ifdef CONFIG_DSTAR
        case OPMODE_DSTAR:
            return dstarStatus_active();
        #endif
        default:
            return rtx_rxSquelchOpen();
    }
}

/**
 * The next memory channel of the modes scanned: of the current zone only,
 * with the zones (core/memch.h)
 */
static void _ui_scanHopMemory(bool *sync_rtx)
{
    int32_t count = ui_state.scan_count;
    int32_t base = 0;
#ifdef CONFIG_MEMCH
    if(!state.bank_enabled)
        base = _ui_zoneBase();
#endif
    int32_t idx = state.channel_index - base;
    uint8_t mode = state.channel.mode;

    // Started on a list channel: from the zone's first, or last
    if((idx < 0) || (idx >= count))
        idx = (ui_state.scan_dir > 0) ? -1 : count;
    for(int32_t tries = 0; tries < count; tries++)
    {
        idx = (idx + ui_state.scan_dir + count) % count;
        channel_t ch;
        if((_ui_readMemoryChannel(base + idx, &ch) == -1)
           || !_ui_scanModeOk(ch.mode))
            continue;
        if((_ui_fsm_loadChannel((int16_t)(base + idx), sync_rtx) != -1)
           && (state.channel_index == base + idx))
            break;
    }
    ui_state.scan_switched = (state.channel.mode != mode);
}

/** The next frequency, one step on, within the band of the current one */
static void _ui_scanHopVfo(bool *sync_rtx)
{
    const hwInfo_t *hw = platform_getHwInfo();
    freq_t rx = state.channel.rx_frequency;
    freq_t step = freq_steps[state.step_index];
    freq_t lo = hw->uhf_minFreq * 1000000u;
    freq_t hi = hw->uhf_maxFreq * 1000000u;

    if(airband_isAm(rx))
    {
        lo = AIRBAND_MIN_HZ;
        hi = AIRBAND_MAX_HZ - step;
    }
    else if(hw->vhf_band && (rx <= hw->vhf_maxFreq * 1000000u))
    {
        lo = hw->vhf_minFreq * 1000000u;
        hi = hw->vhf_maxFreq * 1000000u;
        // On its own side of the airband, where the VHF range spans it
        if(rx < AIRBAND_MIN_HZ)
            hi = AIRBAND_MIN_HZ - step;
        else if(lo < AIRBAND_MAX_HZ)
            lo = AIRBAND_MAX_HZ;
    }

    if(ui_state.scan_dir > 0)
        rx = (rx + step > hi) ? lo : airband_step(rx, step, true);
    else
        rx = (rx < lo + step) ? hi : airband_step(rx, step, false);

    freq_t tx = _ui_vfoTx(rx);
    state.channel.rx_frequency = rx;
    state.channel.tx_frequency = _ui_freq_check_limits(tx) ? tx : rx;
    state.vfo_channel = state.channel;
    *sync_rtx = true;
}

static void _ui_scanHop(long long now, bool *sync_rtx)
{
    ui_state.scan_switched = false;
    if(state.ui_screen == MAIN_MEM)
        _ui_scanHopMemory(sync_rtx);
    else
        _ui_scanHopVfo(sync_rtx);

    ui_state.scan_stopped = false;
    ui_state.scan_opens = 0;
    ui_state.scan_tick = now;
}

static void _ui_scanStop(void)
{
    ui_state.scan_on = false;
    ui_state.scan_stopped = false;
}

/**
 * Long 0 on the main screens: start scanning upwards. In memory mode from
 * FM, M17, DMR or NXDN, in VFO mode from FM.
 */
static void _ui_scanStart(bool *sync_rtx)
{
    ui_state.scan_mode = state.channel.mode;
    if(state.ui_screen != MAIN_MEM)
    {
        if(!_ui_scanModeOk(ui_state.scan_mode))
        {
            ui_toast("VFO scan: FM only", 2000, UI_TOAST_INFO);
            return;
        }
    }
#ifdef CONFIG_MEMCH
    // The zone scan: current zone's valid scannable slots
    // (a bank, emulator only, is scanned whole)
    if((state.ui_screen == MAIN_MEM) && !state.bank_enabled)
    {
        ui_state.scan_count = memch_count();
        if(ui_state.scan_count < 2)
        {
            ui_toast("Zone: 2 channels min", 2000, UI_TOAST_INFO);
            return;
        }
        uint16_t match = 0;
        if(state.settings.scanAllModes)
        {
            uint8_t firstMode = ui_state.scan_mode;
            bool picked = _ui_scanModeSupported(firstMode);
            for(uint16_t k = 0; k < ui_state.scan_count; k++)
            {
                channel_t ch;
                int slot = memch_nth(k);
                if((slot >= 0) && memch_read((uint16_t)slot, &ch)
                   && _ui_channel_valid(&ch)
                   && _ui_scanModeSupported(ch.mode))
                {
                    if(!picked)
                    {
                        firstMode = ch.mode;
                        picked = true;
                    }
                    match++;
                }
            }
            ui_state.scan_mode = firstMode;
        }
        else
        {
            if(_ui_scanModeSupported(ui_state.scan_mode))
            {
                for(uint16_t k = 0; k < ui_state.scan_count; k++)
                {
                    channel_t ch;
                    int slot = memch_nth(k);
                    if((slot >= 0) && memch_read((uint16_t)slot, &ch)
                       && _ui_channel_valid(&ch)
                       && (ch.mode == ui_state.scan_mode))
                        match++;
                }
            }
            // Started on a list channel or non-scannable mode (e.g. TETRA):
            // pick the first scannable mode that has >= 2 valid zone channels
            if((match < 2)
               && ((state.channel_index < _ui_zoneBase())
                   || !_ui_scanModeSupported(ui_state.scan_mode)))
            {
                uint16_t perMode[OPMODE_DSTAR + 1] = { 0 };
                for(uint16_t k = 0; k < ui_state.scan_count; k++)
                {
                    channel_t ch;
                    int slot = memch_nth(k);
                    if((slot >= 0) && memch_read((uint16_t)slot, &ch)
                       && _ui_channel_valid(&ch)
                       && _ui_scanModeSupported(ch.mode)
                       && (ch.mode <= OPMODE_DSTAR))
                    {
                        perMode[ch.mode]++;
                    }
                }
                for(uint16_t k = 0; k < ui_state.scan_count; k++)
                {
                    channel_t ch;
                    int slot = memch_nth(k);
                    if((slot >= 0) && memch_read((uint16_t)slot, &ch)
                       && _ui_channel_valid(&ch)
                       && _ui_scanModeSupported(ch.mode)
                       && (ch.mode <= OPMODE_DSTAR)
                       && (perMode[ch.mode] >= 2))
                    {
                        ui_state.scan_mode = ch.mode;
                        match = perMode[ch.mode];
                        break;
                    }
                }
            }
        }
        if(match < 2)
        {
            ui_toast("Zone: 2 scannable min", 2000, UI_TOAST_INFO);
            return;
        }
    }
#endif
    if(!_ui_scanModeOk(ui_state.scan_mode))
    {
        ui_toast("Scan: mode unsupported", 2000, UI_TOAST_INFO);
        return;
    }

#ifdef CONFIG_MEMCH
    if((state.ui_screen == MAIN_MEM) && state.bank_enabled)
#else
    if(state.ui_screen == MAIN_MEM)
#endif
    {
        ui_state.scan_count = _ui_scanChannelCount();
        if(ui_state.scan_count < 2)
        {
            ui_toast("Need 2 channels min", 2000, UI_TOAST_INFO);
            return;
        }
    }

    ui_state.scan_from_index = (int16_t)state.channel_index;
    ui_state.scan_from = state.channel;
    ui_state.scan_on = true;
    ui_state.scan_dir = 1;
    _ui_scanHop(getTick(), sync_rtx);
    if((state.channel.mode == OPMODE_FM)
       && spectrum_sqlOnNoise(state_sqlLevel(&state),
                              state.channel.rx_frequency))
        ui_toast("SQL raised for scan", 2000, UI_TOAST_INFO);
}

/** Stopped on the keypad: back on the channel it started from */
static void _ui_scanStopBack(bool *sync_rtx)
{
    _ui_scanStop();
    if(state.ui_screen == MAIN_MEM)
    {
        _ui_fsm_loadChannel(ui_state.scan_from_index, sync_rtx);
    }
    else
    {
        state.channel = ui_state.scan_from;
        state.vfo_channel = state.channel;
        *sync_rtx = true;
    }
}

/**
 * Keys while scanning: up and down turn it that way and hop at once; green
 * while it waits on a signal stops it there, any other key stops it back on
 * the channel it started from.
 *
 * @return true if the key was used.
 */
static bool _ui_scanKey(kbd_msg_t msg, bool *sync_rtx)
{
    if(!ui_state.scan_on)
        return false;

    // Releases, and the long press of the key that started it
    if((msg.keys == 0) || msg.long_press)
        return true;

    if(msg.keys & (KEY_UP | KNOB_RIGHT))
    {
        ui_state.scan_dir = 1;
        _ui_scanHop(getTick(), sync_rtx);
    }
    else if(msg.keys & (KEY_DOWN | KNOB_LEFT))
    {
        ui_state.scan_dir = -1;
        _ui_scanHop(getTick(), sync_rtx);
    }
    else if((msg.keys & KEY_ENTER) && ui_state.scan_stopped)
    {
        _ui_scanStop();
    }
    else
    {
        _ui_scanStopBack(sync_rtx);
    }
    return true;
}

/**
 * On each status update: hop on, stop on a signal, or go on after one.
 */
static void _ui_scanTick(long long now, bool *sync_rtx)
{
    if(!ui_state.scan_on)
        return;

    // Out of the main screens, out of the modes scanned (side key + 5) or
    // transmitting (PTT or VOX): over
    bool main = (state.ui_screen == MAIN_MEM) || (state.ui_screen == MAIN_VFO);
    bool tx = platform_getPttStatus()
           || (rtx_getCurrentStatus().opStatus == TX);
    if(!main || !_ui_scanModeOk(state.channel.mode) || tx)
    {
        _ui_scanStop();
        return;
    }

    bool fm = (state.channel.mode == OPMODE_FM);
    bool open = _ui_scanHeard();

    if(ui_state.scan_stopped)
    {
        if(open)
            ui_state.scan_heard = now;

        bool resume = false;
        if(_ui_scanTimeMs() > 0)
            resume = (now - ui_state.scan_tick) >= _ui_scanTimeMs();
        else
            resume = (now - ui_state.scan_heard) >= SCAN_CARRIER_MS;
        if(resume)
            _ui_scanHop(now, sync_rtx);
        return;
    }

    long long since = now - ui_state.scan_tick;
    long long settle = _ui_scanSettleMs();
    if(ui_state.scan_switched && (settle < SCAN_SWITCH_SETTLE_MS))
        settle = SCAN_SWITCH_SETTLE_MS;
    if(since < settle)
        return;

    if(open)
    {
        // A digital call is decoded: no need to see it twice
        if(fm && (++ui_state.scan_opens < SCAN_OPENS))
            return;
        if(_ui_scanResume() == SCAN_RESUME_STOP)
        {
            _ui_scanStop();
            return;
        }
        ui_state.scan_stopped = true;
        ui_state.scan_tick = now;
        ui_state.scan_heard = now;
        return;
    }
    ui_state.scan_opens = 0;

    // The squelch, but no lower than the noise: the C62's low levels are
    rssi_t sql = sql_levelToDbm(state_sqlLevel(&state));
    if((state_sqlLevel(&state) != 0) && (sql < SPECTRUM_SQL_FLOOR_DBM))
        sql = SPECTRUM_SQL_FLOOR_DBM;

    // A carrier, but the tone squelch is still closed: wait a little for
    // the tone, unless it is someone else's
    if(fm && state.channel.fm.rxToneEn && (rtx_getRssi() > sql + 1)
       && (since < SCAN_TONE_MS))
        return;

    // A carrier on a digital channel: wait a little for a call to be
    // decoded there; none, go on at once
    if(!fm)
    {
        rssi_t carrier = (state_sqlLevel(&state) == 0) ? SCAN_CARRIER_DBM
                                                        : sql;
        long long wait = (state.channel.mode == OPMODE_DMR) ? SCAN_DMR_MS
                                                            : SCAN_DIGITAL_MS;
        if(ui_state.scan_switched)
            wait += SCAN_SWITCH_SETTLE_MS;
        if((rtx_getRssi() > carrier) && (since < wait))
            return;
    }

    _ui_scanHop(now, sync_rtx);
}

/* Custom Range Scanner with live CTCSS/DCS readout (Menu > Range scan) */
static bool rscanActive = false;

static void _ui_rscanClearTone(void)
{
    ui_state.rscan_tone = 0;
    ui_state.rscan_cand_tone = 0;
    ui_state.rscan_cand_hits = 0;
}

#ifdef CONFIG_FAST_COPY
static uint16_t _ui_rscanSnapTone(uint16_t raw)
{
    if(raw == 0)
        return 0;
    if((raw & RTX_TONE_DCS) != 0)
        return raw;

    uint16_t bestDiff = 0xffff;
    uint16_t bestTone = 0;
    for(uint8_t i = 0; i < CTCSS_FREQ_NUM; i++)
    {
        uint16_t d = (ctcss_tone[i] > raw) ? (uint16_t)(ctcss_tone[i] - raw)
                                           : (uint16_t)(raw - ctcss_tone[i]);
        if(d < bestDiff)
        {
            bestDiff = d;
            bestTone = ctcss_tone[i];
        }
    }
    return (bestDiff <= 15u) ? bestTone : 0;
}

static bool _ui_rscanToneMatch(uint16_t a, uint16_t b)
{
    if((a == 0) || (b == 0))
        return false;
    if(((a & RTX_TONE_DCS) != 0) || ((b & RTX_TONE_DCS) != 0))
        return a == b;
    uint16_t d = (a > b) ? (uint16_t)(a - b) : (uint16_t)(b - a);
    return d <= 15u;
}
#endif

static void _ui_rscanStart(bool *sync_rtx)
{
    uint32_t lo = state.settings.scanRangeLo;
    uint32_t hi = state.settings.scanRangeHi;
    if((lo == 0) || (hi == 0) || (lo >= hi)
       || !_ui_freq_check_vfo(lo) || !_ui_freq_check_vfo(hi))
    {
        ui_toast("Invalid range", 2000, UI_TOAST_ERR);
        return;
    }

    if(spectrum_sqlOnNoise(settings_sqlLevel(&state.settings, lo), lo))
        ui_toast("SQL raised for scan", 2000, UI_TOAST_INFO);

    ui_state.rscan_saved = state.channel;
    ui_state.rscan_saved_scr = ui_state.last_main_state;
    state.channel.mode = OPMODE_FM;
    state.channel.rx_frequency = lo;
    state.channel.tx_frequency = lo;
    state.channel.rx_only = 1;
    state.channel.fm.rxToneEn = 0;
    state.channel.fm.txToneEn = 0;
    state.channel.name[0] = '\0';

    ui_state.rscan_busy = false;
    ui_state.rscan_dir = 1;
    ui_state.rscan_tick = getTick();
    ui_state.rscan_stop_tick = ui_state.rscan_tick;
    _ui_rscanClearTone();
    rscanActive = true;
    state.ui_screen = RANGE_SCAN;
    state.txDisable = true;
    *sync_rtx = true;
}

static void _ui_rscanStep(int dir, long long now, bool *sync_rtx)
{
    uint32_t lo = state.settings.scanRangeLo;
    uint32_t hi = state.settings.scanRangeHi;
    uint8_t si = (state.settings.scanRangeStep < n_freq_steps)
                     ? state.settings.scanRangeStep : 4;
    uint32_t step = freq_steps[si];
    uint32_t cur = state.channel.rx_frequency;

    if(dir >= 0)
    {
        if((cur + step > hi) || (cur + step < cur))
            cur = lo;
        else
            cur = airband_step(cur, step, true);
        if(!_ui_freq_check_vfo(cur))
        {
            const hwInfo_t *hw = platform_getHwInfo();
            uint32_t uhfMin = (hw != NULL && hw->uhf_band)
                                  ? (uint32_t)hw->uhf_minFreq * 1000000U : 0;
            if((uhfMin != 0) && (cur < uhfMin) && (uhfMin <= hi))
                cur = uhfMin;
            else
                cur = lo;
        }
    }
    else
    {
        if(cur < lo + step)
            cur = hi;
        else
            cur = airband_step(cur, step, false);
        if(!_ui_freq_check_vfo(cur))
        {
            const hwInfo_t *hw = platform_getHwInfo();
            uint32_t vhfMax = (hw != NULL && hw->vhf_band)
                                  ? (uint32_t)hw->vhf_maxFreq * 1000000U : 0;
            if((vhfMax != 0) && (cur > vhfMax) && (vhfMax >= lo))
                cur = vhfMax;
            else
                cur = hi;
        }
    }

    state.channel.rx_frequency = cur;
    state.channel.tx_frequency = cur;
    ui_state.rscan_busy = false;
    ui_state.rscan_tick = now;
    _ui_rscanClearTone();
    *sync_rtx = true;
}

static void _ui_rscanLeaveRestore(bool *sync_rtx)
{
    state.channel = ui_state.rscan_saved;
    ui_state.rscan_busy = false;
    _ui_rscanClearTone();
    rscanActive = false;
    *sync_rtx = true;
}

static void _ui_rscanTick(long long now, bool *sync_rtx)
{
    if(!rscanActive || (state.ui_screen != RANGE_SCAN))
        return;

    bool open = rtx_rxSquelchOpen();
    int dir = (ui_state.rscan_dir < 0) ? -1 : 1;
    if(ui_state.rscan_busy)
    {
        if(open)
        {
            ui_state.rscan_tick = now;
#ifdef CONFIG_FAST_COPY
            uint16_t raw = radio_readRxTone();
            if(raw != 0)
            {
                if((ui_state.rscan_cand_tone != 0)
                   && _ui_rscanToneMatch(raw, ui_state.rscan_cand_tone))
                {
                    if(ui_state.rscan_cand_hits < 2)
                        ui_state.rscan_cand_hits++;
                    if(ui_state.rscan_cand_hits >= 2)
                    {
                        uint16_t snapped = _ui_rscanSnapTone(raw);
                        if(snapped != 0)
                            ui_state.rscan_tone = snapped;
                    }
                }
                else
                {
                    ui_state.rscan_cand_tone = raw;
                    ui_state.rscan_cand_hits = 1;
                }
            }
#endif
        }
        if(_ui_scanResume() == SCAN_RESUME_STOP)
            return;
        bool resume = false;
        if(_ui_scanTimeMs() > 0)
            resume = (now - ui_state.rscan_stop_tick) >= _ui_scanTimeMs();
        else
            resume = !open && ((now - ui_state.rscan_tick) >= SCAN_CARRIER_MS);
        if(resume)
            _ui_rscanStep(dir, now, sync_rtx);
        return;
    }

    if((now - ui_state.rscan_tick) < _ui_scanSettleMs())
        return;

    if(open)
    {
        ui_state.rscan_busy = true;
        ui_state.rscan_tick = now;
        ui_state.rscan_stop_tick = now;
        _ui_rscanClearTone();
    }
    else
    {
        _ui_rscanStep(dir, now, sync_rtx);
    }
}
#endif

bool ui_scanActive(void)
{
#ifdef CONFIG_SCAN
    return rscanActive
        || (ui_state.scan_on && (state.channel.mode == OPMODE_FM));
#else
    return false;
#endif
}

/**
 * A frequency typed on a menu row in edit mode (Band scope Center, APRS
 * Custom, Dual watch, Range scan, Channel edit): digits add up in
 * new_rx_frequency, green takes it into *hz if the radio can tune it,
 * red drops it.
 */
static void _ui_freqTypeKeyEx(kbd_msg_t msg, uint32_t *hz, bool rxOnly)
{
    if(input_isNumberPressed(msg) && (ui_state.input_position < FREQ_DIGITS))
    {
        ui_state.input_position++;
        ui_state.new_rx_frequency = _ui_freq_add_digit(
            ui_state.new_rx_frequency, ui_state.input_position,
            input_getPressedNumber(msg));
    }
    else if((msg.keys & KEY_ENTER)
            && (rxOnly ? _ui_freq_check_rx_limits(ui_state.new_rx_frequency)
                       : _ui_freq_check_limits(ui_state.new_rx_frequency)))
    {
        *hz = ui_state.new_rx_frequency;
        ui_state.edit_mode = false;
    }
    else if(msg.keys & KEY_ESC)
        ui_state.edit_mode = false;
}

static void _ui_freqTypeKey(kbd_msg_t msg, uint32_t *hz)
{
    _ui_freqTypeKeyEx(msg, hz, false);
}

/** A frequency to receive on: also in the airband */
static void _ui_rxFreqTypeKey(kbd_msg_t msg, uint32_t *hz)
{
    if(airband_isAm(ui_state.new_rx_frequency))
        _ui_freqTypeKeyEx(msg, hz, true);
    else
        _ui_freqTypeKey(msg, hz);
}

#ifdef CONFIG_APRS
/* In ui_modes.c */
extern void _ui_drawAprsMenu(ui_state_t *ui_state);
extern void _ui_drawAprsList(ui_state_t *ui_state);
extern void _ui_drawAprsDetail(ui_state_t *ui_state);

static uint32_t aprsLastDigiSeq = 0;
static uint32_t aprsLastDropCount = 0;
static uint32_t aprsLastMsgGen = 0;

static void _ui_aprsSyncCursor(void)
{
    uint8_t n = aprs_heardCount();
    if(n == 0)
    {
        ui_state.menu_selected = 0;
        ui_state.aprs_cursor_call[0] = '\0';
        return;
    }
    aprs_station_t st;
    if(ui_state.aprs_cursor_call[0] != '\0')
    {
        for(uint8_t i = 0; i < n; i++)
        {
            if(aprs_heardGet(i, &st)
               && (strcmp(st.call, ui_state.aprs_cursor_call) == 0))
            {
                ui_state.menu_selected = i;
                return;
            }
        }
    }
    if(ui_state.menu_selected >= n)
        ui_state.menu_selected = (uint8_t)(n - 1u);
    if(aprs_heardGet(ui_state.menu_selected, &st))
        snprintf(ui_state.aprs_cursor_call, sizeof(ui_state.aprs_cursor_call),
                 "%s", st.call);
}

static void _ui_aprsFormatCoordE4(int32_t v, char *buf, size_t len)
{
    if(v == 0)
    {
        buf[0] = '\0';
        return;
    }
    bool neg = (v < 0);
    uint32_t a = (uint32_t)(neg ? -v : v);
    snprintf(buf, len, "%s%lu.%04lu", neg ? "-" : "",
             (unsigned long)(a / 10000u), (unsigned long)(a % 10000u));
}

static bool _ui_aprsParseCoordE4(const char *s, int32_t maxAbsE4, int32_t *out)
{
    if((s == NULL) || (s[0] == '\0'))
    {
        *out = 0;
        return true;
    }
    bool neg = false;
    if(*s == '-')
    {
        neg = true;
        s++;
    }
    if((*s == '\0') || ((*s < '0' || *s > '9') && *s != '.'))
        return false;
    uint32_t whole = 0;
    uint32_t frac = 0;
    uint32_t fracScale = 1000;
    bool seenDot = false;
    bool seenDigit = false;
    while(*s != '\0')
    {
        if(*s == '.')
        {
            if(seenDot)
                return false;
            seenDot = true;
        }
        else if((*s >= '0') && (*s <= '9'))
        {
            uint32_t d = (uint32_t)(*s - '0');
            seenDigit = true;
            if(!seenDot)
            {
                if(whole > 180u)
                    return false;
                whole = whole * 10u + d;
            }
            else if(fracScale > 0u)
            {
                frac += d * fracScale;
                fracScale /= 10u;
            }
        }
        else
        {
            return false;
        }
        s++;
    }
    if(!seenDigit)
        return false;
    int32_t val = (int32_t)(whole * 10000u + frac);
    if(val > maxAbsE4)
        return false;
    *out = neg ? -val : val;
    return true;
}

static void _ui_aprsStartNow(long long now, bool *sync_rtx)
{
    aprs_setMyCall(state.settings.callsign, state.settings.aprsSsid);
    aprs_setPath(state.settings.aprsPath);
    aprs_start();
    aprs_lastDigi(NULL, &aprsLastDigiSeq);
    aprsLastDropCount = aprs_txDropped();
    aprsLastMsgGen = aprs_msgGen();
    ui_state.aprs_cursor_call[0] = '\0';
    ui_state.aprs_bcn_next_tick =
        (aprs_beaconIntervalMs(state.settings.aprsBeaconInt) > 0U)
            ? (now + 5000LL) : 0;
    state.txDisable = true;
    *sync_rtx = true;
    ui_state.menu_selected = 0;
    state.ui_screen = APRS_LIST;
}

static void _ui_aprsSendBeacon(long long now)
{
    uint32_t vfoHz = (state.vfo_channel.rx_frequency != 0)
                         ? state.vfo_channel.rx_frequency
                         : state.channel.rx_frequency;
    enum aprsTxResult r = aprs_sendBeaconEx(
        state.settings.callsign,
        state.settings.aprsSsid,
        state.settings.aprsBeaconMsg,
        state.settings.aprsLatE4,
        state.settings.aprsLonE4,
        state.settings.aprsSymbol,
        state.settings.aprsPath,
        vfoHz,
        state.settings.aprsComment);
    switch(r)
    {
        case APRS_TX_OK:
            ui_toast("Beacon queued", 2000, UI_TOAST_OK);
            break;
        case APRS_TX_OFF:
            ui_toast("APRS off", 2000, UI_TOAST_WARN);
            break;
        case APRS_TX_BAD:
            ui_toast("Set callsign", 2000, UI_TOAST_WARN);
            break;
        case APRS_TX_BAND:
            ui_toast("Out of band", 2000, UI_TOAST_ERR);
            break;
        case APRS_TX_FULL:
            ui_toast("TX queue full", 2000, UI_TOAST_WARN);
            break;
        default:
            ui_toast("Beacon error", 2000, UI_TOAST_ERR);
            break;
    }
    uint32_t iv = aprs_beaconIntervalMs(state.settings.aprsBeaconInt);
    ui_state.aprs_bcn_next_tick = (iv > 0U) ? (now + (long long)iv) : 0;
}

static void _ui_takeAprsRequest(bool txOngoing, bool *sync_rtx)
{
    int8_t req = requestedAprs;
    if(req < 0)
        return;
    requestedAprs = -1;
    if(txOngoing || (rtx_getCurrentStatus().opStatus == TX))
        return;
    if(req == 1)
    {
        if(!aprs_requested())
        {
            if((state.ui_screen == MAIN_VFO) || (state.ui_screen == MAIN_MEM))
                ui_state.last_main_state = state.ui_screen;
            ui_state.edit_mode = false;
            macro_menu = false;
            _ui_aprsStartNow(getTick(), sync_rtx);
        }
    }
    else if(aprs_requested())
    {
        aprs_stop();
        *sync_rtx = true;
        state.ui_screen = (ui_state.last_main_state == MAIN_MEM) ? MAIN_MEM
                                                                 : MAIN_VFO;
        state.txDisable = false;
    }
}
#else
static void _ui_takeAprsRequest(bool txOngoing, bool *sync_rtx)
{
    (void)txOngoing;
    (void)sync_rtx;
    requestedAprs = -1;
}
#endif

/* Dual-Watch / Priority Channel engine (Menu > Dual watch) */
#define DW_INTERVAL_MS 1500
#define DW_DWELL_MS    120
#define DW_HANG_MS     1500

bool ui_dwActive(void)
{
    return ui_state.dw_active;
}

bool ui_pttToMain(void)
{
    bool stays = (state.ui_screen == MAIN_VFO)
              || (state.ui_screen == MAIN_MEM) || (state.ui_screen == LOW_BAT);
    #ifdef CONFIG_BCAST_FM
    stays = stays || (state.ui_screen == BCAST_FM);
    #endif
    #ifdef CONFIG_SELFTEST
    // It shows the PTT
    stays = stays || (state.ui_screen == SELF_TEST);
    #endif
    #ifdef CONFIG_PAGER
    // Receive only: PTT does nothing while the pager runs
    stays = stays || (state.ui_screen == PAGER_LOG);
    #endif
    return !stays;
}

static void _ui_dwRestore(bool *sync_rtx)
{
    if(!ui_state.dw_active)
        return;
    ui_state.dw_active = false;
    ui_state.dw_holding = false;
    ui_state.dw_tick = getTick();
    *sync_rtx = true;
}

static bool _ui_dwCanRun(void)
{
    if(!state.settings.dwEnabled || (state.settings.dwFreq == 0))
        return false;
    if(!_ui_freq_check_vfo(state.settings.dwFreq))
        return false;
    if((state.ui_screen != MAIN_VFO) && (state.ui_screen != MAIN_MEM))
        return false;
    if(state.channel.mode != OPMODE_FM)
        return false;
#ifdef CONFIG_UI_FM_SCREEN
    if(ui_state.ch_entry_digits > 0)
        return false;
#endif
    if(platform_getPttStatus() || (rtx_getCurrentStatus().opStatus == TX))
        return false;
#ifdef CONFIG_SCAN
    if(ui_state.scan_on)
        return false;
#endif
#ifdef CONFIG_APRS
    if(aprs_requested())
        return false;
#endif
#ifdef CONFIG_SPECTRUM
    if(spectrum_requested())
        return false;
#endif
#ifdef CONFIG_FAST_COPY
    if(fastCopy_requested())
        return false;
#endif
    return true;
}

static void _ui_dwTick(long long now, bool *sync_rtx)
{
    if(!_ui_dwCanRun())
    {
        _ui_dwRestore(sync_rtx);
        return;
    }

    if(ui_state.dw_active)
    {
        if(rtx_rxSquelchOpen())
        {
            ui_state.dw_holding = true;
            ui_state.dw_tick = now;
        }
        else if(ui_state.dw_holding)
        {
            if((now - ui_state.dw_tick) >= DW_HANG_MS)
                _ui_dwRestore(sync_rtx);
        }
        else if((now - ui_state.dw_tick) >= DW_DWELL_MS)
        {
            _ui_dwRestore(sync_rtx);
        }
        return;
    }

    if(rtx_rxSquelchOpen())
    {
        ui_state.dw_tick = now;
        return;
    }
    if(ui_state.dw_tick == 0)
    {
        ui_state.dw_tick = now;
        return;
    }
    if((now - ui_state.dw_tick) < DW_INTERVAL_MS)
        return;
    if(state.settings.dwFreq == state.channel.rx_frequency)
    {
        ui_state.dw_tick = now;
        return;
    }

    ui_state.dw_active = true;
    ui_state.dw_holding = false;
    ui_state.dw_tick = now;
    *sync_rtx = true;
}

#ifdef CONFIG_SPECTRUM
/* In ui_modes.c */
extern void _ui_drawSpectrum(ui_state_t *ui_state);
extern void _ui_drawSpectrumMenu(ui_state_t *ui_state);

#define SPECTRUM_MIN_HZ AIRBAND_MIN_HZ
#define SPECTRUM_MAX_HZ 600000000u

/* The view kept inside the radio's range, and the cursor inside the view */
static void _ui_spectrumView(void)
{
    uint32_t step = _ui_spectrumStep(ui_state.spec_zoom);
    uint32_t half = step * (SPECTRUM_BINS / 2);

    if(ui_state.spec_center < SPECTRUM_MIN_HZ + half)
        ui_state.spec_center = SPECTRUM_MIN_HZ + half;
    if(ui_state.spec_center > SPECTRUM_MAX_HZ - half)
        ui_state.spec_center = SPECTRUM_MAX_HZ - half;
    state.settings.specCenter = ui_state.spec_center;
    state.settings.specZoom = (uint8_t)(ui_state.spec_zoom + 1u);
    _ui_spectrumPeakClear();
    spectrum_setView(ui_state.spec_center, step);

    if(ui_state.spec_cursor < ui_state.spec_center - half)
        ui_state.spec_cursor = ui_state.spec_center - half;
    if(ui_state.spec_cursor > ui_state.spec_center + half - step)
        ui_state.spec_cursor = ui_state.spec_center + half - step;
}

/* The radio to the cursor, heard a while before the sweep goes on */
static void _ui_spectrumListen(bool *sync_rtx)
{
    if(!_ui_freq_check_vfo(ui_state.spec_cursor))
        return;
    state.channel.rx_frequency = ui_state.spec_cursor;
    state.channel.tx_frequency = ui_state.spec_cursor;
    *sync_rtx = true;
    spectrum_hold(300);
}

/* Open the view around spec_center, the cursor in the middle */
static void _ui_spectrumStart(bool *sync_rtx)
{
    ui_state.spec_rx = state.channel.rx_frequency;
    ui_state.spec_tx = state.channel.tx_frequency;
    ui_state.spec_cursor = ui_state.spec_center;
    _ui_spectrumView();
    spectrum_start(ui_state.spec_center,
                   _ui_spectrumStep(ui_state.spec_zoom));
    if(ui_state.spec_cursor != state.channel.rx_frequency)
        _ui_spectrumListen(sync_rtx);
    state.ui_screen = SPECTRUM;
    state.txDisable = true;
    *sync_rtx = true;
}

/* Close the view: the radio back to the frequency it was on */
static void _ui_spectrumLeave(bool *sync_rtx)
{
    spectrum_stop();
    state.channel.rx_frequency = ui_state.spec_rx;
    state.channel.tx_frequency = ui_state.spec_tx;
    *sync_rtx = true;
}

/**
 * Side key + 0 from any mode on the main screens: the spectrum view, around
 * the frequency in use (preserving saved zoom).
 */
static void _ui_spectrumOpen(bool *sync_rtx)
{
    ui_state.last_main_state = state.ui_screen;
    ui_state.spec_center = state.channel.rx_frequency;
    if(state.settings.specZoom > 0 && state.settings.specZoom <= SPECTRUM_ZOOMS)
        ui_state.spec_zoom = (uint8_t)(state.settings.specZoom - 1u);
    ui_state.spec_from_menu = false;
    _ui_spectrumStart(sync_rtx);
}

/**
 * Move the cursor to hz; past an edge of the view, the view moves half its
 * width (or onto the cursor, for a step wider than that).
 */
static void _ui_spectrumMove(uint32_t hz, bool *sync_rtx)
{
    uint32_t half = _ui_spectrumStep(ui_state.spec_zoom) * (SPECTRUM_BINS / 2);

    if(!_ui_freq_check_vfo(hz))
        return;
    ui_state.spec_cursor = hz;
    if(hz >= ui_state.spec_center + half)
        ui_state.spec_center += half;
    else if(hz < ui_state.spec_center - half)
        ui_state.spec_center -= half;
    if((hz >= ui_state.spec_center + half)
       || (hz < ui_state.spec_center - half))
        ui_state.spec_center = hz;
    _ui_spectrumView();
    _ui_spectrumListen(sync_rtx);
}

/**
 * Green in the spectrum view: the VFO to the cursor, preserving current mode.
 */
static void _ui_spectrumTune(bool *sync_rtx)
{
    freq_t hz = ui_state.spec_cursor;
    if(!_ui_freq_check_vfo(hz))
        return;

    uint8_t mode = state.channel.mode;
    if(ui_state.last_main_state == MAIN_MEM)
    {
        state.channel = state.vfo_channel;
        /* The VFO of another mode: a block of this mode's own */
        if(state.channel.mode != mode)
            _ui_seedVfo(&state.channel, mode);
        _ui_applyChannelFilters();
    }
    else
    {
        state.channel.rx_frequency = ui_state.spec_rx;
        state.channel.tx_frequency = ui_state.spec_tx;
    }
    state.channel.rx_frequency = hz;
    state.channel.tx_frequency = hz;
    state.channel.name[0] = '\0';
    state.reverse = false;
    _ui_updateVfoRxOnly(&state.channel);
#ifdef CONFIG_P25
    if(state.channel.mode == OPMODE_P25)
        _ui_p25VfoFreqChanged(&state.channel);
#endif
    state.vfo_channel = state.channel;
#ifdef UI_MEMORY_BY_MODE
    if(state.channel.mode < ARRAY_SIZE(vfoOfMode))
    {
        vfoOfMode[state.channel.mode] = state.channel;
        vfoOfModeSet[state.channel.mode] = true;
    }
#endif
    state.ui_screen = MAIN_VFO;
    state.txDisable = false;
    *sync_rtx = true;
}

/**
 * Keys of the spectrum view: up/down move cursor (Auto = 1 bar or step),
 * * and # zoom in/out, 0 jumps to peak, 1 toggles peak-hold, green tunes VFO
 * to cursor, red goes back.
 */
static void _ui_spectrumKey(kbd_msg_t msg, bool *sync_rtx)
{
    uint32_t pan = (ui_state.spec_step_index == 0)
                       ? _ui_spectrumStep(ui_state.spec_zoom)
                       : freq_steps[(ui_state.spec_step_index - 1u)
                                    % n_freq_steps];
    uint32_t was = ui_state.spec_cursor;

    if(msg.keys == 0)
        return;

    if(msg.keys & (KEY_UP | KNOB_RIGHT))
    {
        _ui_spectrumMove(airband_step(was, pan, true), sync_rtx);
    }
    else if(msg.keys & (KEY_DOWN | KNOB_LEFT))
    {
        _ui_spectrumMove(airband_step(was, pan, false), sync_rtx);
    }
    else if(msg.long_press)
    {
        // Nothing held does more
    }
    else if(msg.keys & KEY_0)
    {
        struct spectrumSweep s;
        spectrum_get(&s);
        int pk = _ui_spectrumPeak(&s);
        if(pk >= 0)
        {
            uint32_t hz = spectrum_binHz(s.center, s.step, (unsigned)pk);
            if(_ui_freq_check_vfo(hz))
            {
                ui_state.spec_cursor = hz;
                _ui_spectrumListen(sync_rtx);
                ui_toast("Peak", 1000, UI_TOAST_INFO);
            }
        }
    }
    else if(msg.keys & KEY_1)
    {
        ui_state.spec_peak_hold = !ui_state.spec_peak_hold;
        _ui_spectrumPeakClear();
        ui_toast(ui_state.spec_peak_hold ? "Peak hold on" : "Peak hold off",
                 1500, UI_TOAST_INFO);
    }
    else if(msg.keys & KEY_STAR)
    {
        if(ui_state.spec_zoom > 0)
            ui_state.spec_zoom--;
        _ui_spectrumView();
        if(ui_state.spec_cursor != was)
            _ui_spectrumListen(sync_rtx);
    }
    else if(msg.keys & KEY_HASH)
    {
        if(ui_state.spec_zoom + 1 < SPECTRUM_ZOOMS)
            ui_state.spec_zoom++;
        _ui_spectrumView();
        if(ui_state.spec_cursor != was)
            _ui_spectrumListen(sync_rtx);
    }
    else if(msg.keys & KEY_ENTER)
    {
        _ui_spectrumTune(sync_rtx);
        if(state.ui_screen != SPECTRUM)
            spectrum_stop();
    }
    else if(msg.keys & KEY_ESC)
    {
        _ui_spectrumLeave(sync_rtx);
        state.ui_screen = ui_state.spec_from_menu ? SPECTRUM_MENU
                                                  : ui_state.last_main_state;
        if(!ui_state.spec_from_menu)
            state.txDisable = false;
    }
}
#endif

static void _ui_menuBack(uint8_t prev_state);

#ifdef CONFIG_TETRA
/** Leave the calls list: to the menu or the main screen it came from */
static void _ui_callsLeave(void)
{
    state.ui_screen = ui_state.last_main_state;
}

#ifdef CONFIG_TETRA_CALLREC
/** @return the saved call playing, 0 if none */
static uint32_t _ui_callPlaying(void)
{
    uint32_t seq = 0;
    uint16_t played, length;
    return tetraCallRec_playing(&seq, &played, &length) ? seq : 0;
}
#endif

/**
 * Keys of the calls list: up / down select, green shows one in detail,
 * red or 0 goes back (red first stops a saved call playing).
 */
static void _ui_callsKey(kbd_msg_t msg)
{
    if(msg.long_press)
        return;

    uint16_t count = _ui_callCount();
#ifdef UI_CALL_HISTORY
    // * and # (or left and right): the other modes' calls
    if(msg.keys & (KEY_STAR | KEY_HASH | KEY_LEFT | KEY_RIGHT))
    {
        int dir = (msg.keys & (KEY_HASH | KEY_RIGHT)) ? 1 : -1;
        if(_ui_callListModeGet() != OPMODE_NONE)
            _ui_callListMode(_ui_historyNeighbour(_ui_callListModeGet(), dir));
        ui_state.menu_selected = 0;
        return;
    }
#endif
    if(msg.keys & (KEY_UP | KNOB_LEFT))
    {
        if(ui_state.menu_selected > 0)
            ui_state.menu_selected--;
    }
    else if(msg.keys & (KEY_DOWN | KNOB_RIGHT))
    {
        if(ui_state.menu_selected + 1 < count)
            ui_state.menu_selected++;
    }
    else if(msg.keys & KEY_ENTER)
    {
        if(ui_state.menu_selected < count)
        {
            ui_state.saved_delete_armed = false;
            state.ui_screen = TETRA_RECENT_DETAIL;
        }
    }
    else if(msg.keys & (KEY_ESC | KEY_0))
    {
        #ifdef CONFIG_TETRA_CALLREC
        if((msg.keys & KEY_ESC) && _ui_callPlaying() != 0)
        {
            tetraCallRec_stop();
            return;
        }
        #endif
        _ui_callsLeave();
    }
}

/** Hold the talkgroup (or radio) of a call, or set DMR/NXDN TX TG */
static void _ui_callHold(const struct uiCall *c)
{
    if(c->mode == OPMODE_TETRA)
    {
        uint32_t ssi = (c->dst != 0) ? c->dst : c->src;
        if(ssi != 0)
            tetraIds_hold(ssi);
        state.ui_screen = ui_state.last_main_state;
        return;
    }
#ifdef CONFIG_DMR_TX
    if((c->mode == OPMODE_DMR) && (c->dst != 0))
    {
        char t[24];
        if(_ui_dmrCall(c->dst, !c->group))
        {
            snprintf(t, sizeof(t), "DMR TX %s %lu", c->group ? "TG" : "PC",
                     (unsigned long)c->dst);
            ui_toast(t, 2000, UI_TOAST_OK);
        }
        state.ui_screen = ui_state.last_main_state;
        return;
    }
#endif
#ifdef CONFIG_NXDN_TX
    if((c->mode == OPMODE_NXDN) && (c->dst != 0))
    {
        char t[24];
        if(state.channel.mode == OPMODE_NXDN)
        {
            state.channel.nxdn.txTg = (uint16_t)c->dst;
            _ui_vfoToSeed();
            snprintf(t, sizeof(t), "NXDN TX TG %u", (unsigned)c->dst);
            ui_toast(t, 2000, UI_TOAST_OK);
        }
        else
        {
            ui_toast("Not on an NXDN channel", 2000, UI_TOAST_WARN);
        }
        state.ui_screen = ui_state.last_main_state;
        return;
    }
#endif
}

/**
 * Keys of one call in detail. Green, when let go: plays a saved call (on
 * the one playing: stops), else holds its talkgroup (or sets DMR/NXDN TX TG).
 * Held twice: deletes the recording. For TETRA: * toggles Ignore, # toggles
 * Save (marked). For DMR/NXDN: # sets TX TG. Red stops playing, else back.
 */
static void _ui_callDetailKey(kbd_msg_t msg)
{
    static bool greenHeld;
    struct uiCall c;

    if(!_ui_callAt(ui_state.menu_selected, &c))
    {
        greenHeld = false;
        if(msg.keys & KEY_ESC)
            state.ui_screen = TETRA_RECENT;
        return;
    }

    #ifdef CONFIG_TETRA_CALLREC
    uint32_t seq = _ui_callPlaying();
    #endif

    if(greenHeld && (msg.keys & KEY_ENTER) == 0)
    {
        greenHeld = false;
        ui_state.saved_delete_armed = false;
        #ifdef CONFIG_TETRA_CALLREC
        if(c.saved)
        {
            if(seq == c.seq)
                tetraCallRec_stop();
            else
                tetraCallRec_play(c.seq);
        }
        else
        #endif
        _ui_callHold(&c);
        if(msg.keys == 0)
            return;
    }

    if(msg.long_press)
    {
        #ifdef CONFIG_TETRA_CALLREC
        if(greenHeld && (msg.keys & KEY_ENTER) && c.saved)
        {
            if(!ui_state.saved_delete_armed)
            {
                ui_state.saved_delete_armed = true;
            }
            else
            {
                if(seq == c.seq)
                    tetraCallRec_stop();
                callStore_delete(c.seq);
                ui_state.saved_delete_armed = false;
                state.ui_screen = TETRA_RECENT;
            }
        }
        #endif
        greenHeld = false;
        return;
    }

    if(msg.keys & KEY_ENTER)
    {
        greenHeld = true;
    }
    else if(msg.keys & KEY_STAR)
    {
        if(c.mode == OPMODE_TETRA)
        {
            uint32_t ssi = (c.dst != 0) ? c.dst : c.src;
            if(ssi != 0)
            {
                bool ign = tetraIds_toggleIgnore(ssi);
                ui_toast(ign ? "TG ignored" : "TG unignored", 1500,
                         ign ? UI_TOAST_WARN : UI_TOAST_OK);
            }
        }
    }
    else if(msg.keys & KEY_HASH)
    {
        ui_state.saved_delete_armed = false;
        if(c.mode == OPMODE_TETRA)
        {
            uint32_t ssi = (c.dst != 0) ? c.dst : c.src;
            if(ssi != 0)
            {
                bool sv = tetraIds_toggleSave(ssi);
                ui_toast(sv ? "TG marked save" : "TG unmarked", 1500,
                         UI_TOAST_OK);
            }
        }
        else
        {
            _ui_callHold(&c);
        }
    }
    else if(msg.keys & KEY_ESC)
    {
        ui_state.saved_delete_armed = false;
        #ifdef CONFIG_TETRA_CALLREC
        if(seq != 0)
        {
            tetraCallRec_stop();
            return;
        }
        #endif
        state.ui_screen = TETRA_RECENT;
    }
}
#endif

#ifdef CONFIG_DTMF
/**
 * Keypad keys while transmitting in FM: their DTMF tones, for as long as
 * they are held. # is 1750 Hz instead with Settings > FM > # in TX.
 *
 * @return true if the key was used.
 */
static bool _ui_dtmfKey(kbd_msg_t msg)
{
    bool tx = (state.channel.mode == OPMODE_FM)
           && (rtx_getCurrentStatus().opStatus == TX);
    bool held = dtmf_current() != 0;

    if (!tx) {
        if (held)
            dtmf_key(0);
        return false;
    }

    char key = 0;
    keyboard_t number = msg.keys & KBD_NUM_MASK;
    if (number != 0 && msg.keys == number && (number & (number - 1)) == 0)
        key = (char)('0' + __builtin_ctz(number));
    else if (msg.keys == KEY_STAR)
        key = '*';
    else if (msg.keys == KEY_HASH && !state.settings.txHash1750)
        key = '#';

    if (key != 0) {
        dtmf_key(key);
        return true;
    }
    if (held && (msg.keys & (KBD_NUM_MASK | KEY_STAR | KEY_HASH)) == 0) {
        dtmf_key(0);
        return msg.keys == 0;
    }
    return false;
}
#endif

static void _ui_modePickOpen(void);
static bool _ui_exitStandby(long long now);

#ifdef CONFIG_TORCH
static void _ui_toggleTorch(void)
{
    ui_state.torch_on = !ui_state.torch_on;
    if (ui_state.torch_on)
        platform_ledOn(WHITE);
    else
        platform_ledOff(WHITE);
}
#endif

#ifdef CONFIG_REPLAY
/* In ui_modes.c */
extern void _ui_drawReplay(void);

static bool _ui_replayScreenOk(void)
{
    if ((state.ui_screen == MAIN_VFO) || (state.ui_screen == MAIN_MEM))
        return true;
#ifdef CONFIG_BCAST_FM
    if (state.ui_screen == BCAST_FM)
        return true;
#endif
#ifdef CONFIG_SCAN
    if (state.ui_screen == RANGE_SCAN)
        return true;
#endif
#ifdef CONFIG_SPECTRUM
    if (state.ui_screen == SPECTRUM)
        return true;
#endif
    return false;
}

static void _ui_replayTrigger(bool stopOnly)
{
    if (!_ui_replayScreenOk())
        return;
    struct replayStatus r;
    replay_get(&r);
    if (stopOnly || r.playing) {
        replay_stop();
        return;
    }
    if (r.count == 0)
        ui_toast("Nothing to replay", 2000, UI_TOAST_INFO);
    replay_play();
}
#endif

#if defined(CONFIG_TORCH) || defined(CONFIG_REPLAY)
#ifdef CONFIG_MEMCH
/* P1 / P2: the zone picker of Menu > Zone, or close it again */
static void _ui_zonesKey(bool *sync_rtx)
{
    // Screen off: the key only lights it
    if (_ui_exitStandby(getTick()))
        return;
    if (platform_getPttStatus() || (rtx_getCurrentStatus().opStatus == TX))
        return;

    if ((state.ui_screen == CHEDIT_ZONES) && ui_state.chedit_from_key) {
        _ui_menuBack(ui_state.last_main_state);
        state.txDisable = false;
        *sync_rtx = true;
        return;
    }
    if (((state.ui_screen != MAIN_VFO) && (state.ui_screen != MAIN_MEM))
        || ui_state.edit_mode)
        return;

#ifdef CONFIG_SCAN
    if (ui_state.scan_on)
        _ui_scanStopBack(sync_rtx);
#endif
    macro_menu = false;
    macro_latched = false;
    _ui_reset_menu_anouncement_tracking();
    ui_state.last_main_state = state.ui_screen;
    ui_state.chedit_from_key = true;
    ui_state.chedit_pick = true;
    ui_state.chedit_slot = (uint16_t)(memch_zone() * MEMCH_ZONE_SLOTS);
    state.ui_screen = CHEDIT_ZONES;
    state.txDisable = true;
    *sync_rtx = true;
}
#endif

static void _ui_runProgAction(uint8_t action, bool isLong, bool *sync_rtx)
{
    switch (action) {
        case PKEY_TORCH:
#ifdef CONFIG_TORCH
            _ui_toggleTorch();
#endif
            break;
        case PKEY_MONITOR:
            if (!isLong) {
                state.monitor = !state.monitor;
                *sync_rtx = true;
                ui_toast(state.monitor ? "Monitor on" : "Monitor off", 1500,
                         UI_TOAST_INFO);
            }
            break;
        case PKEY_REPLAY:
#ifdef CONFIG_REPLAY
            _ui_replayTrigger(false);
#endif
            break;
        case PKEY_SCAN:
#ifdef CONFIG_SCAN
            if ((state.ui_screen == MAIN_VFO) || (state.ui_screen == MAIN_MEM)) {
                if (ui_state.scan_on)
                    _ui_scanStopBack(sync_rtx);
                else
                    _ui_scanStart(sync_rtx);
            }
#endif
            break;
        case PKEY_POWER: {
            if ((state.ui_screen != MAIN_VFO) && (state.ui_screen != MAIN_MEM))
                break;
            char buf[24];
            _ui_stepPower(1);
            *sync_rtx = true;
            if (state.channel.power % 1000 == 0)
                snprintf(buf, sizeof(buf), "Power %lu W",
                         (unsigned long)(state.channel.power / 1000));
            else
                snprintf(buf, sizeof(buf), "Power %lu.%lu W",
                         (unsigned long)(state.channel.power / 1000),
                         (unsigned long)(state.channel.power % 1000 / 100));
            ui_toast(buf, 1500, UI_TOAST_INFO);
            break;
        }
        case PKEY_MODE_PICK:
            if ((state.ui_screen == MAIN_VFO) || (state.ui_screen == MAIN_MEM))
                _ui_modePickOpen();
            break;
        case PKEY_BAND_SCOPE:
#ifdef CONFIG_SPECTRUM
            if ((state.ui_screen == MAIN_VFO) || (state.ui_screen == MAIN_MEM))
                _ui_spectrumOpen(sync_rtx);
#endif
            break;
        case PKEY_LOCK:
            ui_state.input_locked = !ui_state.input_locked;
            ui_toast(ui_state.input_locked ? "Locked" : "Unlocked", 1500,
                     UI_TOAST_INFO);
            break;
        case PKEY_DUAL_WATCH:
            state.settings.dwEnabled = state.settings.dwEnabled ? 0 : 1;
            if (state.settings.dwEnabled && (state.settings.dwFreq == 0))
                state.settings.dwFreq = 146520000U;
            if (!state.settings.dwEnabled)
                _ui_dwRestore(sync_rtx);
            ui_toast(state.settings.dwEnabled ? "Dual watch on"
                                              : "Dual watch off",
                     1500, UI_TOAST_INFO);
            break;
        case PKEY_ZONES:
#ifdef CONFIG_MEMCH
            _ui_zonesKey(sync_rtx);
#endif
            break;
        case PKEY_NONE:
        default:
            break;
    }
}

/* Programmable P1 (KEY_F1) handler — torch works even when screen is off */
static bool _ui_torchKey(kbd_msg_t msg, bool *sync_rtx)
{
    static bool pending;
    static bool moniHeld;

    uint8_t sAct = (state.settings.keyP1Short == PKEY_DEFAULT)
                       ? PKEY_TORCH : state.settings.keyP1Short;
    uint8_t lAct = (state.settings.keyP1Long == PKEY_DEFAULT)
                       ? PKEY_MONITOR : state.settings.keyP1Long;

    if (moniHeld && ((msg.keys & KEY_F1) == 0)) {
        moniHeld = false;
        state.monitor = false;
        *sync_rtx = true;
        return msg.keys == 0;
    }

    if (pending && ((msg.keys & KEY_F1) == 0)) {
        pending = false;
        if (!ui_state.input_locked || sAct == PKEY_TORCH || sAct == PKEY_LOCK)
            _ui_runProgAction(sAct, false, sync_rtx);
        return msg.keys == 0;
    }
    if ((msg.keys & KEY_F1) == 0)
        return false;

    if (msg.long_press) {
        pending = false;
        if (lAct == PKEY_MONITOR) {
            if (!ui_state.input_locked) {
                moniHeld = true;
                state.monitor = true;
                *sync_rtx = true;
            }
        } else if (!ui_state.input_locked || lAct == PKEY_TORCH
                   || lAct == PKEY_LOCK) {
            _ui_runProgAction(lAct, true, sync_rtx);
        }
        return true;
    }

    pending = true;
    return true;
}

/* Programmable P2 (KEY_F2) & red-stops-replay handler */
static bool _ui_replayKey(kbd_msg_t msg, bool *sync_rtx)
{
    static bool pending;
    static bool moniHeld;
#ifdef CONFIG_REPLAY
    static bool redStopped;

    // Red while a replay plays: stopped, and the press used up
    if (redStopped) {
        if (msg.keys & KEY_ESC)
            return true;
        redStopped = false;
        if (msg.keys == 0)
            return true;
    }
    if (msg.keys & KEY_ESC) {
        struct replayStatus r;
        replay_get(&r);
        if (r.playing) {
            pending = false;
            replay_stop();
            redStopped = true;
            return true;
        }
    }
#endif

    if (moniHeld && ((msg.keys & KEY_F2) == 0)) {
        moniHeld = false;
        state.monitor = false;
        *sync_rtx = true;
        return msg.keys == 0;
    }

    // Default: short scans the zone (memory mode) or the band (VFO), long
    // plays the instant replay
#ifdef CONFIG_SCAN
    uint8_t sAct = (state.settings.keyP2Short == PKEY_DEFAULT)
                       ? PKEY_SCAN : state.settings.keyP2Short;
#else
    uint8_t sAct = (state.settings.keyP2Short == PKEY_DEFAULT)
                       ? PKEY_REPLAY : state.settings.keyP2Short;
#endif
    uint8_t lAct = (state.settings.keyP2Long == PKEY_DEFAULT)
                       ? PKEY_REPLAY : state.settings.keyP2Long;

    if (pending && ((msg.keys & KEY_F2) == 0)) {
        pending = false;
        if (!ui_state.input_locked || sAct == PKEY_TORCH || sAct == PKEY_LOCK)
            _ui_runProgAction(sAct, false, sync_rtx);
        return msg.keys == 0;
    }
    if ((msg.keys & KEY_F2) == 0)
        return false;

    if (msg.long_press) {
        pending = false;
        if (lAct == PKEY_MONITOR) {
            if (!ui_state.input_locked) {
                moniHeld = true;
                state.monitor = true;
                *sync_rtx = true;
            }
        } else if (!ui_state.input_locked || lAct == PKEY_TORCH
                   || lAct == PKEY_LOCK) {
            _ui_runProgAction(lAct, true, sync_rtx);
        }
    } else {
        pending = true;
    }
    return true;
}
#endif

#ifdef CONFIG_BCAST_FM
/* In ui_modes.c */
extern void _ui_drawBcast(ui_state_t *ui_state);

/* A short message on the broadcast FM screen lasts this long */
#define BCAST_NOTE_MS 1500

static void _ui_bcastNote(const char *note)
{
    ui_state.bcast_note = note;
    ui_state.bcast_note_tick = getTick();
}

/** The station listened to, kept in the settings */
static uint32_t _ui_bcastHz(void)
{
    struct bcastStatus st;
    bcast_get(&st);
    if (st.state != BCAST_OFF)
        return st.hz;
    return bcast_clamp((uint32_t)state.settings.bcastFreq * 100000u);
}

static void _ui_bcastTune(uint32_t hz)
{
    hz = bcast_clamp(hz);
    state.settings.bcastFreq = (uint16_t)(hz / 100000u);
    bcast_tune(hz);
}

/**
 * Menu > FM radio: listen to broadcast FM, on the station last listened to.
 */
static void _ui_bcastOpen(bool *sync_rtx)
{
    // PTT still transmits on the channel, as on the main screens
    state.txDisable = false;
    *sync_rtx = true;
    ui_state.bcast_digits[0] = '\0';
    ui_state.bcast_pending = 0;
    ui_state.bcast_note = NULL;
    if (state.channel.mode == OPMODE_FM)
        bcast_start(bcast_clamp((uint32_t)state.settings.bcastFreq * 100000u));
    state.ui_screen = BCAST_FM;
}

static void _ui_bcastClose(void)
{
    if (bcast_requested())
        state.settings.bcastFreq = (uint16_t)(_ui_bcastHz() / 100000u);
    bcast_stop();
    state.ui_screen = ui_state.last_main_state;
}

/**
 * A frequency typed: 3 digits (98.1), or 4 from 100 MHz up (101.5). Green
 * takes fewer as whole MHz (88 for 88.0).
 *
 * @param whole: green was pressed.
 * @return true if the digits were used.
 */
static bool _ui_bcastTyped(bool whole)
{
    const char *d = ui_state.bcast_digits;
    size_t n = strlen(d);
    size_t full = (d[0] == '1') ? 4 : 3;
    uint32_t v = (uint32_t)atoi(d);

    if (n == 0)
        return false;
    if (n < full && !whole)
        return false;

    uint32_t hz = (n == full) ? v * 100000u : v * 1000000u;
    ui_state.bcast_digits[0] = '\0';
    if (hz < BCAST_MIN_HZ || hz > BCAST_MAX_HZ) {
        _ui_bcastNote("not in 87.5-108");
        return true;
    }
    _ui_bcastTune(hz);
    return true;
}

/** The next saved station up (+1) or down (-1) from the one playing */
static void _ui_bcastPreset(int dir)
{
    uint16_t now = (uint16_t)(_ui_bcastHz() / 100000u);
    int idx = -1;

    for (int i = 0; i < BCAST_PRESETS; i++) {
        if (state.settings.bcastPreset[i] == now)
            idx = i;
    }
    for (int k = 1; k <= BCAST_PRESETS; k++) {
        int i = ((idx < 0 ? (dir > 0 ? -1 : 0) : idx) + dir * k
                 + 2 * BCAST_PRESETS) % BCAST_PRESETS;
        if (state.settings.bcastPreset[i] != 0) {
            _ui_bcastTune((uint32_t)state.settings.bcastPreset[i] * 100000u);
            return;
        }
    }
    _ui_bcastNote("no stations saved");
}

/**
 * Keys of the broadcast FM screen: up / down tune 100 kHz, held they seek;
 * numbers type a frequency, held they save the station there; * and #
 * go through the saved stations; red goes back. A number or arrow acts when
 * let go, so that holding it does only its long press.
 */
static void _ui_bcastKey(kbd_msg_t msg)
{
    static const char *saved[BCAST_PRESETS] = {
        "saved on 1", "saved on 2", "saved on 3", "saved on 4", "saved on 5",
        "saved on 6", "saved on 7", "saved on 8", "saved on 9",
    };
    uint32_t pending = ui_state.bcast_pending;
    bool fm = state.channel.mode == OPMODE_FM;

    if (msg.keys & KEY_ESC) {
        if (ui_state.bcast_digits[0] != '\0')
            ui_state.bcast_digits[0] = '\0';
        else
            _ui_bcastClose();
        ui_state.bcast_pending = 0;
        return;
    }
    if (!fm)
        return;

    // Let go before its long press: the short action
    if (pending != 0 && (msg.keys & pending) == 0) {
        ui_state.bcast_pending = 0;
        if (pending & (KEY_UP | KEY_DOWN)) {
            _ui_bcastTune(bcast_step(_ui_bcastHz(),
                                     (pending & KEY_UP) ? 1 : -1));
        } else {
            size_t n = strlen(ui_state.bcast_digits);
            if (n + 1 < sizeof(ui_state.bcast_digits)) {
                ui_state.bcast_digits[n] = '0' + __builtin_ctz(pending);
                ui_state.bcast_digits[n + 1] = '\0';
            }
            _ui_bcastTyped(false);
        }
        if (msg.keys == 0)
            return;
    }

    if (msg.long_press) {
        if (pending & (KEY_UP | KEY_DOWN)) {
            ui_state.bcast_pending = 0;
            ui_state.bcast_digits[0] = '\0';
            bcast_seek((pending & KEY_UP) ? 1 : -1);
        } else if (pending & KBD_NUM_MASK) {
            uint8_t n = (uint8_t)__builtin_ctz(pending);
            ui_state.bcast_pending = 0;
            if (n >= 1 && n <= BCAST_PRESETS) {
                state.settings.bcastPreset[n - 1] =
                    (uint16_t)(_ui_bcastHz() / 100000u);
                _ui_bcastNote(saved[n - 1]);
            }
        }
        return;
    }

    if (msg.keys == KEY_UP || msg.keys == KEY_DOWN) {
        ui_state.bcast_pending = msg.keys;
    } else if (msg.keys & KNOB_RIGHT) {
        _ui_bcastTune(bcast_step(_ui_bcastHz(), 1));
    } else if (msg.keys & KNOB_LEFT) {
        _ui_bcastTune(bcast_step(_ui_bcastHz(), -1));
    } else if (input_isNumberPressed(msg)) {
        keyboard_t number = msg.keys & KBD_NUM_MASK;
        if ((number & (number - 1)) == 0)
            ui_state.bcast_pending = number;
    } else if (msg.keys & KEY_STAR) {
        _ui_bcastPreset(-1);
    } else if (msg.keys & KEY_HASH) {
        _ui_bcastPreset(1);
    } else if (msg.keys & KEY_ENTER) {
        _ui_bcastTyped(true);
    }
}
#endif

#ifdef CONFIG_UI_FM_SCREEN
/**
 * Take the frequency typed in the VFO, the digits not typed as 0: receive
 * on it, transmit with the repeater shift the VFO had (none if that is out
 * of band). No separate transmit frequency to type.
 */
static void _ui_fsm_applyVfoFreq(bool *sync_rtx)
{
    state.ui_screen = MAIN_VFO;
    if(ui_state.input_position == 0)
        return;

    freq_t rx = ui_state.new_rx_frequency;
    if(!_ui_freq_check_vfo(rx))
    {
        vp_announceError(vpqInit);
        vp_play();
        return;
    }

    freq_t tx = _ui_vfoTx(rx);
    if(!_ui_freq_check_limits(tx))
        tx = rx;
    state.channel.rx_frequency = rx;
    state.channel.tx_frequency = tx;
    state.reverse = false;
    _ui_updateVfoRxOnly(&state.channel);
#ifdef CONFIG_P25
    _ui_p25VfoFreqChanged(&state.channel);
#endif
    *sync_rtx = true;
    vp_announceFrequencies(rx, tx, vpqInit);
    vp_play();
}
#endif

static void _ui_fsm_insertVFONumber(kbd_msg_t msg, bool *sync_rtx)
{
    // Advance input position
    ui_state.input_position += 1;
    // clear any prompts in progress.
    vp_flush();
    // Save pressed number to calculate frequency and show in GUI
    ui_state.input_number = input_getPressedNumber(msg);
    // queue the digit just pressed.
    vp_queueInteger(ui_state.input_number);
    // queue  point if user has entered three digits.
    if (ui_state.input_position == 3)
        vp_queuePrompt(PROMPT_POINT);

    if(ui_state.input_set == SET_RX)
    {
        if(ui_state.input_position == 1)
            ui_state.new_rx_frequency = 0;
        // Calculate portion of the new RX frequency
        ui_state.new_rx_frequency = _ui_freq_add_digit(ui_state.new_rx_frequency,
                                                       ui_state.input_position,
                                                       ui_state.input_number);
        #ifdef CONFIG_UI_FM_SCREEN
        if(ui_state.input_position >= FREQ_DIGITS)
        {
            _ui_fsm_applyVfoFreq(sync_rtx);
            return;
        }
        #endif
        if(ui_state.input_position >= FREQ_DIGITS)
        {// queue the rx freq just completed.
            vp_queueFrequency(ui_state.new_rx_frequency);
            /// now queue tx as user has changed fields.
            vp_queuePrompt(PROMPT_TRANSMIT);
            // Switch to TX input
            ui_state.input_set = SET_TX;
            // Reset input position
            ui_state.input_position = 0;
            // Reset TX frequency
            ui_state.new_tx_frequency = 0;
        }
    }
    else if(ui_state.input_set == SET_TX)
    {
        if(ui_state.input_position == 1)
            ui_state.new_tx_frequency = 0;
        // Calculate portion of the new TX frequency
        ui_state.new_tx_frequency = _ui_freq_add_digit(ui_state.new_tx_frequency,
                                                       ui_state.input_position,
                                                       ui_state.input_number);
        if(ui_state.input_position >= FREQ_DIGITS)
        {
            if(airband_isAm(ui_state.new_rx_frequency))
                ui_state.new_tx_frequency = ui_state.new_rx_frequency;
            // Save both inserted frequencies
            if(_ui_vfoPairValid(ui_state.new_rx_frequency,
                                ui_state.new_tx_frequency))
            {
                state.channel.rx_frequency = ui_state.new_rx_frequency;
                state.channel.tx_frequency = ui_state.new_tx_frequency;
                _ui_updateVfoRxOnly(&state.channel);
#ifdef CONFIG_P25
                _ui_p25VfoFreqChanged(&state.channel);
#endif
                *sync_rtx = true;
                // play is called at end.
                vp_announceFrequencies(state.channel.rx_frequency,
                                       state.channel.tx_frequency, vpqInit);
            }

            state.ui_screen = MAIN_VFO;
        }
    }

    vp_play();
}

#ifdef CONFIG_SCREEN_BRIGHTNESS
static void _ui_changeBrightness(int variation)
{
    state.settings.brightness += variation;

    // Max value for brightness is 100, min value is set to 5 to avoid complete
    //  display shutdown.
    if(state.settings.brightness > 100) state.settings.brightness = 100;
    if(state.settings.brightness < 5)   state.settings.brightness = 5;

    display_setBacklightLevel(state.settings.brightness);
}
#endif

#ifdef CONFIG_SCREEN_CONTRAST
static void _ui_changeContrast(int variation)
{
    if(variation >= 0)
        state.settings.contrast =
        (255 - state.settings.contrast < variation) ? 255 : state.settings.contrast + variation;
    else
        state.settings.contrast =
        (state.settings.contrast < -variation) ? 0 : state.settings.contrast + variation;

    display_setContrast(state.settings.contrast);
}
#endif

static void _ui_changeTimer(int variation)
{
    if ((state.settings.display_timer == TIMER_OFF && variation < 0) ||
        (state.settings.display_timer == TIMER_1H && variation > 0))
    {
        return;
    }

    state.settings.display_timer += variation;
}

static uint8_t _ui_dimPercent(void);

/**
 * The dim level one step up or down: 5, 10, 20 ... 90 %. A level typed in
 * between goes to the next step that way.
 *
 * @param dir: +1 or -1.
 */
static void _ui_changeDimLevel(int dir)
{
    int pct = _ui_dimPercent();
    if (dir > 0)
        pct = (pct < 10) ? 10 : (pct / DIM_LEVEL_STEP + 1) * DIM_LEVEL_STEP;
    else if (pct <= 10)
        pct = DIM_LEVEL_MIN;
    else
        pct = ((pct - 1) / DIM_LEVEL_STEP) * DIM_LEVEL_STEP;
    if (pct < DIM_LEVEL_MIN)
        pct = DIM_LEVEL_MIN;
    if (pct > DIM_LEVEL_MAX)
        pct = DIM_LEVEL_MAX;
    state.settings.dimLevel = (uint8_t)pct;
}

static void _ui_changeDimTimer(int variation)
{
    if ((state.settings.dimTimer == TIMER_OFF && variation < 0) ||
        (state.settings.dimTimer == TIMER_1H && variation > 0))
    {
        return;
    }

    state.settings.dimTimer += variation;
}

static void _ui_changeMacroLatch(bool newVal)
{
    state.settings.macroMenuLatch = newVal ? 1 : 0;
    vp_announceSettingsOnOffToggle(&currentLanguage->macroLatching,
                                   vp_getVoiceLevelQueueFlags(),
                                   state.settings.macroMenuLatch);
}

#ifdef CONFIG_M17
/*
 * Set the M17 CAN of the M17 channel in use (RX and TX). The settings, the
 * seed of a new VFO block, change in VFO mode or when not on M17.
 */
static void _ui_setM17Can(uint8_t can)
{
    bool m17 = (state.channel.mode == OPMODE_M17);
    can &= 0x0f;
    if (m17) {
        state.channel.m17.rxCan = can;
        state.channel.m17.txCan = can;
    }
    if (!m17 || ui_vfoMode())
        state.settings.m17_can = can;
}

static inline void _ui_changeM17Can(int variation)
{
    uint8_t can = (state.channel.mode == OPMODE_M17)
                      ? state.channel.m17.rxCan : state.settings.m17_can;
    _ui_setM17Can((uint8_t)(can + variation));
}
#endif

static void _ui_changeVoiceLevel(int variation)
{
    uint8_t maxLevel = vp_isLoaded() ? vpHigh : vpBeep;
    if ((state.settings.vpLevel == vpNone && variation < 0) ||
        (state.settings.vpLevel >= maxLevel && variation > 0))
        {
            return;
        }

    state.settings.vpLevel += variation;
    if (state.settings.vpLevel > maxLevel)
        state.settings.vpLevel = maxLevel;

    // Force these flags to ensure the changes are spoken for levels 1 through 3.
    enum vpQueueFlags flags = vpqInit
                         | vpqAddSeparatingSilence
                         | vpqPlayImmediately;

    if (!vp_isPlaying())
    {
        flags |= vpqIncludeDescriptions;
    }

    vp_announceSettingsVoiceLevel(flags);
}

static void _ui_changePhoneticSpell(bool newVal)
{
    state.settings.vpPhoneticSpell = newVal ? 1 : 0;

    vp_announceSettingsOnOffToggle(&currentLanguage->phonetic,
                                   vp_getVoiceLevelQueueFlags(),
                                   state.settings.vpPhoneticSpell);
}

/**
 * The time of a display timer setting, in ms, or 0 for off.
 */
static long long _ui_timerMs(uint8_t timer)
{
    if (timer == TIMER_OFF)
        return 0;
    if (timer <= TIMER_30S)
        return 5000LL * timer;
    if (timer <= TIMER_5M)
        return 60000LL * (timer - (TIMER_1M - 1));
    if (timer <= TIMER_45M)
        return 60000LL * 15 * (timer - (TIMER_15M - 1));
    return 60LL * 60 * 1000;
}

bool _ui_checkStandby(long long time_since_last_event)
{
    if (standby)
    {
        return false;
    }

    long long ms = _ui_timerMs(state.settings.display_timer);
    return (ms != 0) && (time_since_last_event >= ms);
}

/**
 * The display is dimmed after the dim timer, when that comes before standby.
 */
static bool _ui_checkDim(long long time_since_last_event)
{
    if (standby || dimmed)
        return false;

    long long ms = _ui_timerMs(state.settings.dimTimer);
    return (ms != 0) && (time_since_last_event >= ms);
}

/** The dim level set, % of the brightness */
static uint8_t _ui_dimPercent(void)
{
    uint8_t pct = state.settings.dimLevel;
    return (pct == 0) ? DIM_LEVEL_DEFAULT : pct;
}

/**
 * The dimmed backlight: the dim level of the brightness set, at least 5%.
 */
static uint8_t _ui_dimLevel()
{
    uint8_t level = (uint8_t)(state.settings.brightness * _ui_dimPercent()
                              / 100);
    return (level < 5) ? 5 : level;
}

static void _ui_enterDim()
{
    dimmed = true;
    if (_ui_dimLevel() < state.settings.brightness)
        display_setBacklightLevel(_ui_dimLevel());
}

static void _ui_enterStandby()
{
    if(standby)
        return;

    standby = true;
    dimmed = false;
    redraw_needed = false;
    display_setBacklightLevel(0);
}

static bool _ui_exitStandby(long long now)
{
    last_event_tick = now;

    // A dimmed display is lit again, and the key still acts
    if (dimmed)
    {
        dimmed = false;
        display_setBacklightLevel(state.settings.brightness);
    }

    if(!standby)
        return false;

    standby = false;
    redraw_needed = true;
    display_setBacklightLevel(state.settings.brightness);

    return true;
}

// TODO: find a better home for this function
int _ui_handleToneSelectScroll(bool direction_up)
{
    bool tone_tx_enable = state.channel.fm.txToneEn;
    bool tone_rx_enable = state.channel.fm.rxToneEn;
    uint8_t tone_flags = tone_tx_enable << 1 | tone_rx_enable;

    if(direction_up)
        tone_flags++;
    else
        tone_flags--;

    tone_flags %= 4;
    tone_tx_enable = tone_flags >> 1;
    tone_rx_enable = tone_flags & 1;
    state.channel.fm.txToneEn = tone_tx_enable;
    state.channel.fm.rxToneEn = tone_rx_enable;

    return 1;
}

/* The radio modes built in, in the order a long 5 goes through them */
static const uint8_t uiModes[] = {
        OPMODE_FM,
        #ifdef CONFIG_M17
        OPMODE_M17,
        #endif
        #ifdef CONFIG_TETRA
        OPMODE_TETRA,
        #endif
        #ifdef CONFIG_DMR_RX
        OPMODE_DMR,
        #endif
        #ifdef CONFIG_NXDN_RX
        OPMODE_NXDN,
        #endif
        #ifdef CONFIG_P25
        OPMODE_P25,
        #endif
        #ifdef CONFIG_YSF
        OPMODE_YSF,
        #endif
        #ifdef CONFIG_DSTAR
        OPMODE_DSTAR,
        #endif
};
#define UI_MODE_COUNT (sizeof(uiModes) / sizeof(uiModes[0]))

static uint8_t menuSelOfScreen[UI_SCREEN_COUNT];

/**
 * Change to a radio mode, to its own place (_ui_fsm_toModePlace()).
 */
static void _ui_setMode(uint8_t next, bool *sync_rtx,
                        enum vpQueueFlags queueFlags)
{
    menuSelOfScreen[MENU_SETTINGS] = 0;
    state.reverse = false;
    #ifdef CONFIG_CHEDITS
    // The memory channel put in another mode is not that channel any more: it
    // stays as stored. One loaded for the new mode sets this again.
    editedIndex = -1;
    #endif
    #ifdef UI_MEMORY_BY_MODE
    if(_ui_fsm_toModePlace(state.channel.mode, next, sync_rtx))
    {
        vp_announceRadioMode(state.channel.mode, queueFlags);
        return;
    }
    #endif
    /* A block of the new mode's own, seeded: nothing of the old one left */
    if(next != state.channel.mode)
    {
        if(state.ui_screen == MAIN_MEM)
        {
            state.channel.name[0] = '\0';
            state.channel.tx_frequency = state.channel.rx_frequency;
            state.ui_screen = MAIN_VFO;
            ui_state.last_main_state = MAIN_VFO;
        }
        _ui_seedVfo(&state.channel, next);
    }
    if((next == OPMODE_P25) || (next == OPMODE_YSF) || (next == OPMODE_DSTAR))
        state.channel.bandwidth = BW_12_5;
    if(state.ui_screen == MAIN_VFO)
    {
        if(airband_isAm(state.channel.rx_frequency))
            state.channel.tx_frequency = state.channel.rx_frequency;
        _ui_updateVfoRxOnly(&state.channel);
#ifdef CONFIG_P25
        if(next == OPMODE_P25)
            _ui_p25VfoFreqChanged(&state.channel);
#endif
        state.vfo_channel = state.channel;
    }
    _ui_applyChannelFilters();
    *sync_rtx = true;
    vp_announceRadioMode(state.channel.mode, queueFlags);
}

/**
 * Leave SPECTRUM / RANGE_SCAN cleanly before changing mode.
 */
static void _ui_leaveToolsForMode(bool *sync_rtx)
{
    #ifdef CONFIG_SPECTRUM
    if(state.ui_screen == SPECTRUM)
    {
        _ui_spectrumLeave(sync_rtx);
        state.ui_screen = ui_state.last_main_state;
        state.txDisable = false;
    }
    #endif
    #ifdef CONFIG_SCAN
    if(rscanActive || (state.ui_screen == RANGE_SCAN))
    {
        _ui_rscanLeaveRestore(sync_rtx);
        state.ui_screen = ui_state.rscan_saved_scr;
        state.txDisable = false;
    }
    #endif
    (void)sync_rtx;
}

static void _ui_modePickOpen(void)
{
    if((state.ui_screen == MAIN_VFO) || (state.ui_screen == MAIN_MEM))
        ui_state.last_main_state = state.ui_screen;
    ui_state.mode_pick_sel = 0;
    for(size_t i = 0; i < UI_MODE_COUNT; i++)
    {
        if(uiModes[i] == state.channel.mode)
        {
            ui_state.mode_pick_sel = (uint8_t)i;
            break;
        }
    }
    macro_menu = false;
    macro_latched = false;
    state.ui_screen = MODE_PICK;
}

static void _ui_modePickKey(kbd_msg_t msg, bool *sync_rtx)
{
    if(msg.long_press || msg.keys == 0)
        return;

    enum vpQueueFlags queueFlags = vp_getVoiceLevelQueueFlags();
    if(input_isNumberPressed(msg))
    {
        uint8_t d = input_getPressedNumber(msg);
        if((d >= 1u) && (d <= UI_MODE_COUNT))
        {
            state.ui_screen = ui_state.last_main_state;
            state.txDisable = false;
            _ui_leaveToolsForMode(sync_rtx);
            _ui_setMode(uiModes[d - 1u], sync_rtx, queueFlags);
        }
        return;
    }
    if(msg.keys & (KEY_UP | KNOB_LEFT))
    {
        ui_state.mode_pick_sel =
            (ui_state.mode_pick_sel == 0)
                ? (uint8_t)(UI_MODE_COUNT - 1u)
                : (uint8_t)(ui_state.mode_pick_sel - 1u);
    }
    else if(msg.keys & (KEY_DOWN | KNOB_RIGHT))
    {
        ui_state.mode_pick_sel =
            (uint8_t)((ui_state.mode_pick_sel + 1u) % UI_MODE_COUNT);
    }
    else if(msg.keys & KEY_ENTER)
    {
        uint8_t idx = (ui_state.mode_pick_sel < UI_MODE_COUNT)
                          ? ui_state.mode_pick_sel : 0u;
        state.ui_screen = ui_state.last_main_state;
        state.txDisable = false;
        _ui_leaveToolsForMode(sync_rtx);
        _ui_setMode(uiModes[idx], sync_rtx, queueFlags);
    }
    else if(msg.keys & KEY_ESC)
    {
        state.ui_screen = ui_state.last_main_state;
        state.txDisable = false;
        *sync_rtx = true;
    }
}

/* Settings changed from outside the UI (ui_settingsChanged()) */
static volatile bool settingsChanged = false;

void ui_settingsChanged(void)
{
    settingsChanged = true;
    ui_pushEvent(EVENT_STATUS, 0);
}

bool ui_vfoMode(void)
{
    return (state.ui_screen != MAIN_MEM)
        && ((ui_state.last_main_state != MAIN_MEM)
            || (state.ui_screen == MAIN_VFO));
}

/**
 * Settings changed from outside: the backlight as they say (dimmed, or off
 * in standby, as it was) and the rtx configured again (squelch, M17).
 */
static void _ui_takeSettingsChange(bool *sync_rtx)
{
    if(!settingsChanged)
        return;
    settingsChanged = false;
    if(!standby)
        display_setBacklightLevel(dimmed ? _ui_dimLevel()
                                         : state.settings.brightness);
    /* Routing set from the PC is the VFO's (kept equal to it otherwise) */
    if(ui_vfoMode())
        _ui_seedRouting(&state.channel);
#ifdef CONFIG_DMR_RX
    _ui_dmrApplySettings();
#endif
#ifdef CONFIG_NXDN_RX
    _ui_nxdnApplySettings();
#endif
#ifdef CONFIG_P25
    _ui_p25ApplySettings();
#endif
#ifdef CONFIG_YSF
    _ui_ysfApplySettings();
#endif
#ifdef CONFIG_APRS
    aprs_setFrequency(state.settings.aprsFreq);
    aprs_setMyCall(state.settings.callsign, state.settings.aprsSsid);
    aprs_setPath(state.settings.aprsPath);
#endif
    *sync_rtx = true;
}

/* A mode asked for from outside the UI (ui_requestMode()), -1 for none */
static volatile int16_t requestedMode = -1;

bool ui_requestMode(uint8_t mode)
{
    size_t i = 0;
    while((i < UI_MODE_COUNT) && (uiModes[i] != mode))
        i++;
    if(i == UI_MODE_COUNT)
        return false;

    requestedMode = mode;
    ui_pushEvent(EVENT_STATUS, 0);
    return true;
}

uint8_t ui_modesBuiltIn(uint8_t *modes, uint8_t max)
{
    uint8_t n = 0;
    for(size_t i = 0; (i < UI_MODE_COUNT) && (n < max); i++)
        modes[n++] = uiModes[i];
    return n;
}

static void _ui_chEntryCancel(void);

/**
 * The mode asked for with ui_requestMode(), as a long 5 would change it,
 * from the main screen. Not while transmitting: the request is dropped.
 */
static void _ui_takeModeRequest(bool txOngoing, bool *sync_rtx)
{
    int16_t mode = requestedMode;
    if(mode < 0)
        return;
    requestedMode = -1;
    if(txOngoing || (rtx_getCurrentStatus().opStatus == TX))
        return;
    // The channel in use back first: the tools would put it back later, over
    // the new mode's
    _ui_leaveToolsForMode(sync_rtx);
    if((state.ui_screen != MAIN_VFO) && (state.ui_screen != MAIN_MEM))
    {
        state.ui_screen = (ui_state.last_main_state == MAIN_MEM) ? MAIN_MEM
                                                                 : MAIN_VFO;
        ui_state.edit_mode = false;
        macro_menu = false;
        state.txDisable = false;
    }
    _ui_chEntryCancel();
    #ifdef CONFIG_SCAN
    _ui_scanStop();
    #endif
    if(state.channel.mode != (uint8_t)mode)
        _ui_setMode((uint8_t)mode, sync_rtx, vp_getVoiceLevelQueueFlags());
}

/**
 * @return true for a long press of 5 on its own, which changes the mode.
 */
static bool _ui_isModeKey(kbd_msg_t msg)
{
    return msg.long_press && (msg.keys == KEY_5);
}

/* Typing a memory channel number: jump after this long without a key */
#define CH_ENTRY_TIMEOUT_MS 2000
/* Digits of a memory channel number */
#define CH_ENTRY_MAX_DIGITS 4

/*
 * Number key pressed in memory mode: typed when released, so that holding
 * it for its function does not type it first.
 */
static keyboard_t memPendingKey;

static void _ui_chEntryCancel(void)
{
    ui_state.ch_entry = 0;
    ui_state.ch_entry_digits = 0;
}

/**
 * Jump to the memory channel typed, if there is one with that number.
 */
static void _ui_chEntryConfirm(bool *sync_rtx)
{
    uint16_t number = ui_state.ch_entry;

    _ui_chEntryCancel();
    if(number == 0)
        return;

    // Zone slot number (when on a zone channel) or list index (on chlist)
    int32_t idx = _ui_channelIndexFromNumber(number);
    if(idx < 0)
        return;
    if((_ui_fsm_loadChannel((int16_t)idx, sync_rtx) != -1)
       && (state.channel_index == idx))
    {
        vp_announceChannelName(&state.channel, state.channel_number,
                               vp_getVoiceLevelQueueFlags());
    }
}

static void _ui_chEntryDigit(uint8_t digit, bool *sync_rtx)
{
    // No channel 0
    if((ui_state.ch_entry_digits == 0) && (digit == 0))
        return;

    ui_state.ch_entry = ui_state.ch_entry * 10 + digit;
    ui_state.ch_entry_digits++;
    ui_state.ch_entry_tick = getTick();
    vp_flush();
    vp_queueInteger(digit);
    vp_play();

    if(ui_state.ch_entry_digits >= CH_ENTRY_MAX_DIGITS)
        _ui_chEntryConfirm(sync_rtx);
}

static void _ui_fsm_menuMacro(kbd_msg_t msg, bool *sync_rtx);

/**
 * Number keys in memory mode:
 * - short press, on release: type a channel number; Enter jumps to it, ESC
 *   cancels, and it jumps on its own after CH_ENTRY_TIMEOUT_MS;
 * - long press: the function of side key + that number.
 * In T mode 0 on its own stays the recent calls key, see _ui_tetraKeys().
 *
 * @return true if the key was used.
 */
static bool _ui_memNumberKeys(kbd_msg_t msg, bool *sync_rtx)
{
    bool typing = ui_state.ch_entry_digits > 0;

    // Released before its long press: type it
    if((memPendingKey != 0) && ((msg.keys & memPendingKey) == 0))
    {
        if((memPendingKey == KEY_0) && !typing)
        {
#ifdef CONFIG_P25
            if(state.channel.mode == OPMODE_P25)
            {
                memPendingKey = 0;
                ui_state.last_main_state = state.ui_screen;
                ui_state.menu_selected = 0;
                state.ui_screen = P25_RECENT;
                return true;
            }
#endif
#ifdef CONFIG_YSF
            if(state.channel.mode == OPMODE_YSF)
            {
                memPendingKey = 0;
                ui_state.last_main_state = state.ui_screen;
                ui_state.menu_selected = 0;
                state.ui_screen = YSF_RECENT;
                return true;
            }
#endif
#ifdef CONFIG_DSTAR
            if(state.channel.mode == OPMODE_DSTAR)
            {
                memPendingKey = 0;
                ui_state.last_main_state = state.ui_screen;
                ui_state.menu_selected = 0;
                state.ui_screen = DSTAR_RECENT;
                return true;
            }
#endif
#ifdef UI_CALL_HISTORY
            // 0 first, no channel number: the call history
            memPendingKey = 0;
            _ui_historyOpen();
            return true;
#endif
        }
        _ui_chEntryDigit(__builtin_ctz(memPendingKey), sync_rtx);
        memPendingKey = 0;
        typing = ui_state.ch_entry_digits > 0;
        if(msg.keys == 0)
            return true;
    }

    keyboard_t number = msg.keys & KBD_NUM_MASK;
    bool oneNumber = (number != 0) && (msg.keys == number)
                  && ((number & (number - 1)) == 0);

    if(!oneNumber)
    {
        if(typing && (msg.keys & KEY_ENTER))
        {
            _ui_chEntryConfirm(sync_rtx);
            return true;
        }
        if(typing && (msg.keys & KEY_ESC))
        {
            _ui_chEntryCancel();
            return true;
        }
        // Any other key gives up the number and does its own thing
        if(msg.keys != 0)
            _ui_chEntryCancel();
        return false;
    }

    uint8_t digit = input_getPressedNumber(msg);

    #ifdef CONFIG_TETRA
    if((digit == 0) && !typing && (state.channel.mode == OPMODE_TETRA))
        return false;
    #endif
    #ifdef CONFIG_SCAN
    // Long 0: scan (FM, M17, DMR, NXDN); once a number is started, still a
    // digit
    if((digit == 0) && !typing && msg.long_press
       && (state.channel.mode != OPMODE_TETRA))
    {
        memPendingKey = 0;
        _ui_scanStart(sync_rtx);
        return true;
    }
    #endif
    if(msg.long_press)
    {
        memPendingKey = 0;
        if(digit == 0)
        {
            _ui_chEntryDigit(0, sync_rtx);
            return true;
        }
        _ui_chEntryCancel();
        _ui_fsm_menuMacro(msg, sync_rtx);
        return true;
    }

    memPendingKey = number;
    return true;
}

#ifdef CONFIG_UI_FM_SCREEN
/* VFO screen: a number pressed, typed when let go before its long press */
static keyboard_t vfoPendingKey;

/** Start typing a frequency in the VFO, with its first digit */
static void _ui_vfoStartInput(uint8_t digit)
{
    state.ui_screen = MAIN_VFO_INPUT;
    ui_state.input_position = 1;
    ui_state.input_set = SET_RX;
    vp_announceInputReceiveOrTransmit(false, vpqInit);
    vp_queueInteger(digit);
    vp_play();
    ui_state.new_tx_frequency = 0;
    ui_state.input_number = digit;
    ui_state.new_rx_frequency = _ui_freq_add_digit(0, ui_state.input_position,
                                                   digit);
}

/**
 * Number keys on the VFO screen: a short press starts typing a frequency
 * when let go; a long one does its shortcut (long 0 in FM: scan) and types
 * nothing, so holding 5 to change mode does not show a frequency typed.
 *
 * @return true if the key was used.
 */
static bool _ui_vfoNumberKeys(kbd_msg_t msg, bool *sync_rtx)
{
    if((vfoPendingKey != 0) && ((msg.keys & vfoPendingKey) == 0))
    {
        uint8_t digit = (uint8_t)__builtin_ctz(vfoPendingKey);
        vfoPendingKey = 0;
#ifdef UI_CALL_HISTORY
        // 0 does not start a frequency: the call history
        if(digit == 0)
        {
            _ui_historyOpen();
            return true;
        }
#endif
        _ui_vfoStartInput(digit);
        if(msg.keys == 0)
            return true;
    }

    keyboard_t number = msg.keys & KBD_NUM_MASK;
    bool oneNumber = (number != 0) && (msg.keys == number)
                  && ((number & (number - 1)) == 0);
    if(!oneNumber)
    {
        if(msg.keys != 0)
            vfoPendingKey = 0;
        return false;
    }

    uint8_t digit = input_getPressedNumber(msg);
    #ifdef CONFIG_TETRA
    // In T mode 0 is the recent calls key (_ui_tetraKeys())
    if((digit == 0) && (state.channel.mode == OPMODE_TETRA))
        return false;
    #endif

    if(msg.long_press)
    {
        vfoPendingKey = 0;
        #ifdef CONFIG_SCAN
        if((digit == 0) && (state.channel.mode == OPMODE_FM))
        {
            if(state.settings.scanRangeLo == 0)
                state.settings.scanRangeLo = 144000000U;
            if(state.settings.scanRangeHi == 0)
                state.settings.scanRangeHi = 148000000U;
            if(state.settings.scanRangeStep >= n_freq_steps)
                state.settings.scanRangeStep = 4;
            ui_state.last_main_state = state.ui_screen;
            _ui_rscanStart(sync_rtx);
            return true;
        }
        #endif
        _ui_fsm_menuMacro(msg, sync_rtx);
        return true;
    }

    vfoPendingKey = number;
    return true;
}
#endif

static void _ui_fsm_menuMacro(kbd_msg_t msg, bool *sync_rtx)
{
    // If there is no keyboard left and right select the menu entry to edit
#if defined(CONFIG_UI_NO_KEYBOARD)
    if (msg.keys & KNOB_LEFT)
    {
        ui_state.macro_menu_selected--;
        ui_state.macro_menu_selected += 9;
        ui_state.macro_menu_selected %= 9;
    }
    if (msg.keys & KNOB_RIGHT)
    {
        ui_state.macro_menu_selected++;
        ui_state.macro_menu_selected %= 9;
    }
    if ((msg.keys & KEY_ENTER) && !msg.long_press)
        ui_state.input_number = ui_state.macro_menu_selected + 1;
    else
        ui_state.input_number = 0;
#else // CONFIG_UI_NO_KEYBOARD
    ui_state.input_number = input_getPressedNumber(msg);
#endif // CONFIG_UI_NO_KEYBOARD
    // CTCSS Encode/Decode Selection
    enum vpQueueFlags queueFlags = vp_getVoiceLevelQueueFlags();

    switch(ui_state.input_number)
    {
        case 1:
            if(state.channel.mode == OPMODE_FM)
            {
                _ui_handleToneSelectScroll(true);
                *sync_rtx                 = true;
                vp_announceCTCSS(
                    state.channel.fm.rxToneEn, state.channel.fm.rxTone,
                    state.channel.fm.txToneEn, state.channel.fm.txTone,
                    queueFlags | vpqIncludeDescriptions);
            }
            break;
        case 2:
        case 3:
            if(state.channel.mode == OPMODE_FM)
            {
                int step = (ui_state.input_number == 3) ? 1 : -1;
                uint8_t idx = state.channel.fm.txTone;
                bool dcs = state.channel.txDcs;
                bool inv = state.channel.txDcsInv;
                bool rxMatched = !state.channel.fm.rxToneEn
                    || ((state.channel.fm.rxTone == idx)
                        && (state.channel.rxDcs == dcs)
                        && (!dcs || state.channel.rxDcsInv == inv));
                _ui_stepTone(&idx, &dcs, &inv, step);
                state.channel.fm.txTone = idx;
                state.channel.txDcs = dcs;
                state.channel.txDcsInv = inv;
                if(rxMatched)
                {
                    state.channel.fm.rxTone = idx;
                    state.channel.rxDcs = dcs;
                    state.channel.rxDcsInv = inv;
                }
                *sync_rtx = true;
                vp_announceCTCSS(state.channel.fm.rxToneEn,
                                 state.channel.fm.rxTone,
                                 state.channel.fm.txToneEn,
                                 state.channel.fm.txTone,
                                 queueFlags | vpqIncludeDescriptions);
            }
            break;
        case 4:
            if(state.channel.mode == OPMODE_FM)
            {
                state.channel.bandwidth++;
                state.channel.bandwidth %= 2;
                *sync_rtx = true;
                vp_announceBandwidth(state.channel.bandwidth, queueFlags);
            }
#ifdef CONFIG_DMR_RX
            // DMR: the timeslot shown (both, then TS1, TS2), as #
            else if(state.channel.mode == OPMODE_DMR)
                _ui_dmrStepSlot();
#endif
            break;
        case 5:
            _ui_leaveToolsForMode(sync_rtx);
            _ui_modePickOpen();
            return;
        case 6:
            state.channel.power = _ui_nextPower(state.channel.power, 1, true);

            *sync_rtx = true;
            vp_announcePower(state.channel.power, queueFlags);
            break;
#ifdef CONFIG_SCREEN_BRIGHTNESS
        case 7:
            _ui_changeBrightness(-5);
            vp_announceSettingsInt(&currentLanguage->brightness, queueFlags,
                                   state.settings.brightness);
            break;
        case 8:
            _ui_changeBrightness(+5);
            vp_announceSettingsInt(&currentLanguage->brightness, queueFlags,
                                   state.settings.brightness);
            break;
#endif
        case 9:
            ui_state.input_locked = !ui_state.input_locked;
            ui_toast(ui_state.input_locked ? "Locked" : "Unlocked", 1500,
                     UI_TOAST_INFO);
            break;
    }

    // Side + *: toggle Monitor (open squelch)
    if((msg.keys & KEY_STAR) && !msg.long_press)
    {
        state.monitor = !state.monitor;
        *sync_rtx = true;
        ui_toast(state.monitor ? "Monitor on" : "Monitor off", 1500,
                 UI_TOAST_INFO);
        return;
    }

    // Side + #: toggle Reverse in FM split channels
    if((msg.keys & KEY_HASH) && !msg.long_press)
    {
        if((state.channel.mode == OPMODE_FM)
           && (state.channel.rx_frequency != state.channel.tx_frequency))
        {
            state.reverse = !state.reverse;
            *sync_rtx = true;
            ui_toast(state.reverse ? "Reverse on" : "Reverse off", 1500,
                     UI_TOAST_INFO);
        }
        else
        {
            ui_toast("FM split only", 1500, UI_TOAST_WARN);
        }
        return;
    }

#ifdef CONFIG_SPECTRUM
    // Side key + 0 (short) from ANY mode on main screens: Band Scope
    bool mainScreen = (state.ui_screen == MAIN_VFO)
                   || (state.ui_screen == MAIN_MEM);
    if((msg.keys & KEY_0) && !msg.long_press && mainScreen)
    {
        macro_latched = false;
        macro_menu = false;
        _ui_spectrumOpen(sync_rtx);
        return;
    }
#endif
#ifdef CONFIG_TETRA_LOG
    // Side key + 0 (long): send the stored TETRA log over the cable
    if((msg.keys & KEY_0) && msg.long_press)
    {
        tetraLog_requestHistory();
        ui_toast("Sending log...", 1500, UI_TOAST_INFO);
    }
#endif

#if defined(PLATFORM_TTWRPLUS)
    if(msg.keys & KEY_VOLDOWN)
#else
    if(msg.keys & KEY_LEFT || msg.keys & KEY_DOWN || msg.keys & KNOB_LEFT)
#endif // PLATFORM_TTWRPLUS
    {
#ifdef CONFIG_KNOB_ABSOLUTE // If the radio has an absolute position knob
        state_setSqlLevel(&state, platform_getChSelector() - 1);
#endif // CONFIG_KNOB_ABSOLUTE
        if(state_sqlLevel(&state) > 0)
        {
            state_setSqlLevel(&state, state_sqlLevel(&state) - 1);
            *sync_rtx = true;
#ifdef CONFIG_SPECTRUM
            if(state.ui_screen == SPECTRUM)
                spectrum_hold(300);
#endif
            vp_announceSquelch(state_sqlLevel(&state), queueFlags);
        }
    }

#if defined(PLATFORM_TTWRPLUS)
    else if(msg.keys & KEY_VOLUP)
#else
    else if(msg.keys & KEY_RIGHT || msg.keys & KEY_UP || msg.keys & KNOB_RIGHT)
#endif // PLATFORM_TTWRPLUS
    {
#ifdef CONFIG_KNOB_ABSOLUTE
        state_setSqlLevel(&state, platform_getChSelector() - 1);
#endif
        if(state_sqlLevel(&state) < SETTINGS_SQL_MAX)
        {
            state_setSqlLevel(&state, state_sqlLevel(&state) + 1);
            *sync_rtx = true;
#ifdef CONFIG_SPECTRUM
            if(state.ui_screen == SPECTRUM)
                spectrum_hold(300);
#endif
            vp_announceSquelch(state_sqlLevel(&state), queueFlags);
        }
    }
}

static void _ui_menuUp(uint8_t menu_entries)
{
    if(ui_state.menu_selected > 0)
        ui_state.menu_selected -= 1;
    else
        ui_state.menu_selected = menu_entries - 1;
    vp_playMenuBeepIfNeeded(ui_state.menu_selected==0);
}

static void _ui_menuDown(uint8_t menu_entries)
{
    if(ui_state.menu_selected < menu_entries - 1)
        ui_state.menu_selected += 1;
    else
        ui_state.menu_selected = 0;
    vp_playMenuBeepIfNeeded(ui_state.menu_selected==0);
}

static void _ui_menuBack(uint8_t prev_state)
{
    if(ui_state.edit_mode)
    {
        ui_state.edit_mode = false;
    }
    else
    {
#ifdef CONFIG_NVM_SAVE_ON_CHANGE
        if((prev_state == MENU_SETTINGS)
           || ((state.ui_screen == MENU_SETTINGS) && (prev_state == MENU_TOP)))
            state_requestQuickSave();
#endif
        // Return to previous menu
        state.ui_screen = prev_state;
        // On the item it was left from; the main screens start over
        ui_state.menu_selected = 0;
        if((prev_state < UI_SCREEN_COUNT) && (prev_state != MAIN_VFO)
           && (prev_state != MAIN_MEM))
            ui_state.menu_selected = menuSelOfScreen[prev_state];
        vp_playMenuBeepIfNeeded(true);
    }
}

static void _ui_textInputReset(char *buf, size_t bufSize)
{
    ui_state.input_number = 0;
    ui_state.input_position = 0;
    ui_state.input_set = 0;
    ui_state.last_keypress = 0;
    memset(buf, 0, bufSize);
    buf[0] = '_';
}

static void _ui_textInputKeypadEx(char *buf, uint8_t max_len, kbd_msg_t msg,
                                  uint8_t charset)
{
    long long now = getTick();
    // Get currently pressed number key
    uint8_t num_key = input_getPressedChar(msg);

    bool key_timeout = ((now - ui_state.last_keypress) >= input_longPressTimeout);
    bool same_key = ui_state.input_number == num_key;
    const char *const *table = (charset == 2) ? symbols_ITU_T_E161_hex
                             : (charset == 1) ? symbols_ITU_T_E161_callsign
                                              : symbols_ITU_T_E161;
    uint8_t num_symbols = (uint8_t)strlen(table[num_key]);
    if(num_symbols == 0)
        return;

    // Return if max length is reached or finished editing last character
    if((ui_state.input_position >= max_len)
       || ((ui_state.input_position == (max_len - 1))
           && (key_timeout || !same_key)))
        return;

    // Skip keypad logic for first keypress
    if(ui_state.last_keypress != 0)
    {
        // Same key pressed and timeout not expired: cycle over chars of current key
        if(same_key && !key_timeout)
        {
            ui_state.input_set = (ui_state.input_set + 1) % num_symbols;
        }
        // Different key pressed: save current char and change key
        else
        {
            ui_state.input_position += 1;
            ui_state.input_set = 0;
        }
    }
    // Show current character on buffer
    buf[ui_state.input_position] = table[num_key][ui_state.input_set];
    // Announce the character
    vp_announceInputChar(buf[ui_state.input_position]);
    // Update reference values
    ui_state.input_number = num_key;
    ui_state.last_keypress = now;
}

static void _ui_textInputKeypad(char *buf, uint8_t max_len, kbd_msg_t msg,
                                bool callsign)
{
    _ui_textInputKeypadEx(buf, max_len, msg, callsign ? 1u : 0u);
}

static void _ui_textInputConfirm(char *buf)
{
    buf[ui_state.input_position + 1] = '\0';
}

static void _ui_textInputDel(char *buf)
{
    // announce the char about to be backspaced.
    // Note this assumes editing callsign.
    // If we edit a different buffer which allows the underline char, we may
    // not want to exclude it, but when editing callsign, we do not want to say
    // underline since it means the field is empty.
    if(buf[ui_state.input_position]
    && buf[ui_state.input_position]!='_')
        vp_announceInputChar(buf[ui_state.input_position]);

    buf[ui_state.input_position] = '\0';
    // Move back input cursor
    if(ui_state.input_position > 0)
    {
        ui_state.input_position--;
    // If we deleted the initial character, reset starting condition
    }
    else
        ui_state.last_keypress = 0;
    ui_state.input_set = 0;
}

static void _ui_numberInputKeypad(uint32_t *num, kbd_msg_t msg)
{
    long long now = getTick();

#ifdef CONFIG_UI_NO_KEYBOARD
    // If knob is turned, increment or Decrement
    if (msg.keys & KNOB_LEFT)
    {
        *num = *num + 1;
        if (*num % 10 == 0)
            *num = *num - 10;
    }

    if (msg.keys & KNOB_RIGHT)
    {
        if (*num == 0)
            *num = 9;
        else
        {
            *num = *num - 1;
            if (*num % 10 == 9)
                *num = *num + 10;
        }
    }

    // If enter is pressed, advance to the next digit
    if (msg.keys & KEY_ENTER)
    {
        uint32_t tmp = 0;
        if (!__builtin_mul_overflow(*num, 10, &tmp))
            *num = tmp;
    }

    // Announce the character
    vp_announceInputChar('0' + *num % 10);

    // Update reference values
    ui_state.input_number = *num % 10;
#else
    // Get currently pressed number key
    uint8_t num_key = input_getPressedNumber(msg);

    uint32_t tmp = 0;

    // Add a another digit onto the offset only if
    // it won't cause an overflow
    if (__builtin_mul_overflow(*num, 10, &tmp) ||
        __builtin_add_overflow(tmp, num_key, &tmp))
        return;

    *num = tmp;

    // Announce the character
    vp_announceInputChar('0' + num_key);

    // Update reference values
    ui_state.input_number = num_key;
#endif

    ui_state.last_keypress = now;
}

static void _ui_numberInputDel(uint32_t *num)
{
    // announce the digit about to be backspaced.
    vp_announceInputChar('0' + *num % 10);
    *num /= 10;

    // Move back input cursor
    if(ui_state.input_position > 0)
        ui_state.input_position--;
    else
        ui_state.last_keypress = 0;

    ui_state.input_set = 0;
}

void ui_init()
{
    last_event_tick = getTick();
    redraw_needed = true;
    _ui_calculateLayout(&layout);
    layout_ready = true;
    // Initialize struct ui_state to all zeroes
    // This syntax is called compound literal
    // https://stackoverflow.com/questions/6891720/initialize-reset-struct-to-zero-null
    ui_state = (const struct ui_state_t){ 0 };
    if((state.settings.stepIndex > 0)
       && ((size_t)(state.settings.stepIndex - 1u) < n_freq_steps))
        state.step_index = (uint8_t)(state.settings.stepIndex - 1u);
#ifdef CONFIG_SPECTRUM
    // Spectrum view: restore saved zoom/center, default cursor step Auto (0)
    ui_state.spec_zoom =
        (state.settings.specZoom > 0 && state.settings.specZoom <= SPECTRUM_ZOOMS)
            ? (uint8_t)(state.settings.specZoom - 1u)
            : SPECTRUM_ZOOM_START;
    ui_state.spec_center = state.settings.specCenter;
    ui_state.spec_step_index = 0;
#endif

#ifdef CONFIG_TETRA
    // Load user talkgroup Ignore/Save overrides from NVM
    tetraIds_userInit();
    // TETRA settings, and the talkgroup filter of the last power off
    _ui_tetraApplySettings();
    if (!state.settings.tetraFilterReset
        && state.settings.tetraFilter < tetraIds_filterCount()) {
        for (uint8_t i = 0; i < state.settings.tetraFilter; i++)
            tetraIds_stepFilter(1);
    }
#endif
#ifdef UI_MEMORY_BY_MODE
    _ui_memoryIndicesInvalidate();
    _ui_vfoModeCacheReset();
    _ui_checkStartChannel();
#endif
    /* The VFO's routing is kept in the settings (and a VFO stored by
     * earlier firmware followed them); a memory channel keeps its own */
    if(ui_vfoMode())
        _ui_seedRouting(&state.channel);
#ifdef CONFIG_DMR_RX
    _ui_dmrApplySettings();
#endif
#ifdef CONFIG_NXDN_RX
    _ui_nxdnApplySettings();
#endif
#ifdef CONFIG_P25
    _ui_p25ApplySettings();
#endif
#ifdef CONFIG_YSF
    _ui_ysfApplySettings();
#endif
#ifdef CONFIG_APRS
    aprs_setFrequency(state.settings.aprsFreq);
    aprs_setMyCall(state.settings.callsign, state.settings.aprsSsid);
    aprs_setPath(state.settings.aprsPath);
#endif
#ifdef TARGET_C62
    {
        char crashBuf[40];
        if(platform_lastCrash(crashBuf, sizeof(crashBuf)))
            ui_toast("Recovered from fault", 3000, UI_TOAST_WARN);
    }
#endif

    // Turned off on a memory channel: start on it again, the VFO kept
    state.vfo_channel = state.channel;
    state.ui_screen = MAIN_VFO;
    ui_state.last_main_state = MAIN_VFO;
    if(state.settings.memChannel != 0)
    {
        bool sync = false;
        uint16_t saved = state.settings.memChannel;
        int16_t loadIdx = -1;
#ifdef CONFIG_MEMCH
        if((saved & MEMCH_PERSIST_FLAG) != 0)
        {
            uint16_t slot = (uint16_t)(saved & MEMCH_PERSIST_MASK);
            int n = (slot < MEMCH_SLOTS) ? memch_slotToIndex(slot) : -1;
            if(n >= 0)
                loadIdx = (int16_t)(_ui_zoneBase() + n);
        }
        else
#endif
        {
            loadIdx = (int16_t)(saved - 1);
        }
        if((loadIdx >= 0) && (_ui_fsm_loadChannel(loadIdx, &sync) != -1))
        {
            state.ui_screen = MAIN_MEM;
            ui_state.last_main_state = MAIN_MEM;
            // Upgrade legacy flat index encoding to stable slot encoding
            state.settings.memChannel =
                _ui_encodeMemChannel(state.channel_index);
        }
        else
        {
            // Not in the channel list or active zone any more
            state.settings.memChannel = 0;
        }
    }
}

/*
 * ============================ Start screen =================================
 *
 * An emblem (a gold beacon with radio waves on both sides), the two-tone
 * wordmark of the firmware letter-spaced under it, an accent rule, and the
 * credit and version at the foot. Drawn once at power on.
 */
#if CONFIG_SCREEN_HEIGHT > 64

#define SPLASH_PI 3.14159265f

/** A colour with a coverage (0..1) as its alpha. */
static color_t _ui_splashAlpha(color_t c, float coverage)
{
    if (coverage <= 0.0f)
        coverage = 0.0f;
    if (coverage >= 1.0f)
        coverage = 1.0f;
    c.alpha = (uint8_t)(coverage * 255.0f + 0.5f);
    return c;
}

/**
 * One side of the emblem's waves: a ring band from r to r + thick,
 * anti-aliased, over +- span degrees around the horizontal, fading out to
 * its tips.
 *
 * @param dir: +1 right of the centre, -1 left.
 */
static void _ui_splashWave(int16_t cx, int16_t cy, float r, float thick,
                           float spanDeg, int dir, color_t color)
{
    float rOut = r + thick;
    float span = spanDeg * SPLASH_PI / 180.0f;
    int16_t ext = (int16_t)(rOut + 1.0f);

    for (int16_t dy = -ext; dy <= ext; dy++) {
        for (int16_t dx = 1; dx <= ext; dx++) {
            float fx = (float)dx;
            float fy = (float)dy;
            float d = sqrtf(fx * fx + fy * fy);
            float in = d - r + 0.5f;
            float out = rOut - d + 0.5f;
            float cov = (in < out) ? in : out;
            if (cov <= 0.0f)
                continue;
            float t = atan2f(fabsf(fy), fx) / span;
            if (t >= 1.0f)
                continue;
            float fade = (t < 0.55f) ? 1.0f : (1.0f - t) / 0.45f;
            color_t c = _ui_splashAlpha(color, cov * fade);
            if (c.alpha < 8)
                continue;
            point_t p = { (int16_t)(cx + dir * dx), (int16_t)(cy + dy) };
            gfx_setPixel(p, c);
        }
    }
}

/**
 * An anti-aliased disc, with a soft glow of the same colour around it.
 */
static void _ui_splashBeacon(int16_t cx, int16_t cy, float radius,
                             float glow, color_t color)
{
    int16_t ext = (int16_t)(radius + glow + 1.0f);

    for (int16_t dy = -ext; dy <= ext; dy++) {
        for (int16_t dx = -ext; dx <= ext; dx++) {
            float d = sqrtf((float)(dx * dx + dy * dy));
            float cov = radius + 0.5f - d;
            if (cov < 1.0f && glow > 0.0f) {
                // Outside the disc: the glow, fading with the distance
                float g = 1.0f - (d - radius) / glow;
                float halo = (g > 0.0f) ? g * g * 0.22f : 0.0f;
                if (cov < halo)
                    cov = halo;
            }
            color_t c = _ui_splashAlpha(color, cov);
            if (c.alpha < 6)
                continue;
            point_t p = { (int16_t)(cx + dx), (int16_t)(cy + dy) };
            gfx_setPixel(p, c);
        }
    }
}

/** Width of a text printed with track px between its letters. */
static uint16_t _ui_splashTrackedWidth(fontSize_t font, const char *text,
                                       uint8_t track)
{
    uint16_t w = 0;
    char one[2] = { 0, 0 };

    for (size_t i = 0; text[i] != '\0'; i++) {
        one[0] = text[i];
        w += gfx_getTextWidth(font, one);
        if (text[i + 1] != '\0')
            w += track;
    }
    return w;
}

/** Print a text with track px between its letters. @return the x after. */
static int16_t _ui_splashTracked(point_t pos, fontSize_t font, color_t color,
                                 const char *text, uint8_t track)
{
    char one[2] = { 0, 0 };

    for (size_t i = 0; text[i] != '\0'; i++) {
        one[0] = text[i];
        gfx_printBuffer(pos, font, TEXT_ALIGN_LEFT, color, one);
        pos.x = (int16_t)(pos.x + gfx_getTextWidth(font, one) + track);
    }
    return pos.x;
}

/**
 * The two words of the wordmark: from CONFIG_SPLASH_LOGO ("U L T R A\n6 2"),
 * spaces taken out, the first line and the second.
 */
static void _ui_splashWords(char *first, char *second, size_t len)
{
#ifdef CONFIG_SPLASH_LOGO
    const char *logo = CONFIG_SPLASH_LOGO;
#else
    const char *logo = "OPEN\nRTX";
#endif
    char *out = first;
    size_t n = 0;

    first[0] = '\0';
    second[0] = '\0';
    for (size_t i = 0; logo[i] != '\0'; i++) {
        if (logo[i] == '\n' && out == first) {
            out = second;
            n = 0;
            continue;
        }
        if (logo[i] == ' ' || n + 1 >= len)
            continue;
        out[n++] = logo[i];
        out[n] = '\0';
    }
}
#endif /* CONFIG_SCREEN_HEIGHT > 64 */

void ui_drawSplashScreen()
{
    gfx_clearScreen();

    #if CONFIG_SCREEN_HEIGHT > 64
    const int16_t cx = CONFIG_SCREEN_WIDTH / 2;
    const int16_t emblemY = CONFIG_SCREEN_HEIGHT * 30 / 100;
    int16_t wordY = CONFIG_SCREEN_HEIGHT * 67 / 100;
    const int16_t ruleY = wordY + 9;
    const int16_t footY = CONFIG_SCREEN_HEIGHT - 11;

    // Emblem: the beacon and three waves each side, fainter outwards
    _ui_splashBeacon(cx, emblemY, 3.2f, 7.0f, UI_COLOR_BRAND);
    static const float waveR[3] = { 8.0f, 14.0f, 20.0f };
    static const uint8_t waveTint[3] = { 255, 190, 115 };
    for (int i = 0; i < 3; i++) {
        color_t c = _ui_tint(UI_COLOR_ACCENT, waveTint[i]);
        _ui_splashWave(cx, emblemY, waveR[i], 2.0f, 44.0f, 1, c);
        _ui_splashWave(cx, emblemY, waveR[i], 2.0f, 44.0f, -1, c);
    }

    // Wordmark: first word in the primary ink, second in the brand gold.
    // Pick the largest font + tracking that fits cleanly inside the margins.
    char first[16], second[16];
    _ui_splashWords(first, second, sizeof(first));
    static const struct {
        fontSize_t font;
        uint8_t track;
        uint8_t space;
    } wordFits[] = {
        { FONT_SIZE_16PT, 2, 9 },
        { FONT_SIZE_16PT, 1, 7 },
        { FONT_SIZE_16PT, 0, 5 },
        { FONT_SIZE_12PT, 2, 8 },
        { FONT_SIZE_12PT, 1, 6 },
        { FONT_SIZE_12PT, 0, 4 },
        { FONT_SIZE_10PT, 0, 4 },
    };
    const uint16_t maxWordW = (CONFIG_SCREEN_WIDTH > 12)
                            ? (uint16_t)(CONFIG_SCREEN_WIDTH - 12)
                            : CONFIG_SCREEN_WIDTH;
    fontSize_t wordFont = FONT_SIZE_10PT;
    uint8_t track = 0;
    uint16_t w1 = 0, w2 = 0, space = 0;
    for (size_t i = 0; i < sizeof(wordFits) / sizeof(wordFits[0]); i++) {
        wordFont = wordFits[i].font;
        track = wordFits[i].track;
        w1 = _ui_splashTrackedWidth(wordFont, first, track);
        w2 = _ui_splashTrackedWidth(wordFont, second, track);
        space = (second[0] != '\0') ? wordFits[i].space : 0;
        if ((uint16_t)(w1 + space + w2) <= maxWordW)
            break;
    }
    if (wordFont <= FONT_SIZE_12PT)
        wordY -= 2;
    point_t wp = { (int16_t)(cx - (w1 + space + w2) / 2), wordY };
    wp.x = _ui_splashTracked(wp, wordFont, UI_COLOR_TEXT, first, track);
    wp.x = (int16_t)(wp.x - track + space);
    _ui_splashTracked(wp, wordFont, UI_COLOR_BRAND, second, track);

    // Accent rule under the wordmark
    point_t rule = { (int16_t)(cx - 12), ruleY };
    gfx_drawRoundRect(rule, 24, 2, 1, UI_COLOR_ACCENT, true);

    // Foot: credit (or callsign) . version
    #ifdef CONFIG_SPLASH_LINE
    const char *credit = CONFIG_SPLASH_LINE;
    #else
    const char *credit = state.settings.callsign;
    #endif
    char version[16] = "";
    #ifdef GIT_VERSION
    {
        const char *v = GIT_VERSION;
        const char *dash = strrchr(v, '-');
        if (dash != NULL && dash[1] == 'v')
            v = dash + 1;
        snprintf(version, sizeof(version), "%.15s", v);
    }
    #endif
    const fontSize_t footFont = FONT_SIZE_6PT;
    uint16_t cw = gfx_getTextWidth(footFont, credit);
    uint16_t vw = gfx_getTextWidth(footFont, version);
    uint16_t sep = (cw > 0 && vw > 0) ? 14 : 0;
    point_t fp = { (int16_t)(cx - (cw + sep + vw) / 2), footY };
    gfx_printBuffer(fp, footFont, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_2, credit);
    if (sep > 0) {
        point_t dot = { (int16_t)(fp.x + cw + sep / 2 - 2),
                        (int16_t)(footY - 3) };
        gfx_drawRect(dot, 2, 2, UI_COLOR_TEXT_3, true);
    }
    fp.x = (int16_t)(fp.x + cw + sep);
    gfx_printBuffer(fp, footFont, TEXT_ALIGN_LEFT, UI_COLOR_TEXT_3, version);

    #else
    // Small screens: the wordmark and the credit, in the brand colours
    static const point_t    logo_orig = {0, 19};
    static const point_t    call_orig = {0, CONFIG_SCREEN_HEIGHT - 8};
    static const fontSize_t logo_font = FONT_SIZE_8PT;
    static const fontSize_t call_font = FONT_SIZE_6PT;

    #ifdef CONFIG_SPLASH_LOGO
    // A radio's own start screen (hwconfig.h)
    gfx_print(logo_orig, logo_font, TEXT_ALIGN_CENTER, UI_COLOR_BRAND, CONFIG_SPLASH_LOGO);
    gfx_print(call_orig, call_font, TEXT_ALIGN_CENTER, UI_COLOR_TEXT_2, CONFIG_SPLASH_LINE);
    #else
    gfx_print(logo_orig, logo_font, TEXT_ALIGN_CENTER, UI_COLOR_BRAND, "O P N\nR T X");
    gfx_print(call_orig, call_font, TEXT_ALIGN_CENTER, UI_COLOR_TEXT_2, state.settings.callsign);
    #endif
    #endif

    vp_announceSplashScreen();
}

/**
 * The memory channel in use, kept with the settings, so that the radio
 * starts on it again (ui_init()); 0 in VFO mode. Only on the main screens:
 * a menu keeps what was there.
 */
static void _ui_rememberMemory(void)
{
    uint16_t want;
    if(state.ui_screen == MAIN_MEM)
        want = _ui_encodeMemChannel(state.channel_index);
    else if(state.ui_screen == MAIN_VFO)
        want = 0;
    else
        return;
    if(state.settings.memChannel != want)
        state.settings.memChannel = want;
}

void ui_saveState()
{
    _ui_rememberMemory();
    last_state = state;
}

#ifdef CONFIG_GPS
static uint16_t priorGPSSpeed = 0;
static int16_t  priorGPSAltitude = 0;
static int16_t  priorGPSDirection = 500; // impossible value init.
static uint8_t  priorGPSFixQuality= 0;
static uint8_t  priorGPSFixType = 0;
static uint8_t  priorSatellitesInView = 0;
static uint32_t vpGPSLastUpdate = 0;

static enum vpGPSInfoFlags GetGPSDirectionOrSpeedChanged()
{
    if (!state.settings.gps_enabled)
        return vpGPSNone;

    uint32_t now = getTick();
    if (now - vpGPSLastUpdate < 8000)
        return vpGPSNone;

    enum vpGPSInfoFlags whatChanged = vpGPSNone;

    if (state.gps_data.fix_quality != priorGPSFixQuality)
    {
        whatChanged |= vpGPSFixQuality;
        priorGPSFixQuality= state.gps_data.fix_quality;
    }

    if (state.gps_data.fix_type != priorGPSFixType)
    {
        whatChanged |= vpGPSFixType;
        priorGPSFixType = state.gps_data.fix_type;
    }

    if (state.gps_data.speed != priorGPSSpeed)
    {
        whatChanged |= vpGPSSpeed;
        priorGPSSpeed = state.gps_data.speed;
    }

    if (state.gps_data.altitude != priorGPSAltitude)
    {
        whatChanged |= vpGPSAltitude;
        priorGPSAltitude = state.gps_data.altitude;
    }

    if (state.gps_data.tmg_true != priorGPSDirection)
    {
        whatChanged |= vpGPSDirection;
        priorGPSDirection = state.gps_data.tmg_true;
    }

    if (state.gps_data.satellites_in_view != priorSatellitesInView)
    {
        whatChanged |= vpGPSSatCount;
        priorSatellitesInView = state.gps_data.satellites_in_view;
    }

    if (whatChanged)
        vpGPSLastUpdate=now;

    return whatChanged;
}
#endif // CONFIG_GPS

#ifdef CONFIG_MEMCH
/* On-radio Channel Editor (Menu > Channel edit) */
channel_t ui_chedit_ch;

static uint8_t _ui_cheditBuildFields(uint8_t out[14])
{
    uint8_t n = 0;
    if(!ui_state.chedit_vfo)
        out[n++] = CHEDIT_F_NAME;
    out[n++] = CHEDIT_F_MODE;
    out[n++] = CHEDIT_F_RX_FREQ;
    out[n++] = CHEDIT_F_TX_FREQ;
    out[n++] = CHEDIT_F_WIDTH;
    out[n++] = CHEDIT_F_POWER;
    out[n++] = CHEDIT_F_RX_ONLY;
    switch(ui_chedit_ch.mode)
    {
        case OPMODE_FM:
            out[n++] = CHEDIT_F_FM_RX_TONE;
            out[n++] = CHEDIT_F_FM_TX_TONE;
            break;
        case OPMODE_DMR:
            out[n++] = CHEDIT_F_DMR_CC;
            out[n++] = CHEDIT_F_DMR_SLOT;
            out[n++] = CHEDIT_F_DMR_TX_TG;
            out[n++] = CHEDIT_F_DMR_CALL;
            break;
        case OPMODE_NXDN:
            out[n++] = CHEDIT_F_NXDN_RAN;
            out[n++] = CHEDIT_F_NXDN_TX_TG;
            break;
        case OPMODE_P25:
            out[n++] = CHEDIT_F_P25_NAC;
            out[n++] = CHEDIT_F_P25_TX_TG;
            break;
        case OPMODE_YSF:
            out[n++] = CHEDIT_F_YSF_DGID;
            out[n++] = CHEDIT_F_YSF_TX_DGID;
            break;
        case OPMODE_M17:
            out[n++] = CHEDIT_F_M17_CAN;
            break;
        default:
            break;
    }
    out[n++] = CHEDIT_F_SAVE;
    return n;
}

uint8_t _ui_cheditFormCount(void)
{
    uint8_t fields[14];
    return _ui_cheditBuildFields(fields);
}

uint8_t _ui_cheditFormField(uint8_t row)
{
    uint8_t fields[14];
    uint8_t n = _ui_cheditBuildFields(fields);
    return (row < n) ? fields[row] : CHEDIT_F_SAVE;
}

/** The actions on the slot chosen: Edit VFO from the VFO only */
static uint8_t _ui_cheditBuildActions(uint8_t out[CHEDIT_ACT_NUM])
{
    uint8_t n = 0;
    out[n++] = CHEDIT_ACT_EDIT;
    out[n++] = CHEDIT_ACT_SAVE_VFO;
    if(memch_used(ui_state.chedit_slot))
    {
        out[n++] = CHEDIT_ACT_GOTO;
        out[n++] = CHEDIT_ACT_DELETE;
    }
    if(ui_state.last_main_state == MAIN_VFO)
        out[n++] = CHEDIT_ACT_EDIT_VFO;
    return n;
}

uint8_t _ui_cheditActionCount(void)
{
    uint8_t actions[CHEDIT_ACT_NUM];
    return _ui_cheditBuildActions(actions);
}

uint8_t _ui_cheditActionAt(uint8_t row)
{
    uint8_t actions[CHEDIT_ACT_NUM];
    uint8_t n = _ui_cheditBuildActions(actions);
    return (row < n) ? actions[row] : CHEDIT_ACT_NUM;
}

void _ui_slotLabel(char *buf, size_t len, uint16_t slot)
{
    snprintf(buf, len, "Z%u-%u", (unsigned)(slot / MEMCH_ZONE_SLOTS + 1),
             (unsigned)(slot % MEMCH_ZONE_SLOTS + 1));
}

static void _ui_cheditSetStatus(const char *msg, int slot, uint8_t kind)
{
    char buf[32], label[12];
    if(slot >= 0)
    {
        _ui_slotLabel(label, sizeof(label), (uint16_t)slot);
        snprintf(buf, sizeof(buf), "%s %s", msg, label);
    }
    else
        snprintf(buf, sizeof(buf), "%s", msg);
    ui_toast(buf, 2000, kind);
}

/** Leaving the VFO for memory mode: the VFO kept, as on the main screen */
static void _ui_cheditKeepVfo(void)
{
    if(ui_state.last_main_state != MAIN_VFO)
        return;
    state.vfo_channel = state.channel;
#ifdef UI_MEMORY_BY_MODE
    if(state.channel.mode < ARRAY_SIZE(vfoOfMode))
    {
        vfoOfMode[state.channel.mode] = state.channel;
        vfoOfModeSet[state.channel.mode] = true;
    }
#endif
}

/** Active zone slot (0..1999) if in MAIN_MEM on a zone channel, else -1 */
static int _ui_activeZoneSlot(void)
{
    bool onMem = (state.ui_screen == MAIN_MEM)
              || ((ui_state.last_main_state == MAIN_MEM)
                  && (state.ui_screen != MAIN_VFO));
    if(!onMem || state.bank_enabled)
        return -1;
    int32_t base = _ui_zoneBase();
    if((int32_t)state.channel_index < base)
        return -1;
    return memch_nth((uint16_t)(state.channel_index - base));
}

/**
 * Sync memory-mode indices and active channel after a successful memch_save().
 * prevSlot is the active zone slot captured BEFORE the save (-1 if not on one).
 */
static void _ui_afterZoneSave(int prevSlot, uint16_t savedSlot, bool *sync_rtx)
{
    _ui_channelCacheInvalidate();
#ifdef UI_MEMORY_BY_MODE
    _ui_memoryIndicesInvalidate();
#endif
#ifdef CONFIG_CHEDITS
    bool stored = (editedIndex >= 0);
    editedIndex = -1;
#endif
    if(prevSlot < 0)
        return;

    int newN = memch_indexOf((uint16_t)prevSlot);
    if(newN < 0)
        return;

    int32_t newIdx = _ui_zoneBase() + newN;
    if((uint16_t)prevSlot == savedSlot)
    {
        /* Active slot overwritten: reload channel and re-sync RTX */
        _ui_fsm_loadChannel((int16_t)newIdx, sync_rtx);
    }
    else if((int32_t)state.channel_index != newIdx)
    {
        /* Earlier slot inserted: keep active channel, shift index/number */
        state.channel_index = (uint16_t)newIdx;
        state.channel_number = _ui_channelDisplayNumber(newIdx);
#ifdef UI_MEMORY_BY_MODE
        _ui_memoryNoteLoaded(newIdx, state.channel.mode);
#endif
#ifdef CONFIG_CHEDITS
        editedIndex = stored ? newIdx : -1;
        editedChannel = state.channel;
#endif
        state.settings.memChannel = _ui_encodeMemChannel(newIdx);
#ifdef CONFIG_NVM_SAVE_ON_CHANGE
        state_requestQuickSave();
#endif
    }
    else
    {
#ifdef UI_MEMORY_BY_MODE
        _ui_memoryNoteLoaded(newIdx, state.channel.mode);
#endif
#ifdef CONFIG_CHEDITS
        editedIndex = stored ? newIdx : -1;
        editedChannel = state.channel;
#endif
    }
}

/**
 * Make a zone the current one: memory mode on its first valid channel (the
 * list's first valid channel if the zone is empty).
 */
static void _ui_zoneUse(uint8_t zone, bool *sync_rtx)
{
    if(memch_setZone(zone) < 0)
    {
        ui_toast("Write failed", 2000, UI_TOAST_ERR);
        return;
    }
    state.bank_enabled = false;
    _ui_channelCacheInvalidate();
#ifdef UI_MEMORY_BY_MODE
    _ui_memoryIndicesInvalidate();
#endif
#ifdef CONFIG_CHEDITS
    editedIndex = -1;
#endif
    _ui_cheditKeepVfo();

    uint16_t zCount = memch_count();
    int32_t base = _ui_zoneBase();
    bool loaded = false;
    if(zCount > 0)
    {
        for(uint16_t k = 0; k < zCount; k++)
        {
            if(_ui_fsm_loadChannel((int16_t)(base + k), sync_rtx) != -1)
            {
                loaded = true;
                break;
            }
        }
    }
    else
    {
        for(int32_t i = 0; i < base; i++)
        {
            if(_ui_fsm_loadChannel((int16_t)i, sync_rtx) != -1)
            {
                loaded = true;
                break;
            }
        }
    }

    if(loaded)
    {
        ui_state.last_main_state = MAIN_MEM;
        state.ui_screen = MAIN_MEM;
        state.settings.memChannel = _ui_encodeMemChannel(state.channel_index);
    }
    else if(ui_state.last_main_state == MAIN_MEM)
    {
        // Memory mode has no loadable channel: restore the saved VFO
        state.channel = state.vfo_channel;
        state.reverse = false;
        _ui_applyChannelFilters();
        *sync_rtx = true;
        ui_state.last_main_state = MAIN_VFO;
        state.ui_screen = MAIN_VFO;
        state.settings.memChannel = 0;
    }
    else
    {
        state.ui_screen = ui_state.last_main_state;
    }
#ifdef CONFIG_NVM_SAVE_ON_CHANGE
    state_requestQuickSave();
#endif

    char name[MEMCH_NAME_LEN + 1], buf[32];
    memch_zoneName(zone, name, sizeof(name));
    if(zCount == 0)
    {
        snprintf(buf, sizeof(buf), "%s: empty", name);
        ui_toast(buf, 1500, UI_TOAST_INFO);
    }
    else if(!loaded)
    {
        snprintf(buf, sizeof(buf), "%s: no valid ch", name);
        ui_toast(buf, 2000, UI_TOAST_ERR);
    }
    else
    {
        snprintf(buf, sizeof(buf), "%s", name);
        ui_toast(buf, 1500, UI_TOAST_INFO);
    }
}

/* The zones: Menu > Zone picks one, Menu > Channel edit opens one */
static void _ui_cheditZonesKeys(kbd_msg_t msg, bool *sync_rtx)
{
    if(msg.long_press)
        return;
    uint8_t zone = (uint8_t)(ui_state.chedit_slot / MEMCH_ZONE_SLOTS);
    if(msg.keys & (KEY_UP | KNOB_LEFT))
        zone = (zone == 0) ? (MEMCH_ZONES - 1) : (uint8_t)(zone - 1);
    else if(msg.keys & (KEY_DOWN | KNOB_RIGHT))
        zone = (uint8_t)((zone + 1) % MEMCH_ZONES);
    else if(msg.keys & KEY_ENTER)
    {
        if(ui_state.chedit_pick)
        {
            _ui_zoneUse(zone, sync_rtx);
            return;
        }
        ui_state.chedit_action = 0;
        ui_state.chedit_naming = false;
        state.ui_screen = CHEDIT_ZONE_ACT;
        return;
    }
    else if(msg.keys & KEY_ESC)
    {
        _ui_menuBack(ui_state.chedit_from_key ? ui_state.last_main_state
                                              : MENU_TOP);
        return;
    }
    else
        return;
    ui_state.chedit_slot = (uint16_t)(zone * MEMCH_ZONE_SLOTS);
}

/* Channel edit, on a zone: its slots, its name, or make it current */
static void _ui_cheditZoneActKeys(kbd_msg_t msg, bool *sync_rtx)
{
    uint8_t zone = (uint8_t)(ui_state.chedit_slot / MEMCH_ZONE_SLOTS);

    if(ui_state.chedit_naming)
    {
        if(msg.keys & KEY_ENTER)
        {
            _ui_textInputConfirm(ui_state.new_name);
            char *p = ui_state.new_name;
            if(p[0] == '_')
                p[0] = '\0';
            if(memch_renameZone(zone, p) == 0)
                ui_toast("Zone renamed", 1500, UI_TOAST_OK);
            else
                ui_toast("Write failed", 2000, UI_TOAST_ERR);
            ui_state.chedit_naming = false;
        }
        else if(msg.keys & KEY_ESC)
            ui_state.chedit_naming = false;
        else if(msg.keys & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT))
            _ui_textInputDel(ui_state.new_name);
        else if(input_isCharPressed(msg))
            _ui_textInputKeypad(ui_state.new_name, MEMCH_NAME_LEN, msg, false);
        return;
    }

    if(msg.long_press)
        return;
    if(msg.keys & (KEY_UP | KNOB_LEFT))
        ui_state.chedit_action = (ui_state.chedit_action == 0)
                               ? (ZONE_ACT_NUM - 1)
                               : (uint8_t)(ui_state.chedit_action - 1);
    else if(msg.keys & (KEY_DOWN | KNOB_RIGHT))
        ui_state.chedit_action =
            (uint8_t)((ui_state.chedit_action + 1) % ZONE_ACT_NUM);
    else if(msg.keys & KEY_ESC)
        state.ui_screen = CHEDIT_ZONES;
    else if(msg.keys & KEY_ENTER)
    {
        switch(ui_state.chedit_action)
        {
            case ZONE_ACT_OPEN:
                state.ui_screen = CHEDIT_LIST;
                break;
            case ZONE_ACT_RENAME:
                _ui_textInputReset(ui_state.new_name,
                                   sizeof(ui_state.new_name));
                ui_state.chedit_naming = true;
                break;
            case ZONE_ACT_USE:
                _ui_zoneUse(zone, sync_rtx);
                break;
        }
    }
}

static void _ui_cheditStepTone(bool tx, int step)
{
    uint16_t count = _ui_tonePickCount();
    uint16_t pos = tx
        ? _ui_tonePickPos(ui_chedit_ch.fm.txToneEn != 0,
                          ui_chedit_ch.fm.txTone,
                          ui_chedit_ch.txDcs != 0,
                          ui_chedit_ch.txDcsInv != 0)
        : _ui_tonePickPos(ui_chedit_ch.fm.rxToneEn != 0,
                          ui_chedit_ch.fm.rxTone,
                          ui_chedit_ch.rxDcs != 0,
                          ui_chedit_ch.rxDcsInv != 0);
    pos = (uint16_t)((pos + count + step) % count);
    bool en = false, dcs = false, inv = false;
    uint8_t idx = 0;
    _ui_tonePickGet(pos, &en, &idx, &dcs, &inv);
    if(tx)
    {
        ui_chedit_ch.fm.txToneEn = en ? 1 : 0;
        ui_chedit_ch.fm.txTone = idx;
        ui_chedit_ch.txDcs = dcs ? 1 : 0;
        ui_chedit_ch.txDcsInv = inv ? 1 : 0;
    }
    else
    {
        ui_chedit_ch.fm.rxToneEn = en ? 1 : 0;
        ui_chedit_ch.fm.rxTone = idx;
        ui_chedit_ch.rxDcs = dcs ? 1 : 0;
        ui_chedit_ch.rxDcsInv = inv ? 1 : 0;
    }
}

static void _ui_cheditStepField(uint8_t field, int step)
{
    switch(field)
    {
        case CHEDIT_F_MODE:
        {
            uint8_t modes[10];
            uint8_t n = ui_modesBuiltIn(modes, 10);
            if(n == 0)
                return;
            uint8_t cur = 0;
            for(uint8_t i = 0; i < n; i++)
                if(modes[i] == ui_chedit_ch.mode)
                    cur = i;
            uint8_t next = modes[(cur + n + step) % n];
            if(next != ui_chedit_ch.mode)
            {
                ui_chedit_ch.mode = next;
                ui_chedit_ch.rxDcs = 0;
                ui_chedit_ch.txDcs = 0;
                ui_chedit_ch.rxDcsInv = 0;
                ui_chedit_ch.txDcsInv = 0;
                /* The whole union: unset routing is the default */
                memset(&ui_chedit_ch.fm, 0,
                       sizeof(ui_chedit_ch) - offsetof(channel_t, fm));
                if(next == OPMODE_P25)
                    ui_chedit_ch.p25.siteIdx = 0xFF;
                if((next != OPMODE_FM) && (next != OPMODE_TETRA))
                    ui_chedit_ch.bandwidth = BW_12_5;
            }
            break;
        }
        case CHEDIT_F_WIDTH:
            ui_chedit_ch.bandwidth =
                (ui_chedit_ch.bandwidth == BW_25) ? BW_12_5 : BW_25;
            break;
        case CHEDIT_F_POWER:
            ui_chedit_ch.power = _ui_nextPower(ui_chedit_ch.power,
                                               (step > 0) ? 1 : -1, true);
            break;
        case CHEDIT_F_RX_ONLY:
            ui_chedit_ch.rx_only = ui_chedit_ch.rx_only ? 0 : 1;
            break;
        case CHEDIT_F_FM_RX_TONE:
            _ui_cheditStepTone(false, step);
            break;
        case CHEDIT_F_FM_TX_TONE:
            _ui_cheditStepTone(true, step);
            break;
        case CHEDIT_F_DMR_CC:
        {
            /* Any, then CC 0 to 15 */
            uint8_t cc = (uint8_t)((dmr_chRxCc(&ui_chedit_ch) + 17 + step) % 17);
            ui_chedit_ch.dmr.rxColorCode = (cc != 0) ? cc - 1 : 0;
            ui_chedit_ch.dmr.txColorCode = ui_chedit_ch.dmr.rxColorCode;
            if(cc != 0)
                ui_chedit_ch.dmr.txFlags |= DMR_CH_CC_SET;
            else
                ui_chedit_ch.dmr.txFlags &= (uint8_t)~DMR_CH_CC_SET;
            break;
        }
        case CHEDIT_F_DMR_SLOT:
        {
            /* Both, then TS1, TS2 */
            uint8_t ts = (uint8_t)((dmr_chSlot(&ui_chedit_ch) + 3 + step) % 3);
            ui_chedit_ch.dmr.dmr_timeslot = ts;
            if(ts != 0)
                ui_chedit_ch.dmr.txFlags |= DMR_CH_TS_SET;
            else
                ui_chedit_ch.dmr.txFlags &= (uint8_t)~DMR_CH_TS_SET;
            break;
        }
        case CHEDIT_F_DMR_TX_TG:
        {
            uint32_t tg = ui_chedit_ch.dmr.txTg;
            if((step < 0) && (tg == 0))
                tg = 16777215u;
            else if((step > 0) && (tg >= 16777215u))
                tg = 0;
            else
                tg = (uint32_t)((int32_t)tg + step);
            ui_chedit_ch.dmr.txTg = tg & 0xFFFFFFu;
            break;
        }
        case CHEDIT_F_DMR_CALL:
            ui_chedit_ch.dmr.txFlags ^= DMR_CH_PRIVATE;
            break;
        case CHEDIT_F_NXDN_RAN:
            ui_chedit_ch.nxdn.ran =
                (uint8_t)((ui_chedit_ch.nxdn.ran + 65 + step) % 65);
            break;
        /* Default (0), then 1 to 65535, around */
        case CHEDIT_F_NXDN_TX_TG:
            ui_chedit_ch.nxdn.txTg = (uint16_t)(ui_chedit_ch.nxdn.txTg + step);
            break;
        case CHEDIT_F_P25_TX_TG:
            ui_chedit_ch.p25.txTg = (uint16_t)(ui_chedit_ch.p25.txTg + step);
            break;
        case CHEDIT_F_P25_NAC:
        {
            static const uint16_t nacs[] = {
                0, 0x293 + 1, 0xF7E + 1, 0xF7F + 1, 0x001 + 1,
                0x100 + 1, 0x200 + 1, 0x300 + 1, 0x400 + 1, 0x500 + 1
            };
            const int n = (int)(sizeof(nacs) / sizeof(nacs[0]));
            int idx = 0;
            uint16_t cur = ui_chedit_ch.p25.rxNac;
            for(int i = 0; i < n; i++)
                if(nacs[i] == cur)
                    idx = i;
            idx = (idx + n + step) % n;
            ui_chedit_ch.p25.rxNac = nacs[idx];
            break;
        }
        case CHEDIT_F_YSF_DGID:
            ui_chedit_ch.ysf.rxDgId =
                (uint8_t)((ui_chedit_ch.ysf.rxDgId + 100 + step) % 100);
            break;
        case CHEDIT_F_YSF_TX_DGID:
            ui_chedit_ch.ysf.txDgId =
                (uint8_t)((ui_chedit_ch.ysf.txDgId + 101 + step) % 101);
            break;
        case CHEDIT_F_M17_CAN:
        {
            uint8_t can = (uint8_t)((ui_chedit_ch.m17.rxCan + 16 + step) % 16);
            ui_chedit_ch.m17.rxCan = can;
            ui_chedit_ch.m17.txCan = can;
            break;
        }
        default:
            break;
    }
}

/* The slots of the zone chosen */
static void _ui_cheditListKeys(kbd_msg_t msg)
{
    if(msg.long_press)
        return;
    long long now = getTick();
    uint16_t first = (uint16_t)(ui_state.chedit_slot / MEMCH_ZONE_SLOTS
                                * MEMCH_ZONE_SLOTS);
    uint16_t pos = (uint16_t)(ui_state.chedit_slot - first);
    if(input_isNumberPressed(msg))
    {
        uint8_t d = input_getPressedNumber(msg);
        if((now - ui_state.chedit_jump_tick > 1500)
           || (ui_state.chedit_jump_digits >= 3))
        {
            ui_state.chedit_jump = 0;
            ui_state.chedit_jump_digits = 0;
        }
        uint16_t next = (uint16_t)(ui_state.chedit_jump * 10u + d);
        if(next > MEMCH_ZONE_SLOTS)
        {
            next = d;
            ui_state.chedit_jump_digits = 0;
        }
        ui_state.chedit_jump = next;
        ui_state.chedit_jump_digits++;
        ui_state.chedit_jump_tick = now;
        if((next >= 1u) && (next <= MEMCH_ZONE_SLOTS))
            ui_state.chedit_slot = (uint16_t)(first + next - 1u);
        return;
    }
    ui_state.chedit_jump_digits = 0;
    if(msg.keys & (KEY_HASH | KEY_STAR))
    {
        // # the next empty slot of the zone, * the next used one
        bool used = (msg.keys & KEY_STAR) != 0;
        for(uint16_t k = 1; k <= MEMCH_ZONE_SLOTS; k++)
        {
            uint16_t s = (uint16_t)(first + (pos + k) % MEMCH_ZONE_SLOTS);
            if(memch_used(s) == used)
            {
                ui_state.chedit_slot = s;
                return;
            }
        }
        if(used)
            ui_toast("No saved slots", 1500, UI_TOAST_INFO);
        else
            ui_toast("No empty slot", 1500, UI_TOAST_WARN);
        return;
    }
    if(msg.keys & (KEY_UP | KNOB_LEFT))
    {
        pos = (pos == 0) ? (MEMCH_ZONE_SLOTS - 1) : (uint16_t)(pos - 1);
        ui_state.chedit_slot = (uint16_t)(first + pos);
    }
    else if(msg.keys & (KEY_DOWN | KNOB_RIGHT))
    {
        pos = (uint16_t)((pos + 1) % MEMCH_ZONE_SLOTS);
        ui_state.chedit_slot = (uint16_t)(first + pos);
    }
    else if(msg.keys & KEY_ENTER)
    {
        ui_state.chedit_action = 0;
        ui_state.chedit_delete_armed = false;
        ui_state.chedit_overwrite_armed = false;
        state.ui_screen = CHEDIT_ACTION;
    }
    else if(msg.keys & KEY_ESC)
    {
        ui_state.chedit_action = ZONE_ACT_OPEN;
        state.ui_screen = CHEDIT_ZONE_ACT;
    }
}

static void _ui_cheditActionKeys(kbd_msg_t msg, bool *sync_rtx)
{
    if(msg.long_press)
        return;
    uint16_t slot = ui_state.chedit_slot;
    bool used = memch_used(slot);
    uint8_t count = _ui_cheditActionCount();

    if(msg.keys & (KEY_UP | KNOB_LEFT))
    {
        ui_state.chedit_action =
            (ui_state.chedit_action == 0) ? (uint8_t)(count - 1)
                                          : (uint8_t)(ui_state.chedit_action - 1);
        ui_state.chedit_delete_armed = false;
        ui_state.chedit_overwrite_armed = false;
    }
    else if(msg.keys & (KEY_DOWN | KNOB_RIGHT))
    {
        ui_state.chedit_action =
            (uint8_t)((ui_state.chedit_action + 1) % count);
        ui_state.chedit_delete_armed = false;
        ui_state.chedit_overwrite_armed = false;
    }
    else if(msg.keys & KEY_ESC)
    {
        ui_state.chedit_delete_armed = false;
        ui_state.chedit_overwrite_armed = false;
        state.ui_screen = CHEDIT_LIST;
    }
    else if(msg.keys & KEY_ENTER)
    {
        uint8_t action = _ui_cheditActionAt(ui_state.chedit_action);
        switch(action)
        {
            case CHEDIT_ACT_EDIT:
            case CHEDIT_ACT_EDIT_VFO:
                /* Same form; only the load and the save differ */
                ui_state.chedit_vfo = (action == CHEDIT_ACT_EDIT_VFO);
                if(ui_state.chedit_vfo)
                {
                    ui_chedit_ch = state.channel;
                }
                else if(!memch_read(slot, &ui_chedit_ch))
                {
                    ui_chedit_ch = state.channel;
                    if(ui_chedit_ch.name[0] == '\0')
                        _ui_slotLabel(ui_chedit_ch.name,
                                      sizeof(ui_chedit_ch.name), slot);
                }
                ui_state.chedit_row = 0;
                ui_state.edit_mode = false;
                ui_state.chedit_naming = false;
                ui_state.chedit_hex_edit = false;
                state.ui_screen = CHEDIT_FORM;
                break;

            case CHEDIT_ACT_SAVE_VFO:
                if(used && !ui_state.chedit_overwrite_armed)
                {
                    char msgBuf[28], label[12];
                    ui_state.chedit_overwrite_armed = true;
                    _ui_slotLabel(label, sizeof(label), slot);
                    snprintf(msgBuf, sizeof(msgBuf), "Replace %s? OK",
                             label);
                    ui_toast(msgBuf, 2500, UI_TOAST_WARN);
                    break;
                }
                ui_state.chedit_overwrite_armed = false;
                {
                    int prevSlot = _ui_activeZoneSlot();
#ifdef CONFIG_CHEDITS
                    chedits_cancelSaved(slot);
#endif
                    if(memch_save(slot, &state.channel) == 0)
                    {
                        _ui_afterZoneSave(prevSlot, slot, sync_rtx);
                        _ui_cheditSetStatus("Saved", (int)slot, UI_TOAST_OK);
                    }
                    else
                        _ui_cheditSetStatus("Write failed", -1, UI_TOAST_ERR);
                }
                state.ui_screen = CHEDIT_LIST;
                break;

            case CHEDIT_ACT_GOTO:
                if(used)
                {
                    // In its zone, which becomes the current one
                    uint8_t zone = (uint8_t)(slot / MEMCH_ZONE_SLOTS);
                    if(zone != memch_zone())
                    {
                        if(memch_setZone(zone) < 0)
                        {
                            ui_toast("Write failed", 2000, UI_TOAST_ERR);
                            break;
                        }
                        _ui_channelCacheInvalidate();
#ifdef UI_MEMORY_BY_MODE
                        _ui_memoryIndicesInvalidate();
#endif
#ifdef CONFIG_CHEDITS
                        editedIndex = -1;
#endif
                    }
                    state.bank_enabled = false;
                    _ui_cheditKeepVfo();
                    int n = memch_indexOf(slot);
                    if((n >= 0)
                       && (_ui_fsm_loadChannel((int16_t)(_ui_zoneBase() + n),
                                               sync_rtx) != -1))
                    {
                        ui_state.last_main_state = MAIN_MEM;
                        state.ui_screen = MAIN_MEM;
                    }
                    else
                    {
                        channel_t tmp;
                        if(memch_read(slot, &tmp) && _ui_channel_valid(&tmp))
                        {
                            state.channel = tmp;
                            state.vfo_channel = state.channel;
#ifdef CONFIG_DMR_RX
                            if(state.channel.mode == OPMODE_DMR)
                                _ui_dmrApplySettings();
#endif
#ifdef CONFIG_NXDN_RX
                            if(state.channel.mode == OPMODE_NXDN)
                                _ui_nxdnApplySettings();
#endif
#ifdef CONFIG_P25
                            if(state.channel.mode == OPMODE_P25)
                                _ui_p25ApplySettings();
#endif
#ifdef CONFIG_YSF
                            if(state.channel.mode == OPMODE_YSF)
                                _ui_ysfApplySettings();
#endif
                            ui_state.last_main_state = MAIN_VFO;
                            state.ui_screen = MAIN_VFO;
                            *sync_rtx = true;
                        }
                        else
                        {
                            ui_toast("Channel invalid", 2000, UI_TOAST_ERR);
                        }
                    }
                }
                break;

            case CHEDIT_ACT_DELETE:
                if(!used)
                    break;
                if(!ui_state.chedit_delete_armed)
                {
                    ui_state.chedit_delete_armed = true;
                    break;
                }
                {
                    int prevSlot = _ui_activeZoneSlot();
                    bool inCurZone =
                        ((uint8_t)(slot / MEMCH_ZONE_SLOTS) == memch_zone());
#ifdef CONFIG_CHEDITS
                    chedits_cancelSaved(slot);
                    bool stored = (editedIndex >= 0);
                    editedIndex = -1;
#endif
                    if(memch_delete(slot) == 0)
                    {
                        _ui_channelCacheInvalidate();
#ifdef UI_MEMORY_BY_MODE
                        _ui_memoryIndicesInvalidate();
#endif
                        if(inCurZone && (ui_state.last_main_state == MAIN_MEM)
                           && (prevSlot >= 0))
                        {
                            state.bank_enabled = false;
                            if((uint16_t)prevSlot != slot)
                            {
                                int newN = memch_indexOf((uint16_t)prevSlot);
                                if(newN >= 0)
                                {
                                    int32_t newIdx = _ui_zoneBase() + newN;
                                    state.channel_index = (uint16_t)newIdx;
                                    state.channel_number =
                                        _ui_channelDisplayNumber(newIdx);
#ifdef UI_MEMORY_BY_MODE
                                    _ui_memoryNoteLoaded(newIdx,
                                                         state.channel.mode);
#endif
#ifdef CONFIG_CHEDITS
                                    editedIndex = stored ? newIdx : -1;
                                    editedChannel = state.channel;
#endif
                                    state.settings.memChannel =
                                        _ui_encodeMemChannel(newIdx);
#ifdef CONFIG_NVM_SAVE_ON_CHANGE
                                    state_requestQuickSave();
#endif
                                }
                            }
                            else
                            {
                                uint16_t zCount = memch_count();
                                int32_t base = _ui_zoneBase();
                                bool loaded = false;
                                if(zCount > 0)
                                {
                                    for(uint16_t k = 0; k < zCount; k++)
                                    {
                                        if(_ui_fsm_loadChannel(
                                               (int16_t)(base + k), sync_rtx)
                                           != -1)
                                        {
                                            loaded = true;
                                            break;
                                        }
                                    }
                                }
                                else
                                {
                                    for(int32_t i = 0; i < base; i++)
                                    {
                                        if(_ui_fsm_loadChannel((int16_t)i,
                                                               sync_rtx)
                                           != -1)
                                        {
                                            loaded = true;
                                            break;
                                        }
                                    }
                                }
                                if(loaded)
                                {
                                    state.settings.memChannel =
                                        _ui_encodeMemChannel(
                                            state.channel_index);
                                }
                                else
                                {
#ifdef UI_MEMORY_BY_MODE
                                    _ui_fsm_vfoOfMode();
#endif
                                    state.channel = state.vfo_channel;
                                    state.reverse = false;
                                    _ui_applyChannelFilters();
                                    *sync_rtx = true;
                                    ui_state.last_main_state = MAIN_VFO;
                                    state.settings.memChannel = 0;
                                }
#ifdef CONFIG_NVM_SAVE_ON_CHANGE
                                state_requestQuickSave();
#endif
                            }
                        }
                        _ui_cheditSetStatus("Cleared", (int)slot, UI_TOAST_OK);
                    }
                    else
                        _ui_cheditSetStatus("Write failed", -1, UI_TOAST_ERR);
                }
                ui_state.chedit_delete_armed = false;
                state.ui_screen = CHEDIT_LIST;
                break;
        }
    }
}

static void _ui_cheditFormKeys(kbd_msg_t msg, bool *sync_rtx)
{
    uint16_t slot = ui_state.chedit_slot;

    if(ui_state.chedit_naming)
    {
        if(msg.keys & KEY_ENTER)
        {
            _ui_textInputConfirm(ui_state.new_name);
            char *p = ui_state.new_name;
            if(p[0] == '_')
                p[0] = '\0';
            strncpy(ui_chedit_ch.name, p, sizeof(ui_chedit_ch.name) - 1);
            ui_chedit_ch.name[sizeof(ui_chedit_ch.name) - 1] = '\0';
            ui_state.chedit_naming = false;
        }
        else if(msg.keys & KEY_ESC)
        {
            ui_state.chedit_naming = false;
        }
        else if(msg.keys & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT))
        {
            _ui_textInputDel(ui_state.new_name);
        }
        else if(input_isCharPressed(msg))
        {
            _ui_textInputKeypad(ui_state.new_name, MEMCH_NAME_LEN, msg, false);
        }
        return;
    }

    if(ui_state.chedit_hex_edit)
    {
        if(msg.keys & KEY_ENTER)
        {
            _ui_textInputConfirm(ui_state.new_callsign);
            if(strcmp(ui_state.new_callsign, "_") == 0)
                ui_state.new_callsign[0] = '\0';
            if(ui_state.new_callsign[0] == '\0')
            {
                ui_chedit_ch.p25.rxNac = 0;
            }
            else
            {
                char *endp = NULL;
                unsigned long v = strtoul(ui_state.new_callsign, &endp, 16);
                if(endp != ui_state.new_callsign && *endp == '\0'
                   && v <= 0x0FFFu)
                    ui_chedit_ch.p25.rxNac = (uint16_t)(v + 1u);
            }
            ui_state.chedit_hex_edit = false;
        }
        else if(msg.keys & KEY_ESC)
        {
            ui_state.chedit_hex_edit = false;
        }
        else if(msg.keys & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT))
        {
            _ui_textInputDel(ui_state.new_callsign);
        }
        else if(input_isCharPressed(msg))
        {
            _ui_textInputKeypadEx(ui_state.new_callsign, 3, msg, 2u);
        }
        return;
    }

    if(msg.long_press)
        return;

    uint8_t count = _ui_cheditFormCount();
    if(ui_state.chedit_row >= count)
        ui_state.chedit_row = (uint8_t)(count - 1);
    uint8_t field = _ui_cheditFormField(ui_state.chedit_row);

    if(ui_state.edit_mode && (field == CHEDIT_F_RX_FREQ))
    {
        uint32_t oldRx = ui_chedit_ch.rx_frequency;
        bool wasSimplex = (ui_chedit_ch.tx_frequency == oldRx);
        uint32_t hz = oldRx;
        bool rxOnly = (ui_chedit_ch.rx_only != 0)
                   || (ui_chedit_ch.mode == OPMODE_TETRA)
                   || airband_isAm(ui_state.new_rx_frequency);
        _ui_freqTypeKeyEx(msg, &hz, rxOnly);
        ui_chedit_ch.rx_frequency = hz;
        if(wasSimplex && (hz != oldRx))
            ui_chedit_ch.tx_frequency = hz;
        return;
    }
    if(ui_state.edit_mode && (field == CHEDIT_F_TX_FREQ))
    {
        uint32_t hz = ui_chedit_ch.tx_frequency;
        _ui_freqTypeKey(msg, &hz);
        ui_chedit_ch.tx_frequency = hz;
        return;
    }
    if(ui_state.edit_mode)
    {
        if(input_isNumberPressed(msg)
           && (field == CHEDIT_F_DMR_TX_TG || field == CHEDIT_F_NXDN_TX_TG
               || field == CHEDIT_F_NXDN_RAN || field == CHEDIT_F_YSF_DGID
               || field == CHEDIT_F_YSF_TX_DGID
               || field == CHEDIT_F_P25_TX_TG))
        {
            uint32_t maxV = (field == CHEDIT_F_DMR_TX_TG) ? 16777215u
                          : (field == CHEDIT_F_NXDN_TX_TG
                             || field == CHEDIT_F_P25_TX_TG) ? 65535u
                          : (field == CHEDIT_F_NXDN_RAN) ? 63u
                                                         : 99u;
            uint32_t d = input_getPressedNumber(msg);
            uint32_t cur = ui_state.new_offset;
            uint64_t next = (uint64_t)cur * 10u + d;
            if((ui_state.input_position == 0) || (next > maxV))
                cur = d;
            else
                cur = (uint32_t)next;
            ui_state.new_offset = cur;
            ui_state.input_position++;
            if(field == CHEDIT_F_DMR_TX_TG)
                ui_chedit_ch.dmr.txTg = cur & 0xFFFFFFu;
            else if(field == CHEDIT_F_NXDN_TX_TG)
                ui_chedit_ch.nxdn.txTg = (uint16_t)cur;
            else if(field == CHEDIT_F_P25_TX_TG)
                ui_chedit_ch.p25.txTg = (uint16_t)cur;
            else if(field == CHEDIT_F_NXDN_RAN)
                ui_chedit_ch.nxdn.ran = (uint8_t)(cur + 1u);
            else if(field == CHEDIT_F_YSF_DGID)
                ui_chedit_ch.ysf.rxDgId = (uint8_t)cur;
            else
                ui_chedit_ch.ysf.txDgId = (uint8_t)(cur + 1u);
            return;
        }
        if(msg.keys & (KEY_UP | KEY_RIGHT | KNOB_RIGHT))
            _ui_cheditStepField(field, 1);
        else if(msg.keys & (KEY_DOWN | KEY_LEFT | KNOB_LEFT))
            _ui_cheditStepField(field, -1);
        else if(msg.keys & (KEY_ENTER | KEY_ESC))
            ui_state.edit_mode = false;
        return;
    }

    if(msg.keys & (KEY_UP | KNOB_LEFT))
    {
        ui_state.chedit_row =
            (ui_state.chedit_row == 0) ? (uint8_t)(count - 1)
                                       : (uint8_t)(ui_state.chedit_row - 1);
    }
    else if(msg.keys & (KEY_DOWN | KNOB_RIGHT))
    {
        ui_state.chedit_row = (uint8_t)((ui_state.chedit_row + 1) % count);
    }
    else if(msg.keys & KEY_ENTER)
    {
        if(field == CHEDIT_F_NAME)
        {
            _ui_textInputReset(ui_state.new_name, sizeof(ui_state.new_name));
            ui_state.chedit_naming = true;
        }
        else if(field == CHEDIT_F_P25_NAC)
        {
            _ui_textInputReset(ui_state.new_callsign,
                               sizeof(ui_state.new_callsign));
            ui_state.chedit_hex_edit = true;
        }
        else if(field == CHEDIT_F_RX_ONLY)
        {
            ui_chedit_ch.rx_only = ui_chedit_ch.rx_only ? 0 : 1;
        }
        else if(field == CHEDIT_F_DMR_CALL)
        {
            ui_chedit_ch.dmr.txFlags ^= DMR_CH_PRIVATE;
        }
        else if(field == CHEDIT_F_SAVE)
        {
            bool rxOnly = (ui_chedit_ch.rx_only != 0)
                       || (ui_chedit_ch.mode == OPMODE_TETRA);
            if(airband_isAm(ui_chedit_ch.rx_frequency))
            {
                // No transmit frequency of another band left there
                rxOnly = true;
                ui_chedit_ch.rx_only = 1;
                ui_chedit_ch.tx_frequency = ui_chedit_ch.rx_frequency;
            }
            if(ui_chedit_ch.mode == OPMODE_TETRA)
                ui_chedit_ch.rx_only = 1;
            if(!(rxOnly ? _ui_freq_check_rx_limits(ui_chedit_ch.rx_frequency)
                        : _ui_freq_check_limits(ui_chedit_ch.rx_frequency)))
            {
                for(uint8_t r = 0; r < count; r++)
                    if(_ui_cheditFormField(r) == CHEDIT_F_RX_FREQ)
                        ui_state.chedit_row = r;
                ui_toast("RX out of band", 2000, UI_TOAST_ERR);
                return;
            }
            if(!rxOnly && !_ui_freq_check_limits(ui_chedit_ch.tx_frequency))
            {
                for(uint8_t r = 0; r < count; r++)
                    if(_ui_cheditFormField(r) == CHEDIT_F_TX_FREQ)
                        ui_state.chedit_row = r;
                ui_toast("TX out of band", 2000, UI_TOAST_ERR);
                return;
            }
            if(ui_state.chedit_vfo)
            {
                /* Edit VFO: its own block, in use at once, no slot */
                state.channel = ui_chedit_ch;
                state.vfo_channel = state.channel;
#ifdef UI_MEMORY_BY_MODE
                if(state.channel.mode < ARRAY_SIZE(vfoOfMode))
                {
                    vfoOfMode[state.channel.mode] = state.channel;
                    vfoOfModeSet[state.channel.mode] = true;
                }
#endif
                _ui_vfoToSeed();
                _ui_applyChannelFilters();
                *sync_rtx = true;
                _ui_cheditSetStatus("VFO saved", -1, UI_TOAST_OK);
                state.ui_screen = CHEDIT_LIST;
                return;
            }
            int prevSlot = _ui_activeZoneSlot();
#ifdef CONFIG_CHEDITS
            chedits_cancelSaved(slot);
#endif
            if(memch_save(slot, &ui_chedit_ch) == 0)
            {
                _ui_afterZoneSave(prevSlot, slot, sync_rtx);
                _ui_cheditSetStatus("Saved", (int)slot, UI_TOAST_OK);
            }
            else
                _ui_cheditSetStatus("Write failed", -1, UI_TOAST_ERR);
            state.ui_screen = CHEDIT_LIST;
        }
        else
        {
            ui_state.edit_mode = true;
            ui_state.input_position = 0;
            ui_state.new_rx_frequency = 0;
            ui_state.new_offset = 0;
        }
    }
    else if(msg.keys & KEY_ESC)
    {
        state.ui_screen = CHEDIT_ACTION;
    }
}
#endif /* CONFIG_MEMCH */

#ifdef CONFIG_KEY_REPEAT
/**
 * The screens where up and down kept pressed repeat: menus, lists, and main
 * VFO/MEM (when not scanning).
 */
static bool _ui_repeatScreen()
{
    switch (state.ui_screen)
    {
        case MAIN_VFO:
        case MAIN_MEM:
#ifdef CONFIG_SCAN
            if(ui_state.scan_on)
                return false;
#endif
            return true;
        case MODE_PICK:
        case MENU_TOP:
        case MENU_BANK:
        case MENU_CHANNEL:
        case MENU_SETTINGS:
        case MENU_BACKUP_RESTORE:
        case MENU_INFO:
        case SETTINGS_TIMEDATE:
        case SETTINGS_DISPLAY:
        case SETTINGS_GPS:
        case SETTINGS_RADIO:
        case SETTINGS_REPEATER:
#ifdef CONFIG_SCAN
        case SETTINGS_SCAN:
#endif
        case SETTINGS_M17:
        case SETTINGS_FM:
        case SETTINGS_ACCESSIBILITY:
        case SETTINGS_TETRA:
        case TONE_PICK:
        case TETRA_RECENT:
#ifdef CONFIG_DMR_RX
        case SETTINGS_DMR:
#endif
#ifdef CONFIG_NXDN_RX
        case SETTINGS_NXDN:
#endif
#ifdef CONFIG_P25
        case P25_RECENT:
        case SETTINGS_P25:
#endif
#ifdef CONFIG_YSF
        case YSF_RECENT:
        case SETTINGS_YSF:
#endif
#ifdef CONFIG_DSTAR
        case DSTAR_RECENT:
        case SETTINGS_DSTAR:
#endif
#ifdef CONFIG_APRS
        case APRS_MENU:
        case APRS_LIST:
        case APRS_DETAIL:
        case APRS_MSGS:
#endif
#ifdef CONFIG_PAGER
        case PAGER_MENU:
        case PAGER_LOG:
#endif
        case DW_MENU:
#ifdef CONFIG_SCAN
        case RANGE_SCAN_MENU:
#endif
#ifdef CONFIG_MEMCH
        case CHEDIT_ZONES:
        case CHEDIT_ZONE_ACT:
        case CHEDIT_LIST:
        case CHEDIT_ACTION:
        case CHEDIT_FORM:
#endif
#ifdef CONFIG_SPECTRUM
        case SPECTRUM_MENU:
        case SPECTRUM:
#endif
            return true;
        default:
            return false;
    }
}
#endif

/* A number typed on a menu item that holds one (_ui_menuNumberKey) */
#define NUM_ENTRY_TIMEOUT_MS 2000
static uint32_t num_entry_value;
static long long num_entry_tick;
static uint8_t num_entry_screen;
static uint8_t num_entry_item;

/**
 * A screen timer from a number typed: the seconds shown (5 to 30), else
 * minutes (1 to 59), else seconds again (60 and up); the nearest timer
 * there is. 0 is off.
 */
static uint8_t _ui_timerFromTyped(uint32_t typed)
{
    if (typed == 0)
        return TIMER_OFF;
    long long ms = (typed < 60 && (typed % 5 != 0 || typed > 30))
                 ? typed * 60000LL : typed * 1000LL;
    uint8_t best = TIMER_5S;
    for (uint8_t t = TIMER_5S; t <= TIMER_1H; t++) {
        long long d = _ui_timerMs(t) - ms, bd = _ui_timerMs(best) - ms;
        if ((d < 0 ? -d : d) < (bd < 0 ? -bd : bd))
            best = t;
    }
    return best;
}

/** Transmit power from watts typed: the nearest there is */
static uint32_t _ui_powerFromTyped(uint32_t watts)
{
    uint32_t best = ui_powers[0];
    for(size_t i = 1; i < UI_POWERS; i++)
        if(labs((long)ui_powers[i] - (long)watts * 1000)
           < labs((long)best - (long)watts * 1000))
            best = ui_powers[i];
    return best;
}

#ifdef CONFIG_VOX
/** VOX hang time from seconds typed: the nearest choice */
static uint8_t _ui_voxDelayFromTyped(uint32_t seconds)
{
    uint8_t best = 0;
    for (uint8_t d = 1; d < VOX_DELAYS; d++) {
        long a = (long)vox_hangMs(d) - (long)seconds * 1000;
        long b = (long)vox_hangMs(best) - (long)seconds * 1000;
        if ((a < 0 ? -a : a) < (b < 0 ? -b : b))
            best = d;
    }
    return best;
}
#endif

#ifndef CONFIG_NOISE_SQUELCH
/**
 * The squelch level from a level typed in dBm, without its minus sign
 * (110 for -110 dBm): the nearest level; 0 is off.
 */
static uint8_t _ui_squelchFromTyped(uint32_t dbm)
{
    if (dbm == 0)
        return 0;
    uint8_t best = 1;
    for (uint8_t l = 2; l <= 15; l++) {
        int a = (int)sql_levelToDbm(l) + (int)dbm;
        int b = (int)sql_levelToDbm(best) + (int)dbm;
        if ((a < 0 ? -a : a) < (b < 0 ? -b : b))
            best = l;
    }
    return best;
}
#endif

/**
 * The range of the selected menu item, when it is a number that can be typed.
 * A number below the minimum is not applied yet (more digits may follow),
 * except 0 where that is allowed.
 *
 * @param zero: set if 0 is a value of its own (off).
 * @return true if it is one.
 */
static bool _ui_menuNumberRange(uint32_t *min, uint32_t *max, bool *zero)
{
    *min = 0;
    *zero = false;
    switch (state.ui_screen)
    {
        case SETTINGS_DISPLAY:
            switch (ui_state.menu_selected)
            {
#ifdef CONFIG_SCREEN_BRIGHTNESS
                case D_BRIGHTNESS:
                    *min = 5;
                    *max = 100;
                    return true;
#endif
                case D_TIMER:
                case D_DIM_TIMER:
                    *max = 3600;
                    *zero = true;
                    return true;
                case D_DIM_LEVEL:
                    *min = DIM_LEVEL_MIN;
                    *max = DIM_LEVEL_MAX;
                    return true;
                default:
                    return false;
            }
#ifdef CONFIG_M17
        case SETTINGS_M17:
            *max = 15;
            return (ui_state.menu_selected == M17_CAN);
#endif
        case SETTINGS_FM:
            switch (ui_state.menu_selected)
            {
                case FM_SQUELCH:
#ifdef CONFIG_NOISE_SQUELCH
                    *max = SETTINGS_SQL_MAX; /* Not of the RSSI alone */
#else
                    *min = (uint32_t)(-sql_levelToDbm(15));
                    *max = (uint32_t)(-sql_levelToDbm(1));
                    *zero = true;
#endif
                    return true;
#ifdef CONFIG_RX_NR
                case FM_NR_FM:
                case FM_NR_AM:
                    *max = audio_rxNrLevels();
                    return true;
#endif
                default:
                    return false;
            }
        case SETTINGS_RADIO:
            switch (_ui_radioItemAt(SETTINGS_RADIO, ui_state.menu_selected))
            {
                case R_POWER:
                    *min = ui_powers[0] / 1000;
                    *max = ui_powers[UI_POWERS - 1] / 1000;
                    return true;
#ifdef CONFIG_VOX
                case R_VOX:
                    *max = VOX_LEVELS;
                    return true;
                case R_VOX_DELAY:
                    *min = 1;
                    *max = 3;
                    return true;
#endif
                default:
                    return false;
            }
#ifdef CONFIG_DMR_TX
        case SETTINGS_DMR:
            switch (ui_state.menu_selected)
            {
                case DMR_TX_ID:
                    *min = 1;
                    *max = DMR_TX_ID_MAX;
                    return true;
                default:
                    return false;
            }
#endif
#ifdef CONFIG_NXDN_RX
        case SETTINGS_NXDN:
            switch (ui_state.menu_selected)
            {
#ifdef CONFIG_NXDN_TX
                case NXDN_TX_ID:
                    *min = 1;
                    *max = 65535;
                    return true;
#endif
                default:
                    return false;
            }
#endif
#ifdef CONFIG_P25
        case SETTINGS_P25:
            switch (ui_state.menu_selected)
            {
#ifdef CONFIG_P25_TX
                case P25_S_TX_ID:
                    *min = 1;
                    *max = 16777215;
                    return true;
#endif
                default:
                    return false;
            }
#endif
        default:
            return false;
    }
}

static void _ui_menuNumberSet(uint32_t value, bool *sync_rtx)
{
    switch (state.ui_screen)
    {
        case SETTINGS_DISPLAY:
            switch (ui_state.menu_selected)
            {
#ifdef CONFIG_SCREEN_BRIGHTNESS
                case D_BRIGHTNESS:
                    state.settings.brightness = value;
                    display_setBacklightLevel(state.settings.brightness);
                    break;
#endif
                case D_TIMER:
                    state.settings.display_timer = _ui_timerFromTyped(value);
                    break;
                case D_DIM_TIMER:
                    state.settings.dimTimer = _ui_timerFromTyped(value);
                    break;
                case D_DIM_LEVEL:
                    state.settings.dimLevel = (uint8_t)value;
                    break;
                default:
                    break;
            }
            break;
#ifdef CONFIG_M17
        case SETTINGS_M17:
            _ui_setM17Can((uint8_t)value);
            *sync_rtx = true;
            break;
#endif
        case SETTINGS_FM:
            switch (ui_state.menu_selected)
            {
                case FM_SQUELCH:
#ifdef CONFIG_NOISE_SQUELCH
                    state_setSqlLevel(&state, (uint8_t)value);
#else
                    state_setSqlLevel(&state, _ui_squelchFromTyped(value));
#endif
                    break;
#ifdef CONFIG_RX_NR
                case FM_NR_FM:
                case FM_NR_AM:
                    settings_setRxNr(&state.settings,
                                     ui_state.menu_selected == FM_NR_AM,
                                     (uint8_t)value);
                    break;
#endif
                default:
                    break;
            }
            *sync_rtx = true;
            break;
        case SETTINGS_RADIO:
            switch (_ui_radioItemAt(SETTINGS_RADIO, ui_state.menu_selected))
            {
                case R_POWER:
                    state.channel.power = _ui_powerFromTyped(value);
                    break;
#ifdef CONFIG_VOX
                case R_VOX:
                    state.settings.voxLevel = value;
                    break;
                case R_VOX_DELAY:
                    state.settings.voxDelay = _ui_voxDelayFromTyped(value);
                    break;
#endif
                default:
                    break;
            }
            *sync_rtx = true;
            break;
#ifdef CONFIG_DMR_TX
        case SETTINGS_DMR:
            switch (ui_state.menu_selected)
            {
                case DMR_TX_ID:
                    state.settings.dmrTxId = value;
                    break;
                default:
                    break;
            }
            *sync_rtx = true;
            break;
#endif
#ifdef CONFIG_NXDN_RX
        case SETTINGS_NXDN:
            switch (ui_state.menu_selected)
            {
#ifdef CONFIG_NXDN_TX
                case NXDN_TX_ID:
                    state.settings.nxdnTxId = (uint16_t)value;
                    break;
#endif
                default:
                    break;
            }
            *sync_rtx = true;
            break;
#endif
#ifdef CONFIG_P25
        case SETTINGS_P25:
            switch (ui_state.menu_selected)
            {
#ifdef CONFIG_P25_TX
                case P25_S_TX_ID:
                    state.settings.p25TxId = value;
                    break;
#endif
                default:
                    return;
            }
            *sync_rtx = true;
            break;
#endif
        default:
            break;
    }
}

/**
 * A number key on a menu item that holds a number sets it: 7 then 0 is 70.
 * Each digit is applied at once, once the number is in range; a pause,
 * another item, or a number too big starts again from the digit.
 *
 * @return true if the key was taken.
 */
static bool _ui_menuNumberKey(kbd_msg_t msg, bool *sync_rtx)
{
    if (msg.long_press || msg.repeat || !input_isNumberPressed(msg))
        return false;

    uint32_t min, max;
    bool zero;
    if (!_ui_menuNumberRange(&min, &max, &zero))
        return false;

    long long now = getTick();
    uint32_t digit = input_getPressedNumber(msg);
    uint64_t next = (uint64_t)num_entry_value * 10 + digit;
    uint32_t typed = (next > max) ? max + 1 : (uint32_t)next;
    if ((now - num_entry_tick >= NUM_ENTRY_TIMEOUT_MS)
        || (num_entry_screen != state.ui_screen)
        || (num_entry_item != ui_state.menu_selected) || (typed > max))
        typed = digit;

    num_entry_value = typed;
    num_entry_tick = now;
    num_entry_screen = state.ui_screen;
    num_entry_item = ui_state.menu_selected;

    /* Below the minimum: wait for the next digit (7 on the way to 70),
     * unless 0 is a value of its own */
    if ((typed >= min) || (zero && typed == 0))
        _ui_menuNumberSet(typed, sync_rtx);
    return true;
}

/* The low battery screen comes at 0 %, and goes at this charge (%): the step
 * by which state_task() lets it rise when not charging */
#define LOW_BAT_LEAVE 5

void ui_updateFSM(bool *sync_rtx)
{
    // Clear expired toast and trigger a redraw even when the UI is idle
    if((toastMsg[0] != '\0') && (getTick() >= toastUntil))
    {
        toastMsg[0] = '\0';
        toastUntil = 0;
        if(!standby)
            redraw_needed = true;
    }

    // Check for events
    if(evQueue_wrPos == evQueue_rdPos) return;

    // Pop an event from the queue
    uint8_t newTail = (evQueue_rdPos + 1) % MAX_NUM_EVENTS;
    event_t event   = evQueue[evQueue_rdPos];
    evQueue_rdPos   = newTail;

#ifdef CONFIG_CHEDITS
    // A change to the memory channel by the last event: kept
    _ui_noteChannelEdit();
#endif

    // There is some event to process, we need an UI redraw.
    // UI redraw request is cancelled if we're in standby mode.
    redraw_needed = true;
    if(standby) redraw_needed = false;

    // Check if battery has enough charge to operate.
    // Check is skipped if there is an ongoing transmission, since the voltage
    // drop caused by the RF PA power absorption causes spurious triggers of
    // the low battery alert.
    bool txOngoing = platform_getPttStatus();
    if((txOngoing || (rtx_getCurrentStatus().opStatus == TX))
       && ui_state.dw_active)
        _ui_dwRestore(sync_rtx);
#if !defined(PLATFORM_TTWRPLUS)
    // APRS transmits without PTT. While charging, the charge has no hysteresis
    // of its own: the screen stays below LOW_BAT_LEAVE
    if ((!state.emergency) && (!txOngoing)
        && (rtx_getCurrentStatus().opStatus != TX)
        && ((state.charge == 0)
            || ((state.ui_screen == LOW_BAT)
                && (state.charge < LOW_BAT_LEAVE))))
    {
        if(state.ui_screen != LOW_BAT)
        {
            // Where to go back to
            if(state.ui_screen == MAIN_MEM)
                ui_state.last_main_state = MAIN_MEM;
            else if((state.ui_screen == MAIN_VFO)
                    || (state.ui_screen == MAIN_VFO_INPUT))
                ui_state.last_main_state = MAIN_VFO;
            // No transmission on this screen
            *sync_rtx = true;
        }
        state.ui_screen = LOW_BAT;
        if(event.type == EVENT_KBD)
        {
            kbd_msg_t lmsg;
            lmsg.value = event.payload;
            if((lmsg.keys != 0) && !lmsg.long_press && !lmsg.repeat)
            {
                state.ui_screen = MAIN_VFO;
                state.emergency = true;
                state.txDisable = false;
                *sync_rtx = true;
            }
        }
#ifdef CONFIG_SPECTRUM
        if(spectrum_requested())
            _ui_spectrumLeave(sync_rtx);
#endif
#ifdef CONFIG_APRS
        if(aprs_requested())
        {
            aprs_stop();
            *sync_rtx = true;
        }
#endif
#ifdef CONFIG_PAGER
        if(pager_requested())
        {
            pager_stop();
            *sync_rtx = true;
        }
#endif
#ifdef CONFIG_SCAN
        if(ui_state.scan_on)
            _ui_scanStop();
        if(rscanActive)
            _ui_rscanLeaveRestore(sync_rtx);
#endif
#ifdef CONFIG_FAST_COPY
        if(fastCopy_requested())
        {
            fastCopy_stop();
            *sync_rtx = true;
        }
#endif
#ifdef CONFIG_BCAST_FM
        if(bcast_requested())
        {
            bcast_stop();
            *sync_rtx = true;
        }
#endif
        _ui_dwRestore(sync_rtx);
        return;
    }
#endif // PLATFORM_TTWRPLUS

    // Transmitting (PTT or VOX) stops a replay or a saved call playing: it
    // would go on over the transmission
    static bool wasTx = false;
    bool nowTx = txOngoing || (rtx_getCurrentStatus().opStatus == TX);
    if(nowTx && !wasTx)
    {
        #ifdef CONFIG_REPLAY
        replay_stop();
        #endif
        #ifdef CONFIG_TETRA_CALLREC
        uint32_t seq;
        uint16_t played, length;
        if(tetraCallRec_playing(&seq, &played, &length))
            tetraCallRec_stop();
        #endif
    }
    wasTx = nowTx;

    // Unlatch and exit from macro menu on PTT press
    if(macro_latched && txOngoing)
    {
        macro_latched = false;
        macro_menu = false;
    }

    // PTT on any other screen (menus, lists, settings), or the battery charged
    // again: back to the main screen, transmit allowed
    if((txOngoing && ui_pttToMain())
       || ((state.ui_screen == LOW_BAT) && (state.charge >= LOW_BAT_LEAVE)))
    {
        state.ui_screen = (ui_state.last_main_state == MAIN_MEM) ? MAIN_MEM
                                                                 : MAIN_VFO;
        ui_state.edit_mode = false;
        macro_menu = false;
        macro_latched = false;
        state.txDisable = false;
        *sync_rtx = true;
    }

    _ui_takeModeRequest(txOngoing, sync_rtx);
    _ui_takeAprsRequest(txOngoing, sync_rtx);
    _ui_takeSettingsChange(sync_rtx);

#ifdef CONFIG_SPECTRUM
    // Band scope has the radio only on its screen: whatever left it (PTT,
    // low battery, a mode request) stops the sweep and restores the channel
    if(spectrum_requested() && (state.ui_screen != SPECTRUM))
        _ui_spectrumLeave(sync_rtx);
#endif

#ifdef CONFIG_APRS
    // APRS has the radio only on its screens: whatever left them (PTT, low
    // battery, a side key function) gives the radio back to the channel
    if(aprs_requested() && (state.ui_screen != APRS_LIST)
       && (state.ui_screen != APRS_DETAIL)
       && (state.ui_screen != APRS_MSGS))
    {
        aprs_stop();
        *sync_rtx = true;
    }
#endif
#ifdef CONFIG_PAGER
    // The pager has the radio only on its log screen, as APRS on its own
    if(pager_requested() && (state.ui_screen != PAGER_LOG))
    {
        pager_stop();
        *sync_rtx = true;
    }
#endif
#ifdef CONFIG_SCAN
    // Range scan has the radio only on its screen: restore if left abruptly
    if(rscanActive && (state.ui_screen != RANGE_SCAN))
        _ui_rscanLeaveRestore(sync_rtx);
#endif
#ifdef CONFIG_FAST_COPY
    if(fastCopy_requested() && (state.ui_screen != FAST_COPY))
    {
        fastCopy_stop();
        *sync_rtx = true;
    }
#endif
#ifdef CONFIG_BCAST_FM
    if(bcast_requested() && (state.ui_screen != BCAST_FM))
    {
        bcast_stop();
        *sync_rtx = true;
    }
#endif

    long long now = getTick();
    if((keyBeepStopTick != 0) && (now >= keyBeepStopTick))
    {
        platform_beepStop();
        keyBeepStopTick = 0;
    }
    // Process pressed keys
    if(event.type == EVENT_KBD)
    {
        kbd_msg_t msg;
        msg.value = event.payload;
        if(ui_state.dw_active && (msg.keys != 0)
           && (!ui_state.dw_holding || (msg.keys & KEY_ESC)))
            _ui_dwRestore(sync_rtx);
        bool f1Handled = false;
        enum vpQueueFlags queueFlags = vp_getVoiceLevelQueueFlags();

        // UI-04: drop stale repeat/long_press events after a screen change
        if((msg.keys != 0) && !msg.long_press && !msg.repeat)
            keyDownScreen = state.ui_screen;
        else if((msg.long_press || msg.repeat)
                && (state.ui_screen != keyDownScreen))
            return;

#ifdef CONFIG_KEY_REPEAT
        // Up or down kept pressed repeats on allowed screens only
        if(msg.repeat && !_ui_repeatScreen())
            return;
#endif
#if defined(CONFIG_TORCH) || defined(CONFIG_REPLAY)
        // P1: programmable key (default Torch), works without waking display
        if((state.ui_screen != SELF_TEST) && _ui_torchKey(msg, sync_rtx))
            return;
#endif
        // If we get out of standby, we ignore the kdb event
        // unless is the MONI key for the MACRO functions
        if (_ui_exitStandby(now) && !(msg.keys & KEY_MONI))
            return;
        if(state.settings.keyBeep && (msg.keys != 0)
           && !msg.repeat && !msg.long_press)
        {
            platform_beepStart(1200);
            keyBeepStopTick = now + 20;
        }
#ifdef CONFIG_SELFTEST
        // The self test takes every key, the side key too
        if(state.ui_screen == SELF_TEST)
        {
            _ui_selfTestKey(msg);
            // Left: the menu's TX lock, not the self test's (ui_pttToMain())
            if(state.ui_screen != SELF_TEST)
                *sync_rtx = true;
            return;
        }
#endif
        // If MONI is pressed, activate MACRO functions
        bool moniPressed = (msg.keys & KEY_MONI) != 0;
        if(moniPressed || macro_latched)
        {
            if(ui_state.input_locked)
            {
                macro_menu = false;
                macro_latched = false;
                if(moniPressed && (msg.keys & KEY_9))
                {
                    ui_state.input_locked = false;
                    ui_toast("Unlocked", 1500, UI_TOAST_INFO);
                }
                else if(!msg.repeat && ((msg.keys & ~KEY_MONI) != 0))
                {
                    ui_toast("Locked - hold 9", 1500, UI_TOAST_WARN);
                }
                return;
            }

            macro_menu = true;

            if(state.settings.macroMenuLatch == 1)
            {
                // long press moni on its own latches function.
                if (moniPressed && msg.long_press && !macro_latched)
                {
                    macro_latched = true;
                    vp_beep(BEEP_FUNCTION_LATCH_ON, LONG_BEEP);
                }
                else if (moniPressed && macro_latched)
                {
                    macro_latched = false;
                    vp_beep(BEEP_FUNCTION_LATCH_OFF, LONG_BEEP);
                }
            }

            _ui_fsm_menuMacro(msg, sync_rtx);
            return;
        }
        else
        {
            macro_menu = false;
        }
#if defined(PLATFORM_TTWRPLUS)
        // T-TWR Plus has no KEY_MONI, using KEY_VOLDOWN long press instead
        if ((msg.keys & KEY_VOLDOWN) && msg.long_press)
        {
            macro_menu = true;
            macro_latched = true;
        }
#endif // PLATFORM_TTWRPLUS

        if(state.tone_enabled && !(msg.keys & KEY_HASH))
        {
            state.tone_enabled = false;
            *sync_rtx = true;
        }

#ifdef CONFIG_DTMF
        // Keypad keys while transmitting: DTMF
        if(_ui_dtmfKey(msg))
            return;
#endif
#if defined(CONFIG_TORCH) || defined(CONFIG_REPLAY)
        // P2: programmable key (default instant replay) & red-stops-replay
        if(_ui_replayKey(msg, sync_rtx))
            return;
#endif

        int priorUIScreen = state.ui_screen;
        if(state.ui_screen < UI_SCREEN_COUNT)
            menuSelOfScreen[state.ui_screen] = ui_state.menu_selected;
        // A number typed on a menu item holding one sets it
        if(!_ui_menuNumberKey(msg, sync_rtx))
        switch(state.ui_screen)
        {
            // VFO screen
            case MAIN_VFO:
            {
                // Enable Tx in MAIN_VFO mode
                if (state.txDisable)
                {
                    state.txDisable = false;
                    *sync_rtx = true;
                }

                // Long 9 unlocks the keypad, as side key + 9 does
                if (ui_state.input_locked && msg.long_press
                    && (msg.keys == KEY_9))
                {
                    ui_state.input_locked = false;
                    ui_toast("Unlocked", 1500, UI_TOAST_INFO);
                    break;
                }
                if (ui_state.input_locked)
                {
                    if ((msg.keys != 0) && !msg.repeat && !msg.long_press)
                        ui_toast("Locked - hold 9", 1500, UI_TOAST_WARN);
                    break;
                }

                if(ui_state.edit_mode)
                {
                    #ifdef CONFIG_M17
                    if(state.channel.mode == OPMODE_M17)
                    {
                        if(msg.keys & KEY_ENTER)
                        {
                            _ui_textInputConfirm(ui_state.new_callsign);
                            // Save selected dst ID and disable input mode
                            strncpy(state.settings.m17_dest, ui_state.new_callsign, 10);
                            ui_state.edit_mode = false;
                            *sync_rtx = true;
                            vp_announceM17Info(NULL,  ui_state.edit_mode,
                                               queueFlags);
                        }
                        else if(msg.keys & KEY_HASH)
                        {
                            // Save selected dst ID and disable input mode
                            strncpy(state.settings.m17_dest, "", 1);
                            ui_state.edit_mode = false;
                            *sync_rtx = true;
                            vp_announceM17Info(NULL,  ui_state.edit_mode,
                                               queueFlags);
                        }
                        else if(msg.keys & KEY_ESC)
                            // Discard selected dst ID and disable input mode
                            ui_state.edit_mode = false;
                        else if(msg.keys & KEY_UP || msg.keys & KEY_DOWN ||
                                msg.keys & KEY_LEFT || msg.keys & KEY_RIGHT)
                            _ui_textInputDel(ui_state.new_callsign);
                        else if(input_isCharPressed(msg))
                            _ui_textInputKeypad(ui_state.new_callsign, 9, msg, true);
                        break;
                    }
                    #endif
                }
                else
                {
                    #ifdef CONFIG_SCAN
                    if(_ui_scanKey(msg, sync_rtx))
                    {
                        // Scanning: up, down, or stop
                    }
                    else
                    #endif
                    #ifdef CONFIG_TETRA
                    if(_ui_tetraKeys(msg))
                    {
                        // TETRA filter, hold, line 1 or recent calls
                    }
                    else
                    #endif
                    #ifdef CONFIG_DMR_RX
                    if(_ui_dmrKeys(msg))
                    {
                        // DMR filters or recent calls
                    }
                    else
                    #endif
                    #ifdef CONFIG_P25
                    if(_ui_p25Keys(msg))
                    {
                        // P25 skip, TG hold, NAC lock, or recent calls
                    }
                    else
                    #endif
                    #ifdef CONFIG_YSF
                    if(_ui_ysfKeys(msg))
                    {
                        // YSF skip, DG-ID lock, or recent calls
                    }
                    else
                    #endif
                    #ifdef CONFIG_DSTAR
                    if(_ui_dstarKeys(msg))
                    {
                        // D-STAR skip or recent calls
                    }
                    else
                    #endif
                    #ifdef CONFIG_UI_FM_SCREEN
                    if(_ui_vfoNumberKeys(msg, sync_rtx))
                    {
                        // A frequency typed on release, or a long shortcut
                    }
                    else
                    #endif
                    #ifdef CONFIG_FAST_COPY
                    if(_ui_fastCopyKey(msg))
                    {
                        // Long *: read a nearby radio
                    }
                    else
                    #endif
                    if(msg.keys & KEY_ENTER)
                    {
                        // Save current main state
                        ui_state.last_main_state = state.ui_screen;
                        // Open Menu
                        state.ui_screen = MENU_TOP;
                        // The selected item will be announced when the item is first selected.
                    }
                    else if(msg.keys & KEY_ESC)
                    {
#ifdef CONFIG_M17
                        if((state.channel.mode == OPMODE_M17)
                           && !msg.long_press)
                        {
                            rtxStatus_t st = rtx_getCurrentStatus();
                            if((st.opStatus == RX) && st.lsfOk)
                            {
                                m17_skipCall();
                                ui_toast("Skipped", 1000, UI_TOAST_INFO);
                                break;
                            }
                        }
#endif
                        // Save VFO channel
                        state.vfo_channel = state.channel;
                        #ifdef UI_MEMORY_BY_MODE
                        if(state.channel.mode <= OPMODE_DSTAR)
                        {
                            vfoOfMode[state.channel.mode] = state.channel;
                            vfoOfModeSet[state.channel.mode] = true;
                        }
                        int result = _ui_fsm_enterMemory(sync_rtx);
                        #else
                        int result = _ui_fsm_loadChannel(state.channel_index, sync_rtx);
                        #endif
                        // Read successful and channel is valid
                        if(result != -1)
                        {
                            // Switch to MEM screen
                            state.ui_screen = MAIN_MEM;
                            // anounce the active channel name.
                            vp_announceChannelName(&state.channel,
                                                   state.channel_number,
                                                   queueFlags);
                        }
                    }
                    else if(msg.keys & KEY_HASH)
                    {
                        #ifdef CONFIG_M17
                        // Only enter edit mode when using M17
                        if(state.channel.mode == OPMODE_M17)
                        {
                            // Enable dst ID input
                            ui_state.edit_mode = true;
                            // Reset text input variables
                            _ui_textInputReset(ui_state.new_callsign,
                                    sizeof(ui_state.new_callsign));
                            vp_announceM17Info(NULL,  ui_state.edit_mode,
                                               queueFlags);
                        }
                        else
                        #endif
                        {
                            if(!state.tone_enabled)
                            {
                                state.tone_enabled = true;
                                *sync_rtx = true;
                            }
                        }
                    }
                    else if(msg.keys & KEY_UP || msg.keys & KNOB_RIGHT)
                    {
                        // Increment TX and RX frequency of step
                        freq_t rx = airband_step(state.channel.rx_frequency,
                                                 freq_steps[state.step_index],
                                                 true);
                        freq_t tx = _ui_vfoTx(rx);
                        if(_ui_vfoPairValid(rx, tx))
                        {
                            state.channel.rx_frequency = rx;
                            state.channel.tx_frequency = tx;
                            state.reverse = false;
                            _ui_updateVfoRxOnly(&state.channel);
#ifdef CONFIG_P25
                            _ui_p25VfoFreqChanged(&state.channel);
#endif
                            *sync_rtx = true;
                            if(!msg.repeat)
                                vp_announceFrequencies(state.channel.rx_frequency,
                                                       state.channel.tx_frequency,
                                                       queueFlags);
                        }
                    }
                    else if(msg.keys & KEY_DOWN || msg.keys & KNOB_LEFT)
                    {
                        // Decrement TX and RX frequency of step
                        freq_t rx = airband_step(state.channel.rx_frequency,
                                                 freq_steps[state.step_index],
                                                 false);
                        freq_t tx = _ui_vfoTx(rx);
                        if(_ui_vfoPairValid(rx, tx))
                        {
                            state.channel.rx_frequency = rx;
                            state.channel.tx_frequency = tx;
                            state.reverse = false;
                            _ui_updateVfoRxOnly(&state.channel);
#ifdef CONFIG_P25
                            _ui_p25VfoFreqChanged(&state.channel);
#endif
                            *sync_rtx = true;
                            if(!msg.repeat)
                                vp_announceFrequencies(state.channel.rx_frequency,
                                                       state.channel.tx_frequency,
                                                       queueFlags);
                        }
                    }
#ifndef CONFIG_TORCH
                    else if(msg.keys & KEY_F1)
                    {
                        if (state.settings.vpLevel > vpBeep)
                        {// quick press repeat vp, long press summary.
                            if (msg.long_press)
                                vp_announceChannelSummary(&state.channel, 0,
                                                          state.bank, vpAllInfo);
                            else
                                vp_replayLastPrompt();
                            f1Handled = true;
                        }
                    }
#endif
                    else if(input_isNumberPressed(msg))
                    {
                        // Open Frequency input screen
                        state.ui_screen = MAIN_VFO_INPUT;
                        // Reset input position and selection
                        ui_state.input_position = 1;
                        ui_state.input_set = SET_RX;
                        // do not play  because we will also announce the number just entered.
                        vp_announceInputReceiveOrTransmit(false, vpqInit);
                        vp_queueInteger(input_getPressedNumber(msg));
                        vp_play();

                        ui_state.new_rx_frequency = 0;
                        ui_state.new_tx_frequency = 0;
                        // Save pressed number to calculare frequency and show in GUI
                        ui_state.input_number = input_getPressedNumber(msg);
                        // Calculate portion of the new frequency
                        ui_state.new_rx_frequency = _ui_freq_add_digit(ui_state.new_rx_frequency,
                                                                       ui_state.input_position,
                                                                       ui_state.input_number);
                    }
                }
            }
                break;
            // VFO frequency input screen
            case MAIN_VFO_INPUT:
                // Only the 5 typed, and held: open mode picker
                if(_ui_isModeKey(msg) && (ui_state.input_set == SET_RX)
                   && (ui_state.input_position == 1)
                   && (ui_state.input_number == 5))
                {
                    state.ui_screen = MAIN_VFO;
                    _ui_modePickOpen();
                }
                #ifdef CONFIG_SCAN
                // Only the 0 typed, and held: scan in FM (no frequency
                // starts with 0)
                else if(msg.long_press && (msg.keys == KEY_0)
                        && (ui_state.input_set == SET_RX)
                        && (ui_state.input_position == 1)
                        && (ui_state.input_number == 0)
                        && (state.channel.mode == OPMODE_FM))
                {
                    state.ui_screen = MAIN_VFO;
                    _ui_scanStart(sync_rtx);
                }
                #endif
                else if(msg.keys & KEY_ENTER)
                {
                    #ifdef CONFIG_UI_FM_SCREEN
                    _ui_fsm_applyVfoFreq(sync_rtx);
                    #else
                    _ui_fsm_confirmVFOInput(sync_rtx);
                    #endif
                }
                else if(msg.keys & KEY_ESC)
                {
                    // Cancel frequency input, return to VFO mode
                    state.ui_screen = MAIN_VFO;
                }
                #ifdef CONFIG_UI_FM_SCREEN
                else if(msg.keys & KEY_DOWN)
                {
                    // Backspace one digit
                    if(ui_state.input_position > 1)
                    {
                        freq_t coef = 100;
                        for(uint8_t i = 0; i < FREQ_DIGITS - ui_state.input_position; i++)
                            coef *= 10;
                        ui_state.new_rx_frequency -=
                            ((ui_state.new_rx_frequency / coef) % 10) * coef;
                        ui_state.input_position--;
                    }
                    else
                    {
                        state.ui_screen = MAIN_VFO;
                    }
                }
                else if(msg.keys & KEY_UP)
                {
                    // No transmit frequency to switch to
                }
                #endif
                else if(msg.keys & KEY_UP || msg.keys & KEY_DOWN)
                {
                    if(ui_state.input_set == SET_RX)
                    {
                        ui_state.input_set = SET_TX;
                        vp_announceInputReceiveOrTransmit(true, queueFlags);
                    }
                    else if(ui_state.input_set == SET_TX)
                    {
                        ui_state.input_set = SET_RX;
                        vp_announceInputReceiveOrTransmit(false, queueFlags);
                    }
                    // Reset input position
                    ui_state.input_position = 0;
                }
                else if(input_isNumberPressed(msg))
                {
                    _ui_fsm_insertVFONumber(msg, sync_rtx);
                }
                break;
            // MEM screen
            case MAIN_MEM:
                // Enable Tx in MAIN_MEM mode
                if (state.txDisable)
                {
                    state.txDisable = false;
                    *sync_rtx = true;
                }
                // Long 9 unlocks the keypad, as side key + 9 does
                if (ui_state.input_locked && msg.long_press
                    && (msg.keys == KEY_9))
                {
                    ui_state.input_locked = false;
                    ui_toast("Unlocked", 1500, UI_TOAST_INFO);
                    break;
                }
                if (ui_state.input_locked)
                {
                    if ((msg.keys != 0) && !msg.repeat && !msg.long_press)
                        ui_toast("Locked - hold 9", 1500, UI_TOAST_WARN);
                    break;
                }
                // M17 Destination callsign input
                if(ui_state.edit_mode)
                {
                    {
                        if(msg.keys & KEY_ENTER)
                        {
                            _ui_textInputConfirm(ui_state.new_callsign);
                            // Save selected dst ID and disable input mode
                            strncpy(state.settings.m17_dest, ui_state.new_callsign, 10);
                            ui_state.edit_mode = false;
                            *sync_rtx = true;
                        }
                        else if(msg.keys & KEY_HASH)
                        {
                            // Save selected dst ID and disable input mode
                            strncpy(state.settings.m17_dest, "", 1);
                            ui_state.edit_mode = false;
                            *sync_rtx = true;
                        }
                        else if(msg.keys & KEY_ESC)
                            // Discard selected dst ID and disable input mode
                            ui_state.edit_mode = false;
#ifndef CONFIG_TORCH
                        else if(msg.keys & KEY_F1)
                        {
                            if (state.settings.vpLevel > vpBeep)
                            {
                                // Quick press repeat vp, long press summary.
                                if (msg.long_press)
                                {
                                    vp_announceChannelSummary(
                                            &state.channel,
                                            state.channel_index,
                                            state.bank,
                                            vpAllInfo);
                                }
                                else
                                {
                                    vp_replayLastPrompt();
                                }

                                f1Handled = true;
                            }
                        }
#endif
                        else if(msg.keys & KEY_UP || msg.keys & KEY_DOWN ||
                                msg.keys & KEY_LEFT || msg.keys & KEY_RIGHT)
                            _ui_textInputDel(ui_state.new_callsign);
                        else if(input_isCharPressed(msg))
                            _ui_textInputKeypad(ui_state.new_callsign, 9, msg, true);
                        break;
                    }
                }
                else
                {
                    #ifdef CONFIG_SCAN
                    if(_ui_scanKey(msg, sync_rtx))
                    {
                        // Scanning: up, down, or stop
                    }
                    else
                    #endif
                    if(_ui_memNumberKeys(msg, sync_rtx))
                    {
                        // Channel number, or a long press function
                    }
                    else
                    #ifdef CONFIG_TETRA
                    if(_ui_tetraKeys(msg))
                    {
                        // TETRA filter, hold, line 1 or recent calls
                    }
                    else
                    #endif
                    #ifdef CONFIG_DMR_RX
                    if(_ui_dmrKeys(msg))
                    {
                        // DMR filters or recent calls
                    }
                    else
                    #endif
                    #ifdef CONFIG_P25
                    if(_ui_p25Keys(msg))
                    {
                        // P25 skip, TG hold, NAC lock, or recent calls
                    }
                    else
                    #endif
                    #ifdef CONFIG_YSF
                    if(_ui_ysfKeys(msg))
                    {
                        // YSF skip, DG-ID lock, or recent calls
                    }
                    else
                    #endif
                    #ifdef CONFIG_DSTAR
                    if(_ui_dstarKeys(msg))
                    {
                        // D-STAR skip or recent calls
                    }
                    else
                    #endif
                    #ifdef CONFIG_FAST_COPY
                    if(_ui_fastCopyKey(msg))
                    {
                        // Long *: read a nearby radio
                    }
                    else
                    #endif
                    if(msg.keys & KEY_ENTER)
                    {
                        // Save current main state
                        ui_state.last_main_state = state.ui_screen;
                        // Open Menu
                        state.ui_screen = MENU_TOP;
                    }
                    else if(msg.keys & KEY_ESC)
                    {
#ifdef CONFIG_M17
                        if((state.channel.mode == OPMODE_M17)
                           && !msg.long_press)
                        {
                            rtxStatus_t st = rtx_getCurrentStatus();
                            if((st.opStatus == RX) && st.lsfOk)
                            {
                                m17_skipCall();
                                ui_toast("Skipped", 1000, UI_TOAST_INFO);
                                break;
                            }
                        }
#endif
                        #ifdef UI_MEMORY_BY_MODE
                        // Remembered for coming back to memory mode
                        _ui_memoryNoteLoaded(state.channel_index,
                                             state.channel.mode);
                        _ui_fsm_vfoOfMode();
                        #endif
                        // Restore VFO channel
                        state.channel = state.vfo_channel;
                        state.reverse = false;
                        _ui_applyChannelFilters();
                        // Update RTX configuration
                        *sync_rtx = true;
                        // Switch to VFO screen
                        state.ui_screen = MAIN_VFO;
                    }
                    else if(msg.keys & KEY_HASH)
                    {
                        // Only enter edit mode when using M17
                        if(state.channel.mode == OPMODE_M17)
                        {
                            // Enable dst ID input
                            ui_state.edit_mode = true;
                            // Reset text input variables
                            _ui_textInputReset(ui_state.new_callsign,
                                    sizeof(ui_state.new_callsign));
                        }
                        else
                        {
                            if(!state.tone_enabled)
                            {
                                state.tone_enabled = true;
                                *sync_rtx = true;
                            }
                        }
                    }
#ifndef CONFIG_TORCH
                    else if(msg.keys & KEY_F1)
                    {
                        if (state.settings.vpLevel > vpBeep)
                        {// quick press repeat vp, long press summary.
                            if (msg.long_press)
                            {
                                vp_announceChannelSummary(&state.channel,
                                                          state.channel_number,
                                                          state.bank, vpAllInfo);
                            }
                            else
                            {
                                vp_replayLastPrompt();
                            }

                            f1Handled = true;
                        }
                    }
#endif
                    else if(msg.keys & KEY_UP || msg.keys & KNOB_RIGHT)
                    {
                        #ifdef UI_MEMORY_BY_MODE
                        _ui_fsm_stepMemory(1, sync_rtx);
                        #else
                        _ui_fsm_loadChannel(state.channel_index + 1, sync_rtx);
                        #endif
                        if(!msg.repeat)
                            vp_announceChannelName(&state.channel,
                                                   state.channel_number,
                                                   queueFlags);
                    }
                    else if(msg.keys & KEY_DOWN || msg.keys & KNOB_LEFT)
                    {
                        #ifdef UI_MEMORY_BY_MODE
                        _ui_fsm_stepMemory(-1, sync_rtx);
                        #else
                        _ui_fsm_loadChannel(state.channel_index - 1, sync_rtx);
                        #endif
                        if(!msg.repeat)
                            vp_announceChannelName(&state.channel,
                                                   state.channel_number,
                                                   queueFlags);
                    }
                }
                break;
            case MODE_PICK:
                _ui_modePickKey(msg, sync_rtx);
                break;
            // Top menu screen
            #ifdef CONFIG_P25
            // P25 recent calls: Up/Down scroll, Enter detail, # hold, * L/O
            case P25_RECENT:
                if(msg.long_press)
                    break;
                if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                {
                    if(!ui_state.p25_recent_detail && ui_state.menu_selected > 0)
                        ui_state.menu_selected--;
                }
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                {
                    if(!ui_state.p25_recent_detail
                       && ui_state.menu_selected + 1 < p25Status_recentCount())
                        ui_state.menu_selected++;
                }
                else if(msg.keys & KEY_ENTER)
                {
                    if(p25Status_recentCount() > 0)
                        ui_state.p25_recent_detail = !ui_state.p25_recent_detail;
                }
                else if(msg.keys & KEY_HASH)
                {
                    struct p25Status ps;
                    p25_getStatus(&ps);
                    if(ui_state.menu_selected < ps.nRecent
                       && ps.recent[ui_state.menu_selected].call.tgid != 0)
                    {
                        uint16_t tg = ps.recent[ui_state.menu_selected].call.tgid;
                        if(p25Status_heldTg() == tg)
                        {
                            p25Status_holdTg(0);
                            ui_toast("TG hold off", 1500, UI_TOAST_INFO);
                        }
                        else
                        {
                            char t[24];
                            p25Status_holdTg(tg);
                            snprintf(t, sizeof(t), "Hold TG %u", (unsigned)tg);
                            ui_toast(t, 1500, UI_TOAST_OK);
                        }
                    }
                }
                else if(msg.keys & KEY_STAR)
                {
                    struct p25Status ps;
                    p25_getStatus(&ps);
                    if(ui_state.menu_selected < ps.nRecent
                       && ps.recent[ui_state.menu_selected].call.tgid != 0)
                    {
                        uint16_t tg = ps.recent[ui_state.menu_selected].call.tgid;
                        char t[24];
                        bool lo = p25Status_lockoutToggle(tg);
                        snprintf(t, sizeof(t), lo ? "L/O TG %u" : "Un-L/O TG %u",
                                 (unsigned)tg);
                        ui_toast(t, 1500, lo ? UI_TOAST_WARN : UI_TOAST_OK);
                    }
                }
                else if(msg.keys & (KEY_ESC | KEY_0))
                {
                    if((msg.keys & KEY_ESC) && ui_state.p25_recent_detail)
                        ui_state.p25_recent_detail = false;
                    else
                    {
                        ui_state.p25_recent_detail = false;
                        state.ui_screen = ui_state.last_main_state;
                    }
                }
                break;
            #endif
            #ifdef CONFIG_YSF
            // YSF recent calls: Up/Down scroll, Enter sets RX+TX DG-ID
            case YSF_RECENT:
                if(msg.long_press)
                    break;
                if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                {
                    if(ui_state.menu_selected > 0)
                        ui_state.menu_selected--;
                }
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                {
                    if(ui_state.menu_selected + 1 < ysf_statusRecentCount())
                        ui_state.menu_selected++;
                }
                else if(msg.keys & KEY_ENTER)
                {
#ifdef CONFIG_YSF_SECTION
                    static struct ysfStatus ys __attribute__((section(CONFIG_YSF_SECTION)));
#else
                    static struct ysfStatus ys;
#endif
                    ysf_getStatus(&ys);
                    if(ui_state.menu_selected < ys.nRecent)
                    {
                        uint8_t dg = ys.recent[ui_state.menu_selected].call.dgId;
                        char t[24];
                        if(dg > 99)
                            dg = 0;
                        _ui_ysfSetDgIds(dg, dg);
                        *sync_rtx = true;
                        snprintf(t, sizeof(t), "DG-ID %02u/%02u",
                                 (unsigned)dg, (unsigned)dg);
                        ui_toast(t, 1500, UI_TOAST_OK);
                        state.ui_screen = ui_state.last_main_state;
                    }
                }
                else if(msg.keys & (KEY_ESC | KEY_0))
                {
                    state.ui_screen = ui_state.last_main_state;
                }
                break;
            #endif
            #ifdef CONFIG_DSTAR
            // D-STAR recent calls: Up/Down scroll, Enter sets one-shot UR reply
            case DSTAR_RECENT:
                if(msg.long_press)
                    break;
                if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                {
                    if(ui_state.menu_selected > 0)
                        ui_state.menu_selected--;
                }
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                {
                    if(ui_state.menu_selected + 1 < dstarStatus_recentCount())
                        ui_state.menu_selected++;
                }
                else if(msg.keys & KEY_ENTER)
                {
#ifdef CONFIG_DSTAR_TX
                    struct dstarStatusCall rc;
                    if(dstarStatus_recent(ui_state.menu_selected, &rc)
                       && rc.call.my[0] != '\0')
                    {
                        char t[24];
                        dstarStatus_setOneShotUr(rc.call.my);
                        snprintf(t, sizeof(t), "Reply: %.8s", rc.call.my);
                        ui_toast(t, 2000, UI_TOAST_OK);
                        state.ui_screen = ui_state.last_main_state;
                    }
#endif
                }
                else if(msg.keys & (KEY_ESC | KEY_0))
                {
                    state.ui_screen = ui_state.last_main_state;
                }
                break;
#ifdef CONFIG_DSTAR_TX
            case DSTAR_REF_PICK:
                if(msg.long_press)
                    break;
                if(msg.keys & (KEY_STAR | KEY_LEFT))
                {
                    ui_state.dstar_ref_field =
                        (uint8_t)((ui_state.dstar_ref_field + 2u) % 3u);
                }
                else if(msg.keys & (KEY_HASH | KEY_RIGHT))
                {
                    ui_state.dstar_ref_field =
                        (uint8_t)((ui_state.dstar_ref_field + 1u) % 3u);
                }
                else if(msg.keys & (KEY_UP | KNOB_RIGHT))
                {
                    if(ui_state.dstar_ref_field == 0)
                        ui_state.dstar_ref_prefix =
                            (uint8_t)((ui_state.dstar_ref_prefix + 1u) % 3u);
                    else if(ui_state.dstar_ref_field == 1)
                        ui_state.dstar_ref_num =
                            (ui_state.dstar_ref_num >= 999u)
                                ? 1u : (uint16_t)(ui_state.dstar_ref_num + 1u);
                    else
                        ui_state.dstar_ref_mod =
                            (uint8_t)((ui_state.dstar_ref_mod % 4u) + 1u);
                }
                else if(msg.keys & (KEY_DOWN | KNOB_LEFT))
                {
                    if(ui_state.dstar_ref_field == 0)
                        ui_state.dstar_ref_prefix =
                            (uint8_t)((ui_state.dstar_ref_prefix + 2u) % 3u);
                    else if(ui_state.dstar_ref_field == 1)
                        ui_state.dstar_ref_num =
                            (ui_state.dstar_ref_num <= 1u)
                                ? 999u : (uint16_t)(ui_state.dstar_ref_num - 1u);
                    else
                        ui_state.dstar_ref_mod =
                            (ui_state.dstar_ref_mod <= 1u)
                                ? 4u : (uint8_t)(ui_state.dstar_ref_mod - 1u);
                }
                else if((ui_state.dstar_ref_field == 1)
                        && input_isNumberPressed(msg))
                {
                    uint16_t d = input_getPressedNumber(msg);
                    uint16_t next = (uint16_t)((ui_state.dstar_ref_num * 10u + d)
                                               % 1000u);
                    ui_state.dstar_ref_num = (next == 0u) ? (d ? d : 1u) : next;
                }
                else if(msg.keys & KEY_ENTER)
                {
                    char cmd[9], t[24];
                    state.settings.dstarRefPrefix = ui_state.dstar_ref_prefix;
                    state.settings.dstarRefNum = ui_state.dstar_ref_num;
                    state.settings.dstarRefMod = ui_state.dstar_ref_mod;
                    _ui_dstarFormatRef(cmd, ui_state.dstar_ref_prefix,
                                       ui_state.dstar_ref_num,
                                       ui_state.dstar_ref_mod, 'L');
                    dstarStatus_setOneShotUr(cmd);
                    snprintf(t, sizeof(t), "Link %s", cmd);
                    ui_toast(t, 2000, UI_TOAST_OK);
                    state.ui_screen = ui_state.last_main_state;
                }
                else if(msg.keys & KEY_ESC)
                {
                    state.ui_screen = ui_state.last_main_state;
                }
                break;
#endif
            #endif
            #ifdef CONFIG_SPECTRUM
            case SPECTRUM:
                _ui_spectrumKey(msg, sync_rtx);
                break;
            // Band scope: Center typed, Bandwidth and Step cycled, Start
            case SPECTRUM_MENU:
                if(msg.long_press)
                    break;
                if(ui_state.edit_mode && (ui_state.menu_selected == 0))
                {
                    _ui_rxFreqTypeKey(msg, &ui_state.spec_center);
                    state.settings.specCenter = ui_state.spec_center;
                }
                else if(ui_state.edit_mode)
                {
                    int d = (msg.keys & (KEY_UP | KEY_RIGHT | KNOB_RIGHT)) ? 1
                          : (msg.keys & (KEY_DOWN | KEY_LEFT | KNOB_LEFT)) ? -1
                          : 0;
                    int n = (int)n_freq_steps + 1;
                    if(ui_state.menu_selected == 1)
                    {
                        ui_state.spec_zoom = (ui_state.spec_zoom
                                              + SPECTRUM_ZOOMS + d)
                                             % SPECTRUM_ZOOMS;
                        state.settings.specZoom =
                            (uint8_t)(ui_state.spec_zoom + 1u);
                    }
                    else
                    {
                        ui_state.spec_step_index =
                            (uint8_t)((ui_state.spec_step_index + n + d) % n);
                    }
                    if(msg.keys & (KEY_ENTER | KEY_ESC))
                        ui_state.edit_mode = false;
                }
                else if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(4);
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(4);
                else if((msg.keys & KEY_ENTER) && (ui_state.menu_selected == 3))
                {
                    ui_state.spec_from_menu = true;
                    _ui_spectrumStart(sync_rtx);
                }
                else if(msg.keys & KEY_ENTER)
                {
                    ui_state.edit_mode = true;
                    ui_state.input_position = 0;
                    ui_state.new_rx_frequency = 0;
                }
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_TOP);
                break;
            #endif
            #ifdef CONFIG_PAGER
            // Pager menu (enum pagerMenuItems): Start opens the log
            case PAGER_MENU:
                if(msg.long_press)
                    break;
                if(ui_state.edit_mode
                   && (ui_state.menu_selected == PAGER_M_FREQ))
                {
                    uint32_t hz = settings_pagerFreq(&state.settings);
                    _ui_freqTypeKey(msg, &hz);
                    settings_setPagerFreq(&state.settings, hz);
                }
                else if(ui_state.edit_mode)
                {
                    int d = (msg.keys & (KEY_UP | KEY_RIGHT | KNOB_RIGHT)) ? 1
                          : (msg.keys & (KEY_DOWN | KEY_LEFT | KNOB_LEFT)) ? -1
                          : 0;
                    uint8_t n = PAGER_SPEED_NUM;
                    if(d == 0)
                    {
                        if(msg.keys & (KEY_ENTER | KEY_ESC))
                            ui_state.edit_mode = false;
                    }
                    else if(ui_state.menu_selected == PAGER_M_PROTO)
                        state.settings.pagerProto ^= 1;
                    else if(state.settings.pagerProto)
                        state.settings.pagerPocsagSpd =
                            (state.settings.pagerPocsagSpd + n + d) % n;
                    else
                        state.settings.pagerFlexSpd =
                            (state.settings.pagerFlexSpd + n + d) % n;
                }
                else if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(PAGER_M_NUM);
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(PAGER_M_NUM);
                else if((msg.keys & KEY_ENTER)
                        && (ui_state.menu_selected == PAGER_M_START))
                {
                    pager_start();
                    ui_state.pager_scroll = 0;
                    state.ui_screen = PAGER_LOG;
                    *sync_rtx = true;
                }
                else if(msg.keys & KEY_ENTER)
                {
                    ui_state.edit_mode = true;
                    ui_state.input_position = 0;
                    ui_state.new_rx_frequency = 0;
                }
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_TOP);
                break;
            // Messages, newest first: up and down scroll a line, red stops
            case PAGER_LOG:
                if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                {
                    if(ui_state.pager_scroll > 0)
                        ui_state.pager_scroll--;
                }
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    ui_state.pager_scroll++; // Limited when drawn
                else if(msg.keys & KEY_ESC)
                {
                    pager_stop();
                    *sync_rtx = true;
                    ui_state.menu_selected = PAGER_M_START;
                    state.ui_screen = PAGER_MENU;
                }
                break;
            #endif
            #ifdef CONFIG_APRS
            // APRS menu (enum aprsMenuItems)
            case APRS_MENU:
                if(msg.long_press)
                    break;
                if(ui_state.edit_mode && (ui_state.menu_selected == APRS_M_CUSTOM))
                {
                    uint32_t hz = state.settings.aprsFreq;
                    _ui_freqTypeKey(msg, &hz);
                    state.settings.aprsFreq = hz;
                    aprs_setFrequency(hz);
                }
                else if(ui_state.edit_mode && (ui_state.menu_selected == APRS_M_CALL))
                {
                    if(msg.keys & KEY_ENTER)
                    {
                        _ui_textInputConfirm(ui_state.new_callsign);
                        if(strcmp(ui_state.new_callsign, "_") == 0)
                            ui_state.new_callsign[0] = '\0';
                        snprintf(state.settings.callsign,
                                 sizeof(state.settings.callsign), "%s",
                                 ui_state.new_callsign);
                        aprs_setMyCall(state.settings.callsign,
                                       state.settings.aprsSsid);
                        ui_state.edit_mode = false;
                    }
                    else if(msg.keys & KEY_ESC)
                        ui_state.edit_mode = false;
                    else if(msg.keys & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT))
                        _ui_textInputDel(ui_state.new_callsign);
                    else if(input_isCharPressed(msg))
                        _ui_textInputKeypad(ui_state.new_callsign, 9, msg, true);
                }
                else if(ui_state.edit_mode && (ui_state.menu_selected == APRS_M_POS))
                {
                    size_t len = strlen(ui_state.aprs_pos_buf);
                    if(msg.keys & KEY_ENTER)
                    {
                        int32_t maxAbs = (ui_state.aprs_pos_field == 0)
                                             ? 900000 : 1800000;
                        int32_t val = 0;
                        if(!_ui_aprsParseCoordE4(ui_state.aprs_pos_buf,
                                                 maxAbs, &val))
                        {
                            ui_toast("Bad coordinate", 1500, UI_TOAST_WARN);
                        }
                        else if(ui_state.aprs_pos_field == 0)
                        {
                            state.settings.aprsLatE4 = val;
                            ui_state.aprs_pos_field = 1;
                            _ui_aprsFormatCoordE4(state.settings.aprsLonE4,
                                                  ui_state.aprs_pos_buf,
                                                  sizeof(ui_state.aprs_pos_buf));
                        }
                        else
                        {
                            state.settings.aprsLonE4 = val;
                            ui_state.edit_mode = false;
                            ui_toast("Position saved", 1500, UI_TOAST_OK);
                        }
                    }
                    else if(msg.keys & KEY_ESC)
                        ui_state.edit_mode = false;
                    else if(msg.keys & KEY_STAR)
                    {
                        if(ui_state.aprs_pos_buf[0] == '-')
                            memmove(ui_state.aprs_pos_buf,
                                    ui_state.aprs_pos_buf + 1, len);
                        else if(len + 1 < sizeof(ui_state.aprs_pos_buf))
                        {
                            memmove(ui_state.aprs_pos_buf + 1,
                                    ui_state.aprs_pos_buf, len + 1);
                            ui_state.aprs_pos_buf[0] = '-';
                        }
                    }
                    else if(msg.keys & KEY_HASH)
                    {
                        if((strchr(ui_state.aprs_pos_buf, '.') == NULL)
                           && (len + 1 < sizeof(ui_state.aprs_pos_buf)))
                        {
                            ui_state.aprs_pos_buf[len] = '.';
                            ui_state.aprs_pos_buf[len + 1] = '\0';
                        }
                    }
                    else if(msg.keys & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT))
                    {
                        if(len > 0)
                            ui_state.aprs_pos_buf[len - 1] = '\0';
                    }
                    else if(input_isNumberPressed(msg)
                            && (len + 1 < sizeof(ui_state.aprs_pos_buf)))
                    {
                        ui_state.aprs_pos_buf[len] =
                            (char)('0' + input_getPressedNumber(msg));
                        ui_state.aprs_pos_buf[len + 1] = '\0';
                    }
                }
                else if(ui_state.edit_mode && ui_state.edit_meta_text
                        && (ui_state.menu_selected == APRS_M_MSG))
                {
                    if(msg.keys & KEY_ENTER)
                    {
                        _ui_textInputConfirm(ui_state.new_meta_text);
                        if(strcmp(ui_state.new_meta_text, "_") == 0)
                            ui_state.new_meta_text[0] = '\0';
                        snprintf(state.settings.aprsComment,
                                 sizeof(state.settings.aprsComment), "%.15s",
                                 ui_state.new_meta_text);
                        ui_state.edit_meta_text = false;
                        ui_state.edit_mode = false;
                    }
                    else if(msg.keys & KEY_ESC)
                    {
                        ui_state.edit_meta_text = false;
                        ui_state.edit_mode = false;
                    }
                    else if(msg.keys & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT))
                        _ui_textInputDel(ui_state.new_meta_text);
                    else if(input_isCharPressed(msg))
                        _ui_textInputKeypad(ui_state.new_meta_text, 15, msg,
                                            false);
                }
                else if(ui_state.edit_mode)
                {
                    int d = (msg.keys & (KEY_UP | KEY_RIGHT | KNOB_RIGHT)) ? 1
                          : (msg.keys & (KEY_DOWN | KEY_LEFT | KNOB_LEFT)) ? -1
                          : 0;
                    if(d != 0)
                    {
                        switch(ui_state.menu_selected)
                        {
                            case APRS_M_PRESET:
                            {
                                int n = aprs_nPresets;
                                int i = _ui_aprsPreset();
                                i = (i < 0) ? 0 : (i + n + d) % n;
                                state.settings.aprsFreq = aprs_presets[i].freq;
                                aprs_setFrequency(aprs_presets[i].freq);
                                break;
                            }
                            case APRS_M_SSID:
                                state.settings.aprsSsid = (uint8_t)(
                                    (state.settings.aprsSsid + 17 + d) % 17);
                                aprs_setMyCall(state.settings.callsign,
                                               state.settings.aprsSsid);
                                break;
                            case APRS_M_SYM:
                                state.settings.aprsSymbol = (uint8_t)(
                                    (state.settings.aprsSymbol
                                     + APRS_SYMBOL_COUNT + d)
                                    % APRS_SYMBOL_COUNT);
                                break;
                            case APRS_M_PATH:
                                state.settings.aprsPath = (uint8_t)(
                                    (state.settings.aprsPath
                                     + APRS_PATH_COUNT + d)
                                    % APRS_PATH_COUNT);
                                aprs_setPath(state.settings.aprsPath);
                                break;
                            case APRS_M_MSG:
                                state.settings.aprsBeaconMsg = (uint8_t)(
                                    (state.settings.aprsBeaconMsg
                                     + APRS_BEACON_MSG_COUNT + d)
                                    % APRS_BEACON_MSG_COUNT);
                                break;
                            case APRS_M_AUTO_BCN:
                                state.settings.aprsBeaconInt = (uint8_t)(
                                    (state.settings.aprsBeaconInt
                                     + APRS_BEACON_INTERVAL_COUNT + d)
                                    % APRS_BEACON_INTERVAL_COUNT);
                                break;
                        }
                    }
                    if((msg.keys & KEY_HASH)
                       && (ui_state.menu_selected == APRS_M_MSG)
                       && (state.settings.aprsBeaconMsg == 5))
                    {
                        ui_state.edit_meta_text = true;
                        _ui_textInputReset(ui_state.new_meta_text,
                                           sizeof(ui_state.new_meta_text));
                    }
                    else if(msg.keys & (KEY_ENTER | KEY_ESC))
                        ui_state.edit_mode = false;
                }
                else if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(APRS_M_NUM);
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(APRS_M_NUM);
                else if((msg.keys & KEY_ENTER)
                        && (ui_state.menu_selected == APRS_M_START))
                {
                    _ui_aprsStartNow(now, sync_rtx);
                }
                else if(msg.keys & KEY_ENTER)
                {
                    ui_state.edit_mode = true;
                    ui_state.edit_meta_text = false;
                    ui_state.input_position = 0;
                    ui_state.new_rx_frequency = 0;
                    if(ui_state.menu_selected == APRS_M_CALL)
                    {
                        _ui_textInputReset(ui_state.new_callsign,
                                           sizeof(ui_state.new_callsign));
                    }
                    else if(ui_state.menu_selected == APRS_M_POS)
                    {
                        ui_state.aprs_pos_field = 0;
                        _ui_aprsFormatCoordE4(state.settings.aprsLatE4,
                                              ui_state.aprs_pos_buf,
                                              sizeof(ui_state.aprs_pos_buf));
                    }
                }
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_TOP);
                break;
            // Stations heard, most recent first: Enter detail, # beacon, * msgs, ESC stop
            case APRS_LIST:
                if(msg.long_press)
                    break;
                _ui_aprsSyncCursor();
                if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                {
                    if(ui_state.menu_selected > 0)
                        ui_state.menu_selected--;
                    aprs_station_t st;
                    if(aprs_heardGet(ui_state.menu_selected, &st))
                        snprintf(ui_state.aprs_cursor_call,
                                 sizeof(ui_state.aprs_cursor_call), "%s",
                                 st.call);
                }
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                {
                    if(ui_state.menu_selected + 1 < aprs_heardCount())
                        ui_state.menu_selected++;
                    aprs_station_t st;
                    if(aprs_heardGet(ui_state.menu_selected, &st))
                        snprintf(ui_state.aprs_cursor_call,
                                 sizeof(ui_state.aprs_cursor_call), "%s",
                                 st.call);
                }
                else if(msg.keys & KEY_HASH)
                {
                    _ui_aprsSendBeacon(now);
                }
                else if(msg.keys & KEY_STAR)
                {
                    ui_state.aprs_msg_sel = 0;
                    ui_state.aprs_reply_open = false;
                    aprs_msgMarkRead();
                    state.ui_screen = APRS_MSGS;
                }
                else if(msg.keys & KEY_ENTER)
                {
                    aprs_station_t st;
                    if(aprs_heardGet(ui_state.menu_selected, &st))
                    {
                        memcpy(ui_state.aprs_call, st.call,
                               sizeof(ui_state.aprs_call));
                        ui_state.aprs_scroll = 0;
                        state.ui_screen = APRS_DETAIL;
                    }
                }
                else if(msg.keys & KEY_ESC)
                {
                    aprs_stop();
                    *sync_rtx = true;
                    ui_state.menu_selected = APRS_M_START;
                    state.ui_screen = APRS_MENU;
                }
                break;
            // One station: up and down scroll, red back to the list
            case APRS_DETAIL:
                if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                {
                    if(ui_state.aprs_scroll > 0)
                        ui_state.aprs_scroll--;
                }
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    ui_state.aprs_scroll++;
                else if(msg.keys & (KEY_ESC | KEY_ENTER))
                    state.ui_screen = APRS_LIST;
                break;
            // APRS Messages inbox/outbox + canned replies
            case APRS_MSGS:
                if(msg.long_press)
                    break;
                if(ui_state.aprs_reply_open)
                {
                    if(msg.keys & (KEY_UP | KNOB_LEFT))
                        ui_state.aprs_reply_sel =
                            (uint8_t)((ui_state.aprs_reply_sel + 3u) % 4u);
                    else if(msg.keys & (KEY_DOWN | KNOB_RIGHT))
                        ui_state.aprs_reply_sel =
                            (uint8_t)((ui_state.aprs_reply_sel + 1u) % 4u);
                    else if(msg.keys & KEY_ENTER)
                    {
                        aprs_msg_t m;
                        if(aprs_msgGet(ui_state.aprs_msg_sel, &m))
                        {
                            const char *to = m.outgoing ? m.to : m.from;
                            char text[32];
                            if(ui_state.aprs_reply_sel == 0)
                                snprintf(text, sizeof(text), "QSL");
                            else if(ui_state.aprs_reply_sel == 1)
                                snprintf(text, sizeof(text), "73");
                            else if(ui_state.aprs_reply_sel == 2)
                                snprintf(text, sizeof(text), "On my way");
                            else
                            {
                                uint32_t hz = (state.vfo_channel.rx_frequency != 0)
                                                  ? state.vfo_channel.rx_frequency
                                                  : state.channel.rx_frequency;
                                snprintf(text, sizeof(text), "QRV %lu.%03lu",
                                         (unsigned long)(hz / 1000000u),
                                         (unsigned long)((hz / 1000u) % 1000u));
                            }
                            enum aprsTxResult r = aprs_sendMessage(to, text);
                            if(r == APRS_TX_OK)
                                ui_toast("Reply queued", 2000, UI_TOAST_OK);
                            else if(r == APRS_TX_BAD)
                                ui_toast("Set callsign", 2000, UI_TOAST_WARN);
                            else if(r == APRS_TX_BAND)
                                ui_toast("Out of band", 2000, UI_TOAST_ERR);
                            else
                                ui_toast("TX queue full", 2000, UI_TOAST_WARN);
                        }
                        ui_state.aprs_reply_open = false;
                    }
                    else if(msg.keys & KEY_ESC)
                        ui_state.aprs_reply_open = false;
                }
                else
                {
                    uint8_t n = aprs_msgCount();
                    if(msg.keys & (KEY_UP | KNOB_LEFT))
                    {
                        if(ui_state.aprs_msg_sel > 0)
                            ui_state.aprs_msg_sel--;
                    }
                    else if(msg.keys & (KEY_DOWN | KNOB_RIGHT))
                    {
                        if(ui_state.aprs_msg_sel + 1 < n)
                            ui_state.aprs_msg_sel++;
                    }
                    else if((msg.keys & KEY_ENTER) && (n > 0))
                    {
                        ui_state.aprs_reply_open = true;
                        ui_state.aprs_reply_sel = 0;
                    }
                    else if(msg.keys & KEY_ESC)
                        state.ui_screen = APRS_LIST;
                }
                break;
            #endif
            // Dual-Watch / Priority Channel menu
            case DW_MENU:
                if(msg.long_press)
                    break;
                if(ui_state.edit_mode && (ui_state.menu_selected == 1))
                {
                    uint32_t hz = state.settings.dwFreq;
                    _ui_rxFreqTypeKey(msg, &hz);
                    state.settings.dwFreq = hz;
                }
                else if(ui_state.edit_mode)
                {
                    if(msg.keys & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT
                                   | KNOB_LEFT | KNOB_RIGHT))
                    {
                        state.settings.dwEnabled = state.settings.dwEnabled ? 0 : 1;
                        if(state.settings.dwEnabled && (state.settings.dwFreq == 0))
                            state.settings.dwFreq = 146520000U;
                        if(!state.settings.dwEnabled)
                            _ui_dwRestore(sync_rtx);
                    }
                    else if(msg.keys & (KEY_ENTER | KEY_ESC))
                        ui_state.edit_mode = false;
                }
                else if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(3);
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(3);
                else if((msg.keys & KEY_ENTER) && (ui_state.menu_selected == 2))
                {
                    if(state.settings.dwEnabled && (state.settings.dwFreq == 0))
                        state.settings.dwFreq = 146520000U;
                    ui_state.dw_tick = 0;
                    state.ui_screen = ui_state.last_main_state;
                    state.txDisable = false;
                    *sync_rtx = true;
                }
                else if((msg.keys & KEY_ENTER) && (ui_state.menu_selected == 0))
                {
                    state.settings.dwEnabled = state.settings.dwEnabled ? 0 : 1;
                    if(state.settings.dwEnabled && (state.settings.dwFreq == 0))
                        state.settings.dwFreq = 146520000U;
                    if(!state.settings.dwEnabled)
                        _ui_dwRestore(sync_rtx);
                }
                else if(msg.keys & KEY_ENTER)
                {
                    ui_state.edit_mode = true;
                    ui_state.input_position = 0;
                    ui_state.new_rx_frequency = 0;
                }
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_TOP);
                break;
            #ifdef CONFIG_SCAN
            // Custom Range Scanner setup: Lower, Upper, Step, Start
            case RANGE_SCAN_MENU:
                if(msg.long_press)
                    break;
                if(ui_state.edit_mode && (ui_state.menu_selected == 0))
                {
                    uint32_t hz = state.settings.scanRangeLo;
                    _ui_rxFreqTypeKey(msg, &hz);
                    state.settings.scanRangeLo = hz;
                }
                else if(ui_state.edit_mode && (ui_state.menu_selected == 1))
                {
                    uint32_t hz = state.settings.scanRangeHi;
                    _ui_rxFreqTypeKey(msg, &hz);
                    state.settings.scanRangeHi = hz;
                }
                else if(ui_state.edit_mode)
                {
                    int d = (msg.keys & (KEY_UP | KEY_RIGHT | KNOB_RIGHT)) ? 1
                          : (msg.keys & (KEY_DOWN | KEY_LEFT | KNOB_LEFT)) ? -1
                          : 0;
                    int n = (int)n_freq_steps;
                    if(d != 0)
                        state.settings.scanRangeStep = (uint8_t)(
                            (state.settings.scanRangeStep + n + d) % n);
                    if(msg.keys & (KEY_ENTER | KEY_ESC))
                        ui_state.edit_mode = false;
                }
                else if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(4);
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(4);
                else if((msg.keys & KEY_ENTER) && (ui_state.menu_selected == 3))
                {
                    _ui_rscanStart(sync_rtx);
                }
                else if(msg.keys & KEY_ENTER)
                {
                    ui_state.edit_mode = true;
                    ui_state.input_position = 0;
                    ui_state.new_rx_frequency = 0;
                }
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_TOP);
                break;
            // Custom Range Scanner active screen
            case RANGE_SCAN:
                if(msg.long_press)
                    break;
                if(msg.keys & (KEY_UP | KNOB_RIGHT))
                {
                    ui_state.rscan_dir = 1;
                    _ui_rscanStep(1, now, sync_rtx);
                }
                else if(msg.keys & (KEY_DOWN | KNOB_LEFT))
                {
                    ui_state.rscan_dir = -1;
                    _ui_rscanStep(-1, now, sync_rtx);
                }
                else if(msg.keys & KEY_ENTER)
                {
                    freq_t hz = state.channel.rx_frequency;
                    if(!_ui_freq_check_vfo(hz))
                        break;
                    uint16_t tone = ui_state.rscan_tone;
                    state.channel = (ui_state.rscan_saved_scr == MAIN_MEM)
                                        ? state.vfo_channel
                                        : ui_state.rscan_saved;
                    if(state.channel.mode != OPMODE_FM)
                    {
#ifdef UI_MEMORY_BY_MODE
                        if(state.channel.mode < ARRAY_SIZE(vfoOfMode))
                        {
                            vfoOfMode[state.channel.mode] = state.channel;
                            vfoOfModeSet[state.channel.mode] = true;
                        }
#endif
                        memset(&state.channel.m17, 0,
                               sizeof(state.channel.m17));
                        state.channel.rxDcs = 0;
                        state.channel.txDcs = 0;
                        state.channel.rxDcsInv = 0;
                        state.channel.txDcsInv = 0;
                    }
                    state.channel.mode = OPMODE_FM;
                    state.channel.rx_frequency = hz;
                    state.channel.tx_frequency = hz;
                    _ui_updateVfoRxOnly(&state.channel);
                    state.channel.name[0] = '\0';
                    _ui_rscanApplyToneToChannel(&state.channel, tone);
                    state.vfo_channel = state.channel;
                    rscanActive = false;
                    ui_state.rscan_busy = false;
                    _ui_rscanClearTone();
                    state.ui_screen = MAIN_VFO;
                    state.txDisable = false;
                    *sync_rtx = true;
                }
                else if(msg.keys & KEY_ESC)
                {
                    _ui_rscanLeaveRestore(sync_rtx);
                    ui_state.menu_selected = 3;
                    state.ui_screen = RANGE_SCAN_MENU;
                }
                break;
            #endif
            #ifdef CONFIG_MEMCH
            case CHEDIT_ZONES:
                _ui_cheditZonesKeys(msg, sync_rtx);
                break;
            case CHEDIT_ZONE_ACT:
                _ui_cheditZoneActKeys(msg, sync_rtx);
                break;
            case CHEDIT_LIST:
                _ui_cheditListKeys(msg);
                break;
            case CHEDIT_ACTION:
                _ui_cheditActionKeys(msg, sync_rtx);
                break;
            case CHEDIT_FORM:
                _ui_cheditFormKeys(msg, sync_rtx);
                break;
            #endif
            #ifdef CONFIG_FAST_COPY
            // Fast copy: green copies to VFO, # saves to the zone, red stops
            case FAST_COPY:
                if(msg.long_press)
                    break;
                if(msg.keys & KEY_ENTER)
                {
                    struct fastCopyResult r;
                    fastCopy_get(&r);
                    if(r.state == FAST_COPY_FOUND)
                    {
                        _ui_fastCopyApply(sync_rtx);
                        fastCopy_stop();
                    }
                }
#ifdef CONFIG_MEMCH
                else if(msg.keys & KEY_HASH)
                {
                    struct fastCopyResult r;
                    fastCopy_get(&r);
                    if(r.state == FAST_COPY_FOUND)
                    {
                        // The first free slot of the current zone
                        int freeSlot = -1;
                        uint16_t first = (uint16_t)(memch_zone()
                                                    * MEMCH_ZONE_SLOTS);
                        for(uint16_t s = first;
                            s < first + MEMCH_ZONE_SLOTS; s++)
                        {
                            if(!memch_used(s))
                            {
                                freeSlot = (int)s;
                                break;
                            }
                        }
                        if(freeSlot < 0)
                        {
                            ui_toast("Zone full", 2000, UI_TOAST_WARN);
                        }
                        else
                        {
                            freq_t hz = fastCopy_channel(r.hz);
                            channel_t ch;
                            memset(&ch, 0, sizeof(ch));
                            ch.mode = OPMODE_FM;
                            ch.bandwidth = BW_12_5;
                            ch.power = ui_powers[0];
                            ch.rx_frequency = hz;
                            ch.tx_frequency = hz;
                            ch.rx_only = _ui_freq_check_limits(hz) ? 0 : 1;
                            snprintf(ch.name, sizeof(ch.name), "FC %lu.%03lu",
                                     (unsigned long)(hz / 1000000u),
                                     (unsigned long)((hz / 1000u) % 1000u));
                            _ui_rscanApplyToneToChannel(&ch,
                                                        r.toneFound ? r.tone : 0);
                            int prevSlot = _ui_activeZoneSlot();
#ifdef CONFIG_CHEDITS
                            chedits_cancelSaved((uint16_t)freeSlot);
#endif
                            if(memch_save((uint16_t)freeSlot, &ch) == 0)
                            {
                                _ui_afterZoneSave(prevSlot, (uint16_t)freeSlot,
                                                  sync_rtx);
                                _ui_cheditSetStatus("Saved", freeSlot,
                                                    UI_TOAST_OK);
                            }
                            else
                            {
                                ui_toast("Write failed", 2000, UI_TOAST_ERR);
                            }
                        }
                    }
                }
#endif
                else if(msg.keys & KEY_ESC)
                {
                    fastCopy_stop();
                    state.ui_screen = ui_state.last_main_state;
                }
                break;
            #endif
            #ifdef CONFIG_TETRA
            // The calls, heard and saved: Enter shows one in detail
            case TETRA_RECENT:
                _ui_callsKey(msg);
                break;
            // One call in detail: plays a saved one, holds its talkgroup
            case TETRA_RECENT_DETAIL:
                _ui_callDetailKey(msg);
                break;
            #endif
            case MENU_TOP:
            {
                bool openSelected = (msg.keys & KEY_ENTER) != 0;
                if(!openSelected && !msg.long_press && input_isNumberPressed(msg))
                {
                    uint8_t d = input_getPressedNumber(msg);
                    if((d >= 1u) && (d <= 9u) && ((uint8_t)(d - 1u) < menu_num))
                    {
                        ui_state.menu_selected = (uint8_t)(d - 1u);
                        openSelected = true;
                    }
                }
                if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(menu_num);
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(menu_num);
                else if(openSelected)
                {
                    switch(ui_state.menu_selected)
                    {
#ifndef CONFIG_CHLIST
                        case M_BANK:
                            state.ui_screen = MENU_BANK;
                            break;
#endif
                        case M_CHANNEL:
                            state.ui_screen = MENU_CHANNEL;
                            ui_state.channel_mode = 0;
                            break;
#ifdef CONFIG_GPS
                        case M_GPS:
                            state.ui_screen = MENU_GPS;
                            break;
#endif
#ifdef CONFIG_BCAST_FM
                        case M_BCAST:
                            _ui_bcastOpen(sync_rtx);
                            break;
#endif
#ifdef CONFIG_SPECTRUM
                        case M_SPECTRUM:
                            if(ui_state.spec_center == 0)
                                ui_state.spec_center =
                                    (state.settings.specCenter != 0)
                                        ? state.settings.specCenter
                                        : state.channel.rx_frequency;
                            state.ui_screen = SPECTRUM_MENU;
                            break;
#endif
#ifdef CONFIG_APRS
                        case M_APRS:
                            state.ui_screen = APRS_MENU;
                            break;
#endif
#ifdef CONFIG_PAGER
                        case M_PAGER:
                            state.ui_screen = PAGER_MENU;
                            break;
#endif
                        case M_DUALWATCH:
                            state.ui_screen = DW_MENU;
                            break;
#ifdef CONFIG_SCAN
                        case M_RANGE_SCAN:
                            if(state.settings.scanRangeLo == 0)
                                state.settings.scanRangeLo = 144000000U;
                            if(state.settings.scanRangeHi == 0)
                                state.settings.scanRangeHi = 148000000U;
                            if(state.settings.scanRangeStep >= n_freq_steps)
                                state.settings.scanRangeStep = 4;
                            state.ui_screen = RANGE_SCAN_MENU;
                            break;
#endif
#ifdef CONFIG_MEMCH
                        case M_ZONE:
                            ui_state.chedit_pick = true;
                            ui_state.chedit_from_key = false;
                            ui_state.chedit_slot =
                                (uint16_t)(memch_zone() * MEMCH_ZONE_SLOTS);
                            state.ui_screen = CHEDIT_ZONES;
                            break;
                        case M_CHEDIT:
                            ui_state.chedit_pick = false;
                            ui_state.chedit_from_key = false;
                            state.ui_screen = CHEDIT_ZONES;
                            break;
#endif
                        case M_SETTINGS:
                            state.ui_screen = MENU_SETTINGS;
                            break;
                        case M_INFO:
                            state.ui_screen = MENU_INFO;
                            break;
#ifdef CONFIG_SELFTEST
                        case M_SELF_TEST:
                            _ui_selfTestOpen();
                            *sync_rtx = true; // As when it is left
                            break;
#endif
                        case M_ABOUT:
                            state.ui_screen = MENU_ABOUT;
                            break;
                    }
                    // Reset menu selection
                    ui_state.menu_selected = 0;
                }
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(ui_state.last_main_state);
                break;
            }
            // Zone menu screen
            case MENU_BANK:
            // Channel menu screen
            case MENU_CHANNEL:
                if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                {
                    if((state.ui_screen == MENU_CHANNEL)
                       && (ui_state.channel_mode != 0))
                    {
                        if(ui_state.channel_selected > 0)
                            ui_state.channel_selected--;
                        vp_playMenuBeepIfNeeded(ui_state.channel_selected == 0);
                    }
                    else
                    {
                        // Using 1 as parameter disables menu wrap around
                        _ui_menuUp(1);
                    }
                }
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                {
                    if(state.ui_screen == MENU_BANK)
                    {
                        bankHdr_t bank;
                        // manu_selected is 0-based
                        // bank 0 means "All Channel" mode
                        // banks (1, n) are mapped to banks (0, n-1)
                        if(cps_readBankHeader(&bank, ui_state.menu_selected) != -1)
                            ui_state.menu_selected += 1;
                    }
                    else if(state.ui_screen == MENU_CHANNEL)
                    {
                        if(ui_state.channel_mode == 0)
                        {
                            uint8_t next =
                                (uint8_t)(ui_state.menu_selected + 1u);
                            if(_ui_channelModeAt(next) >= 0)
                                ui_state.menu_selected = next;
                        }
                        else if(ui_state.channel_selected < 4095u)
                        {
                            uint16_t next =
                                (uint16_t)(ui_state.channel_selected + 1u);
                            if(_ui_channelOfMode(ui_state.channel_mode - 1,
                                                 next) >= 0)
                                ui_state.channel_selected = next;
                        }
                    }
                }
                else if((state.ui_screen == MENU_CHANNEL)
                        && (ui_state.channel_mode != 0)
                        && !msg.long_press && input_isNumberPressed(msg))
                {
                    // A channel's number, typed: 1 then 2 within 1.5 s is 12
                    static uint16_t typed;
                    static long long typedAt;
                    long long now = getTick();
                    uint16_t digit = input_getPressedNumber(msg);
                    uint32_t next = (uint32_t)typed * 10u + digit;
                    uint16_t n = (next <= 4096u) ? (uint16_t)next : 0u;
                    if((now - typedAt > 1500) || (n == 0)
                       || (_ui_channelOfMode(ui_state.channel_mode - 1,
                                             (uint16_t)(n - 1u)) < 0))
                        n = digit;
                    typedAt = now;
                    typed = n;
                    if((n > 0) && (_ui_channelOfMode(ui_state.channel_mode - 1,
                                                     (uint16_t)(n - 1u)) >= 0))
                        ui_state.channel_selected = (uint16_t)(n - 1u);
                }
                else if(msg.keys & KEY_ENTER)
                {
                    if(state.ui_screen == MENU_BANK)
                    {
                        bankHdr_t newbank;
                        int result = 0;
                        bool prevBankEn = state.bank_enabled;
                        uint16_t prevBank = state.bank;
                        channel_t prevCh = state.channel;
                        // If "All channels" is selected, load default bank
                        if(ui_state.menu_selected == 0)
                            state.bank_enabled = false;
                        else
                        {
                            state.bank_enabled = true;
                            result = cps_readBankHeader(&newbank, ui_state.menu_selected - 1);
                        }
                        if(result != -1)
                        {
                            state.bank = ui_state.menu_selected - 1;
                            if(_ui_fsm_loadChannel(0, sync_rtx) != -1)
                            {
                                // If we were in VFO mode, save VFO channel
                                if(ui_state.last_main_state == MAIN_VFO)
                                {
                                    state.vfo_channel = prevCh;
#ifdef UI_MEMORY_BY_MODE
                                    if(prevCh.mode < ARRAY_SIZE(vfoOfMode))
                                    {
                                        vfoOfMode[prevCh.mode] = prevCh;
                                        vfoOfModeSet[prevCh.mode] = true;
                                    }
#endif
                                }
                                ui_state.last_main_state = MAIN_MEM;
                                state.ui_screen = MAIN_MEM;
                            }
                            else
                            {
                                state.bank_enabled = prevBankEn;
                                state.bank = prevBank;
                                ui_toast("Bank empty/invalid", 2000,
                                         UI_TOAST_ERR);
                            }
                        }
                        else
                        {
                            state.bank_enabled = prevBankEn;
                        }
                    }
                    if(state.ui_screen == MENU_CHANNEL
                       && ui_state.channel_mode == 0)
                    {
                        // A mode picked: its channels
                        int mode = _ui_channelModeAt(ui_state.menu_selected);
                        if(mode >= 0)
                        {
                            ui_state.channel_mode = (uint8_t)mode + 1;
                            ui_state.channel_selected = 0;
                        }
                    }
                    else if(state.ui_screen == MENU_CHANNEL)
                    {
                        int idx = _ui_channelOfMode(ui_state.channel_mode - 1,
                                                    ui_state.channel_selected);
                        if(idx >= 0)
                        {
                            bool prevBankEn = state.bank_enabled;
                            channel_t prevCh = state.channel;
                            state.bank_enabled = false;
                            if(_ui_fsm_loadChannel((int16_t)idx, sync_rtx)
                               != -1)
                            {
                                // If we were in VFO mode, save VFO channel
                                if(ui_state.last_main_state == MAIN_VFO)
                                {
                                    state.vfo_channel = prevCh;
#ifdef UI_MEMORY_BY_MODE
                                    if(prevCh.mode < ARRAY_SIZE(vfoOfMode))
                                    {
                                        vfoOfMode[prevCh.mode] = prevCh;
                                        vfoOfModeSet[prevCh.mode] = true;
                                    }
#endif
                                }
                                ui_state.last_main_state = MAIN_MEM;
                                state.ui_screen = MAIN_MEM;
                            }
                            else
                            {
                                state.bank_enabled = prevBankEn;
                                ui_toast("Channel invalid", 2000, UI_TOAST_ERR);
                            }
                        }
                    }
                }
                else if(msg.keys & KEY_ESC)
                {
                    // From a mode's channels back to the modes
                    if(state.ui_screen == MENU_CHANNEL
                       && ui_state.channel_mode != 0)
                    {
                        ui_state.menu_selected = (uint8_t)
                            _ui_channelModeIndex(ui_state.channel_mode - 1);
                        ui_state.channel_mode = 0;
                    }
                    else
                        _ui_menuBack(MENU_TOP);
                }
                break;
#ifdef CONFIG_GPS
            // GPS menu screen
            case MENU_GPS:
#ifndef CONFIG_TORCH
                if ((msg.keys & KEY_F1) && (state.settings.vpLevel > vpBeep))
                {// quick press repeat vp, long press summary.
                    if (msg.long_press)
                        vp_announceGPSInfo(vpGPSAll);
                    else
                        vp_replayLastPrompt();
                    f1Handled = true;
                }
                else
#endif
                if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_TOP);
                break;
#endif
            // Settings menu screen
            case MENU_SETTINGS:
                if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(settings_num);
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(settings_num);
                else if(msg.keys & KEY_ENTER)
                {

                    switch(_ui_settingsItemAt(ui_state.menu_selected,
                                              state.channel.mode))
                    {
                        case S_DISPLAY:
                            state.ui_screen = SETTINGS_DISPLAY;
                            break;
#ifdef CONFIG_RTC
                        case S_TIMEDATE:
                            state.ui_screen = SETTINGS_TIMEDATE;
                            break;
#endif
#ifdef CONFIG_GPS
                        case S_GPS:
                            state.ui_screen = SETTINGS_GPS;
                            break;
#endif
                        case S_RADIO:
                            state.ui_screen = SETTINGS_RADIO;
                            break;
                        case S_REPEATER:
                            state.ui_screen = SETTINGS_REPEATER;
                            break;
#ifdef CONFIG_SCAN
                        case S_SCAN:
                            state.ui_screen = SETTINGS_SCAN;
                            break;
#endif
#ifdef CONFIG_M17
                        case S_M17:
                            state.ui_screen = SETTINGS_M17;
                            break;
#endif
                        case S_FM:
                            state.ui_screen = SETTINGS_FM;
                            break;

#ifdef CONFIG_TETRA
                        case S_TETRA:
                            state.ui_screen = SETTINGS_TETRA;
                            break;
#endif
#ifdef CONFIG_DMR_RX
                        case S_DMR:
                            state.ui_screen = SETTINGS_DMR;
                            break;
#endif
#ifdef CONFIG_NXDN_RX
                        case S_NXDN:
                            state.ui_screen = SETTINGS_NXDN;
                            break;
#endif
#ifdef CONFIG_P25
                        case S_P25:
                            state.ui_screen = SETTINGS_P25;
                            break;
#endif
#ifdef CONFIG_YSF_TX
                        case S_YSF:
                            state.ui_screen = SETTINGS_YSF;
                            break;
#endif
#ifdef CONFIG_DSTAR
                        case S_DSTAR:
                            state.ui_screen = SETTINGS_DSTAR;
                            break;
#endif
                        case S_ACCESSIBILITY:
                            state.ui_screen = SETTINGS_ACCESSIBILITY;
                            break;
                        case S_RESET2DEFAULTS:
                            state.ui_screen = SETTINGS_RESET2DEFAULTS;
                            break;
                        default:
                            state.ui_screen = MENU_SETTINGS;
                    }
                    // Reset menu selection
                    ui_state.menu_selected = 0;
                }
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_TOP);
                break;
            // Flash backup and restore menu screen
            case MENU_BACKUP_RESTORE:
                if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(backup_restore_num);
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(backup_restore_num);
                else if(msg.keys & KEY_ENTER)
                {

                    switch(ui_state.menu_selected)
                    {
                        case BR_BACKUP:
                            state.ui_screen = MENU_BACKUP;
                            break;
                        case BR_RESTORE:
                            state.ui_screen = MENU_RESTORE;
                            break;
                        default:
                            state.ui_screen = MENU_BACKUP_RESTORE;
                    }
                    // Reset menu selection
                    ui_state.menu_selected = 0;
                }
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_TOP);
                break;
            case MENU_BACKUP:
            case MENU_RESTORE:
                if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_TOP);
                break;
            // Info menu screen
            case MENU_INFO:
                if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(info_num);
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(info_num);
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_TOP);
                break;
            // About screen, scroll without rollover
            case MENU_ABOUT:
                if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                {
                    if(ui_state.menu_selected > 0)
                        ui_state.menu_selected -= 1;
                }
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    ui_state.menu_selected += 1;
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_TOP);
                break;
#ifdef CONFIG_RTC
            // Time&Date settings screen
            case SETTINGS_TIMEDATE:
                if(msg.keys & KEY_ENTER)
                {
                    // Switch to set Time&Date mode
                    state.ui_screen = SETTINGS_TIMEDATE_SET;
                    // Reset input position and selection
                    ui_state.input_position = 0;
                    memset(&ui_state.new_timedate, 0, sizeof(datetime_t));
                    vp_announceBuffer(&currentLanguage->timeAndDate,
                                      true, false, "dd/mm/yy");
                }
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_SETTINGS);
                break;
            // Time&Date settings screen, edit mode
            case SETTINGS_TIMEDATE_SET:
                if(msg.keys & KEY_ENTER)
                {
                    // Save time only if all digits have been inserted
                    if(ui_state.input_position < TIMEDATE_DIGITS)
                        break;
                    // Return to Time&Date menu, saving values
                    // NOTE: The user inserted a local time, we must save an UTC time
                    datetime_t utc_time = localTimeToUtc(ui_state.new_timedate,
                                                         state.settings.utc_timezone);
                    platform_setTime(utc_time);
                    state.time = utc_time;
                    vp_announceSettingsTimeDate();
                    state.ui_screen = SETTINGS_TIMEDATE;
                }
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(SETTINGS_TIMEDATE);
                else if(input_isNumberPressed(msg))
                {
                    // Discard excess digits
                    if(ui_state.input_position > TIMEDATE_DIGITS)
                        break;
                    ui_state.input_position += 1;
                    ui_state.input_number = input_getPressedNumber(msg);
                    _ui_timedate_add_digit(&ui_state.new_timedate, ui_state.input_position,
                                            ui_state.input_number);
                }
                break;
#endif
            case SETTINGS_DISPLAY:
                if(msg.keys & KEY_LEFT || (ui_state.edit_mode &&
                   (msg.keys & KEY_DOWN || msg.keys & KNOB_LEFT)))
                {
                    switch(ui_state.menu_selected)
                    {
#ifdef CONFIG_SCREEN_BRIGHTNESS
                        case D_BRIGHTNESS:
                            _ui_changeBrightness(-5);
                            vp_announceSettingsInt(&currentLanguage->brightness, queueFlags,
                                                   state.settings.brightness);
                            break;
#endif
#ifdef CONFIG_SCREEN_CONTRAST
                        case D_CONTRAST:
                            _ui_changeContrast(-4);
                            vp_announceSettingsInt(&currentLanguage->brightness, queueFlags,
                                                   state.settings.contrast);
                            break;
#endif
                        case D_TIMER:
                            _ui_changeTimer(-1);
                            vp_announceDisplayTimer();
                            break;
                        case D_DIM_TIMER:
                            _ui_changeDimTimer(-1);
                            break;
                        case D_DIM_LEVEL:
                            _ui_changeDimLevel(-1);
                            break;
                        case D_BATTERY:
                            state.settings.batteryStyle =
                                (state.settings.batteryStyle + 3) % 4;
                            break;
                        default:
                            state.ui_screen = SETTINGS_DISPLAY;
                    }
                }
                else if(msg.keys & KEY_RIGHT || (ui_state.edit_mode &&
                        (msg.keys & KEY_UP || msg.keys & KNOB_RIGHT)))
                {
                    switch(ui_state.menu_selected)
                    {
#ifdef CONFIG_SCREEN_BRIGHTNESS
                        case D_BRIGHTNESS:
                            _ui_changeBrightness(+5);
                            vp_announceSettingsInt(&currentLanguage->brightness, queueFlags,
                                                   state.settings.brightness);
                            break;
#endif
#ifdef CONFIG_SCREEN_CONTRAST
                        case D_CONTRAST:
                            _ui_changeContrast(+4);
                            vp_announceSettingsInt(&currentLanguage->brightness, queueFlags,
                                                   state.settings.contrast);
                            break;
#endif
                        case D_TIMER:
                            _ui_changeTimer(+1);
                            vp_announceDisplayTimer();
                            break;
                        case D_DIM_TIMER:
                            _ui_changeDimTimer(+1);
                            break;
                        case D_DIM_LEVEL:
                            _ui_changeDimLevel(+1);
                            break;
                        case D_BATTERY:
                            state.settings.batteryStyle =
                                (state.settings.batteryStyle + 1) % 4;
                            break;
                        default:
                            state.ui_screen = SETTINGS_DISPLAY;
                    }
                }
                else if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(display_num);
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(display_num);
                else if(msg.keys & KEY_ENTER)
                    ui_state.edit_mode = !ui_state.edit_mode;
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_SETTINGS);
                break;
#ifdef CONFIG_GPS
            case SETTINGS_GPS:
                if(msg.keys & KEY_LEFT || msg.keys & KEY_RIGHT ||
                   (ui_state.edit_mode &&
                   (msg.keys & KEY_DOWN || msg.keys & KNOB_LEFT ||
                    msg.keys & KEY_UP || msg.keys & KNOB_RIGHT)))
                {
                    switch(ui_state.menu_selected)
                    {
                        case G_ENABLED:
                            if(state.settings.gps_enabled)
                                state.settings.gps_enabled = 0;
                            else
                                state.settings.gps_enabled = 1;
                            vp_announceSettingsOnOffToggle(&currentLanguage->gpsEnabled,
                                                           queueFlags,
                                                           state.settings.gps_enabled);
                            break;
#ifdef CONFIG_RTC
                        case G_SET_TIME:
                            state.settings.gpsSetTime = !state.settings.gpsSetTime;
                            vp_announceSettingsOnOffToggle(&currentLanguage->gpsSetTime,
                                                           queueFlags,
                                                           state.settings.gpsSetTime);
                            break;
                        case G_TIMEZONE:
                            if(msg.keys & KEY_LEFT || msg.keys & KEY_DOWN ||
                               msg.keys & KNOB_LEFT)
                                state.settings.utc_timezone -= 1;
                            else if(msg.keys & KEY_RIGHT || msg.keys & KEY_UP ||
                                    msg.keys & KNOB_RIGHT)
                                state.settings.utc_timezone += 1;
                            vp_announceTimeZone(state.settings.utc_timezone, queueFlags);
                            break;
#endif
                        default:
                            state.ui_screen = SETTINGS_GPS;
                    }
                }
                else if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(settings_gps_num);
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(settings_gps_num);
                else if(msg.keys & KEY_ENTER)
                {
                    if(!ui_state.edit_mode
                       && (ui_state.menu_selected == G_ENABLED
#ifdef CONFIG_RTC
                           || ui_state.menu_selected == G_SET_TIME
#endif
                          ))
                    {
                        if(ui_state.menu_selected == G_ENABLED)
                        {
                            state.settings.gps_enabled =
                                state.settings.gps_enabled ? 0 : 1;
                            vp_announceSettingsOnOffToggle(&currentLanguage->gpsEnabled,
                                                           queueFlags,
                                                           state.settings.gps_enabled);
                        }
#ifdef CONFIG_RTC
                        else
                        {
                            state.settings.gpsSetTime = !state.settings.gpsSetTime;
                            vp_announceSettingsOnOffToggle(&currentLanguage->gpsSetTime,
                                                           queueFlags,
                                                           state.settings.gpsSetTime);
                        }
#endif
                    }
                    else
                    {
                        ui_state.edit_mode = !ui_state.edit_mode;
                    }
                }
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_SETTINGS);
                break;
#endif
            // Radio, Repeater and Scan settings
            case SETTINGS_RADIO:
            case SETTINGS_REPEATER:
#ifdef CONFIG_SCAN
            case SETTINGS_SCAN:
#endif
            {
                uint8_t item = _ui_radioItemAt(state.ui_screen,
                                               ui_state.menu_selected);
                // If the entry is selected with enter we are in edit_mode
                if (ui_state.edit_mode)
                {
                    switch(item)
                    {
                        case R_OFFSET:
                            // Handle offset frequency input
#if defined(CONFIG_UI_NO_KEYBOARD)
                            if(msg.long_press && msg.keys & KEY_ENTER)
                            {
                                // Long press on CONFIG_UI_NO_KEYBOARD causes digits to advance by one
                                ui_state.new_offset /= 10;
#else
                            if(msg.keys & KEY_ENTER)
                            {
#endif
                                // Apply new offset, in the direction in use, if
                                // it is within the hardware limits of the radio
                                int64_t new_freq = state.channel.rx_frequency;
                                if (state.channel.tx_frequency
                                    < state.channel.rx_frequency)
                                    new_freq -= ui_state.new_offset;
                                else
                                    new_freq += ui_state.new_offset;
                                if (airband_isAm(state.channel.rx_frequency))
                                {
                                    ui_toast("Airband RX only", 1500,
                                             UI_TOAST_WARN);
                                    ui_state.edit_mode = false;
                                }
                                else if ((new_freq >= 0)
                                         && (new_freq <= UINT32_MAX)
                                         && _ui_freq_check_limits((freq_t)new_freq))
                                {
                                    state.channel.tx_frequency =
                                        (freq_t)new_freq;
                                    *sync_rtx = true;
                                    vp_queueStringTableEntry(&currentLanguage->offset);
                                    vp_queueFrequency(ui_state.new_offset);
                                    ui_state.edit_mode = false;
                                }
                                else
                                {
                                    ui_toast("Offset out of band", 1500,
                                             UI_TOAST_WARN);
                                    ui_state.edit_mode = false;
                                }
                            }
                            else
                            if(msg.keys & KEY_ESC)
                            {
                                // Announce old frequency offset
                                vp_queueStringTableEntry(&currentLanguage->offset);
                                vp_queueFrequency((int32_t)state.channel.tx_frequency - (int32_t)state.channel.rx_frequency);
                            }
                            else if(msg.keys & KEY_UP || msg.keys & KEY_DOWN ||
                                    msg.keys & KEY_LEFT || msg.keys & KEY_RIGHT)
                            {
                                _ui_numberInputDel(&ui_state.new_offset);
                            }
#if defined(CONFIG_UI_NO_KEYBOARD)
                            else if(msg.keys & KNOB_LEFT || msg.keys & KNOB_RIGHT || msg.keys & KEY_ENTER)
#else
                            else if(input_isNumberPressed(msg))
#endif
                            {
                                _ui_numberInputKeypad(&ui_state.new_offset, msg);
                                ui_state.input_position += 1;
                            }
#ifndef CONFIG_TORCH
                            else if (msg.long_press && (msg.keys & KEY_F1) && (state.settings.vpLevel > vpBeep))
                            {
                                vp_queueFrequency(ui_state.new_offset);
                                f1Handled=true;
                            }
#endif
                            break;
                        case R_DIRECTION:
                            if(msg.keys & KEY_UP || msg.keys & KEY_DOWN ||
                               msg.keys & KEY_LEFT || msg.keys & KEY_RIGHT ||
                               msg.keys & KNOB_LEFT || msg.keys & KNOB_RIGHT)
                            {
                                // Invert frequency offset direction with band guard
                                int64_t diff = (int64_t)state.channel.tx_frequency
                                             - (int64_t)state.channel.rx_frequency;
                                int64_t cand = (int64_t)state.channel.rx_frequency - diff;
                                if((cand >= 0) && _ui_freq_check_limits((freq_t)cand))
                                {
                                    state.channel.tx_frequency = (freq_t)cand;
                                    *sync_rtx = true;
                                }
                                else
                                {
                                    ui_toast("Offset out of band", 1500,
                                             UI_TOAST_WARN);
                                }
                            }
                            break;
                        case R_STEP:
                            if (msg.keys & KEY_UP || msg.keys & KEY_RIGHT || msg.keys & KNOB_RIGHT)
                            {
                                // Cycle over the available frequency steps
                                state.step_index++;
                                state.step_index %= n_freq_steps;
                                state.settings.stepIndex =
                                    (uint8_t)(state.step_index + 1u);
                            }
                            else if(msg.keys & KEY_DOWN || msg.keys & KEY_LEFT || msg.keys & KNOB_LEFT)
                            {
                                state.step_index += n_freq_steps;
                                state.step_index--;
                                state.step_index %= n_freq_steps;
                                state.settings.stepIndex =
                                    (uint8_t)(state.step_index + 1u);
                            }
                            break;
                        default:
                            if(msg.keys & (KEY_UP | KEY_DOWN | KEY_LEFT |
                                           KEY_RIGHT | KNOB_LEFT | KNOB_RIGHT))
                            {
                                int step = (msg.keys & (KEY_UP | KEY_RIGHT |
                                                        KNOB_RIGHT)) ? 1 : -1;
                                _ui_changeRadioSetting(item, step);
                                *sync_rtx = true;
                            }
                    }
                    // If ENTER or ESC are pressed, exit edit mode, R_OFFSET is managed separately
                    if((item != R_OFFSET && msg.keys & KEY_ENTER) || msg.keys & KEY_ESC)
                        ui_state.edit_mode = false;
                }
                else if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(_ui_radioRows(state.ui_screen));
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(_ui_radioRows(state.ui_screen));
                else if(msg.keys & KEY_ENTER) {
                    if((item == R_STARTUP_SND) || (item == R_KEY_BEEP)
#ifdef CONFIG_SCAN
                       || (item == R_SCAN_MODES)
#endif
                      )
                    {
                        _ui_changeRadioSetting(item, 1);
                        *sync_rtx = true;
                    }
                    else
                    {
                        ui_state.edit_mode = true;
                        // If we are entering R_OFFSET clear temp offset
                        if (item == R_OFFSET)
                            ui_state.new_offset = 0;
                        // Reset input position
                        ui_state.input_position = 0;
                    }
                }
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_SETTINGS);
                break;
            }
#ifdef CONFIG_M17
            // M17 Settings
            case SETTINGS_M17:
                if(ui_state.edit_mode)
                {
                    switch (ui_state.menu_selected)
                    {
                        case M17_CALLSIGN:
                            // Handle text input for M17 callsign
                            if(msg.keys & KEY_ENTER)
                            {
                                _ui_textInputConfirm(ui_state.new_callsign);
                                // Save selected callsign and disable input mode
                                strncpy(state.settings.callsign, ui_state.new_callsign, 10);
                                ui_state.edit_mode = false;
                                vp_announceBuffer(&currentLanguage->callsign,
                                                  false, true, state.settings.callsign);
                            }
                            else if(msg.keys & KEY_ESC)
                            {
                                // Discard selected callsign and disable input mode
                                ui_state.edit_mode = false;
                                vp_announceBuffer(&currentLanguage->callsign,
                                                  false, true, state.settings.callsign);
                            }
                            else if(msg.keys & KEY_UP || msg.keys & KEY_DOWN ||
                                     msg.keys & KEY_LEFT || msg.keys & KEY_RIGHT)
                            {
                                _ui_textInputDel(ui_state.new_callsign);
                            }
                            else if(input_isCharPressed(msg))
                            {
                                _ui_textInputKeypad(ui_state.new_callsign, 9, msg, true);
                            }
#ifndef CONFIG_TORCH
                            else if (msg.long_press && (msg.keys & KEY_F1) && (state.settings.vpLevel > vpBeep))
                            {
                                vp_announceBuffer(&currentLanguage->callsign,
                                                  true, true, ui_state.new_callsign);
                                f1Handled=true;
                            }
#endif
                            break;
                        case M17_METATEXT:
                            // Handle text input for the M17 meta text
                            if(msg.keys & KEY_ENTER)
                            {
                                _ui_textInputConfirm(ui_state.new_meta_text);
                                // Save selected message and disable input mode
                                strncpy(state.settings.M17_meta_text, ui_state.new_meta_text, 52);
                                ui_state.edit_meta_text = false;
                                ui_state.edit_mode = false;
                                vp_announceBuffer(&currentLanguage->metaText,
                                                  false, true, state.settings.M17_meta_text);
                            }
                            else if(msg.keys & KEY_ESC)
                            {
                                // Discard selected message and disable input mode
                                ui_state.edit_meta_text = false;
                                ui_state.edit_mode = false;
                                vp_announceBuffer(&currentLanguage->metaText,
                                                  false, true, state.settings.M17_meta_text);
                            }
                            else if(msg.keys & KEY_UP || msg.keys & KEY_DOWN ||
                                     msg.keys & KEY_LEFT || msg.keys & KEY_RIGHT)
                            {
                                _ui_textInputDel(ui_state.new_meta_text);
                            }
                            else if(input_isCharPressed(msg))
                            {
                                _ui_textInputKeypad(ui_state.new_meta_text, 52, msg, false);
                            }
#ifndef CONFIG_TORCH
                            else if (msg.long_press && (msg.keys & KEY_F1) && (state.settings.vpLevel > vpBeep))
                            {
                                vp_announceBuffer(&currentLanguage->metaText,
                                                  true, true, ui_state.new_meta_text);
                                f1Handled=true;
                            }
#endif
                            break;
                        case M17_CAN:
                            if(msg.keys & KEY_DOWN || msg.keys & KNOB_LEFT)
                                _ui_changeM17Can(-1);
                            else if(msg.keys & KEY_UP || msg.keys & KNOB_RIGHT)
                                _ui_changeM17Can(+1);
                            else if(msg.keys & KEY_ENTER)
                                ui_state.edit_mode = !ui_state.edit_mode;
                            else if(msg.keys & KEY_ESC)
                                ui_state.edit_mode = false;
                            break;
                        case M17_CAN_RX:
                            if(msg.keys & KEY_LEFT || msg.keys & KEY_RIGHT ||
                                (ui_state.edit_mode &&
                                 (msg.keys & KEY_DOWN || msg.keys & KNOB_LEFT ||
                                  msg.keys & KEY_UP || msg.keys & KNOB_RIGHT)))
                            {
                                state.settings.m17_can_rx =
                                    !state.settings.m17_can_rx;
                            }
                            else if(msg.keys & KEY_ENTER)
                                ui_state.edit_mode = !ui_state.edit_mode;
                            else if(msg.keys & KEY_ESC)
                                ui_state.edit_mode = false;
                            break;
#ifdef CONFIG_TETRA_CALLREC
                        case M17_SAVE_CALLS:
                            if(msg.keys & KEY_LEFT || msg.keys & KEY_RIGHT ||
                                (ui_state.edit_mode &&
                                 (msg.keys & KEY_DOWN || msg.keys & KNOB_LEFT ||
                                  msg.keys & KEY_UP || msg.keys & KNOB_RIGHT)))
                                _ui_toggleSaveMode(OPMODE_M17);
                            else if(msg.keys & KEY_ENTER)
                                ui_state.edit_mode = !ui_state.edit_mode;
                            else if(msg.keys & KEY_ESC)
                                ui_state.edit_mode = false;
#endif
                    }
                }
                else
                {
                    if(msg.keys & KEY_ENTER)
                    {
                        if(ui_state.menu_selected == M17_CAN_RX)
                        {
                            state.settings.m17_can_rx = !state.settings.m17_can_rx;
                            *sync_rtx = true;
                        }
#ifdef CONFIG_TETRA_CALLREC
                        else if(ui_state.menu_selected == M17_SAVE_CALLS)
                        {
                            _ui_toggleSaveMode(OPMODE_M17);
                        }
#endif
                        else
                        {
                            // Enable edit mode
                            ui_state.edit_mode = true;

                            // If callsign input, reset text input variables
                            if(ui_state.menu_selected == M17_CALLSIGN)
                            {
                                _ui_textInputReset(ui_state.new_callsign,
                                        sizeof(ui_state.new_callsign));
                                vp_announceBuffer(&currentLanguage->callsign,
                                                true, true, ui_state.new_callsign);
                            }
                            // If message input, reset text input variables
                            if(ui_state.menu_selected == M17_METATEXT)
                            {
                                ui_state.edit_meta_text = true;
                                _ui_textInputReset(ui_state.new_meta_text,
                                        sizeof(ui_state.new_meta_text));
                                vp_announceBuffer(&currentLanguage->metaText,
                                                true, true, ui_state.new_meta_text);
                            }
                        }
                    }
                    else if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                        _ui_menuUp(settings_m17_num);
                    else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                        _ui_menuDown(settings_m17_num);
                    else if((msg.keys & KEY_RIGHT) && (ui_state.menu_selected == M17_CAN))
                            _ui_changeM17Can(+1);
                    else if((msg.keys & KEY_LEFT)  && (ui_state.menu_selected == M17_CAN))
                            _ui_changeM17Can(-1);
                    else if(msg.keys & KEY_ESC)
                    {
                        *sync_rtx = true;
                        _ui_menuBack(MENU_SETTINGS);
                    }
                }
                break;
#endif
            // FM settings: Enter, then Up / Down change the value
            case SETTINGS_FM:
                if(ui_state.edit_mode &&
                   (msg.keys & (KEY_UP | KEY_DOWN | KNOB_LEFT | KNOB_RIGHT |
                                KEY_LEFT | KEY_RIGHT)))
                {
                    if(_ui_fmSettingNeedsFmMode(ui_state.menu_selected)
                       && (state.channel.mode != OPMODE_FM))
                    {
                        ui_state.edit_mode = false;
                        ui_toast("FM mode only", 1500, UI_TOAST_WARN);
                    }
                    else
                    {
                        int step = (msg.keys & (KEY_UP | KNOB_RIGHT | KEY_RIGHT))
                                 ? 1 : -1;
                        _ui_changeFmSetting(ui_state.menu_selected, step);
                        *sync_rtx = true;
                    }
                }
                else if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(settings_fm_num);
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(settings_fm_num);
                else if((msg.keys & KEY_ENTER) && !ui_state.edit_mode
                        && ((ui_state.menu_selected == FM_TX_TONE)
                            || (ui_state.menu_selected == FM_RX_TONE)
                            || (ui_state.menu_selected == FM_TSQ)))
                    _ui_tonePickOpen(ui_state.menu_selected == FM_TX_TONE,
                                     ui_state.menu_selected == FM_TSQ);
                else if((msg.keys & KEY_ENTER) && !ui_state.edit_mode
                        && (ui_state.menu_selected == FM_WIDTH)
                        && (state.channel.mode != OPMODE_FM))
                    ui_toast("FM mode only", 1500, UI_TOAST_WARN);
                else if((msg.keys & KEY_ENTER) && !ui_state.edit_mode
                        && (false
#ifdef CONFIG_DTMF
                            || (ui_state.menu_selected == FM_TX_HASH)
#endif
#ifdef CONFIG_TETRA_CALLREC
                            || (ui_state.menu_selected == FM_SAVE_CALLS)
#endif
                           ))
                {
                    _ui_changeFmSetting(ui_state.menu_selected, 1);
                    *sync_rtx = true;
                }
                else if(msg.keys & KEY_ENTER)
                    ui_state.edit_mode = !ui_state.edit_mode;
                else if(msg.keys & KEY_ESC)
                {
                    if(ui_state.edit_mode)
                        ui_state.edit_mode = false;
                    else
                        _ui_menuBack(MENU_SETTINGS);
                }
                break;

            case TONE_PICK:
                _ui_tonePickKey(msg, sync_rtx);
                break;

            #ifdef CONFIG_BCAST_FM
            case BCAST_FM:
                _ui_bcastKey(msg);
                break;
            #endif

            case SETTINGS_ACCESSIBILITY:
                if(msg.keys & KEY_LEFT || (ui_state.edit_mode &&
                   (msg.keys & KEY_DOWN || msg.keys & KNOB_LEFT)))
                {
                    switch(ui_state.menu_selected)
                    {
                        case A_MACRO_LATCH:
                            _ui_changeMacroLatch(false);
                            break;
                        case A_LEVEL:
                            _ui_changeVoiceLevel(-1);
                            break;
                        case A_PHONETIC:
                            _ui_changePhoneticSpell(false);
                            break;
                        default:
                            state.ui_screen = SETTINGS_ACCESSIBILITY;
                    }
                }
                else if(msg.keys & KEY_RIGHT || (ui_state.edit_mode &&
                        (msg.keys & KEY_UP || msg.keys & KNOB_RIGHT)))
                {
                    switch(ui_state.menu_selected)
                    {
                        case A_MACRO_LATCH:
                            _ui_changeMacroLatch(true);
                            break;
                        case A_LEVEL:
                            _ui_changeVoiceLevel(1);
                            break;
                        case A_PHONETIC:
                            _ui_changePhoneticSpell(true);
                            break;
                        default:
                            state.ui_screen = SETTINGS_ACCESSIBILITY;
                    }
                }
                else if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(settings_accessibility_num);
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(settings_accessibility_num);
                else if(msg.keys & KEY_ENTER)
                {
                    if(!ui_state.edit_mode
                       && (ui_state.menu_selected == A_MACRO_LATCH))
                        _ui_changeMacroLatch(!state.settings.macroMenuLatch);
                    else if(!ui_state.edit_mode
                            && (ui_state.menu_selected == A_PHONETIC))
                        _ui_changePhoneticSpell(!state.settings.vpPhoneticSpell);
                    else
                        ui_state.edit_mode = !ui_state.edit_mode;
                }
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_SETTINGS);
                break;
#ifdef CONFIG_TETRA
            // TETRA settings: Enter toggles booleans or clears ignored, else edit
            case SETTINGS_TETRA:
                if(ui_state.edit_mode &&
                   (msg.keys & (KEY_UP | KEY_DOWN | KNOB_LEFT | KNOB_RIGHT |
                                KEY_LEFT | KEY_RIGHT)))
                {
                    bool on = (msg.keys & (KEY_UP | KNOB_RIGHT | KEY_RIGHT)) != 0;
                    _ui_changeTetraSetting(ui_state.menu_selected, on);
                }
                else if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(settings_tetra_num);
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(settings_tetra_num);
                else if(msg.keys & KEY_ENTER)
                {
                    if(!ui_state.edit_mode)
                    {
                        switch(ui_state.menu_selected)
                        {
                            case T_FOLLOW:
                                _ui_changeTetraSetting(T_FOLLOW,
                                    state.settings.tetraFollowOff != 0);
                                break;
                            case T_JOIN:
                                _ui_changeTetraSetting(T_JOIN,
                                    state.settings.tetraJoinOff != 0);
                                break;
                            case T_ROAM:
                                _ui_changeTetraSetting(T_ROAM,
                                    state.settings.tetraRoamOff != 0);
                                break;
                            case T_ALARM_BEEP:
                                _ui_changeTetraSetting(T_ALARM_BEEP,
                                    state.settings.tetraAlarmOff != 0);
                                break;
                            case T_KEEP_FILTER:
                                _ui_changeTetraSetting(T_KEEP_FILTER,
                                    state.settings.tetraFilterReset != 0);
                                break;
                            case T_LAST_CALL:
                                _ui_changeTetraSetting(T_LAST_CALL,
                                    state.settings.tetraLastCallOff != 0);
                                break;
#ifdef CONFIG_TETRA_AFC
                            case T_AFC:
                                _ui_changeTetraSetting(T_AFC,
                                    state.settings.tetraAfcOff != 0);
                                break;
#endif
                            case T_CLEAR_IGNORED:
                                _ui_changeTetraSetting(T_CLEAR_IGNORED, true);
                                break;
                            default:
                                ui_state.edit_mode = true;
                                break;
                        }
                    }
                    else
                        ui_state.edit_mode = false;
                }
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_SETTINGS);
                break;
#endif
#ifdef CONFIG_DMR_RX
            // DMR settings: Enter toggles booleans directly, else Up/Down edit
            case SETTINGS_DMR:
                if(ui_state.edit_mode &&
                   (msg.keys & (KEY_UP | KEY_DOWN | KNOB_LEFT | KNOB_RIGHT |
                                KEY_LEFT | KEY_RIGHT)))
                {
                    int step = (msg.keys & (KEY_UP | KNOB_RIGHT | KEY_RIGHT))
                             ? 1 : -1;
                    _ui_changeDmrSetting(ui_state.menu_selected, step);
                    *sync_rtx = true;
                }
                else if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(settings_dmr_num);
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(settings_dmr_num);
                else if(msg.keys & KEY_ENTER)
                {
                    if(!ui_state.edit_mode
                       && ((ui_state.menu_selected == DMR_TG_FILTER)
                           || (ui_state.menu_selected == DMR_HIDE_ENC)
#ifdef CONFIG_DMR_TX
                           || (ui_state.menu_selected == DMR_TX_CC_FOLLOW)
#endif
#ifdef CONFIG_TETRA_CALLREC
                           || (ui_state.menu_selected == DMR_SAVE_CALLS)
#endif
                          ))
                    {
                        _ui_changeDmrSetting(ui_state.menu_selected, 1);
                        *sync_rtx = true;
                    }
                    else
                        ui_state.edit_mode = !ui_state.edit_mode;
                }
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_SETTINGS);
                break;
#endif
#ifdef CONFIG_NXDN_RX
            // NXDN settings: Enter toggles booleans directly, else Up/Down edit
            case SETTINGS_NXDN:
                if(ui_state.edit_mode &&
                   (msg.keys & (KEY_UP | KEY_DOWN | KNOB_LEFT | KNOB_RIGHT |
                                KEY_LEFT | KEY_RIGHT)))
                {
                    int step = (msg.keys & (KEY_UP | KNOB_RIGHT | KEY_RIGHT))
                             ? 1 : -1;
                    _ui_changeNxdnSetting(ui_state.menu_selected, step);
                    *sync_rtx = true;
                }
                else if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(settings_nxdn_num);
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(settings_nxdn_num);
                else if(msg.keys & KEY_ENTER)
                {
                    if(!ui_state.edit_mode
                       && ((ui_state.menu_selected == NXDN_FOLLOW)
                           || (ui_state.menu_selected == NXDN_ENCRYPTED)
#ifdef CONFIG_TETRA_CALLREC
                           || (ui_state.menu_selected == NXDN_SAVE_CALLS)
#endif
                          ))
                    {
                        _ui_changeNxdnSetting(ui_state.menu_selected, 1);
                        *sync_rtx = true;
                    }
                    else
                        ui_state.edit_mode = !ui_state.edit_mode;
                }
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_SETTINGS);
                break;
#endif
#ifdef CONFIG_P25
            // P25 settings: Enter toggles booleans / clears lockouts, or
            // edits multi-valued items
            case SETTINGS_P25:
                if(ui_state.edit_mode &&
                   (msg.keys & (KEY_UP | KEY_DOWN | KNOB_LEFT | KNOB_RIGHT |
                                KEY_LEFT | KEY_RIGHT)))
                {
                    int step = (msg.keys & (KEY_UP | KNOB_RIGHT | KEY_RIGHT))
                             ? 1 : -1;
                    _ui_changeP25Setting(ui_state.menu_selected, step);
                    *sync_rtx = true;
                }
                else if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(settings_p25_num);
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(settings_p25_num);
                else if(msg.keys & KEY_ENTER)
                {
                    if(!ui_state.edit_mode
                       && ((ui_state.menu_selected == P25_S_FOLLOW)
                           || (ui_state.menu_selected == P25_S_ENC)
                           || (ui_state.menu_selected == P25_S_TG_LIST)
                           || (ui_state.menu_selected == P25_S_CLEAR_LO)
                           || (ui_state.menu_selected == P25_S_EMERG)
                           || (ui_state.menu_selected == P25_S_PRIV)))
                    {
                        _ui_changeP25Setting(ui_state.menu_selected, 1);
                        *sync_rtx = true;
                    }
                    else
                        ui_state.edit_mode = !ui_state.edit_mode;
                }
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_SETTINGS);
                break;
#endif
#ifdef CONFIG_YSF_TX
            // YSF settings: keypad text input for Callsign and Radio ID.
            case SETTINGS_YSF:
                if(ui_state.edit_mode &&
                   (ui_state.menu_selected == S_YSF_CALLSIGN ||
                    ui_state.menu_selected == S_YSF_RADIO_ID))
                {
                    uint8_t maxLen =
                        (ui_state.menu_selected == S_YSF_CALLSIGN) ? 9 : 5;
                    if(msg.keys & KEY_ENTER)
                    {
                        _ui_textInputConfirm(ui_state.new_callsign);
                        if(strcmp(ui_state.new_callsign, "_") == 0)
                            ui_state.new_callsign[0] = '\0';
                        if(ui_state.new_callsign[0] != '\0')
                        {
                            if(ui_state.menu_selected == S_YSF_CALLSIGN)
                            {
                                strncpy(state.settings.callsign,
                                        ui_state.new_callsign,
                                        sizeof(state.settings.callsign) - 1);
                                state.settings.callsign[sizeof(state.settings.callsign) - 1] = '\0';
                            }
                            else
                            {
                                strncpy(state.settings.ysfRadioId,
                                        ui_state.new_callsign,
                                        sizeof(state.settings.ysfRadioId) - 1);
                                state.settings.ysfRadioId[sizeof(state.settings.ysfRadioId) - 1] = '\0';
                            }
                        }
                        ui_state.edit_mode = false;
                        *sync_rtx = true;
                    }
                    else if(msg.keys & KEY_ESC)
                    {
                        ui_state.edit_mode = false;
                    }
                    else if(msg.keys & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT))
                    {
                        _ui_textInputDel(ui_state.new_callsign);
                    }
                    else if(input_isCharPressed(msg))
                    {
                        _ui_textInputKeypad(ui_state.new_callsign, maxLen,
                                            msg, true);
                    }
                    break;
                }
                if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(settings_ysf_num);
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(settings_ysf_num);
                else if(msg.keys & KEY_ENTER)
                {
                    ui_state.edit_mode = !ui_state.edit_mode;
                    if(ui_state.edit_mode &&
                       (ui_state.menu_selected == S_YSF_CALLSIGN ||
                        ui_state.menu_selected == S_YSF_RADIO_ID))
                    {
                        _ui_textInputReset(ui_state.new_callsign,
                                           sizeof(ui_state.new_callsign));
                    }
                }
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_SETTINGS);
                break;
#endif
#ifdef CONFIG_DSTAR
            // D-STAR settings: Callsign, Hotspot, UR, RPT1, RPT2, TX text
            case SETTINGS_DSTAR:
#ifdef CONFIG_DSTAR_TX
                if(ui_state.edit_mode && (ui_state.menu_selected == S_DSTAR_TEXT))
                {
                    if(msg.keys & KEY_ENTER)
                    {
                        _ui_textInputConfirm(ui_state.new_meta_text);
                        if(strcmp(ui_state.new_meta_text, "_") == 0)
                            ui_state.new_meta_text[0] = '\0';
                        snprintf(state.settings.M17_meta_text,
                                 sizeof(state.settings.M17_meta_text), "%s",
                                 ui_state.new_meta_text);
                        ui_state.edit_meta_text = false;
                        ui_state.edit_mode = false;
                        *sync_rtx = true;
                    }
                    else if(msg.keys & KEY_ESC)
                    {
                        ui_state.edit_meta_text = false;
                        ui_state.edit_mode = false;
                    }
                    else if(msg.keys & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT))
                        _ui_textInputDel(ui_state.new_meta_text);
                    else if(input_isCharPressed(msg))
                        _ui_textInputKeypad(ui_state.new_meta_text, 52, msg,
                                            false);
                    break;
                }
                if(ui_state.edit_mode &&
                   (ui_state.menu_selected == S_DSTAR_CALLSIGN ||
                    ui_state.menu_selected == S_DSTAR_UR ||
                    ui_state.menu_selected == S_DSTAR_RPT1 ||
                    ui_state.menu_selected == S_DSTAR_RPT2))
                {
                    uint8_t maxLen =
                        (ui_state.menu_selected == S_DSTAR_CALLSIGN) ? 9 : 8;
                    if(msg.keys & KEY_ENTER)
                    {
                        _ui_textInputConfirm(ui_state.new_callsign);
                        if(strcmp(ui_state.new_callsign, "_") == 0)
                            ui_state.new_callsign[0] = '\0';
                        if(ui_state.menu_selected == S_DSTAR_CALLSIGN)
                        {
                            snprintf(state.settings.callsign,
                                     sizeof(state.settings.callsign), "%s",
                                     ui_state.new_callsign);
                        }
                        else if(ui_state.menu_selected == S_DSTAR_UR)
                        {
                            if(ui_state.new_callsign[0] == '\0')
                                snprintf(state.settings.dstarTxUr,
                                         sizeof(state.settings.dstarTxUr),
                                         "CQCQCQ");
                            else
                                snprintf(state.settings.dstarTxUr,
                                         sizeof(state.settings.dstarTxUr), "%.8s",
                                         ui_state.new_callsign);
                        }
                        else if(ui_state.menu_selected == S_DSTAR_RPT1)
                        {
                            if(ui_state.new_callsign[0] == '\0')
                                state.settings.dstarTxRpt1[0] = '\0';
                            else
                                dstarTx_formatRpt(ui_state.new_callsign,
                                                  state.settings.dstarTxRpt1);
                        }
                        else
                        {
                            if(ui_state.new_callsign[0] == '\0')
                                state.settings.dstarTxRpt2[0] = '\0';
                            else
                                dstarTx_formatRpt(ui_state.new_callsign,
                                                  state.settings.dstarTxRpt2);
                        }
                        ui_state.edit_mode = false;
                        *sync_rtx = true;
                    }
                    else if(msg.keys & KEY_ESC)
                    {
                        ui_state.edit_mode = false;
                    }
                    else if(msg.keys & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT))
                    {
                        _ui_textInputDel(ui_state.new_callsign);
                    }
                    else if(input_isCharPressed(msg))
                    {
                        _ui_textInputKeypad(ui_state.new_callsign, maxLen,
                                            msg, true);
                    }
                    break;
                }
#endif
                if(msg.keys & KEY_UP || msg.keys & KNOB_LEFT)
                    _ui_menuUp(settings_dstar_num);
                else if(msg.keys & KEY_DOWN || msg.keys & KNOB_RIGHT)
                    _ui_menuDown(settings_dstar_num);
                else if(msg.keys & KEY_ENTER)
                {
#ifdef CONFIG_DSTAR_TX
                    if(ui_state.menu_selected == S_DSTAR_HOTSPOT)
                    {
                        _ui_dstarApplyHotspot();
                        *sync_rtx = true;
                    }
                    else if(ui_state.menu_selected == S_DSTAR_TEXT)
                    {
                        ui_state.edit_mode = true;
                        ui_state.edit_meta_text = true;
                        _ui_textInputReset(ui_state.new_meta_text,
                                           sizeof(ui_state.new_meta_text));
                    }
                    else if(ui_state.menu_selected == S_DSTAR_CALLSIGN ||
                            ui_state.menu_selected == S_DSTAR_UR ||
                            ui_state.menu_selected == S_DSTAR_RPT1 ||
                            ui_state.menu_selected == S_DSTAR_RPT2)
                    {
                        ui_state.edit_mode = true;
                        _ui_textInputReset(ui_state.new_callsign,
                                           sizeof(ui_state.new_callsign));
                    }
#endif
                }
                else if(msg.keys & KEY_ESC)
                    _ui_menuBack(MENU_SETTINGS);
                break;
#endif
            case SETTINGS_RESET2DEFAULTS:
                if(! ui_state.edit_mode){
                    //require a confirmation ENTER, then another
                    //edit_mode is slightly misused to allow for this
                    if(msg.keys & KEY_ENTER)
                    {
                        ui_state.edit_mode = true;
                    }
                    else if(msg.keys & KEY_ESC)
                    {
                        _ui_menuBack(MENU_SETTINGS);
                    }
                } else {
                    if(msg.keys & KEY_ENTER)
                    {
                        ui_state.edit_mode = false;
                        state_resetSettingsAndVfo();
                        state.vfo_channel = state.channel;
                        state.bank_enabled = false;
                        state.reverse = false;
                        state.channel_index = 0;
                        state.channel_number = 0;
                        state.step_index =
                            ((state.settings.stepIndex > 0)
                             && ((size_t)(state.settings.stepIndex - 1u)
                                 < n_freq_steps))
                                ? (uint8_t)(state.settings.stepIndex - 1u)
                                : 4;
                        ui_state.last_main_state = MAIN_VFO;
#ifdef CONFIG_CHEDITS
                        editedIndex = -1;
#endif
#ifdef UI_MEMORY_BY_MODE
                        _ui_memoryIndicesInvalidate();
                        _ui_vfoModeCacheReset();
#endif
                        display_setBacklightLevel(state.settings.brightness);
#ifdef CONFIG_TETRA
                        _ui_tetraApplySettings();
#endif
#ifdef CONFIG_DMR_RX
                        _ui_dmrApplySettings();
#endif
#ifdef CONFIG_NXDN_RX
                        _ui_nxdnApplySettings();
#endif
#ifdef CONFIG_P25
                        _ui_p25ApplySettings();
#endif
#ifdef CONFIG_YSF
                        _ui_ysfApplySettings();
#endif
#ifdef CONFIG_APRS
                        aprs_setFrequency(state.settings.aprsFreq);
                        aprs_setMyCall(state.settings.callsign,
                                       state.settings.aprsSsid);
                        aprs_setPath(state.settings.aprsPath);
#endif
#ifdef CONFIG_NVM_SAVE_ON_CHANGE
                        state_requestQuickSave();
#endif
                        *sync_rtx = true;
                        _ui_menuBack(MENU_SETTINGS);
                    }
                    else if(msg.keys & KEY_ESC)
                    {
                        ui_state.edit_mode = false;
                        _ui_menuBack(MENU_SETTINGS);
                    }
                }
                break;
        }

        // Enable Tx only if in MAIN_VFO or MAIN_MEM states
        bool inMemOrVfo = (state.ui_screen == MAIN_VFO) || (state.ui_screen == MAIN_MEM);
        #ifdef CONFIG_BCAST_FM
        // The FM channel stays in use behind the broadcast radio
        inMemOrVfo = inMemOrVfo || (state.ui_screen == BCAST_FM);
        #endif
        if ((macro_menu == true) || ((inMemOrVfo == false) && (state.txDisable == false)))
        {
            state.txDisable = true;
            *sync_rtx = true;
        }
#ifndef CONFIG_TORCH
        if (!f1Handled && (msg.keys & KEY_F1) && (state.settings.vpLevel > vpBeep))
        {
            vp_replayLastPrompt();
        }
        else
#endif
        if ((priorUIScreen!=state.ui_screen) && state.settings.vpLevel > vpLow)
        {
            // When we switch to VFO or Channel screen, we need to announce it.
            // Likewise for information screens.
            // All other cases are handled as needed.
            vp_announceScreen(state.ui_screen);
        }
        (void)f1Handled;
        // generic beep for any keydown if beep is enabled.
        // At vp levels higher than beep, keys will generate voice so no need
        // to beep or you'll get an unwanted click.
        if ((msg.keys &0xffff) && (state.settings.vpLevel == vpBeep))
            vp_beep(BEEP_KEY_GENERIC, SHORT_BEEP);
        // If we exit and re-enter the same menu, we want to ensure it speaks.
        if (msg.keys & KEY_ESC)
            _ui_reset_menu_anouncement_tracking();
    }
    else if(event.type == EVENT_STATUS)
    {
        uint8_t ref = rtx_takeTxRefuse();
        switch(ref)
        {
            case TX_REFUSE_REPEATER:
                ui_toast("Repeater: RX only", 2000, UI_TOAST_ERR);
                break;
            case TX_REFUSE_NO_ID:
                ui_toast("Set Radio ID", 2000, UI_TOAST_WARN);
                break;
            case TX_REFUSE_NO_CALL:
                ui_toast("Set callsign", 2000, UI_TOAST_WARN);
                break;
            case TX_REFUSE_BUSY:
                ui_toast("Channel busy", 2000, UI_TOAST_WARN);
                break;
            case TX_REFUSE_TOT:
                ui_toast("TX time-out", 2500, UI_TOAST_ERR);
                break;
            case TX_REFUSE_TRUNKED:
                ui_toast("Trunked: RX only", 2000, UI_TOAST_ERR);
                break;
            case TX_REFUSE_RX_ONLY:
                ui_toast("RX only", 2000, UI_TOAST_WARN);
                break;
            case TX_REFUSE_BAND:
                ui_toast("Out of TX band", 2000, UI_TOAST_ERR);
                break;
            case TX_REFUSE_LOW_BAT:
                ui_toast("Low battery", 2500, UI_TOAST_ERR);
                break;
            case TX_REFUSE_CODEC:
                ui_toast("M17: codec err", 2500, UI_TOAST_ERR);
                break;
            case TX_REFUSE_POWER:
                ui_toast("Invalid TX power", 2500, UI_TOAST_ERR);
                break;
            case TX_REFUSE_HW:
                ui_toast("TX hardware error", 2500, UI_TOAST_ERR);
                break;
            default:
                break;
        }
#ifdef CONFIG_TETRA
        tetraIds_userTask();
#endif
#ifdef CONFIG_SCAN
        _ui_scanTick(now, sync_rtx);
        _ui_rscanTick(now, sync_rtx);
#endif
        _ui_dwTick(now, sync_rtx);
#ifdef CONFIG_APRS
        if(aprs_requested())
        {
            if(state.ui_screen == APRS_LIST)
                _ui_aprsSyncCursor();
            uint32_t iv = aprs_beaconIntervalMs(state.settings.aprsBeaconInt);
            if(iv > 0U)
            {
                if(ui_state.aprs_bcn_next_tick == 0)
                    ui_state.aprs_bcn_next_tick = now + 5000LL;
                else if(now >= ui_state.aprs_bcn_next_tick)
                    _ui_aprsSendBeacon(now);
            }
            char digi[11];
            uint32_t dseq = 0;
            if(aprs_lastDigi(digi, &dseq) && (dseq != aprsLastDigiSeq))
            {
                char t[32];
                aprsLastDigiSeq = dseq;
                snprintf(t, sizeof(t), "Digi'd by %s", digi);
                ui_toast(t, 2500, UI_TOAST_OK);
            }
            uint32_t drops = aprs_txDropped();
            if(drops != aprsLastDropCount)
            {
                aprsLastDropCount = drops;
                ui_toast("Ch busy - dropped", 2000, UI_TOAST_WARN);
            }
            uint32_t mgen = aprs_msgGen();
            if(mgen != aprsLastMsgGen)
            {
                aprsLastMsgGen = mgen;
                aprs_msg_t m;
                if(aprs_msgGet(0, &m) && !m.outgoing)
                {
                    char t[32];
                    snprintf(t, sizeof(t), "MSG from %s", m.from);
                    ui_toast(t, 3000, UI_TOAST_OK);
                    if(!state.settings.startupSoundOff)
                    {
                        platform_beepStart(1600);
                        keyBeepStopTick = now + 40;
                    }
                }
            }
            static uint32_t aprsLastHeardGen = 0;
            uint32_t hgen = aprs_generation();
            if(hgen != aprsLastHeardGen)
            {
                aprsLastHeardGen = hgen;
                aprs_station_t st;
                if(aprs_heardGet(0, &st) && st.info.emergency)
                {
                    char t[32];
                    snprintf(t, sizeof(t), "EMERG: %s", st.call);
                    ui_toast(t, 4000, UI_TOAST_ERR);
                }
            }
        }
#endif
        // Channel number typed and left: jump to it
        if(ui_state.ch_entry_digits > 0)
        {
            if(state.ui_screen != MAIN_MEM)
                _ui_chEntryCancel();
            else if(now - ui_state.ch_entry_tick >= CH_ENTRY_TIMEOUT_MS)
                _ui_chEntryConfirm(sync_rtx);
        }

#ifdef CONFIG_GPS
        if ((state.ui_screen == MENU_GPS) &&
            (!vp_isPlaying()) &&
            (state.settings.vpLevel > vpLow) &&
            (!txOngoing && !rtx_rxSquelchOpen()))
        {// automatically read speed and direction changes only!
            enum vpGPSInfoFlags whatChanged = GetGPSDirectionOrSpeedChanged();
            if (whatChanged != vpGPSNone)
                vp_announceGPSInfo(whatChanged);
        }
#endif //            CONFIG_GPS

        bool tetraCall = false;
        #ifdef CONFIG_TETRA
        // A TETRA call wakes the screen and keeps it on
        tetraCall = _ui_tetraCallActive();
        #endif
        #ifdef CONFIG_DMR_RX
        // So does a DMR call
        if(state.channel.mode == OPMODE_DMR)
        {
            struct dmrStatus ds;
            dmr_getStatus(&ds);
            for(int i = 0; i < 3; i++)
                tetraCall = tetraCall || ds.slot[i].active;
        }
        #endif
        #ifdef CONFIG_NXDN_RX
        // So does an NXDN call
        if(state.channel.mode == OPMODE_NXDN)
        {
            struct nxdnStatus ns;
            nxdn_getStatus(&ns);
            tetraCall = tetraCall || ns.current.active;
        }
        #endif
        #ifdef CONFIG_P25
        // So does a P25 call
        if(state.channel.mode == OPMODE_P25)
            tetraCall = tetraCall || p25Status_active();
        #endif
        #ifdef CONFIG_YSF
        // So does a YSF call
        if(state.channel.mode == OPMODE_YSF)
            tetraCall = tetraCall || ysf_statusActive();
        #endif
        #ifdef CONFIG_DSTAR
        // So does a D-STAR call
        if(state.channel.mode == OPMODE_DSTAR)
            tetraCall = tetraCall || dstarStatus_active();
        #endif

        bool watching = false;
        #ifdef CONFIG_SPECTRUM
        // The spectrum view keeps the screen on
        watching = (state.ui_screen == SPECTRUM);
        #endif
        #ifdef CONFIG_SCAN
        watching = watching || (state.ui_screen == RANGE_SCAN);
        #endif
        #ifdef CONFIG_PAGER
        // A new page lights the screen, as a call does
        static uint32_t pagerGen = 0;
        uint32_t gen = pager_generation();
        watching = watching || (gen != pagerGen);
        pagerGen = gen;
        #endif

        // VOX transmits without PTT
        if (rtx_getCurrentStatus().opStatus == TX)
            watching = true;

        if (txOngoing || rtx_rxSquelchOpen() || tetraCall || watching ||
            (state.volume != last_state.volume))
        {
            _ui_exitStandby(now);
            return;
        }

        if (_ui_checkStandby(now - last_event_tick))
        {
            _ui_enterStandby();
        }
        else if (_ui_checkDim(now - last_event_tick))
        {
            _ui_enterDim();
        }
    }
}

bool ui_updateGUI()
{
    if(redraw_needed == false)
        return false;

    // Drawing is the slow part: first the events waiting, one per call of
    // ui_updateFSM(), so that keys do not wait for a frame each
    if(evQueue_wrPos != evQueue_rdPos)
        return false;

    if(!layout_ready)
    {
        _ui_calculateLayout(&layout);
        layout_ready = true;
    }
    // Draw current GUI page
    switch(last_state.ui_screen)
    {
        // VFO main screen
        case MAIN_VFO:
            _ui_drawMainVFO(&ui_state);
            break;
        // VFO frequency input screen
        case MAIN_VFO_INPUT:
            _ui_drawMainVFOInput(&ui_state);
            break;
        // MEM main screen
        case MAIN_MEM:
            _ui_drawMainMEM(&ui_state);
            break;
        // Mode picker overlay
        case MODE_PICK:
            _ui_drawModePick(&ui_state);
            break;
        // Top menu screen
        case MENU_TOP:
            _ui_drawMenuTop(&ui_state);
            break;
        // Zone menu screen
        case MENU_BANK:
            _ui_drawMenuBank(&ui_state);
            break;
        // Channel menu screen
        case MENU_CHANNEL:
            _ui_drawMenuChannel(&ui_state);
            break;
#ifdef CONFIG_GPS
        // GPS menu screen
        case MENU_GPS:
            _ui_drawMenuGPS();
            break;
#endif
        // Settings menu screen
        case MENU_SETTINGS:
            _ui_drawMenuSettings(&ui_state);
            break;
#ifdef CONFIG_TETRA
        // TETRA recent calls
        case TETRA_RECENT:
            _ui_drawTetraRecent(&ui_state);
            break;
        case TETRA_RECENT_DETAIL:
            _ui_drawTetraRecentDetail(&ui_state);
            break;
#endif
#ifdef CONFIG_DMR_RX
        case SETTINGS_DMR:
            _ui_drawSettingsDmr(&ui_state);
            break;
#endif
#ifdef CONFIG_NXDN_RX
        case SETTINGS_NXDN:
            _ui_drawSettingsNxdn(&ui_state);
            break;
#endif
#ifdef CONFIG_P25
        case P25_RECENT:
            _ui_drawP25Recent(&ui_state);
            break;
        case SETTINGS_P25:
            _ui_drawSettingsP25(&ui_state);
            break;
#endif
#ifdef CONFIG_YSF
        case YSF_RECENT:
            _ui_drawYsfRecent(&ui_state);
            break;
#ifdef CONFIG_YSF_TX
        case SETTINGS_YSF:
            _ui_drawSettingsYsf(&ui_state);
            break;
#endif
#endif
#ifdef CONFIG_DSTAR
        case DSTAR_RECENT:
            _ui_drawDstarRecent(&ui_state);
            break;
#ifdef CONFIG_DSTAR_TX
        case DSTAR_REF_PICK:
            _ui_drawDstarRefPick(&ui_state);
            break;
#endif
        case SETTINGS_DSTAR:
            _ui_drawSettingsDstar(&ui_state);
            break;
#endif
        case DW_MENU:
            _ui_drawDwMenu(&ui_state);
            break;
#ifdef CONFIG_SCAN
        case RANGE_SCAN_MENU:
            _ui_drawRangeScanMenu(&ui_state);
            break;
        case RANGE_SCAN:
            _ui_drawRangeScan(&ui_state);
            break;
#endif
#ifdef CONFIG_MEMCH
        case CHEDIT_ZONES:
            _ui_drawCheditZones(&ui_state);
            break;
        case CHEDIT_ZONE_ACT:
            _ui_drawCheditZoneAct(&ui_state);
            break;
        case CHEDIT_LIST:
            _ui_drawCheditList(&ui_state);
            break;
        case CHEDIT_ACTION:
            _ui_drawCheditAction(&ui_state);
            break;
        case CHEDIT_FORM:
            _ui_drawCheditForm(&ui_state);
            break;
#endif
#ifdef CONFIG_FAST_COPY
        case FAST_COPY:
            _ui_drawFastCopy(&ui_state);
            break;
#endif
#ifdef CONFIG_SPECTRUM
        case SPECTRUM:
            _ui_drawSpectrum(&ui_state);
            break;
        case SPECTRUM_MENU:
            _ui_drawSpectrumMenu(&ui_state);
            break;
#endif
#ifdef CONFIG_APRS
        case APRS_MENU:
            _ui_drawAprsMenu(&ui_state);
            break;
        case APRS_LIST:
            _ui_drawAprsList(&ui_state);
            break;
        case APRS_DETAIL:
            _ui_drawAprsDetail(&ui_state);
            break;
        case APRS_MSGS:
            _ui_drawAprsMsgs(&ui_state);
            break;
#endif
#ifdef CONFIG_PAGER
        case PAGER_MENU:
            _ui_drawPagerMenu(&ui_state);
            break;
        case PAGER_LOG:
            _ui_drawPagerLog(&ui_state);
            break;
#endif
        // Flash backup and restore screen
        case MENU_BACKUP_RESTORE:
            _ui_drawMenuBackupRestore(&ui_state);
            break;
        // Flash backup screen
        case MENU_BACKUP:
            _ui_drawMenuBackup(&ui_state);
            break;
        // Flash restore screen
        case MENU_RESTORE:
            _ui_drawMenuRestore(&ui_state);
            break;
        // Info menu screen
        case MENU_INFO:
            _ui_drawMenuInfo(&ui_state);
            break;
        // About menu screen
        case MENU_ABOUT:
            _ui_drawMenuAbout(&ui_state);
            break;
#ifdef CONFIG_RTC
        // Time&Date settings screen
        case SETTINGS_TIMEDATE:
            _ui_drawSettingsTimeDate();
            break;
        // Time&Date settings screen, edit mode
        case SETTINGS_TIMEDATE_SET:
            _ui_drawSettingsTimeDateSet(&ui_state);
            break;
#endif
        // Display settings screen
        case SETTINGS_DISPLAY:
            _ui_drawSettingsDisplay(&ui_state);
            break;
#ifdef CONFIG_GPS
        // GPS settings screen
        case SETTINGS_GPS:
            _ui_drawSettingsGPS(&ui_state);
            break;
#endif
#ifdef CONFIG_M17
        // M17 settings screen
        case SETTINGS_M17:
            _ui_drawSettingsM17(&ui_state);
            break;
#endif
        // FM settings screen
        case SETTINGS_FM:
            _ui_drawSettingsFM(&ui_state);
            break;
        case TONE_PICK:
            _ui_drawTonePick(&ui_state);
            break;
#ifdef CONFIG_BCAST_FM
        case BCAST_FM:
            _ui_drawBcast(&ui_state);
            break;
#endif
#ifdef CONFIG_SELFTEST
        case SELF_TEST:
            _ui_drawSelfTest(&ui_state);
            break;
#endif
#ifdef CONFIG_TETRA
        // TETRA settings screen
        case SETTINGS_TETRA:
            _ui_drawSettingsTetra(&ui_state);
            break;
#endif
        case SETTINGS_ACCESSIBILITY:
            _ui_drawSettingsAccessibility(&ui_state);
            break;
        // Screen to support resetting Settings and VFO to defaults
        case SETTINGS_RESET2DEFAULTS:
            _ui_drawSettingsReset2Defaults(&ui_state);
            break;
        // Screen to set frequency offset and step
        case SETTINGS_RADIO:
        case SETTINGS_REPEATER:
#ifdef CONFIG_SCAN
        case SETTINGS_SCAN:
#endif
            _ui_drawSettingsRadio(&ui_state);
            break;
        // Low battery screen
        case LOW_BAT:
            _ui_drawLowBatteryScreen();
            break;
    }

#ifdef CONFIG_REPLAY
    // Instant replay playing: a banner over the top of main & tool screens
    bool replayHere = (state.ui_screen == MAIN_VFO)
                   || (state.ui_screen == MAIN_MEM);
    #ifdef CONFIG_BCAST_FM
    replayHere = replayHere || (state.ui_screen == BCAST_FM);
    #endif
    #ifdef CONFIG_SCAN
    replayHere = replayHere || (state.ui_screen == RANGE_SCAN);
    #endif
    #ifdef CONFIG_SPECTRUM
    replayHere = replayHere || (state.ui_screen == SPECTRUM);
    #endif
    if(replayHere)
        _ui_drawReplay();
#endif

    // Transient toast banner (info/ok/warn/err), drawn before macro grid
    _ui_drawToast();

    // If MACRO menu is active draw it
    if(macro_menu)
    {
        _ui_drawDarkOverlay();
        _ui_drawMacroMenu(&ui_state);
    }

    redraw_needed = false;
    return true;
}

bool ui_pushEvent(const uint8_t type, const uint32_t data)
{
    uint8_t newHead = (evQueue_wrPos + 1) % MAX_NUM_EVENTS;

    // Status events and key repeats come at a fixed rate, and add nothing to
    // two events still waiting: one of each, which may come together. Queued,
    // they filled the queue when a frame took longer than 100 ms (TETRA without
    // a signal), and no key got in
    kbd_msg_t msg;
    msg.value = data;
    uint8_t waiting = (evQueue_wrPos + MAX_NUM_EVENTS - evQueue_rdPos)
                    % MAX_NUM_EVENTS;
    if((waiting >= 2) && ((type == EVENT_STATUS) || msg.repeat))
        return true;

    // Queue is full
    if(newHead == evQueue_rdPos) return false;

    // Preserve atomicity when writing the new element into the queue.
    event_t event;
    event.type    = type;
    event.payload = data;

    evQueue[evQueue_wrPos] = event;
    evQueue_wrPos = newHead;

    return true;
}

void ui_terminate()
{
}
