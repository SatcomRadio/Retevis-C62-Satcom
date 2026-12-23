/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPMODE_NXDN_H
#define OPMODE_NXDN_H

#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "rtx/OpMode.hpp"

/**
 * NXDN receive mode (NXDN48, conventional): demodulates the radio's flat FM
 * discriminator output (4FSK, 2400 symbols/s) and decodes who calls whom
 * (NxdnLink.h), for the UI (NxdnStatus.h), and plays the speech when built
 * with CONFIG_DMR_VOICE (AMBE+2, as DMR's). Receive only: PTT does nothing.
 *
 * On a trunked system's control channel (NEXEDGE, Type-C) it follows each
 * voice call to its traffic channel and comes back after (NxdnTrunk.h).
 *
 * Needs a 48 kHz RX audio input and a radio driver that sets up a flat
 * receive path for OPMODE_NXDN, as for DMR.
 */
class OpMode_NXDN : public OpMode
{
public:
    OpMode_NXDN();
    ~OpMode_NXDN();

    virtual void enable() override;
    virtual void disable() override;
    virtual void update(rtxStatus_t *const status, const bool newCfg) override;

    virtual opmode getID() override
    {
        return OPMODE_NXDN;
    }

    virtual bool rxSquelchOpen() override
    {
        return false;
    }

private:
    void reset();
    void retune();
    void measure();
    void follow();
    bool startSampling();
    void stopSampling();

    bool startRx;
    bool startTx;
    unsigned dataErrors; // Consecutive failed reads of the sample stream
    size_t settle;       // Samples still to drop after a start
    uint32_t freq;       // Frequency received, Hz
    uint32_t homeFreq;   // Frequency tuned by the user, Hz
    pathId basebandPath;
    streamId basebandId;
};

#endif /* OPMODE_NXDN_H */
