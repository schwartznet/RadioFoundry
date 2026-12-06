// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
/*
 * Zone sharing's codeplug side (CONFIG_ZONE_SHARE, docs/spec/zone-share.md 4 and 5): a zone or one channel made into a
 * share record, and a received record written into the codeplug. Every codeplug write of zone sharing is here, so the
 * import can move to the zone edit calls in one place.
 *
 * Runs where codeplug writes run (the housekeeping task through storage_job_post); never on the radio task. The
 * caller saves the import list (settings_t.zs_import) it passes in.
 *
 * Import rules:
 *   - channels whose receive frequency is outside the radio's bands are left out; none left: refused
 *   - every imported channel is receive only, whatever the sender's was; the user turns transmit on per channel
 *   - contacts are matched by ID and type, and an existing contact keeps its name; missing ones are added with the
 *     sender's name; a record naming one contact twice gets one
 *   - the same zone from the same sender again (same zone ID) replaces the earlier import: its zone is rewritten in
 *     place and the channels it no longer uses are deleted, unless another zone holds them
 *   - a new zone whose name is taken gets " 2", " 3" ... (shortened to fit 16 characters)
 *   - anything that fails part way is undone: channels and contacts added by this import are deleted again
 *   - while the key PIN is locked (KEYPIN_GUARD, docs/spec/key-pin.md 6) an import writes no tag, system or secret and
 *     changes no channel that has a tag: the record's channels of a kind are left out, and an update keeps the earlier
 *     copy's tagged channels in the zone, record and tag as stored. The result counts them (pin_kept); with nothing
 *     else to import it is refused (ZI_KEY_PIN) and the offer stays for when the PIN is typed
 */

#ifndef RFOUNDRY_ZONE_IMPORT_H
#define RFOUNDRY_ZONE_IMPORT_H

#include <stdbool.h>
#include <stdint.h>
#include "codeplug/codeplug.h"
#include "settings/settings.h"
#include "dmr/zoneShare.h"
#include "keypin/keypin.h"

typedef enum
{
	ZI_OK,
	ZI_BAD_RECORD,						// not a valid record
	ZI_NONE_IN_BAND,					// no channel the radio can receive
	ZI_NO_ZONE,							// no room for another zone, or zones aren't stored and can't be
	ZI_ZONE_FULL,						// a channel record: the chosen zone has CODEPLUG_ZONE_MAX channels
	ZI_NO_CHANNELS,						// not enough free channel numbers
	ZI_NO_CONTACTS,						// not enough free contacts
	ZI_FLASH,							// a codeplug write failed (what this import wrote was undone)
	ZI_KEY_PIN,							// every channel the radio can receive is a channel of a kind and the key PIN is locked
} zone_import_status_t;

typedef struct
{
	uint8_t  channels;					// written
	uint8_t  out_of_band;				// left out
	uint8_t  contacts_added;
	uint8_t  contacts_matched;			// already there (names kept)
	uint8_t  systems_added;				// systems of channels of a kind the radio didn't have (zone-share.md 5.5)
	uint8_t  unavailable;				// channels of a kind whose system the radio doesn't have: receive only, parked
	uint8_t  pin_kept;					// channels of a kind left out, or kept as stored, because the key PIN is locked
	bool     updated;					// replaced an earlier import of this zone
	uint16_t zone;						// the zone's index
	char     name[CODEPLUG_NAME_LEN + 1];	// the zone's name here
} zone_import_result_t;

// The import list key of a zone from a sender: never 0
uint32_t zone_import_key(uint32_t sender, uint32_t zone_id);
// A receive frequency the radio can tune (board_in_band without transmit)
bool zone_import_in_band(const zsChannel_t *ch);

// Whether channel i (0-based) of a parsed record would come in unavailable (zone-share.md 5.5): it is on a system the
// radio doesn't have and the record doesn't bring. For the offer's screens: any task, no codeplug write
bool zone_import_unavailable(const zsRecord_t *rec, int i);

// Whether importing a parsed record while the key PIN is locked would leave something out or keep something back
// (zone-share.md 5.6), so the UI asks for the PIN first: a channel of a kind the radio can receive, or, for a zone
// record, a tagged channel in the zone its earlier import made. earlier: the name that zone got here
// (settings_t.zs_import's, terminated), NULL when the sender's zone wasn't imported before. Any task, no codeplug
// write; one zone_t of stack
bool zone_import_pin_needed(const zsRecord_t *rec, const char *earlier);

// A zone record into the codeplug. imports: settings_t.zs_import (SETTINGS_ZS_IMPORTS entries), updated on success:
// the caller saves it. locked: the key PIN guards the keys (KEYPIN_GUARD) as it stood when the user said Import. The
// import is a job that runs after the UI went Home, which locks the radio again, so the job can't ask by then
zone_import_status_t zone_import_zone_as(const uint8_t *record, int length, uint32_t sender,
					 settings_zs_import_t imports[SETTINGS_ZS_IMPORTS], bool locked,
					 zone_import_result_t *res);
// The net's zone (CONFIG_OTAR, docs/spec/otar.md 47.5): the zone of the record's name (else a new one) becomes the
// record's channels alone, the earlier copy's no zone holds deleted, the user's taken out of the zone but kept;
// transmit as sent where this radio's bands allow it; the record's system net_rec_sys (1-based, 0 none) is this
// radio's system own_sys (its OTAR system); never held back by the key PIN. key: the import list's key of the net's
// zone (the caller's, never 0); imports as zone_import_zone_as's
zone_import_status_t zone_import_net(const uint8_t *record, int length, uint32_t key, uint8_t net_rec_sys,
				     uint8_t own_sys, settings_zs_import_t imports[SETTINGS_ZS_IMPORTS],
				     zone_import_result_t *res);
// A channel record into the codeplug, added to the end of zone `zone` (0..codeplug_zone_count()-1)
zone_import_status_t zone_import_channel_as(const uint8_t *record, int length, uint16_t zone, bool locked,
					    zone_import_result_t *res);
// The same with the guard as it is at the call
static inline zone_import_status_t zone_import_zone(const uint8_t *record, int length, uint32_t sender,
						    settings_zs_import_t imports[SETTINGS_ZS_IMPORTS],
						    zone_import_result_t *res)
{
	return zone_import_zone_as(record, length, sender, imports, KEYPIN_GUARD(), res);
}
static inline zone_import_status_t zone_import_channel(const uint8_t *record, int length, uint16_t zone,
						       zone_import_result_t *res)
{
	return zone_import_channel_as(record, length, zone, KEYPIN_GUARD(), res);
}

// The share record of zone `zone`: its channels in order while the record has room (ZS_RECORD_MAX), each with its
// talk contact. The record's length (0: none, or no channel fits); *included, when not NULL, the channels in it
int zone_export_zone(uint16_t zone, uint8_t *out, int size, uint8_t *included);
// The net's zone (CONFIG_OTAR, otar.md 47.5): zone_export_zone's record, with own_sys (this radio's OTAR system)
// carried as its identity alone whatever its sharing level; *net_sys its 1-based place among the record's systems, 0 when no
// channel is on it
int zone_export_net(uint16_t zone, uint16_t own_sys, uint8_t *out, int size, uint8_t *included, uint8_t *net_sys);
// The share record of channel `number` (ZS_FLAG_CHANNEL)
int zone_export_channel(uint16_t number, uint8_t *out, int size);

#endif
