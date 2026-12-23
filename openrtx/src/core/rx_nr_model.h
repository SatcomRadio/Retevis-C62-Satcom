/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RX_NR_MODEL_H
#define RX_NR_MODEL_H

#define RX_NR_FIR_TAPS 49
#define RX_NR_BANDS 16
#define RX_NR_INPUTS (4 * RX_NR_BANDS)
#define RX_NR_HIDDEN 32

/* Low-pass of both resampling filters, 48 kHz to 16 kHz and back */
extern const float rxNr_fir[RX_NR_FIR_TAPS];
/* The network: inputs normalised, one hidden layer, a gain per band out */
extern const float rxNr_meanIn[RX_NR_INPUTS];
extern const float rxNr_scaleIn[RX_NR_INPUTS];
extern const float rxNr_bias1[RX_NR_HIDDEN];
extern const float rxNr_weight1[RX_NR_INPUTS * RX_NR_HIDDEN];
extern const float rxNr_bias2[RX_NR_BANDS];
extern const float rxNr_weight2[RX_NR_HIDDEN * RX_NR_BANDS];

#endif /* RX_NR_MODEL_H */
