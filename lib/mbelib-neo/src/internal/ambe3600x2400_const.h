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
 * @brief Internal AMBE 3600x2400 quantization tables and constants.
 *
 * @note Internal use only; the header is not installed. OpenRTX: the tables
 *       are defined once, in src/ambe/ambe3600x2400_const.c, not static
 *       here, so that the decoder and the encoder share one copy
 *       (README.OpenRTX).
 */

#ifndef MBEINT_AMBE3600X2400_CONST_H
#define MBEINT_AMBE3600X2400_CONST_H

extern const int AmbePlusLmprbl[57][4];
extern const float AmbePlusDg[64];
extern const float AmbePlusPRBA24[512][3];
extern const float AmbePlusPRBA58[128][4];
extern const float AmbePlusHOCb5[16][4];
extern const float AmbePlusHOCb6[16][4];
extern const float AmbePlusHOCb7[16][4];
extern const float AmbePlusHOCb8[16][4];

#endif
