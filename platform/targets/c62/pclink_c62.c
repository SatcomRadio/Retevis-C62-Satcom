/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * PC link (pclink_c62.h): the speaker's sound as IMA ADPCM, and a status line
 * of what is being received, framed for the log sender to put between the
 * TETRA log's lines.
 *
 * Status fields, all modes:
 *   t   uptime, ms           m    mode: F, D, M (M17), T, N, P, Y
 *   f   receive frequency    r    RSSI, dBm
 *   ch  channel name         cn   its number within its mode (not in T
 *                                 mode: the cell may have changed)
 * In T mode f is the carrier received and ch the list's channel on it, as
 * the radio follows the network away from the memory channel.
 *   rx  1 while receiving a call (FM, M17: the squelch open)
 *   tx  1 while transmitting
 *   ad  audio samples dropped since boot (buffer full)
 * T mode: sync, mcc, mnc, la, lan (its name), call, g (group call), enc,
 *   alarm, voice, cid (call id), dst, dstn, src, srcn, prio (of dst).
 * D mode: lock, cc, call, slot, g, enc, dst, dstn, src, srcn.
 * N mode: lock, ran, call, g, enc, emg, dst, src.
 * Y mode: lock, call, dgid, dt, src, dst, up, dn.
 * M17: src, dst (callsigns) while a call is received.
 * sl and dec: the SIG and DEC bars as the radio shows them (S-level 0 to
 * 11, decoding 0 to 255), in T, D and N mode.
 *
 * Info fields, once a second (PCLINK_INFO):
 *   bat  battery, %
 * T mode: dl, dln (the cell and its name, as the screen names it), la,
 *   mcc, mnc, cc (colour code), load, aenc (air encryption), srch (looking
 *   for a better cell), roam (enum tetraRoamState), fol (followed carrier),
 *   mv (ms since the last move), pdl, pdln (the cell before), pe (phase
 *   error, %), cfo (carrier offset, Hz), ovr, rsy (overruns, resyncs),
 *   nb (neighbours: freq:la:load:name, separated by |; la 65535 = the
 *   same), ms and msa (carriers measured: freq:rssi:name, and how long ago,
 *   ms), nt (network time hh:mm:ss, then L local or U UTC), sds, sdss,
 *   sdsn, sdsa (the last SDS: text, sender, name, ms ago), flt (filter
 *   chosen), hold, holdn (talkgroup held).
 * D, N, P and Y mode: se (symbol error, %), inv (polarity inverted), good, bad
 *   (bursts or frames).
 * APRS (CONFIG_APRS): aprs (1 while the APRS mode is on), af (its
 *   frequency), arx, atx (frames received, sent), ax, axn (the last "@x"
 *   line's result and how many came, pclink_c62.h).
 * Numbers are decimal; names have tabs and other control characters
 * replaced by spaces.
 */

#include <zephyr/kernel.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "core/airband.h"
#include "core/state.h"
#include "rtx/rtx.h"
#include "core/chlist.h"
#include "core/utils.h"
#ifdef C62_PCLINK_CMD
#include "core/ui.h"
#endif
#ifdef CONFIG_TETRA
#include "protocols/TETRA/TetraStatus.h"
#include "protocols/TETRA/TetraIds.h"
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
#endif
#ifdef CONFIG_DSTAR
#include "protocols/DSTAR/DstarStatus.h"
#endif
#include "pclink_c62.h"
#include "core/graphics.h"
#ifdef CONFIG_APRS
#include "core/aprs.h"
#endif
#ifdef CONFIG_PAGER
#include "core/pager.h"
#endif
#include "hwconfig.h"
#include "core/airband.h"
#include "interfaces/audio.h"
#include "rf_cal_c62.h"
#ifdef CONFIG_BCAST_FM
#include "core/bcast.h"
#endif

/* The tone as the menus and the FM screen name it (ui_menu.c) */
extern void _ui_toneName(char *buf, size_t len, uint8_t index, bool dcs,
                         bool inv);

static const uint8_t magic[4] = { 0xDA, 0xA5, 0xBE, 0xC3 };
#define HEADER_SIZE 4

/* About a second of speaker samples: the log sender is the lowest priority
 * thread and may wait while the receiver works */
#define RING_SAMPLES 8192
/* The status goes when it changes, at most this often */
#define STATUS_PERIOD_MS 250
/* and at least this often */
#define STATUS_REFRESH_MS 1000
/* A shorter block is sent once the speaker has been quiet this long */
#define FLUSH_MS 60
/* A longer pause than this starts the receiver's playback over */
#define RESTART_MS 200

#define STATUS_MAX 896
#define INFO_MAX 1280
#define INFO_PERIOD_MS 1000
#define PACKET_MAX (HEADER_SIZE + SETTINGS_MAX + 2)
/* The settings' text (pclink_settings_c62.c), calibration included */
#define SETTINGS_MAX 8192
/* and looked at this often */
#define SETTINGS_PERIOD_MS 1000
/* On the wire: the magic, then 7 bits a byte */
#define WIRE_MAX (4 + (PACKET_MAX * 8 + 6) / 7)

/* Samples from the audio worker to the log sender: one writer, one reader */
static int16_t ring[RING_SAMPLES] __attribute__((section(".psram_section")));
static uint32_t ringHead; /* Written by the audio worker */
static uint32_t ringTail; /* Written by the log sender */
static uint32_t ringDropped;

/* The packet being built, and as it goes on the wire. PSRAM (not zeroed):
 * written before it is read */
static uint8_t packet[PACKET_MAX] __attribute__((section(".psram_section")));
static uint8_t wire[WIRE_MAX] __attribute__((section(".psram_section")));
static size_t wireLen;
static size_t wireSent;
/* The last status sent, without its time, to send it again only changed */
static char lastText[STATUS_MAX] __attribute__((section(".psram_section")));
static size_t lastTextLen;

static uint16_t audioSeq;
static int16_t adpcmPred;
static int8_t adpcmIndex;
static uint32_t lastHead;
static long long headMoved;
static long long lastAudio = -RESTART_MS - 1;
static long long lastStatus;
static long long lastCheck;
static long long lastInfo;
#ifdef C62_PCLINK_CMD
static long long lastSettings;
static volatile bool settingsWanted = true;
static char settingsSent[SETTINGS_MAX]
    __attribute__((section(".psram_section")));
static size_t settingsSentLen;
#endif

/* Status snapshots: too big for the sender's stack */
#ifdef CONFIG_TETRA
static struct tetraStatus tetra __attribute__((section(".psram_section")));
#endif
#ifdef CONFIG_DMR_RX
static struct dmrStatus dmr __attribute__((section(".psram_section")));
#endif
#ifdef CONFIG_NXDN_RX
static struct nxdnStatus nxdn __attribute__((section(".psram_section")));
#endif
#ifdef CONFIG_P25
static struct p25Status p25 __attribute__((section(".psram_section")));
#endif
#ifdef CONFIG_YSF
static struct ysfStatus ysf __attribute__((section(".psram_section")));
#endif
#ifdef CONFIG_DSTAR
static struct dstarStatus dstar __attribute__((section(".psram_section")));
#endif

void pclink_pushSample(int16_t sample)
{
#ifdef CONFIG_BCAST_FM
    /*
     * The broadcast radio goes to the speaker without the codec, which then
     * hears only noise: silence instead, to keep the receiver's timing. Not
     * while the FM channel is heard, or transmitting: that is the codec's
     */
    struct bcastStatus bc;
    bcast_get(&bc);
    if (bc.state != BCAST_OFF && !bc.channelBusy)
        sample = 0;
#endif
    uint32_t head = ringHead;
    uint32_t tail = __atomic_load_n(&ringTail, __ATOMIC_ACQUIRE);
    if (head - tail >= RING_SAMPLES) {
        ringDropped++;
        return;
    }
    ring[head % RING_SAMPLES] = sample;
    __atomic_store_n(&ringHead, head + 1, __ATOMIC_RELEASE);
}

/* IMA ADPCM, as the browser decodes it */
static const int16_t stepTable[89] = {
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
static const int8_t indexTable[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

static uint8_t adpcmEncode(int16_t sample)
{
    int32_t step = stepTable[adpcmIndex];
    int32_t diff = sample - adpcmPred;
    uint8_t code = 0;
    if (diff < 0) {
        code = 8;
        diff = -diff;
    }
    /* The decoder's reconstruction, followed exactly */
    int32_t delta = step >> 3;
    if (diff >= step) {
        code |= 4;
        diff -= step;
        delta += step;
    }
    if (diff >= step >> 1) {
        code |= 2;
        diff -= step >> 1;
        delta += step >> 1;
    }
    if (diff >= step >> 2) {
        code |= 1;
        delta += step >> 2;
    }
    int32_t pred = adpcmPred + ((code & 8) ? -delta : delta);
    if (pred > 32767)
        pred = 32767;
    if (pred < -32768)
        pred = -32768;
    adpcmPred = (int16_t)pred;
    int idx = adpcmIndex + indexTable[code & 7];
    adpcmIndex = (int8_t)((idx < 0) ? 0 : (idx > 88) ? 88 : idx);
    return code;
}

/* CRC-16/CCITT-FALSE, as the baseband dump */
static uint16_t crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (int b = 0; b < 8; b++)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) :
                                   (uint16_t)(crc << 1);
    }
    return crc;
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

/** Frame the payload already in packet + HEADER_SIZE, and encode it */
static void frame(uint8_t type, size_t n)
{
    packet[0] = type;
    packet[1] = PCLINK_VERSION;
    put16(packet + 2, (uint16_t)n);
    put16(packet + HEADER_SIZE + n, crc16(packet, HEADER_SIZE + n));
    size_t len = HEADER_SIZE + n + 2;

    memcpy(wire, magic, sizeof(magic));
    size_t w = sizeof(magic);
    uint32_t acc = 0;
    unsigned int bits = 0;
    for (size_t i = 0; i < len; i++) {
        acc |= (uint32_t)packet[i] << bits;
        bits += 8;
        while (bits >= 7) {
            wire[w++] = (uint8_t)(0x80 | (acc & 0x7F));
            acc >>= 7;
            bits -= 7;
        }
    }
    if (bits > 0)
        wire[w++] = (uint8_t)(0x80 | (acc & 0x7F));
    wireLen = w;
    wireSent = 0;
}

static void audioPacket(uint32_t count, long long now)
{
    uint8_t *p = packet + HEADER_SIZE;
    uint8_t flags = 0;
    if (now - lastAudio > RESTART_MS) {
        flags |= PCLINK_AUDIO_RESTART;
        adpcmPred = 0;
        adpcmIndex = 0;
    }
    put16(p, audioSeq++);
    put16(p + 2, (uint16_t)count);
    put16(p + 4, (uint16_t)adpcmPred);
    p[6] = (uint8_t)adpcmIndex;
    p[7] = flags;
    uint8_t *out = p + 8;
    uint32_t tail = ringTail;
    for (uint32_t i = 0; i < count; i++) {
        uint8_t code = adpcmEncode(ring[(tail + i) % RING_SAMPLES]);
        if (i & 1)
            out[i / 2] |= (uint8_t)(code << 4);
        else
            out[i / 2] = code;
    }
    __atomic_store_n(&ringTail, tail + count, __ATOMIC_RELEASE);
    lastAudio = now;
    frame(PCLINK_AUDIO, 8 + (count + 1) / 2);
}

/* The status or info text, field by field */
static char *statusText;
static size_t statusLen;
static size_t statusCap;

static void field(const char *key, const char *fmt, ...)
{
    if (statusLen + 2 >= statusCap)
        return;
    size_t savedLen = statusLen;
    int n = snprintf(statusText + statusLen, statusCap - statusLen,
                     "%s%s=", statusLen ? "\t" : "", key);
    if (n < 0 || statusLen + (size_t)n >= statusCap) {
        statusText[savedLen] = '\0';
        return;
    }
    statusLen += (size_t)n;
    va_list ap;
    va_start(ap, fmt);
    n = vsnprintf(statusText + statusLen, statusCap - statusLen, fmt, ap);
    va_end(ap);
    if (n < 0 || statusLen + (size_t)n >= statusCap) {
        statusLen = savedLen;
        statusText[savedLen] = '\0';
        return;
    }
    size_t end = statusLen + (size_t)n;
    /* Names: no tabs or control characters in a value */
    for (size_t i = statusLen; i < end; i++)
        if ((unsigned char)statusText[i] < 0x20
            || (unsigned char)statusText[i] > 0x7E)
            statusText[i] = ' ';
    statusLen = end;
}

static void name(const char *key, const char *value)
{
    if (value != NULL && value[0] != '\0')
        field(key, "%s", value);
}

#ifdef CONFIG_TETRA
/**
 * The list's TETRA channel on a frequency, as the screen names the cell.
 * The list only (read-only flash), not the FM channels saved on the radio.
 */
static bool tetraChannelName(uint32_t freq, char *buf, size_t len)
{
    struct chlistChannel ch;
    for (size_t i = 0; chlist_channel(i, &ch); i++) {
        if (ch.mode == OPMODE_TETRA && ch.rxHz == freq && ch.name != NULL) {
            snprintf(buf, len, "%s", ch.name);
            return true;
        }
    }
    return false;
}
#endif

/** DMR and NXDN's DEC bar, as the screen: full at 12% symbol error, empty
 * at 40% */
static __attribute__((unused)) unsigned decLevel(bool locked,
                                                 unsigned symbolError)
{
    if (!locked || symbolError >= 40)
        return 0;
    return symbolError <= 12 ? 255 : (40 - symbolError) * 255 / 28;
}

#ifdef CONFIG_TETRA
/* The neighbour and measurement lists, built before they go in a field */
static char list[320] __attribute__((section(".psram_section")));

/** A name in a list: no separators in it */
static void listName(char *at, size_t len, const char *name)
{
    snprintf(at, len, "%s", name ? name : "");
    for (; *at; at++)
        if (*at == '|' || *at == ':')
            *at = ' ';
}

/**
 * Name of a cell, as the screen names it: its location area's, else the
 * list's one channel on its carrier without the carrier number, else
 * "LA n".
 */
static void cellName(uint16_t la, uint32_t dlFreq, char *buf, size_t len)
{
    const char *laName = tetraIds_laName(la);
    if (laName != NULL) {
        snprintf(buf, len, "%s", laName);
        return;
    }
    struct chlistChannel ch;
    unsigned matches = 0;
    for (size_t i = 0; chlist_channel(i, &ch); i++) {
        if (ch.mode != OPMODE_TETRA || ch.rxHz != dlFreq || ch.name == NULL)
            continue;
        if (matches++ == 0)
            snprintf(buf, len, "%s", ch.name);
    }
    if (matches == 1) {
        size_t n = strlen(buf);
        if (n > 2 && buf[n - 2] == ' ' && buf[n - 1] >= '0'
            && buf[n - 1] <= '9')
            buf[n - 2] = '\0';
        return;
    }
    snprintf(buf, len, "LA %u", la);
}
#endif

/** The slower facts, once a second */
static void infoPacket(long long now)
{
    statusText = (char *)packet + HEADER_SIZE;
    statusLen = 0;
    statusCap = INFO_MAX;

    field("bat", "%u", state.charge);
#ifdef GIT_VERSION
    {
        const char *ver = GIT_VERSION;
        if (strncmp(ver, "ultra62-", 8) == 0)
            ver += 8;
        else if (strncmp(ver, "super62-", 8) == 0)
            ver += 8;
        field("ver", "%s", ver);
    }
#endif
    {
        char crashBuf[80];
        if (platform_lastCrash(crashBuf, sizeof(crashBuf)))
            field("crash", "%s", crashBuf);
    }
#ifdef C62_PCLINK_CMD
    {
        static const char letters[] = "?FDMTN PYSG";
        uint8_t modes[11];
        char ctl[sizeof(modes) + 1];
        uint8_t n = ui_modesBuiltIn(modes, sizeof(modes));
        for (uint8_t i = 0; i < n; i++)
            ctl[i] = modes[i] < sizeof(letters) - 1 ? letters[modes[i]] : '?';
        ctl[n] = '\0';
        field("ctl", "%s", ctl);
        field("cmds", "%lu", (unsigned long)pclink_commandCount());
        /* Modes the computer's microphone can transmit in */
        char txa[8];
        size_t t = 0;
        txa[t++] = 'F';
#if defined(CONFIG_DMR_TX) && defined(CONFIG_DMR_VOICE)                        \
    && defined(CONFIG_DMR_TX_VOICE)
        txa[t++] = 'D';
#endif
#if defined(CONFIG_NXDN_TX) && defined(CONFIG_DMR_VOICE)                       \
    && defined(CONFIG_DMR_TX_VOICE)
        txa[t++] = 'N';
#endif
#if defined(CONFIG_P25_TX) && defined(CONFIG_P25_TX_VOICE)
        txa[t++] = 'P';
#endif
#if defined(CONFIG_YSF_TX) && defined(CONFIG_YSF_VOICE)                        \
    && defined(CONFIG_DMR_TX_VOICE)
        txa[t++] = 'Y';
#endif
#if defined(CONFIG_DSTAR_TX) && defined(CONFIG_DSTAR_TX_VOICE)
        txa[t++] = 'S';
#endif
        txa[t] = '\0';
        field("txa", "%s", txa);
    }
#endif
    /* Emit compact APRS & Pager fields BEFORE variable-length mode lists so
     * a full TETRA cell can never truncate ax / axn / aprs / pager. */
    bool modeOverridden = false;
#ifdef CONFIG_APRS
    if (aprs_requested())
        modeOverridden = true;
    field("aprs", "%d", aprs_requested() ? 1 : 0);
    field("af", "%lu", (unsigned long)aprs_frequency());
    field("arx", "%lu", (unsigned long)aprs_rxTotal());
    field("atx", "%lu", (unsigned long)aprs_txTotal());
#ifdef C62_PCLINK_CMD
    {
        uint32_t lines;
        const char *result = pclink_aprsTxResult(&lines);
        field("ax", "%s", result);
        field("axn", "%lu", (unsigned long)lines);
    }
#endif
#endif
#ifdef CONFIG_PAGER
    if (pager_requested())
        modeOverridden = true;
    field("pager", "%d", pager_requested() ? 1 : 0);
    field("pf", "%lu", (unsigned long)pager_frequency());
    field("prx", "%lu", (unsigned long)pager_rxTotal());
#endif
    if (!modeOverridden) switch (state.channel.mode) {
#ifdef CONFIG_TETRA
        case OPMODE_TETRA: {
            char cell[CPS_STR_SIZE + 1];
            tetra_getStatus(&tetra);
            if (tetra.sysinfo) {
                field("dl", "%lu", (unsigned long)tetra.dlFreq);
                cellName(tetra.la, tetra.dlFreq, cell, sizeof(cell));
                field("dln", "%s", cell);
                field("la", "%u", tetra.la);
            }
            if (tetra.cell) {
                field("mcc", "%u", tetra.mcc);
                field("mnc", "%u", tetra.mnc);
                field("cc", "%u", tetra.colourCode);
            }
            field("load", "%u", tetra.load);
            field("aenc", "%d", tetra.airEncryption);
            field("srch", "%d", tetra.searching);
            field("roam", "%u", tetra.roamState);
            if (tetra.followHz)
                field("fol", "%lu", (unsigned long)tetra.followHz);
            if (tetra.cellChanged != 0) {
                field("mv", "%lu", (unsigned long)(now - tetra.cellChanged));
                if (tetra.prevDlFreq != 0) {
                    field("pdl", "%lu", (unsigned long)tetra.prevDlFreq);
                    cellName(tetra.prevLa, tetra.prevDlFreq, cell,
                             sizeof(cell));
                    field("pdln", "%s", cell);
                }
            }
            field("pe", "%u", tetra.phaseErr);
            field("cfo", "%d", tetra.carrierHz);
            field("ovr", "%u", tetra.overruns);
            field("rsy", "%u", tetra.resyncs);

            size_t n = 0;
            for (uint8_t i = 0; i < tetra.nNeighbours && n < sizeof(list) - 48;
                 i++) {
                const struct tetraStatusNeighbour *nb = &tetra.neighbour[i];
                char nm[CPS_STR_SIZE + 1] = "";
                if (!tetraChannelName(nb->freq, nm, sizeof(nm)))
                    nm[0] = '\0';
                n += (size_t)snprintf(list + n, sizeof(list) - n,
                                      "%s%lu:%u:%u:", n ? "|" : "",
                                      (unsigned long)nb->freq, nb->la,
                                      nb->load);
                listName(list + n, sizeof(list) - n, nm);
                n += strlen(list + n);
            }
            if (n)
                field("nb", "%s", list);

            n = 0;
            for (uint8_t i = 0; i < tetra.nMeasured && n < sizeof(list) - 48;
                 i++) {
                const struct tetraStatusMeasured *m = &tetra.measured[i];
                char nm[CPS_STR_SIZE + 1] = "";
                if (!tetraChannelName(m->freq, nm, sizeof(nm)))
                    nm[0] = '\0';
                n += (size_t)snprintf(list + n, sizeof(list) - n,
                                      "%s%lu:%d:", n ? "|" : "",
                                      (unsigned long)m->freq, m->rssi);
                listName(list + n, sizeof(list) - n, nm);
                n += strlen(list + n);
            }
            if (n) {
                field("ms", "%s", list);
                field("msa", "%lu", (unsigned long)(now - tetra.measuredTime));
            }

            uint16_t year, day;
            uint32_t sec;
            bool local;
            if (tetraStatus_timeNow(&year, &day, &sec, &local))
                field("nt", "%02lu:%02lu:%02lu%c",
                      (unsigned long)(sec / 3600 % 24),
                      (unsigned long)(sec / 60 % 60), (unsigned long)(sec % 60),
                      local ? 'L' : 'U');

            if (tetra.sdsSrc != 0) {
                /* The whole text, as the message store keeps it
                 * (127 letters), not line 1's 63 */
                struct tetraMessage msg;
                if (tetraStatus_messageCount() > 0
                    && tetraStatus_message(0, &msg)) {
                    field("sds", "%s", msg.text);
                    field("sdsd", "%lu", (unsigned long)msg.dst);
                } else {
                    field("sds", "%s", tetra.sds);
                }
                field("sdss", "%lu", (unsigned long)tetra.sdsSrc);
                if (tetraIds_nameOf(tetra.sdsSrc, cell, sizeof(cell)))
                    field("sdsn", "%s", cell);
                field("sdsa", "%lu", (unsigned long)(now - tetra.sdsTime));
            }
            if (tetraIds_filterCount() > 1) {
                name("flt", tetraIds_filterName(tetraIds_selectedFilter()));
                field("flti", "%u", (unsigned)tetraIds_selectedFilter());
            }
            uint32_t held = tetraIds_held();
            if (held != 0) {
                field("hold", "%lu", (unsigned long)held);
                if (tetraIds_nameOf(held, cell, sizeof(cell)))
                    field("holdn", "%s", cell);
            }
            break;
        }
#endif
#ifdef CONFIG_DMR_RX
        case OPMODE_DMR:
            dmr_getStatus(&dmr);
            field("se", "%u", dmr.symbolError);
            field("inv", "%d", dmr.inverted);
            field("good", "%lu", (unsigned long)dmr.goodBursts);
            field("bad", "%lu", (unsigned long)dmr.badBursts);
            break;
#endif
#ifdef CONFIG_NXDN_RX
        case OPMODE_NXDN:
            nxdn_getStatus(&nxdn);
            field("se", "%u", nxdn.symbolError);
            field("inv", "%d", nxdn.inverted);
            field("good", "%lu", (unsigned long)nxdn.goodFrames);
            field("bad", "%lu", (unsigned long)nxdn.badFrames);
            break;
#endif
#ifdef CONFIG_P25
        case OPMODE_P25:
            p25_getStatus(&p25);
            field("se", "%u", p25.symbolError);
            field("inv", "%d", p25.inverted);
            field("good", "%lu", (unsigned long)p25.goodFrames);
            field("bad", "%lu", (unsigned long)p25.badFrames);
            field("tsbk", "%u", (unsigned)p25.ccQuality);
            break;
#endif
#ifdef CONFIG_YSF
        case OPMODE_YSF:
            ysf_getStatus(&ysf);
            field("se", "%u", ysf.symbolError);
            field("inv", "%d", ysf.inverted);
            field("good", "%lu", (unsigned long)ysf.goodFrames);
            field("bad", "%lu", (unsigned long)ysf.badFrames);
            break;
#endif
#ifdef CONFIG_DSTAR
        case OPMODE_DSTAR:
            dstarStatus_get(&dstar);
            field("se", "%u", (unsigned)dstar.symErr);
            field("inv", "%d", dstar.inverted ? 1 : 0);
            field("good", "%lu", (unsigned long)dstar.good);
            field("bad", "%lu", (unsigned long)dstar.bad);
            break;
#endif
        default:
            break;
    }
    lastInfo = now;
    frame(PCLINK_INFO, statusLen);
}

/** The noise reduction of the FM mode, of the last second */
static void nrStatus(bool am)
{
    struct rxNrStats nr;
    pthread_mutex_lock(&state_mutex);
    uint8_t level = settings_rxNr(&state.settings, am);
    pthread_mutex_unlock(&state_mutex);
    audio_getRxNrStats(&nr);

    /* Set, but with nothing to listen to: waiting */
    if (level == 0 || nr.am != am)
        memset(&nr, 0, sizeof(nr));
    uint8_t run = (level != 0 && nr.state == 0) ? 1 : nr.state;
    unsigned long done = (nr.samples == 0) ? 0
                                           : 100ul * nr.done / nr.samples;
    field("aiam", "%d", am);
    field("ai", "%u", (unsigned)run);
    field("aib", "adaptive");
    field("aiw", "%lu", done);
    field("ail", "%lu", (nr.samples == 0) ? 0ul : 100ul - done);
    field("ain", "%lu", (unsigned long)nr.frames);
    field("ais", "%lu", (unsigned long)nr.samples);
    field("aic", "%lu", (unsigned long)nr.changed);
    field("aid", "%lu", (unsigned long)nr.in);
    field("aio", "%lu", (unsigned long)nr.out);
    field("aim", "%lu", (unsigned long)((nr.maxUs + 999) / 1000));
}

/**
 * Build the status; send it if it changed since the last one (its time
 * aside), or if the last one is old.
 *
 * @return whether a packet is ready.
 */
static bool statusPacket(long long now)
{
    statusText = (char *)packet + HEADER_SIZE;
    statusLen = 0;
    statusCap = STATUS_MAX;

    uint8_t mode = state.channel.mode;
    rtxStatus_t rtx = rtx_getCurrentStatus();
    static const char modes[] = "?FDMTN PYSG";
    char nameBuf[CPS_STR_SIZE + 1];
    memcpy(nameBuf, state.channel.name, CPS_STR_SIZE);
    nameBuf[CPS_STR_SIZE] = '\0';

    uint32_t freq = state.channel.rx_frequency;
    bool memory = true;
#ifdef CONFIG_APRS
    if (aprs_requested()) {
        mode = OPMODE_APRS;
        freq = aprs_frequency();
        memory = false;
        nameBuf[0] = '\0';
    }
#endif
#ifdef CONFIG_PAGER
    if (pager_requested()) {
        mode = OPMODE_PAGER;
        freq = pager_frequency();
        memory = false;
        nameBuf[0] = '\0';
    }
#endif
#ifdef CONFIG_TETRA
    if (mode == OPMODE_TETRA) {
        tetra_getStatus(&tetra);
        if (tetra.tunedHz != 0 && tetra.tunedHz != freq) {
            freq = tetra.tunedHz;
            memory = false;
            if (!tetraChannelName(freq, nameBuf, sizeof(nameBuf)))
                nameBuf[0] = '\0';
        }
    }
#endif
#ifdef CONFIG_P25
    if (mode == OPMODE_P25) {
        p25_getStatus(&p25);
        if (p25.tunedHz != 0 && p25.tunedHz != freq)
            freq = p25.tunedHz;
    }
#endif

    field("t", "%lu", (unsigned long)now);
    field("m", "%c", mode < sizeof(modes) - 1 ? modes[mode] : '?');
    field("f", "%lu", (unsigned long)freq);
    field("r", "%d", (int)rtx_getRssi());
    name("ch", nameBuf);
    if (memory)
        field("cn", "%u", (unsigned)state.channel_number);
    field("tx", "%d", rtx.opStatus == TX);
    field("ad", "%lu", (unsigned long)ringDropped);
    /* Memory mode or VFO, for the page's copy of the screen */
    field("vm", "%d", state.settings.memChannel != 0);

    /* What the FM and M17 screens show on line 1 (_ui_drawFmInfo()) */
    if (mode == OPMODE_FM || mode == OPMODE_M17) {
        const channel_t *ch = &state.channel;
        field("bw", "%u", (ch->bandwidth == BW_12_5) ? 125u : 250u);
        field("pw", "%lu", (unsigned long)ch->power);
        field("ro", "%d", ch->rx_only || airband_isAm(ch->rx_frequency));
        field("txf", "%lu", (unsigned long)ch->tx_frequency);
        field("st", "%lu", (unsigned long)freq_steps[state.step_index]);
        if (mode == OPMODE_FM) {
            char tone[12];
            field("tte", "%d", ch->fm.txToneEn);
            field("rte", "%d", ch->fm.rxToneEn);
            _ui_toneName(tone, sizeof(tone), ch->fm.txTone, ch->txDcs,
                         ch->txDcsInv);
            field("tt", "%s", tone);
            _ui_toneName(tone, sizeof(tone), ch->fm.rxTone, ch->rxDcs,
                         ch->rxDcsInv);
            field("rt", "%s", tone);
            field("tdcs", "%d", ch->txDcs);
            /* The squelch's readings, as the transceiver gives them */
            struct rxQuality q;
            c62_getRxQuality(&q);
            field("rr", "%u", (unsigned)q.rssi);
            field("n", "%u", (unsigned)q.noise);
            field("g", "%u", (unsigned)q.glitch);
            nrStatus(airband_isAm(freq));
        }
    }

    switch (mode) {
#ifdef CONFIG_TETRA
        case OPMODE_TETRA: {
            char buf[40];
            field("rx", "%d", tetra.call);
            field("sync", "%d", tetra.sync);
            field("sl", "%u", rssiToSlevel(rtx_getRssi()));
            /* As the screen: full at 10% phase error, empty at 45% */
            field("dec", "%u",
                  (tetra.sync && tetra.phaseErr < 45) ?
                      (tetra.phaseErr <= 10 ?
                           255 :
                           (45 - tetra.phaseErr) * 255 / 35) :
                      0);
            if (tetra.cell) {
                field("mcc", "%u", tetra.mcc);
                field("mnc", "%u", tetra.mnc);
            }
            if (tetra.sysinfo) {
                field("la", "%u", tetra.la);
                name("lan", tetraIds_laName(tetra.la));
            }
            field("call", "%d", tetra.call);
            if (!tetra.call)
                break;
            field("g", "%d", tetra.callGroup);
            field("enc", "%d", tetra.callEncrypted);
            field("alarm", "%d", tetra.callAlarm);
            field("voice", "%d", tetra.voice);
            if (tetra.voice && tetra.txStart != 0)
                field("va", "%lu", (unsigned long)(now - tetra.txStart));
            field("cid", "%u", tetra.callId);
            if (tetra.callDst) {
                field("dst", "%lu", (unsigned long)tetra.callDst);
                if (tetraIds_nameOf(tetra.callDst, buf, sizeof(buf)))
                    name("dstn", buf);
                field("prio", "%u", tetraIds_priority(tetra.callDst));
            }
            if (tetra.talker) {
                field("src", "%lu", (unsigned long)tetra.talker);
                if (tetraIds_nameOf(tetra.talker, buf, sizeof(buf)))
                    name("srcn", buf);
            }
            break;
        }
#endif
#ifdef CONFIG_DMR_RX
        case OPMODE_DMR: {
            dmr_getStatus(&dmr);
            const struct dmrStatusCall *c = dmr_shownCall(&dmr, now);
            bool on = c != NULL && c->active;
            field("rx", "%d", on);
            field("lock", "%d", dmr.locked);
            field("sl", "%u", rssiToSlevel(rtx_getRssi()));
            field("dec", "%u", decLevel(dmr.locked, dmr.symbolError));
            if (dmr.ccKnown)
                field("cc", "%u", dmr.colourCode);
            field("call", "%d", on);
            field("bs", "%d", dmr.sync == DMR_SYNC_BS);
            field("ts1", "%d", dmr.slot[1].active);
            field("ts2", "%d", dmr.slot[2].active);
            /* The call on the screen: still on, or just ended */
            if (c == NULL)
                break;
            field("shw", "1");
            field("ca", "%lu", (unsigned long)(now - c->start));
            field("slot", "%u", c->call.slot);
            field("ccc", "%u", c->call.colourCode);
            field("late", "%d", c->call.lateEntry);
            field("enc", "%d", c->call.encrypted);
            field("emg", "%d",
                  c->call.ids && (c->call.options & DMR_OPT_EMERGENCY));
            if (c->call.ids) {
                field("g", "%d", c->call.group);
                field("dst", "%lu", (unsigned long)c->call.dst);
                name("dstn", chlist_dmrName(c->call.dst));
                field("src", "%lu", (unsigned long)c->call.src);
                name("srcn", chlist_dmrName(c->call.src));
            }
            break;
        }
#endif
#ifdef CONFIG_NXDN_RX
        case OPMODE_NXDN: {
            nxdn_getStatus(&nxdn);
            const struct nxdnStatusCall *c = nxdn_shownCall(&nxdn, now);
            bool on = c != NULL && c->active;
            field("rx", "%d", on);
            field("lock", "%d", nxdn.locked);
            field("sl", "%u", rssiToSlevel(rtx_getRssi()));
            field("dec", "%u", decLevel(nxdn.locked, nxdn.symbolError));
            if (nxdn.ranKnown)
                field("ran", "%u", nxdn.ran);
            /* Trunked: on the control channel, or following a call */
            if (nxdn.control)
                field("cch", "1");
            if (nxdn.followHz != 0)
                field("fol", "%lu", (unsigned long)nxdn.followHz);
            if (nxdn.location != 0)
                field("loc", "%06lx", (unsigned long)nxdn.location);
            field("call", "%d", on);
            if (c == NULL)
                break;
            field("shw", "1");
            field("ca", "%lu", (unsigned long)(now - c->start));
            field("late", "%d", c->call.lateEntry);
            if (c->call.ranKnown)
                field("cran", "%u", c->call.ran);
            field("enc", "%d", c->call.cipher != 0);
            field("emg", "%d", c->call.emergency);
            if (c->call.ids) {
                field("g", "%d", c->call.group);
                field("dst", "%u", c->call.dst);
                name("dstn", chlist_nxdnName(c->call.dst));
                field("src", "%u", c->call.src);
                name("srcn", chlist_nxdnName(c->call.src));
            }
            break;
        }
#endif
#ifdef CONFIG_P25
        case OPMODE_P25: {
            const struct p25StatusCall *c = p25_shownCall(&p25, now);
            bool on = c != NULL && c->active;
            field("rx", "%d", on);
            field("lock", "%d", p25.locked);
            field("sl", "%u", rssiToSlevel(rtx_getRssi()));
            field("dec", "%u", decLevel(p25.locked, p25.symbolError));
            if (p25.nacKnown)
                field("nac", "%03X", (unsigned)(p25.nac & 0x0FFFu));
            if (p25.sysId != 0)
                field("sys", "%03X", (unsigned)(p25.sysId & 0x0FFFu));
            if (p25.rfssId != 0)
                field("rfss", "%u", (unsigned)p25.rfssId);
            if (p25.siteId != 0)
                field("site", "%u", (unsigned)p25.siteId);
            if (p25.trunked) {
                if (p25.ccLocked)
                    field("cch", "1");
                if (p25.vcHz != 0)
                    field("fol", "%lu", (unsigned long)p25.vcHz);
                field("ccq", "%u", (unsigned)p25.ccQuality);
            }
            if (p25.heldTg != 0)
                field("hold", "%u", (unsigned)p25.heldTg);
            field("call", "%d", on);
            if (c == NULL)
                break;
            field("shw", "1");
            field("ca", "%lu", (unsigned long)(now - c->start));
            field("g", "%d", c->call.group);
            field("enc", "%d", c->call.encrypted);
            if (c->call.encrypted)
                field("alg", "%s", p25Status_algName(c->call.algId));
            field("emg", "%d", c->call.emergency);
            if (c->call.ids) {
                if (c->call.group) {
                    field("dst", "%u", (unsigned)c->call.tgid);
                    name("dstn", chlist_p25TgName(c->call.tgid, NULL));
                } else {
                    field("dst", "%lu", (unsigned long)c->call.dst);
                    name("dstn", chlist_p25RidName(c->call.dst));
                }
                if (c->call.src != 0) {
                    field("src", "%lu", (unsigned long)c->call.src);
                    name("srcn", chlist_p25RidName(c->call.src));
                }
            }
            break;
        }
#endif
#ifdef CONFIG_YSF
        case OPMODE_YSF: {
            ysf_getStatus(&ysf);
            const struct ysfStatusCall *c = ysf_shownCall(&ysf, now);
            bool on = c != NULL && c->active;
            field("rx", "%d", on);
            field("lock", "%d", ysf.locked);
            field("sl", "%u", rssiToSlevel(rtx_getRssi()));
            field("dec", "%u", decLevel(ysf.locked, ysf.symbolError));
            field("call", "%d", on);
            if (c == NULL)
                break;
            field("shw", "1");
            field("ca", "%lu", (unsigned long)(now - c->start));
            field("dgid", "%u", (unsigned)c->call.dgId);
            field("dt", "%u", (unsigned)c->call.dt);
            name("src", c->call.src);
            name("dst", c->call.dst);
            name("up", c->call.up);
            name("dn", c->call.down);
            break;
        }
#endif
#ifdef CONFIG_DSTAR
        case OPMODE_DSTAR: {
            dstarStatus_get(&dstar);
            const struct dstarStatusCall *c = dstarStatus_shownCall(&dstar, now);
            bool on = c != NULL && c->active;
            field("rx", "%d", on);
            field("lock", "%d", dstar.lock ? 1 : 0);
            field("sl", "%u", rssiToSlevel(rtx_getRssi()));
            field("dec", "%u", decLevel(dstar.lock, (uint8_t)(dstar.symErr > 255u ? 255u : dstar.symErr)));
            field("call", "%d", on);
            if (c == NULL)
                break;
            field("shw", "1");
            field("ca", "%lu", (unsigned long)(now - c->start));
            name("src", c->call.my);
            name("dst", c->call.ur);
            name("rpt1", c->call.rpt1);
            name("rpt2", c->call.rpt2);
            if (c->call.text[0] != '\0')
                name("txt", c->call.text);
            break;
        }
#endif
        case OPMODE_M17: {
            bool on = rtx_rxSquelchOpen();
            field("rx", "%d", on);
            {
                char dst[11];
                memcpy(dst, rtx.destination_address, 10);
                dst[10] = '\0';
                name("m17d", dst);
            }
            if (on && rtx.lsfOk) {
                char text[sizeof(rtx.M17_meta_text) + 1];
                memcpy(text, rtx.M17_meta_text, sizeof(rtx.M17_meta_text));
                text[sizeof(rtx.M17_meta_text)] = '\0';
                name("mt", text);
                memcpy(text, rtx.M17_link, 10);
                text[10] = '\0';
                name("lk", text);
                memcpy(text, rtx.M17_refl, 10);
                text[10] = '\0';
                name("rf", text);
            }
            if (on && rtx.lsfOk) {
                char call[11];
                memcpy(call, rtx.M17_src, 10);
                call[10] = '\0';
                name("src", call);
                memcpy(call, rtx.M17_dst, 10);
                call[10] = '\0';
                name("dst", call);
            }
            break;
        }
        default:
            field("rx", "%d", rtx_rxSquelchOpen());
            break;
    }

    /* The time is the first field: compare what follows it */
    const char *rest = memchr(statusText, '\t', statusLen);
    size_t restLen = rest ? statusLen - (size_t)(rest - statusText) : 0;
    if (rest != NULL && restLen == lastTextLen
        && memcmp(rest, lastText, restLen) == 0
        && now - lastStatus < STATUS_REFRESH_MS)
        return false;
    if (rest != NULL) {
        memcpy(lastText, rest, restLen);
        lastTextLen = restLen;
    }
    lastStatus = now;
    frame(PCLINK_STATUS, statusLen);
    return true;
}

#ifdef C62_PCLINK_CMD
void pclink_settingsRequest(void)
{
    settingsWanted = true;
}

/**
 * The settings packet when asked for, or when the settings changed (in the
 * menus or from the computer).
 *
 * @return true if one is ready to send.
 */
static bool settingsPacket(long long now)
{
    if (!settingsWanted && now - lastSettings < SETTINGS_PERIOD_MS)
        return false;
    lastSettings = now;
    char *text = (char *)packet + HEADER_SIZE;
    size_t n = pclink_settingsText(text, SETTINGS_MAX);
    if (!settingsWanted && n == settingsSentLen
        && !memcmp(text, settingsSent, n))
        return false;
    settingsWanted = false;
    memcpy(settingsSent, text, n);
    settingsSentLen = n;
    frame(PCLINK_SETTINGS, n);
    return true;
}
#endif

/*
 * The screen, row by row: a row goes when its hash differs from the one
 * sent (rows drawn half way are sent again once finished, by the same
 * test). Runs of one colour, the colours in a palette of the packet's own.
 */
#define SCREEN_W CONFIG_SCREEN_WIDTH
#define SCREEN_H CONFIG_SCREEN_HEIGHT
/* Bytes of rows a packet: about 45 ms of the line, so the speech's packets
 * are never held up long */
#define SCREEN_BUDGET 400
#define SCREEN_PAYLOAD_MAX INFO_MAX
#define SCREEN_CHECK_MS 100
#define SCREEN_FULL_MS 15000
static uint32_t rowHash[SCREEN_H];
static bool rowSent[SCREEN_H];
static volatile bool screenAll = true;
static bool screenMore; /* The last packet left changed rows */
static long long lastScreenCheck;
static long long lastScreenFull;
/* Rows as wide runs (row, then length - 1 and colour index pairs) */
static uint8_t screenRuns[SCREEN_PAYLOAD_MAX]
    __attribute__((section(".psram_section")));

static volatile bool drawAll = true; /* Send the drawing list again */

void pclink_screenRefresh(void)
{
    screenAll = true;
    drawAll = true;
}

static uint32_t screenRowHash(const uint16_t *px)
{
    uint32_t h = 2166136261u;
    for (int x = 0; x < SCREEN_W; x++) {
        h = (h ^ (px[x] & 0xff)) * 16777619u;
        h = (h ^ (px[x] >> 8)) * 16777619u;
    }
    return h;
}

static bool pixelPacket(long long now)
{
    const uint16_t *fb = gfx_framebufferRgb565();
    if (fb == NULL)
        return false;
    if (screenAll || now - lastScreenFull >= SCREEN_FULL_MS) {
        screenAll = false;
        lastScreenFull = now;
        memset(rowSent, 0, sizeof(rowSent));
        screenMore = true;
    }
    if (!screenMore && now - lastScreenCheck < SCREEN_CHECK_MS)
        return false;
    lastScreenCheck = now;
    /* Only a frame on the display, not one being drawn (rows cleared, not
     * drawn yet, flickered on the page) */
    uint32_t seq = gfx_frameSeq();
    if (seq & 1) {
        screenMore = true;
        return false;
    }
    screenMore = false;

    static uint16_t pal[255];    /* Static: the log sender's stack is small */
    unsigned npal = 0;
    size_t used = 0;             /* In screenRuns */
    size_t narrow = 0, wide = 0; /* Bytes of the rows, each way */
    unsigned rows = 0;

    for (int r = 0; r < SCREEN_H; r++) {
        const uint16_t *px = fb + r * SCREEN_W;
        uint32_t h = screenRowHash(px);
        if (rowSent[r] && rowHash[r] == h)
            continue;

        unsigned npalBefore = npal;
        size_t at = used, nb = 1, wb = 1;
        bool fits = (at + 1 < sizeof(screenRuns));
        if (fits)
            screenRuns[at++] = (uint8_t)r;
        for (int x = 0; fits && x < SCREEN_W;) {
            uint16_t c = px[x];
            int len = 1;
            while (x + len < SCREEN_W && px[x + len] == c && len < 256)
                len++;
            unsigned idx = 0;
            while (idx < npal && pal[idx] != c)
                idx++;
            if (idx == npal) {
                if (npal == 255) {
                    fits = false;
                    break;
                }
                pal[npal++] = c;
            }
            if (at + 2 > sizeof(screenRuns)) {
                fits = false;
                break;
            }
            screenRuns[at++] = (uint8_t)(len - 1);
            screenRuns[at++] = (uint8_t)idx;
            nb += (size_t)(len + 15) / 16;
            wb += 2;
            x += len;
        }
        size_t rowsBytes = (npal <= 16) ? narrow + nb : wide + wb;
        size_t total = 4 + 2 * npal + rowsBytes;
        size_t budget = (rows == 0) ? SCREEN_PAYLOAD_MAX : SCREEN_BUDGET;
        if (!fits || total > budget) {
            npal = npalBefore;
            screenMore = true;
            break;
        }
        used = at;
        narrow += nb;
        wide += wb;
        rowHash[r] = h;
        rowSent[r] = true;
        rows++;
    }
    if (rows == 0)
        return false;
    /* Drawing began while the rows were read: not sent, read again */
    if (gfx_frameSeq() != seq) {
        for (size_t i = 0; i < used;) {
            rowSent[screenRuns[i++]] = false;
            for (int x = 0; x < SCREEN_W; i += 2)
                x += screenRuns[i] + 1;
        }
        screenMore = true;
        return false;
    }

    bool isWide = (npal > 16);
    uint8_t *p = packet + HEADER_SIZE;
    size_t n = 0;
    p[n++] = isWide ? 1 : 0;
    p[n++] = (uint8_t)SCREEN_W;
    p[n++] = (uint8_t)SCREEN_H;
    p[n++] = (uint8_t)npal;
    for (unsigned i = 0; i < npal; i++) {
#ifdef TARGET_C62
        /* Framebuffer stores big-endian RGB565; swap back to LE for PC Link */
        put16(p + n, __builtin_bswap16(pal[i]));
#else
        put16(p + n, pal[i]);
#endif
        n += 2;
    }
    for (size_t i = 0; i < used;) {
        p[n++] = screenRuns[i++]; /* The row */
        for (int x = 0; x < SCREEN_W;) {
            int len = screenRuns[i++] + 1;
            uint8_t idx = screenRuns[i++];
            x += len;
            if (isWide) {
                p[n++] = (uint8_t)(len - 1);
                p[n++] = idx;
                continue;
            }
            while (len > 0) {
                int chunk = (len > 16) ? 16 : len;
                p[n++] = (uint8_t)((idx << 4) | (chunk - 1));
                len -= chunk;
            }
        }
    }
    frame(PCLINK_SCREEN, n);
    return true;
}

/*
 * The screen as its drawing calls (gfx_displayList()): sharper and smaller
 * than its pixels, drawn on the computer at any size. A frame's list goes
 * in parts; again when it changes, every SCREEN_FULL_MS and on "@v". A
 * frame the list can't tell (too much drawn pixel by pixel) goes as pixels.
 */
#define DRAW_CHUNK 400
static uint8_t drawStage[GFX_DL_MAX] __attribute__((section(".psram_section")));
static size_t drawLen;
static size_t drawSent;
static uint16_t drawFrame;
static uint8_t drawParts, drawPart;
static bool drawSending;
static uint32_t drawHash;
static bool drawHashValid;
static bool drawWasPixels;
static long long lastDrawCheck;
static long long lastDrawFull;

static void drawNextPart(void)
{
    uint8_t *p = packet + HEADER_SIZE;
    size_t n = drawLen - drawSent;
    if (n > DRAW_CHUNK)
        n = DRAW_CHUNK;
    put16(p, drawFrame);
    p[2] = drawPart;
    p[3] = drawParts;
    memcpy(p + 4, drawStage + drawSent, n);
    drawSent += n;
    drawPart++;
    if (drawPart >= drawParts)
        drawSending = false;
    frame(PCLINK_DRAW, 4 + n);
}

static bool screenPacket(long long now)
{
    if (drawSending) {
        drawNextPart();
        return true;
    }
    bool forced = drawAll || now - lastDrawFull >= SCREEN_FULL_MS;
    if (!forced && now - lastDrawCheck < SCREEN_CHECK_MS) {
        /* Pixels still to send of a frame the list couldn't tell */
        return drawWasPixels ? pixelPacket(now) : false;
    }
    lastDrawCheck = now;

    uint32_t seq;
    int n = gfx_displayList(drawStage, sizeof(drawStage), &seq);
    if (n == GFX_DL_BUSY)
        return false;
    if (n == GFX_DL_NONE) {
        if (!drawWasPixels)
            screenAll = true; /* Every row: the page drew the list */
        drawWasPixels = true;
        drawHashValid = false;
        drawAll = false;
        return pixelPacket(now);
    }
    drawWasPixels = false;

    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++)
        h = (h ^ drawStage[i]) * 16777619u;
    if (!forced && drawHashValid && h == drawHash)
        return false;
    drawHash = h;
    drawHashValid = true;
    drawAll = false;
    if (forced)
        lastDrawFull = now;

    drawLen = (size_t)n;
    drawSent = 0;
    drawFrame++;
    drawPart = 0;
    drawParts = (uint8_t)((drawLen + DRAW_CHUNK - 1) / DRAW_CHUNK);
    if (drawParts == 0)
        drawParts = 1;
    drawSending = true;
    drawNextPart();
    return true;
}

#ifdef CONFIG_APRS
static uint32_t aprsSeq; /* The last frame sent */

/** The next APRS frame received, if there is one */
static bool aprsPacket(void)
{
    uint8_t *p = packet + HEADER_SIZE;
    size_t n = aprs_rawNext(&aprsSeq, p + 4, INFO_MAX - 4);
    if (n == 0)
        return false;
    put16(p, (uint16_t)aprsSeq);
    put16(p + 2, (uint16_t)(aprsSeq >> 16));
    frame(PCLINK_APRS, 4 + n);
    return true;
}
#endif

size_t pclink_next(uint8_t *buf, size_t len)
{
    if (wireSent == wireLen) {
        long long now = getTick();
        uint32_t head = __atomic_load_n(&ringHead, __ATOMIC_ACQUIRE);
        uint32_t avail = head - ringTail;
        if (head != lastHead) {
            lastHead = head;
            headMoved = now;
        }
        if (avail >= PCLINK_AUDIO_SAMPLES)
            audioPacket(PCLINK_AUDIO_SAMPLES, now);
        else if (avail > 0 && now - headMoved >= FLUSH_MS)
            audioPacket(avail, now);
        else {
            /* The log sender starts early in the boot: the state and the
             * rtx are not there before the radio runs */
            bool running = state.devStatus == RUNNING;
            bool ready = false;
#ifdef CONFIG_APRS
            /* Ahead of the rest: a frame is sent once, as it comes */
            if (running)
                ready = aprsPacket();
#endif
            if (!ready && running && now - lastCheck >= STATUS_PERIOD_MS) {
                lastCheck = now;
                ready = statusPacket(now);
            }
            if (!ready && running && now - lastInfo >= INFO_PERIOD_MS) {
                infoPacket(now);
                ready = true;
            }
#ifdef C62_PCLINK_CMD
            if (!ready && running)
                ready = settingsPacket(now);
#endif
            if (!ready && running)
                ready = screenPacket(now);
            if (!ready)
                return 0;
        }
    }
    size_t n = wireLen - wireSent;
    if (n > len)
        n = len;
    memcpy(buf, wire + wireSent, n);
    wireSent += n;
    return n;
}
