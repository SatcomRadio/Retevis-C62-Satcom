/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RX_NR_MODEL_H
#define RX_NR_MODEL_H

#include "core/rx_nr_fir.h"

#define RX_NR_BANDS 16
#define RX_NR_INPUTS (4 * RX_NR_BANDS)
#define RX_NR_HIDDEN 32

/* The network: inputs normalised, one hidden layer, a gain per band out */
extern const float rxNr_meanIn[RX_NR_INPUTS];
extern const float rxNr_scaleIn[RX_NR_INPUTS];
extern const float rxNr_bias1[RX_NR_HIDDEN];
extern const float rxNr_weight1[RX_NR_INPUTS * RX_NR_HIDDEN];
extern const float rxNr_bias2[RX_NR_BANDS];
extern const float rxNr_weight2[RX_NR_HIDDEN * RX_NR_BANDS];

#endif /* RX_NR_MODEL_H */
