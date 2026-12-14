/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPMODE_PAGER_H
#define OPMODE_PAGER_H

#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "OpMode.hpp"

/**
 * Pager mode (core/pager.h): decodes POCSAG or FLEX, as pager_protocol()
 * says, from the radio's flat discriminator output, whatever the squelch,
 * and hands each message to pager_logAdd(). Nothing goes to the speaker.
 * Receive only: it never keys the radio.
 *
 * Needs a 48 kHz RX audio input and a radio driver that receives
 * OPMODE_PAGER through its flat (unfiltered) path.
 */
class OpMode_Pager : public OpMode
{
public:
    OpMode_Pager();
    ~OpMode_Pager();

    virtual void enable() override;
    virtual void disable() override;
    virtual void update(rtxStatus_t *const status, const bool newCfg) override;

    virtual opmode getID() override
    {
        return OPMODE_PAGER;
    }

    virtual bool rxSquelchOpen() override
    {
        return false;
    }

private:
    void startSampling();
    void stopSampling();
    void resetDecoder();
    void applySpeed();

    bool startRx;
    uint32_t session; /* pager_state() session the decoder belongs to */
    uint8_t proto;    /* Protocol the decoder was reset for */
    uint16_t speed;   /* Bit rate given to it, 0 for Auto */
    pathId rxPath;
    streamId rxStream;
};

#endif /* OPMODE_PAGER_H */
