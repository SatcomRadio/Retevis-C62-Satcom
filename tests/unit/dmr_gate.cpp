/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The vocoder's microphone noise gate (DmrTxVoice.c), with the audio driver
 * and the vocoder replaced by what is below: the "encoder" notes the peak of
 * each 20 ms frame it is given.
 */

#include <algorithm>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>
#include <vector>
#include <mbelib-neo/mbelib.h>
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "core/state.h"
#include "interfaces/remote_audio.h"
#include "protocols/DMR/DmrTxVoice.h"

state_t state;

namespace
{
std::vector<int16_t> mic; /* 48 kHz */
size_t micAt;
bool fromRemote;
int remoteAmp;
std::vector<float> peaks; /* Of the frames encoded */
std::atomic<bool> micDone;
int dummy;

/** Add ms of a tone to the microphone's sound */
void sound(int ms, double amp, double hz = 1000.0)
{
    for (int i = 0; i < 48 * ms; i++)
        mic.push_back(
            (int16_t)std::lround(amp * std::sin(2 * M_PI * hz * i / 48000.0)));
}

/** Run a transmission of the sound in mic; @return the gain at its end */
uint32_t run(uint8_t micGain)
{
    state.settings.digMicGain = micGain;
    micAt = 0;
    peaks.clear();
    micDone = false;
    REQUIRE(dmrTxVoice_start());
    while (!micDone)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    dmrTxVoice_stop();
    uint32_t peak, rms, gain;
    dmrTxVoice_micLevel(&peak, &rms, &gain);
    mic.clear();
    return gain;
}

float loudest(size_t from, size_t to)
{
    return *std::max_element(peaks.begin() + from, peaks.begin() + to);
}

float quietest(size_t from, size_t to)
{
    return *std::min_element(peaks.begin() + from, peaks.begin() + to);
}
} // namespace

extern "C" {
pathId audioPath_request(enum AudioSource, enum AudioSink, enum AudioPriority)
{
    return 1;
}

enum PathStatus audioPath_getStatus(const pathId)
{
    return PATH_OPEN;
}

void audioPath_release(const pathId)
{
}

streamId audioStream_start(const pathId, stream_sample_t *const, const size_t,
                           const uint32_t, const uint8_t)
{
    return 1;
}

void audioStream_terminate(const streamId)
{
}

dataBlock_t inputStream_getData(streamId)
{
    if (micAt + 960 > mic.size()) {
        micDone = true;
        return { NULL, 0 };
    }
    micAt += 960;
    return { &mic[micAt - 960], 960 };
}

bool remoteAudio_active(void)
{
    return fromRemote;
}

void remoteAudio_read(int16_t *samples, size_t n)
{
    for (size_t i = 0; i < n; i++)
        samples[i] =
            (int16_t)std::lround(remoteAmp * std::sin(M_PI * i / 4.0));
    if (peaks.size() >= 50)
        micDone = true;
}

void mbe_openrtxLock(void)
{
}

void mbe_openrtxUnlock(void)
{
}

mbe_ambe2450_encoder *mbe_ambe2450EncoderAlloc(void)
{
    return reinterpret_cast<mbe_ambe2450_encoder *>(&dummy);
}

void mbe_ambe2450EncoderReset(mbe_ambe2450_encoder *)
{
}

int mbe_encodeAmbe2450Parms(mbe_ambe2450_encoder *, const float *samples,
                            char ambe_d[49], mbe_parms *,
                            const mbe_parms *)
{
    float p = 0;
    for (int i = 0; i < 160; i++)
        p = std::max(p, std::fabs(samples[i]));
    peaks.push_back(p);
    memset(ambe_d, 0, 49);
    return 0;
}

void mbe_moveMbeParms(const mbe_parms *, mbe_parms *)
{
}

void mbe_initMbeParms(mbe_parms *, mbe_parms *, mbe_parms *)
{
}
}

TEST_CASE("Mic gate: noise is silence and does not raise the gain",
          "[dmr][tx]")
{
    fromRemote = false;
    sound(1000, 60);
    REQUIRE(run(0) == 8); /* AGC_START */
    REQUIRE(peaks.size() == 50);
    REQUIRE(loudest(0, 50) == 0.0f);
}

TEST_CASE("Mic gate: speech opens it at once and holds it half a second",
          "[dmr][tx]")
{
    fromRemote = false;
    sound(1000, 60);  /* Frames 0 to 49 */
    sound(200, 1000); /* 50 to 59 */
    sound(400, 60);   /* 60 to 79: a pause between words */
    sound(200, 1000); /* 80 to 89 */
    sound(1000, 60);  /* 90 to 139 */
    run(0);
    REQUIRE(peaks.size() == 140);
    REQUIRE(loudest(0, 50) == 0.0f);
    /* The first frame of the speech is there, at the gain kept */
    REQUIRE(peaks[50] > 0.2f);
    /* Through the pause, and 25 frames at the end */
    REQUIRE(quietest(50, 114) > 0.0f);
    REQUIRE(loudest(116, 140) == 0.0f);
}

TEST_CASE("Mic gate: not with a fixed gain, nor for the computer's speech",
          "[dmr][tx]")
{
    fromRemote = false;
    sound(1000, 60);
    REQUIRE(run(2) == 8);
    REQUIRE(quietest(1, 50) > 0.0f);

    fromRemote = true;
    remoteAmp = 60;
    REQUIRE(run(0) > 8);
    REQUIRE(quietest(0, 50) > 0.0f);
}
