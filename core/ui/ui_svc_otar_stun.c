// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Stun and revive (docs/spec/otar.md 52): a net control makes a missing radio unusable without erasing it. Part of
// ui_svc_otar.c, which #includes this file at its end, so it shares the engine's state and helpers; compiled on its
// own it is empty.
//   the net control  SILENCE with on 2 (stun) or 0 (revive, also silence off) through the silence's tries
//                    (ui_svc_net_stun); STUNNED is the stun's answer, SPEAKING the revive's
//   the member       stunned once its STUNNED answer has gone (on_silence, stun_due): radio silence on, every
//                    transmission refused (settings otar_sil SETTINGS_OSIL_STUN: radio_sm's tx_inhibit), the speaker muted, the screen
//                    dark and the keys dead (ui_app). Kept over a restart. It still hears its net and takes a revive
#ifdef UI_SVC_OTAR_PART

// Dark and dead: stunned, or killed (otar.md 65.3)
bool ui_svc_net_stunned(void)
{
	return (SETTINGS_FIELD(otar_sil) & (SETTINGS_OSIL_STUN | SETTINGS_OSIL_KILLED)) != 0;
}

static bool stun_bit(void)
{
	return (SETTINGS_FIELD(otar_sil) & SETTINGS_OSIL_STUN) != 0;
}

static void stun_set(bool on)
{
	if (stun_bit() != on) {
		settings_t *st = settings_begin();
		st->otar_sil = on ? (uint8_t)(st->otar_sil | SETTINGS_OSIL_STUN) : (uint8_t)(st->otar_sil & ~SETTINGS_OSIL_STUN);
		settings_end(hal_millis());
		nl_add(on ? UI_NL_STUNNED : UI_NL_REVIVED, 0, 0);
	}
	radio_req_reload();	// radio_sm takes tx_inhibit and stunned (the speaker closed) from the settings
}

// Once per tick: a stun kept over a restart applied again (the mute is RAM in the radio task)
static void stun_tick(void)
{
	if (stn.boot)
		return;
	stn.boot = true;
	if (stun_bit())
		stun_set(true);
}

uint8_t ui_svc_net_stun(const radio_view_t *v, uint32_t id, bool on)
{
	uint8_t r = ui_svc_net_silence(v, id, on);
	if (r == UI_NET_OK) {
		eng.sil.stun = true;
		nl_add(UI_NL_STUN, id, on);
	}
	return r;
}

uint8_t ui_svc_net_stun_state(uint32_t id, bool *on)
{
	*on = eng.sil.on;
	return id != 0 && id == eng.sil.id && eng.sil.stun ? eng.sil.state : (uint8_t)UI_SIL_NONE;
}

#endif
