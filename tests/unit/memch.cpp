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

extern "C" {
int memch_flashRead(uint32_t off, void *buf, size_t len)
{
    if (off + len > sizeof(zones))
        return -1;
    memcpy(buf, zones + off, len);
    return 0;
}

int memch_flashErase(uint32_t off)
{
    memset(zones + (off & ~0xFFFu), 0xFF, 0x1000);
    return 0;
}

int memch_flashWrite(uint32_t off, const void *buf, size_t len)
{
    if (off + len > sizeof(zones))
        return -1;
    /* NOR flash: bits only go from 1 to 0 */
    const uint8_t *p = static_cast<const uint8_t *>(buf);
    for (size_t i = 0; i < len; i++)
        zones[off + i] &= p[i];
    return 0;
}

int memch_legacyRead(uint32_t off, void *buf, size_t len)
{
    if (off + len > sizeof(legacy))
        return -1;
    memcpy(buf, legacy + off, len);
    return 0;
}
}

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
