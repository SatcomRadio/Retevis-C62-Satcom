/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Memory channel zones (core/memch.h), stored as zones_design.md lays out:
 * for each zone two 4 KiB banks, then two banks of zone names. The radio
 * writes the other bank, its header last with the sequence number one up:
 * at power on the valid bank with the highest number is used, so a write
 * cut short leaves the one before. The whole table is kept in RAM.
 */

#ifdef CONFIG_MEMCH

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include "hwconfig.h"
#include "core/chlist.h"
#include "core/memch.h"

#define SECTOR 0x1000u
#define ZONE_STRIDE 0x2000u
#define NAMES_OFF 0x28000u

#define ZONE_MAGIC 0x48435a4fu  /* "OZCH" */
#define NAMES_MAGIC 0x4d4e5a4fu /* "OZNM" */
#define STORE_VERSION 1

/* The old M1-M200 store: two banks of 8 KiB */
#define OLD_MAGIC 0x48434d4fu /* "OMCH" */
#define OLD_BANK 0x2000u
#define OLD_SLOTS 200
#define OLD_ZONES (OLD_SLOTS / MEMCH_ZONE_SLOTS)

/* One slot, 32 bytes */
struct memchRecord {
    char name[MEMCH_NAME_LEN + 1];
    uint32_t rx;
    uint32_t tx;
    uint8_t flags; /* MEMCH_F_... */
    uint8_t rxTone;
    uint8_t txTone;
    uint8_t power; /* Hundreds of mW */
    /*
     * Multi-mode extension (all zero on legacy FM slots):
     *   reserved[0]: bits 6..0 = enum opmode (0 -> legacy OPMODE_FM),
     *                bit 7     = MEMCH_M_RX_ONLY
     *   reserved[1..3]: mode-specific parameters:
     *     DMR:  [1] = rxColorCode | (txColorCode << 4), [2] = dmr_timeslot,
     *           rxTone/txTone/[3] = txTg (24-bit LE), flags
     *           MEMCH_F_RX_TONE/TX_TONE/RX_DCS = DMR_CH_CC_SET/PRIVATE/TS_SET;
     *           [2] is 0 without TS_SET, so that a record of before the
     *           flags (flags 0, [2] set: CC and TS) is told apart
     *     NXDN: [1] = ran, [2..3] = txTg (16-bit LE),
     *           rxTone/txTone = lcn (16-bit LE)
     *     P25:  [1] = rxNac & 0xFF, [2] = (rxNac >> 8) & 0xFF,
     *           [3] = p25.flags, rxTone/txTone = txTg (16-bit LE)
     *     YSF:  [1] = rxDgId, [2] = txDgId
     *     M17:  [1] = rxCan | (txCan << 4)
     */
    uint8_t reserved[4];
} __attribute__((packed));

#define MEMCH_F_USED 0x01
#define MEMCH_F_WIDE 0x02
#define MEMCH_F_RX_TONE 0x04
#define MEMCH_F_TX_TONE 0x08
#define MEMCH_F_RX_DCS 0x10
#define MEMCH_F_TX_DCS 0x20
#define MEMCH_F_RX_INV 0x40
#define MEMCH_F_TX_INV 0x80

#define MEMCH_M_MODE_MASK 0x7Fu
#define MEMCH_M_RX_ONLY 0x80u

/* Zone and names sectors: this header, then the body */
struct storeHeader {
    uint32_t magic;
    uint8_t version;
    uint8_t id;     /* Zone number, or the number of zones */
    uint16_t count; /* Slots, or 0 */
    uint32_t seq;
    uint32_t crc;   /* Of the body */
} __attribute__((packed));

struct namesBody {
    uint8_t current;
    uint8_t zero[15];
    char names[MEMCH_ZONES][MEMCH_NAME_LEN + 1];
} __attribute__((packed));

struct oldHeader {
    uint32_t magic;
    uint16_t version;
    uint16_t slots;
    uint32_t seq;
    uint32_t crc;
} __attribute__((packed));

#define ZONE_BYTES (MEMCH_ZONE_SLOTS * sizeof(struct memchRecord))

_Static_assert(sizeof(struct memchRecord) == 32, "record is 32 bytes");
_Static_assert(sizeof(struct storeHeader) + ZONE_BYTES <= SECTOR,
               "zone larger than a sector");
_Static_assert(sizeof(struct namesBody) == 336, "names body is 336 bytes");

#ifdef CONFIG_MEMCH_SECTION
#define MEMCH_MEMORY __attribute__((section(CONFIG_MEMCH_SECTION)))
#else
#define MEMCH_MEMORY
#endif

static struct memchRecord table[MEMCH_SLOTS] MEMCH_MEMORY;
static uint32_t zoneSeq[MEMCH_ZONES];
static uint8_t zoneBank[MEMCH_ZONES]; /* Bank holding the zone */
static struct namesBody names;
static uint32_t namesSeq;
static uint8_t namesBank;
static bool ready;
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;

/**
 * Pick the valid bank with the highest sequence number of a zone or of the
 * names, and read its body.
 *
 * @return the bank, -1 if none is valid (body left zero).
 */
static int loadBanks(uint32_t base, uint32_t magic, uint8_t id, uint16_t count,
                     void *body, size_t len, uint32_t *seq)
{
    int best = -1;
    struct storeHeader h;

    for (int b = 0; b < 2; b++) {
        uint32_t off = base + (uint32_t)b * SECTOR;
        if (memch_flashRead(off, &h, sizeof(h)) < 0)
            continue;
        if (h.magic != magic || h.version != STORE_VERSION || h.id != id
            || h.count != count)
            continue;
        if (best >= 0 && (int32_t)(h.seq - *seq) <= 0)
            continue;
        if (memch_flashRead(off + sizeof(h), body, len) < 0)
            continue;
        if (chlist_crc32(body, len) != h.crc)
            continue;
        best = b;
        *seq = h.seq;
    }

    /* The loop may have left the other bank's body */
    if (best == 0 && memch_flashRead(base + sizeof(h), body, len) < 0)
        best = -1;
    if (best < 0) {
        memset(body, 0, len);
        *seq = 0;
    }
    return best;
}

/** Write a body to the other bank, then make it the current one */
static int storeBanks(uint32_t base, uint32_t magic, uint8_t id, uint16_t count,
                      const void *body, size_t len, uint32_t *seq,
                      uint8_t *bank)
{
    uint8_t b = *bank ^ 1;
    uint32_t off = base + (uint32_t)b * SECTOR;
    struct storeHeader h = {
        .magic = magic,
        .version = STORE_VERSION,
        .id = id,
        .count = count,
        .seq = *seq + 1,
        .crc = chlist_crc32(body, len),
    };

    if (memch_flashErase(off) < 0)
        return -1;
    if (memch_flashWrite(off + sizeof(h), body, len) < 0)
        return -1;
    if (memch_flashWrite(off, &h, sizeof(h)) < 0)
        return -1;

    *seq = h.seq;
    *bank = b;
    return 0;
}

/** @return the bank read, -1 if none is valid (zone empty) */
static int loadZone(uint8_t z)
{
    int b = loadBanks((uint32_t)z * ZONE_STRIDE, ZONE_MAGIC, z,
                      MEMCH_ZONE_SLOTS, &table[z * MEMCH_ZONE_SLOTS],
                      ZONE_BYTES, &zoneSeq[z]);
    /* None: the first write goes to bank 0 */
    zoneBank[z] = (b < 0) ? 1 : (uint8_t)b;
    return b;
}

static int storeZone(uint8_t z)
{
    return storeBanks((uint32_t)z * ZONE_STRIDE, ZONE_MAGIC, z,
                      MEMCH_ZONE_SLOTS, &table[z * MEMCH_ZONE_SLOTS],
                      ZONE_BYTES, &zoneSeq[z], &zoneBank[z]);
}

static int storeNamesBody(const struct namesBody *body)
{
    return storeBanks(NAMES_OFF, NAMES_MAGIC, MEMCH_ZONES, 0, body,
                      sizeof(*body), &namesSeq, &namesBank);
}

static int storeNames(void)
{
    return storeNamesBody(&names);
}

static bool usedLocked(uint16_t slot);
static uint16_t zoneCountLocked(uint8_t zone);

/**
 * M1-M200 into zones 1 and 2, then the names sector: until that is written
 * memch_init() runs this again, so a power cut half way loses nothing.
 */
static void migrate(void)
{
    struct oldHeader h;
    uint32_t seq = 0;
    int best = -1;

    for (int b = 0; b < 2; b++) {
        uint32_t off = (uint32_t)b * OLD_BANK;
        if (memch_legacyRead(off, &h, sizeof(h)) < 0)
            continue;
        if (h.magic != OLD_MAGIC || h.version != 1 || h.slots != OLD_SLOTS)
            continue;
        if (best >= 0 && (int32_t)(h.seq - seq) <= 0)
            continue;
        /* Old slot s is slot s here: zone s / 100, slot s % 100 */
        if (memch_legacyRead(off + sizeof(h), table,
                             OLD_SLOTS * sizeof(struct memchRecord))
            < 0)
            continue;
        if (chlist_crc32(table, OLD_SLOTS * sizeof(struct memchRecord))
            != h.crc)
            continue;
        best = b;
        seq = h.seq;
    }

    if (best == 0
        && memch_legacyRead(sizeof(h), table,
                            OLD_SLOTS * sizeof(struct memchRecord))
               < 0)
        best = -1;

    for (uint8_t z = 0; z < OLD_ZONES; z++) {
        if (best < 0 || zoneCountLocked(z) == 0)
            loadZone(z); /* Nothing to move: the zone as in flash */
        else if (zoneSeq[z] == 1)
            continue;    /* Already written on an interrupted first pass */
        else if (storeZone(z) < 0)
            return;      /* Again at the next power on */
    }
    if (best >= 0)
        storeNames();
}

void memch_init(void)
{
    /*
     * The migration is due while flash holds nothing but a migration cut
     * short: zones 1 and 2 written once at most, no names.
     */
    bool fresh = true;

    pthread_mutex_lock(&mutex);
    for (uint8_t z = 0; z < MEMCH_ZONES; z++) {
        if (loadZone(z) >= 0 && (z >= OLD_ZONES || zoneSeq[z] != 1))
            fresh = false;
    }

    int b = loadBanks(NAMES_OFF, NAMES_MAGIC, MEMCH_ZONES, 0, &names,
                      sizeof(names), &namesSeq);
    namesBank = (b < 0) ? 1 : (uint8_t)b;
    fresh &= (b < 0);
    if (names.current >= MEMCH_ZONES)
        names.current = 0;
    for (uint8_t z = 0; z < MEMCH_ZONES; z++)
        names.names[z][MEMCH_NAME_LEN] = '\0';

    ready = true;
    if (fresh)
        migrate();
    pthread_mutex_unlock(&mutex);
}

bool memch_ready(void)
{
    pthread_mutex_lock(&mutex);
    bool r = ready;
    pthread_mutex_unlock(&mutex);
    return r;
}

static bool usedLocked(uint16_t slot)
{
    return ready && slot < MEMCH_SLOTS && (table[slot].flags & MEMCH_F_USED);
}

bool memch_used(uint16_t slot)
{
    pthread_mutex_lock(&mutex);
    bool used = usedLocked(slot);
    pthread_mutex_unlock(&mutex);
    return used;
}

static bool validMode(uint8_t mode)
{
    switch (mode) {
        case OPMODE_FM:
        case OPMODE_DMR:
        case OPMODE_M17:
        case OPMODE_TETRA:
        case OPMODE_NXDN:
        case OPMODE_P25:
        case OPMODE_YSF:
        case OPMODE_DSTAR:
            return true;
        default:
            return false;
    }
}

bool memch_read(uint16_t slot, channel_t *ch)
{
    if (ch == NULL)
        return false;

    pthread_mutex_lock(&mutex);
    if (!usedLocked(slot)) {
        pthread_mutex_unlock(&mutex);
        return false;
    }

    const struct memchRecord *r = &table[slot];
    memset(ch, 0, sizeof(*ch));

    uint8_t mode = r->reserved[0] & MEMCH_M_MODE_MASK;
    if (mode == 0 || !validMode(mode))
        mode = OPMODE_FM;

    ch->mode = mode;
    ch->bandwidth = (r->flags & MEMCH_F_WIDE) ? BW_25 : BW_12_5;
    ch->rx_only = (r->reserved[0] & MEMCH_M_RX_ONLY) ? 1 : 0;
    ch->rx_frequency = r->rx;
    ch->tx_frequency = r->tx;
    /* 10 W at most; the C62's 1 and 2.5 W of old records are now 5 W */
    ch->power = (r->power > 100u) ? CPS_DEFAULT_POWER
                                  : cps_radioPower(r->power * 100u);

    switch (mode) {
        case OPMODE_FM:
            ch->fm.rxToneEn = (r->flags & MEMCH_F_RX_TONE) ? 1 : 0;
            ch->fm.txToneEn = (r->flags & MEMCH_F_TX_TONE) ? 1 : 0;
            ch->fm.rxTone = r->rxTone & 0x7f;
            ch->fm.txTone = r->txTone & 0x7f;
            ch->rxDcs = (r->flags & MEMCH_F_RX_DCS) ? 1 : 0;
            ch->txDcs = (r->flags & MEMCH_F_TX_DCS) ? 1 : 0;
            ch->rxDcsInv = (r->flags & MEMCH_F_RX_INV) ? 1 : 0;
            ch->txDcsInv = (r->flags & MEMCH_F_TX_INV) ? 1 : 0;
            break;
        case OPMODE_DMR:
            ch->dmr.rxColorCode = r->reserved[1] & 0x0f;
            ch->dmr.txColorCode = (r->reserved[1] >> 4) & 0x0f;
            ch->dmr.dmr_timeslot = (r->reserved[2] <= 2u) ? r->reserved[2] : 0u;
            ch->dmr.txTg = (uint32_t)r->rxTone | ((uint32_t)r->txTone << 8)
                         | ((uint32_t)r->reserved[3] << 16);
            if (r->flags & MEMCH_F_RX_TONE)
                ch->dmr.txFlags |= DMR_CH_CC_SET;
            if (r->flags & MEMCH_F_TX_TONE)
                ch->dmr.txFlags |= DMR_CH_PRIVATE;
            if ((r->flags & MEMCH_F_RX_DCS) && ch->dmr.dmr_timeslot != 0u)
                ch->dmr.txFlags |= DMR_CH_TS_SET;
            if (ch->dmr.txFlags == 0u && ch->dmr.dmr_timeslot != 0u)
                ch->dmr.txFlags = DMR_CH_CC_SET | DMR_CH_TS_SET;
            break;
        case OPMODE_NXDN:
            ch->nxdn.ran = (r->reserved[1] <= 64u) ? r->reserved[1] : 0u;
            ch->nxdn.txTg = (uint16_t)r->reserved[2]
                          | ((uint16_t)r->reserved[3] << 8);
            ch->nxdn.lcn = (uint16_t)r->rxTone | ((uint16_t)r->txTone << 8);
            break;
        case OPMODE_M17:
            ch->m17.rxCan = r->reserved[1] & 0x0f;
            ch->m17.txCan = (r->reserved[1] >> 4) & 0x0f;
            break;
        case OPMODE_P25: {
            uint16_t nac = (uint16_t)r->reserved[1]
                         | ((uint16_t)r->reserved[2] << 8);
            ch->p25.rxNac = (nac <= 4096u) ? nac : 0u;
            ch->p25.flags = r->reserved[3];
            ch->p25.siteIdx = 0xFF;
            ch->p25.txTg = (uint16_t)r->rxTone | ((uint16_t)r->txTone << 8);
            break;
        }
        case OPMODE_YSF:
            ch->ysf.rxDgId = (r->reserved[1] <= 99u) ? r->reserved[1] : 0u;
            ch->ysf.txDgId = (r->reserved[2] <= 100u) ? r->reserved[2] : 0u;
            break;
        default:
            break;
    }

    /* Not past the record: a name from the PC may fill all 16 bytes */
    strncpy(ch->name, r->name, MEMCH_NAME_LEN + 1);
    pthread_mutex_unlock(&mutex);
    return true;
}

/** Change a slot and write its zone; put back as it was if that fails */
static int replaceLocked(uint16_t slot, const struct memchRecord *r)
{
    struct memchRecord old = table[slot];
    table[slot] = *r;
    if (storeZone((uint8_t)(slot / MEMCH_ZONE_SLOTS)) < 0) {
        table[slot] = old;
        return -1;
    }
    return 0;
}

int memch_save(uint16_t slot, const channel_t *ch)
{
    if (ch == NULL || slot >= MEMCH_SLOTS || !validMode(ch->mode))
        return -1;

    struct memchRecord r;
    memset(&r, 0, sizeof(r));
    r.rx = ch->rx_frequency;
    r.tx = ch->tx_frequency;
    r.flags = MEMCH_F_USED | ((ch->bandwidth == BW_25) ? MEMCH_F_WIDE : 0);
    r.reserved[0] = (uint8_t)((ch->mode & MEMCH_M_MODE_MASK)
                              | (ch->rx_only ? MEMCH_M_RX_ONLY : 0u));

    switch (ch->mode) {
        case OPMODE_FM:
            r.flags |= (ch->fm.rxToneEn ? MEMCH_F_RX_TONE : 0)
                     | (ch->fm.txToneEn ? MEMCH_F_TX_TONE : 0)
                     | (ch->rxDcs ? MEMCH_F_RX_DCS : 0)
                     | (ch->txDcs ? MEMCH_F_TX_DCS : 0)
                     | (ch->rxDcsInv ? MEMCH_F_RX_INV : 0)
                     | (ch->txDcsInv ? MEMCH_F_TX_INV : 0);
            r.rxTone = ch->fm.rxTone;
            r.txTone = ch->fm.txTone;
            break;
        case OPMODE_DMR:
            r.reserved[1] = (uint8_t)((ch->dmr.rxColorCode & 0x0f)
                                      | ((ch->dmr.txColorCode & 0x0f) << 4));
            /* Else, with no flags, memch_read() takes it as CC and TS set */
            if (ch->dmr.txFlags & DMR_CH_TS_SET)
                r.reserved[2] = ch->dmr.dmr_timeslot;
            r.rxTone = (uint8_t)(ch->dmr.txTg & 0xffu);
            r.txTone = (uint8_t)((ch->dmr.txTg >> 8) & 0xffu);
            r.reserved[3] = (uint8_t)((ch->dmr.txTg >> 16) & 0xffu);
            if (ch->dmr.txFlags & DMR_CH_CC_SET)
                r.flags |= MEMCH_F_RX_TONE;
            if (ch->dmr.txFlags & DMR_CH_PRIVATE)
                r.flags |= MEMCH_F_TX_TONE;
            if (ch->dmr.txFlags & DMR_CH_TS_SET)
                r.flags |= MEMCH_F_RX_DCS;
            break;
        case OPMODE_NXDN:
            r.reserved[1] = ch->nxdn.ran;
            r.reserved[2] = (uint8_t)(ch->nxdn.txTg & 0xffu);
            r.reserved[3] = (uint8_t)((ch->nxdn.txTg >> 8) & 0xffu);
            r.rxTone = (uint8_t)(ch->nxdn.lcn & 0xffu);
            r.txTone = (uint8_t)((ch->nxdn.lcn >> 8) & 0xffu);
            break;
        case OPMODE_M17:
            r.reserved[1] = (uint8_t)((ch->m17.rxCan & 0x0f)
                                      | ((ch->m17.txCan & 0x0f) << 4));
            break;
        case OPMODE_P25:
            r.reserved[1] = (uint8_t)(ch->p25.rxNac & 0xff);
            r.reserved[2] = (uint8_t)((ch->p25.rxNac >> 8) & 0xff);
            r.reserved[3] = ch->p25.flags;
            r.rxTone = (uint8_t)(ch->p25.txTg & 0xffu);
            r.txTone = (uint8_t)((ch->p25.txTg >> 8) & 0xffu);
            break;
        case OPMODE_YSF:
            r.reserved[1] = ch->ysf.rxDgId;
            r.reserved[2] = ch->ysf.txDgId;
            break;
        default:
            break;
    }

    uint32_t p = (cps_radioPower(ch->power) + 50) / 100;
    r.power = (uint8_t)((p > 255) ? 255 : p);
    if (ch->name[0] != '\0')
        strncpy(r.name, ch->name, MEMCH_NAME_LEN);
    else
        snprintf(r.name, sizeof(r.name), "%lu.%05lu",
                 (unsigned long)(ch->rx_frequency / 1000000),
                 (unsigned long)(ch->rx_frequency % 1000000 / 10));

    pthread_mutex_lock(&mutex);
    int ret = ready ? replaceLocked(slot, &r) : -1;
    pthread_mutex_unlock(&mutex);
    return ret;
}

int memch_rename(uint16_t slot, const char *name)
{
    if (name == NULL)
        return -1;

    pthread_mutex_lock(&mutex);
    int ret = -1;
    if (usedLocked(slot)) {
        struct memchRecord r = table[slot];
        memset(r.name, 0, sizeof(r.name));
        strncpy(r.name, name, MEMCH_NAME_LEN);
        ret = replaceLocked(slot, &r);
    }
    pthread_mutex_unlock(&mutex);
    return ret;
}

int memch_delete(uint16_t slot)
{
    pthread_mutex_lock(&mutex);
    int ret = ready ? 0 : -1;
    if (usedLocked(slot)) {
        struct memchRecord r;
        memset(&r, 0, sizeof(r));
        ret = replaceLocked(slot, &r);
    }
    pthread_mutex_unlock(&mutex);
    return ret;
}

static uint16_t zoneCountLocked(uint8_t zone)
{
    uint16_t first = (uint16_t)(zone * MEMCH_ZONE_SLOTS);
    uint16_t n = 0;
    for (uint16_t i = first; i < first + MEMCH_ZONE_SLOTS; i++)
        n += usedLocked(i) ? 1 : 0;
    return n;
}

uint16_t memch_zoneCount(uint8_t zone)
{
    if (zone >= MEMCH_ZONES)
        return 0;
    pthread_mutex_lock(&mutex);
    uint16_t n = zoneCountLocked(zone);
    pthread_mutex_unlock(&mutex);
    return n;
}

uint16_t memch_count(void)
{
    pthread_mutex_lock(&mutex);
    uint16_t n = zoneCountLocked(names.current);
    pthread_mutex_unlock(&mutex);
    return n;
}

int memch_nth(uint16_t n)
{
    int ret = -1;
    pthread_mutex_lock(&mutex);
    uint16_t first = (uint16_t)(names.current * MEMCH_ZONE_SLOTS);
    for (uint16_t i = first; i < first + MEMCH_ZONE_SLOTS; i++) {
        if (usedLocked(i) && n-- == 0) {
            ret = i;
            break;
        }
    }
    pthread_mutex_unlock(&mutex);
    return ret;
}

int memch_indexOf(uint16_t slot)
{
    int ret = -1;
    pthread_mutex_lock(&mutex);
    uint16_t first = (uint16_t)(names.current * MEMCH_ZONE_SLOTS);
    if (slot >= first && slot < first + MEMCH_ZONE_SLOTS && usedLocked(slot)) {
        ret = 0;
        for (uint16_t i = first; i < slot; i++)
            ret += usedLocked(i) ? 1 : 0;
    }
    pthread_mutex_unlock(&mutex);
    return ret;
}

uint8_t memch_zone(void)
{
    pthread_mutex_lock(&mutex);
    uint8_t z = names.current;
    pthread_mutex_unlock(&mutex);
    return z;
}

int memch_setZone(uint8_t zone)
{
    if (zone >= MEMCH_ZONES)
        return -1;
    pthread_mutex_lock(&mutex);
    if (!ready) {
        pthread_mutex_unlock(&mutex);
        return -1;
    }
    int ret = 0;
    if (zone != names.current) {
        struct namesBody next = names;
        next.current = zone;
        ret = storeNamesBody(&next);
        if (ret == 0)
            names.current = zone;
    }
    pthread_mutex_unlock(&mutex);
    return ret;
}

void memch_zoneName(uint8_t zone, char *buf, size_t len)
{
    if (buf == NULL || len == 0)
        return;
    if (zone >= MEMCH_ZONES) {
        snprintf(buf, len, "?");
        return;
    }
    pthread_mutex_lock(&mutex);
    if (names.names[zone][0] != '\0')
        snprintf(buf, len, "%s", names.names[zone]);
    else
        snprintf(buf, len, "Zone %u", (unsigned)(zone + 1));
    pthread_mutex_unlock(&mutex);
}

int memch_renameZone(uint8_t zone, const char *name)
{
    if (name == NULL || zone >= MEMCH_ZONES)
        return -1;

    char clean[MEMCH_NAME_LEN + 1];
    memset(clean, 0, sizeof(clean));
    for (size_t i = 0, n = 0; name[i] != '\0' && n < MEMCH_NAME_LEN; i++) {
        if (name[i] >= 0x20 && name[i] <= 0x7e)
            clean[n++] = name[i];
    }

    pthread_mutex_lock(&mutex);
    if (!ready) {
        pthread_mutex_unlock(&mutex);
        return -1;
    }
    struct namesBody next = names;
    memcpy(next.names[zone], clean, sizeof(clean));
    int ret = storeNamesBody(&next);
    if (ret == 0)
        memcpy(names.names[zone], clean, sizeof(clean));
    pthread_mutex_unlock(&mutex);
    return ret;
}

#endif /* CONFIG_MEMCH */
