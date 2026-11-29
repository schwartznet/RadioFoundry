// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// A writer on another task, for a host test of a cable's read path while the key PIN guards the keys
// (docs/spec/key-pin.md 10.1). The test's storage lock counts its holds. kv_race_setup stores a secret in the codeplug
// settings area between two plain entries and arms the race: at the first moment the lock is free after a flash read
// of KV_RACE_MIN octets or more of the secret (a host path's read: the area's own walks read less at a time), the
// first plain entry is removed, which moves the secret down by more than its length. That is what a task waiting for
// storage_lock does there (a channel's tag saved, a key stored over the air). A path that reads and redacts under one
// hold lets it in only after the redaction; one that reads, lets go and redacts by the layout it then finds shows the
// secret where it used to be.
// Included once, by the test's own file, in place of its storage_lock and storage_unlock
#ifndef KV_RACE_H
#define KV_RACE_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "codeplug/codeplug.h"
#include "codeplug/codeplug_kv.h"
#include "storage/storage.h"
#include "sim/sim_flash.h"

#define KV_RACE_MIN	24u
#define KV_RACE_PAD	(CODEPLUG_KEY_SYSTEM + 6u)	// plain, 200 octets, before the secret
#define KV_RACE_SECRET	(CODEPLUG_KEY_SYS_KEY + 6u)	// a system secret: every octet hidden
#define KV_RACE_TAIL	(CODEPLUG_KEY_SYSTEM + 7u)	// plain, 300 octets: the data still ends past where the secret was

static int kv_race_depth;
static uint32_t kv_race_at;			// the secret's value in the flash
static bool kv_race_armed, kv_race_seen;	// set up; a read of the secret seen, the writer still to run
static uint32_t kv_race_end;			// where the read that set it off ended
static int kv_race_runs;			// times the writer ran
static bool kv_race_wrote;			// and its write went through
static uint8_t kv_race_secret[100];
static bool (*kv_race_real)(uint32_t addr, void *buf, uint32_t len);

static void kv_race_run(void)
{
	if (kv_race_armed && kv_race_seen && kv_race_depth == 0) {
		kv_race_armed = false;
		kv_race_seen = false;
		kv_race_runs++;
		kv_race_wrote = codeplug_kv_remove(KV_RACE_PAD);
	}
}

void storage_lock(void)
{
	kv_race_depth++;
}

void storage_unlock(void)
{
	kv_race_depth--;
	kv_race_run();
}

static bool kv_race_read(uint32_t addr, void *buf, uint32_t len)
{
	bool ok = kv_race_real(addr, buf, len);
	uint32_t lo = addr > kv_race_at ? addr : kv_race_at;
	uint32_t hi = addr + len < kv_race_at + sizeof(kv_race_secret) ? addr + len : kv_race_at + (uint32_t)sizeof(kv_race_secret);
	if (kv_race_armed && !kv_race_seen && lo < hi && hi - lo >= KV_RACE_MIN) {
		kv_race_seen = true;
		kv_race_end = addr + len;
	}
	kv_race_run();
	return ok;
}

// The three entries stored (the key PIN unlocked or not set: a plain write) and the race armed. area: the flash
// address of the settings area's sector. False when a write failed or the secret isn't where it should be
static bool kv_race_setup(uint32_t area)
{
	static uint8_t fill[300];
	memset(fill, 0x11, sizeof(fill));
	for (unsigned i = 0; i < sizeof(kv_race_secret); i++) {
		kv_race_secret[i] = (uint8_t)(0x80u | i);	// no eight octets of it anywhere else
	}
	kv_race_armed = false;
	if (kv_race_real == NULL) {
		kv_race_real = sim_flash.read;
		sim_flash.read = kv_race_read;
	}
	if (!codeplug_kv_set(KV_RACE_PAD, fill, 200) || !codeplug_kv_set(KV_RACE_SECRET, kv_race_secret, sizeof(kv_race_secret)) ||
	    !codeplug_kv_set(KV_RACE_TAIL, fill, 300)) {
		return false;
	}
	for (uint32_t o = 0; o + sizeof(kv_race_secret) <= STORAGE_SECTOR; o++) {
		if (memcmp(&sim_flash_data[area + o], kv_race_secret, sizeof(kv_race_secret)) == 0) {
			kv_race_at = area + o;
			kv_race_seen = false;
			kv_race_runs = 0;
			kv_race_wrote = false;
			kv_race_armed = true;
			return true;
		}
	}
	return false;
}

// Whether buf shows eight octets in a row of the secret
static bool kv_race_leak(const uint8_t *buf, size_t n)
{
	for (size_t at = 0; at + 8u <= n; at++) {
		if ((buf[at] & 0x80u) == 0) {
			continue;
		}
		for (size_t k = 0; k + 8u <= sizeof(kv_race_secret); k++) {
			if (memcmp(&buf[at], &kv_race_secret[k], 8) == 0) {
				return true;
			}
		}
	}
	return false;
}

// After the read under test: the writer ran once, between two holds of the lock, and its write went through (else the
// test proved nothing). The entries are removed again
static bool kv_race_done(void)
{
	bool ran = kv_race_runs == 1 && kv_race_wrote;
	kv_race_armed = false;
	return codeplug_kv_remove(KV_RACE_PAD) && codeplug_kv_remove(KV_RACE_SECRET) && codeplug_kv_remove(KV_RACE_TAIL) && ran;
}

#endif
