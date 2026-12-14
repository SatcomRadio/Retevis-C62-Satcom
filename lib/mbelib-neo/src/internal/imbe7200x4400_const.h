// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Copyright (C) 2025 by arancormonk <180709949+arancormonk@users.noreply.github.com>
 *
 * Copyright (C) 2010 mbelib Author
 * GPG Key ID: 0xEA5EFE2C (9E7A 5527 9CDC EBF7 BF1B  D772 4F98 E863 EA5E FE2C)
 *
 * Portions were originally under the ISC license; this mbelib-neo
 * distribution is provided under GPL-2.0-or-later. See LICENSE for details.
 */

/**
 * @file
 * @brief Internal IMBE 7200x4400 quantization tables and constants.
 *
 * @note Internal use only; the header is not installed. OpenRTX: the tables
 *       are defined once, in src/imbe/imbe7200x4400_const.c, not static
 *       here, so that the decoder and the encoder share one copy
 *       (README.OpenRTX).
 */

#ifndef MBEINT_IMBE7200X4400_CONST_H
#define MBEINT_IMBE7200X4400_CONST_H

extern const float quantstep[11];
extern const float standdev[9];
extern const float B2[64];
extern const float ba[48][5][2];
extern const int hoba[48][50];
extern const int bo[48][79][2];
extern const int ImbeJi[48][6];

#endif
