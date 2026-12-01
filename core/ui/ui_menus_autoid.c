// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Tools > Auto DMR ID. Part of ui_menus.c, which #includes this file where the code stood,
// so it shares that file's static helpers; compiled on its own (the build compiles every .c here) it is empty
#ifdef UI_MENUS_PART

#if CONFIG_AUTO_DMR_ID && CONFIG_DMR
// ======================= Tools > Auto DMR ID (docs/spec/auto-dmr-id.md) =======================
// The DMR ID this radio's chip UID gives: BASE + SHA-256(UID) % SPAN, candidate 0; # the next candidate (SHA-256(UID ||
// k)) when two radios land on the same ID. OK saves it as Settings > My Radio > DMR ID does (the codeplug). Works with
// no PC, after a wipe too. tools/dmrid_from_uid.py prints the same IDs from the UID
_Static_assert(CONFIG_AUTO_DMR_ID_BASE >= 1 && CONFIG_AUTO_DMR_ID_SPAN >= 1 &&
	       CONFIG_AUTO_DMR_ID_BASE + CONFIG_AUTO_DMR_ID_SPAN - 1 <= CODEPLUG_DMR_ID_MAX,
	       "CONFIG_AUTO_DMR_ID_BASE and _SPAN must give IDs 1 to 16776415");
enum { AID_NOW, AID_NEW, AID_COUNT };
static uint8_t aid_uid[AUTO_DMR_ID_UID_LEN];
static uint8_t aid_k;		// the candidate shown
static uint32_t aid_saved;	// the ID last saved here, shown until the codeplug's change is in
static uint32_t aid_serial;

static uint32_t aid_id(void)
{
	return auto_dmr_id(aid_uid, aid_k, CONFIG_AUTO_DMR_ID_BASE, CONFIG_AUTO_DMR_ID_SPAN);
}

static uint32_t aid_current(void)
{
	return aid_saved != 0 && codeplug_serial() == aid_serial ? aid_saved : (uint32_t)ui_svc_setting_get(UI_SET_DMR_ID);
}

static uint16_t aid_count(void) { return AID_COUNT; }

static void aid_item(uint16_t i, ui_item_t *it)
{
	sbuf_t b;
	sb_init(&b, it->value, sizeof it->value);
	if (i == AID_NOW) {
		str_copy(it->label, sizeof it->label, TR(AUTOID_LABEL_NOW, "This radio"));
		uint32_t v = aid_current();
		if (v != 0)
			sb_u32(&b, v, 1);
		else
			sb_str(&b, TR(VALUE_NOT_SET, "Not set"));
	} else {
		str_copy(it->label, sizeof it->label, TR(AUTOID_LABEL_NEW, "Auto ID"));
		sb_u32(&b, aid_id(), 1);
	}
}

static const char *aid_body(void)
{
	sbuf_t b;
	sb_init(&b, id_body, sizeof id_body);
	sb_str(&b, TR(AUTOID_BODY_FROM_CHIP, "From this radio's chip ID"));
	sb_chr(&b, '\n');
	sb_str(&b, TR(AUTOID_BODY_CANDIDATE, "Candidate "));
	sb_u32(&b, aid_k, 1);
	return id_body;
}

static void aid_select(uint16_t i, bool hold)
{
	(void)i;
	(void)hold;
	uint32_t id = aid_id();
	if (id == aid_current()) {
		ui_toast(TR(AUTOID_TOAST_ALREADY, "That is this radio's ID already"));
		return;
	}
	uint32_t serial = codeplug_serial();
	if (!ui_svc_setting_set(UI_SET_DMR_ID, (int32_t)id)) {
		ui_toast(TR(TOAST_SAVE_FAILED, "Couldn't save: try again"));
		return;
	}
	aid_saved = id;
	aid_serial = serial;
	ui_toast(TR(MYID_TOAST_SAVED, "DMR ID saved"));
}

static bool aid_key(const input_event_t *ev)
{
	if (ev->action == ACT_CONTEXT && ev->gesture == GESTURE_PRESS) {
		aid_k++;	// 255 wraps to 0
		ui_dirty();
		return true;
	}
	return false;
}

static void aid_enter(void)
{
	aid_k = 0;
	aid_saved = 0;
	if (!auto_dmr_id_uid(aid_uid))
		memset(aid_uid, 0, sizeof aid_uid);
}

static const ui_scr_def_t auto_id_screen = {
	.name = "auto-dmr-id", .flags = SF_LIST, .prefix = TRN(AUTOID_TITLE, "Auto DMR ID"),
	.hint = TRN(AUTOID_HINT, "OK set  # next  Back"),
	.count = aid_count, .item = aid_item, .select = aid_select, .key = aid_key, .enter = aid_enter,
	.body = aid_body,
};
#endif

#endif
