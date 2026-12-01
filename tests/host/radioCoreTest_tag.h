// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The tag layer's writes stub. Included by radioCoreTest.c in place, inside the file's top level;
// not a header of its own

// The tag layer's writes (codeplug_tag.c): none in these tests. A system record while kv_sys_writes is on (the channel
// editor's new AES system, ui_svc_storage.c)
static bool kv_sys_writes;
bool codeplug_kv_set(uint16_t key, const void *value, uint16_t len)
{
	if (!kv_sys_writes || key < CODEPLUG_KEY_SYSTEM || key > CODEPLUG_KEY_SYSTEM + 0xFFu || len > sizeof kv_t3[0].v) {
		return false;
	}
	kv_t3_set(key, value, (uint8_t)len);
	return true;
}
// Removes one of the Tier III / traffic key entries (OTAR's erase of a previous keyset's key)
static unsigned kv_alone;	// records removed by a rewrite of their own (not within codeplug_kv_write)
static bool kv_in_write;
bool codeplug_kv_remove(uint16_t key)
{
	for (uint8_t i = 0; i < kv_t3_n; i++) {
		if (kv_t3[i].key == key) {
			kv_alone += !kv_in_write;
			memmove(&kv_t3[i], &kv_t3[i + 1], (kv_t3_n - i - 1u) * sizeof(kv_t3[0]));
			kv_t3_n--;
			kv_serial++;
			return true;
		}
	}
	return false;
}
