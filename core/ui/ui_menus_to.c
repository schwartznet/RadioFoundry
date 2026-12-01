// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The To list a new message and Share To pick from (zone share, DMR SMS). Part of ui_menus.c, which #includes this file where the code stood,
// so it shares that file's static helpers; compiled on its own (the build compiles every .c here) it is empty
#ifdef UI_MENUS_PART

#if CONFIG_ZONE_SHARE || CONFIG_DMR_SMS
// A To list (Share To, a new message's To): the codeplug's contacts, private or group (type to find, as Contacts).
// Digits that make an ID add two rows after them, the ID as a private call and as a talkgroup, so a station that isn't
// a contact can be picked
#define TO_TYPED	CODEPLUG_CONTACTS_MAX	// raw rows past the contacts: the typed ID, private then talkgroup

// The digits typed as an ID, 0 when they aren't one (letters typed by name match the contacts only)
static uint32_t to_typed_id(void)
{
	const char *k = ui_filter_text();
	uint32_t id = 0;
	for (; *k; k++) {
		if (id > 1677721u)
			return 0;
		id = id * 10u + (uint32_t)(*k - '0');
	}
	return id <= 0xFFFFFEu ? id : 0;
}

static uint16_t to_raw_count(void) { return TO_TYPED + 2u; }

static bool to_raw_label(uint16_t raw, char *buf, uint8_t len)
{
	if (raw < TO_TYPED)
		return contacts_raw_label(raw, buf, len);
	uint32_t id = to_typed_id();
	if (id == 0 || (raw == TO_TYPED && id > CODEPLUG_DMR_ID_MAX))
		return false;
	strncpy(buf, ui_filter_text(), len - 1u);	// matches the keys typed
	buf[len - 1u] = 0;
	return true;
}

static void to_raw_each(ui_raw_fn fn, void *ctx, bool labels)
{
	(void)labels;
	if (!contacts_rows(0, fn, ctx, true))
		return;
	char label[40];
	for (uint16_t raw = TO_TYPED; raw < to_raw_count(); raw++) {
		if (!fn(raw, to_raw_label(raw, label, sizeof label) ? label : NULL, ctx))
			return;
	}
}

static const ui_filter_def_t to_filter = { .raw_count = to_raw_count, .raw_label = to_raw_label,
	.raw_each = to_raw_each };

static bool to_target(uint16_t i, ui_target_t *t)
{
	if (i >= ui_filter_count())
		return false;
	uint16_t raw = ui_filter_raw(i);
	if (raw < TO_TYPED)
		return contacts_target(i, t);
	memset(t, 0, sizeof *t);
	t->id = to_typed_id();
	t->group = raw != TO_TYPED;
	return t->id != 0;
}

static void to_item(uint16_t i, ui_item_t *it)
{
	ui_target_t t;
	if (ui_filter_raw(i) < TO_TYPED) {
		contacts_item(i, it);
		return;
	}
	if (!to_target(i, &t))
		return;
	sbuf_t b;
	sb_init(&b, it->label, sizeof it->label);
	sb_str(&b, t.group ? "TG " : TR(SHARE_ROW_PRIVATE_ID, "Private ID "));
	sb_u32(&b, t.id, 1);
	str_copy(it->value, sizeof it->value,
		TR(CHIP_NOT_SAVED, TEXT_ALT_OPEN "Not saved" TEXT_ALT_NEXT TEXT_ALT_CLOSE));
}
#endif

#endif
