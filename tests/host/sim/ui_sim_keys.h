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
// Privacy > Generate a key's key once saved (group-key-fill.md 8.2): a third entry, after the NXDN key; and the names
// given in Key details (key-check.md 6), by key slot
static struct {
	bool saved;
	uint8_t type, alg, system, key_id;
	struct {
		uint8_t system, alg;
		uint16_t key_id;
		char name[UI_KEY_NAME_MAX];
	} names[4];
	uint8_t n_names;
	bool two_aes;		// "kg2sys": two DMR AES systems, 3 and 4 (Privacy > Generate a key asks which)
} kg_sim;

uint16_t ui_svc_keys_count(void)
{
	return (uint16_t)((ui_svc_setting_get(UI_SET_PRIVACY_TYPE) != 0 ? 2 : 1) + (kg_sim.saved ? 1 : 0));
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
	uint16_t n = ui_svc_keys_count();
	if (kg_sim.saved && i == n - 1u) {
		static const uint8_t gen[2] = { 0x21, 0x43 };
		e->cls = KCV_CLASS_TRAFFIC;
		e->type = kg_sim.type;
		e->alg = kg_sim.alg;
		e->system = kg_sim.system;
		e->key_id = kg_sim.key_id;
		e->len = sizeof gen;
		strcpy(e->name, kg_sim.type == CODEPLUG_SYSTYPE_DMR_AES ? "AES" : "Privacy");
		e->kcv_ok = kcv_traffic(e->type, e->alg, gen, sizeof gen, e->kcv);
		e->record = 2;
		return true;
	}
	if (i != n - 1u - (kg_sim.saved ? 1u : 0u))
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

// A key zeroized by hand (otar.md 39): posted at once (the list stays as it is: the simulator's keys are fixed)
bool ui_svc_key_erase(uint16_t record)
{
	(void)record;
	return true;
}

void ui_svc_key_name(uint16_t i, char out[UI_KEY_NAME_MAX])
{
	key_entry_t e;
	out[0] = 0;
	if (!ui_svc_key(i, &e) || e.cls != KCV_CLASS_TRAFFIC)
		return;
	for (unsigned k = 0; k < kg_sim.n_names; k++)
		if (kg_sim.names[k].system == e.system && kg_sim.names[k].alg == e.alg && kg_sim.names[k].key_id == e.key_id)
			memcpy(out, kg_sim.names[k].name, UI_KEY_NAME_MAX);
}

// A name stored at once (the firmware's storage job); "" removes it
uint8_t ui_svc_key_name_set(uint8_t system, uint8_t alg, uint16_t key_id, const char *name)
{
	size_t n = strlen(name);
	if (n >= UI_KEY_NAME_MAX || (n != 0 && (name[0] == ' ' || name[n - 1] == ' ')))
		return UI_KN_BAD;
	for (size_t i = 0; i < n; i++)
		if (!(name[i] == ' ' || (name[i] >= '0' && name[i] <= '9') || (name[i] >= 'A' && name[i] <= 'Z') ||
		      (name[i] >= 'a' && name[i] <= 'z')))
			return UI_KN_BAD;
	unsigned k = 0;
	while (k < kg_sim.n_names && !(kg_sim.names[k].system == system && kg_sim.names[k].alg == alg &&
				       kg_sim.names[k].key_id == key_id))
		k++;
	if (n == 0) {
		if (k < kg_sim.n_names)
			kg_sim.names[k] = kg_sim.names[--kg_sim.n_names];
		return UI_KN_OK;
	}
	if (k == kg_sim.n_names) {
		if (k == sizeof kg_sim.names / sizeof kg_sim.names[0])
			return UI_KN_FULL;
		kg_sim.n_names++;
	}
	kg_sim.names[k].system = system;
	kg_sim.names[k].alg = alg;
	kg_sim.names[k].key_id = key_id;
	memcpy(kg_sim.names[k].name, name, n + 1u);
	return UI_KN_OK;
}

// The simulated codeplug's systems by type, for Privacy > Generate a key: none (each type's is made, P25's isn't), or
// with "kg2sys" two DMR AES ones
uint8_t ui_svc_systems_of(uint8_t type, uint8_t *out)
{
	if (type != CODEPLUG_SYSTYPE_DMR_AES || !kg_sim.two_aes)
		return 0;
	out[0] = 3;
	out[1] = 4;
	return 2;
}
void ui_svc_system_name(uint8_t n, char *out)
{
	snprintf(out, CODEPLUG_NAME_LEN + 1, "Sys %u", (unsigned)n);
}
