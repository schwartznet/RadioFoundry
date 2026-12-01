// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Keys hidden while the key PIN is locked: what a codeplug read leaves out and a write keeps. Part of codeplug_kv.c, which #includes this file where the code stood, so it
// shares that file's statics; compiled on its own (the build compiles every .c here) it is empty
#ifdef CODEPLUG_KV_PART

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

#endif
