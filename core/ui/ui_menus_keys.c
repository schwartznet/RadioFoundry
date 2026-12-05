// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Stored keys, key fill, group key fill and Generate a key. Part of ui_menus.c, which #includes this file where the code stood,
// so it shares that file's static helpers; compiled on its own (the build compiles every .c here) it is empty
#ifdef UI_MENUS_PART

#if KEY_STORE
// ======================= Settings > Privacy > Keys =======================
// Every stored key (codeplug/key_store.h): a privacy slot by its number and scheme, a traffic key by its name, else its
// system's name and key ID; the value is the key check value (docs/spec/key-check.md), never the key. OK opens the
// key's details (key-check.md 6); from Tools > Keys > Send a key (arg KEYS_SEND) it sends the key, as it always did
#define KEYS_SEND	1u

static uint16_t keys_count(void) { return ui_svc_keys_count(); }

// Entry e's label without a name: "Privacy 1 8-bit", "<system> #<key ID>"
static void keys_label(const key_entry_t *e, char *out, size_t cap)
{
	sbuf_t b;
	sb_init(&b, out, cap);
	if (e->cls == KCV_CLASS_PRIVACY) {
		sb_str(&b, TR(KEYS_LABEL_PRIVACY, "Privacy"));
		sb_chr(&b, ' ');
		sb_u32(&b, e->slot, 1);
#if CONFIG_DMR && CONFIG_DMR_PRIVACY
		// The type by its short name: the Key type setting's names carry the key range, too wide beside the
		// check value (index = the privacy type, as n_ptype)
		static const tr_id_t types[] = { TR_NONE, TRN(KEYS_TYPE_8_BIT, "8-bit"), TRN(KEYS_TYPE_16_BIT, "16-bit") };
		if (e->type < sizeof types / sizeof types[0] && types[e->type] != TR_NONE) {
			sb_chr(&b, ' ');
			sb_str(&b, tr(types[e->type]));
		}
#endif
	} else {
		sb_str(&b, e->name[0] ? e->name : codeplug_systype_name(e->type));
		sb_str(&b, " #");
		sb_u32(&b, e->key_id, 1);
	}
}

static void keys_check(const key_entry_t *e, char *out, size_t cap)
{
	if (e->kcv_ok)
		kcv_text(e->kcv, out);
	else
		str_copy(out, cap, "-");
}

static void keys_item(uint16_t i, ui_item_t *it)
{
	key_entry_t e;
	if (!ui_svc_key(i, &e))
		return;
	// Its name, read straight into the label (the page's names came with the page: no flash read, no buffer more on
	// the list's stack), else the label it has without one
	ui_svc_key_name(i, it->label);
	if (it->label[0] == 0)
		keys_label(&e, it->label, sizeof it->label);
	keys_check(&e, it->value, sizeof it->value);
}

#if CONFIG_OTAR
// Erase a traffic key (otar.md 39): a held OK on its row asks, a held OK says yes. For an old net key OTAR stored before
// its keys were marked as OTAR's, which nothing tells from a key loaded by hand: the user knows which are theirs. Not a
// key a keyset names. Its details' Zeroize key row asks the same
static key_entry_t keys_del;	// record 0: no question
static bool keys_del_named;	// keys_del.name is the key's own name (key_name.h), not its system's
static int otar_ask_key(const input_event_t *ev, bool hard);
static const char *otar_ask_hint(bool hard);

static bool keys_in_use;	// OK held on a key a keyset names: refused, said on the screen until the next key
static bool keys_erased;	// the last question's yes was posted (the details screen leaves on it)

static const char *keys_body(void)
{
	if (keys_in_use)
		return TR(KEYS_WHY_IN_USE, "Key in use");
	if (keys_del.record == 0)
		return NULL;
	sbuf_t b;
	sb_init(&b, id_body, sizeof id_body);
	sb_str(&b, TR(KEYS_ASK_ERASE, "Zeroize "));
	sb_str(&b, keys_del.name);
	if (!keys_del_named) {
		sb_str(&b, " #");
		sb_u32(&b, keys_del.key_id, 1);
	}
	sb_str(&b, TR(NET_ASK_CO_END, "?"));
	return id_body;
}

static void keys_enter(void)
{
	keys_del.record = 0;	// no question nor refusal left from an earlier visit
	keys_in_use = false;
	keys_erased = false;
}

static bool keys_key(const input_event_t *ev)
{
	if (keys_in_use && (ev->gesture == GESTURE_PRESS || ev->action == ACT_ENC_STEP)) {
		keys_in_use = false;	// read: the key acts as it would
		ui_dirty();
	}
	if (keys_del.record == 0)
		return false;
	int yes = otar_ask_key(ev, true);
	if (yes >= 0) {
		if (yes) {
			keys_erased = ui_svc_key_erase(keys_del.record);
			ui_toast(keys_erased ? TR(KEYS_ERASED, "Key zeroized") : TR(TOAST_BUSY_SAVING, "Busy saving: try again"));
		}
		keys_del.record = 0;
		ui_dirty();
	}
	return true;
}

// Stored key i asked about: a traffic key no keyset names. One a keyset names is refused and said so
static void keys_ask_erase(uint16_t i)
{
	const radio_otar_view_t *o = &ui_view()->otar;
	keys_in_use = false;
	keys_del_named = false;
	if (!ui_svc_key(i, &keys_del) || keys_del.cls != KCV_CLASS_TRAFFIC) {
		keys_del.record = 0;
	} else if (o->on && keys_del.system == o->system &&
		   ((o->has_kid && keys_del.key_id == o->kid) || (o->has_next && keys_del.key_id == o->next_kid) ||
		    (o->has_prev && keys_del.key_id == o->prev_kid))) {
		// Refused, and said twice: a toast, and the body until the next key (on the bench nothing was seen)
		ui_toast(TR(KEYS_WHY_IN_USE, "Key in use"));
		keys_in_use = true;
		keys_del.record = 0;
	} else {
		// asked by the key's own name when it has one ("Zeroize TEST?"): the list's name, copied once
		char nm[UI_KEY_NAME_MAX];
		ui_svc_key_name(i, nm);
		if (nm[0] != 0) {
			str_copy(keys_del.name, sizeof keys_del.name, nm);
			keys_del_named = true;
		}
	}
	ui_dirty();
}
#endif

static const char *keys_hint(void)
{
#if CONFIG_OTAR
	if (keys_del.record != 0)
		return otar_ask_hint(true);
#endif
#if CONFIG_KEY_FILL
	if (ui_frame()->arg == KEYS_SEND)
		return TR(HINT_OK_SEND_BACK, "OK send  Back");
#endif
	return TR(HINT_OK_PICK_BACK, "OK pick  Back");
}

// Send stored key i: Send this key (to which radio), or said why it can't go
static void keys_send(uint16_t i)
{
#if CONFIG_KEY_FILL
	key_entry_t e;
	if (!ui_svc_key(i, &e))
		return;
	if (e.len < 1 || e.len > KEY_STORE_MAX_LEN) {
		ui_toast(TR(KF_WHY_KEY_TOO_LONG, "This key is too long to send"));
		return;
	}
	ui_push(SCR_KEY_SEND, i);	// Send this key: to which radio
#else
	(void)i;
#endif
}

static void keys_select(uint16_t i, bool hold)
{
#if CONFIG_OTAR
	if (hold) {
		keys_ask_erase(i);
		return;
	}
#endif
	(void)hold;
#if CONFIG_KEY_FILL
	if (ui_frame()->arg == KEYS_SEND) {
		keys_send(i);
		return;
	}
#endif
	ui_push(SCR_KEY_DETAIL, i);
}

static const ui_scr_def_t keys_screen = {
	.name = "keys", .prefix = TRN(SET_LABEL_PRIVACY_KEYS, "Stored keys"),
	.flags = SF_LIST | SF_HINT_FN, .hint_fn = keys_hint,
#if CONFIG_OTAR
	.body = keys_body, .key = keys_key, .enter = keys_enter,
#endif
	.empty = TRN(KEYS_EMPTY, "No keys stored"),
	.count = keys_count, .item = keys_item, .select = keys_select,
};

// ======================= Key details (docs/spec/key-check.md 6) =======================
// One stored key (arg: its index in Stored keys): its name, type, system, key ID and check value, never its octets;
// Send key and Zeroize key as the list's OK and held OK were. A traffic key's name is the user's (key_name.h)
enum { KD_NAME, KD_TYPE, KD_SYSTEM, KD_KEY_ID, KD_CHECK, KD_SEND, KD_ZEROIZE, KD_ROWS };

// A key's type in plain words: the scheme, not the system type's short name
static const char *key_type_name(const key_entry_t *e)
{
	tr_id_t t = TR_NONE;
	if (e->cls == KCV_CLASS_PRIVACY) {
		// dmrPrivacyType_t: Motorola (8-bit), Anytone (16-bit), Kenwood
		static const tr_id_t priv[] = { TR_NONE, TRN(KD_TYPE_BP8, "Basic privacy 8-bit"),
						TRN(KD_TYPE_BP16, "Basic privacy 16-bit"), TRN(KD_TYPE_KW_SCR, "Kenwood SCR") };
		t = e->type < sizeof priv / sizeof priv[0] ? priv[e->type] : TR_NONE;
		return t != TR_NONE ? tr(t) : "?";
	}
	switch (e->type) {
	case CODEPLUG_SYSTYPE_DMR_AES:	// the PI header's algorithm IDs (dmr-voice.md 5)
		t = e->alg == 0x25 ? TRN(KD_TYPE_AES256, "AES-256") : e->alg == 0x24 ? TRN(KD_TYPE_AES128, "AES-128") :
		    e->alg == 0x21 ? TRN(KD_TYPE_ARC4, "ARC4") : TR_NONE;
		break;
	case CODEPLUG_SYSTYPE_DMR_KW_SCR:	// dmrPrivacyType_t (channel-modes.md 4)
		t = e->alg == 1 ? TRN(KD_TYPE_MOTO_BP, "Motorola BP") : e->alg == 2 ? TRN(KD_TYPE_ANY_BP, "Anytone BP") :
		    e->alg == 3 ? TRN(KD_TYPE_KW_SCR, "Kenwood SCR") : TR_NONE;
		break;
	case CODEPLUG_SYSTYPE_P25:	// p25_codeplug.h's P25_CP_ALG_*
		t = e->alg == 0x84 ? TRN(KD_TYPE_AES256, "AES-256") : e->alg == 0xAA ? TRN(KD_TYPE_ADP, "ADP") : TR_NONE;
		break;
	case CODEPLUG_SYSTYPE_NXDN:	// nxdn-codeplug.md: algorithm 1
		t = e->alg == 1 ? TRN(KD_TYPE_NXDN_SCR, "Scrambler") : TR_NONE;
		break;
	default:
		break;
	}
	return t != TR_NONE ? tr(t) : codeplug_systype_name(e->type);
}

// Details row at, by the key's class and the build: a privacy slot has no system, key ID or zeroize of its own
// (Zeroize all erases it); KD_ROWS past the last
static uint8_t kd_row(const key_entry_t *e, uint16_t at)
{
	for (uint8_t r = 0; r < KD_ROWS; r++) {
		bool shown = !(r == KD_SEND && !CONFIG_KEY_FILL) && !(r == KD_ZEROIZE && !CONFIG_OTAR) &&
			     !(e->cls != KCV_CLASS_TRAFFIC && (r == KD_SYSTEM || r == KD_KEY_ID || r == KD_ZEROIZE));
		if (shown && at-- == 0)
			return r;
	}
	return KD_ROWS;
}

static uint16_t kd_count(void)
{
	key_entry_t e;
	uint16_t n = 0;
	if (ui_svc_key(ui_frame()->arg, &e))
		while (kd_row(&e, n) != KD_ROWS)
			n++;
	return n;
}

static void kd_item(uint16_t i, ui_item_t *it)
{
	static const tr_id_t labels[KD_ROWS] = {
		TRN(KD_LABEL_NAME, "Name"), TRN(KD_LABEL_TYPE, "Type"), TRN(KD_LABEL_SYSTEM, "System"),
		TRN(KD_LABEL_KEY_ID, "Key ID"), TRN(KD_LABEL_CHECK, "Check"), TRN(KD_ROW_SEND, "Send key"),
		TRN(KD_ROW_ZEROIZE, "Zeroize key"),
	};
	key_entry_t e;
	uint16_t at = ui_frame()->arg;
	if (!ui_svc_key(at, &e))
		return;
	uint8_t r = kd_row(&e, i);
	if (r == KD_ROWS)
		return;
	str_copy(it->label, sizeof it->label, tr(labels[r]));
	sbuf_t b;
	switch (r) {
	case KD_NAME:
		ui_svc_key_name(at, it->value);
		if (it->value[0] == 0)
			keys_label(&e, it->value, sizeof it->value);
		break;
	case KD_TYPE: str_copy(it->value, sizeof it->value, key_type_name(&e)); break;
	case KD_SYSTEM: str_copy(it->value, sizeof it->value, e.name[0] ? e.name : codeplug_systype_name(e.type)); break;
	case KD_KEY_ID:
		sb_init(&b, it->value, sizeof it->value);
		sb_u32(&b, e.key_id, 1);
		break;
	case KD_CHECK: keys_check(&e, it->value, sizeof it->value); break;
	default: break;
	}
}

#if CONFIG_CHANNEL_EDIT
// Name: the text screen, its name to start from (empty while it has none: a name is typed, not the label's characters
// deleted first); OK stores it, an empty one removes it
static char kd_name_buf[UI_KEY_NAME_MAX];
static struct {
	uint8_t system, alg;
	uint16_t key_id;
} kd_slot;	// the key slot named, as the list may change while it is typed

static void kd_name_done(void)
{
	// A space typed first or last (the 0 key's first character) isn't kept
	char *p = kd_name_buf;
	while (*p == ' ')
		p++;
	size_t n = strlen(p);
	while (n > 0 && p[n - 1] == ' ')
		n--;
	memmove(kd_name_buf, p, n);
	kd_name_buf[n] = 0;
	uint8_t res = ui_svc_key_name_set(kd_slot.system, kd_slot.alg, kd_slot.key_id, kd_name_buf);
	ui_toast(res == UI_KN_OK ? (n != 0 ? TR(KD_NAME_SAVED, "Name saved") : TR(KD_NAME_CLEARED, "Name cleared")) :
		 res == UI_KN_BAD ? TR(NM_NAME_BAD, "Letters, digits, space only") :
		 res == UI_KN_FULL ? TR(KD_NAME_FULL, "No room for more names") :
		 TR(TOAST_BUSY_SAVING, "Busy saving: try again"));
}
#endif

static void kd_select(uint16_t i, bool hold)
{
	key_entry_t e;
	uint16_t at = ui_frame()->arg;
	if (!ui_svc_key(at, &e))
		return;
	switch (kd_row(&e, i)) {
	case KD_NAME:
		if (e.cls != KCV_CLASS_TRAFFIC) {
			ui_toast(TR(KD_WHY_NO_NAME, "Only traffic keys take a name"));
			break;
		}
#if CONFIG_CHANNEL_EDIT
		kd_slot.system = e.system;
		kd_slot.alg = e.alg;
		kd_slot.key_id = e.key_id;
		ui_svc_key_name(at, kd_name_buf);
		text_open(kd_name_buf, UI_KEY_NAME_MAX - 1u, SCR_TEXT);
		text_done = kd_name_done;
#endif
		break;
	case KD_CHECK:
		ui_toast(TR(SET_TOAST_KEY_CHECK_COMPARE, "Radios that show the same check value hold the same key"));
		break;
	case KD_SEND: keys_send(at); break;
#if CONFIG_OTAR
	case KD_ZEROIZE: keys_ask_erase(at); break;	// OK or OK held asks; a held OK says yes
#endif
	default: break;
	}
	(void)hold;
}

#if CONFIG_OTAR
static bool kd_key(const input_event_t *ev)
{
	bool used = keys_key(ev);
	if (keys_erased) {
		keys_erased = false;
		ui_pop();	// the key is gone: back to where it was picked
	}
	return used;
}
#endif

static const char *kd_hint(void)
{
#if CONFIG_OTAR
	if (keys_del.record != 0)
		return otar_ask_hint(true);
#endif
	return TR(HINT_OK_PICK_BACK, "OK pick  Back");
}

static const ui_scr_def_t key_detail_screen = {
	.name = "key-detail", .prefix = TRN(KD_TITLE, "Key details"),
	.flags = SF_LIST | SF_HINT_FN, .hint_fn = kd_hint,
#if CONFIG_OTAR
	.body = keys_body, .key = kd_key, .enter = keys_enter,
#endif
	.empty = TRN(KD_GONE, "Key not found"),
	.count = kd_count, .item = kd_item, .select = kd_select,
};

#if CONFIG_KEY_FILL
// ======================= Send this key (key fill, docs/spec/key-fill.md 9) =======================
// The key from Stored keys (arg: its index) and its check value; digits type the receiver's DMR ID, OK starts the
// session. BACK takes the last digit back, and with none typed leaves

static uint32_t kf_to;		// the receiver's ID typed
static uint8_t kf_to_len;

// With group key fill a second row: Send to group, the channel's talkgroup (group-key-fill.md 7)
static uint16_t ksend_count(void) { return CONFIG_GROUP_KEY_FILL ? 2 : 1; }

static void ksend_item(uint16_t i, ui_item_t *it)
{
#if CONFIG_GROUP_KEY_FILL
	if (i == 1) {
		str_copy(it->label, sizeof it->label, TR(GK_LABEL_SEND_GROUP, "Send to group"));
		return;
	}
#endif
	(void)i;
	str_copy(it->label, sizeof it->label, TR(KF_LABEL_TO_ID, "To ID"));
	sbuf_t b;
	sb_init(&b, it->value, sizeof it->value);
	if (kf_to_len > 0)
		sb_u32(&b, kf_to, 1);
	sb_chr(&b, '_');
	it->flags |= UI_ITEM_EDIT;
}

static const char *ksend_body(void)
{
	ui_item_t it;
	memset(&it, 0, sizeof it);
	keys_item(ui_frame()->arg, &it);
	sbuf_t b;
	sb_init(&b, id_body, sizeof id_body);
	sb_str(&b, it.label);
	sb_chr(&b, '\n');
	sb_str(&b, TR(KF_BODY_CHECK, "Check "));
	sb_str(&b, it.value);
	return id_body;
}

static void ksend_select(uint16_t i, bool hold)
{
	(void)hold;
#if CONFIG_GROUP_KEY_FILL
	if (i == 1) {
		ui_gk_open(ui_frame()->arg);
		return;
	}
#endif
	(void)i;
	if (kf_to_len == 0) {
		ui_toast(TR(KF_TOAST_TYPE_ID, "Type the other radio's DMR ID"));
		return;
	}
	ui_kf_open(ui_frame()->arg, kf_to);
}

static bool ksend_key(const input_event_t *ev)
{
	bool press = ev->gesture == GESTURE_PRESS || ev->gesture == GESTURE_LONG;
	if (ev->action >= ACT_DIGIT_0 && ev->action <= ACT_DIGIT_9 && press) {
		uint32_t v = kf_to * 10u + (uint32_t)(ev->action - ACT_DIGIT_0);
		if (v > CODEPLUG_DMR_ID_MAX) {
			ui_toast(TR(TOAST_ID_MAX_PRIVATE, "IDs go up to 16776415"));
			return true;
		}
		kf_to = v;
		kf_to_len++;
		ui_dirty();
		return true;
	}
	if (ev->action == ACT_BACK && ev->gesture == GESTURE_PRESS && kf_to_len > 0) {
		kf_to_len--;
		kf_to /= 10u;
		ui_dirty();
		return true;
	}
	return false;
}

static void ksend_enter(void)
{
	kf_to = 0;
	kf_to_len = 0;
}

static const ui_scr_def_t key_send_screen = {
	.name = "key-send", .flags = SF_LIST, .prefix = TRN(KF_TITLE_SEND, "Send this key"),
	.hint = TRN(HINT_ID_OK_SEND_BACK, "0-9 ID  OK send  Back"),
	.count = ksend_count, .item = ksend_item, .select = ksend_select, .body = ksend_body, .key = ksend_key,
	.enter = ksend_enter,
};
#endif
#endif

#if CONFIG_KEY_FILL
// ======================= Tools > Keys (docs/spec/key-fill.md 9) =======================
// Key fill, rekey and the net are operations, not preferences, so they live under Tools (information-architecture.md P1); the key's
// setup (Key type, Key, Key check, Stored keys) stays in Settings > Privacy. 1 waits for a key, 2 lists the stored
// keys, where OK on one sends it (to a radio, or with group key fill to the channel's talkgroup); 3 waits for a group
// key (group-key-fill.md 7); 4 makes a new key from the randomness pool (group-key-fill.md 8); 5 the net's keysets
// (otar.md 8), Rekey; 6 the net: joining it, its members (otar.md 6)
enum { KFM_RECEIVE, KFM_SEND, KFM_GROUP, KFM_GENERATE, KFM_NET_KEYS, KFM_NET, KFM_NET_LOG, KFM_NET_POS, KFM_NEW_PAIR, KFM_COUNT };	// 7: otar.md 50, 8: 53, 9: 56

static uint16_t kfm_count(void) { return CONFIG_GROUP_KEY_FILL ? (CONFIG_OTAR ? KFM_COUNT : KFM_NET_KEYS) : KFM_GROUP; }

static void kfm_item(uint16_t i, ui_item_t *it)
{
	static const tr_id_t names[KFM_COUNT] = { TRN(KF_ROW_RECEIVE, "Receive a key"), TRN(KF_ROW_SEND, "Send a key"),
						  TRN(GK_ROW_RECEIVE, "Receive group key"),
						  TRN(GK_ROW_GENERATE, "Generate a key"),
#if CONFIG_OTAR	// (their text stays out of a build without them: tools/i18n.py --used)
						  TRN(NK_ROW, "Rekey"), TRN(NET_ROW, "Net"), TRN(NET_LOG_ROW, "Net log"),
						  TRN(TRK_KEYS_ROW, "Positions"), TRN(KP_KEYS_ROW, "New key pair"),
#endif
	};
	if (i >= kfm_count())
		return;
	str_copy(it->label, sizeof it->label, tr(names[i]));
	item_num(it, (uint16_t)(i + 1u));
}

static void kfm_select(uint16_t i, bool hold)
{
	(void)hold;
	switch (i) {
	case KFM_RECEIVE: ui_kf_open(-1, 0); break;
	case KFM_SEND:
#if KEY_STORE
		ui_push(SCR_KEYS, KEYS_SEND);	// OK on a key: Send this key
#endif
		break;
#if CONFIG_GROUP_KEY_FILL
	case KFM_GROUP: ui_gk_open(-1); break;
	case KFM_GENERATE: ui_gk_open(UI_GK_GENERATE); break;
#endif
#if CONFIG_OTAR
	case KFM_NET_KEYS: ui_push(SCR_NET_KEYS, 0); break;
	case KFM_NET: ui_push(SCR_NET, 0); break;
	case KFM_NET_LOG: (void)ui_svc_net_log_open(); ui_push(SCR_NET_LOG, 0); break;
	case KFM_NET_POS: ui_push(SCR_NET_POS, 0); break;
	case KFM_NEW_PAIR: {
		uint8_t r = ui_svc_net_keypair_new();
		ui_toast(r == UI_NET_OK ? TR(KP_NEW_SENDING, "Telling net control") :
			 r == UI_NET_BUSY ? TR(NM_INV_BUSY, "Still asking") :
			 r == UI_NET_NO_KID ? TR(KP_NEW_RANDOM, "Gathering randomness first") :
			 TR(KP_NEW_MEMBERS, "For a member in a net"));
		break;
	}
#endif
	default: break;
	}
}

static const ui_scr_def_t key_fill_menu_screen = {
	.name = "key-fill-menu", .flags = SF_LIST | SF_NUMBERED, .prefix = TRN(KEYS_TITLE, "Keys"),
	.hint = TRN(HINT_OK_PICK_BACK, "OK pick  Back"),
	.count = kfm_count, .item = kfm_item, .select = kfm_select,
};

// ======================= Key fill: the session's steps (docs/spec/key-fill.md 9) =======================
// One screen for both radios (arg 0 receive, 1 send), its text the step the session is at. Back leaves, which cancels
// (ui_app.c left); in Compare it is the user's "no". Every other key is a random key press (6)

// Any DMR channel; only a direct mode one (radio to radio, not through a repeater) holds the lowest power for the
// session (2.1): through a repeater the radios must reach it, and it sends on at its own power anyway
#if CONFIG_OTAR
static int32_t kf_opened;	// what the session open was started as (UI_KF_ADD: Add to roster)
#endif
void ui_kf_open(int32_t key, uint32_t dst)
{
	const radio_view_t *v = ui_view();
	const channel_t *ch = &v->ch;
	if (ch->mode != RADIO_MODE_DMR) {
		ui_toast(TR(KF_WHY_DMR_ONLY, "Key fill: DMR channels only"));
		return;
	}
	bool direct = !(ch->tx_hz != 0 && ch->rx_hz != ch->tx_hz && !ch->dmo);	// as the radio core's rmo
	uint32_t own = v->dmr.own_id != 0 ? v->dmr.own_id : (uint32_t)ui_svc_setting_get(UI_SET_DMR_ID);
	switch (ui_svc_kf_start(key, own, dst, direct)) {
	case UI_KF_OK:
#if CONFIG_OTAR
		kf_opened = key;
#endif
		if (ui_frame()->scr == SCR_KEY_SEND)
			ui_pop();	// the session in its place: Back goes to Stored keys
		ui_push(SCR_KEY_FILL, !(key == -1 || key == UI_KF_JOIN));	// arg 1: the sender
		break;
#if CONFIG_OTAR
	case UI_KF_NOT_NC:
		ui_toast(TR(NET_WHY_NOT_NC, "Only a net control adds to the roster"));
		break;
#endif
	case UI_KF_NO_ID:
		ui_toast(TR(KF_WHY_NO_DMR_ID, "Set this radio's DMR ID first"));
		break;
	case UI_KF_BAD_PEER:
		ui_toast(TR(KF_WHY_BAD_PEER, "Type another radio's DMR ID"));
		break;
	default:
		ui_toast(TR(KF_WHY_BUSY, "Key fill busy: try again"));
		break;
	}
}

static uint16_t kf_count(void) { return 0; }
static void kf_item(uint16_t i, ui_item_t *it) { (void)i; (void)it; }

// Why a session failed (4.4), here or as the other radio's answer
static const char *kf_why_text(const ui_kf_view_t *k)
{
	if (k->why == KF_WHY_REFUSED || (k->state == KF_ST_DONE && k->result != KF_STORED)) {
		switch (k->result) {
		case KF_RES_NO_SYSTEM: return TR(KF_RES_NO_SYSTEM, "No matching system on the receiver");
		case KF_RES_AMBIGUOUS: return TR(KF_RES_AMBIGUOUS, "More than one system matches on the receiver");
		case KF_RES_UNSUPPORTED:
#if CONFIG_OTAR
			// Add to roster answered so: the other radio was on Receive a key, which takes no join (found in the
			// field: a sanitized radio's user picked the Key fill menu's first row)
			if (kf_opened == UI_KF_ADD)
				return TR(KF_RES_NOT_JOINING, "The other radio isn't joining: pick Net > Join a net on it");
#endif
			return TR(KF_RES_UNSUPPORTED, "The receiver can't store that kind of key");
		case KF_RES_BAD_PAYLOAD: return TR(KF_RES_BAD_PAYLOAD, "The key didn't arrive whole");
		default: return TR(KF_RES_WRITE_FAILED, "The receiver couldn't save the key");
		}
	}
	switch (k->why) {
	case KF_WHY_CANCELED:
		return k->by_peer ? TR(KF_WHY_PEER_CANCELED, "The other radio canceled") : TR(KF_WHY_CANCELED, "Canceled");
	case KF_WHY_MISMATCH: return TR(KF_WHY_MISMATCH, "The codes didn't match");
	case KF_WHY_TIMEOUT: return TR(KF_WHY_TIMEOUT, "The other radio didn't answer");
	case KF_WHY_CHECK: return TR(KF_WHY_CHECK, "A message failed its check");
	case KF_WHY_BUSY: return TR(KF_WHY_PEER_BUSY, "The other radio is busy");
	case KF_WHY_SEND: return TR(KF_WHY_SEND, "Couldn't send: check the channel");
	default: return TR(KF_WHY_FAILED, "Key fill failed");
	}
}

static const char *kf_body(void)
{
	ui_kf_view_t k;
	sbuf_t b;
	sb_init(&b, id_body, sizeof id_body);
	if (!ui_svc_kf_view(&k))
		return id_body;
	switch (k.state) {
	case KF_ST_IDLE:
		sb_str(&b, TR(KF_BODY_PRESS_KEYS, "Press keys at random: "));
		sb_u32(&b, k.presses, 1);
		break;
	case KF_ST_LISTEN:
		sb_str(&b, TR(KF_BODY_READY, "Ready. This radio: "));
		sb_u32(&b, k.own_id, 1);
		break;
	case KF_ST_COMPARE:
		sb_str(&b, TR(KF_BODY_CODE, "Code "));
		sb_u32(&b, k.code / 1000u, 3);
		sb_chr(&b, ' ');
		sb_u32(&b, k.code % 1000u, 3);
		sb_chr(&b, '\n');
		sb_str(&b, TR(KF_BODY_OTHER_RADIO, "Other radio "));
		sb_u32(&b, k.peer_id, 1);
		sb_chr(&b, '\n');
		sb_str(&b, TR(KF_BODY_SAME, "Same on both? OK yes, Back no"));
		break;
	case KF_ST_SENT_KEY:
		sb_str(&b, TR(KF_BODY_SENDING, "Sending the key"));
		break;
	case KF_ST_STORING:
		sb_str(&b, TR(KF_BODY_STORING, "Storing the key"));
		break;
	case KF_ST_DONE:
		if (k.result == KF_STORED) {
			sb_str(&b, k.role ? TR(KF_BODY_STORED, "Key stored") : TR(KF_BODY_SENT, "Key sent"));
			if (k.kcv_ok) {
				char t[KCV_TEXT];
				kcv_text(k.kcv, t);
				sb_chr(&b, '\n');
				sb_str(&b, TR(KF_BODY_CHECK, "Check "));
				sb_str(&b, t);
			}
			break;
		}
		/* fall through */
	case KF_ST_FAILED:
		sb_str(&b, TR(KF_BODY_FAILED, "Failed: "));
		sb_str(&b, kf_why_text(&k));
		break;
	default:	// waiting: for the other radio's message or its OK
		sb_str(&b, k.state == KF_ST_SENT_READY || k.state == KF_ST_WAIT_READY ?
			TR(KF_BODY_WAIT_OK, "Waiting for the other radio's OK") :
			TR(KF_BODY_WAIT, "Waiting for the other radio"));
		if (k.peer_id != 0) {
			sb_chr(&b, '\n');
			sb_str(&b, TR(KF_BODY_OTHER_RADIO, "Other radio "));
			sb_u32(&b, k.peer_id, 1);
		}
		break;
	}
	if (ui_view()->tx_low) {
		sb_chr(&b, '\n');
		sb_str(&b, TR(KF_BODY_LOW_POWER, "Low power"));
	}
	return id_body;
}

bool ui_kf_busy(void)
{
	ui_kf_view_t k;
	return ui_svc_kf_view(&k) && k.state > KF_ST_IDLE && k.state < KF_ST_DONE;
}

static const char *kf_hint(void)
{
	ui_kf_view_t k;
	if (!ui_svc_kf_view(&k) || k.state == KF_ST_DONE || k.state == KF_ST_FAILED)
		return TR(HINT_BACK, "Back");
	return k.state == KF_ST_COMPARE ? TR(HINT_OK_YES_BACK_NO, "OK yes  Back no") :
		TR(HINT_BACK_CANCELS, "Back cancels");
}

static bool kf_key(const input_event_t *ev)
{
	if (ev->gesture != GESTURE_PRESS)
		return true;	// a random key press: its time went into the pool already (ui.c)
	ui_kf_view_t k;
	bool on = ui_svc_kf_view(&k);
	bool compare = on && k.state == KF_ST_COMPARE;
	bool over = !on || k.state == KF_ST_DONE || k.state == KF_ST_FAILED;
	if (ev->action == ACT_BACK) {
		if (compare)
			ui_svc_kf_confirm(false);	// the codes differ: ABORT, and the screen says so
		else
			ui_pop();			// leaving cancels the session
	} else if (ev->action == ACT_SELECT) {
		if (compare)
			ui_svc_kf_confirm(true);
		else if (over)
			ui_pop();
	}
	ui_dirty();
	return true;
}

static const ui_scr_def_t key_fill_screen = {
	.name = "key-fill", .flags = SF_LIST | SF_HINT_FN, .prefix = TRN(KF_TITLE, "Key fill"),
	.hint_fn = kf_hint,
	.count = kf_count, .item = kf_item, .body = kf_body, .key = kf_key,
};
#endif

#if CONFIG_GROUP_KEY_FILL
// ======================= Group key fill (docs/spec/group-key-fill.md 7) =======================
// One screen for both sides (arg 0 receive, 1 + the key's index send), its text the step the session is at. Receiving,
// a key shown takes digits for the key ID it is saved as, OK saves, Back drops it and listens on. Back anywhere else
// leaves, which ends the session (ui_app.c left)

static const char *gk_why_text(uint8_t why)
{
	switch (why) {
	case UI_GK_WHY_CHANNEL: return TR(GK_WHY_CHANNEL, "Group key fill needs an AES channel with its key");
	case UI_GK_WHY_TARGET: return TR(GK_WHY_TARGET, "Group key fill needs a talkgroup as the target");
	case UI_GK_WHY_NO_ID: return TR(KF_WHY_NO_DMR_ID, "Set this radio's DMR ID first");
	case UI_GK_WHY_KEY: return TR(GK_WHY_KEY, "Only AES-256 keys go to a group");
	case UI_GK_WHY_SEND: return TR(KF_WHY_SEND, "Couldn't send: check the channel");
	case UI_GK_WHY_TIMEOUT: return TR(GK_WHY_TIMEOUT, "No key came");
	case UI_GK_WHY_STORE: return TR(KF_RES_WRITE_FAILED, "The receiver couldn't save the key");
	case UI_GK_WHY_GEN_CHANNEL: return TR(GK_WHY_GEN_CHANNEL, "Generate a key on a stored DMR channel");
	case UI_GK_WHY_NO_ROOM: return TR(GK_WHY_NO_ROOM, "No room for a new AES system");
	case UI_GK_WHY_NO_SYSTEM: return TR(GK_WHY_NO_SYSTEM, "No room for a new system");
	default: return TR(KF_WHY_BUSY, "Key fill busy: try again");
	}
}

static uint8_t gk_typed;	// digits typed for the key ID to save as (0: the sent ID shown)
static const char *kg_name(uint8_t kind);

void ui_gk_open(int32_t key)
{
	uint8_t why = ui_svc_gk_start(key, ui_view());
	if (why != UI_GK_WHY_NONE) {
		ui_toast(gk_why_text(why));
		return;
	}
	if (ui_frame()->scr == SCR_KEY_SEND)
		ui_pop();	// the session in its place: Back goes to Stored keys
	gk_typed = 0;
	if (key == UI_GK_GENERATE)
		ui_push(SCR_KEY_GEN, 0);
	else
		ui_push(SCR_GROUP_KEY, key >= 0 ? (uint16_t)(1 + key) : 0);
}

static uint16_t gk_count(void) { return 0; }
static void gk_item(uint16_t i, ui_item_t *it) { (void)i; (void)it; }

static void gk_check(sbuf_t *b, const ui_gk_view_t *g)
{
	if (!g->kcv_ok)
		return;
	char t[KCV_TEXT];
	kcv_text(g->kcv, t);
	sb_chr(b, '\n');
	sb_str(b, TR(KF_BODY_CHECK, "Check "));
	sb_str(b, t);
}

static const char *gk_body(void)
{
	ui_gk_view_t g;
	sbuf_t b;
	sb_init(&b, id_body, sizeof id_body);
	if (!ui_svc_gk_view(&g))
		return id_body;
	switch (g.state) {
	case UI_GK_RANDOM:
		sb_str(&b, TR(KF_BODY_PRESS_KEYS, "Press keys at random: "));
		sb_u32(&b, g.presses, 1);
		break;
	case UI_GK_SENDING:
		sb_str(&b, TR(GK_BODY_SENDING, "Sending to group "));
		sb_u32(&b, g.copies + 1u, 1);
		sb_str(&b, "/4\n");
		sb_str(&b, TR(GK_BODY_TALKGROUP, "Talkgroup "));
		sb_u32(&b, g.tg, 1);
		break;
	case UI_GK_SENT:
		sb_str(&b, TR(GK_BODY_SENT, "Sent to group"));
		gk_check(&b, &g);
		break;
	case UI_GK_LISTEN:
		sb_str(&b, TR(GK_BODY_LISTEN, "Listening for a group key"));
		sb_chr(&b, '\n');
		sb_u32(&b, g.left_s / 60u, 1);
		sb_chr(&b, ':');
		sb_u32(&b, g.left_s % 60u, 2);
		sb_str(&b, TR(GK_BODY_LEFT, " left"));
		break;
	case UI_GK_GOT:
		if (gk_typed == 0 && g.save_id != g.key_id)
			ui_svc_gk_save_id(g.key_id);	// a key shown anew starts from its sent ID
		if (g.gen && g.kind != UI_KG_CHANNEL) {
			sb_str(&b, TR(GK_BODY_NEW_OF, "New key: "));
			sb_str(&b, kg_name(g.kind));
		} else if (g.gen && g.new_chan) {
			sb_str(&b, TR(GK_BODY_NEW_CHANNEL, "New key + AES channel"));
		} else if (g.gen) {
			sb_str(&b, TR(GK_BODY_NEW_KEY, "New AES-256 key"));
		} else {
			sb_str(&b, TR(GK_BODY_FROM, "Key from "));
			sb_u32(&b, g.sender, 1);
			sb_chr(&b, '\n');
			sb_str(&b, TR(GK_BODY_KEY_ID, "Key ID "));
			sb_u32(&b, g.key_id, 1);
		}
		gk_check(&b, &g);
		sb_chr(&b, '\n');
		// An ID that holds a key already says so on the same line, which fits the smallest screens
		sb_str(&b, g.replaces ? TR(GK_BODY_REPLACE, "Replace key: ") : TR(GK_BODY_SAVE_AS, "Save as key: "));
		sb_u32(&b, g.save_id, 1);
		sb_chr(&b, '_');
		break;
	case UI_GK_SAVING:
		sb_str(&b, TR(KF_BODY_STORING, "Storing the key"));
		break;
	case UI_GK_SAVED:
		sb_str(&b, TR(GK_BODY_SAVED, "Saved as key "));
		sb_u32(&b, g.save_id, 1);
		gk_check(&b, &g);
		break;
	default:
		sb_str(&b, TR(KF_BODY_FAILED, "Failed: "));
		sb_str(&b, gk_why_text(g.why));
		break;
	}
	return id_body;
}

static const char *gk_hint(void)
{
	ui_gk_view_t g;
	if (!ui_svc_gk_view(&g))
		return TR(HINT_BACK, "Back");
	switch (g.state) {
	case UI_GK_GOT: return g.gen ? TR(GK_HINT_SAVE_GEN, "0-9 ID  OK save  Back") :
				       TR(GK_HINT_SAVE, "0-9 ID  OK save  Back drop");
	case UI_GK_RANDOM: case UI_GK_SENDING: case UI_GK_LISTEN: return TR(HINT_BACK_CANCELS, "Back cancels");
	default: return TR(HINT_BACK, "Back");
	}
}

static bool gk_key(const input_event_t *ev)
{
	if (ev->gesture != GESTURE_PRESS)
		return true;	// a random key press for the sender's pool: its time went in already (ui.c)
	ui_gk_view_t g;
	bool on = ui_svc_gk_view(&g);
	if (on && g.state == UI_GK_GOT) {
		// The key ID to save as: the sent one until a digit is typed, which starts a new one (up to 255). Back takes
		// a typed digit back (none left: the sent ID again), then drops the key
		if (ev->action >= ACT_DIGIT_0 && ev->action <= ACT_DIGIT_9) {
			uint32_t d = (uint32_t)(ev->action - ACT_DIGIT_0);
			uint32_t v = gk_typed == 0 ? d : (uint32_t)g.save_id * 10u + d;
			if (v <= 255u && gk_typed < 3) {
				gk_typed++;
				ui_svc_gk_save_id((uint8_t)v);
			}
		} else if (ev->action == ACT_SELECT) {
			ui_svc_gk_save();
		} else if (ev->action == ACT_BACK && gk_typed > 0) {
			gk_typed--;
			ui_svc_gk_save_id(gk_typed == 0 ? g.key_id : (uint8_t)(g.save_id / 10u));
		} else if (ev->action == ACT_BACK && g.gen) {
			ui_pop();	// a generated key not saved is wiped as the session ends
		} else if (ev->action == ACT_BACK) {
			ui_svc_gk_drop();
		}
		ui_dirty();
		return true;
	}
	gk_typed = 0;
	bool over = !on || g.state == UI_GK_SENT || g.state == UI_GK_SAVED || g.state == UI_GK_FAILED;
	if (ev->action == ACT_BACK || (ev->action == ACT_SELECT && over))
		ui_pop();	// leaving ends the session
	ui_dirty();
	return true;
}

static const ui_scr_def_t group_key_screen = {
	.name = "group-key", .flags = SF_LIST | SF_HINT_FN, .prefix = TRN(GK_TITLE, "Group key fill"),
	.hint_fn = gk_hint,
	.count = gk_count, .item = gk_item, .body = gk_body, .key = gk_key,
};

// Generate a key: the same session and steps under its own title
static const ui_scr_def_t key_gen_screen = {
	.name = "key-gen", .flags = SF_LIST | SF_HINT_FN, .prefix = TRN(GK_GEN_TITLE, "Generate a key"),
	.hint_fn = gk_hint,
	.count = gk_count, .item = gk_item, .body = gk_body, .key = gk_key,
};

// ======================= Settings > Privacy > Generate a key (docs/spec/group-key-fill.md 8.2) =======================
// Not tied to a channel: arg 0 picks the type, of those this build stores; arg 1 + a type its system, when the radio
// has several. With one the key goes there; with none a DMR AES or privacy key's system is made by the save, while a
// P25 one is made in the editor (its identity is the user's): its rows are shown dimmed and say so. Then the session's
// steps on the Generate a key screen; saved, the key's details open, to name it (ui_kg_poll)
static uint8_t kgp_kinds[UI_KG_COUNT], kgp_nk;
static bool kgp_p25;	// a P25 system is here
static uint8_t kgp_sys[UI_SVC_SYSTEMS], kgp_ns;
static char kgp_names[UI_SVC_SYSTEMS][CODEPLUG_NAME_LEN + 1];	// read on entry: no flash read per row drawn

// A type's name in the type list and on the new key: the mode said where two modes share a cipher's name
static const char *kg_name(uint8_t kind)
{
	static const tr_id_t names[UI_KG_COUNT] = {
		TR_NONE, TRN(KG_DMR_AES256, "DMR AES-256"), TRN(KG_DMR_AES128, "DMR AES-128"), TRN(KG_DMR_ARC4, "DMR ARC4"),
		TRN(KD_TYPE_MOTO_BP, "Motorola BP"), TRN(KD_TYPE_ANY_BP, "Anytone BP"), TRN(KD_TYPE_KW_SCR, "Kenwood SCR"),
		TRN(KG_P25_AES256, "P25 AES-256"), TRN(KG_P25_ADP, "P25 ADP"),
	};
	return kind < UI_KG_COUNT && names[kind] != TR_NONE ? tr(names[kind]) : "";
}

static void kgp_enter(void)
{
	uint16_t arg = ui_frame()->arg;
	if (arg == 0) {
		kgp_nk = 0;
		kgp_p25 = ui_svc_systems_of(CODEPLUG_SYSTYPE_P25, kgp_sys) > 0;
		for (uint8_t k = UI_KG_CHANNEL + 1u; k < UI_KG_COUNT; k++)
			if (ui_svc_kg_built(k))
				kgp_kinds[kgp_nk++] = k;
		return;
	}
	kgp_ns = ui_svc_systems_of(ui_svc_kg_systype((uint8_t)(arg - 1u)), kgp_sys);
	for (uint8_t i = 0; i < kgp_ns; i++)
		ui_svc_system_name(kgp_sys[i], kgp_names[i]);
}

static uint16_t kgp_count(void) { return ui_frame()->arg == 0 ? kgp_nk : kgp_ns; }

static void kgp_item(uint16_t i, ui_item_t *it)
{
	if (ui_frame()->arg != 0) {
		if (i >= kgp_ns)
			return;
		if (kgp_names[i][0] != 0) {
			str_copy(it->label, sizeof it->label, kgp_names[i]);
		} else {	// a system without a name: by its number, as the editor counts them
			sbuf_t b;
			sb_init(&b, it->label, sizeof it->label);
			sb_str(&b, TR(KG_SYSTEM_N, "System "));
			sb_u32(&b, kgp_sys[i] + 1u, 1);
		}
		return;
	}
	if (i >= kgp_nk)
		return;
	str_copy(it->label, sizeof it->label, kg_name(kgp_kinds[i]));
	if (ui_svc_kg_systype(kgp_kinds[i]) == CODEPLUG_SYSTYPE_P25 && !kgp_p25)
		it->flags |= UI_ITEM_DIM;
}

static void kgp_start(uint8_t kind, uint8_t system)
{
	uint8_t why = ui_svc_gk_gen(kind, system);
	if (why != UI_GK_WHY_NONE) {
		ui_toast(gk_why_text(why));
		return;
	}
	gk_typed = 0;
	ui_push(SCR_KEY_GEN, 0);
}

static void kgp_select(uint16_t i, bool hold)
{
	(void)hold;
	uint16_t arg = ui_frame()->arg;
	if (arg != 0) {
		if (i < kgp_ns)
			kgp_start((uint8_t)(arg - 1u), kgp_sys[i]);
		return;
	}
	if (i >= kgp_nk)
		return;
	uint8_t kind = kgp_kinds[i], type = ui_svc_kg_systype(kind);
	uint8_t n = ui_svc_systems_of(type, kgp_sys);
	if (n == 0 && type == CODEPLUG_SYSTYPE_P25)
		ui_toast(TR(KG_WHY_P25, "Needs a P25 system: make one in the editor"));
	else if (n > 1)
		ui_push(SCR_KEY_GEN_PICK, (uint16_t)(1u + kind));
	else
		kgp_start(kind, n == 1 ? kgp_sys[0] : CODEPLUG_SYSTEM_NONE);
}

static const char *kgp_body(void)
{
	return ui_frame()->arg != 0 ? TR(KG_BODY_SYSTEM, "Which system?") : NULL;
}

static const ui_scr_def_t key_gen_pick_screen = {
	.name = "key-gen-pick", .flags = SF_LIST, .prefix = TRN(GK_GEN_TITLE, "Generate a key"),
	.hint = TRN(HINT_OK_PICK_BACK, "OK pick  Back"),
	.count = kgp_count, .item = kgp_item, .select = kgp_select, .body = kgp_body, .enter = kgp_enter,
};

// A key generated from Privacy, saved: its details open in place of the generate's screens, so it can be named at
// once. Called by app_tick while the Generate a key screen shows. noinline, its entry off the stack: the stored keys'
// page read below it is the UI task's deepest path already (stack-check.md)
__attribute__((noinline)) void ui_kg_poll(void)
{
	static key_entry_t e;
	ui_gk_view_t g;
	if (ui_frame()->scr != SCR_KEY_GEN || !ui_svc_gk_view(&g) || g.kind == UI_KG_CHANNEL || g.state != UI_GK_SAVED)
		return;
	while (ui_frame()->scr == SCR_KEY_GEN || ui_frame()->scr == SCR_KEY_GEN_PICK)
		ui_pop();	// the session ends with its screen
	uint16_t n = ui_svc_keys_count();
	for (uint16_t i = 0; i < n; i++) {
		if (ui_svc_key(i, &e) && e.cls == KCV_CLASS_TRAFFIC && e.record == g.record) {
			ui_push(SCR_KEY_DETAIL, i);
			break;
		}
	}
	ui_toast(TR(KG_TOAST_SAVED, "Key saved"));	// after the push, which clears a toast
}
#endif

#endif
