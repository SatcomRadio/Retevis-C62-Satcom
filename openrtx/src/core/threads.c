/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "hwconfig.h"
#include <pthread.h>
#include "core/ui.h"
#ifdef PLATFORM_MOD17
#include "ui/ui_mod17.h"
#else
#include "ui/ui_default.h"
#endif
#include "core/airband.h"
#include "core/state.h"
#include "core/threads.h"
#include "core/graphics.h"
#include "interfaces/platform.h"
#include "interfaces/delays.h"
#ifdef CONFIG_TETRA
#include "protocols/TETRA/TetraStatus.h"
#endif
#include "interfaces/radio.h"
#include "core/event.h"
#include "rtx/rtx.h"
#include <stddef.h>
#include <string.h>
#ifdef CONFIG_CHLIST
#include "core/chlist.h"
#endif
#include "core/utils.h"
#include "core/input.h"
#include "core/backup.h"
#include "core/gps.h"
#include "core/voicePrompts.h"
#ifdef CONFIG_APRS
#include "core/aprs.h"
#endif
#ifdef CONFIG_PAGER
#include "core/pager.h"
#endif
#ifdef CONFIG_SPECTRUM
#include "core/spectrum.h"
#endif

#if defined(PLATFORM_TTWRPLUS)
#include "pmu.h"
#endif

/* Mutex for concurrent access to RTX state variable */
pthread_mutex_t rtx_mutex;

/**
 * \internal Thread managing user input and UI
 */

/**
 * A channel's tone for the rtx configuration: a CTCSS frequency, or with
 * CONFIG_DCS a DCS code (core/cps.h, RTX_TONE_DCS).
 */
static uint16_t toneConfig(uint8_t index, bool dcs, bool inverted)
{
#ifdef CONFIG_DCS
    if (dcs)
        return RTX_TONE_DCS | (inverted ? RTX_TONE_DCS_INV : 0)
             | dcs_code[index % DCS_CODE_NUM];
#else
    (void)dcs;
    (void)inverted;
#endif
    return ctcss_tone[index % CTCSS_FREQ_NUM];
}

void *ui_threadFunc(void *arg)
{
    (void) arg;

    rtxStatus_t rtx_cfg = { 0 };
    bool        sync_rtx = true;
    bool        prev_low_bat_cap = false;
    long long   time     = 0;

    typedef struct {
        uint16_t channel_index;
        uint8_t  bank_enabled;
        uint8_t  in_mem;
        uint8_t  mode;
        freq_t   rx_frequency;
        freq_t   tx_frequency;
        char     name[CPS_STR_SIZE];
        uint8_t  routing[8];
    } rtxChanSnap_t;
    _Static_assert(sizeof(channel_t) - offsetof(channel_t, fm) <= 8u,
                   "channel_t routing union exceeds snapshot buffer");
    rtxChanSnap_t prev_chan_snap = { 0 };
    bool          have_chan_snap = false;
    uint16_t      channel_seq    = 0u;

    // Load initial state and update the UI
    ui_saveState();
    ui_updateGUI();

    // Keep the splash screen briefly (startup sound already held it on screen)
#ifdef CONFIG_STARTUP_SOUND
    if(!state.settings.startupSoundOff)
        sleepFor(0u, 200u);
    else
        sleepFor(1u, 0u);
#else
    sleepFor(1u, 0u);
#endif
    gfx_render();

    while(state.devStatus != SHUTDOWN)
    {
        time = getTick();
#ifdef TARGET_C62
        platform_wdtHeartbeat(0);
#else
        // On the C62 main_thread() does it
        kbd_msg_t kbd_msg;
        if(input_scanKeyboard(&kbd_msg))
        {
            ui_pushEvent(EVENT_KBD, kbd_msg.value);
        }
#endif

        pthread_mutex_lock(&state_mutex);   // Lock r/w access to radio state
        ui_updateFSM(&sync_rtx);            // Update UI FSM
#ifdef CONFIG_TETRA
        // The cell received in T mode, kept as the VFO (state.h); forgotten
        // when a channel or frequency is picked
        if(sync_rtx)
            state.tetraCellHz = 0;
        else if(state.channel.mode == OPMODE_TETRA)
        {
            uint32_t cell = tetraStatus_cellFreq();
            if(cell != 0)
                state.tetraCellHz = cell;
        }
#endif
#ifdef CONFIG_APRS
        aprs_setFrequency(state.settings.aprsFreq);
#endif
#ifdef CONFIG_PAGER
        // Saved 0 is FLEX (the default), 1 POCSAG
        pager_setFrequency(settings_pagerFreq(&state.settings));
        pager_setProtocol(state.settings.pagerProto ? PAGER_POCSAG
                                                    : PAGER_FLEX);
        pager_setSpeed(PAGER_POCSAG,
                       pager_speedAt(PAGER_POCSAG,
                                     state.settings.pagerPocsagSpd));
        pager_setSpeed(PAGER_FLEX,
                       pager_speedAt(PAGER_FLEX, state.settings.pagerFlexSpd));
#endif
        ui_saveState();                     // Save local state copy
        bool low_bat_cap = (!state.charging && state.charge <= 10u);
        if(low_bat_cap != prev_low_bat_cap)
        {
            prev_low_bat_cap = low_bat_cap;
            sync_rtx = true;
        }
        pthread_mutex_unlock(&state_mutex); // Unlock r/w access to radio state

        vp_tick();                           // continue playing voice prompts in progress if any.

#ifdef C62_REMOTE
        // The remote control changed the channel
        extern volatile bool ui_rtxSyncRequest;
        if(ui_rtxSyncRequest)
        {
            ui_rtxSyncRequest = false;
            sync_rtx = true;
        }
#endif

        // If synchronization needed take mutex and update RTX configuration
        if(sync_rtx)
        {
            rtxStatus_t next_cfg = { 0 };
            bool low_bat_scr = false;

            pthread_mutex_lock(&state_mutex);
            next_cfg.opMode      = state.channel.mode;
            next_cfg.bandwidth   = state.channel.bandwidth;
            next_cfg.rxFrequency = state.channel.rx_frequency;
            next_cfg.txFrequency = state.channel.tx_frequency;
            next_cfg.txPower     = state.channel.power;
            next_cfg.rxToneEn    = state.channel.fm.rxToneEn;
            next_cfg.rxTone      = toneConfig(state.channel.fm.rxTone,
                                              state.channel.rxDcs,
                                              state.channel.rxDcsInv);
            next_cfg.txToneEn    = state.channel.fm.txToneEn;
            next_cfg.txTone      = toneConfig(state.channel.fm.txTone,
                                              state.channel.txDcs,
                                              state.channel.txDcsInv);
            next_cfg.toneEn      = state.tone_enabled;
            next_cfg.monitor     = state.monitor ? 1u : 0u;

            // FM Reverse: swap RX/TX frequency and tones in rtx_cfg without
            // mutating state.channel.
            if(state.reverse && (state.channel.mode == OPMODE_FM)
               && (state.channel.rx_frequency != state.channel.tx_frequency))
            {
                freq_t tmpF          = next_cfg.rxFrequency;
                next_cfg.rxFrequency = next_cfg.txFrequency;
                next_cfg.txFrequency = tmpF;

                uint8_t  tmpEn    = next_cfg.rxToneEn;
                uint16_t tmpTone  = next_cfg.rxTone;
                next_cfg.rxToneEn = next_cfg.txToneEn;
                next_cfg.rxTone   = next_cfg.txTone;
                next_cfg.txToneEn = tmpEn;
                next_cfg.txTone   = tmpTone;
            }

            // The squelch of the band received, reversed or watched
            freq_t sqlFreq = next_cfg.rxFrequency;
            if(ui_dwActive() && (state.settings.dwFreq != 0))
                sqlFreq = state.settings.dwFreq;
            next_cfg.sqlLevel = settings_sqlLevel(&state.settings, sqlFreq);

            // Staged low battery (SYS-04): cap TX power to the lowest at <= 10%
#ifdef PLATFORM_C62
            const uint32_t lowPower = 5000u;
#else
            const uint32_t lowPower = 1000u;
#endif
            if(!state.charging && (state.charge <= 10u)
               && (next_cfg.txPower > lowPower))
            {
                next_cfg.txPower = lowPower;
            }

            // Enable Tx if channel allows it and we are in UI main screen.
            // The UI's own lock is applied at the end, apart from the others
            next_cfg.txDisable = state.channel.rx_only;
            bool uiLock  = state.txDisable;
            bool pttEnds = ui_pttToMain();

            // Dual-Watch priority peek: override RX frequency without mutating
            // state.channel, open carrier squelch, and lock out TX on dwFreq.
            if(ui_dwActive() && (state.settings.dwFreq != 0))
            {
                next_cfg.rxFrequency = state.settings.dwFreq;
                next_cfg.rxToneEn    = 0;
                next_cfg.txDisable   = 1;
            }

            // Copy new M17 CAN (the channel's: the rtx has one CAN for RX
            // and TX, the UI keeps rxCan = txCan), source and destination
#ifdef PLATFORM_MOD17
            next_cfg.can = state.settings.m17_can;
#else
            next_cfg.can = (state.channel.mode == OPMODE_M17)
                               ? state.channel.m17.rxCan
                               : state.settings.m17_can;
#endif
            next_cfg.canRxEn = state.settings.m17_can_rx;
            strncpy(next_cfg.source_address,      state.settings.callsign, 10);
            strncpy(next_cfg.destination_address, state.settings.m17_dest, 10);
            low_bat_scr = (state.ui_screen == LOW_BAT);

            // Snapshot channel identity & mode-specific routing under state_mutex
            // so digital OpModes reset cleanly on same-frequency channel changes.
            rtxChanSnap_t cur_snap = { 0 };
            bool in_mem = (state.settings.memChannel != 0u);
            cur_snap.channel_index = in_mem ? state.channel_index : 0u;
            cur_snap.bank_enabled  = state.bank_enabled ? 1u : 0u;
            cur_snap.in_mem        = in_mem ? 1u : 0u;
            cur_snap.mode          = state.channel.mode;
            cur_snap.rx_frequency  = state.channel.rx_frequency;
            cur_snap.tx_frequency  = state.channel.tx_frequency;
            memcpy(cur_snap.name, state.channel.name, sizeof(cur_snap.name));
            memcpy(cur_snap.routing, &state.channel.fm,
                   sizeof(channel_t) - offsetof(channel_t, fm));
            if(!have_chan_snap
               || (memcmp(&cur_snap, &prev_chan_snap, sizeof(cur_snap)) != 0))
            {
                prev_chan_snap = cur_snap;
                have_chan_snap = true;
                channel_seq++;
                if(channel_seq == 0u)
                    channel_seq = 1u;
            }
            next_cfg.channelSeq   = channel_seq;
            next_cfg.channelIndex = state.channel_index;
#ifdef CONFIG_CHLIST
            next_cfg.channelIsChlist =
                (in_mem && !state.bank_enabled
                 && ((size_t)state.channel_index < chlist_channelCount()))
                    ? 1u
                    : 0u;
#else
            next_cfg.channelIsChlist = 0u;
#endif
            pthread_mutex_unlock(&state_mutex);

#ifdef CONFIG_APRS
            // APRS has the radio: its own mode and frequency, FM without
            // tones; state.channel is kept for when it stops. 25 kHz: 2 m
            // APRS is wide FM (+-3.5 kHz), which narrow would overdrive
            if(aprs_requested())
            {
                next_cfg.opMode      = OPMODE_APRS;
                next_cfg.bandwidth   = BW_25;
                next_cfg.rxFrequency = aprs_frequency();
                next_cfg.txFrequency = next_cfg.rxFrequency;
                next_cfg.rxToneEn    = 0;
                next_cfg.txToneEn    = 0;
                next_cfg.toneEn      = false;
                next_cfg.monitor     = 0;
                // The UI's menu TX lock is for the PTT, which APRS ignores:
                // it keys up only for the PC link's frames
                next_cfg.txDisable   = 0;
                uiLock               = false;
            }
#endif
#ifdef CONFIG_PAGER
            // Pager has the radio: receive only, on its own frequency,
            // without tones. 25 kHz: pagers deviate +-4.5 kHz
            if(pager_requested())
            {
                next_cfg.opMode      = OPMODE_PAGER;
                next_cfg.bandwidth   = BW_25;
                next_cfg.rxFrequency = pager_frequency();
                next_cfg.txFrequency = next_cfg.rxFrequency;
                next_cfg.rxToneEn    = 0;
                next_cfg.txToneEn    = 0;
                next_cfg.toneEn      = false;
                next_cfg.monitor     = 0;
                next_cfg.txDisable   = 1;
            }
#endif
#ifdef CONFIG_SPECTRUM
            // Band scope sweeps through OpMode_FM regardless of the radio's
            // active mode; state.channel is kept intact for when it closes.
            if(spectrum_requested())
            {
                next_cfg.opMode    = OPMODE_FM;
                next_cfg.rxToneEn  = 0;
                next_cfg.txToneEn  = 0;
                next_cfg.toneEn    = false;
                next_cfg.monitor   = 0;
                next_cfg.txDisable = 1;
            }
#endif

            // Staged low battery (SYS-04): force TX disable on LOW_BAT screen
            if(low_bat_scr)
            {
                next_cfg.txDisable = 1;
            }

            // Airband: receive only and without tones, whatever mode,
            // channel or tool set the frequency above: after all of them
            if(airband_isAm(next_cfg.rxFrequency))
            {
                next_cfg.rxToneEn  = 0;
                next_cfg.txToneEn  = 0;
                next_cfg.toneEn    = false;
                next_cfg.txDisable = 1;
            }

            // Locked by the UI alone, on a screen the PTT leaves: the rtx
            // waits for that instead of refusing
            if(uiLock && (next_cfg.txDisable == 0))
            {
                next_cfg.txDisable  = 1;
                next_cfg.txMenuLock = pttEnds;
            }

            pthread_mutex_lock(&rtx_mutex);
            rtx_cfg = next_cfg;
            pthread_mutex_unlock(&rtx_mutex);

            rtx_configure(&rtx_cfg);
            sync_rtx = false;
        }

        // Update UI and render on screen, if necessary
        if(ui_updateGUI() == true)
        {
            gfx_render();
        }

        // 40Hz update rate for keyboard and UI
        time += 25;
        sleepUntil(time);
    }

    ui_terminate();
    gfx_terminate();

    return NULL;
}

/**
 * \internal Thread managing the device and update the global state variable.
 */
void *main_thread(void *arg)
{
    (void) arg;

    long long time = 0;

    #if defined(CONFIG_GPS)
    const struct gpsDevice *gps = platform_initGps();
    if(gps != NULL)
        state.gpsDetected = true;
    #endif

    while(state.devStatus != SHUTDOWN)
    {
        time = getTick();

        #if defined(PLATFORM_TTWRPLUS)
        pmu_handleIRQ();
        #endif

        // Check if power off is requested
        pthread_mutex_lock(&state_mutex);
        if(platform_pwrButtonStatus() == false)
            state.devStatus = SHUTDOWN;
        pthread_mutex_unlock(&state_mutex);

        // Run GPS task
        #if defined(CONFIG_GPS)
        gps_task(gps);
        #endif

        // Run state update task
        state_task();

        #ifdef TARGET_C62
        // Keypad, as often as the UI's loop would. Not from there: with the
        // rtx busy (TETRA without a signal) a frame takes up to 0.5 s, and
        // shorter presses fell in between. This thread's priority is higher
        static long long lastScan = 0;
        kbd_msg_t kbd_msg;
        if((time - lastScan) >= 25)
        {
            lastScan = time;
            if(input_scanKeyboard(&kbd_msg))
                ui_pushEvent(EVENT_KBD, kbd_msg.value);
        }

        platform_wdtFeed();
        #endif

        // Run this loop once every 5ms
        time += 5;
        sleepUntil(time);
    }

    return NULL;
}

/**
 * \internal Thread for RTX management.
 */
void *rtx_threadFunc(void *arg)
{
    (void) arg;

    rtx_init(&rtx_mutex);

    while(state.devStatus == RUNNING)
    {
        #ifdef TARGET_C62
        platform_wdtHeartbeat(1);
        #endif
        rtx_task();
    }

    rtx_terminate();

    return NULL;
}

/**
 * \internal This function creates all the system tasks and mutexes.
 */
void create_threads()
{
    // Create RTX state mutex
    pthread_mutex_init(&rtx_mutex, NULL);

    // Create rtx radio thread
    pthread_attr_t rtx_attr;
    pthread_attr_init(&rtx_attr);

    #ifndef __ZEPHYR__
    pthread_attr_setstacksize(&rtx_attr, RTX_THREAD_STKSIZE);
    #else
    void *rtx_thread_stack = malloc(RTX_THREAD_STKSIZE * sizeof(uint8_t));
    pthread_attr_setstack(&rtx_attr, rtx_thread_stack, RTX_THREAD_STKSIZE);
    #endif

    #ifdef _MIOSIX
    // Max priority for RTX thread when running with miosix rtos
    struct sched_param param;
    param.sched_priority = THREAD_PRIO_HIGH;
    pthread_attr_setschedparam(&rtx_attr, &param);
    #endif

    pthread_t rtx_thread;
    pthread_create(&rtx_thread, &rtx_attr, rtx_threadFunc, NULL);

    // Create UI thread
    pthread_attr_t ui_attr;
    pthread_attr_init(&ui_attr);

    #ifndef __ZEPHYR__
    pthread_attr_setstacksize(&ui_attr, UI_THREAD_STKSIZE);
    #elif defined(CONFIG_UI_STACK_SECTION)
    // In that section (on the C62, PSRAM), out of the heap that Codec2 and
    // the other threads' stacks need
    static uint8_t ui_thread_stack[UI_THREAD_STKSIZE]
        __attribute__((section(CONFIG_UI_STACK_SECTION), aligned(8)));
    pthread_attr_setstack(&ui_attr, ui_thread_stack, UI_THREAD_STKSIZE);
    #else
    void *ui_thread_stack = malloc(UI_THREAD_STKSIZE * sizeof(uint8_t));
    pthread_attr_setstack(&ui_attr, ui_thread_stack, UI_THREAD_STKSIZE);
    #endif

    pthread_t ui_thread;
    pthread_create(&ui_thread, &ui_attr, ui_threadFunc, NULL);
}
