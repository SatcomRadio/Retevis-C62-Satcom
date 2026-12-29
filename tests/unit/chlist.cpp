/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Channel list image checks, on the image scripts/chlist.py builds from
 * tests/unit/tetra_ids_list.h (CHLIST_IMAGE).
 */

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "core/chlist.h"
#include "interfaces/cps_io.h"
#include "rtx/rtx.h"

static std::vector<uint8_t> load()
{
    std::vector<uint8_t> image;
    FILE *f = std::fopen(CHLIST_IMAGE, "rb");
    REQUIRE(f != nullptr);
    int c;
    while ((c = std::fgetc(f)) != EOF)
        image.push_back((uint8_t)c);
    std::fclose(f);
    return image;
}

/** Recompute the CRC after changing the image */
static void reseal(std::vector<uint8_t> &image)
{
    uint32_t crc = chlist_crc32(image.data() + CHLIST_HEADER_SIZE,
                                image.size() - CHLIST_HEADER_SIZE);
    for (int i = 0; i < 4; i++)
        image[12 + i] = (uint8_t)(crc >> (8 * i));
}

TEST_CASE("Channel list CRC is CRC-32", "[chlist]")
{
    REQUIRE(chlist_crc32("123456789", 9) == 0xcbf43926u);
}

TEST_CASE("Channel list image is read", "[chlist]")
{
    std::vector<uint8_t> image = load();

    REQUIRE(chlist_open(image.data(), image.size()) == 0);
    REQUIRE(chlist_valid());
    REQUIRE(chlist_filterCount() == 3);
    REQUIRE(std::strcmp(chlist_filterName(0), "Subway") == 0);
    REQUIRE(chlist_filterName(3) == nullptr);

    struct chlistId id;
    REQUIRE(chlist_id(0, &id));
    REQUIRE(id.ssi != 0);
    REQUIRE(!chlist_id(chlist_idCount(), &id));

    struct chlistRange r;
    REQUIRE(chlist_rangeCount() > 0);
    REQUIRE(chlist_range(0, &r));
    REQUIRE(std::string(r.format).find("%u") != std::string::npos);

    // More room than the image is fine
    image.resize(image.size() + 100, 0xff);
    REQUIRE(chlist_open(image.data(), image.size()) == 0);
}

/** The image as before version 3: channels of 20 bytes, without the power */
static std::vector<uint8_t> withoutPower(const std::vector<uint8_t> &v3)
{
    size_t n = v3[16] | (v3[17] << 8);
    std::vector<uint8_t> v(v3.begin(), v3.begin() + CHLIST_HEADER_SIZE);
    for (size_t i = 0; i < n; i++) {
        auto at = v3.begin() + (long)(CHLIST_HEADER_SIZE + 24 * i);
        v.insert(v.end(), at, at + 20);
    }
    v.insert(v.end(), v3.begin() + (long)(CHLIST_HEADER_SIZE + 24 * n),
             v3.end());
    auto less = [&](size_t at) {
        uint32_t x;
        std::memcpy(&x, &v[at], 4);
        x -= (uint32_t)(4 * n);
        std::memcpy(&v[at], &x, 4);
    };
    less(8);
    less(28);
    reseal(v);
    return v;
}

TEST_CASE("Damaged channel list images are refused", "[chlist]")
{
    const std::vector<uint8_t> good = load();
    std::vector<uint8_t> image;

    // Erased flash, or too small
    std::vector<uint8_t> erased(4096, 0xff);
    REQUIRE(chlist_open(erased.data(), erased.size()) == -1);
    REQUIRE(chlist_open(good.data(), 16) == -1);
    REQUIRE(chlist_open(nullptr, 0) == -1);

    // Another version; version 1, without priorities, is still read
    image = good;
    image[4] = CHLIST_VERSION + 1;
    REQUIRE(chlist_open(image.data(), image.size()) == -2);
    image[4] = 0;
    REQUIRE(chlist_open(image.data(), image.size()) == -2);
    for (uint8_t v = 1; v <= 2; v++) {
        image = withoutPower(good);
        image[4] = v;
        REQUIRE(chlist_open(image.data(), image.size()) == 0);
        struct chlistChannel ch;
        REQUIRE(chlist_channel(0, &ch));
        REQUIRE(ch.power == 0);
    }

    // A power the radio does not have
    for (uint8_t p : { 0, 40, 55, 110 }) {
        image = good;
        image[CHLIST_HEADER_SIZE + 20] = p;
        reseal(image);
        REQUIRE(chlist_open(image.data(), image.size()) == -5);
    }
    image = good;
    image[CHLIST_HEADER_SIZE + 20] = 100;
    reseal(image);
    REQUIRE(chlist_open(image.data(), image.size()) == 0);
    struct chlistChannel ch;
    REQUIRE(chlist_channel(0, &ch));
    REQUIRE(ch.power == 10000);
    REQUIRE(chlist_open(good.data(), good.size()) == 0);
    REQUIRE(chlist_channel(0, &ch));
    REQUIRE(ch.power == 5000);

    // Cut short
    REQUIRE(chlist_open(good.data(), good.size() - 1) == -3);

    // A byte changed
    image = good;
    image[CHLIST_HEADER_SIZE] ^= 1;
    REQUIRE(chlist_open(image.data(), image.size()) == -4);

    // A name format that is not one %u, CRC fixed
    image = good;
    static const char pct[] = "%u";
    auto at = std::search(image.begin(), image.end(), pct, pct + 2);
    REQUIRE(at != image.end());
    at[1] = 's';
    reseal(image);
    REQUIRE(chlist_open(image.data(), image.size()) == -5);

    // A name past the strings, CRC fixed
    image = good;
    image[CHLIST_HEADER_SIZE + 8] = 0xff; // first channel's name
    image[CHLIST_HEADER_SIZE + 9] = 0xff;
    reseal(image);
    REQUIRE(chlist_open(image.data(), image.size()) == -5);

    // After a refusal the list is empty
    REQUIRE(!chlist_valid());
    REQUIRE(chlist_filterCount() == 0);
    REQUIRE(chlist_idCount() == 0);
    REQUIRE(chlist_channelCount() == 0);
    REQUIRE(chlist_dmrCount() == 0);
}

/** A DMR contacts extension (core/chlist.h) for an image */
static std::vector<uint8_t> dmrExtension()
{
    static const char names[] = "Radio One\0Radio Two";
    std::vector<uint8_t> rest;
    auto put32 = [](std::vector<uint8_t> &v, uint32_t x) {
        for (int i = 0; i < 4; i++)
            v.push_back((uint8_t)(x >> (8 * i)));
    };
    put32(rest, 1234567);
    put32(rest, 0);
    put32(rest, 7654321);
    put32(rest, 10);
    /* Channel 3 (index 2), key ID 1, key 0012345678 */
    static const uint8_t key[] = { 2, 0, 1, 0x00, 0x12, 0x34, 0x56, 0x78 };
    rest.insert(rest.end(), key, key + sizeof(key));
    rest.insert(rest.end(), names, names + sizeof(names));

    std::vector<uint8_t> ext = { 'D', 'M', 'R', 'C', 2, 0, 2, 0 };
    put32(ext, (uint32_t)(20 + rest.size()));
    put32(ext, chlist_crc32(rest.data(), rest.size()));
    ext.push_back(1); /* One key */
    ext.push_back(0);
    ext.push_back(0);
    ext.push_back(0);
    ext.insert(ext.end(), rest.begin(), rest.end());
    return ext;
}

TEST_CASE("DMR contacts follow the channel list image", "[chlist]")
{
    std::vector<uint8_t> good = load();
    std::vector<uint8_t> image = good;
    image.resize((image.size() + 3) & ~(size_t)3, 0);
    size_t extAt = image.size();
    std::vector<uint8_t> ext = dmrExtension();
    image.insert(image.end(), ext.begin(), ext.end());

    REQUIRE(chlist_open(image.data(), image.size()) == 0);
    REQUIRE(chlist_dmrCount() == 2);
    REQUIRE(std::strcmp(chlist_dmrName(1234567), "Radio One") == 0);
    REQUIRE(std::strcmp(chlist_dmrName(7654321), "Radio Two") == 0);
    REQUIRE(chlist_dmrName(1111111) == nullptr);

    uint32_t cid = 0;
    const char *cname = nullptr;
    REQUIRE(chlist_dmrContact(0, &cid, &cname));
    REQUIRE(cid == 1234567);
    REQUIRE(std::strcmp(cname, "Radio One") == 0);
    REQUIRE(chlist_dmrContact(1, &cid, &cname));
    REQUIRE(cid == 7654321);
    REQUIRE_FALSE(chlist_dmrContact(2, &cid, &cname));

    uint8_t k[5], kid = 0;
    REQUIRE(chlist_dmrKey(2, k, &kid));
    REQUIRE(kid == 1);
    static const uint8_t want[] = { 0x00, 0x12, 0x34, 0x56, 0x78 };
    REQUIRE(std::memcmp(k, want, 5) == 0);
    REQUIRE_FALSE(chlist_dmrKey(0, k, &kid));

    // The image alone: no contacts, the image still read
    REQUIRE(chlist_open(good.data(), good.size()) == 0);
    REQUIRE(chlist_dmrCount() == 0);
    REQUIRE(chlist_dmrName(1234567) == nullptr);

    // A damaged extension is left out, the image used
    image[extAt + 20] ^= 1;
    REQUIRE(chlist_open(image.data(), image.size()) == 0);
    REQUIRE(chlist_valid());
    REQUIRE(chlist_dmrCount() == 0);
    REQUIRE_FALSE(chlist_dmrKey(2, k, &kid));
    image[extAt + 20] ^= 1;

    // Cut short: left out too
    REQUIRE(chlist_open(image.data(), image.size() - 1) == 0);
    REQUIRE(chlist_dmrCount() == 0);

    // Closing forgets them
    REQUIRE(chlist_open(image.data(), image.size()) == 0);
    chlist_close();
    REQUIRE(chlist_dmrCount() == 0);
}

TEST_CASE("DMR contact flags and NXDN names coexist in DMRC", "[chlist]")
{
    std::vector<uint8_t> image = load();
    image.resize((image.size() + 3) & ~(size_t)3, 0);

    auto put32 = [](std::vector<uint8_t> &v, uint32_t x) {
        for (int i = 0; i < 4; i++)
            v.push_back((uint8_t)(x >> (8 * i)));
    };

    static const char names[] = "Alice\0Spam TG\0NXDN Ops";
    std::vector<uint8_t> rest;
    /* Sorted by (ident & 0x01ffffffu): 1001, 2002, (CHLIST_NXDN_NAME | 500) */
    const uint32_t aliceId = 1001u | CHLIST_DMR_PRIVATE
                           | (3u << CHLIST_DMR_PRIO_SHIFT);
    const uint32_t spamId  = 2002u | CHLIST_DMR_BLOCK;
    const uint32_t nxdnId  = 500u  | CHLIST_NXDN_NAME;
    put32(rest, aliceId); put32(rest, 0u);
    put32(rest, spamId);  put32(rest, 6u);
    put32(rest, nxdnId);  put32(rest, 14u);
    rest.insert(rest.end(), names, names + sizeof(names));

    std::vector<uint8_t> ext = { 'D', 'M', 'R', 'C', 2, 0, 3, 0 };
    put32(ext, (uint32_t)(20 + rest.size()));
    put32(ext, chlist_crc32(rest.data(), rest.size()));
    put32(ext, 0u); /* 0 keys */
    ext.insert(ext.end(), rest.begin(), rest.end());
    image.insert(image.end(), ext.begin(), ext.end());

    REQUIRE(chlist_open(image.data(), image.size()) == 0);
    REQUIRE(chlist_dmrCount() == 2); /* Excludes CHLIST_NXDN_NAME entry */

    REQUIRE(std::strcmp(chlist_dmrName(1001u), "Alice") == 0);
    REQUIRE(chlist_dmrFlags(1001u) == (uint8_t)(aliceId >> 24));
    REQUIRE(std::strcmp(chlist_dmrName(2002u), "Spam TG") == 0);
    REQUIRE(chlist_dmrFlags(2002u) == (uint8_t)(CHLIST_DMR_BLOCK >> 24));
    REQUIRE(chlist_dmrFlags(9999u) == 0u);
    REQUIRE(std::strcmp(chlist_nxdnName(500u), "NXDN Ops") == 0);
    REQUIRE(chlist_nxdnName(501u) == nullptr);

    uint32_t cid = 0u;
    const char *cname = nullptr;
    uint8_t cflags = 0u;
    REQUIRE(chlist_dmrContactEx(0, &cid, &cname, &cflags));
    REQUIRE(cid == 1001u);
    REQUIRE(std::strcmp(cname, "Alice") == 0);
    REQUIRE(cflags == (uint8_t)(aliceId >> 24));

    REQUIRE(chlist_dmrContactEx(1, &cid, &cname, &cflags));
    REQUIRE(cid == 2002u);
    REQUIRE(std::strcmp(cname, "Spam TG") == 0);
    REQUIRE(cflags == (uint8_t)(CHLIST_DMR_BLOCK >> 24));
    REQUIRE_FALSE(chlist_dmrContactEx(2, &cid, &cname, &cflags));

    chlist_close();
}

TEST_CASE("P25X multi-system talkgroups and channel extra byte", "[chlist]")
{
    auto put16 = [](std::vector<uint8_t> &v, uint16_t x) {
        v.push_back((uint8_t)(x & 0xffu));
        v.push_back((uint8_t)(x >> 8));
    };
    auto put32 = [](std::vector<uint8_t> &v, uint32_t x) {
        for (int i = 0; i < 4; i++)
            v.push_back((uint8_t)(x >> (8 * i)));
    };

    /* Minimal OCHL with 1 channel carrying byte 18 (reserved) and byte 19 (extra) */
    static const char chNames[] = "NXDN LCN";
    std::vector<uint8_t> body;
    put32(body, 451250000u); /* rxHz */
    put32(body, 456250000u); /* txHz */
    put32(body, 0u);         /* nameOff */
    body.push_back(7u);      /* mode (NXDN) */
    body.push_back(0u);      /* bw */
    body.push_back(0u);      /* flags */
    body.push_back(13u);     /* rxTone: RAN 12 -> 13 */
    body.push_back(0xE8u);   /* txTone: TG 1000 lo */
    body.push_back(0x03u);   /* toneFlags: TG 1000 hi */
    body.push_back(0x34u);   /* reserved: LCN lo */
    body.push_back(0x12u);   /* extra: LCN hi (0x1234) */
    body.insert(body.end(), chNames, chNames + sizeof(chNames));

    std::vector<uint8_t> image = { 'O', 'C', 'H', 'L' };
    put16(image, 2u); /* Version 2: channels have no power */
    put16(image, CHLIST_HEADER_SIZE);
    put32(image, (uint32_t)(CHLIST_HEADER_SIZE + body.size()));
    put32(image, chlist_crc32(body.data(), body.size()));
    put16(image, 1u); /* 1 channel */
    put16(image, 0u); /* filters */
    put16(image, 0u); /* ids */
    put16(image, 0u); /* las */
    put16(image, 0u); /* ranges */
    put16(image, 0u); /* reserved */
    put32(image, (uint32_t)(CHLIST_HEADER_SIZE + 20u)); /* strAt */
    image.insert(image.end(), body.begin(), body.end());
    image.resize((image.size() + 3) & ~(size_t)3, 0);

    /* P25X extension with duplicate TGID 100 across sysId 0, 0x1A2, 0x2B3 */
    static const char p25Names[] = "Global 100\0Metro Fire\0County Waste";
    std::vector<uint8_t> p25Rest;
    auto putTg = [&](uint16_t tgid, uint8_t fl, uint8_t prio, uint32_t off,
                     uint16_t nac, uint16_t sysId) {
        put16(p25Rest, tgid);
        p25Rest.push_back(fl);
        p25Rest.push_back(prio);
        put32(p25Rest, off);
        put16(p25Rest, nac);
        put16(p25Rest, sysId);
    };
    putTg(100u, CHLIST_P25_ALLOW, 2u, 0u,  0u, 0u);
    putTg(100u, CHLIST_P25_ALLOW, 5u, 11u, 0u, 0x1A2u);
    putTg(100u, CHLIST_P25_BLOCK, 0u, 22u, 0u, 0x2B3u);
    p25Rest.insert(p25Rest.end(), p25Names, p25Names + sizeof(p25Names));

    std::vector<uint8_t> p25Ext = { 'P', '2', '5', 'X' };
    put16(p25Ext, 1u); /* version */
    put16(p25Ext, 3u); /* nTgs */
    put32(p25Ext, (uint32_t)(20 + p25Rest.size()));
    put32(p25Ext, chlist_crc32(p25Rest.data(), p25Rest.size()));
    put16(p25Ext, 0u); /* nRids */
    put16(p25Ext, 0u); /* nSites */
    p25Ext.insert(p25Ext.end(), p25Rest.begin(), p25Rest.end());
    image.insert(image.end(), p25Ext.begin(), p25Ext.end());

    REQUIRE(chlist_open(image.data(), image.size()) == 0);

    struct chlistChannel ch;
    REQUIRE(chlist_channel(0, &ch));
    REQUIRE(ch.reserved == 0x34u);
    REQUIRE(ch.extra == 0x12u);
    REQUIRE(ch.power == 0u);

    uint8_t fl = 0u;
    uint8_t prio = 0u;
    REQUIRE(chlist_p25TgHasAllow());
    REQUIRE(std::strcmp(chlist_p25TgNameSys(100u, 0x1A2u, &fl), "Metro Fire") == 0);
    REQUIRE(fl == CHLIST_P25_ALLOW);
    REQUIRE(std::strcmp(chlist_p25TgNameSys(100u, 0x2B3u, &fl), "County Waste") == 0);
    REQUIRE(fl == CHLIST_P25_BLOCK);
    /* Unlisted sysId falls back to sysId == 0 entry */
    REQUIRE(std::strcmp(chlist_p25TgNameSys(100u, 0x999u, &fl), "Global 100") == 0);
    REQUIRE(fl == CHLIST_P25_ALLOW);

    REQUIRE(chlist_p25TgBlockedSys(100u, 0x2B3u));
    REQUIRE_FALSE(chlist_p25TgBlockedSys(100u, 0x1A2u));
    REQUIRE(chlist_p25TgAllowedSys(100u, 0x1A2u, &prio));
    REQUIRE(prio == 5u);
    REQUIRE_FALSE(chlist_p25TgAllowedSys(100u, 0x2B3u, &prio));

    chlist_close();
}

TEST_CASE("A list channel of an unknown mode keeps its place", "[chlist][cps]")
{
    static const char names[] = "FM 1\0UNKN\0FM 2";
    static const uint8_t modes[] = { OPMODE_FM, OPMODE_PAGER, OPMODE_FM };
    static const uint8_t bad[] = { OPMODE_NONE, OPMODE_PAGER, 11, 0xff };
    std::vector<uint8_t> image(CHLIST_HEADER_SIZE + 3 * 20);
    auto put32 = [&image](size_t at, uint32_t x) {
        for (int i = 0; i < 4; i++)
            image[at + i] = (uint8_t)(x >> (8 * i));
    };
    std::memcpy(image.data(), "OCHL", 4);
    image[4] = 2; /* 20 byte channels */
    image[6] = CHLIST_HEADER_SIZE;
    image[16] = 3;
    put32(28, (uint32_t)image.size());
    for (size_t i = 0; i < 3; i++) {
        size_t at = CHLIST_HEADER_SIZE + 20 * i;
        put32(at, 145000000 + (uint32_t)i);
        put32(at + 4, 145000000 + (uint32_t)i);
        put32(at + 8, (uint32_t)(5 * i));
        image[at + 12] = modes[i];
    }
    image.insert(image.end(), names, names + sizeof(names));
    put32(8, (uint32_t)image.size());

    for (uint8_t mode : bad) {
        image[CHLIST_HEADER_SIZE + 20 + 12] = mode;
        reseal(image);
        REQUIRE(chlist_open(image.data(), image.size()) == 0);

        // Read, for the channels after it, but not one that can be selected
        channel_t ch;
        REQUIRE(cps_readChannel(&ch, 1) == 0);
        REQUIRE(ch.mode == OPMODE_NONE);
        REQUIRE(ch.rx_frequency == 0);
        REQUIRE(ch.tx_frequency == 0);
        REQUIRE(std::strcmp(ch.name, "UNKN") == 0);

        REQUIRE(cps_readChannel(&ch, 2) == 0);
        REQUIRE(ch.mode == OPMODE_FM);
        REQUIRE(ch.rx_frequency == 145000002);
        REQUIRE(cps_readChannel(&ch, 3) == -1);
    }
    chlist_close();
}

TEST_CASE("Super62 channel lists are rejected", "[chlist][cps]")
{
    // 1. Any channel using mode 6 (Super62 P25, OPMODE_APRS in Ultra 62)
    static const char names[] = "FM 1\0S62P\0FM 2";
    static const uint8_t modes[] = { OPMODE_FM, 6u, OPMODE_FM };
    std::vector<uint8_t> image(CHLIST_HEADER_SIZE + 3 * 20);
    auto put32 = [&image](size_t at, uint32_t x) {
        for (int i = 0; i < 4; i++)
            image[at + i] = (uint8_t)(x >> (8 * i));
    };
    std::memcpy(image.data(), "OCHL", 4);
    image[4] = 2; /* 20 byte channels */
    image[6] = CHLIST_HEADER_SIZE;
    image[16] = 3;
    put32(28, (uint32_t)image.size());
    for (size_t i = 0; i < 3; i++) {
        size_t at = CHLIST_HEADER_SIZE + 20 * i;
        put32(at, 439000000 + (uint32_t)i);
        put32(at + 4, 439000000 + (uint32_t)i);
        put32(at + 8, (uint32_t)(5 * i));
        image[at + 12] = modes[i];
    }
    image.insert(image.end(), names, names + sizeof(names));
    put32(8, (uint32_t)image.size());
    reseal(image);

    REQUIRE(chlist_open(image.data(), image.size()) == CHLIST_ERR_SUPER62);
    REQUIRE_FALSE(chlist_valid());
    REQUIRE(chlist_channelCount() == 0);
    channel_t ch;
    REQUIRE(cps_readChannel(&ch, 0) == -1);

    // 2. Super62 TGFM extension after DMRC
    std::vector<uint8_t> withDmr = load();
    withDmr.resize((withDmr.size() + 3) & ~(size_t)3, 0);
    std::vector<uint8_t> ext = dmrExtension();
    withDmr.insert(withDmr.end(), ext.begin(), ext.end());
    withDmr.resize((withDmr.size() + 3) & ~(size_t)3, 0);
    const uint8_t tgfm[] = { 'T', 'G', 'F', 'M', 1, 0, 0, 0 };
    withDmr.insert(withDmr.end(), tgfm, tgfm + sizeof(tgfm));

    REQUIRE(chlist_open(withDmr.data(), withDmr.size()) == CHLIST_ERR_SUPER62);
    REQUIRE_FALSE(chlist_valid());
    REQUIRE(chlist_channelCount() == 0);
    REQUIRE(chlist_dmrCount() == 0);

    // 3. Super62 TGFM extension directly after OCHL (no DMRC)
    std::vector<uint8_t> noDmr = load();
    noDmr.resize((noDmr.size() + 3) & ~(size_t)3, 0);
    noDmr.insert(noDmr.end(), tgfm, tgfm + sizeof(tgfm));

    REQUIRE(chlist_open(noDmr.data(), noDmr.size()) == CHLIST_ERR_SUPER62);
    REQUIRE_FALSE(chlist_valid());
    REQUIRE(chlist_channelCount() == 0);
}
