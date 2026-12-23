/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The radio's settings over the PC link: read as "key=value" text (the
 * settings packet, pclink_c62.h) and set by the "@s" command. A setting
 * changed here is changed as in the menus: state.settings, saved to flash a
 * few seconds later (saveOnChange(), state.c), and ui_settingsChanged()
 * applies the ones that need it (backlight, rtx).
 *
 * Only the settings built in are listed: the page shows what it is sent.
 * Every value is checked against the menu's own range.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include "core/state.h"
#include "core/settings.h"
#include "core/rx_nr.h"
#include "interfaces/audio.h"
#include "interfaces/nvmem.h"
#include "core/ui.h"
#include "core/voicePrompts.h"
#include "rtx/rtx.h"
#ifdef CONFIG_ROGER_BEEP
#include "core/roger_beep.h"
#endif
#ifdef CONFIG_VOX
#include "core/vox.h"
#endif
#ifdef CONFIG_TETRA_CALLREC
#include "protocols/TETRA/TetraCallRec.h"
#endif
#ifdef CONFIG_APRS
#include "core/aprs.h"
#endif
#include "pclink_c62.h"
#include "rf_cal_c62.h"

enum kind {
    NUMBER, /* min to max (unsigned) */
    SIGNED, /* min to max (signed int32) */
    ON,     /* 1 on, 0 off */
    SAVED,  /* a mode's bit in saveModes */
};

/* One setting: its key on the link, its range, and how to reach it */
struct item {
    const char *key;
    uint8_t kind;
    int32_t min;
    int32_t max;
    uint8_t mode; /* SAVED: the OPMODE_ */
};

/* The keys, as the page knows them (C62Settings on the website) */
static const struct item items[] = {
    /* Display */
    { "bri", NUMBER, 5, 100, 0 },
    { "tmr", NUMBER, TIMER_OFF, TIMER_1H, 0 },
    { "dimt", NUMBER, TIMER_OFF, TIMER_1H, 0 },
    { "diml", NUMBER, 0, DIM_LEVEL_MAX, 0 },
    { "bat", NUMBER, 0, 3, 0 },
/* Radio: every mode */
    { "tot", NUMBER, 0, 3, 0 },
    { "bcl", NUMBER, 0, 2, 0 },
    { "kbeep", ON, 0, 1, 0 },
    { "ssnd", ON, 0, 1, 0 },
#ifdef CONFIG_ROGER_BEEP
    { "tp", NUMBER, 0, TALK_PERMIT_STYLES - 1, 0 },
    { "rog", NUMBER, 0, ROGER_BEEP_STYLES - 1, 0 },
#endif
#ifdef CONFIG_VOX
    { "vox", NUMBER, 0, VOX_LEVELS, 0 },
    { "voxd", NUMBER, 0, VOX_DELAYS - 1, 0 },
#endif
#ifdef CONFIG_SCAN
    /* scanResume: resume in bits 0..3, speed in bits 4..5 */
    { "scanr", NUMBER, 0, 6, 0 },
    { "scansp", NUMBER, 0, 2, 0 },
    { "scanall", ON, 0, 1, 0 },
#endif
    /* FM */
    { "sqlv", NUMBER, 0, SETTINGS_SQL_MAX, 0 },
    { "sqlu", NUMBER, 0, SETTINGS_SQL_MAX, 0 },
    /* Noise reduction, FM and AM */
    { "aidns", NUMBER, 0, RX_NR_FACTORY, 0 },
    { "amdns", NUMBER, 0, RX_NR_FACTORY, 0 },
#ifdef CONFIG_DTMF
    { "hash", NUMBER, 0, 1, 0 },
#endif
#ifdef CONFIG_TETRA_CALLREC
    { "fmsave", SAVED, 0, 1, OPMODE_FM },
#endif
/* M17 */
#ifdef CONFIG_M17
    { "can", NUMBER, 0, 15, 0 },
    { "canrx", ON, 0, 1, 0 },
#ifdef CONFIG_TETRA_CALLREC
    { "m17save", SAVED, 0, 1, OPMODE_M17 },
#endif
#endif
/* TETRA: on means the feature is on (the settings store "off" bits) */
#ifdef CONFIG_TETRA
    { "tfol", ON, 0, 1, 0 },
    { "tjoin", ON, 0, 1, 0 },
    { "troam", ON, 0, 1, 0 },
    { "talarm", ON, 0, 1, 0 },
    { "tkeep", ON, 0, 1, 0 },
    { "tlast", ON, 0, 1, 0 },
#ifdef CONFIG_TETRA_CALLREC
    { "tsave", NUMBER, 0, CALLREC_MODES - 1, 0 },
#endif
#ifdef CONFIG_TETRA_AFC
    { "tafc", ON, 0, 1, 0 },
#endif
#endif
/* DMR */
#ifdef CONFIG_DMR_RX
    { "slot", NUMBER, 0, 2, 0 },
    { "cc", NUMBER, 0, 16, 0 },
#ifdef CONFIG_TETRA_CALLREC
    { "dsave", SAVED, 0, 1, OPMODE_DMR },
#endif
#ifdef CONFIG_DMR_TX
    { "dtxcc", NUMBER, 0, 16, 0 },
    { "dtxtg", NUMBER, 0, 16777215, 0 },
    { "dtxid", NUMBER, 0, 16777215, 0 },
#endif
#endif
/* NXDN */
#ifdef CONFIG_NXDN_RX
    { "nran", NUMBER, 0, 64, 0 },
    { "nfol", ON, 0, 1, 0 },
    { "nhide", ON, 0, 1, 0 },
#ifdef CONFIG_NXDN_TX
    { "ntxran", NUMBER, 0, 64, 0 },
    { "ntxtg", NUMBER, 0, 65535, 0 },
    { "ntxid", NUMBER, 0, 65535, 0 },
#endif
#ifdef CONFIG_TETRA_CALLREC
    { "nsave", SAVED, 0, 1, OPMODE_NXDN },
#endif
#endif
/* P25 */
#ifdef CONFIG_P25
    { "pnac", NUMBER, 0, 4096, 0 },
    { "pfol", ON, 0, 1, 0 },
    { "penc", ON, 0, 1, 0 },
#endif
/* YSF */
#ifdef CONFIG_YSF
    { "ydgid", NUMBER, 0, 99, 0 },
#endif
/* APRS */
#ifdef CONFIG_APRS
    { "assid", NUMBER, 0, 16, 0 },
    { "amsg", NUMBER, 0, 5, 0 },
    { "aint", NUMBER, 0, 4, 0 },
    { "asym", NUMBER, 0, 7, 0 },
    { "apath", NUMBER, 0, 4, 0 },
    { "alat", SIGNED, -900000, 900000, 0 },
    { "alon", SIGNED, -1800000, 1800000, 0 },
#endif
    /* Accessibility */
    { "latch", ON, 0, 1, 0 },
    { "vp", NUMBER, vpNone, vpHigh, 0 },
    { "phon", ON, 0, 1, 0 },
};

#define ITEMS (sizeof(items) / sizeof(items[0]))

/* Callsign, M17 meta text, APRS comment: printable, no tab */
#define CALLSIGN_MAX (sizeof(((settings_t *)0)->callsign) - 1)
#define META_MAX (sizeof(((settings_t *)0)->M17_meta_text) - 1)
#define APRS_COMMENT_MAX (sizeof(((settings_t *)0)->aprsComment) - 1)

/* The value of an item, from a copy of the settings */
static int32_t get(const settings_t *s, const struct item *it)
{
    const char *k = it->key;
    if (it->kind == SAVED)
        return (s->saveModes >> it->mode) & 1;
    if (!strcmp(k, "bri"))
        return s->brightness;
    if (!strcmp(k, "tmr"))
        return s->display_timer;
    if (!strcmp(k, "dimt"))
        return s->dimTimer;
    if (!strcmp(k, "diml"))
        return s->dimLevel;
    if (!strcmp(k, "bat"))
        return s->batteryStyle;
    if (!strcmp(k, "tot"))
        return s->txTimeout;
    if (!strcmp(k, "bcl"))
        return s->fmBcl;
    if (!strcmp(k, "kbeep"))
        return s->keyBeep;
    if (!strcmp(k, "ssnd"))
        return s->startupSoundOff;
    if (!strcmp(k, "sqlv"))
        return settings_sqlLevel(s, 144000000U);
    if (!strcmp(k, "sqlu"))
        return settings_sqlLevel(s, 430000000U);
    if (!strcmp(k, "aidns"))
        return settings_rxNr(s, false);
    if (!strcmp(k, "amdns"))
        return settings_rxNr(s, true);
#ifdef CONFIG_ROGER_BEEP
    if (!strcmp(k, "tp"))
        return s->talkPermit;
    if (!strcmp(k, "rog"))
        return s->rogerBeep;
#endif
#ifdef CONFIG_SCAN
    if (!strcmp(k, "scanr"))
        return s->scanResume & 0x0F;
    if (!strcmp(k, "scansp"))
        return (s->scanResume >> 4) & 0x03;
    if (!strcmp(k, "scanall"))
        return s->scanAllModes;
#endif
#ifdef CONFIG_VOX
    if (!strcmp(k, "vox"))
        return s->voxLevel;
    if (!strcmp(k, "voxd"))
        return s->voxDelay;
#endif
#ifdef CONFIG_DTMF
    if (!strcmp(k, "hash"))
        return s->txHash1750;
#endif
#ifdef CONFIG_M17
    if (!strcmp(k, "can"))
        return s->m17_can;
    if (!strcmp(k, "canrx"))
        return s->m17_can_rx;
#endif
#ifdef CONFIG_TETRA
    if (!strcmp(k, "tfol"))
        return !s->tetraFollowOff;
    if (!strcmp(k, "tjoin"))
        return !s->tetraJoinOff;
    if (!strcmp(k, "troam"))
        return !s->tetraRoamOff;
    if (!strcmp(k, "talarm"))
        return !s->tetraAlarmOff;
    if (!strcmp(k, "tkeep"))
        return !s->tetraFilterReset;
    if (!strcmp(k, "tlast"))
        return !s->tetraLastCallOff;
#ifdef CONFIG_TETRA_CALLREC
    if (!strcmp(k, "tsave"))
        return s->tetraSaveCalls;
#endif
#ifdef CONFIG_TETRA_AFC
    if (!strcmp(k, "tafc"))
        return !s->tetraAfcOff;
#endif
#endif
#ifdef CONFIG_DMR_RX
    if (!strcmp(k, "slot"))
        return s->dmrSlotFilter;
    if (!strcmp(k, "cc"))
        return s->dmrColourCode;
#ifdef CONFIG_DMR_TX
    if (!strcmp(k, "dtxcc"))
        return s->dmrTxCc;
    if (!strcmp(k, "dtxtg"))
        return s->dmrTxTg;
    if (!strcmp(k, "dtxid"))
        return s->dmrTxId;
#endif
#endif
#ifdef CONFIG_NXDN_RX
    if (!strcmp(k, "nran"))
        return s->nxdnRan;
    if (!strcmp(k, "nfol"))
        return !s->nxdnNoFollow;
    if (!strcmp(k, "nhide"))
        return s->nxdnHideEnc;
#ifdef CONFIG_NXDN_TX
    if (!strcmp(k, "ntxran"))
        return s->nxdnTxRan;
    if (!strcmp(k, "ntxtg"))
        return s->nxdnTxTg;
    if (!strcmp(k, "ntxid"))
        return s->nxdnTxId;
#endif
#endif
#ifdef CONFIG_P25
    if (!strcmp(k, "pnac"))
        return s->p25Nac;
    if (!strcmp(k, "pfol"))
        return !s->p25NoFollow;
    if (!strcmp(k, "penc"))
        return s->p25ShowEnc;
#endif
#ifdef CONFIG_YSF
    if (!strcmp(k, "ydgid"))
        return s->ysfDgId;
#endif
#ifdef CONFIG_APRS
    if (!strcmp(k, "assid"))
        return s->aprsSsid;
    if (!strcmp(k, "amsg"))
        return s->aprsBeaconMsg;
    if (!strcmp(k, "aint"))
        return s->aprsBeaconInt;
    if (!strcmp(k, "asym"))
        return s->aprsSymbol;
    if (!strcmp(k, "apath"))
        return s->aprsPath;
    if (!strcmp(k, "alat"))
        return s->aprsLatE4;
    if (!strcmp(k, "alon"))
        return s->aprsLonE4;
#endif
    if (!strcmp(k, "latch"))
        return s->macroMenuLatch;
    if (!strcmp(k, "vp"))
        return s->vpLevel;
    if (!strcmp(k, "phon"))
        return s->vpPhoneticSpell;
    return 0;
}

/* Set an item, the value already in its range; state_mutex held */
static void set(settings_t *s, const struct item *it, int32_t v)
{
    const char *k = it->key;
    if (it->kind == SAVED) {
        if (v)
            s->saveModes |= (uint8_t)(1u << it->mode);
        else
            s->saveModes &= (uint8_t) ~(1u << it->mode);
        return;
    }
    if (!strcmp(k, "bri"))
        s->brightness = (uint8_t)v;
    else if (!strcmp(k, "tmr"))
        s->display_timer = (uint8_t)v;
    else if (!strcmp(k, "dimt"))
        s->dimTimer = (uint8_t)v;
    else if (!strcmp(k, "diml"))
        /* 0 is the default level; else at least the menu's lowest */
        s->dimLevel = (v != 0 && v < DIM_LEVEL_MIN) ? DIM_LEVEL_MIN : (uint8_t)v;
    else if (!strcmp(k, "bat"))
        s->batteryStyle = (uint8_t)v;
    else if (!strcmp(k, "tot"))
        s->txTimeout = (uint8_t)v;
    else if (!strcmp(k, "bcl"))
        s->fmBcl = (uint8_t)v;
    else if (!strcmp(k, "kbeep"))
        s->keyBeep = v ? 1u : 0u;
    else if (!strcmp(k, "ssnd"))
        s->startupSoundOff = v ? 1u : 0u;
    else if (!strcmp(k, "sqlu"))
        settings_setSqlLevel(s, 430000000U, (uint8_t)v);
    else if (!strcmp(k, "sqlv"))
        settings_setSqlLevel(s, 144000000U, (uint8_t)v);
    else if (!strcmp(k, "aidns"))
        settings_setRxNr(s, false, (uint8_t)v);
    else if (!strcmp(k, "amdns"))
        settings_setRxNr(s, true, (uint8_t)v);
#ifdef CONFIG_ROGER_BEEP
    else if (!strcmp(k, "tp"))
        s->talkPermit = v;
    else if (!strcmp(k, "rog"))
        s->rogerBeep = v;
#endif
#ifdef CONFIG_SCAN
    else if (!strcmp(k, "scanr"))
        s->scanResume = (uint8_t)((s->scanResume & 0xF0) | v);
    else if (!strcmp(k, "scansp"))
        s->scanResume = (uint8_t)((s->scanResume & 0xCF) | (v << 4));
    else if (!strcmp(k, "scanall"))
        s->scanAllModes = v;
#endif
#ifdef CONFIG_VOX
    else if (!strcmp(k, "vox"))
        s->voxLevel = v;
    else if (!strcmp(k, "voxd"))
        s->voxDelay = v;
#endif
#ifdef CONFIG_DTMF
    else if (!strcmp(k, "hash"))
        s->txHash1750 = v;
#endif
#ifdef CONFIG_M17
    else if (!strcmp(k, "can")) {
        /* The M17 channel in use; the settings, its VFO seed, in VFO mode */
        bool m17 = (state.channel.mode == OPMODE_M17);
        if (m17) {
            state.channel.m17.rxCan = (uint8_t)v;
            state.channel.m17.txCan = (uint8_t)v;
        }
        if (!m17 || ui_vfoMode())
            s->m17_can = v;
    }
    else if (!strcmp(k, "canrx"))
        s->m17_can_rx = v;
#endif
#ifdef CONFIG_TETRA
    else if (!strcmp(k, "tfol"))
        s->tetraFollowOff = !v;
    else if (!strcmp(k, "tjoin"))
        s->tetraJoinOff = !v;
    else if (!strcmp(k, "troam"))
        s->tetraRoamOff = !v;
    else if (!strcmp(k, "talarm"))
        s->tetraAlarmOff = !v;
    else if (!strcmp(k, "tkeep"))
        s->tetraFilterReset = !v;
    else if (!strcmp(k, "tlast"))
        s->tetraLastCallOff = !v;
#ifdef CONFIG_TETRA_CALLREC
    else if (!strcmp(k, "tsave"))
        s->tetraSaveCalls = v;
#endif
#ifdef CONFIG_TETRA_AFC
    else if (!strcmp(k, "tafc"))
        s->tetraAfcOff = !v;
#endif
#endif
#ifdef CONFIG_DMR_RX
    else if (!strcmp(k, "slot"))
        s->dmrSlotFilter = v;
    else if (!strcmp(k, "cc"))
        s->dmrColourCode = v;
#ifdef CONFIG_DMR_TX
    else if (!strcmp(k, "dtxcc"))
        s->dmrTxCc = v;
    else if (!strcmp(k, "dtxtg"))
        s->dmrTxTg = v;
    else if (!strcmp(k, "dtxid"))
        s->dmrTxId = v;
#endif
#endif
#ifdef CONFIG_NXDN_RX
    else if (!strcmp(k, "nran"))
        s->nxdnRan = v;
    else if (!strcmp(k, "nfol"))
        s->nxdnNoFollow = !v;
    else if (!strcmp(k, "nhide"))
        s->nxdnHideEnc = v;
#ifdef CONFIG_NXDN_TX
    else if (!strcmp(k, "ntxran"))
        s->nxdnTxRan = v;
    else if (!strcmp(k, "ntxtg"))
        s->nxdnTxTg = v;
    else if (!strcmp(k, "ntxid"))
        s->nxdnTxId = v;
#endif
#endif
#ifdef CONFIG_P25
    else if (!strcmp(k, "pnac"))
        s->p25Nac = (uint16_t)v;
    else if (!strcmp(k, "pfol"))
        s->p25NoFollow = !v;
    else if (!strcmp(k, "penc"))
        s->p25ShowEnc = v;
#endif
#ifdef CONFIG_YSF
    else if (!strcmp(k, "ydgid")) {
        s->ysfDgId = (uint8_t)v;
        if (ui_vfoMode() && state.channel.mode == OPMODE_YSF)
            state.channel.ysf.rxDgId = (uint8_t)v;
    }
#endif
#ifdef CONFIG_APRS
    else if (!strcmp(k, "assid"))
        s->aprsSsid = (uint8_t)v;
    else if (!strcmp(k, "amsg"))
        s->aprsBeaconMsg = (uint8_t)v;
    else if (!strcmp(k, "aint"))
        s->aprsBeaconInt = (uint8_t)v;
    else if (!strcmp(k, "asym"))
        s->aprsSymbol = (uint8_t)v;
    else if (!strcmp(k, "apath"))
        s->aprsPath = (uint8_t)v;
    else if (!strcmp(k, "alat"))
        s->aprsLatE4 = v;
    else if (!strcmp(k, "alon"))
        s->aprsLonE4 = v;
#endif
    else if (!strcmp(k, "latch"))
        s->macroMenuLatch = v ? 1u : 0u;
    else if (!strcmp(k, "vp"))
        s->vpLevel = (!vp_isLoaded() && v > vpBeep) ? vpBeep : (uint8_t)v;
    else if (!strcmp(k, "phon"))
        s->vpPhoneticSpell = v ? 1u : 0u;
}

/* Changes asked for so far, and the last one's token and result. Written by
 * the command thread; the revision last, read first */
static volatile uint32_t revision;
static volatile uint32_t ackToken;
static volatile bool ackOk;

void pclink_settingsResult(uint32_t token, bool taken)
{
    ackToken = token;
    ackOk = taken;
    __DMB();
    revision++;
}

/** Text being written: fields that do not fit whole are left out */
struct text {
    char *buf;
    size_t cap;
    size_t n;
};

static void put(struct text *t, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(t->buf + t->n, t->cap - t->n, fmt, ap);
    va_end(ap);
    if (w > 0 && (size_t)w < t->cap - t->n)
        t->n += (size_t)w;
}

/* The calibration's bands, by the letter in the keys */
static const char bands[] = { 'v', 'u' };

/**
 * The calibration: pv0 to pu4, the duties of 5 to 10 W at a frequency, and
 * kv01 to ku49, the limits of a squelch level.
 */
static void putCalibration(struct text *t)
{
    for (size_t b = 0; b < sizeof(bands); b++) {
        bool vhf = bands[b] == 'v';
        for (uint8_t p = 0; p < RF_CAL_POINTS; p++) {
            uint32_t hz;
            uint16_t d[RF_CAL_POWERS];
            if (rfCal_getPower(vhf, p, &hz, d))
                put(t, "\tp%c%u=%lu:%u,%u,%u,%u,%u,%u", bands[b], p,
                    (unsigned long)hz, d[0], d[1], d[2], d[3], d[4], d[5]);
        }
    }
    for (size_t b = 0; b < sizeof(bands); b++) {
        bool vhf = bands[b] == 'v';
        for (uint8_t p = 0; p < RF_CAL_POINTS; p++) {
            for (uint8_t l = 1; l <= NOISE_SQL_LEVELS; l++) {
                uint32_t hz;
                struct noiseSquelch s;
                if (rfCal_getSquelch(vhf, p, l, &hz, &s))
                    put(t, "\tk%c%u%u=%lu:%u,%u,%u,%u,%u,%u", bands[b], p, l,
                        (unsigned long)hz, s.openRssi, s.closeRssi,
                        s.openNoise, s.closeNoise, s.openGlitch,
                        s.closeGlitch);
            }
        }
    }
}

/**
 * "Hz:a,b,c,d,e,f", digits only.
 *
 * @return true if it is just that, every number of the six at most max.
 */
static bool parseRow(const char *v, uint32_t *hz, uint16_t out[6],
                     uint16_t max)
{
    for (int i = -1; i < 6; i++) {
        char *end;
        if (*v < '0' || *v > '9')
            return false;
        errno = 0;
        unsigned long x = strtoul(v, &end, 10);
        if (errno != 0 || *end != ((i < 0) ? ':' : (i < 5) ? ',' : '\0'))
            return false;
        if (i < 0) {
            *hz = (uint32_t)x;
        } else {
            if (x > max)
                return false;
            out[i] = (uint16_t)x;
        }
        v = end + 1;
    }
    return true;
}

/**
 * Set a row of the calibration.
 *
 * @param mine: set to whether the key is one.
 * @return true if taken and saved.
 */
static bool setCalibration(const char *key, const char *value, bool *mine)
{
    size_t len = strlen(key);
    bool isPower = (key[0] == 'p') && (len == 3);
    bool isSql = (key[0] == 'k') && (len == 4);
    *mine = (isPower || isSql) && (key[1] == 'v' || key[1] == 'u')
         && key[2] >= '0' && key[2] < '0' + RF_CAL_POINTS
         && (isPower || (key[3] >= '1' && key[3] <= '9'));
    if (!*mine)
        return false;

    bool vhf = key[1] == 'v';
    uint8_t point = (uint8_t)(key[2] - '0');
    uint32_t hz;
    uint16_t v[6];
    if (isPower)
        return parseRow(value, &hz, v, 1000)
            && rfCal_setPower(vhf, point, hz, v);

    if (!parseRow(value, &hz, v, 255))
        return false;
    struct noiseSquelch s = { (uint8_t)v[0], (uint8_t)v[1], (uint8_t)v[2],
                              (uint8_t)v[3], (uint8_t)v[4], (uint8_t)v[5] };
    return rfCal_setSquelch(vhf, point, (uint8_t)(key[3] - '0'), hz, &s);
}

size_t pclink_settingsText(char *buf, size_t cap)
{
    settings_t s;
    bool m17Mem = false;
    uint8_t m17Can = 0;
    pthread_mutex_lock(&state_mutex);
    s = state.settings;
#ifdef CONFIG_M17
    if (state.channel.mode == OPMODE_M17) {
        m17Mem = true;
        m17Can = state.channel.m17.rxCan;
    }
#endif
    pthread_mutex_unlock(&state_mutex);

    struct text t = { buf, cap, 0 };
    uint32_t rev = revision;
    __DMB();
    put(&t, "srev=%lu\tsack=%lu\tsok=%u", (unsigned long)rev,
        (unsigned long)ackToken, ackOk ? 1u : 0u);
    size_t n = t.n;
    for (size_t i = 0; i < ITEMS && n < cap; i++) {
        int32_t val = (m17Mem && !strcmp(items[i].key, "can")) ? (int32_t)m17Can
                                                               : get(&s, &items[i]);
        int w;
        if (items[i].kind == SIGNED) {
            w = snprintf(buf + n, cap - n, "%s%s=%ld", n ? "\t" : "",
                         items[i].key, (long)val);
        } else {
            w = snprintf(buf + n, cap - n, "%s%s=%lu", n ? "\t" : "",
                         items[i].key, (unsigned long)(uint32_t)val);
        }
        if (w < 0 || (size_t)w >= cap - n)
            return n;
        n += (size_t)w;
    }

    /* The noise reduction is ready once it is built in. Whether it is at
     * work is in the status packet: here 1 if on, 3 if it had to stop */
    struct rxNrStats nr;
    audio_getRxNrStats(&nr);
    t.n = n;
    put(&t, "\taidnsok=1\taidnsrun=%u\taidnsbackend=2\tamdnsrun=%u",
        (settings_rxNr(&s, false) == 0)   ? 0u
        : (nr.state == 3 && !nr.am) ? 3u
                                          : 1u,
        (settings_rxNr(&s, true) == 0)   ? 0u
        : (nr.state == 3 && nr.am) ? 3u
                                         : 1u);
    put(&t, "\tscalst=%u\tscalmask=%u\tscalrows=%u\tpcalst=%u\tpcalmask=%u",
        (unsigned)rfCal_squelchStatus(), (unsigned)rfCal_squelchMask(),
        (unsigned)rfCal_squelchRows(), (unsigned)rfCal_powerStatus(),
        (unsigned)rfCal_powerMask());
    putCalibration(&t);
    n = t.n;
#ifdef CONFIG_M17
    s.callsign[CALLSIGN_MAX] = '\0';
    s.M17_meta_text[META_MAX] = '\0';
    int w = snprintf(buf + n, cap - n, "\tcall=%s\tmeta=%s", s.callsign,
                     s.M17_meta_text);
    if (w > 0 && (size_t)w < cap - n)
        n += (size_t)w;
#endif
#ifdef CONFIG_APRS
    s.aprsComment[APRS_COMMENT_MAX] = '\0';
    {
        int aw = snprintf(buf + n, cap - n, "\tacmt=%s", s.aprsComment);
        if (aw > 0 && (size_t)aw < cap - n)
            n += (size_t)aw;
    }
#endif
    return n;
}

/* Printable ASCII, no tab, at most max characters */
static bool textOk(const char *v, size_t max)
{
    size_t len = strlen(v);
    if (len > max)
        return false;
    for (size_t i = 0; i < len; i++)
        if (v[i] < 0x20 || v[i] > 0x7e)
            return false;
    return true;
}

bool pclink_settingsSet(const char *key, const char *value)
{
    bool calibration;
    bool taken = setCalibration(key, value, &calibration);
    if (calibration) {
        /* The receiver takes the new limits with its settings */
        if (taken)
            ui_settingsChanged();
        return taken;
    }
#ifdef CONFIG_M17
    bool call = !strcmp(key, "call");
    if (call || !strcmp(key, "meta")) {
        size_t max = call ? CALLSIGN_MAX : META_MAX;
        if (!textOk(value, max) || (call && value[0] == '\0'))
            return false;
        pthread_mutex_lock(&state_mutex);
        char *to = call ? state.settings.callsign :
                          state.settings.M17_meta_text;
        memset(to, 0, max + 1);
        memcpy(to, value, strlen(value));
#ifdef CONFIG_APRS
        char aprsCall[CALLSIGN_MAX + 1];
        uint8_t aprsSsid = state.settings.aprsSsid;
        if (call) {
            memcpy(aprsCall, state.settings.callsign, CALLSIGN_MAX);
            aprsCall[CALLSIGN_MAX] = '\0';
        }
#endif
        pthread_mutex_unlock(&state_mutex);
#ifdef CONFIG_APRS
        if (call)
            aprs_setMyCall(aprsCall, aprsSsid);
#endif
        ui_settingsChanged();
        return true;
    }
#endif
#ifdef CONFIG_APRS
    if (!strcmp(key, "acmt")) {
        if (!textOk(value, APRS_COMMENT_MAX))
            return false;
        pthread_mutex_lock(&state_mutex);
        memset(state.settings.aprsComment, 0, sizeof(state.settings.aprsComment));
        memcpy(state.settings.aprsComment, value, strlen(value));
        pthread_mutex_unlock(&state_mutex);
        ui_settingsChanged();
        return true;
    }
#endif
#ifdef CONFIG_APRS
    /* APRS frequency, Hz: 0 for the default, else in a TX-allowed band */
    if (!strcmp(key, "af")) {
        char *end;
        errno = 0;
        unsigned long hz = strtoul(value, &end, 10);
        if (value[0] == '-' || errno != 0 || end == value || *end != '\0'
            || (hz != 0 && (hz > 450000000UL || !aprs_txAllowed(hz))))
            return false;
        pthread_mutex_lock(&state_mutex);
        state.settings.aprsFreq = (uint32_t)hz;
        pthread_mutex_unlock(&state_mutex);
        aprs_setFrequency((uint32_t)hz);
        ui_settingsChanged();
        return true;
    }
#endif
    for (size_t i = 0; i < ITEMS; i++) {
        if (strcmp(key, items[i].key))
            continue;
        char *end;
        int32_t val;
        errno = 0;
        if (items[i].kind == SIGNED) {
            long sv = strtol(value, &end, 10);
            if (errno != 0 || end == value || *end != '\0'
                || sv < items[i].min || sv > items[i].max)
                return false;
            val = (int32_t)sv;
        } else {
            if (value[0] == '-')
                return false;
            unsigned long uv = strtoul(value, &end, 10);
            if (errno != 0 || end == value || *end != '\0'
                || uv < (unsigned long)items[i].min
                || uv > (unsigned long)items[i].max)
                return false;
            val = (int32_t)uv;
        }
        pthread_mutex_lock(&state_mutex);
        set(&state.settings, &items[i], val);
        settings_t copy = state.settings;
#ifdef CONFIG_APRS
        bool updCall = !strcmp(key, "assid");
        bool updPath = !strcmp(key, "apath");
        char aprsCall[CALLSIGN_MAX + 1];
        uint8_t aprsSsid = state.settings.aprsSsid;
        uint8_t aprsPath = state.settings.aprsPath;
        if (updCall) {
            memcpy(aprsCall, state.settings.callsign, CALLSIGN_MAX);
            aprsCall[CALLSIGN_MAX] = '\0';
        }
#endif
        pthread_mutex_unlock(&state_mutex);
#ifdef CONFIG_APRS
        if (updCall)
            aprs_setMyCall(aprsCall, aprsSsid);
        if (updPath)
            aprs_setPath(aprsPath);
#endif
        ui_settingsChanged();
        /* The page is told that these two are saved */
        if (!strcmp(key, "aidns") || !strcmp(key, "amdns"))
            return nvm_writeSettings(&copy) == 0;
        return true;
    }
    return false;
}
