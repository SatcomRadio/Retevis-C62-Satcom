/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPMODE_P25_H
#define OPMODE_P25_H

#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "rtx/OpMode.hpp"

/**
 * P25 Phase 1 FDMA receive mode (conventional and trunked control channel
 * following): demodulates the radio's flat FM discriminator output (C4FM,
 * 4800 symbols/s), decodes NAC/TGID/RID/ALGID and IMBE voice frames
 * (P25Link.h, P25Speech.h), and follows Phase 1 trunked voice grants when
 * built with CONFIG_P25_TRUNK (P25Trunk.h). Explicitly receive-only: PTT is
 * ignored.
 */
class OpMode_P25 : public OpMode
{
public:
    OpMode_P25();
    ~OpMode_P25();

    virtual void enable() override;
    virtual void disable() override;
    virtual void update(rtxStatus_t *const status, const bool newCfg) override;

    virtual opmode getID() override
    {
        return OPMODE_P25;
    }

    virtual bool rxSquelchOpen() override
    {
        return false;
    }

private:
    void reset();
    void retune(uint32_t hz);
    void applyTrunkRetune(uint32_t hz, bool toVc, bool toCc,
                          const char *reason, long long now);
    bool pollControls(long long now);
    bool startSampling();
    void stopSampling();

    bool startRx;
    unsigned dataErrors; // Consecutive failed reads of the sample stream
    size_t settle;       // Samples still to drop after start or retune
    uint32_t freq;       // Frequency currently tuned, Hz
    uint32_t homeFreq;   // Home frequency set by user/VFO/channel, Hz
    pathId basebandPath;
    streamId basebandId;
};

#endif /* OPMODE_P25_H */
