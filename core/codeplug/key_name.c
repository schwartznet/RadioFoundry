// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Key names: see key_name.h
#include "codeplug/key_name.h"
#if KEY_STORE	// the whole file
#include <string.h>
#include "codeplug/codeplug_kv.h"

#define NAME_LO		CODEPLUG_KEY_KEY_NAME
#define NAME_HI		((uint16_t)(CODEPLUG_KEY_KEY_NAME + KEY_NAME_MAX - 1u))
_Static_assert(CODEPLUG_KEY_KEY_NAME + KEY_NAME_MAX - 1u <= 0x7EFFu, "in the fork's codeplug keys");

bool key_name_ok(const char *name)
{
	size_t n = strlen(name);
	if (n > KEY_NAME_LEN || (n != 0 && (name[0] == ' ' || name[n - 1] == ' ')))
		return false;
	for (size_t i = 0; i < n; i++)
		if (!key_name_char((uint8_t)name[i]))
			return false;
	return true;
}

// A record's slot and name: the name into out ("" for a damaged or foreign one: no name shown); false when the record
// isn't one
static bool unpack(const uint8_t *rec, int len, uint8_t *system, uint8_t *alg, uint16_t *key_id,
		   char out[KEY_NAME_LEN + 1])
{
	if (len < (int)KEY_NAME_HDR + 1 || len > (int)KEY_NAME_REC_MAX)
		return false;
	*system = rec[0];
	*alg = rec[1];
	*key_id = (uint16_t)(rec[2] | rec[3] << 8);
	memcpy(out, &rec[KEY_NAME_HDR], (size_t)len - KEY_NAME_HDR);
	out[len - (int)KEY_NAME_HDR] = 0;
	if (!key_name_ok(out))
		out[0] = 0;
	return true;
}

// The record of key slot (system, alg, key_id): its key, else 0, and its name into out when out isn't NULL; *free_key
// the first key without a record (0: none) when free_key isn't NULL
static uint16_t name_key_of(uint8_t system, uint8_t alg, uint16_t key_id, uint16_t *free_key, char *out)
{
	uint8_t rec[KEY_NAME_REC_MAX];
	uint32_t used = 0;
	codeplug_kv_cursor_t c;
	uint16_t k, hit = 0;
	int n;
	_Static_assert(KEY_NAME_MAX <= 32u, "one bit each in used");
	codeplug_kv_begin(&c, NAME_LO, NAME_HI);
	while ((n = codeplug_kv_next(&c, &k, rec, sizeof rec)) >= 0) {
		used |= 1u << (k - NAME_LO);
		uint8_t s, a;
		uint16_t id;
		char nm[KEY_NAME_LEN + 1];
		if (hit != 0 || !unpack(rec, n, &s, &a, &id, nm) || s != system || a != alg || id != key_id)
			continue;
		hit = k;
		if (out != NULL)
			memcpy(out, nm, sizeof nm);
	}
	if (free_key != NULL) {
		*free_key = 0;
		for (uint16_t i = 0; i < KEY_NAME_MAX && *free_key == 0; i++)
			if (!(used & (1u << i)))
				*free_key = (uint16_t)(NAME_LO + i);
	}
	return hit;
}

int key_name_get(uint8_t system, uint8_t alg, uint16_t key_id, char out[KEY_NAME_LEN + 1])
{
	out[0] = 0;
	(void)name_key_of(system, alg, key_id, NULL, out);
	return (int)strlen(out);
}

void key_name_window(const key_entry_t *e, uint16_t n, char (*out)[KEY_NAME_LEN + 1])
{
	for (uint16_t i = 0; i < n; i++)
		out[i][0] = 0;
	if (n == 0)
		return;
	uint8_t rec[KEY_NAME_REC_MAX];
	codeplug_kv_cursor_t c;
	uint16_t k;
	int len;
	codeplug_kv_begin(&c, NAME_LO, NAME_HI);
	while ((len = codeplug_kv_next(&c, &k, rec, sizeof rec)) >= 0) {
		uint8_t s, a;
		uint16_t id;
		char nm[KEY_NAME_LEN + 1];
		if (!unpack(rec, len, &s, &a, &id, nm) || nm[0] == 0)
			continue;
		for (uint16_t i = 0; i < n; i++)
			if (e[i].cls == KCV_CLASS_TRAFFIC && e[i].system == s && e[i].alg == a && e[i].key_id == id)
				memcpy(out[i], nm, sizeof nm);
	}
}

bool key_name_room(uint8_t system, uint8_t alg, uint16_t key_id)
{
	uint16_t free_key;
	return name_key_of(system, alg, key_id, &free_key, NULL) != 0 || free_key != 0;
}

bool key_name_put(uint8_t system, uint8_t alg, uint16_t key_id, const char *name)
{
	if (!key_name_ok(name))
		return false;
	uint16_t free_key, k = name_key_of(system, alg, key_id, &free_key, NULL);
	size_t n = strlen(name);
	if (n == 0)
		return k == 0 || codeplug_kv_remove(k);	// no name: no record
	if (k == 0)
		k = free_key;
	if (k == 0)
		return false;
	uint8_t rec[KEY_NAME_REC_MAX];
	rec[0] = system;
	rec[1] = alg;
	rec[2] = (uint8_t)key_id;
	rec[3] = (uint8_t)(key_id >> 8);
	memcpy(&rec[KEY_NAME_HDR], name, n);
	return codeplug_kv_set(k, rec, (uint16_t)(KEY_NAME_HDR + n));
}

#endif	// KEY_STORE
