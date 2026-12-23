/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RX_NR_FIR_H
#define RX_NR_FIR_H

#ifdef __cplusplus
extern "C" {
#endif

#define RX_NR_FIR_TAPS 49

/* Low-pass of both resampling filters, 48 kHz to 16 kHz and back */
extern const float rxNr_fir[RX_NR_FIR_TAPS];

#ifdef __cplusplus
}
#endif

#endif /* RX_NR_FIR_H */
