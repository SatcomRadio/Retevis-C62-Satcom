/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CSK6_CODEC_H
#define CSK6_CODEC_H

#include <interfaces/audio.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * C62 audio through the CSK6 codec and DSP: one 48 kHz stereo stream each way,
 * microphone/speaker on the left and the BK4819 on the right. The device
 * configuration is a bool, true for capture.
 */
extern const struct audioDriver csk6_codec_audio_driver;

/**
 * Configure the codec and start the DSP audio worker.
 * @return zero on success, a negative error code on failure.
 */
int csk6codec_init(void);

/** Cancel streams, join the worker and release DSP audio resources. */
void csk6codec_terminate(void);

/**
 * Enable or disable DSP audio for a board-selected route.
 * The caller handles GPIOs and radio AF muxing and ensures route compatibility.
 *
 * @param source: audio source.
 * @param sink: audio destination.
 * @param enabled: true to enable, false to disable and cancel its stream.
 */
void csk6codec_setRoute(enum AudioSource source, enum AudioSink sink,
                        bool enabled);

/**
 * Keep the microphone captured without a route to it, for its level (VOX).
 *
 * @param on: true to keep capturing.
 */
void csk6codec_setMicMonitor(bool on);

/**
 * @return the microphone level, 0 to 255: the peak of the last 10 ms,
 * falling over about 0.15 s. 0 while the microphone is not captured.
 */
uint8_t csk6codec_getMicLevel(void);

/**
 * Keep the received FM audio heard for instant replay (CONFIG_REPLAY).
 *
 * @param on: true while the channel is heard.
 */
void csk6codec_setRxRecord(bool on);

/** Noise reduction of the radio audio sent to the speaker, see audio.h */
void csk6codec_setRxNr(uint8_t level, bool am);
struct rxNrStats;
void csk6codec_getRxNrStats(struct rxNrStats *s);

/**
 * @return rounds of the codec worker so far, about one a millisecond while
 * it runs (self test).
 */
uint32_t csk6codec_loops(void);

/**
 * @return the result of opening the DSP audio streams: 0, or an error.
 */
int csk6codec_initResult(void);

/**
 * The speaker's DSP FIFO since the last call, for the log.
 *
 * @param underruns: times found empty while playing, in all.
 * @param minQueuedMs: its lowest fill, ms.
 * @param maxGapMs: the longest time between two writes to it, ms.
 */
void csk6codec_speakerStats(uint32_t *underruns, uint32_t *minQueuedMs,
                            uint32_t *maxGapMs);

/**
 * Start a continuous sine beep mixed directly into the speaker stream without
 * requesting an audio path or muting RX audio.
 *
 * @param freq: tone frequency, Hz (0 stops the beep).
 */
void csk6codec_beepStart(uint16_t freq);

/** Stop the mixed speaker beep. */
void csk6codec_beepStop(void);

/** @return true while a mixed speaker beep is active. */
bool csk6codec_beepActive(void);

/** Refresh speaker_enable GPIO for route or beep changes (audio_c62.c). */
void audio_c62_refreshSpeaker(void);

#ifdef __cplusplus
}
#endif

#endif /* CSK6_CODEC_H */
