/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPMODE_YSF_H
#define OPMODE_YSF_H

#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "rtx/OpMode.hpp"

/**
 * Yaesu System Fusion (YSF) receive mode: demodulates the radio's flat FM
 * discriminator output (C4FM, 4800 symbols/s), decodes FICH/DCH/VCH frames
 * (YsfDemod.h, YsfLink.h), and plays AMBE/IMBE voice (YsfSpeech.h).
 * Explicitly receive-only: PTT is ignored.
 */
class OpMode_YSF : public OpMode
{
public:
    OpMode_YSF();
    ~OpMode_YSF();

    virtual void enable() override;
    virtual void disable() override;
    virtual void update(rtxStatus_t *const status, const bool newCfg) override;

    virtual opmode getID() override
    {
        return OPMODE_YSF;
    }

    virtual bool rxSquelchOpen() override
    {
        return false;
    }

private:
    void reset();
    void pollControls(long long now);
    bool startSampling();
    void stopSampling();

    bool enabled;
    bool startRx;
    unsigned dataErrors; // Consecutive failed reads of the sample stream
    size_t settle;       // Samples still to drop after start or retune
    uint32_t freq;       // Frequency currently tuned, Hz
    pathId basebandPath;
    streamId basebandId;
};

#endif /* OPMODE_YSF_H */
