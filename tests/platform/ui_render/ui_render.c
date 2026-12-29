/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * UI render tool: draws the main screen with the firmware's own code
 * (openrtx/src/ui/default/ui_main.c, core/graphics.c, its fonts and the
 * layout from ui.c) for a set of receiver states, and writes each frame as
 * a PNG. Radio state and TETRA status are stubbed with example values.
 * Previews UI changes without a radio.
 *
 * The display settings come from hwconfig.h next to this file (the C62's).
 * With CPS_BUILTIN_LIST set, as for platform/drivers/CPS/cps_io_builtin.c,
 * it also draws memory mode for every channel of that list, and with
 * TETRA_ID_LIST the names of known identities and the locked screen with
 * each of its talkgroup filters.
 *
 * Build and run with scripts/c62/ui_render.sh.
 *
 * Usage: ui_render [-n MCC-MNC] [-t GSSI-ISSI] [-s scale] output_dir
 *
 *     -n  network code shown for the example cell (default 235-78)
 *     -t  called group and talker of the example calls (default 9001-320026)
 *     -s  pixel scale of the PNG files (default 4)
 */

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <zlib.h>
#include "hwconfig.h"
#include "ui/ui_default.h"
#include "rtx/rtx.h"
#include "core/graphics.h"
#include "interfaces/display.h"
#include "interfaces/cps_io.h"
#include "protocols/TETRA/TetraCalls.h"
#include "protocols/TETRA/TetraIds.h"
#include "protocols/TETRA/TetraStatus.h"
#include "protocols/DMR/DmrStatus.h"
#include "protocols/NXDN/NxdnStatus.h"
#include "core/settings.h"
#include "core/fast_copy.h"
#include "core/spectrum.h"
#include "core/bcast.h"
#include "core/dtmf.h"
#include "core/replay.h"
#include "protocols/TETRA/TetraCallRec.h"
#include "core/voicePrompts.h"
#include "core/voicePromptUtils.h"
#include "interfaces/platform.h"

/* Defined in ui.c, which is not built here */
const color_t color_black = { 0, 0, 0, 255 };
const color_t color_grey = { 60, 60, 60, 255 };
const color_t color_white = { 255, 255, 255, 255 };
const color_t yellow_fab413 = { 250, 180, 19, 255 };
layout_t layout;
state_t last_state;

/* _ui_calculateLayout(), copied from ui.c by scripts/c62/ui_render.sh */
#include "ui_layout.inc"

/* The menu entries, copied from ui.c by scripts/c62/ui_render.sh */
#include "ui_items.inc"

void _ui_drawMainVFO(ui_state_t *ui_state);
void _ui_drawMainMEM(ui_state_t *ui_state);
void _ui_drawMainVFOInput(ui_state_t *ui_state);
void _ui_drawTetraRecent(ui_state_t *ui_state);
void _ui_drawTetraRecentDetail(ui_state_t *ui_state);
void _ui_drawFastCopy(ui_state_t *ui_state);
void _ui_drawSpectrum(ui_state_t *ui_state);
void _ui_drawBcast(ui_state_t *ui_state);
void _ui_drawReplay(void);
void _ui_drawSettingsMemory(ui_state_t *ui_state);
void _ui_drawDmrRecent(ui_state_t *ui_state);

/* Menus, ui_menu.c */
void _ui_drawMenuTop(ui_state_t *ui_state);
void _ui_drawMenuChannel(ui_state_t *ui_state);
void _ui_drawCallHistory(ui_state_t *ui_state);
void _ui_drawCallHistoryDetail(ui_state_t *ui_state);
void _ui_drawCallsMenu(ui_state_t *ui_state);
void _ui_drawMenuSettings(ui_state_t *ui_state);
void _ui_drawSettingsDisplay(ui_state_t *ui_state);
void _ui_drawSettingsRadio(ui_state_t *ui_state);
void _ui_drawSettingsM17(ui_state_t *ui_state);
void _ui_drawSettingsFM(ui_state_t *ui_state);
void _ui_drawSettingsAccessibility(ui_state_t *ui_state);
void _ui_drawSettingsTetra(ui_state_t *ui_state);
void _ui_drawSettingsDmr(ui_state_t *ui_state);
void _ui_drawSettingsReset2Defaults(ui_state_t *ui_state);
void _ui_drawMenuInfo(ui_state_t *ui_state);
void _ui_drawMenuAbout(ui_state_t *ui_state);
bool _ui_drawMacroMenu(ui_state_t *ui_state);

static struct tetraStatus tetra;
static const long long now = 100000;
static const char *outDir;
static char outPath[512];
static int scale = 4;

/* ---- Stubs for the radio ---- */

/* Defined elsewhere in the firmware, not built here */
state_t state;
bool macro_latched;
const uint32_t freq_steps[] = { 1000,  5000,  6250,  10000, 12500,
                                15000, 20000, 25000, 50000, 100000,
                                8333 };

unsigned int getHeapSize()
{
    return 0;
}

unsigned int getCurrentFreeHeap()
{
    return 0;
}

const hwInfo_t *platform_getHwInfo()
{
    static const hwInfo_t info = { .name = "c62",
                                   .uhf_band = 1,
                                   .vhf_band = 1,
                                   .uhf_maxFreq = 480,
                                   .uhf_minFreq = 400,
                                   .vhf_maxFreq = 174,
                                   .vhf_minFreq = 137 };
    return &info;
}

/* No voice prompts */
void vp_flush()
{
}

void vp_play()
{
}

void vp_queuePrompt(const uint16_t prompt)
{
    (void)prompt;
}

void vp_queueStringTableEntry(const char *const *stringTableStringPtr)
{
    (void)stringTableStringPtr;
}

void vp_announceText(const char *text, const enum vpQueueFlags flags)
{
    (void)text;
    (void)flags;
}

void tetra_getStatus(struct tetraStatus *out)
{
    *out = tetra;
}

long long getTick()
{
    return now;
}

/* For roger_beep.c, which plays nothing here */
void delayMs(unsigned int mseconds)
{
    (void)mseconds;
}

void delayUs(unsigned int useconds)
{
    (void)useconds;
}

static bool pttStatus;
static struct fastCopyResult fastCopy;

/* Saved channels: slot M1 holds a repeater */
bool memch_read(uint16_t slot, channel_t *ch)
{
    if (slot != 0)
        return false;
    memset(ch, 0, sizeof(*ch));
    ch->mode = OPMODE_FM;
    ch->rx_frequency = 443150000;
    ch->tx_frequency = 448150000;
    strcpy(ch->name, "Repeater");
    return true;
}

bool memch_used(uint16_t slot)
{
    return slot == 0;
}

uint16_t memch_count(void)
{
    return 1;
}

void fastCopy_get(struct fastCopyResult *out)
{
    *out = fastCopy;
}

/* Self test: what a radio with no channel list and a dead FM chip shows */
size_t selftest_run(struct selftestItem *items, size_t max)
{
    static const struct selftestItem fake[] = {
        { "Radio chip", "answers", SELFTEST_PASS },
        { "FM chip", "ID ffff", SELFTEST_FAIL },
        { "PSRAM", "1 KB ok", SELFTEST_PASS },
        { "DSP", "started", SELFTEST_PASS },
        { "Audio", "running", SELFTEST_PASS },
        { "Battery", "7.82 V", SELFTEST_PASS },
        { "Ch list", "none", SELFTEST_INFO },
        { "Memories", "3 saved", SELFTEST_PASS },
        { "Saved calls", "12 saved", SELFTEST_PASS },
    };
    size_t n = sizeof(fake) / sizeof(fake[0]);
    if (n > max)
        n = max;
    memcpy(items, fake, n * sizeof(fake[0]));
    return n;
}

bool selftest_reg(uint16_t n, uint8_t *addr, uint16_t *value)
{
    if (n >= 0x80)
        return false;
    *addr = (uint8_t)n;
    if (value != NULL)
        *value = (uint16_t)(n * 0x0101u ^ 0x3b20u);
    return true;
}

void audio_setMicMonitor(bool on)
{
    (void)on;
}

/* Saved TETRA calls: three, the middle one playing */
static uint16_t savedCount;
static bool savedPlaying;

uint16_t callStore_count(void)
{
    return savedCount;
}

bool callStore_info(uint16_t n, struct callStoreInfo *out)
{
    static const struct callStoreInfo calls[] = {
        { 54,
          101011,
          { 6053, 6120 },
          1500,
          30,
          2026,
          322,
          59460,
          CALLSTORE_GROUP | CALLSTORE_LOCAL_TIME },
        { 53,
          100004,
          { 5217 },
          620,
          30,
          2026,
          322,
          59345,
          CALLSTORE_GROUP | CALLSTORE_LOCAL_TIME },
        { 52, 101011, { 6053 }, 2410, 28, 0, 0, 0, CALLSTORE_GROUP },
        /* The other modes', for the call history: DMR, FM, M17 */
        { 51,
          3020,
          { 3021234 },
          150,
          0,
          2026,
          322,
          59000,
          CALLSTORE_GROUP | CALLSTORE_LOCAL_TIME
              | (OPMODE_DMR << CALLSTORE_MODE_SHIFT) },
        { 50,
          462562500,
          { 0 },
          275,
          0,
          2026,
          322,
          58800,
          CALLSTORE_LOCAL_TIME | (OPMODE_FM << CALLSTORE_MODE_SHIFT) },
        { 49,
          0,
          { 2727984062u, 0 },
          90,
          0,
          0,
          0,
          0,
          OPMODE_M17 << CALLSTORE_MODE_SHIFT },
        { 48,
          146520000,
          { 0 },
          100,
          0,
          0,
          0,
          0,
          OPMODE_FM << CALLSTORE_MODE_SHIFT },
    };
    if (n >= savedCount || n >= sizeof(calls) / sizeof(calls[0]))
        return false;
    *out = calls[n];
    return true;
}

/* Saved calls: none recorded since power on; the network says Nov 19, 16:36 */
bool tetraCallRec_heardAt(uint32_t seq, long long *tick)
{
    (void)seq;
    (void)tick;
    return false;
}

bool tetraStatus_timeNow(uint16_t *year, uint16_t *day, uint32_t *sec,
                         bool *local)
{
    *year = 2026;
    *day = 322;
    *sec = 59760;
    *local = true;
    return true;
}

bool tetraCallRec_playing(uint32_t *seq, uint16_t *played, uint16_t *length)
{
    *seq = 53;
    *played = 7;
    *length = 18;
    return savedPlaying;
}

/* Instant replay and DTMF: what the screens show */
static struct replayStatus replay;
static const char *dtmfKeys = "";

void replay_get(struct replayStatus *out)
{
    *out = replay;
}

/* The call history's transmissions: a DMR call, an FM channel, a VFO */
bool replay_info(uint8_t index, struct replayInfo *out)
{
    memset(out, 0, sizeof(*out));
    switch (index) {
        case 1:
            out->tag.mode = OPMODE_DMR;
            out->tag.hz = 462700000;
            strcpy(out->tag.channel, "Home Channel");
            out->tag.ids = true;
            out->tag.group = true;
            out->tag.src = 3021234;
            out->tag.dst = 3020;
            out->start = now - 45000;
            out->seconds = 6;
            break;
        case 2:
            out->tag.mode = OPMODE_FM;
            out->tag.hz = 462562500;
            strcpy(out->tag.channel, "GMRS 1");
            out->start = now - 130000;
            out->seconds = 11;
            break;
        case 3:
            out->tag.mode = OPMODE_FM;
            out->tag.hz = 146520000;
            out->start = now - 600000;
            out->seconds = 4;
            break;
        case 4:
            out->tag.mode = OPMODE_TETRA;
            out->tag.hz = 423762500;
            strcpy(out->tag.channel, "Downtown");
            out->tag.ids = true;
            out->tag.group = true;
            out->tag.src = 2001;
            out->tag.dst = 1001;
            out->start = now - 200000;
            out->seconds = 9;
            break;
        case 5:
            out->tag.mode = OPMODE_TETRA;
            out->tag.hz = 423762500;
            out->tag.ids = true;
            out->tag.group = true;
            out->tag.dst = 9999;
            out->start = now - 400000;
            out->seconds = 3;
            break;
        default:
            return false;
    }
    out->whole = true;
    return true;
}

const char *dtmf_sent(void)
{
    return dtmfKeys;
}

/* Broadcast FM: what the screen shows */
static struct bcastStatus bcast;

void bcast_get(struct bcastStatus *out)
{
    *out = bcast;
}

static struct spectrumSweep sweep;

void spectrum_get(struct spectrumSweep *out)
{
    *out = sweep;
}

/**
 * A made up sweep: noise, a strong signal and a weak one, each spreading
 * over the points beside it.
 */
static void fakeSweep(uint32_t center, uint32_t step)
{
    static const int16_t skirt[] = { 0, -14, -26, -34 };

    memset(&sweep, 0, sizeof(sweep));
    sweep.center = center;
    sweep.step = step;
    sweep.count = 12;
    for (int i = 0; i < SPECTRUM_BINS; i++)
        sweep.rssi[i] = (int16_t)(-127 + (i * 7 % 5));
    for (int k = -3; k <= 3; k++) {
        int a = 70 + k, b = 30 + k, d = (k < 0) ? -k : k;
        if (-68 + skirt[d] > sweep.rssi[a])
            sweep.rssi[a] = (int16_t)(-68 + skirt[d]);
        if (d < 2 && -104 + skirt[d] / 2 > sweep.rssi[b])
            sweep.rssi[b] = (int16_t)(-104 + skirt[d] / 2);
    }
}

static bool fmRxOpen;

bool platform_getPttStatus()
{
    return pttStatus;
}

uint8_t platform_getMicLevel()
{
    return 0;
}

/* An M17 call shown on the next scenes */
static bool m17Call;

rtxStatus_t rtx_getCurrentStatus()
{
    rtxStatus_t s;
    memset(&s, 0, sizeof(s));
    if (m17Call) {
        s.lsfOk = true;
        strcpy(s.M17_src, "VA3XYZ");
        strcpy(s.M17_dst, "ALL");
        strcpy(s.M17_refl, "M17-CAN C");
    }
    s.opMode = last_state.channel.mode;
    s.opStatus = pttStatus ? TX : (fmRxOpen ? RX : OFF);
    s.rxFrequency = last_state.channel.rx_frequency;
    s.txFrequency = last_state.channel.tx_frequency;
    return s;
}

bool rtx_rxSquelchOpen()
{
    return fmRxOpen;
}

const uint16_t ctcss_tone[CTCSS_FREQ_NUM] = {
    670,  693,  719,  744,  770,  797,  825,  854,  885,  915,
    948,  974,  1000, 1035, 1072, 1109, 1148, 1188, 1230, 1273,
    1318, 1365, 1413, 1462, 1514, 1567, 1598, 1622, 1655, 1679,
    1713, 1738, 1773, 1799, 1835, 1862, 1899, 1928, 1966, 1995,
    2035, 2065, 2107, 2181, 2257, 2291, 2336, 2418, 2503, 2541,
};

/* As in core/cps.c */
const uint16_t dcs_code[DCS_CODE_NUM] = {
    0023, 0025, 0026, 0031, 0032, 0036, 0043, 0047, 0051, 0053, 0054, 0065,
    0071, 0072, 0073, 0074, 0114, 0115, 0116, 0122, 0125, 0131, 0132, 0134,
    0143, 0145, 0152, 0155, 0156, 0162, 0165, 0172, 0174, 0205, 0212, 0223,
    0225, 0226, 0243, 0244, 0245, 0246, 0251, 0252, 0255, 0261, 0263, 0265,
    0266, 0271, 0274, 0306, 0311, 0315, 0325, 0331, 0332, 0343, 0346, 0351,
    0356, 0364, 0365, 0371, 0411, 0412, 0413, 0423, 0431, 0432, 0445, 0446,
    0452, 0454, 0455, 0462, 0464, 0465, 0466, 0503, 0506, 0516, 0523, 0526,
    0532, 0546, 0565, 0606, 0612, 0624, 0627, 0631, 0632, 0654, 0662, 0664,
    0703, 0712, 0723, 0731, 0732, 0734, 0743, 0754
};

/* ---- Display: the frame buffer to a PNG file ---- */

void display_init()
{
}

void display_terminate()
{
}

void display_setContrast(uint8_t contrast)
{
    (void)contrast;
}

void display_setBacklightLevel(uint8_t level)
{
    (void)level;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24;
    p[1] = v >> 16;
    p[2] = v >> 8;
    p[3] = v;
}

static void pngChunk(FILE *f, const char *type, const uint8_t *data,
                     uint32_t len)
{
    uint8_t b[4];
    uLong crc = crc32(0, (const Bytef *)type, 4);

    put32(b, len);
    fwrite(b, 1, 4, f);
    fwrite(type, 1, 4, f);
    if (len != 0) {
        fwrite(data, 1, len, f);
        crc = crc32(crc, data, len);
    }
    put32(b, (uint32_t)crc);
    fwrite(b, 1, 4, f);
}

void display_render(void *fb)
{
    static const uint8_t signature[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    const uint16_t *px = fb;
    uint32_t w = CONFIG_SCREEN_WIDTH * scale;
    uint32_t h = CONFIG_SCREEN_HEIGHT * scale;
    size_t rowLen = 1 + 3 * (size_t)w;
    uint8_t *raw = malloc(rowLen * h);
    uLongf zlen = compressBound(rowLen * h);
    uint8_t *z = malloc(zlen);
    uint8_t ihdr[13];

    /* RGB565 to RGB888, each pixel scale x scale */
    for (uint32_t y = 0; y < h; y++) {
        uint8_t *row = raw + rowLen * y;
        row[0] = 0; /* no filter */
        for (uint32_t x = 0; x < w; x++) {
            uint16_t p = px[(y / scale) * CONFIG_SCREEN_WIDTH + x / scale];
            uint8_t r = (p >> 11) & 0x1f, g = (p >> 5) & 0x3f, b = p & 0x1f;
            row[1 + 3 * x] = (r << 3) | (r >> 2);
            row[2 + 3 * x] = (g << 2) | (g >> 4);
            row[3 + 3 * x] = (b << 3) | (b >> 2);
        }
    }
    compress2(z, &zlen, raw, rowLen * h, 9);

    FILE *f = fopen(outPath, "wb");
    if (f == NULL) {
        perror(outPath);
        exit(1);
    }
    put32(ihdr, w);
    put32(ihdr + 4, h);
    ihdr[8] = 8;  /* bits per sample */
    ihdr[9] = 2;  /* RGB */
    ihdr[10] = 0; /* deflate */
    ihdr[11] = 0; /* adaptive filtering */
    ihdr[12] = 0; /* no interlace */
    fwrite(signature, 1, 8, f);
    pngChunk(f, "IHDR", ihdr, 13);
    pngChunk(f, "IDAT", z, (uint32_t)zlen);
    pngChunk(f, "IEND", NULL, 0);
    fclose(f);
    free(raw);
    free(z);
}

void display_renderRows(uint8_t startRow, uint8_t endRow, void *fb)
{
    (void)startRow;
    (void)endRow;
    display_render(fb);
}

/* ---- Scenes ---- */

enum screen {
    SCREEN_VFO,
    SCREEN_MEM,
    SCREEN_RECENT,
    SCREEN_DETAIL,
    SCREEN_FAST_COPY,
    SCREEN_SPECTRUM,
    SCREEN_BCAST,
    SCREEN_SAVED,
    SCREEN_VFO_INPUT,
    SCREEN_NONE,
    SCREEN_DMR_RECENT
};

/* Shown on the next VFO input scenes: digits typed, and their frequency */
static uint8_t inputDigits;
static uint32_t inputHz;

/* Shown on the next broadcast FM scenes */
static const char *bcastDigits = "";

/* FM scan shown on the next scenes: 0 off, 1 scanning, 2 paused */
static int scanShown;
/* The spectrum view shown */
static uint32_t specCenter;
static uint8_t specZoom;

/* Memory channel number being typed, drawn on the next scene */
static uint16_t chEntry;
/* First line shown of a scrolling screen */
static uint8_t scroll;

#ifdef CONFIG_GFX_DISPLAY_LIST
/* Next to the picture: the frame's drawing list and its pixels (.dl, .raw;
 * a .dl of one 0xff byte when it couldn't be told as a list) */
static void dumpList(void)
{
    static uint8_t buf[GFX_DL_MAX];
    char path[sizeof(outPath) + 8];
    uint32_t seq;
    int n = gfx_displayList(buf, sizeof(buf), &seq);
    snprintf(path, sizeof(path), "%.*s.dl", (int)(strlen(outPath) - 4),
             outPath);
    FILE *f = fopen(path, "wb");
    if (f != NULL) {
        if (n >= 0)
            fwrite(buf, 1, (size_t)n, f);
        else
            fputc(0xff, f);
        fclose(f);
    }
    snprintf(path, sizeof(path), "%.*s.raw", (int)(strlen(outPath) - 4),
             outPath);
    f = fopen(path, "wb");
    if (f != NULL) {
        fwrite(gfx_framebufferRgb565(), 2,
               CONFIG_SCREEN_WIDTH * CONFIG_SCREEN_HEIGHT, f);
        fclose(f);
    }
}
#else
#define dumpList() ((void)0)
#endif

static void draw(const char *name, enum screen screen)
{
    static ui_state_t ui;

    snprintf(outPath, sizeof(outPath), "%s/%s.png", outDir, name);
    memset(&ui, 0, sizeof(ui));
    ui.ch_entry = chEntry;
    ui.ch_entry_digits = (chEntry > 0) ? 1 : 0;
    ui.menu_selected = scroll;
    ui.scan_on = scanShown != 0;
    ui.scan_stopped = scanShown == 2;
    ui.scan_dir = 1;
    ui.spec_center = specCenter;
    ui.spec_zoom = specZoom;
    if (screen == SCREEN_MEM)
        _ui_drawMainMEM(&ui);
    else if (screen == SCREEN_RECENT)
        _ui_drawTetraRecent(&ui);
    else if (screen == SCREEN_DETAIL)
        _ui_drawTetraRecentDetail(&ui);
    else if (screen == SCREEN_FAST_COPY)
        _ui_drawFastCopy(&ui);
    else if (screen == SCREEN_SPECTRUM)
        _ui_drawSpectrum(&ui);
    else if (screen == SCREEN_SAVED) {
        /* The calls list, saved ones among them */
        ui.menu_selected = 1;
        _ui_drawTetraRecent(&ui);
    } else if (screen == SCREEN_VFO_INPUT) {
        ui.input_position = inputDigits;
        ui.new_rx_frequency = inputHz;
        _ui_drawMainVFOInput(&ui);
    } else if (screen == SCREEN_NONE) {
        /* Drawn by the caller */
    } else if (screen == SCREEN_BCAST) {
        strcpy(ui.bcast_digits, bcastDigits);
        _ui_drawBcast(&ui);
    } else if (screen == SCREEN_DMR_RECENT) {
        _ui_drawDmrRecent(&ui);
    } else
        _ui_drawMainVFO(&ui);
    if (replay.playing)
        _ui_drawReplay();
    gfx_render();
    dumpList();
    printf("%s\n", outPath);
}

static void scene(const char *name, bool memoryMode)
{
    /* Memory mode's number: its place in the list here, as an example */
    last_state.channel_number = last_state.channel_index + 1;
    draw(name, memoryMode ? SCREEN_MEM : SCREEN_VFO);
}

static void tetraScenes(unsigned mcc, unsigned mnc, uint32_t group,
                        uint32_t talker)
{
    uint32_t cellFreq = 392512500, prevFreq = 392612500;
    channel_t ch;

    strcpy(last_state.channel.name, "TETRA 392");
    last_state.channel_index = 4;

    /*
     * With a channel list, its first TETRA channel is the example cell, and
     * the next one of another station the cell before it
     */
    bool found = false;
    for (uint16_t i = 0; cps_readChannel(&ch, i) == 0; i++) {
        if (ch.mode != OPMODE_TETRA)
            continue;
        if (!found) {
            cellFreq = ch.rx_frequency;
            strcpy(last_state.channel.name, ch.name);
            last_state.channel_index = i;
            found = true;
        } else if (strncmp(ch.name, last_state.channel.name, 4) != 0) {
            prevFreq = ch.rx_frequency;
            break;
        }
    }

    last_state.channel.mode = OPMODE_TETRA;
    last_state.channel.rx_frequency = cellFreq;
    last_state.channel.tx_frequency = cellFreq;

    /* No signal: noise gives about 58% phase error */
    memset(&tetra, 0, sizeof(tetra));
    tetra.phaseErr = 63;
    tetra.carrierHz = -1180;
    tetra.resyncs = 1;
    last_state.rssi = -127;
    scene("tetra-1-searching", false);

    /* Locked to a cell */
    last_state.rssi = -85;
    tetra.sync = true;
    tetra.cell = true;
    tetra.sysinfo = true;
    tetra.mcc = mcc;
    tetra.mnc = mnc;
    tetra.la = 1;
    tetra.dlFreq = cellFreq;
    tetra.phaseErr = 12;
    tetra.carrierHz = -234;
    scene("tetra-2-cell", false);
    /* Saved calls: none yet, three, one playing */
    savedCount = 0;
    draw("tetra-16-saved-empty", SCREEN_SAVED);
    savedCount = 3;
    draw("tetra-16b-saved", SCREEN_SAVED);
    savedPlaying = true;
    draw("tetra-16c-saved-playing", SCREEN_SAVED);
    savedPlaying = false;

    /* Instant replay over the TETRA screen */
    replay.playing = true;
    replay.index = 1;
    replay.count = 2;
    replay.length = 7;
    replay.played = 2;
    scene("tetra-2e-replay", false);
    replay.playing = false;
    scene("tetra-2b-cell-memory", true);

    /* A memory channel number being typed */
    chEntry = 12;
    scene("tetra-2c-channel-entry", true);
    chEntry = 0;

    /* Searching for the best signal (long 0), still on the cell */
    tetra.searching = true;
    scene("tetra-2d-best-signal", false);
    tetra.searching = false;

    tetra.tunedHz = cellFreq;
    tetra.resyncs = 2;

    /* Last SDS text, from the example talker */
    tetra.sdsSrc = talker;
    strcpy(tetra.sds, "Test message from dispatch");
    tetra.sdsTime = now - 1000;
    scene("tetra-3-sds", false);
    tetra.sdsSrc = 0;

    /* Group call on the main carrier */
    tetra.call = true;
    tetra.callId = 8;
    tetra.callGroup = true;
    tetra.callDst = group;
    tetra.talker = talker;
    tetra.voice = true;
    tetra.txStart = now - 12000;
    scene("tetra-4-call", false);

    /* Call followed to another carrier */
    tetra.callId = 21;
    tetra.followHz = 392562500;
    scene("tetra-5-call-followed", false);

    /* Encrypted call, talker not known */
    tetra.followHz = 0;
    tetra.callId = 30;
    tetra.talker = 0;
    tetra.voice = false;
    tetra.callEncrypted = true;
    scene("tetra-6-call-encrypted", false);

    /* Last heard on line 1, after the call */
    tetra.call = false;
    tetra.callEncrypted = false;
    tetraCalls_init(&tetra.recent);
    tetraCalls_note(&tetra.recent, 101011, 0, true, true, false,
                    now - 47 * 60000);
    tetraCalls_note(&tetra.recent, 100020, 100253, true, true, false,
                    now - 9 * 60000);
    tetraCalls_note(&tetra.recent, 100112, 0, false, true, false,
                    now - 4 * 60000);
    tetraCalls_note(&tetra.recent, 102716, 0, true, false, true,
                    now - 3 * 60000);
    tetraCalls_note(&tetra.recent, 60002, 0, true, true, false, now - 61000);
    tetraCalls_note(&tetra.recent, group, talker, true, true, false,
                    now - 14 * 60000);
    tetraCalls_note(&tetra.recent, group, 100253, true, true, false,
                    now - 95000);
    scene("tetra-7-last-heard", false);
    /* A name too long for the line: it scrolls, the age held on the right */
    tetraCalls_note(&tetra.recent, 101011, 0, true, true, false, now - 32000);
    scene("tetra-7b-last-heard-long", false);
    draw("tetra-8-recent", SCREEN_RECENT);
    draw("tetra-8b-recent-detail", SCREEN_DETAIL);
    /* A saved call in detail: plays from here */
    scroll = 3;
    draw("tetra-8c-saved-detail", SCREEN_DETAIL);
    scroll = 0;

    /* Just moved to another cell */
    tetra.cellChanged = now - 1000;
    tetra.prevLa = 2;
    tetra.prevDlFreq = prevFreq;
    scene("tetra-12-moved", false);
    tetra.cellChanged = 0;

    /* A weak signal, still decoding; then decoding badly */
    last_state.rssi = -113;
    tetra.phaseErr = 26;
    scene("tetra-13-weak", false);
    last_state.rssi = -103;
    tetra.phaseErr = 38;
    scene("tetra-14-poor-decoding", false);
    last_state.rssi = -85;
    tetra.phaseErr = 12;

    /* Holding the last talkgroup heard */
    tetraIds_hold(group);
    scene("tetra-9-hold", false);
    tetraIds_release();

    /* An alarm call */
    tetra.call = true;
    tetra.callId = 40;
    tetra.callGroup = true;
    tetra.callDst = 60002;
    tetra.talker = 0;
    tetra.voice = true;
    tetra.txStart = now - 3000;
    tetra.callAlarm = true;
    scene("tetra-10-alarm", false);
    tetra.call = false;
    tetra.callAlarm = false;

    /* Lost: scanning the network's carriers */
    tetra.sync = false;
    tetra.searching = true;
    tetra.phaseErr = 61;
    tetra.carrierHz = -3020;
    scene("tetra-11-scanning", false);
    tetra.sync = true;
    tetra.searching = false;
    tetra.phaseErr = 12;
    tetra.carrierHz = -234;
}

/**
 * FM: idle, receiving, with tones and a repeater shift, transmitting.
 */
static void m17Scenes(void)
{
    channel_t saved = last_state.channel;

    last_state.channel.mode = OPMODE_M17;
    last_state.channel.rx_frequency = 433475000;
    last_state.channel.tx_frequency = 433475000;
    last_state.channel.power = 5000;
    last_state.rssi = -127;
    scene("m17-1-idle", false);
    last_state.rssi = -80;
    m17Call = true;
    fmRxOpen = true;
    scene("m17-2-call", false);
    m17Call = false;
    fmRxOpen = false;
    last_state.rssi = -127;
    last_state.channel = saved;
}

static void fmScenes(void)
{
    channel_t saved = last_state.channel;
    char savedName[sizeof(last_state.channel.name)];

    strcpy(savedName, last_state.channel.name);
    last_state.channel.mode = OPMODE_FM;
    last_state.channel.rx_frequency = 146520000;
    last_state.channel.tx_frequency = 146520000;
    last_state.channel.bandwidth = BW_25;
    last_state.channel.power = 5000;
    last_state.channel.fm.rxToneEn = 0;
    last_state.channel.fm.txToneEn = 0;
    strcpy(last_state.channel.name, "Calling 2m");
    last_state.channel_index = 2;
    last_state.settings.sqlLevel = 4;
    last_state.step_index = 4; /* 12.5 kHz, as at first start */
    last_state.rssi = -127;
    scene("fm-1-idle", false);
    /* The battery of the top bar in each style, full, half and low; the
     * signal bars off */
    last_state.settings.batteryStyle = BATTERY_PERCENT_IN_ICON;
    scene("battery-1-80", false);
    last_state.charge = 35;
    scene("battery-2-35", false);
    last_state.charge = 8;
    scene("battery-3-8", false);
    last_state.charge = 80;
    last_state.settings.batteryStyle = BATTERY_ICON;
    scene("battery-4-icon", false);
    last_state.settings.batteryStyle = BATTERY_PERCENT;
    scene("battery-5-percent", false);
    last_state.settings.batteryStyle = BATTERY_ICON_PERCENT;
    scene("fm-1b-idle-memory", true);
    /* Typing a frequency: 4 6 2 6 of 462.6625 */
    inputDigits = 4;
    inputHz = 462600000;
    draw("fm-1c-typing", SCREEN_VFO_INPUT);
    last_state.channel.rx_frequency = 462662500;
    last_state.channel.tx_frequency = 462662500;
    scene("fm-1d-gmrs", false);
    last_state.channel.rx_frequency = 146520000;
    last_state.channel.tx_frequency = 146520000;

    last_state.rssi = -72;
    fmRxOpen = true;
    scene("fm-2-receiving", false);

    /* A repeater: shift and tones */
    last_state.channel.rx_frequency = 443150000;
    last_state.channel.tx_frequency = 448150000;
    last_state.channel.bandwidth = BW_12_5;
    last_state.channel.fm.txToneEn = 1;
    last_state.channel.fm.rxToneEn = 1;
    last_state.channel.fm.txTone = 0;
    last_state.channel.fm.rxTone = 0;
    last_state.channel.power = 1000;
    strcpy(last_state.channel.name, "Repeater");
    last_state.rssi = -101;
    scene("fm-3-repeater-memory", true);
    /* VOX on: VOX in amber on line 1, here the longest line 1 */
    last_state.settings.voxLevel = 5;
    scene("fm-9-vox-repeater", true);
    last_state.settings.voxLevel = 0;
    fmRxOpen = false;

    pttStatus = true;
    scene("fm-4-transmitting", true);
    pttStatus = false;

    /* DTMF sent while transmitting */
    pttStatus = true;
    dtmfKeys = "123#";
    scene("fm-4b-transmitting-dtmf", true);
    dtmfKeys = "";
    pttStatus = false;

    /* Instant replay of the second last transmission */
    replay.playing = true;
    replay.index = 2;
    replay.count = 3;
    replay.length = 12;
    replay.played = 4;
    scene("fm-12-replay", true);
    replay.playing = false;

    /* A DCS channel: D023N both ways */
    last_state.channel.rxDcs = 1;
    last_state.channel.txDcs = 1;
    last_state.channel.fm.txTone = 0;
    last_state.channel.fm.rxTone = 0;
    last_state.rssi = -127;
    strcpy(last_state.channel.name, "GMRS DCS");
    last_state.channel.rx_frequency = 462562500;
    last_state.channel.tx_frequency = 462562500;
    scene("fm-5-dcs-memory", true);
    last_state.channel.rxDcs = 0;
    last_state.channel.txDcs = 0;

    /* Fast copy: listening, frequency found, found with a tone or code */
    memset(&fastCopy, 0, sizeof(fastCopy));
    fastCopy.state = FAST_COPY_FREQ;
    draw("fm-6-fast-copy-listening", SCREEN_FAST_COPY);
    fastCopy.state = FAST_COPY_TONE;
    fastCopy.hz = 446006180;
    draw("fm-6b-fast-copy-frequency", SCREEN_FAST_COPY);
    fastCopy.state = FAST_COPY_FOUND;
    fastCopy.toneFound = true;
    fastCopy.tone = 885;
    draw("fm-6c-fast-copy-ctcss", SCREEN_FAST_COPY);
    fastCopy.tone = RTX_TONE_DCS | 0023;
    draw("fm-6d-fast-copy-dcs", SCREEN_FAST_COPY);
    memset(&fastCopy, 0, sizeof(fastCopy));

    /* Scan: going through the memory channels, then stopped on one */
    last_state.channel.rx_frequency = 146520000;
    last_state.channel.tx_frequency = 146520000;
    last_state.channel.fm.txToneEn = 0;
    last_state.channel.fm.rxToneEn = 0;
    last_state.channel.power = 5000;
    strcpy(last_state.channel.name, "Calling 2m");
    last_state.rssi = -124;
    scanShown = 1;
    scene("fm-7-scanning-memory", true);
    scene("fm-7b-scanning-vfo", false);
    last_state.rssi = -72;
    fmRxOpen = true;
    scanShown = 2;
    scene("fm-7c-scan-stopped", true);
    fmRxOpen = false;
    last_state.rssi = -124;
    scene("fm-7d-scan-paused", true);
    scanShown = 0;

    /* Spectrum: 1 MHz around 146.520, then zoomed out, then the first
     * sweep not done yet */
    specCenter = 146520000;
    specZoom = SPECTRUM_ZOOM_START;
    fakeSweep(specCenter, _ui_spectrumStep(specZoom));
    draw("fm-8-spectrum", SCREEN_SPECTRUM);
    specZoom = SPECTRUM_ZOOM_START + 2;
    fakeSweep(specCenter, _ui_spectrumStep(specZoom));
    draw("fm-8b-spectrum-wide", SCREEN_SPECTRUM);
    memset(&sweep, 0, sizeof(sweep));
    draw("fm-8c-spectrum-sweeping", SCREEN_SPECTRUM);

    /* Broadcast FM: playing a saved station, seeking, typing, and the
     * channel heard instead */
    last_state.settings.bcastPreset[2] = 981;
    bcast.state = BCAST_PLAYING;
    bcast.hz = 98100000;
    bcast.rssi = 52;
    bcast.snr = 11;
    draw("fm-10-radio", SCREEN_BCAST);
    bcast.state = BCAST_SEEKING;
    bcast.hz = 101300000;
    bcast.rssi = 8;
    bcast.snr = 1;
    draw("fm-10b-radio-seeking", SCREEN_BCAST);
    bcast.state = BCAST_PLAYING;
    bcast.hz = 98100000;
    bcast.rssi = 52;
    bcast.snr = 11;
    bcastDigits = "10";
    draw("fm-10c-radio-typing", SCREEN_BCAST);
    bcastDigits = "";
    bcast.channelBusy = true;
    fmRxOpen = true;
    draw("fm-10d-radio-channel", SCREEN_BCAST);
    fmRxOpen = false;
    memset(&bcast, 0, sizeof(bcast));
    last_state.settings.bcastPreset[2] = 0;

    last_state.channel = saved;
    strcpy(last_state.channel.name, savedName);
    last_state.rssi = -85;
}

static void nxdnCallEvent(enum nxdnCallWhat what, uint16_t dst, uint16_t src,
                          uint8_t cipher, bool late, long long at)
{
    struct nxdnEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = NXDN_EV_CALL;
    ev.u.call.what = what;
    ev.u.call.call.ids = (dst != 0);
    ev.u.call.call.group = true;
    ev.u.call.call.dst = dst;
    ev.u.call.call.src = src;
    ev.u.call.call.cipher = cipher;
    ev.u.call.call.ranKnown = true;
    ev.u.call.call.ran = 0;
    ev.u.call.call.lateEntry = late;
    nxdnStatus_onEvent(&ev, at);
}

/** NXDN: listening, a carrier, a call, encrypted, after the calls */
static void nxdnScenes(void)
{
    channel_t saved = last_state.channel;
    char savedName[sizeof(last_state.channel.name)];
    struct nxdnEvent ev;
    struct nxdnLink link;

    strcpy(savedName, last_state.channel.name);
    last_state.channel.mode = OPMODE_NXDN;
    last_state.channel.rx_frequency = 161437500;
    last_state.channel.tx_frequency = 161437500;
    strcpy(last_state.channel.name, "GO14 LSW RTC");
    last_state.channel_index = 89;

    nxdnStatus_reset(161437500);
    last_state.rssi = -127;
    scene("nxdn-1-listening", false);

    memset(&ev, 0, sizeof(ev));
    ev.type = NXDN_EV_LOCK;
    ev.u.lock.locked = true;
    nxdnStatus_onEvent(&ev, now - 20000);
    memset(&link, 0, sizeof(link));
    link.error = 0.07f;
    link.goodFrames = 400;
    link.ranKnown = true;
    nxdnStatus_setLink(&link);
    last_state.rssi = -92;
    scene("nxdn-2-carrier-memory", true);

    nxdnCallEvent(NXDN_CALL_START, 240, 31415, NXDN_CIPHER_NONE, false,
                  now - 7000);
    scene("nxdn-3-call", true);
    scene("nxdn-3b-call-vfo", false);
    nxdnCallEvent(NXDN_CALL_END, 240, 31415, NXDN_CIPHER_NONE, false,
                  now - 6000);

    nxdnCallEvent(NXDN_CALL_START, 242, 2001, NXDN_CIPHER_AES, true,
                  now - 2000);
    scene("nxdn-4-encrypted", true);
    nxdnCallEvent(NXDN_CALL_END, 242, 2001, NXDN_CIPHER_AES, true, now - 45000);

    memset(&ev, 0, sizeof(ev));
    ev.type = NXDN_EV_LOCK;
    ev.u.lock.locked = false;
    nxdnStatus_onEvent(&ev, now - 40000);
    scene("nxdn-5-last-heard", true);

    /* Trunked: on OnQ's control channel, then a call followed from it */
    last_state.channel.rx_frequency = 422200000;
    last_state.channel.tx_frequency = 422200000;
    strcpy(last_state.channel.name, "OnQ CNT CC1");
    nxdnStatus_reset(422200000);
    memset(&ev, 0, sizeof(ev));
    ev.type = NXDN_EV_LOCK;
    ev.u.lock.locked = true;
    nxdnStatus_onEvent(&ev, now - 5000);
    link.ran = 1;
    nxdnStatus_setLink(&link);
    nxdnStatus_setTrunk(true, 422200000, 0, 0x0102CA);
    scene("nxdn-6-control", true);

    nxdnStatus_setTrunk(false, 422237500, 422237500, 0x0102CA);
    nxdnCallEvent(NXDN_CALL_START, 299, 1234, NXDN_CIPHER_NONE, false,
                  now - 3000);
    scene("nxdn-7-followed", true);
    nxdnCallEvent(NXDN_CALL_END, 299, 1234, NXDN_CIPHER_NONE, false,
                  now - 1000);

    last_state.channel = saved;
    strcpy(last_state.channel.name, savedName);
    last_state.rssi = -85;
}

/** A DMR receiver event at a time */
static void dmrEvent(const struct dmrEvent *ev, long long at)
{
    dmrStatus_onEvent(ev, at);
}

static void dmrCallEvent(enum dmrCallWhat what, uint8_t slot, uint32_t dst,
                         uint32_t src, bool group, bool late, bool enc,
                         long long at)
{
    struct dmrEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = DMR_EV_CALL;
    ev.u.call.what = what;
    ev.u.call.call.slot = slot;
    ev.u.call.call.colourCode = 1;
    ev.u.call.call.ids = (dst != 0);
    ev.u.call.call.group = group;
    ev.u.call.call.dst = dst;
    ev.u.call.call.src = src;
    ev.u.call.call.lateEntry = late;
    ev.u.call.call.encrypted = enc;
    dmrEvent(&ev, at);
}

/**
 * DMR: listening, a repeater idle, a group call, a private call joined
 * late, encrypted, after the calls, and the recent calls.
 */
static void dmrScenes(void)
{
    channel_t saved = last_state.channel;
    char savedName[sizeof(last_state.channel.name)];
    struct dmrEvent ev;

    strcpy(savedName, last_state.channel.name);
    last_state.channel.mode = OPMODE_DMR;
    last_state.channel.rx_frequency = 443850000;
    last_state.channel.tx_frequency = 448850000;
    strcpy(last_state.channel.name, "DMR Rptr");
    last_state.channel_index = 6;

    dmrStatus_reset(443850000);
    last_state.rssi = -127;
    scene("dmr-1-listening", false);

    memset(&ev, 0, sizeof(ev));
    ev.type = DMR_EV_LOCK;
    ev.u.lock.locked = true;
    ev.u.lock.sync = DMR_SYNC_BS;
    dmrEvent(&ev, now - 20000);
    memset(&ev, 0, sizeof(ev));
    ev.type = DMR_EV_DATA;
    ev.u.data.slot = 1;
    ev.u.data.colourCode = 1;
    ev.u.data.dataType = DMR_DT_IDLE;
    dmrEvent(&ev, now - 100);
    dmrStatus_setDemod(0.08f, false, 1200, 3);
    last_state.rssi = -88;
    scene("dmr-2-idle", false);
    scene("dmr-2b-idle-memory", true);

    dmrCallEvent(DMR_CALL_START, 1, 3020, 3021234, true, false, false,
                 now - 14000);
    scene("dmr-3-group-call", false);
    dmrCallEvent(DMR_CALL_END, 1, 3020, 3021234, true, false, false,
                 now - 9000);

    dmrCallEvent(DMR_CALL_START, 2, 3027001, 3029999, false, true, false,
                 now - 5000);
    scene("dmr-4-private-late", true);
    dmrCallEvent(DMR_CALL_END, 2, 3027001, 3029999, false, true, false,
                 now - 4500);

    dmrCallEvent(DMR_CALL_START, 1, 91, 2345678, true, false, true, now - 2000);
    scene("dmr-5-encrypted", false);
    dmrCallEvent(DMR_CALL_END, 1, 91, 2345678, true, false, true, now - 61000);

    scene("dmr-6-last-heard", false);
    draw("dmr-7-recent", SCREEN_DMR_RECENT);

    /* Transmitting: the talkgroup called, as whom, where, for how long */
    pttStatus = true;
    scene("dmr-9-transmitting", true);
    scene("dmr-9b-transmitting-vfo", false);
    pttStatus = false;

    last_state.settings.dmrSlotFilter = 1;
    last_state.settings.dmrColourCode = 2;
    scene("dmr-8-filters", false);
    last_state.settings.dmrSlotFilter = 0;
    last_state.settings.dmrColourCode = 0;

    last_state.channel = saved;
    strcpy(last_state.channel.name, savedName);
    last_state.rssi = -85;
}

/* ---- Menus ---- */

typedef void (*menuDraw)(ui_state_t *ui_state);

static void menu(const char *name, menuDraw fn, uint8_t selected)
{
    static ui_state_t ui;

    snprintf(outPath, sizeof(outPath), "%s/%s.png", outDir, name);
    memset(&ui, 0, sizeof(ui));
    ui.menu_selected = selected;
    fn(&ui);
    gfx_render();
    dumpList();
    printf("%s\n", outPath);
}

/* The call history's pages, as historyModes in ui.c */
uint8_t _ui_historyNeighbour(uint8_t mode, int dir)
{
    static const uint8_t modes[] = { OPMODE_FM, OPMODE_M17, OPMODE_TETRA,
                                     OPMODE_DMR, OPMODE_NXDN };
    const int n = sizeof(modes) / sizeof(modes[0]);
    int m = 0;
    while (m < n && modes[m] != mode)
        m++;
    if (m == n)
        return modes[0];
    return modes[(m + n + dir) % n];
}

/** The calls pages, as TETRA's: FM's, two saved */
static void historyList(ui_state_t *ui_state)
{
    savedCount = 7;
    savedPlaying = false;
    _ui_callListMode(OPMODE_FM);
    _ui_drawTetraRecent(ui_state);
}

/** TETRA's, one playing, with the * and # pages in the title */
static void historyTetra(ui_state_t *ui_state)
{
    savedCount = 7;
    savedPlaying = false;
    _ui_callListMode(OPMODE_TETRA);
    _ui_drawTetraRecent(ui_state);
}

/** M17's: a call in detail */
static void historyM17(ui_state_t *ui_state)
{
    savedCount = 7;
    _ui_callListMode(OPMODE_M17);
    _ui_drawTetraRecentDetail(ui_state);
}

/** DMR's: the call in detail, deleting it */
static void historyDmrDelete(ui_state_t *ui_state)
{
    savedCount = 7;
    _ui_callListMode(OPMODE_DMR);
    ui_state->saved_delete_armed = true;
    _ui_drawTetraRecentDetail(ui_state);
}

/** No mode saving calls */
static void historyNone(ui_state_t *ui_state)
{
    _ui_callListMode(OPMODE_NONE);
    _ui_drawTetraRecent(ui_state);
}

/** FM's: a call in detail */
static void historyFmDetail(ui_state_t *ui_state)
{
    savedCount = 7;
    _ui_callListMode(OPMODE_FM);
    _ui_drawTetraRecentDetail(ui_state);
}

/** Menu > Saved calls */
static void callsMenu(ui_state_t *ui_state)
{
    savedCount = 7;
    _ui_drawCallsMenu(ui_state);
}

/** Menu > Channels, a mode picked: its channels */
static void channelsOfFm(ui_state_t *ui_state)
{
    ui_state->channel_mode = OPMODE_FM + 1;
    _ui_drawMenuChannel(ui_state);
}

static void selfTestParts(ui_state_t *ui_state)
{
    ui_state->selftest_page = SELFTEST_PAGE_PARTS;
    ui_state->selftest_count = (uint8_t)selftest_run(ui_state->selftest_items,
                                                     SELFTEST_ITEMS);
    _ui_drawSelfTest(ui_state);
}

static void selfTestLive(ui_state_t *ui_state)
{
    ui_state->selftest_page = SELFTEST_PAGE_LIVE;
    _ui_drawSelfTest(ui_state);
}

static void selfTestKeys(ui_state_t *ui_state)
{
    ui_state->selftest_page = SELFTEST_PAGE_KEYS;
    ui_state->selftest_keys_seen = KEY_ENTER | KEY_UP | KEY_DOWN | KEY_1 | KEY_2
                                 | KEY_5 | KEY_9 | KEY_HASH | KEY_MONI;
    ui_state->selftest_keys_last = KEY_5;
    _ui_drawSelfTest(ui_state);
}

static void selfTestRegs(ui_state_t *ui_state)
{
    ui_state->selftest_page = SELFTEST_PAGE_REGS;
    ui_state->selftest_scroll = 3;
    _ui_drawSelfTest(ui_state);
}

/** Settings > FM > Memory channels after saving to slot M2 */
static void memorySaved(ui_state_t *ui_state)
{
    ui_state->mem_slot = 1;
    ui_state->mem_status = "Saved to M2";
    _ui_drawSettingsMemory(ui_state);
}

/** The actions of M1, a saved channel, Delete pressed once */
static void memoryActions(ui_state_t *ui_state)
{
    ui_state->mem_slot = 0;
    ui_state->mem_actions = true;
    ui_state->mem_action = 3;
    ui_state->mem_delete_armed = true;
    _ui_drawSettingsMemory(ui_state);
}

/** Settings > Memory, typing the name of M1 */
/** TX tone picker, CTCSS list: 67.0 in use, 88.5 selected */
static void tonePickCtcss(ui_state_t *ui_state)
{
    ui_state->tone_pick_tx = true;
    ui_state->tone_pick_kind = TP_KIND_CTCSS;
    ui_state->tone_pick_list = true;
    ui_state->tone_pick_pos = (uint16_t)_ui_tonePickFind(TP_KIND_CTCSS, "88");
    _ui_drawTonePick(ui_state);
}

/** RX tone picker, DCS inverted list: D754I, the end of the list */
static void tonePickDcs(ui_state_t *ui_state)
{
    ui_state->tone_pick_tx = false;
    ui_state->tone_pick_kind = TP_KIND_DCS_INV;
    ui_state->tone_pick_list = true;
    ui_state->tone_pick_pos = _ui_tonePickCount() - 1;
    _ui_drawTonePick(ui_state);
}

/** TX tone picker: 0 2 typed in the DCS codes */
static void tonePickTyping(ui_state_t *ui_state)
{
    ui_state->tone_pick_tx = true;
    ui_state->tone_pick_kind = TP_KIND_DCS;
    ui_state->tone_pick_list = true;
    strcpy(ui_state->tone_pick_digits, "02");
    ui_state->tone_pick_pos = (uint16_t)_ui_tonePickFind(TP_KIND_DCS, "02");
    _ui_drawTonePick(ui_state);
}

/** TX tone picker first page, the kinds: CTCSS selected, 67.0 in use */
static void tonePickKinds(ui_state_t *ui_state)
{
    ui_state->tone_pick_tx = true;
    ui_state->tone_pick_kind = TP_KIND_CTCSS;
    ui_state->tone_pick_list = false;
    _ui_drawTonePick(ui_state);
}

static void memoryNaming(ui_state_t *ui_state)
{
    ui_state->mem_naming = true;
    strcpy(ui_state->new_name, "Home rpt_");
    _ui_drawSettingsMemory(ui_state);
}

/**
 * Side key shortcuts: ui.c covers the screen in black (_ui_drawDarkOverlay)
 * and draws them on top
 */
static void macroMenu(ui_state_t *ui_state)
{
    gfx_clearScreen();
    _ui_drawMacroMenu(ui_state);
}

/**
 * The menu and the settings pages, with the default settings (the values
 * after the first power on).
 */
static void menuScenes(void)
{
    state.settings = default_settings;
    last_state.settings = default_settings;
    state.channel = last_state.channel;
    last_state.v_bat = 7600;
    state.step_index = last_state.step_index = 4; /* 12.5 kHz, as at start */

    menu("menu-01-top", _ui_drawMenuTop, 0);
    menu("menu-01b-channels", _ui_drawMenuChannel, 0);
    menu("history-1-fm", historyList, 0);
    menu("history-2-fm-detail", historyFmDetail, 0);
    menu("history-4-tetra", historyTetra, 0);
    menu("history-5-m17-detail", historyM17, 0);
    menu("history-6-dmr-delete", historyDmrDelete, 0);
    menu("history-7-none", historyNone, 0);
    _ui_callListMode(OPMODE_TETRA);
    menu("history-3-saved-calls", callsMenu, 0);
    menu("menu-01c-channels-analog", channelsOfFm, 0);
    menu("menu-02-top-about", _ui_drawMenuTop, M_ABOUT);
    menu("menu-03-settings", _ui_drawMenuSettings, 0);
    menu("menu-04-display", _ui_drawSettingsDisplay, 0);
    /* The display dimmed after 15 s, the dim timer selected */
    last_state.settings.dimTimer = TIMER_15S;
    menu("menu-04b-display-dim", _ui_drawSettingsDisplay, D_DIM_TIMER);
    last_state.settings.dimTimer = TIMER_OFF;
    menu("menu-05-radio", _ui_drawSettingsRadio, 0);
    menu("menu-06-m17", _ui_drawSettingsM17, 0);
    /* FM settings on a repeater channel with a tone */
    channel_t before = last_state.channel;
    last_state.channel.mode = OPMODE_FM;
    last_state.channel.bandwidth = BW_12_5;
    last_state.channel.power = 2500;
    last_state.channel.fm.txToneEn = 1;
    last_state.channel.fm.rxToneEn = 0;
    menu("menu-07-fm", _ui_drawSettingsFM, 0);
    menu("menu-07b-fm-end", _ui_drawSettingsFM, settings_fm_num - 1);
    /* Long names and values: the value goes smaller, they never overlap */
    last_state.settings.rogerBeep = 8;
    last_state.settings.talkPermit = 1;
    menu("menu-07h-fm-roger", _ui_drawSettingsFM, 7);
    last_state.settings.rogerBeep = 0;
    last_state.settings.talkPermit = 0;
    last_state.channel.rxDcs = 1;
    last_state.channel.rxDcsInv = 1;
    last_state.channel.fm.rxTone = 103;
    last_state.channel.fm.rxToneEn = 1;
    menu("menu-07c-fm-dcs", _ui_drawSettingsFM, 5);
    menu("menu-07g2-tone-pick-kinds", tonePickKinds, 0);
    menu("menu-07h-tone-pick", tonePickCtcss, 0);
    menu("menu-07i-tone-pick-dcs", tonePickDcs, 0);
    menu("menu-07j-tone-pick-typing", tonePickTyping, 0);
    last_state.channel = before;
    menu("menu-08-accessibility", _ui_drawSettingsAccessibility, 0);
    menu("menu-08b-tetra", _ui_drawSettingsTetra, 0);
    menu("menu-07e-memory", _ui_drawSettingsMemory, 0);
    menu("menu-07f-memory-save", memorySaved, 1);
    menu("menu-07f2-memory-actions", memoryActions, 0);
    menu("menu-07g-memory-name", memoryNaming, 0);
    menu("menu-08c-dmr", _ui_drawSettingsDmr, 0);
    menu("menu-09-reset", _ui_drawSettingsReset2Defaults, 0);
    menu("menu-10-info", _ui_drawMenuInfo, 0);
    menu("menu-10b-selftest-parts", selfTestParts, 0);
    menu("menu-10c-selftest-live", selfTestLive, 0);
    menu("menu-10d-selftest-keys", selfTestKeys, 0);
    menu("menu-10e-selftest-regs", selfTestRegs, 0);
    menu("menu-11-about", _ui_drawMenuAbout, 0);
    menu("menu-12-shortcuts", macroMenu, 0);

    /* The same in FM, where the tone, width and squelch keys work */
    channel_t saved = last_state.channel;
    last_state.channel.mode = OPMODE_FM;
    last_state.channel.bandwidth = BW_12_5;
    last_state.channel.power = 5000;
    last_state.channel.fm.txToneEn = 1;
    last_state.channel.fm.rxToneEn = 1;
    last_state.channel.fm.txTone = 0; /* the only tone of this file */
    menu("menu-12b-shortcuts-fm", macroMenu, 0);
    last_state.channel = saved;
}

/**
 * The locked screen with each talkgroup filter of the list selected, as #
 * steps through them.
 */
static void filterScenes(void)
{
    char name[64];

    tetra.call = false;
    for (size_t i = 0; i < tetraIds_filterCount(); i++) {
        int n = snprintf(name, sizeof(name), "filter%02zu-", i);
        for (const char *c = tetraIds_filterName(i); *c != '\0' && n < 60; c++)
            name[n++] = (*c == ' ' || *c == '/') ? '_' : *c;
        name[n] = '\0';
        scene(name, false);
        tetraIds_stepFilter(1);
    }
}

#ifdef CPS_BUILTIN_LIST
/**
 * Memory mode on every channel of the built-in list, as it shows right
 * after selecting the channel: TETRA still searching for the cell.
 */
static void channelScenes(void)
{
    channel_t ch;
    char name[64];

    memset(&tetra, 0, sizeof(tetra));
    last_state.rssi = -127;

    for (uint16_t i = 0; cps_readChannel(&ch, i) == 0; i++) {
        last_state.channel = ch;
        last_state.channel_index = i;

        /* File name from the channel name, e.g. ch001-CN_Tower_1 */
        int n = snprintf(name, sizeof(name), "ch%03u-", i + 1);
        for (const char *c = ch.name; *c != '\0' && n < 60; c++)
            name[n++] = (*c == ' ' || *c == '/') ? '_' : *c;
        name[n] = '\0';
        scene(name, true);
    }
}
#endif

int main(int argc, char *argv[])
{
    unsigned mcc = 235, mnc = 78;
    unsigned long group = 9001, talker = 320026;
    int opt;

    while ((opt = getopt(argc, argv, "n:s:t:")) != -1) {
        switch (opt) {
            case 'n':
                if (sscanf(optarg, "%u-%u", &mcc, &mnc) != 2) {
                    fprintf(stderr, "-n: expected MCC-MNC, e.g. 235-78\n");
                    return 2;
                }
                break;
            case 't':
                if (sscanf(optarg, "%lu-%lu", &group, &talker) != 2) {
                    fprintf(stderr,
                            "-t: expected GSSI-ISSI, e.g. 9001-320026\n");
                    return 2;
                }
                break;
            case 's':
                scale = atoi(optarg);
                if (scale < 1 || scale > 16) {
                    fprintf(stderr, "-s: scale from 1 to 16\n");
                    return 2;
                }
                break;
            default:
                fprintf(stderr,
                        "usage: %s [-n MCC-MNC] [-t GSSI-ISSI] [-s scale] "
                        "output_dir\n",
                        argv[0]);
                return 2;
        }
    }
    if (optind != argc - 1) {
        fprintf(stderr,
                "usage: %s [-n MCC-MNC] [-t GSSI-ISSI] [-s scale] "
                "output_dir\n",
                argv[0]);
        return 2;
    }
    outDir = argv[optind];

    gfx_init();
    _ui_calculateLayout(&layout);

    /* Default settings: battery as a percentage */
    memset(&last_state, 0, sizeof(last_state));
    last_state.charge = 80;
    last_state.volume = 180;
    last_state.settings.showBatteryIcon = false;

    tetraScenes(mcc, mnc, (uint32_t)group, (uint32_t)talker);
    fmScenes();
    m17Scenes();
    dmrScenes();
    nxdnScenes();
    menuScenes();
    if (tetraIds_filterCount() > 1)
        filterScenes();
#ifdef CPS_BUILTIN_LIST
    channelScenes();
#endif
    return 0;
}
