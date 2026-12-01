// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// What the cable sees of a secret (traffic key metadata, nothing of a system secret). Part of codeplug_kv.c, which #includes this file where the code stood, so it
// shares that file's statics; compiled on its own (the build compiles every .c here) it is empty
#ifdef CODEPLUG_KV_PART

// The octets of a secret's value the cable sees: a traffic key's metadata, nothing of a system secret
static uint16_t secret_shown(uint16_t key, uint16_t n)
{
	uint16_t m = key >= CODEPLUG_KEY_TRAFFIC ? CODEPLUG_KV_TRAFFIC_META : 0;
	return n < m ? n : m;
}

bool codeplug_kv_hidden(uint16_t key, const uint8_t *v, uint16_t n)
{
	uint16_t shown = secret_shown(key, n);
	if (!codeplug_kv_secret(key) || n == shown) {
		return false;
	}
	for (uint16_t i = shown; i < n; i++) {
		if (v[i] != 0) {
			return false;
		}
	}
	return true;
}

// The same for a value in flash, a few bytes at a time. A read that fails counts as hidden: no key rather than a
// value that may not be one
static bool hidden_flash(uint16_t key, uint32_t v, uint16_t n)
{
	uint16_t shown = secret_shown(key, n);
	if (!codeplug_kv_secret(key) || n == shown) {
		return false;
	}
	uint8_t b[16];
	for (uint32_t o = shown; o < n; ) {
		uint32_t m = n - o < sizeof(b) ? n - o : sizeof(b);
		if (!board.flash->read(v + o, b, m)) {
			return true;
		}
		for (uint32_t i = 0; i < m; i++) {
			if (b[i] != 0) {
				return false;
			}
		}
		o += m;
	}
	return true;
}

#endif
