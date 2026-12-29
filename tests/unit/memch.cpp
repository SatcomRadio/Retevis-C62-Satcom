/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Channel zones store (openrtx/src/core/memch.c) on a flash kept in RAM:
 * the bank picked by its sequence number, a bad CRC falling back to the
 * other bank, the migration of the old M1-M200 store and zones kept apart.
 * The offsets are those of zones_design.md.
 */

#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <cstring>
#include <string>
#include "core/chlist.h"
#include "core/memch.h"

static uint8_t zones[0x30000];
static uint8_t legacy[0x4000];
static bool failFlashWrite;
static uint8_t mockNvmRecord[256];
static size_t mockNvmLen;
static bool mockNvmValid;
static long long mockTick;

extern "C" {
int memch_flashRead(uint32_t off, void *buf, size_t len)
{
    if (off > sizeof(zones) || len > sizeof(zones) - off)
        return -1;
    memcpy(buf, zones + off, len);
    return 0;
}

int memch_flashErase(uint32_t off)
{
    if (failFlashWrite)
        return -1;
    memset(zones + (off & ~0xFFFu), 0xFF, 0x1000);
    return 0;
}

int memch_flashWrite(uint32_t off, const void *buf, size_t len)
{
    if (failFlashWrite)
        return -1;
    if (off > sizeof(zones) || len > sizeof(zones) - off)
        return -1;
    /* NOR flash: bits only go from 1 to 0 */
    const uint8_t *p = static_cast<const uint8_t *>(buf);
    for (size_t i = 0; i < len; i++)
        zones[off + i] &= p[i];
    return 0;
}

int memch_legacyRead(uint32_t off, void *buf, size_t len)
{
    if (off > sizeof(legacy) || len > sizeof(legacy) - off)
        return -1;
    memcpy(buf, legacy + off, len);
    return 0;
}

int nvm_read(const uint32_t idx, const uint32_t part, uint32_t offset,
             void *data, size_t len)
{
    (void)idx;
    (void)part;
    (void)offset;
    if (!mockNvmValid || len > mockNvmLen)
        return -1;
    memcpy(data, mockNvmRecord, len);
    return 0;
}

int nvm_write(const uint32_t idx, const uint32_t part, uint32_t offset,
              const void *data, size_t len)
{
    (void)idx;
    (void)part;
    (void)offset;
    if (len > sizeof(mockNvmRecord))
        return -1;
    memcpy(mockNvmRecord, data, len);
    mockNvmLen = len;
    mockNvmValid = true;
    return 0;
}

long long getTick()
{
    return mockTick;
}
}

#ifndef CONFIG_CHEDITS
#define CONFIG_CHEDITS
#endif
#ifndef CONFIG_MEMCH
#define CONFIG_MEMCH
#endif
#ifndef CONFIG_CHLIST
#define CONFIG_CHLIST
#endif
#include "../../openrtx/src/core/chedits.c"
#include "../../platform/drivers/CPS/cps_io_builtin.c"

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static void wr32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static void blank()
{
    memset(zones, 0xFF, sizeof(zones));
    memset(legacy, 0xFF, sizeof(legacy));
    failFlashWrite = false;
    memset(mockNvmRecord, 0, sizeof(mockNvmRecord));
    mockNvmLen = 0;
    mockNvmValid = false;
    mockTick = 0;
}

static channel_t fm(uint32_t hz, const char *name)
{
    channel_t ch;
    memset(&ch, 0, sizeof(ch));
    ch.mode = OPMODE_FM;
    ch.rx_frequency = hz;
    ch.tx_frequency = hz;
    ch.power = 5000;
    strncpy(ch.name, name, sizeof(ch.name) - 1);
    return ch;
}

static uint32_t rxOf(uint16_t slot)
{
    channel_t ch;
    return memch_read(slot, &ch) ? ch.rx_frequency : 0;
}

TEST_CASE("Empty flash reads as empty zones", "[memch]")
{
    blank();
    memch_init();
    REQUIRE(memch_ready());
    REQUIRE(memch_zone() == 0);
    REQUIRE(memch_count() == 0);
    char name[16];
    memch_zoneName(19, name, sizeof(name));
    REQUIRE(std::string(name) == "Zone 20");
}

TEST_CASE("Writes go to the other bank, the newest is read", "[memch]")
{
    blank();
    memch_init();
    channel_t a = fm(145175000, "One");
    channel_t b = fm(146500000, "Two");
    REQUIRE(memch_save(5, &a) == 0);
    REQUIRE(memch_save(6, &b) == 0);

    /* Zone 0: bank 0 seq 1, bank 1 seq 2, header as zones_design.md */
    const uint8_t *b0 = zones, *b1 = zones + 0x1000;
    REQUIRE(rd32(b0) == 0x48435a4fu);
    REQUIRE(b0[4] == 1);
    REQUIRE(b0[5] == 0);
    REQUIRE((b0[6] | (b0[7] << 8)) == 100);
    REQUIRE(rd32(b0 + 8) == 1);
    REQUIRE(rd32(b1 + 8) == 2);
    REQUIRE(rd32(b1 + 12) == chlist_crc32(b1 + 16, 3200));
    REQUIRE(memcmp(b1 + 16 + 5 * 32, "One", 4) == 0);

    memch_init();
    REQUIRE(rxOf(5) == 145175000);
    REQUIRE(rxOf(6) == 146500000);

    /* The serial compare: seq 0 is newer than 0xFFFFFFFF */
    wr32(zones + 8, 0xFFFFFFFFu);
    wr32(zones + 0x1000 + 8, 0);
    memch_init();
    REQUIRE(rxOf(6) == 146500000);
}

TEST_CASE("A bad CRC falls back to the other bank", "[memch]")
{
    blank();
    memch_init();
    channel_t a = fm(145175000, "One");
    channel_t b = fm(146500000, "Two");
    REQUIRE(memch_save(5, &a) == 0);     /* Bank 0 */
    REQUIRE(memch_save(6, &b) == 0);     /* Bank 1, newer */

    zones[0x1000 + 16 + 6 * 32] ^= 0x01; /* Bank 1 damaged */
    memch_init();
    REQUIRE(rxOf(5) == 145175000);
    REQUIRE(!memch_used(6));

    /* The next write goes over the damaged bank, after the valid one */
    REQUIRE(memch_save(7, &b) == 0);
    REQUIRE(rd32(zones + 0x1000 + 8) == 2);
    memch_init();
    REQUIRE(rxOf(7) == 146500000);
}

TEST_CASE("PC tools write bank 0 with seq 1", "[memch]")
{
    blank();
    uint8_t *z = zones + 3 * 0x2000;
    memset(z + 16, 0, 3200);
    uint8_t *r = z + 16 + 9 * 32;
    memcpy(r, "Repeater", 9);
    wr32(r + 16, 439000000);
    wr32(r + 20, 434000000);
    r[24] = 0x01; /* USED */
    r[27] = 50;
    wr32(z, 0x48435a4fu);
    z[4] = 1;
    z[5] = 3;
    z[6] = 100;
    z[7] = 0;
    wr32(z + 8, 1);
    wr32(z + 12, chlist_crc32(z + 16, 3200));

    memch_init();
    channel_t ch;
    REQUIRE(memch_read(309, &ch));
    REQUIRE(ch.mode == OPMODE_FM);
    REQUIRE(ch.tx_frequency == 434000000);
    REQUIRE(ch.power == 5000);
    REQUIRE(std::string(ch.name) == "Repeater");
    REQUIRE(memch_zoneCount(3) == 1);
}

TEST_CASE("Zones are kept apart", "[memch]")
{
    blank();
    memch_init();
    channel_t a = fm(145175000, "Z1");
    channel_t b = fm(439000000, "Z2");
    REQUIRE(memch_save(10, &a) == 0);
    REQUIRE(memch_save(150, &b) == 0);

    REQUIRE(memch_count() == 1);
    REQUIRE(memch_nth(0) == 10);
    REQUIRE(memch_nth(1) == -1);
    REQUIRE(memch_indexOf(150) == -1);

    REQUIRE(memch_setZone(1) == 0);
    REQUIRE(memch_renameZone(1, "Repeaters\x01") == 0);
    REQUIRE(memch_count() == 1);
    REQUIRE(memch_nth(0) == 150);
    REQUIRE(memch_indexOf(150) == 0);
    REQUIRE(memch_indexOf(10) == -1);

    /* Zone 0 untouched by the writes of zone 1 */
    REQUIRE(rd32(zones + 8) == 1);
    REQUIRE(rd32(zones + 0x2000 + 8) == 1);

    memch_init();
    REQUIRE(memch_zone() == 1);
    char name[16];
    memch_zoneName(1, name, sizeof(name));
    REQUIRE(std::string(name) == "Repeaters");
    REQUIRE(rd32(zones + 0x28000) == 0x4d4e5a4fu);
    REQUIRE(memcmp(zones + 0x28000 + 0x1000 + 32 + 16, "Repeaters", 10) == 0);

    REQUIRE(memch_delete(150) == 0);
    REQUIRE(memch_count() == 0);
    REQUIRE(memch_zoneCount(0) == 1);
}

TEST_CASE("M1-M200 move to zones 1 and 2, once", "[memch]")
{
    blank();
    /* Old store, bank 1 valid: M1 and M151 */
    uint8_t *bank = legacy + 0x2000;
    memset(bank + 16, 0, 200 * 32);
    for (int s : { 0, 150 }) {
        uint8_t *r = bank + 16 + s * 32;
        memcpy(r, "Old", 4);
        wr32(r + 16, 145000000 + s);
        wr32(r + 20, 145000000 + s);
        r[24] = 0x01;
    }
    wr32(bank, 0x48434d4fu);
    bank[4] = 1;
    bank[5] = 0;
    bank[6] = 200;
    bank[7] = 0;
    wr32(bank + 8, 7);
    wr32(bank + 12, chlist_crc32(bank + 16, 200 * 32));

    memch_init();
    REQUIRE(rxOf(0) == 145000000);
    REQUIRE(rxOf(150) == 145000150);
    REQUIRE(memch_zoneCount(0) == 1);
    REQUIRE(memch_zoneCount(1) == 1);
    REQUIRE(rd32(zones) == 0x48435a4fu);
    REQUIRE(rd32(zones + 0x2000) == 0x48435a4fu);
    REQUIRE(rd32(zones + 0x4000) == 0xFFFFFFFFu);
    REQUIRE(rd32(legacy + 0x2000) == 0x48434d4fu);

    /* Cleared on the radio: not brought back from the old store */
    REQUIRE(memch_delete(0) == 0);
    memch_init();
    REQUIRE(!memch_used(0));
    REQUIRE(rxOf(150) == 145000150);

    /* Cut after zone 1 was written: run again, M101-M200 not lost and zone 0 not rewritten */
    memset(zones, 0xFF, sizeof(zones));
    memch_init();
    memset(zones + 0x2000, 0xFF, 0x2000);
    memset(zones + 0x28000, 0xFF, 0x2000);
    memch_init();
    REQUIRE(rxOf(0) == 145000000);
    REQUIRE(rxOf(150) == 145000150);
    REQUIRE(rd32(zones + 0x1000) == 0xFFFFFFFFu); /* zone 0 bank 1 stayed erased */
    REQUIRE(rd32(zones + 0x28000) == 0x4d4e5a4fu);

    /* No old store: a zone saved on the radio is not cleared */
    memset(zones, 0xFF, sizeof(zones));
    memset(legacy, 0xFF, sizeof(legacy));
    memch_init();
    channel_t a = fm(145175000, "New");
    REQUIRE(memch_save(120, &a) == 0);
    memch_init();
    REQUIRE(rxOf(120) == 145175000);
}

TEST_CASE("A 16-character name from the PC is not read past", "[memch]")
{
    blank();
    channel_t a = fm(145175000, "x");
    memch_init();
    REQUIRE(memch_save(0, &a) == 0);
    /* Bank 0: the name fills its 16 bytes, CRC made again */
    memcpy(zones + 16, "ABCDEFGHIJKLMNOP", 16);
    wr32(zones + 12, chlist_crc32(zones + 16, 3200));
    memch_init();
    channel_t ch;
    REQUIRE(memch_read(0, &ch));
    REQUIRE(std::string(ch.name) == "ABCDEFGHIJKLMNOP");
}

TEST_CASE("Out-of-range power and digital fields are clamped on read", "[memch]")
{
    blank();
    channel_t a = fm(439125000, "HI");
    memch_init();
    REQUIRE(memch_save(0, &a) == 0);
    /* Corrupt power byte to 255 (25.5 W, over the 10 W limit) and recompute CRC */
    zones[16 + 27] = 255;
    wr32(zones + 12, chlist_crc32(zones + 16, 3200));
    memch_init();
    channel_t ch;
    REQUIRE(memch_read(0, &ch));
    REQUIRE(ch.power == CPS_DEFAULT_POWER);
}

TEST_CASE("memch_setZone persists and rolls back on flash failure", "[memch]")
{
    blank();
    memch_init();
    channel_t a = fm(145500000, "Z0");
    channel_t b = fm(439000000, "Z2A");
    channel_t c = fm(439125000, "Z2B");
    REQUIRE(memch_save(0, &a) == 0);
    REQUIRE(memch_save(200, &b) == 0);
    REQUIRE(memch_save(205, &c) == 0);

    REQUIRE(memch_setZone(2) == 0);
    REQUIRE(memch_zone() == 2);
    REQUIRE(memch_count() == 2);

    /* Failed flash write must leave active zone and count intact */
    failFlashWrite = true;
    REQUIRE(memch_setZone(0) < 0);
    REQUIRE(memch_zone() == 2);
    REQUIRE(memch_count() == 2);
    REQUIRE(memch_renameZone(2, "FailName") < 0);
    failFlashWrite = false;

    /* Out-of-range zone rejected */
    REQUIRE(memch_setZone(MEMCH_ZONES) < 0);
    REQUIRE(memch_zone() == 2);

    /* Persists across reboot */
    memch_init();
    REQUIRE(memch_zone() == 2);
    REQUIRE(memch_count() == 2);
}

TEST_CASE("Sparse slot memch_nth shifting and cross-zone isolation", "[memch]")
{
    blank();
    memch_init();
    channel_t hi = fm(439500000, "Slot50");
    channel_t lo = fm(145175000, "Slot10");
    channel_t other = fm(438000000, "Zone5");

    REQUIRE(memch_save(50, &hi) == 0);
    REQUIRE(memch_count() == 1);
    REQUIRE(memch_nth(0) == 50);
    REQUIRE(memch_indexOf(50) == 0);

    /* Inserting an earlier slot shifts slot 50 from index 0 to index 1 */
    REQUIRE(memch_save(10, &lo) == 0);
    REQUIRE(memch_count() == 2);
    REQUIRE(memch_nth(0) == 10);
    REQUIRE(memch_nth(1) == 50);
    REQUIRE(memch_indexOf(10) == 0);
    REQUIRE(memch_indexOf(50) == 1);

    /* Modifying Zone 5 does not perturb Zone 0 counts or indices */
    REQUIRE(memch_save(500, &other) == 0);
    REQUIRE(memch_zone() == 0);
    REQUIRE(memch_count() == 2);
    REQUIRE(memch_zoneCount(5) == 1);
    REQUIRE(memch_indexOf(500) == -1);
    REQUIRE(memch_delete(500) == 0);
    REQUIRE(memch_zoneCount(5) == 0);
    REQUIRE(memch_count() == 2);
    REQUIRE(memch_nth(1) == 50);
}

TEST_CASE("RX-only and out-of-band channels round-trip cleanly", "[memch]")
{
    blank();
    memch_init();

    channel_t tetra;
    memset(&tetra, 0, sizeof(tetra));
    tetra.mode = OPMODE_TETRA;
    tetra.bandwidth = BW_25;
    tetra.rx_only = 1;
    tetra.rx_frequency = 390125000;
    tetra.tx_frequency = 390125000;
    tetra.power = 1000;
    strncpy(tetra.name, "TETRA390", sizeof(tetra.name) - 1);

    channel_t air;
    memset(&air, 0, sizeof(air));
    air.mode = OPMODE_FM;
    air.bandwidth = BW_12_5;
    air.rx_only = 1;
    air.rx_frequency = 121500000;
    air.tx_frequency = 0;
    air.power = 0;
    strncpy(air.name, "Guard", sizeof(air.name) - 1);

    REQUIRE(memch_save(3, &tetra) == 0);
    REQUIRE(memch_save(4, &air) == 0);

    memch_init();
    channel_t out;
    REQUIRE(memch_read(3, &out));
    REQUIRE(out.mode == OPMODE_TETRA);
    REQUIRE(out.rx_only == 1);
    REQUIRE(out.rx_frequency == 390125000);

    REQUIRE(memch_read(4, &out));
    REQUIRE(out.mode == OPMODE_FM);
    REQUIRE(out.rx_only == 1);
    REQUIRE(out.rx_frequency == 121500000);
    REQUIRE(out.tx_frequency == 0);

    // A VFO saved in the airband has no flag: it is receive only all the same
    air.rx_only = 0;
    REQUIRE(memch_save(4, &air) == 0);
    REQUIRE(memch_read(4, &out));
    REQUIRE(out.rx_only == 1);
}

TEST_CASE("NULL pointer guards on public memch API", "[memch]")
{
    blank();
    memch_init();
    channel_t a = fm(145500000, "Safe");
    REQUIRE(memch_save(0, &a) == 0);

    REQUIRE(!memch_read(0, nullptr));
    REQUIRE(memch_save(0, nullptr) < 0);
    REQUIRE(memch_rename(0, nullptr) < 0);
    REQUIRE(memch_renameZone(0, nullptr) < 0);

    char buf[8] = "keep";
    memch_zoneName(0, nullptr, 8);
    memch_zoneName(0, buf, 0);
    REQUIRE(std::string(buf) == "keep");
}

TEST_CASE("DMR timeslot clamping clears TS_SET when out of range", "[memch]")
{
    blank();
    memch_init();

    channel_t dmr;
    memset(&dmr, 0, sizeof(dmr));
    dmr.mode = OPMODE_DMR;
    dmr.rx_frequency = 438500000;
    dmr.tx_frequency = 438500000;
    dmr.power = 2500;
    dmr.dmr.rxColorCode = 3;
    dmr.dmr.txColorCode = 3;
    dmr.dmr.dmr_timeslot = 2;
    dmr.dmr.txTg = 505;
    dmr.dmr.txFlags = DMR_CH_CC_SET | DMR_CH_TS_SET;
    strncpy(dmr.name, "DMR2", sizeof(dmr.name) - 1);

    REQUIRE(memch_save(0, &dmr) == 0);
    channel_t out;
    REQUIRE(memch_read(0, &out));
    REQUIRE(out.dmr.dmr_timeslot == 2);
    REQUIRE((out.dmr.txFlags & DMR_CH_TS_SET) != 0);

    /* Corrupt reserved[2] (timeslot) to 5 while MEMCH_F_RX_DCS is set */
    zones[16 + 30] = 5;
    wr32(zones + 12, chlist_crc32(zones + 16, 3200));
    memch_init();
    REQUIRE(memch_read(0, &out));
    REQUIRE(out.dmr.dmr_timeslot == 0);
    REQUIRE((out.dmr.txFlags & DMR_CH_TS_SET) == 0);
    REQUIRE((out.dmr.txFlags & DMR_CH_CC_SET) != 0);
}

TEST_CASE("chedits flush, cancel, and deleted-slot protection", "[memch]")
{
    blank();
    memch_init();
    chedits_init();

    /* List channel edit flushed immediately on shutdown */
    channel_t base = fm(146520000, "Call");
    base.power = 5000;
    channel_t edited = base;
    edited.power = 1000;
    REQUIRE(chedits_note(0, &base, &edited));
    REQUIRE(!mockNvmValid);
    chedits_flush();
    REQUIRE(mockNvmValid);

    chedits_init();
    channel_t loaded = base;
    chedits_apply(0, &loaded);
    REQUIRE(loaded.power == 1000);

    /* Deferred saved-slot edit flushed immediately on shutdown */
    channel_t slotCh = fm(439000000, "Rpt");
    slotCh.power = 5000;
    REQUIRE(memch_save(7, &slotCh) == 0);
    slotCh.power = 2500;
    chedits_noteSaved(7, &slotCh);
    chedits_flush();
    memch_init();
    channel_t readBack;
    REQUIRE(memch_read(7, &readBack));
    REQUIRE(readBack.power == 2500);

    /* Canceled or deleted slot must not be overwritten or revived by flush */
    slotCh.power = 1000;
    chedits_noteSaved(7, &slotCh);
    chedits_cancelSaved(7);
    chedits_flush();
    REQUIRE(memch_read(7, &readBack));
    REQUIRE(readBack.power == 2500);

    slotCh.power = 1000;
    chedits_noteSaved(7, &slotCh);
    REQUIRE(memch_delete(7) == 0);
    chedits_flush();
    REQUIRE(!memch_used(7));
}

TEST_CASE("All supported modes round-trip through memch", "[memch]")
{
    blank();
    memch_init();

    // 0: FM with CTCSS RX + inverted DCS TX
    channel_t chFm;
    memset(&chFm, 0, sizeof(chFm));
    chFm.mode = OPMODE_FM;
    chFm.bandwidth = BW_25;
    chFm.rx_frequency = 146880000u;
    chFm.tx_frequency = 146280000u;
    chFm.power = 5000u;
    chFm.fm.rxToneEn = 1;
    chFm.fm.rxTone = CTCSS_88_5;
    chFm.fm.txToneEn = 1;
    chFm.fm.txTone = 0; /* DCS 023 */
    chFm.txDcs = 1;
    chFm.txDcsInv = 1;
    strcpy(chFm.name, "FM Rpt");

    // 1: AM Airband (stored as OPMODE_FM, forced rx_only)
    channel_t chAm;
    memset(&chAm, 0, sizeof(chAm));
    chAm.mode = OPMODE_FM;
    chAm.bandwidth = BW_12_5;
    chAm.rx_frequency = 118100000u;
    chAm.tx_frequency = 118100000u;
    chAm.power = 1000u;
    chAm.rx_only = 0;
    strcpy(chAm.name, "Tower AM");

    // 2: DMR
    channel_t chDmr;
    memset(&chDmr, 0, sizeof(chDmr));
    chDmr.mode = OPMODE_DMR;
    chDmr.bandwidth = BW_12_5;
    chDmr.rx_frequency = 439125000u;
    chDmr.tx_frequency = 439125000u;
    chDmr.power = 2500u;
    chDmr.dmr.rxColorCode = 3;
    chDmr.dmr.txColorCode = 5;
    chDmr.dmr.dmr_timeslot = 2;
    chDmr.dmr.txTg = 50500u;
    chDmr.dmr.txFlags = DMR_CH_CC_SET | DMR_CH_TS_SET | DMR_CH_PRIVATE;
    strcpy(chDmr.name, "DMR HS");

    // 3: M17
    channel_t chM17;
    memset(&chM17, 0, sizeof(chM17));
    chM17.mode = OPMODE_M17;
    chM17.bandwidth = BW_12_5;
    chM17.rx_frequency = 433475000u;
    chM17.tx_frequency = 433475000u;
    chM17.power = 5000u;
    chM17.m17.rxCan = 7;
    chM17.m17.txCan = 9;
    strcpy(chM17.name, "M17 Simp");

    // 4: TETRA
    channel_t chTetra;
    memset(&chTetra, 0, sizeof(chTetra));
    chTetra.mode = OPMODE_TETRA;
    chTetra.bandwidth = BW_25;
    chTetra.rx_only = 1;
    chTetra.rx_frequency = 390125000u;
    chTetra.tx_frequency = 390125000u;
    chTetra.power = 1000u;
    strcpy(chTetra.name, "TETRA");

    // 5: NXDN
    channel_t chNxdn;
    memset(&chNxdn, 0, sizeof(chNxdn));
    chNxdn.mode = OPMODE_NXDN;
    chNxdn.bandwidth = BW_12_5;
    chNxdn.rx_frequency = 439125000u;
    chNxdn.tx_frequency = 439125000u;
    chNxdn.power = 1000u;
    chNxdn.nxdn.ran = 13; /* RAN 12 */
    chNxdn.nxdn.txTg = 1024u;
    chNxdn.nxdn.lcn = 42u;
    strcpy(chNxdn.name, "NXDN48");

    // 6: P25
    channel_t chP25;
    memset(&chP25, 0, sizeof(chP25));
    chP25.mode = OPMODE_P25;
    chP25.bandwidth = BW_12_5;
    chP25.rx_frequency = 439125000u;
    chP25.tx_frequency = 439125000u;
    chP25.power = 5000u;
    chP25.p25.rxNac = 0x293u + 1u;
    chP25.p25.txTg = 1024u;
    chP25.p25.flags = 0u;
    strcpy(chP25.name, "P25 Conv");

    // 7: YSF
    channel_t chYsf;
    memset(&chYsf, 0, sizeof(chYsf));
    chYsf.mode = OPMODE_YSF;
    chYsf.bandwidth = BW_12_5;
    chYsf.rx_frequency = 439125000u;
    chYsf.tx_frequency = 439125000u;
    chYsf.power = 2500u;
    chYsf.ysf.rxDgId = 10u;
    chYsf.ysf.txDgId = 21u; /* TX DG-ID 20 */
    strcpy(chYsf.name, "YSF Room");

    // 8: D-STAR
    channel_t chDstar;
    memset(&chDstar, 0, sizeof(chDstar));
    chDstar.mode = OPMODE_DSTAR;
    chDstar.bandwidth = BW_12_5;
    chDstar.rx_frequency = 439125000u;
    chDstar.tx_frequency = 439125000u;
    chDstar.power = 1000u;
    strcpy(chDstar.name, "DSTAR HS");

    const channel_t *all[] = { &chFm, &chAm, &chDmr, &chM17, &chTetra,
                               &chNxdn, &chP25, &chYsf, &chDstar };
    for (uint16_t i = 0; i < 9; i++)
        REQUIRE(memch_save(i, all[i]) == 0);

    // Reload from flash and verify every mode and parameter
    memch_init();
    REQUIRE(memch_count() == 9);
    REQUIRE(memch_slotToIndex(7) == 7);
    REQUIRE(memch_indexToSlot(7) == 7);
    REQUIRE(((MEMCH_PERSIST_FLAG | 7u) & MEMCH_PERSIST_MASK) == 7u);

    channel_t out;
    REQUIRE(memch_read(0, &out));
    REQUIRE(out.mode == OPMODE_FM);
    REQUIRE(out.bandwidth == BW_25);
    REQUIRE(out.fm.rxToneEn == 1);
    REQUIRE(out.fm.rxTone == CTCSS_88_5);
    REQUIRE(out.fm.txToneEn == 1);
    REQUIRE(out.txDcs == 1);
    REQUIRE(out.txDcsInv == 1);

    REQUIRE(memch_read(1, &out));
    REQUIRE(out.mode == OPMODE_FM);
    REQUIRE(out.rx_frequency == 118100000u);
    REQUIRE(out.rx_only == 1);

    REQUIRE(memch_read(2, &out));
    REQUIRE(out.mode == OPMODE_DMR);
    REQUIRE(out.dmr.rxColorCode == 3);
    REQUIRE(out.dmr.txColorCode == 5);
    REQUIRE(out.dmr.dmr_timeslot == 2);
    REQUIRE(out.dmr.txTg == 50500u);
    REQUIRE(out.dmr.txFlags == (DMR_CH_CC_SET | DMR_CH_TS_SET | DMR_CH_PRIVATE));

    REQUIRE(memch_read(3, &out));
    REQUIRE(out.mode == OPMODE_M17);
    REQUIRE(out.m17.rxCan == 7);
    REQUIRE(out.m17.txCan == 9);

    REQUIRE(memch_read(4, &out));
    REQUIRE(out.mode == OPMODE_TETRA);
    REQUIRE(out.rx_only == 1);

    REQUIRE(memch_read(5, &out));
    REQUIRE(out.mode == OPMODE_NXDN);
    REQUIRE(out.nxdn.ran == 13);
    REQUIRE(out.nxdn.txTg == 1024u);
    REQUIRE(out.nxdn.lcn == 42u);

    REQUIRE(memch_read(6, &out));
    REQUIRE(out.mode == OPMODE_P25);
    REQUIRE(out.p25.rxNac == 0x293u + 1u);
    REQUIRE(out.p25.txTg == 1024u);
    REQUIRE(out.p25.siteIdx == 0xFFu);

    REQUIRE(memch_read(7, &out));
    REQUIRE(out.mode == OPMODE_YSF);
    REQUIRE(out.ysf.rxDgId == 10u);
    REQUIRE(out.ysf.txDgId == 21u);

    REQUIRE(memch_read(8, &out));
    REQUIRE(out.mode == OPMODE_DSTAR);
    REQUIRE(out.rx_frequency == 439125000u);
}

TEST_CASE("cps_readChannel combines chlist and active zone cleanly",
          "[memch][chlist][cps]")
{
    blank();
    memch_init();

    // Build a minimal 2-channel OCHL image: [0]=FM, [1]=DMR
    static const char listNames[] = "ListFM\0ListDMR";
    uint8_t img[CHLIST_HEADER_SIZE + 2 * 20 + sizeof(listNames)];
    memset(img, 0, sizeof(img));
    memcpy(img, "OCHL", 4);
    img[4] = 2; /* 20 byte channels */
    img[6] = CHLIST_HEADER_SIZE;
    wr32(img + 8, (uint32_t)sizeof(img));
    img[16] = 2; /* 2 channels */
    uint32_t strAt = CHLIST_HEADER_SIZE + 2 * 20;
    wr32(img + 28, strAt);

    // Channel 0: FM
    uint8_t *c0 = img + CHLIST_HEADER_SIZE;
    wr32(c0 + 0, 146520000u);
    wr32(c0 + 4, 146520000u);
    wr32(c0 + 8, 0u);
    c0[12] = OPMODE_FM;
    c0[13] = BW_25;

    // Channel 1: DMR
    uint8_t *c1 = img + CHLIST_HEADER_SIZE + 20;
    wr32(c1 + 0, 439125000u);
    wr32(c1 + 4, 439125000u);
    wr32(c1 + 8, 7u);
    c1[12] = OPMODE_DMR;
    c1[13] = BW_12_5;

    memcpy(img + strAt, listNames, sizeof(listNames));
    wr32(img + 12, chlist_crc32(img + CHLIST_HEADER_SIZE,
                                sizeof(img) - CHLIST_HEADER_SIZE));
    REQUIRE(chlist_open(img, sizeof(img)) == 0);
    REQUIRE(chlist_channelCount() == 2);

    // Save 2 channels in Zone 1 (YSF, P25) and 1 channel in Zone 2 (D-STAR)
    channel_t z1a = fm(439125000u, "Z1_YSF");
    z1a.mode = OPMODE_YSF;
    channel_t z1b = fm(439250000u, "Z1_P25");
    z1b.mode = OPMODE_P25;
    channel_t z2a = fm(439500000u, "Z2_DSTAR");
    z2a.mode = OPMODE_DSTAR;
    REQUIRE(memch_save(2, &z1a) == 0);
    REQUIRE(memch_save(10, &z1b) == 0);
    REQUIRE(memch_save(105, &z2a) == 0);

    channel_t ch;
    REQUIRE(cps_readChannel(&ch, 0) == 0);
    REQUIRE(ch.mode == OPMODE_FM);
    REQUIRE(std::string(ch.name) == "ListFM");
    REQUIRE(cps_readChannel(&ch, 1) == 0);
    REQUIRE(ch.mode == OPMODE_DMR);
    REQUIRE(std::string(ch.name) == "ListDMR");
    REQUIRE(cps_readChannel(&ch, 2) == 0);
    REQUIRE(ch.mode == OPMODE_YSF);
    REQUIRE(std::string(ch.name) == "Z1_YSF");
    REQUIRE(cps_readChannel(&ch, 3) == 0);
    REQUIRE(ch.mode == OPMODE_P25);
    REQUIRE(std::string(ch.name) == "Z1_P25");
    REQUIRE(cps_readChannel(&ch, 4) == -1);

    // Switching active zone swaps only the zone tail after chlist
    REQUIRE(memch_setZone(1) == 0);
    REQUIRE(cps_readChannel(&ch, 0) == 0);
    REQUIRE(ch.mode == OPMODE_FM);
    REQUIRE(cps_readChannel(&ch, 1) == 0);
    REQUIRE(ch.mode == OPMODE_DMR);
    REQUIRE(cps_readChannel(&ch, 2) == 0);
    REQUIRE(ch.mode == OPMODE_DSTAR);
    REQUIRE(std::string(ch.name) == "Z2_DSTAR");
    REQUIRE(cps_readChannel(&ch, 3) == -1);

    chlist_close();
}
