/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "emulator/emulator.h"
#include "interfaces/radio.h"
#include <cstdio>
#include <string>

void radio_init(const rtxStatus_t *rtxState)
{
    (void) rtxState;
    puts("radio_linux: init() called");
}

void radio_terminate()
{
    puts("radio_linux: terminate() called");
}

void radio_setOpmode(const enum opmode mode)
{
    std::string mStr(" ");
    if(mode == OPMODE_NONE) mStr = "NONE";
    if(mode == OPMODE_FM)   mStr = "FM";
    if(mode == OPMODE_DMR)  mStr = "DMR";
    if(mode == OPMODE_M17)  mStr = "M17";
    if(mode == OPMODE_TETRA) mStr = "TETRA";
    if(mode == OPMODE_NXDN) mStr = "NXDN";
    if(mode == OPMODE_APRS) mStr = "APRS";
    if(mode == OPMODE_P25)  mStr = "P25";
    if(mode == OPMODE_YSF)  mStr = "YSF";
    if(mode == OPMODE_DSTAR) mStr = "DSTAR";
    if(mode == OPMODE_PAGER) mStr = "PAGER";

    printf("radio_linux: setting opmode to %s\n", mStr.c_str());
}

bool radio_checkRxDigitalSquelch()
{
//     puts("radio_linux: radio_checkRxDigitalSquelch(), returning 'false'");
    return false;
}

void radio_enableRx()
{
    puts("radio_linux: enableRx() called");
}

void radio_enableTx()
{
    puts("radio_linux: enableTx() called");
}

void radio_disableRtx()
{
    puts("radio_linux: disableRtx() called");
}

void radio_updateConfiguration()
{
    puts("radio_linux: updateConfiguration() called");
}

rssi_t radio_getRssi()
{
    // Commented to reduce verbosity on Linux
    // printf("radio_linux: requested RSSI at freq %d, returning -100dBm\n", rxFreq);
    return static_cast< rssi_t >(emulator_state.RSSI);
}

enum opstatus radio_getStatus()
{
    return OFF;
}

#ifdef CONFIG_SPECTRUM
/* Emulator: a flat noise floor, enough to show the spectrum view */
void radio_spectrumStart()
{
}

rssi_t radio_spectrumRssi(uint32_t hz)
{
    (void)hz;
    return radio_getRssi();
}

void radio_spectrumStop()
{
}
#endif

#ifdef CONFIG_FAST_COPY
uint16_t radio_readRxTone(void)
{
    return 0;
}
#endif
