// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Key names (docs/spec/key-check.md 6): a name the user gives a traffic key, shown in Stored keys and its details in
// place of the system's name and key ID. A record of its own per named key, in the fork's codeplug keys
// (0x7E00-0x7EFF): system (1), algorithm id (1), key ID (2, little endian), then the name (1 to KEY_NAME_LEN letters,
// digits and spaces, no terminator). A name belongs to the key slot (system, algorithm, key ID), not to the key's
// octets, as a commercial radio's key label: a rekey or a reload of that key ID keeps it. A zeroize of the keys keeps
// the names (zeroize = keys); a sanitize erases the whole settings area, the names with it
#ifndef RFOUNDRY_KEY_NAME_H
#define RFOUNDRY_KEY_NAME_H

#include <stdbool.h>
#include <stdint.h>
#include "codeplug/key_store.h"

#define KEY_NAME_LEN		10u		// as a net member's name (otar.md 45)
#define KEY_NAME_MAX		32u		// named keys
#define CODEPLUG_KEY_KEY_NAME	0x7E40u		// 0x7E40 + n, n < KEY_NAME_MAX (0x7E40-0x7E5F; 0x7E00-0x7E3F: OTAR names)
#define KEY_NAME_HDR		4u
#define KEY_NAME_REC_MAX	(KEY_NAME_HDR + KEY_NAME_LEN)

// A character a name may have: a letter (A-Z, a-z), a digit or a space
static inline bool key_name_char(uint8_t c)
{
	return c == ' ' || (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

#if KEY_STORE
// Whether name (NUL-terminated) is one a key may have: at most KEY_NAME_LEN characters of key_name_char, neither
// starting nor ending with a space. "" is one (no name)
bool key_name_ok(const char *name);
// The name of key slot (system, alg, key_id) into out: its length, 0 and "" with none
int key_name_get(uint8_t system, uint8_t alg, uint16_t key_id, char out[KEY_NAME_LEN + 1]);
// The names of n stored keys (traffic entries; a privacy slot has none) into out[0..n-1], "" for none, from one walk of
// the names' records: a list reads a page of rows at once
void key_name_window(const key_entry_t *e, uint16_t n, char (*out)[KEY_NAME_LEN + 1]);
// Whether key slot (system, alg, key_id) can take a name now: it has a record, or a record is free
bool key_name_room(uint8_t system, uint8_t alg, uint16_t key_id);
// Name key slot (system, alg, key_id): over its record, else in the first free one; "" removes its record. False when
// the name isn't one (key_name_ok), the names are full or the write fails. Writes flash: the housekeeping task's
bool key_name_put(uint8_t system, uint8_t alg, uint16_t key_id, const char *name);
#endif

#endif
