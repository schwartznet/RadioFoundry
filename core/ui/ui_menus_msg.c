// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// New message: whom to, then the composer (DMR SMS). Part of ui_menus.c, which #includes this file where the code stood,
// so it shares that file's static helpers; compiled on its own (the build compiles every .c here) it is empty
#ifdef UI_MENUS_PART

#if CONFIG_DMR && CONFIG_DMR_SMS
// ======================= New message: whom to, then the composer =======================
// Messages' first row: the last caller, the talk target or a contact (or a typed ID, as Share To). The composer opens
// in place of these screens, so BACK there returns to Messages

enum { MN_CALLER, MN_TALK, MN_CONTACT, MN_COUNT };

// Where PTT goes now on a DMR channel (false: none, or not a DMR channel)
static bool mn_talk_target(ui_target_t *t)
{
	const radio_view_t *v = ui_view();
	if (v->ch.mode != RADIO_MODE_DMR || v->dmr.target_id == 0)
		return false;
	memset(t, 0, sizeof *t);
	t->id = v->dmr.target_id;
	t->group = !v->dmr.target_private;
	strcpy(t->name, v->dmr.target_name);
	return true;
}

// The composer for t, in place of the pops screens above Messages. A channel that can't send text says why and stays
static void mn_compose(const ui_target_t *t, uint8_t pops)
{
	static char why[40];	// the toast keeps the pointer
	if (!data_ready(true, why, sizeof why))
		return;
	ui_target = *t;
	ui_filter_reset();	// the keys typed in To aren't for the screens under it
	while (pops-- > 0)
		ui_pop();
	ui_push(SCR_COMPOSE, 0);
}

static uint16_t mn_count(void) { return MN_COUNT; }

static void mn_item(uint16_t i, ui_item_t *it)
{
	static const tr_id_t names[] = { TRN(HUB_ROW_LAST_CALLER, "Last caller"),
		TRN(KEYFN_VALUE_TALK_TARGET, "Talk target"), TRN(MSG_ROW_CONTACT_OR_ID, "Contact or ID...") };
	str_copy(it->label, sizeof it->label, tr(names[i]));
	item_num(it, (uint16_t)(i + 1u));
	ui_target_t t;
	if (i == MN_CONTACT)
		return;
	if (!(i == MN_CALLER ? ui_caller_target(&t) : mn_talk_target(&t))) {
		it->flags |= UI_ITEM_DIM;
		return;
	}
	// Whom it goes to, the first that fits beside the label: "TG 42001 Ops North", then the talkgroup's number or the
	// person's name ("TG 42001", "Joe Smith"), then the number alone, else nothing
	char to[32];
	ui_sb_target(to, sizeof to, &t);
	sbuf_t b;
	sb_init(&b, it->value, sizeof it->value);
	sb_str(&b, TEXT_ALT_OPEN);
	sb_str(&b, to);
	sb_str(&b, TEXT_ALT_NEXT);
	if (t.group)
		sb_str(&b, "TG ");
	if (!t.group && t.name[0] != '\0')
		sb_str(&b, t.name);
	else
		sb_u32(&b, t.id, 1);
	sb_str(&b, TEXT_ALT_NEXT);
	sb_u32(&b, t.id, 1);
	sb_str(&b, TEXT_ALT_NEXT TEXT_ALT_CLOSE);
}

static void mn_select(uint16_t i, bool hold)
{
	(void)hold;
	ui_target_t t;
	if (i == MN_CONTACT)
		ui_push(SCR_MSG_TO, 0);
	else if (i == MN_CALLER && !ui_caller_target(&t))
		ui_toast(TR(EMPTY_NO_CALLS_HEARD, "No calls heard yet"));
	else if (i == MN_TALK && !mn_talk_target(&t))
		ui_toast(TR(TALK_WHY_DMR_CHANNELS_ONLY, "Talk target: DMR channels only"));
	else
		mn_compose(&t, 1);
}

static const ui_scr_def_t msg_new_screen = {
	.name = "message-new", .flags = SF_LIST | SF_NUMBERED | SF_FIELD, .prefix = TRN(MSG_TITLE_NEW, "New Message"),
	.hint = TRN(HINT_1_3_PICK_BACK, "1-3 pick  Back"),
	.count = mn_count, .item = mn_item, .select = mn_select,
};

// To: a To list (to_target); OK opens the composer for the one picked
static void mn_to_select(uint16_t i, bool hold)
{
	(void)hold;
	ui_target_t t;
	if (to_target(i, &t))
		mn_compose(&t, 2);
}

static const ui_scr_def_t msg_to_screen = {
	.name = "message-to", .flags = SF_LIST | SF_FILTER, .prefix = TRN(MSG_TITLE_NEW, "New Message"),
	.hint = TRN(MSG_HINT_TO, TEXT_ALT_OPEN "0-9 find or ID  OK pick  Back"
		TEXT_ALT_NEXT "0-9 find or ID  OK pick" TEXT_ALT_CLOSE),
	.empty = TRN(SHARE_EMPTY_TYPE_AN_ID, "No contacts: type an ID"),
	.count = ui_filter_count, .item = to_item, .select = mn_to_select, .filter = &to_filter,
};
#endif

#endif
