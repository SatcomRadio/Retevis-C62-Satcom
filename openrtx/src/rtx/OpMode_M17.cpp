/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "hwconfig.h"
#ifdef CONFIG_REPLAY
#include "core/replay.h"
#include "core/state.h"
/* The caller the call history has the stream tagged with */
static char taggedSrc[10];
#endif
#include "interfaces/platform.h"
#include "interfaces/delays.h"
#include "interfaces/audio.h"
#include "interfaces/radio.h"
#include "protocols/M17/Datatypes.hpp"
#include "rtx/OpMode_M17.hpp"
#include "core/audio_codec.h"
#include <errno.h>
#include "core/gps.h"
#include "core/state.h"
#include "core/utils.h"
#include "rtx/rtx.h"
#if defined(CONFIG_VOX) && defined(CONFIG_DMR_TX)
#include "rtx/OpMode_DMR.hpp"
#endif

static bool m17SkipReq;
static freq_t lastRxFreq;
static uint8_t lastCan;
static uint8_t lastCanRxEn;
static bool lastInvertRxPhase;

extern "C" void m17_skipCall(void)
{
    __atomic_store_n(&m17SkipReq, true, __ATOMIC_RELEASE);
}

#ifdef PLATFORM_MOD17
#include "calibration/calibInfo_Mod17.h"
#include "interfaces/platform.h"

extern mod17Calib_t mod17CalData;
#endif

using namespace std;
using namespace M17;

OpMode_M17::OpMode_M17() : startRx(false), startTx(false), locked(false),
                           dataValid(false), extendedCall(false),
                           invertTxPhase(false), invertRxPhase(false),
                           decodeFailed(false), txFailed(false),
                           streamSkipped(false), rxAudioPath(-1),
                           txAudioPath(-1)
{

}

OpMode_M17::~OpMode_M17()
{
    disable();
}

void OpMode_M17::enable()
{
    codec_init();
    modulator.init();
    demodulator.init();
    locked        = false;
    dataValid     = false;
    extendedCall  = false;
    decodeFailed  = false;
    txFailed      = false;
    streamSkipped = false;
    __atomic_store_n(&m17SkipReq, false, __ATOMIC_RELEASE);
    lastRxFreq        = 0;
    lastCan           = 0;
    lastCanRxEn       = 0;
    lastInvertRxPhase = false;
    startRx       = true;
    startTx       = false;
}

void OpMode_M17::disable()
{
    startRx       = false;
    startTx       = false;
    decodeFailed  = false;
    txFailed      = false;
    streamSkipped = false;
    __atomic_store_n(&m17SkipReq, false, __ATOMIC_RELEASE);
    lastRxFreq        = 0;
    lastCan           = 0;
    lastCanRxEn       = 0;
    lastInvertRxPhase = false;
    #if defined(CONFIG_VOX) && defined(CONFIG_DMR_TX)
    dmrTxVoxOff();
    #endif
    platform_ledOff(GREEN);
    platform_ledOff(RED);
    codec_stop(rxAudioPath);
    codec_stop(txAudioPath);
    audioPath_release(rxAudioPath);
    audioPath_release(txAudioPath);
    rxAudioPath = -1;
    txAudioPath = -1;
    codec_terminate();
    radio_disableRtx();
    modulator.terminate();
    demodulator.terminate();
}

bool OpMode_M17::txKeyed(const rtxStatus_t *status)
{
    bool ptt = platform_getPttStatus();
    bool vox = false;
    #if defined(CONFIG_VOX) && defined(CONFIG_DMR_TX)
    vox = dmrTxVox(status, locked || dataValid);
    #else
    (void) status;
    #endif
    return ptt || vox;
}

bool OpMode_M17::txAllowed(const rtxStatus_t *status)
{
    bool keyed = txKeyed(status);
    if(!keyed)
        txFailed = false;
    if(!keyed || txFailed)
        return false;

    if(status->txDisable != 0)
    {
        if(status->txMenuLock != 0)
            return false; // The UI is about to leave the menu
        txFailed = true;
        rtx_setTxRefuse(TX_REFUSE_RX_ONLY);
        return false;
    }

    if(!callsign_isSet(state.settings.callsign))
    {
        txFailed = true;
        rtx_setTxRefuse(TX_REFUSE_NO_CALL);
        return false;
    }

    return true;
}

void OpMode_M17::update(rtxStatus_t *const status, const bool newCfg)
{
    if(newCfg)
    {
        bool rxChanged = (status->rxFrequency != lastRxFreq)
                      || (status->can != lastCan)
                      || (status->canRxEn != lastCanRxEn)
                      || (status->invertRxPhase != lastInvertRxPhase);
        lastRxFreq        = status->rxFrequency;
        lastCan           = status->can;
        lastCanRxEn       = status->canRxEn;
        lastInvertRxPhase = status->invertRxPhase;

        if(rxChanged && (status->opStatus == RX))
        {
            if(!startRx)
            {
                demodulator.stopBasebandSampling();
                startRx = true;
            }
            decoder.reset();
            locked           = false;
            status->lsfOk    = false;
            status->m17Enc   = 0;
            status->m17BitErr = 0;
            #ifdef CONFIG_REPLAY
            taggedSrc[0] = '\0';
            #endif
            dataValid        = false;
            extendedCall     = false;
            decodeFailed     = false;
            streamSkipped    = false;
            status->M17_meta_text[0] = '\0';
            status->M17_link[0]      = '\0';
            status->M17_refl[0]      = '\0';
            metaText.reset();
            codec_stop(rxAudioPath);
            audioPath_release(rxAudioPath);
            rxAudioPath = -1;
        }
    }
    #if defined(PLATFORM_MD3x0) || defined(PLATFORM_MDUV3x0)
    //
    // Invert TX phase for all MDx models.
    // Invert RX phase for MD-3x0 VHF and MD-UV3x0 radios.
    //
    const hwInfo_t* hwinfo = platform_getHwInfo();
    invertTxPhase = true;
    if(hwinfo->vhf_band == 1)
        invertRxPhase = true;
    else
        invertRxPhase = false;
    #elif defined(PLATFORM_MOD17)
    //
    // Get phase inversion settings from calibration.
    //
    invertTxPhase = (mod17CalData.bb_tx_invert == 1) ? true : false;
    invertRxPhase = (mod17CalData.bb_rx_invert == 1) ? true : false;
    #elif defined(PLATFORM_CS7000) || defined(PLATFORM_CS7000P) \
        || defined(CONFIG_TX_BASEBAND_INVERT)
    invertTxPhase = true;
    #elif defined(PLATFORM_DM1701)
    invertTxPhase = true;
    invertRxPhase = true;
    #endif

    // Main FSM logic
    switch(status->opStatus)
    {
        case OFF:
            offState(status);
            break;

        case RX:
            rxState(status);
            break;

        case TX:
            txState(status);
            break;

        default:
            break;
    }

    // Led control logic
    switch(status->opStatus)
    {
        case RX:

            if(dataValid)
                platform_ledOn(GREEN);
            else
                platform_ledOff(GREEN);
            break;

        case TX:
            platform_ledOff(GREEN);
            platform_ledOn(RED);
            break;

        default:
            platform_ledOff(GREEN);
            platform_ledOff(RED);
            break;
    }
}

void OpMode_M17::offState(rtxStatus_t *const status)
{
    radio_disableRtx();

    codec_stop(txAudioPath);
    audioPath_release(txAudioPath);
    txAudioPath = -1;

    if(txAllowed(status))
    {
        startTx = true;
        status->opStatus = TX;
        return;
    }

    if(startRx)
    {
        status->opStatus = RX;
        return;
    }

    // Sleep for 30ms if there is nothing else to do in order to prevent the
    // rtx thread looping endlessly and locking up all the other tasks
    sleepFor(0, 30);
}

void OpMode_M17::rxState(rtxStatus_t *const status)
{
    if(startRx)
    {
        demodulator.startBasebandSampling();

        radio_enableRx();

        startRx = false;
    }

    bool newData = demodulator.update(invertRxPhase);
    bool lock    = demodulator.isLocked();

    // Reset frame decoder when transitioning from unlocked to locked state.
    if((lock == true) && (locked == false))
    {
        decoder.reset();
        locked = lock;
    }

    // Handle UI ESC mute request for the current RX stream
    if(__atomic_exchange_n(&m17SkipReq, false, __ATOMIC_ACQ_REL) && locked)
    {
        streamSkipped = true;
        codec_stop(rxAudioPath);
        audioPath_release(rxAudioPath);
        rxAudioPath = -1;
    }

    if(locked)
    {
        // Process new data
        if(newData)
        {
            auto& frame   = demodulator.getFrame();
            auto  type    = decoder.decodeFrame(frame);
            uint16_t errs = decoder.getBitErrors();
            status->m17BitErr = (errs > 255u) ? 255u : static_cast<uint8_t>(errs);
            auto  lsf     = decoder.getLsf();
            status->lsfOk = lsf.valid();

            if(status->lsfOk)
            {
                dataValid = true;

                // Retrieve stream source and destination data
                Callsign dst = lsf.getDestination();
                Callsign src = lsf.getSource();
                strncpy(status->M17_dst, dst, 10);
                
                // Copy source callsign (may be overridden for extended callsigns)
                strncpy(status->M17_src, src, 10);

                // Retrieve extended callsign data
                streamType_t streamType = lsf.getType();
                bool isEnc = (streamType.fields.encType != ENCRYPTION_NONE);
                status->m17Enc = isEnc ? 1 : 0;

                if(!isEnc)
                {
                    meta_t& meta = lsf.metadata();

                    switch(streamType.fields.encSubType)
                    {
                        case META_EXTD_CALLSIGN:
                        {
                            extendedCall = true;
                            Callsign exCall1(meta.extended_call_sign.call1);
                            Callsign exCall2(meta.extended_call_sign.call2);

                            // The source callsign only contains the last link when
                            // receiving extended callsign data: store the first
                            // extended callsign in M17_src.
                            strncpy(status->M17_src,  exCall1, 10);
                            strncpy(status->M17_refl, exCall2, 10);
                            strncpy(status->M17_link, src, 10);
                            break;
                        }
                        case META_TEXT:
                        {
                            metaText.addBlock(meta);
                            const char* txt = metaText.getText();
                            if(txt != nullptr)
                                strncpy(status->M17_meta_text, txt, sizeof(status->M17_meta_text) - 1);
                            break;
                        }
                        default:
                            // M17_src already set above
                            break;
                    }
                }
                else
                {
                    strncpy(status->M17_meta_text, "Encrypted",
                            sizeof(status->M17_meta_text) - 1);
                    status->M17_meta_text[sizeof(status->M17_meta_text) - 1] = '\0';
                    if(rxAudioPath >= 0)
                    {
                        codec_stop(rxAudioPath);
                        audioPath_release(rxAudioPath);
                        rxAudioPath = -1;
                    }
                }

                #ifdef CONFIG_REPLAY
                // Who it is, for the call history: once a caller
                if(strncmp(taggedSrc, status->M17_src, sizeof(taggedSrc)) != 0)
                {
                    struct replayTag tag;
                    memset(&tag, 0, sizeof(tag));
                    tag.mode = OPMODE_M17;
                    tag.hz = status->rxFrequency;
                    strncpy(tag.channel, state.channel.name,
                            sizeof(tag.channel) - 1);
                    strncpy(tag.from, status->M17_src, sizeof(tag.from) - 1);
                    strncpy(tag.to, status->M17_dst, sizeof(tag.to) - 1);
                    replay_setTag(&tag);
                    strncpy(taggedSrc, status->M17_src, sizeof(taggedSrc));
                }
                #endif

                // Check CAN on RX, if enabled.
                // If check is disabled, force match to true.
                bool canMatch =  (streamType.fields.CAN == status->can)
                              || (status->canRxEn == false);

                // Check if the destination callsign of the incoming transmission
                // matches with ours
                bool callMatch = (Callsign(status->source_address) == dst)
                               || dst.isSpecial();

                // Open audio path only if clear, unmuted, CAN and callsign match
                uint8_t pthSts = audioPath_getStatus(rxAudioPath);
                if(!isEnc && !streamSkipped && !decodeFailed
                   && (pthSts == PATH_CLOSED) && canMatch && callMatch)
                {
                    rxAudioPath = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_RX);
                    pthSts = audioPath_getStatus(rxAudioPath);
                }

                // Extract audio data and send it to codec
                if(!isEnc && !streamSkipped && !decodeFailed
                   && (type == FrameType::STREAM) && (pthSts == PATH_OPEN))
                {
                    // (re)start codec2 module if not already up
                    if(codec_running() == false)
                    {
                        if(!codec_startDecode(rxAudioPath))
                        {
                            decodeFailed = true;
                            audioPath_release(rxAudioPath);
                            rxAudioPath = -1;
                        }
                    }

                    if(!decodeFailed)
                    {
                        StreamFrame sf = decoder.getStreamFrame();
                        codec_pushFrame(sf.data(),     false);
                        codec_pushFrame(sf.data() + 8, false);
                    }
                }
            }
        }
    }

    locked = lock;

    if(txAllowed(status))
    {
        demodulator.stopBasebandSampling();
        locked = false;
        startRx = true;
        status->opStatus = OFF;
    }

    // Force invalidation of LSF data as soon as lock is lost (for whatever cause)
    if(locked == false)
    {
        status->lsfOk     = false;
        status->m17Enc    = 0;
        status->m17BitErr = 0;
        #ifdef CONFIG_REPLAY
        taggedSrc[0] = '\0';
        #endif
        dataValid     = false;
        extendedCall  = false;
        decodeFailed  = false;
        streamSkipped = false;
        status->M17_meta_text[0] = '\0';
        status->M17_link[0] = '\0';
        status->M17_refl[0] = '\0';

        metaText.reset();
        codec_stop(rxAudioPath);
        audioPath_release(rxAudioPath);
        rxAudioPath = -1;
    }
}

void OpMode_M17::txState(rtxStatus_t *const status)
{
    frame_t m17Frame;

    if(startTx)
    {
        startTx = false;

        LinkSetupFrame lsf;

        lsf.clear();
        lsf.setSource(status->source_address);

        Callsign dst(status->destination_address);
        if(!dst.isEmpty())
            lsf.setDestination(dst);

        streamType_t type = {};
        type.fields.dataMode = DATAMODE_STREAM;     // Stream
        type.fields.dataType = DATATYPE_VOICE;      // Voice data
        type.fields.CAN      = status->can;         // Channel access number
        type.fields.encType  = ENCRYPTION_NONE;
        if(strlen(state.settings.M17_meta_text) > 0)
            type.fields.encSubType = META_TEXT;

        lsf.setType(type);

        if(strlen(state.settings.M17_meta_text) > 0) {
            metaText.setText(state.settings.M17_meta_text);
            metaText.getNextBlock(lsf.metadata());
        }

        if(state.settings.gps_enabled) {
            lsf.setGnssData(&state.gps_data, GNSS_STATION_HANDHELD);
            gpsTimer = 0;
        }

        encoder.reset();
        encoder.encodeLsf(lsf, m17Frame);

        txAudioPath = audioPath_request(SOURCE_MIC, SINK_MCU, PRIO_TX);
        if((txAudioPath < 0) || !codec_startEncode(txAudioPath))
        {
            if(txAudioPath >= 0)
            {
                codec_stop(txAudioPath);
                audioPath_release(txAudioPath);
                txAudioPath = -1;
            }
            txFailed = true;
            rtx_setTxRefuse(TX_REFUSE_CODEC);
            startRx = true;
            status->opStatus = OFF;
            return;
        }
        radio_enableTx();

        modulator.invertPhase(invertTxPhase);
        if(!modulator.start())
        {
            radio_disableRtx();
            codec_stop(txAudioPath);
            audioPath_release(txAudioPath);
            txAudioPath = -1;
            txFailed = true;
            rtx_setTxRefuse(TX_REFUSE_CODEC);
            startRx = true;
            status->opStatus = OFF;
            return;
        }
        modulator.sendPreamble();
        modulator.sendFrame(m17Frame);
    }
    payload_t dataFrame;
    dataFrame.fill(0);
    bool      lastFrame = false;

    // Wait until there are 16 bytes of compressed speech, then send them
    int rc1 = codec_popFrame(dataFrame.data(),     true);
    int rc2 = (rc1 == 0) ? codec_popFrame(dataFrame.data() + 8, true) : rc1;
    if((rc1 != 0) || (rc2 != 0))
    {
        txFailed  = true;
        rtx_setTxRefuse(TX_REFUSE_CODEC);
        lastFrame = true;
        startRx   = true;
        status->opStatus = OFF;
    }
    else if(!txKeyed(status) || (status->txDisable != 0))
    {
        if(status->txDisable != 0)
            txFailed = true;
        lastFrame = true;
        startRx   = true;
        status->opStatus = OFF;
    }

    encoder.encodeStreamFrame(dataFrame, m17Frame, lastFrame);
    modulator.sendFrame(m17Frame);

    // After encoding a stream frame the encoder advances its LICH counter.
    // When it wraps back to zero a new superframe begins and the encoder
    // will accept an updated LSF.  Schedule the next meta-text block or
    // GPS update at this boundary so the new data is transmitted during
    // the upcoming superframe.
    if(encoder.superframeBoundary())
    {
        if(strlen(state.settings.M17_meta_text) > 0) {
            auto lsf = encoder.getCurrentLsf();
            metaText.getNextBlock(lsf.metadata());
            encoder.updateLsfData(lsf);
        }

        if(state.settings.gps_enabled) {
            gpsTimer++;

            if(gpsTimer >= GPS_UPDATE_TICKS) {
                auto lsf = encoder.getCurrentLsf();
                lsf.setGnssData(&state.gps_data, GNSS_STATION_HANDHELD);
                encoder.updateLsfData(lsf);
                gpsTimer = 0;
            }
        }
    }

    if(lastFrame)
    {
        encoder.encodeEotFrame(m17Frame);
        modulator.sendFrame(m17Frame);
        modulator.stop();
    }
}

bool OpMode_M17::compareCallsigns(const std::string& localCs,
                                  const std::string& incomingCs)
{
    if((incomingCs == "ALL") || (incomingCs == "INFO") || (incomingCs == "ECHO"))
        return true;

    std::string truncatedLocal(localCs);
    std::string truncatedIncoming(incomingCs);

    int slashPos = localCs.find_first_of('/');
    if(slashPos <= 2)
        truncatedLocal = localCs.substr(slashPos + 1);

    slashPos = incomingCs.find_first_of('/');
    if(slashPos <= 2)
        truncatedIncoming = incomingCs.substr(slashPos + 1);

    if(truncatedLocal == truncatedIncoming)
        return true;

    return false;
}
