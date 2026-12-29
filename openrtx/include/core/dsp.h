/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DSP_H
#define DSP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * This header contains various DSP utilities which can be used to condition
 * input or output signals when implementing digital modes on OpenRTX.
 */

/**
 * Reset the state variables of a DSP object.
 *
 * @param state: state variable.
 */
#define dsp_resetState(state) memset(&state, 0x00, sizeof(state))

/**
 * Data structure holding the internal state of a DC blocking filter.
 */
struct dcBlock {
    int32_t accum;
    int32_t prevIn;
    int32_t prevOut;
};

/**
 * Run a single step of the DC blocking filter.
 *
 * @param dcb: pointer to DC filter state.
 * @param sample: input sample.
 * @return filtered sample
 */
int16_t dsp_dcBlockFilter(struct dcBlock *dcb, int16_t sample);

/**
 * Remove the DC offset from a collection of samples, processing data in-place.
 *
 * @param state: pointer to the data structure containing the filter state.
 * @param buffer: buffer containing the audio samples.
 * @param length: number of samples contained in the buffer.
 */
static inline void dsp_removeDcOffset(struct dcBlock *dcb, int16_t *buffer,
                                      const size_t length)
{
    for (size_t i = 0; i < length; i++)
        buffer[i] = dsp_dcBlockFilter(dcb, buffer[i]);
}

/**
 * Data structure holding the internal state of a decimation block.
 */
struct decimatorState {
    int32_t accumulator;
    uint32_t count;
};

/**
 * @brief Run a single step of the oversampling decimation filter.
 *
 * Accumulates input samples and returns their truncated integer average
 * once the oversampling factor number of samples have been collected.
 *
 * @param state: pointer to the decimator state.
 * @param sample: pointer to the audio sample. Contains the value of the
 * decimated output when the function returns true.
 * @param ratio: sample decimation ratio.
 * @return true when a decimated sample is ready, false otherwise.
 */
bool dsp_decimator(struct decimatorState *state, int16_t *sample,
                   uint16_t ratio);

/**
 * @brief Limit a sample to 16 bits with a soft knee.
 *
 * Unchanged up to 16384; above, the excess is squeezed towards full scale
 * (slope 1 at the knee, never past 32767), so a peak that the gain pushed
 * over full scale is rounded off, not cut flat: a hard clip is the harsh,
 * crackling sound of an overdriven microphone.
 *
 * @param x: the sample, after the gain, any 32 bit value.
 * @return the limited sample, -32767 to 32767.
 */
int16_t dsp_softClip(int32_t x);

/** Taps of the decimating low-pass filter (Hamming windowed sinc) */
#define DSP_FIR_TAPS 128

/**
 * State of the decimating FIR low-pass filter: its taps and the last input
 * samples, each stored twice so that the dot product never wraps.
 */
struct firDecimatorState {
    float taps[DSP_FIR_TAPS];
    float hist[2 * DSP_FIR_TAPS];
    uint32_t pos;
    uint32_t count;
    uint32_t ratio;
};

/**
 * @brief Set up a decimating low-pass filter, unity gain at DC.
 *
 * The cutoff is 0.45 of the output rate (-6 dB): sound above half the output
 * rate is cut by more than 50 dB, so it cannot fold back into the speech as
 * it does with an average (only -17 dB at 7 kHz for 48 to 8 kHz).
 *
 * @param state: pointer to the decimator state.
 * @param ratio: sample decimation ratio.
 */
void dsp_firDecimatorInit(struct firDecimatorState *state, uint16_t ratio);

/**
 * @brief Run a single step of the FIR decimation filter.
 *
 * The dot product is computed only for the output samples, once every ratio
 * input samples.
 *
 * @param state: pointer to the decimator state, set up by
 * dsp_firDecimatorInit().
 * @param sample: pointer to the audio sample. Contains the value of the
 * decimated output when the function returns true.
 * @return true when a decimated sample is ready, false otherwise.
 */
bool dsp_firDecimator(struct firDecimatorState *state, int16_t *sample);

#ifdef __cplusplus
}
#endif // __cplusplus

#endif /* DSP_H */
