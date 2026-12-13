/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Example Ultra 62 channel list covering all 8 modes: copy this file, put in
 * your own channels, then build and flash it next to the firmware (see
 * scripts/c62/README.md -> "Custom Channel Lists", or import directly in the
 * Browser Channel Editor):
 *
 *     python3 scripts/chlist.py my_channels.h -o channels.bin
 *     cskburn -s /dev/ttyUSB0 -C 6 -b 115200 -v --verify-all \
 *         0x2c0000 channels.bin
 *
 * One entry per line, C comments allowed. Names: ASCII; 12 characters show
 * on the main screen for channels, 16 for talkgroups.
 */

/*
 * Generic receive-only channels (25 kHz): name, frequency in Hz, and OPMODE_*.
 */
CPS_CHANNEL("2m Simplex", 146550000, OPMODE_FM)
CPS_CHANNEL("M17 Simplex", 433475000, OPMODE_M17)
CPS_CHANNEL("TETRA Site 1", 421012500, OPMODE_TETRA)
CPS_CHANNEL("TETRA Site 2", 421037500, OPMODE_TETRA)

/*
 * FM channels: name, RX Hz, TX Hz (0 = receive only), width (12500 or 25000),
 * RX tone, TX tone (CTCSS in tenths of Hz, DCS as D023N/D023I, or 0 for none).
 */
FM_CHANNEL("2m Calling", 146520000, 146520000, 25000, 0, 0)
FM_CHANNEL("70cm Rptr", 443150000, 448150000, 12500, 1035, 1035)
FM_CHANNEL("Marine 16", 156800000, 0, 25000, 0, 0)
FM_CHANNEL("GMRS 1 DCS", 462562500, 462562500, 12500, D023N, D023N)

/*
 * DMR: simplex DMO channels (key "" or 1..10 hex digits for Enhanced Privacy,
 * optional TG, CC 0..15, TS 1..2, PRIVATE, TX/RX_ONLY) and contact aliases
 * (optional DMR_PRIVATE, DMR_BLOCK, DMR_PRIO(1..15)).
 */
DMR_CHANNEL("DMR Simplex", 441000000, "", 99, 1, 1)
DMR_CHANNEL("DMR Rptr RO", 443850000, "", RX_ONLY)
DMR_ID(91, "Worldwide", DMR_PRIO(5))
DMR_ID(99, "Simplex")
DMR_ID(3020, "Ontario")

/*
 * P25 Phase 1: conventional (optional TX split, NAC 0x000..0xFFF, TG(tx_tg), TX/RX_ONLY),
 * trunked sites (up to 16 CCs, RX-only), talkgroup aliases (optional SYS(id)),
 * and radio ID aliases.
 */
P25_CHANNEL("P25 Simplex", 146580000, 0x293, TX)
P25_CHANNEL("P25 Rptr", 443150000, TX(448150000), 0x293, TG(1024), TX)
P25_SITE("Metro P25", 439125000, 439137500)
P25_TG(1024, "Dispatch", P25_ALLOW | P25_PRIORITY(5), SYS(0x100))
P25_RID(123456, "Unit 1")

/*
 * Yaesu System Fusion (YSF): name, RX Hz [, TX Hz | +/-shift][, rx_dgid [, tx_dgid]][, TX|RX_ONLY]
 * (rx_dgid 0..99, tx_dgid 0 = Settings or 1..100 = DG-ID 00..99).
 */
YSF_CHANNEL("YSF Hotspot", 439125000, 0, TX)
YSF_CHANNEL("YSF Rptr", 443200000, +5000000, 0, 1, TX)

/*
 * D-STAR DV: name, RX Hz [, TX Hz | +/-shift][, TX | RX_ONLY]
 */
DSTAR_CHANNEL("DSTAR Simp", 433612500, TX)
DSTAR_CHANNEL("DSTAR Rptr", 443250000, +5000000, TX)

/*
 * NXDN48: name, RX Hz [, TX Hz | +/-shift][, ran [, tg]][, LCN(n)][, TX|RX_ONLY]
 */
NXDN_CHANNEL("NXDN Listen", 160830000)
NXDN_CHANNEL("NXDN Simplex", 433500000, 1, 100, TX)
NXDN_ID(100, "Dispatch")

/*
 * TETRA talkgroup filters, identities, numbering-plan ranges & location areas
 * (see scripts/c62/TETRA.md for full details).
 */
TETRA_FILTER(OPS, "Operations")
TETRA_FILTER(MAINT, "Maintenance")

TETRA_ID(1001, "Dispatch", TF(OPS) | TF_PRIORITY(5))
TETRA_ID(1002, "Ops Talk", TF(OPS))
TETRA_ID(2001, "Maint Crew", TF(MAINT))
TETRA_ID(9999, "Emergency", TF_EVERY | TF_ALARM)
TETRA_ID_RANGE(500001, 500999, "Unit %u", 500000, TF(OPS))

TETRA_LA(1, "Downtown")
TETRA_LA(2, "Airport")
