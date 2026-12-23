/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef STATE_H
#define STATE_H

#include "core/datatypes.h"
#include "core/settings.h"
#include <pthread.h>
#include <stdbool.h>
#include "core/cps.h"
#include "core/gps.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Part of this structure has been commented because the corresponding
 * functionality is not yet implemented.
 * Uncomment once the related feature is ready
 */
typedef struct {
    uint8_t devStatus;
    datetime_t time;
    uint16_t v_bat;
    uint8_t charge;
    rssi_t rssi;
    uint8_t volume;

    uint8_t ui_screen;
    uint8_t tuner_mode;

    uint16_t channel_index;
    uint16_t channel_number; // Shown in memory mode: its place among
                             // the channels of its mode, from 1
    channel_t channel;
    channel_t vfo_channel;
    bool bank_enabled;
    uint16_t bank;
    uint8_t rtxStatus;
    bool tone_enabled;

    bool emergency;
    settings_t settings;
    gps_t gps_data;
    bool gps_set_time;
    bool gpsDetected;
    bool backup_eflash;
    bool restore_eflash;
    bool txDisable;
    bool charging;
    bool monitor;
    bool reverse;
    uint8_t step_index;
#ifdef CONFIG_TETRA
    // T mode: main carrier of the cell received last, Hz, 0 if none since
    // the channel was picked. Stored as the VFO, so that the radio starts on
    // the cell it was on, not the channel picked before cell tracking moved
    uint32_t tetraCellHz;
#endif
} state_t;

extern const uint32_t freq_steps[];
extern const size_t n_freq_steps;

enum TunerMode {
    VFO = 0,
    CH,
    SCAN,
    CHSCAN,
};

enum RtxStatus {
    RTX_OFF = 0,
    RTX_RX,
    RTX_TX,
};

enum DeviceStatus {
    PWROFF = 0,
    STARTUP,
    RUNNING,
    DATATRANSFER,
    SHUTDOWN,
};

extern state_t state;

/** @return the squelch level in use: that of the channel's band. */
static inline uint8_t state_sqlLevel(const state_t *s)
{
    return settings_sqlLevel(&s->settings, s->channel.rx_frequency);
}

/** Set the squelch level of the channel's band. */
static inline void state_setSqlLevel(state_t *s, uint8_t level)
{
    settings_setSqlLevel(&s->settings, s->channel.rx_frequency, level);
}
extern pthread_mutex_t state_mutex;

/**
 * Initialise radio state mutex and radio state variable, reading the
 * informations from device drivers.
 */
void state_init();

/**
 * Terminate the radio state saving persistent settings to flash and destroy
 * the state mutex.
 */
void state_terminate();

/**
 * Update radio state fetching data from device drivers.
 */
void state_task();

#ifdef CONFIG_NVM_SAVE_ON_CHANGE
/**
 * Number of times settings and VFO were saved since boot, by the periodic
 * save that follows a change (CONFIG_NVM_SAVE_ON_CHANGE).
 */
extern uint32_t state_nvmSaves;

/**
 * Request an expedited NVM save (1 s delay instead of 5 s), e.g. when leaving
 * a settings menu.
 */
void state_requestQuickSave();
#endif

/**
 * Reset the fields of radio state containing user settings and VFO channel.
 */
void state_resetSettingsAndVfo();

#ifdef __cplusplus
} // extern "C"
#endif

#endif /* STATE_H */
