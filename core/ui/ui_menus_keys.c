// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Stored keys, key fill, group key fill and Generate a key. Part of ui_menus.c, which #includes this file where the code stood,
// so it shares that file's static helpers; compiled on its own (the build compiles every .c here) it is empty
#ifdef UI_MENUS_PART

#if KEY_STORE
// ======================= Settings > Privacy > Keys =======================
// Every stored key (codeplug/key_store.h): a privacy slot by its number and scheme, a traffic key by its system's name
// and key ID; the value is the key check value (docs/spec/key-check.md), never the key

static uint16_t keys_count(void) { return ui_svc_keys_count(); }

static void keys_item(uint16_t i, ui_item_t *it)
{
	key_entry_t e;
	if (!ui_svc_key(i, &e))
		return;
	sbuf_t b;
	sb_init(&b, it->label, sizeof it->label);
	if (e.cls == KCV_CLASS_PRIVACY) {
		sb_str(&b, TR(KEYS_LABEL_PRIVACY, "Privacy"));
		sb_chr(&b, ' ');
		sb_u32(&b, e.slot, 1);
#if CONFIG_DMR && CONFIG_DMR_PRIVACY
		// The type by its short name: the Key type setting's names carry the key range, too wide beside the
		// check value (index = the privacy type, as n_ptype)
		static const tr_id_t types[] = { TR_NONE, TRN(KEYS_TYPE_8_BIT, "8-bit"), TRN(KEYS_TYPE_16_BIT, "16-bit") };
		if (e.type < sizeof types / sizeof types[0] && types[e.type] != TR_NONE) {
			sb_chr(&b, ' ');
			sb_str(&b, tr(types[e.type]));
		}
#endif
	} else {
		sb_str(&b, e.name[0] ? e.name : codeplug_systype_name(e.type));
		sb_str(&b, " #");
		sb_u32(&b, e.key_id, 1);
	}
	if (e.kcv_ok)
		kcv_text(e.kcv, it->value);
	else
		str_copy(it->value, sizeof it->value, "-");
}

#if CONFIG_OTAR
// Erase a traffic key (otar.md 39): a held OK on its row asks, a held OK says yes. For an old net key OTAR stored before
// its keys were marked as OTAR's, which nothing tells from a key loaded by hand: the user knows which are theirs. Not a
// key a keyset names
static key_entry_t keys_del;	// record 0: no question
static int otar_ask_key(const input_event_t *ev, bool hard);
static const char *otar_ask_hint(bool hard);

static bool keys_in_use;	// OK held on a key a keyset names: refused, said on the screen until the next key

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
	sb_str(&b, " #");
	sb_u32(&b, keys_del.key_id, 1);
	sb_str(&b, TR(NET_ASK_CO_END, "?"));
	return id_body;
}

static const char *keys_hint(void)
{
	return keys_del.record != 0 ? otar_ask_hint(true) :
#if CONFIG_KEY_FILL
	       TR(HINT_OK_SEND_BACK, "OK send  Back");
#else
	       TR(HINT_BACK, "Back");
#endif
}

static void keys_enter(void)
{
	keys_del.record = 0;	// no question nor refusal left from an earlier visit
	keys_in_use = false;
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
		if (yes)
			ui_toast(ui_svc_key_erase(keys_del.record) ? TR(KEYS_ERASED, "Key zeroized") :
				 TR(TOAST_BUSY_SAVING, "Busy saving: try again"));
		keys_del.record = 0;
		ui_dirty();
	}
	return true;
}
#endif

static void keys_select(uint16_t i, bool hold)
{
	(void)hold;
#if CONFIG_OTAR
	if (hold) {
		const radio_otar_view_t *o = &ui_view()->otar;
		keys_in_use = false;
		if (!ui_svc_key(i, &keys_del) || keys_del.cls != KCV_CLASS_TRAFFIC) {
			keys_del.record = 0;
		} else if (o->on && keys_del.system == o->system &&
			   ((o->has_kid && keys_del.key_id == o->kid) || (o->has_next && keys_del.key_id == o->next_kid) ||
			    (o->has_prev && keys_del.key_id == o->prev_kid))) {
			// Refused, and said twice: a toast, and the body until the next key (on the bench nothing was seen)
			ui_toast(TR(KEYS_WHY_IN_USE, "Key in use"));
			keys_in_use = true;
			keys_del.record = 0;
		}
		ui_dirty();
		return;
	}
#endif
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
	ui_toast(TR(SET_TOAST_KEY_CHECK_COMPARE, "Radios that show the same check value hold the same key"));
#endif
}

static const ui_scr_def_t keys_screen = {
	.name = "keys", .prefix = TRN(SET_LABEL_PRIVACY_KEYS, "Stored keys"),
#if CONFIG_OTAR
	.flags = SF_LIST | SF_HINT_FN, .hint_fn = keys_hint, .body = keys_body, .key = keys_key, .enter = keys_enter,
#else
	.flags = SF_LIST,
#endif
#if CONFIG_OTAR
#elif CONFIG_KEY_FILL
	.hint = TRN(HINT_OK_SEND_BACK, "OK send  Back"),
#else
	.hint = TRN(HINT_BACK, "Back"),
#endif
	.empty = TRN(KEYS_EMPTY, "No keys stored"),
	.count = keys_count, .item = keys_item, .select = keys_select,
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
		ui_push(SCR_KEYS, 0);	// OK on a key: Send this key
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
			 r == UI_NET_NO_KID ? TR(KP_NEW_RANDOM, "Randomness pool not full yet") :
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
	default: return TR(KF_WHY_BUSY, "Key fill busy: try again");
	}
}

static uint8_t gk_typed;	// digits typed for the key ID to save as (0: the sent ID shown)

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
		if (g.gen && g.new_chan) {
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
#endif

#endif
