// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's record (core/settings/settings_fork.c, docs/spec/settings-fork.md): the fork's fields as a record of their
// own, and the one-time migration from the layout before it (settings_t stored whole, the fork's fields at bytes
// 412..635). Included by settingsTest.c after settingsTest_fork.h; not a header of its own

// A settings_t whose every field differs from the defaults: upstream's and the fork's
static void fork_sample(settings_t *s, uint8_t seed)
{
	settings_defaults(s);
	uint8_t *p = (uint8_t *)s;
	for (size_t i = 0; i < sizeof(*s); i++) {
		p[i] = (uint8_t)(seed + i * 13u + (i >> 7));
	}
	s->power_levels = board.power_count;	// (a record of another level count has its levels reset at load)
	s->otar_net.net_id = 0x0E95;
	s->otar_msgnum = 4242;
	s->kp_flags = SETTINGS_KP_SET;
	s->kp_salt = 0x5A5A1234u;
	s->zz_flags = SETTINGS_ZZ_SET;
	s->otar_msched = OTAR_SCHED_HOURS | 1u;
	s->otar_msched_at[2] = 0x77;
	// Appended after the old layout's 224 bytes: no set of that layout held them (its migration reads them as 0)
	s->tx_ext = 0;
	memset(s->tx_ext_reserved, 0, sizeof s->tx_ext_reserved);
	memset(s->otar_xp_touch, 0, sizeof s->otar_xp_touch);
	s->otar_xp_mflags = 0;
	memset(s->otar_xp_nc, 0, sizeof s->otar_xp_nc);
	s->otar_xp_reserved = 0;
}

// The newest record of the ring in force: page field and payload length of slot (sector, slot)
static uint16_t slot_n(unsigned sector, unsigned slot)
{
	const uint8_t *r = &sim_flash_data[map.settings_addr + sector * STORAGE_SECTOR + slot * 256u];
	return (uint16_t)(r[10] | (r[11] << 8));
}

static void test_settings_fork_record(void)
{
	settings_t old, s, d;
	settings_stats_t st;

	CHECK(SETTINGS_UP_BYTES == 412 && SETTINGS_FORK_BYTES == 296);
	CHECK(SETTINGS_UP_PAGES == 2 && SETTINGS_FORK_PAGES == 2);

	// 1. A save: the fork's record first, its last page first (page 9 with the last 64 bytes, then page 8 with the
	// first 232, each after its set's page 0 number), then upstream's two pages as upstream writes them (236 and 176
	// bytes), page 0 last
	sim_flash_create(FLASH_SIZE, &map);
	boot();
	fork_sample(&old, 3);
	old.tx_ext = 1;
	old.otar_xp_touch[2] = 0x5C;	// key expiry's fields, in page 9 from the last net control's entry back
	old.otar_xp_nc[SETTINGS_XP_N - 1u][6] = SETTINGS_XP_HELD;
	*settings_begin() = old;
	settings_end(0);
	CHECK(settings_flush());
	settings_get_stats(&st);
	unsigned at = st.slot;	// page 0
	CHECK((slot_field(st.sector, at - 3u) >> SETTINGS_PAGE_SHIFT) == SETTINGS_FORK_PAGE0 + 1u &&
	      slot_n(st.sector, at - 3u) == 4u + 64u);
	CHECK((slot_field(st.sector, at - 2u) >> SETTINGS_PAGE_SHIFT) == SETTINGS_FORK_PAGE0 &&
	      slot_n(st.sector, at - 2u) == 4u + 232u);
	CHECK((slot_field(st.sector, at - 1u) >> SETTINGS_PAGE_SHIFT) == 1 && slot_n(st.sector, at - 1u) == 176);
	CHECK((slot_field(st.sector, at) >> SETTINGS_PAGE_SHIFT) == 0 && slot_n(st.sector, at) == 236);
	const uint8_t *fr = &sim_flash_data[map.settings_addr + st.sector * STORAGE_SECTOR + (at - 2u) * 256u];
	CHECK((uint32_t)(fr[12] | (fr[13] << 8) | (fr[14] << 16) | ((uint32_t)fr[15] << 24)) == st.seq);
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && settings_fork_migrated() == 0 && memcmp(&s, &old, sizeof s) == 0);

	// 2. The migration: a set saved before the fork's record (tagged, settings_t whole: today's bench radios) is read
	// whole, every field where it was, and saved again in the new form at the first poll; once
	sim_flash_create(FLASH_SIZE, &map);
	fork_sample(&old, 7);
	put_set_old(2, 4, 50, SETTINGS_LAYOUT_TAGGED, &old, sizeof old);
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && settings_fork_migrated() == 2 && !st.dirty);
	CHECK(memcmp(&s, &old, sizeof s) == 0);
	CHECK(s.otar_net.net_id == 0x0E95 && s.otar_msgnum == 4242 && s.kp_salt == 0x5A5A1234u &&
	      s.otar_msched == (OTAR_SCHED_HOURS | 1u) && s.otar_msched_at[2] == 0x77);
	uint32_t u0 = sim_flash_units();
	settings_poll(0);
	settings_get_stats(&st);
	CHECK(st.saves == 1 && sim_flash_units() > u0 && slot_n(st.sector, st.slot - 1u) == 176);
	u0 = sim_flash_units();
	settings_poll(100);
	CHECK(sim_flash_units() == u0);		// once
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && settings_fork_migrated() == 0 && memcmp(&s, &old, sizeof s) == 0);
	settings_poll(0);
	CHECK(sim_flash_units() == u0);		// nothing more to save

	// 3. A radio that never had the fork's fields: upstream's settings (412 bytes, no tag) keep every upstream field;
	// the fork's are the defaults, and stay so after the save
	sim_flash_create(FLASH_SIZE, &map);
	fork_sample(&old, 11);
	put_set_old(0, 0, 20, SETTINGS_LAYOUT, &old, SETTINGS_UP_BYTES);
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	settings_defaults(&d);
	CHECK(st.load == SETTINGS_LOADED && st.untagged_read && settings_fork_migrated() == 3);
	CHECK(memcmp(&s, &old, SETTINGS_UP_BYTES) == 0);
	CHECK(memcmp((uint8_t *)&s + SETTINGS_UP_BYTES, (uint8_t *)&d + SETTINGS_UP_BYTES, SETTINGS_FORK_BYTES) == 0);
	CHECK(s.otar_wipe == 1 && s.kp_flags == 0 && s.otar_net.net_id == 0);
	settings_poll(0);
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && !st.untagged_read && settings_fork_migrated() == 0);
	CHECK(memcmp(&s, &old, SETTINGS_UP_BYTES) == 0 &&
	      memcmp((uint8_t *)&s + SETTINGS_UP_BYTES, (uint8_t *)&d + SETTINGS_UP_BYTES, SETTINGS_FORK_BYTES) == 0);

	// 4. A tagged set of the old layout whose page 2 is gone (another firmware's erase): the 60 bytes page 1 held
	// come back, the rest are the defaults, and the set says it wasn't whole
	sim_flash_create(FLASH_SIZE, &map);
	fork_sample(&old, 5);
	put_set_old(1, 0, 30, SETTINGS_LAYOUT_TAGGED, &old, sizeof old);
	memset(&sim_flash_data[map.settings_addr + STORAGE_SECTOR], 0xFF, 256);	// page 2's slot erased
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	settings_defaults(&d);
	CHECK(st.load == SETTINGS_UPGRADED && settings_fork_migrated() == 1);
	CHECK(memcmp(&s, &old, SETTINGS_UP_BYTES + 60u) == 0);
	CHECK(memcmp((uint8_t *)&s + SETTINGS_UP_BYTES + 60u, (uint8_t *)&d + SETTINGS_UP_BYTES + 60u,
		     SETTINGS_FORK_BYTES - 60u) == 0);

	// 5. A fork record that doesn't name the page 0 in force (its save was cut before page 0) is never read: the set
	// in force is the older one, all of it
	sim_flash_create(FLASH_SIZE, &map);
	boot();
	fork_sample(&old, 9);
	*settings_begin() = old;
	settings_end(0);
	CHECK(settings_flush());
	fork_sample(&s, 21);
	*settings_begin() = s;
	settings_end(0);
	sim_flash_cut_after(300);		// the fork's record (248 units) goes in, page 1 is torn
	CHECK(!settings_flush());
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	CHECK(st.load == SETTINGS_LOADED && memcmp(&s, &old, sizeof s) == 0);

	// 6. A power cut anywhere in the migration's save: the radio comes back with every field, read from the old
	// layout (the save didn't finish) or from the new (it did), never a mix
	fork_sample(&old, 13);
	sim_flash_create(FLASH_SIZE, &map);
	put_set_old(3, 0, 70, SETTINGS_LAYOUT_TAGGED, &old, sizeof old);
	boot();
	u0 = sim_flash_units();
	settings_poll(0);
	uint32_t total = sim_flash_units() - u0;
	CHECK(total >= 3u * 200u);
	unsigned olds = 0, news = 0;
	for (uint32_t cut = 1; cut <= total; cut += cut < 20 || total - cut < 20 ? 1u : 7u) {
		sim_flash_create(FLASH_SIZE, &map);
		put_set_old(3, 0, 70, SETTINGS_LAYOUT_TAGGED, &old, sizeof old);
		boot();
		sim_flash_cut_after(cut);
		settings_poll(0);
		boot();
		settings_read(&s);
		uint8_t how = settings_fork_migrated();
		if (memcmp(&s, &old, sizeof s) != 0) {
			printf("FAIL settings fork record: cut after %u of %u units: the fields changed\n", cut, total);
			failures++;
		}
		olds += how == 2;
		news += how == 0;
	}
	CHECK(olds > 0 && news > 0);
	CHECK(sim_flash_violations() == 0);

	// 7. A set saved by a firmware whose fork record was one page (before key expiry's fields): its page 8 is read,
	// the fields page 9 holds now are the defaults, and the set says it wasn't whole. Page 9's slot erased stands in
	// for that firmware's save
	sim_flash_create(FLASH_SIZE, &map);
	boot();
	fork_sample(&old, 17);
	old.otar_xp_touch[0] = 0x31;
	old.otar_xp_nc[0][0] = 0x42;
	*settings_begin() = old;
	settings_end(0);
	CHECK(settings_flush());
	settings_get_stats(&st);
	memset(&sim_flash_data[map.settings_addr + st.sector * STORAGE_SECTOR + (st.slot - 3u) * 256u], 0xFF, 256);
	boot();
	settings_read(&s);
	settings_get_stats(&st);
	settings_defaults(&d);
	const size_t p9 = SETTINGS_UP_BYTES + SETTINGS_FORK_CHUNK;
	CHECK(st.load == SETTINGS_UPGRADED && settings_fork_migrated() == 0);
	CHECK(memcmp(&s, &old, p9) == 0 && memcmp((uint8_t *)&s + p9, (uint8_t *)&d + p9, sizeof s - p9) == 0);
	CHECK(s.otar_net.net_id == 0x0E95 && s.otar_xp_mflags == 0 && s.otar_xp_nc[SETTINGS_XP_N - 1u][6] == 0);
}
