/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CHEDITS_H
#define CHEDITS_H

#include <stdbool.h>
#include <stdint.h>
#include "core/cps.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Channel edits (CONFIG_CHEDITS): what is changed of a memory channel in the
 * settings (width, power, tones) is kept, so that the channel has it the
 * next time it is picked and after a power off.
 *
 * Channels of the flashed channel list stay read only: their edits are kept
 * apart, in a record of the settings storage, for up to CHEDITS_MAX
 * channels, each found by its place in the list and its frequency (an edit
 * of a list since replaced is not applied to another channel). Saved FM
 * channels (core/memch.h) are saved again, edited. Both are written some
 * seconds after the last change, as the settings are.
 */

/* Capped at 15 so the eeep record (4 + 15 * 16 = 244 B) stays <= 254 B */
#define CHEDITS_MAX 15

/**
 * Load the edits stored (at start up).
 */
void chedits_init(void);

/**
 * Apply the edits kept of a list channel to it, as read from the list.
 *
 * @param index: the channel's place in the list.
 * @param ch: the channel, changed in place.
 */
void chedits_apply(uint16_t index, channel_t *ch);

/**
 * A list channel was changed: keep what differs from the list, or forget
 * its edits if nothing does any more.
 *
 * @param index: the channel's place in the list.
 * @param base: the channel as the list has it.
 * @param ch: the channel as changed.
 * @return false when the edit table is full (CHEDITS_MAX), true otherwise.
 */
bool chedits_note(uint16_t index, const channel_t *base, const channel_t *ch);

/**
 * A saved FM channel was changed: to be saved again.
 *
 * @param slot: its slot (core/memch.h).
 * @param ch: the channel as changed.
 */
void chedits_noteSaved(uint16_t slot, const channel_t *ch);

/**
 * Cancel any pending deferred save for a saved channel slot (e.g. before
 * direct edit or deletion in the Channel Editor).
 *
 * @param slot: its slot (core/memch.h).
 */
void chedits_cancelSaved(uint16_t slot);

/**
 * Write what changed, once it has not changed for a few seconds (the state
 * thread, regularly).
 */
void chedits_task(void);

/**
 * Flush any pending list edits or deferred saved-slot writes immediately
 * (e.g. on clean shutdown in state_terminate()).
 */
void chedits_flush(void);

#ifdef __cplusplus
}
#endif

#endif /* CHEDITS_H */
