// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The stored keys' stubs (key_store.h). Included by ui_sim.c in place, inside the file's top level;
// not a header of its own

// The stored keys (codeplug/key_store.h): key slot 1 from the settings, then an NXDN scrambler key on a system the
// simulated codeplug doesn't otherwise have, so the Keys screen shows both kinds
bool ui_svc_privacy_kcv(char out[7])
{
	int32_t type = ui_svc_setting_get(UI_SET_PRIVACY_TYPE), key = ui_svc_setting_get(UI_SET_PRIVACY_KEY);
	uint8_t v[KCV_LEN];
	if (type == 0 || (type == 1 && (key < 1 || key > 255)) || !kcv_privacy((uint8_t)type, (uint32_t)key, v))
		return false;
	kcv_text(v, out);
	return true;
}
uint16_t ui_svc_keys_count(void)
{
	return ui_svc_setting_get(UI_SET_PRIVACY_TYPE) != 0 ? 2 : 1;
}
#if CONFIG_OTAR
static bool sim_key_otar;	// "otarkey": the traffic key below is OTAR's key in use
#endif
bool ui_svc_key(uint16_t i, struct key_entry_s *e)
{
	static const uint8_t seed[2] = { 0x34, 0x12 };
	char t[KCV_TEXT];
	memset(e, 0, sizeof *e);
	if (i == 0 && ui_svc_privacy_kcv(t)) {
		e->cls = KCV_CLASS_PRIVACY;
		e->slot = 1;
		e->type = (uint8_t)ui_svc_setting_get(UI_SET_PRIVACY_TYPE);
		e->len = 4;
		e->kcv_ok = kcv_privacy(e->type, (uint32_t)ui_svc_setting_get(UI_SET_PRIVACY_KEY), e->kcv);
		return true;
	}
	if (i != ui_svc_keys_count() - 1u)
		return false;
	e->cls = KCV_CLASS_TRAFFIC;
	e->type = 4;
	e->alg = 1;
	e->key_id = 5;
	e->len = sizeof seed;
	strcpy(e->name, "NXDN Ops");
	e->kcv_ok = kcv_traffic(4, 1, seed, sizeof seed, e->kcv);
	e->record = 1;
#if CONFIG_OTAR
	if (sim_key_otar) {
		e->system = view.otar.system;
		e->key_id = view.otar.kid;
	}
#endif
	return true;
}
