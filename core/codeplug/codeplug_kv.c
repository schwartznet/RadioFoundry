// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The codeplug settings area (docs/spec/codeplug-settings.md). Reads walk the flash a few bytes at a time (no sector
// in RAM, and nothing of the area kept between calls); a write applies a batch of sets and removes to the sector in
// the storage's shared buffer and rewrites it through the journal in one step, so a power cut leaves the old area or
// the new one
#include <string.h>
#include "codeplug.h"
#include "codeplug_kv.h"
#include "board.h"
#include "config.h"
#include "storage/storage.h"
#include "keypin/keypin.h"	// keypin_guard: what the cable sees of the secrets (CONFIG_KEY_PIN)

#define ENTRY_HDR	4u	// key, length

static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }

// None while the open-firmware area holds another firmware's codeplug (codeplug_foreign): that is shown as no
// codeplug, so its bytes at 0xE000 aren't read as our keys nor written over before the user has answered
static bool area_addr(uint32_t *addr)
{
	const hal_flash_map_t *m = storage_map();
	if (m == NULL || codeplug_foreign() || board.flash->size == 0 || m->openfw_eeprom + CODEPLUG_KV_ADDR + STORAGE_SECTOR > board.flash->size) {
		return false;
	}
	*addr = m->openfw_eeprom + CODEPLUG_KV_ADDR;
	return true;
}

// The header's state; on CODEPLUG_KV_VALID the header length, data length and CRC it names (the entries unchecked)
static codeplug_kv_state_t header(const uint8_t h[CODEPLUG_KV_HDR], uint16_t *hdr, uint16_t *len, uint32_t *crc)
{
	if (get32(h) != CODEPLUG_KV_MAGIC) {
		for (unsigned i = 0; i < CODEPLUG_KV_HDR; i++) {
			if (h[i] != 0xFF) {
				return CODEPLUG_KV_BAD;
			}
		}
		return CODEPLUG_KV_EMPTY;
	}
	if (h[4] != CODEPLUG_KV_VERSION) {
		// No version 0 was ever written: a damaged byte, not a later firmware's area that must be left alone
		return h[4] > CODEPLUG_KV_VERSION ? CODEPLUG_KV_NEWER : CODEPLUG_KV_BAD;
	}
	*hdr = h[5];
	*len = get16(&h[6]);
	*crc = get32(&h[8]);
	return *hdr >= CODEPLUG_KV_HDR && (uint32_t)*hdr + *len <= STORAGE_SECTOR ? CODEPLUG_KV_VALID : CODEPLUG_KV_BAD;
}

// Every entry inside the data: true when the walk ends exactly at its end; *count entries
static bool walk_ok(const uint8_t *data, uint16_t len, uint16_t *count)
{
	uint32_t at = 0;
	*count = 0;
	while (at < len) {
		if (len - at < ENTRY_HDR || get16(&data[at + 2]) > len - at - ENTRY_HDR) {
			return false;
		}
		at += ENTRY_HDR + get16(&data[at + 2]);
		(*count)++;
	}
	return true;
}

// The area in flash, checked (magic, version, bounds, CRC, every entry inside the data). On CODEPLUG_KV_VALID: where
// the data starts, its length and its CRC. Under storage_lock
static codeplug_kv_state_t check_flash(uint32_t *data, uint16_t *len, uint16_t *count, uint32_t *crc)
{
	uint8_t b[CODEPLUG_KV_HDR];	// small chunks: no RAM of its own, little stack (the debug link's view runs deep)
	uint32_t a;
	uint16_t hdr;
	*count = 0;
	if (!area_addr(&a) || !board.flash->read(a, b, CODEPLUG_KV_HDR)) {
		return CODEPLUG_KV_EMPTY;
	}
	codeplug_kv_state_t s = header(b, &hdr, len, crc);
	if (s != CODEPLUG_KV_VALID) {
		return s;
	}
	*data = a + hdr;
	uint32_t c = 0, at = 0, entry = 0;
	while (at < *len) {
		uint32_t n = *len - at < sizeof(b) ? *len - at : sizeof(b);
		if (!board.flash->read(*data + at, b, n)) {
			return CODEPLUG_KV_BAD;
		}
		c = storage_crc32(c, b, n);
		at += n;
	}
	if (c != *crc) {
		return CODEPLUG_KV_BAD;
	}
	while (entry < *len) {	// the entries' framing, a header at a time
		if (*len - entry < ENTRY_HDR || !board.flash->read(*data + entry, b, ENTRY_HDR) ||
		    get16(&b[2]) > *len - entry - ENTRY_HDR) {
			return CODEPLUG_KV_BAD;
		}
		entry += ENTRY_HDR + get16(&b[2]);
		(*count)++;
	}
	return CODEPLUG_KV_VALID;
}

codeplug_kv_state_t codeplug_kv_check(const uint8_t *sector)
{
	uint16_t hdr, len, count;
	uint32_t crc;
	codeplug_kv_state_t s = header(sector, &hdr, &len, &crc);
	if (s != CODEPLUG_KV_VALID) {
		return s;
	}
	return storage_crc32(0, &sector[hdr], len) == crc && walk_ok(&sector[hdr], len, &count) ? CODEPLUG_KV_VALID :
												 CODEPLUG_KV_BAD;
}

void codeplug_kv_begin(codeplug_kv_cursor_t *c, uint16_t lo, uint16_t hi)
{
	memset(c, 0, sizeof(*c));
	c->lo = lo != 0 ? lo : 1u;		// 0x0000 and 0xFFFF are no keys
	c->hi = hi != 0xFFFFu ? hi : 0xFFFEu;
	c->first = CODEPLUG_KV_NONE;
	c->done = c->lo > c->hi;
}

// Where the walk's data starts: the area checked whole at the first call, its header compared at each later one (a
// rewrite gives it a new CRC or length), so a walk never reads entries at offsets of an area that is gone. Under
// storage_lock
static bool walk_data(codeplug_kv_cursor_t *c, uint32_t *data)
{
	uint32_t a, crc;
	uint16_t len, count, hdr;
	if (c->hdr == 0) {
		if (check_flash(data, &len, &count, &crc) != CODEPLUG_KV_VALID || !area_addr(&a)) {
			return false;
		}
		c->crc = crc;
		c->len = len;
		c->hdr = (uint8_t)(*data - a);
		return true;
	}
	uint8_t h[CODEPLUG_KV_HDR];
	if (!area_addr(&a) || !board.flash->read(a, h, sizeof(h)) || header(h, &hdr, &len, &crc) != CODEPLUG_KV_VALID ||
	    hdr != c->hdr || len != c->len || crc != c->crc) {
		return false;
	}
	*data = a + hdr;
	return true;
}

// Whether an entry from offset from up to the one at end has key k (a walk's duplicate check, in flash)
static bool seen_flash(uint32_t data, uint32_t from, uint32_t end, uint16_t k)
{
	uint8_t e[ENTRY_HDR];
	for (uint32_t at = from; at < end; at += ENTRY_HDR + get16(&e[2])) {
		if (!board.flash->read(data + at, e, ENTRY_HDR) || get16(e) == k) {
			return true;	// a read that fails: skip the entry rather than give a value that may not count
		}
	}
	return false;
}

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

int codeplug_kv_next(codeplug_kv_cursor_t *c, uint16_t *key, void *buf, uint16_t max)
{
	uint32_t data;
	int found = -1;
	storage_lock();
	if (!c->done && walk_data(c, &data)) {
		uint8_t e[ENTRY_HDR];
		while (found < 0 && c->at < c->len && board.flash->read(data + c->at, e, ENTRY_HDR)) {
			uint16_t k = get16(e), n = get16(&e[2]);
			uint32_t at = c->at;
			c->at = (uint16_t)(at + ENTRY_HDR + n);
			if (k < c->lo || k > c->hi) {
				continue;
			}
			if (c->first == CODEPLUG_KV_NONE) {
				c->first = (uint16_t)at;
			} else if (seen_flash(data, c->first, at, k)) {
				continue;	// a later entry of a key: no reader takes it (docs/spec/codeplug-settings.md 4)
			}
			if (hidden_flash(k, data + at + ENTRY_HDR, n)) {
				continue;	// an all-zero key is no key: absent to every reader (a later entry of it too)
			}
			if (max != 0 && !board.flash->read(data + at + ENTRY_HDR, buf, n < max ? n : max)) {
				break;
			}
			*key = k;
			found = n;
		}
	}
	c->done = found < 0;
	storage_unlock();
	return found;
}

static uint8_t kv_serial;	// codeplug_kv_serial(): one byte, only compared for a change

uint8_t codeplug_kv_serial(void)
{
	return (uint8_t)(kv_serial + codeplug_serial());	// both only go up: the sum moves when either does
}

int codeplug_kv_get(uint16_t key, void *buf, uint16_t max)
{
	codeplug_kv_cursor_t c;
	uint16_t k;
	codeplug_kv_begin(&c, key, key);
	return codeplug_kv_next(&c, &k, buf, max);
}

bool codeplug_kv_get_id(uint16_t key, uint32_t *id)
{
	uint8_t v[CODEPLUG_KV_SCALAR];
	return codeplug_kv_id(v, codeplug_kv_get(key, v, sizeof(v)), id);
}

codeplug_kv_state_t codeplug_kv_info(uint16_t *length, uint16_t *entries)
{
	uint32_t data, crc;
	uint16_t len = 0, count = 0;
	storage_lock();
	codeplug_kv_state_t s = check_flash(&data, &len, &count, &crc);
	storage_unlock();
	*length = s == CODEPLUG_KV_VALID ? len : 0;
	*entries = s == CODEPLUG_KV_VALID ? count : 0;
	return s;
}

bool codeplug_kv_keep(uint32_t addr, const uint8_t *sector)
{
	uint32_t a, data, crc;
	uint16_t len, count;
	if (!area_addr(&a) || addr != a) {
		return false;	// another sector, or a foreign codeplug's bytes: written as they come
	}
	storage_lock();
	codeplug_kv_state_t s = check_flash(&data, &len, &count, &crc);
	storage_unlock();
	return s == CODEPLUG_KV_NEWER || (s == CODEPLUG_KV_VALID && codeplug_kv_check(sector) != CODEPLUG_KV_VALID);
}

// Whether an entry before the one at end has key k
static bool seen(const uint8_t *d, uint32_t end, uint16_t k)
{
	for (uint32_t at = 0; at < end; at += ENTRY_HDR + get16(&d[at + 2])) {
		if (get16(&d[at]) == k) {
			return true;
		}
	}
	return false;
}

// Take out the entry at at, which ends at next: the entries after it close the gap
static uint32_t cut(uint8_t *d, uint32_t len, uint32_t at, uint32_t next)
{
	memmove(&d[at], &d[next], len - next);
	return len - (next - at);
}

#if CONFIG_KEY_PIN
// The bytes of buf (flash addr .. addr + len) inside flash from .. from + n set to v
static void fill_range(uint32_t addr, uint8_t *buf, uint32_t len, uint32_t from, uint32_t n, uint8_t v)
{
	uint32_t lo = from > addr ? from : addr, hi = from + n < addr + len ? from + n : addr + len;
	if (lo < hi) {
		memset(&buf[lo - addr], v, hi - lo);
	}
}

void codeplug_kv_redact(uint32_t addr, uint8_t *buf, uint32_t len)
{
	static const uint8_t zero[16];
	uint32_t a;
	if (len == 0 || !keypin_guard() || !area_addr(&a) || addr >= a + STORAGE_SECTOR || addr + len <= a) {
		return;
	}
	storage_lock();
	uint32_t data, crc;
	uint16_t dlen, count;
	codeplug_kv_state_t s = check_flash(&data, &dlen, &count, &crc);
	if (s != CODEPLUG_KV_VALID) {
		if (s != CODEPLUG_KV_EMPTY) {
			fill_range(addr, buf, len, a, STORAGE_SECTOR, 0xFF);	// secrets that can't be placed: none shown
		}
		storage_unlock();
		return;
	}
	bool want_crc = addr < a + 12u && addr + len > a + 8u;	// the header's data CRC is in buf
	uint32_t c = 0;
	uint8_t b[16];
	for (uint32_t at = 0; at < dlen; ) {
		if (!board.flash->read(data + at, b, ENTRY_HDR)) {
			fill_range(addr, buf, len, a, STORAGE_SECTOR, 0xFF);
			storage_unlock();
			return;
		}
		uint16_t k = get16(b), n = get16(&b[2]);
		uint16_t shown = codeplug_kv_secret(k) ? secret_shown(k, n) : n;
		uint32_t v = data + at + ENTRY_HDR;
		fill_range(addr, buf, len, v + shown, (uint32_t)(n - shown), 0);
		if (want_crc) {
			c = storage_crc32(c, b, ENTRY_HDR);
			for (uint32_t o = 0; o < n; ) {
				uint32_t m = n - o < sizeof(b) ? n - o : sizeof(b);
				if (o >= shown) {
					c = storage_crc32(c, zero, m);
				} else {
					m = shown - o < m ? shown - o : m;
					if (!board.flash->read(v + o, b, m)) {
						m = 0;
						break;
					}
					c = storage_crc32(c, b, m);
				}
				o += m;
			}
		}
		at += ENTRY_HDR + n;
	}
	fill_range(addr, buf, len, data + dlen, a + STORAGE_SECTOR - (data + dlen), 0xFF);	// nothing past the data
	if (want_crc) {
		uint8_t w[4];
		put32(w, c);
		for (unsigned i = 0; i < 4u; i++) {
			if (a + 8u + i >= addr && a + 8u + i < addr + len) {
				buf[a + 8u + i - addr] = w[i];
			}
		}
	}
	storage_unlock();
}
#endif

// The first entry of key in the stored area's data (flash data .. data + len): its value's address and length
static bool stored_find(uint32_t data, uint16_t len, uint16_t key, uint32_t *v, uint16_t *n)
{
	uint8_t e[ENTRY_HDR];
	for (uint32_t at = 0; at < len; at += ENTRY_HDR + get16(&e[2])) {
		if (!board.flash->read(data + at, e, ENTRY_HDR)) {
			return false;
		}
		if (get16(e) == key) {
			*v = data + at + ENTRY_HDR;
			*n = get16(&e[2]);
			return true;
		}
	}
	return false;
}

// The entry at at of the data d (*l octets, room for room) takes the radio's stored value, sn octets at flash address
// v: the entries after it move. False when it doesn't fit or the read fails
static bool take_stored(uint8_t *d, uint32_t *l, uint32_t room, uint32_t at, uint32_t v, uint16_t sn)
{
	uint16_t n = get16(&d[at + 2]);
	uint32_t next = at + ENTRY_HDR + n;
	if (*l - n + sn > room) {
		return false;
	}
	memmove(&d[at + ENTRY_HDR + sn], &d[next], *l - next);
	put16(&d[at + 2], sn);
	*l = *l - n + sn;
	return sn == 0 || board.flash->read(v, &d[at + ENTRY_HDR], sn);
}

// A valid area in b (a whole sector) about to be committed, the keys not guarded (no PIN, or unlocked): a hidden secret
// (codeplug_kv_hidden: what a locked radio showed the cable, read then and written back now, by any tool) takes the radio's
// stored value in place, and is taken out, with every later entry of its key, when the radio holds none or an all-zero
// one itself. So a file from a locked read never puts all-zero keys over the radio's (docs/spec/key-pin.md 10.5). The
// header and CRC made again when something changed. False when that doesn't fit or a read fails
static bool keep_hidden(uint8_t *b)
{
	uint16_t hdr, len, slen = 0, scount;
	uint32_t crc, sdata = 0, scrc;
	header(b, &hdr, &len, &crc);
	bool have = check_flash(&sdata, &slen, &scount, &scrc) == CODEPLUG_KV_VALID, changed = false;
	uint8_t *d = &b[hdr];
	uint32_t room = STORAGE_SECTOR - hdr, l = len;
	for (uint32_t at = 0; at < l; ) {
		uint16_t k = get16(&d[at]), n = get16(&d[at + 2]), sn;
		uint32_t next = at + ENTRY_HDR + n, v;
		if (!codeplug_kv_hidden(k, &d[at + ENTRY_HDR], n) || seen(d, at, k)) {
			at = next;	// a later entry of a key counts for nothing, as it is
			continue;
		}
		changed = true;
		if (have && stored_find(sdata, slen, k, &v, &sn) && !hidden_flash(k, v, sn)) {
			if (!take_stored(d, &l, room, at, v, sn)) {
				return false;
			}
			at += ENTRY_HDR + sn;
			continue;
		}
		l = cut(d, l, at, next);
		for (uint32_t o = at; o < l; ) {	// a later entry would count once this one is gone
			uint32_t end = o + ENTRY_HDR + get16(&d[o + 2]);
			if (get16(&d[o]) == k) {
				l = cut(d, l, o, end);
			} else {
				o = end;
			}
		}
	}
	if (changed) {
		memset(&d[l], 0xFF, room - l);
		put16(&b[6], l);
		put32(&b[8], storage_crc32(0, d, l));
	}
	return true;
}

#if CONFIG_KEY_PIN
// A valid area in b (a whole sector) about to be committed while the key PIN guards the keys: every secret and guarded
// record (codeplug_kv_locked) takes the radio's stored value in place (the hidden one read back, a new one, a changed
// one), one the radio doesn't hold is taken out, and a stored one b lacks (deleted by the cable) goes back at the end.
// The header and CRC made again. False when that doesn't fit; true with nothing to merge against a later firmware's
// area (codeplug_kv_keep keeps it whole)
static bool keep_secrets(uint8_t *b)
{
	uint16_t hdr, len, slen = 0, scount;
	uint32_t crc, sdata = 0, scrc;
	header(b, &hdr, &len, &crc);
	codeplug_kv_state_t s = check_flash(&sdata, &slen, &scount, &scrc);
	if (s == CODEPLUG_KV_NEWER) {
		return true;
	}
	bool have = s == CODEPLUG_KV_VALID;
	uint8_t *d = &b[hdr];
	uint32_t room = STORAGE_SECTOR - hdr, l = len;
	for (uint32_t at = 0; at < l; ) {
		uint16_t k = get16(&d[at]), n = get16(&d[at + 2]);
		uint32_t next = at + ENTRY_HDR + n, v;
		uint16_t sn;
		if (!codeplug_kv_locked(k)) {
			at = next;
			continue;
		}
		if (!have || seen(d, at, k) || !stored_find(sdata, slen, k, &v, &sn)) {
			l = cut(d, l, at, next);	// loading a key needs the PIN; a later entry of a key counts for nothing
			continue;
		}
		if (!take_stored(d, &l, room, at, v, sn)) {
			return false;
		}
		at += ENTRY_HDR + sn;
	}
	uint8_t e[ENTRY_HDR];
	for (uint32_t at = 0; have && at < slen; at += ENTRY_HDR + get16(&e[2])) {
		if (!board.flash->read(sdata + at, e, ENTRY_HDR)) {
			return false;
		}
		uint16_t k = get16(e), n = get16(&e[2]);
		if (!codeplug_kv_locked(k) || seen(d, (uint32_t)l, k)) {
			continue;
		}
		if (l + ENTRY_HDR + n > room) {
			return false;
		}
		memcpy(&d[l], e, ENTRY_HDR);
		if (n != 0 && !board.flash->read(sdata + at + ENTRY_HDR, &d[l + ENTRY_HDR], n)) {
			return false;
		}
		l += ENTRY_HDR + n;
	}
	memset(&d[l], 0xFF, room - l);
	put16(&b[6], l);
	put32(&b[8], storage_crc32(0, d, l));
	return true;
}

// Another sector (b, at flash address addr) about to be committed while the key PIN guards the keys: every channel
// number with a stored tag keeps its stored record and in-use bit where they lie in the sector. The tag itself can't
// change (keep_secrets), but it counts only while the record under it is the one it was written for
// (channel-modes.md 2.3): a record renamed, opened for TX or dropped would leave a plain channel that talks in the
// clear. False when a read fails
static bool keep_tagged(uint32_t addr, uint8_t *b)
{
	uint16_t slen = 0, scount;
	uint32_t sdata = 0, scrc;
	if (check_flash(&sdata, &slen, &scount, &scrc) != CODEPLUG_KV_VALID) {
		return true;	// no tag the radio reads
	}
	uint8_t e[ENTRY_HDR];
	for (uint32_t at = 0; at < slen; at += ENTRY_HDR + get16(&e[2])) {
		if (!board.flash->read(sdata + at, e, ENTRY_HDR)) {
			return false;
		}
		uint32_t n = (uint32_t)get16(e) - CODEPLUG_KEY_CH_TAG, rec, used;
		uint8_t bit, was;
		if (n >= CODEPLUG_CHANNELS_MAX) {
			continue;
		}
		codeplug_channel_where((uint16_t)(n + 1u), &rec, &used, &bit);
		uint32_t lo = rec > addr ? rec : addr;
		uint32_t hi = rec + CODEPLUG_OPENFW_CHANNEL_SIZE < addr + STORAGE_SECTOR ? rec + CODEPLUG_OPENFW_CHANNEL_SIZE
											  : addr + STORAGE_SECTOR;
		if (lo < hi && !board.flash->read(lo, &b[lo - addr], hi - lo)) {
			return false;
		}
		if (used >= addr && used < addr + STORAGE_SECTOR) {
			if (!board.flash->read(used, &was, 1)) {
				return false;
			}
			b[used - addr] = (uint8_t)((b[used - addr] & ~bit) | (was & bit));
		}
	}
	return true;
}
#endif

bool codeplug_kv_read(uint32_t addr, uint8_t *buf, uint32_t len)
{
	// One hold of the lock over the read and the redaction: every rewrite of the area runs under it
	// (codeplug_kv_write, storage_sector_write), so the layout the redaction walks is the one the bytes were read in.
	// Redacted after an unlocked read, a rewrite in between (a channel's tag saved, a key stored over the air) moved
	// the entries, and key octets went out from where they used to be
	storage_lock();
	bool ok = board.flash->read(addr, buf, len);
	if (ok) {
		codeplug_kv_redact(addr, buf, len);
	}
	storage_unlock();
	return ok;
}

bool codeplug_kv_commit(uint32_t addr, uint8_t *sector)
{
	uint32_t a;
	if (area_addr(&a) && (addr != a || codeplug_kv_check(sector) == CODEPLUG_KV_VALID)) {
		bool ok = true;
		storage_lock();
#if CONFIG_KEY_PIN
		if (keypin_guard()) {
			ok = addr != a ? keep_tagged(addr, sector) : keep_secrets(sector);
		} else
#endif
		if (addr == a) {
			ok = keep_hidden(sector);	// locked or not, a hidden key never replaces the radio's
		}
		storage_unlock();
		if (!ok) {
			return false;
		}
	}
	return codeplug_kv_keep(addr, sector) || storage_sector_write(addr, sector);
}

// One op on the entries d[0..*len): a set replaces the key's first entry in place or appends one (with
// CODEPLUG_KV_HEAD only its first bytes, the stored value's later ones kept), a remove takes out every entry of the
// key. *changed when a byte changed. False if a set doesn't fit in room
static bool apply(uint8_t *d, uint16_t *len, uint32_t room, const codeplug_kv_op_t *o, bool *changed)
{
	uint32_t l = *len, at = 0;
	codeplug_kv_op_t set = *o;
	const codeplug_kv_op_t *op = &set;
	bool head = set.len != CODEPLUG_KV_REMOVE && (set.len & CODEPLUG_KV_HEAD) != 0;
	if (head) {
		set.len &= (uint16_t)~CODEPLUG_KV_HEAD;
	}
	while (at < l && get16(&d[at]) != op->key) {
		at += ENTRY_HDR + get16(&d[at + 2]);
	}
	if (op->len == CODEPLUG_KV_REMOVE) {
		while (at < l) {
			uint32_t next = at + ENTRY_HDR + get16(&d[at + 2]);
			if (get16(&d[at]) == op->key) {
				l = cut(d, l, at, next);
				*changed = true;
			} else {
				at = next;
			}
		}
	} else if (at < l) {
		uint16_t n = get16(&d[at + 2]);
		uint32_t next = at + ENTRY_HDR + n;
		if (head && n > op->len) {	// the fields this writer knows; the later ones stay
			if (op->len != 0 && memcmp(&d[at + ENTRY_HDR], op->value, op->len) != 0) {
				memcpy(&d[at + ENTRY_HDR], op->value, op->len);
				*changed = true;
			}
		} else if (n != op->len || (n != 0 && memcmp(&d[at + ENTRY_HDR], op->value, n) != 0)) {
			if (l - n + op->len > room) {
				return false;
			}
			memmove(&d[at + ENTRY_HDR + op->len], &d[next], l - next);
			put16(&d[at + 2], op->len);
			if (op->len != 0) {
				memcpy(&d[at + ENTRY_HDR], op->value, op->len);
			}
			l = l - n + op->len;
			*changed = true;
		}
	} else {
		if (l + ENTRY_HDR + op->len > room) {
			return false;
		}
		put16(&d[l], op->key);
		put16(&d[l + 2], op->len);
		if (op->len != 0) {
			memcpy(&d[l + ENTRY_HDR], op->value, op->len);
		}
		l += ENTRY_HDR + op->len;
		*changed = true;
	}
	// A secret set to all-zero key octets (the value a locked radio shows a cable) is never stored: the batch fails
	if (op->len != CODEPLUG_KV_REMOVE && codeplug_kv_hidden(op->key, &d[at + ENTRY_HDR], get16(&d[at + 2]))) {
		return false;
	}
	*len = (uint16_t)l;
	return true;
}

// Apply the ops to the area in b (a whole sector); with *changed, b is the new area: later entries of any key dropped
// (no reader sees them), the rest 0xFF, the header and CRC made. A sector that isn't a valid area starts a new one.
// False if an op doesn't fit or the area is a newer version
static bool edit(uint8_t *b, const codeplug_kv_op_t *ops, uint8_t n, bool *changed)
{
	uint16_t hdr = CODEPLUG_KV_HDR, len = 0;
	uint32_t crc;
	codeplug_kv_state_t s = codeplug_kv_check(b);
	if (s == CODEPLUG_KV_NEWER) {
		return false;	// a later firmware's area: never ours to rewrite
	}
	if (s == CODEPLUG_KV_VALID) {
		header(b, &hdr, &len, &crc);
	} else {
		memset(b, 0, CODEPLUG_KV_HDR);	// nothing in it could be read: start over
	}
	uint8_t *d = &b[hdr];
	uint32_t room = STORAGE_SECTOR - hdr;
	*changed = false;
	for (uint8_t i = 0; i < n; i++) {
		if (!apply(d, &len, room, &ops[i], changed)) {
			return false;
		}
	}
	if (!*changed) {
		return true;
	}
	for (uint32_t at = 0; at < len; ) {
		uint32_t next = at + ENTRY_HDR + get16(&d[at + 2]);
		uint16_t k = get16(&d[at]);
		if (seen(d, at, k)) {
			len = (uint16_t)cut(d, len, at, next);
		} else if (codeplug_kv_hidden(k, &d[at + ENTRY_HDR], get16(&d[at + 2]))) {
			// A secret stored with all-zero key octets (by a build from before 2026-11-28): no reader sees it, so no
			// remove finds it. It goes with this rewrite, and every later entry of its key with it, absent as well
			len = (uint16_t)cut(d, len, at, next);
			for (uint32_t x = at; x < len; ) {
				uint32_t nx = x + ENTRY_HDR + get16(&d[x + 2]);
				if (get16(&d[x]) == k) {
					len = (uint16_t)cut(d, len, x, nx);
				} else {
					x = nx;
				}
			}
		} else {
			at = next;
		}
	}
	memset(&d[len], 0xFF, room - len);	// erased, as the sector after the data
	put32(&b[0], CODEPLUG_KV_MAGIC);
	b[4] = CODEPLUG_KV_VERSION;
	b[5] = (uint8_t)hdr;
	put16(&b[6], len);
	put32(&b[8], storage_crc32(0, d, len));
	// bytes 12 up to hdr stay as found (spec 2.4: the continuation, a later version's header fields); a new area's are 0
	return true;
}

bool codeplug_kv_write(const codeplug_kv_op_t *ops, uint8_t n)
{
	uint32_t a;
	for (uint8_t i = 0; i < n; i++) {
		uint16_t len = ops[i].len != CODEPLUG_KV_REMOVE ? (uint16_t)(ops[i].len & ~CODEPLUG_KV_HEAD) : 0;
		if (ops[i].key == 0 || ops[i].key == 0xFFFFu || (len != 0 && ops[i].value == NULL)) {
			return false;
		}
	}
	if (!area_addr(&a)) {
		return false;
	}
	storage_lock();
	uint8_t *b = storage_buffer_acquire();
	bool changed = false;
	bool ok = b != NULL && board.flash->read(a, b, STORAGE_SECTOR) && edit(b, ops, n, &changed) &&
		  (!changed || storage_sector_write(a, b));
	if (b != NULL) {
		storage_buffer_release();
	}
	if (ok && changed) {
		kv_serial++;	// the radio core takes the new values when it sees it move: no codeplug reload
	}
	storage_unlock();
	return ok;
}

bool codeplug_kv_set(uint16_t key, const void *value, uint16_t len)
{
	codeplug_kv_op_t op = { key, len, value };
	return len != CODEPLUG_KV_REMOVE && codeplug_kv_write(&op, 1);
}

bool codeplug_kv_set_u32(uint16_t key, uint32_t value)
{
	uint8_t v[4];
	put32(v, value);
	return codeplug_kv_set(key, v, sizeof(v));
}

bool codeplug_kv_remove(uint16_t key)
{
	codeplug_kv_op_t op = { key, CODEPLUG_KV_REMOVE, NULL };
	return codeplug_kv_write(&op, 1);
}

#if CONFIG_ZEROIZE
bool codeplug_kv_remove_ranges(const uint16_t *lohi, uint8_t n)
{
	uint32_t a;
	if (!area_addr(&a)) {
		return true;
	}
	storage_lock();
	uint8_t *b = storage_buffer_acquire();
	bool erase = true;	// unless the area was read and is empty, or rewritten without the keys
	if (b != NULL && board.flash->read(a, b, STORAGE_SECTOR)) {
		codeplug_kv_state_t st = codeplug_kv_check(b);
		erase = st != CODEPLUG_KV_EMPTY;
		if (st == CODEPLUG_KV_VALID) {
			uint16_t hdr = 0, len = 0;
			uint32_t crc;
			header(b, &hdr, &len, &crc);
			uint8_t *d = &b[hdr];
			bool changed = false;
			for (uint32_t at = 0; at < len; ) {
				uint32_t next = at + ENTRY_HDR + get16(&d[at + 2]);
				uint16_t k = get16(&d[at]);
				bool drop = false;
				for (uint8_t i = 0; i < n; i++) {
					drop = drop || (k >= lohi[2u * i] && k <= lohi[2u * i + 1u]);
				}
				if (drop) {
					len = (uint16_t)cut(d, len, at, next);
					changed = true;
				} else {
					at = next;
				}
			}
			if (changed) {
				memset(&d[len], 0xFF, STORAGE_SECTOR - hdr - len);	// erased, as the sector after the data
				put16(&b[6], len);
				put32(&b[8], storage_crc32(0, d, len));
			}
			erase = changed && !storage_sector_write(a, b);
		}
	}
	if (b != NULL) {
		memset(b, 0, STORAGE_SECTOR);	// it held the keys
		storage_buffer_release();
	}
	// Not readable as ours (a damaged area, a later version, the buffer taken by a CPS session) or not rewritten: it
	// may hold keys all the same, and they go before the settings it held
	bool ok = !erase || storage_erase(a, STORAGE_SECTOR);
	kv_serial++;
	storage_unlock();
	return ok;
}
#endif
