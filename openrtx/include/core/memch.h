/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MEMCH_H
#define MEMCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "core/cps.h"
#include "rtx/rtx.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Memory channels saved on the radio (CONFIG_MEMCH), in 20 named zones of
 * 100 slots: the radio fills, renames and clears them itself, and the PC
 * Programmer and the website read and write them too. Memory mode shows
 * the channels of the flashed channel list, read only, then the used slots
 * of the current zone. Supports FM, DMR, M17, TETRA, NXDN, P25, YSF and
 * D-STAR channels.
 *
 * Slots are numbered 0..1999 here (zone * 100 + slot in the zone), zones
 * 0..19; both from 1 on the screen.
 *
 * The store (openrtx/src/core/memch.c) keeps the flash layout of
 * zones_design.md, in a 192 KiB area the platform reaches through the
 * memch_flash...() functions below.
 */

/** Zones */
#define MEMCH_ZONES 20

/** Slots of a zone */
#define MEMCH_ZONE_SLOTS 100

/** Saved channel slots, all zones */
#define MEMCH_SLOTS (MEMCH_ZONES * MEMCH_ZONE_SLOTS)

/**
 * Bit 15 in settings.memChannel encodes a stable zone slot (0..MEMCH_SLOTS-1)
 * instead of a flat chlist+zone index, so external chlist or zone edits never
 * shift a persisted zone channel onto the wrong channel or protocol on boot.
 */
#define MEMCH_PERSIST_FLAG 0x8000u
#define MEMCH_PERSIST_MASK 0x7FFFu

/** Characters of a saved channel's name, and of a zone's */
#define MEMCH_NAME_LEN 15

/** @return true for the mode of a stored channel, of a zone or the list. */
static inline bool memch_validMode(uint8_t mode)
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

/** Read the store from flash: at power on, before anything else here. */
void memch_init(void);

/** @return true if the store could be read (or started empty). */
bool memch_ready(void);

/** @return true if the slot holds a channel. */
bool memch_used(uint16_t slot);

/**
 * Read a saved channel.
 *
 * @param slot: slot number.
 * @param ch: output channel data.
 * @return false if the slot is empty.
 */
bool memch_read(uint16_t slot, channel_t *ch);

/**
 * Save a channel to a slot, replacing what was there. A channel without
 * a name is named after its frequency. Writes the flash: takes a fraction
 * of a second.
 *
 * @param slot: slot number.
 * @param ch: the channel.
 * @return 0 on success, a negative value if the mode is unsupported or the
 * write failed.
 */
int memch_save(uint16_t slot, const channel_t *ch);

/**
 * Rename a saved channel.
 *
 * @return 0 on success, a negative value if the slot is empty or the write
 * failed.
 */
int memch_rename(uint16_t slot, const char *name);

/**
 * Clear a slot.
 *
 * @return 0 on success, a negative value if the write failed.
 */
int memch_delete(uint16_t slot);

/** @return the number of slots in use in the current zone. */
uint16_t memch_count(void);

/**
 * @param n: 0 for the first used slot of the current zone, 1 for the next...
 * @return the slot of the n-th channel saved there, in slot order, or -1.
 */
int memch_nth(uint16_t n);

/**
 * @return the position of a slot among the used slots of the current zone
 * (memch_nth() the other way), or -1 if it is empty or in another zone.
 */
int memch_indexOf(uint16_t slot);

/** Alias of memch_indexOf(): active-zone ordinal 0..memch_count()-1 or -1. */
static inline int memch_slotToIndex(uint16_t slot)
{
    return memch_indexOf(slot);
}

/** Alias of memch_nth(): active-zone ordinal -> global slot 0..1999 or -1. */
static inline int memch_indexToSlot(uint16_t idx)
{
    return memch_nth(idx);
}

/** @return the current zone, 0..19. */
uint8_t memch_zone(void);

/**
 * Make a zone the current one, kept in flash.
 *
 * @return 0 on success, a negative value if the write failed.
 */
int memch_setZone(uint8_t zone);

/** @return the number of slots in use in a zone. */
uint16_t memch_zoneCount(uint8_t zone);

/**
 * A zone's name, "Zone N" if it has none.
 *
 * @param buf: output, MEMCH_NAME_LEN + 1 bytes are enough.
 */
void memch_zoneName(uint8_t zone, char *buf, size_t len);

/**
 * Rename a zone: printable ASCII, at most MEMCH_NAME_LEN characters; empty
 * for the default name.
 *
 * @return 0 on success, a negative value if the write failed.
 */
int memch_renameZone(uint8_t zone, const char *name);

/*
 * Provided by the platform (nvmem_c62.c, nvmem_linux.c): the 192 KiB zone
 * area, offsets from its start, erased a 4 KiB sector at a time. Each
 * returns 0 on success, a negative value on error.
 */
int memch_flashRead(uint32_t off, void *buf, size_t len);
int memch_flashErase(uint32_t off);
int memch_flashWrite(uint32_t off, const void *buf, size_t len);

/**
 * The old M1-M200 store, for the migration: its two 8 KiB banks, offsets
 * from the first. A negative value if there is none.
 */
int memch_legacyRead(uint32_t off, void *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* MEMCH_H */
