// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Key fill's low power and the noise source stubs. Included by ui_sim.c in place, inside the file's top level;
// not a header of its own

// Key fill's low power (key-fill.md 2.1): RAM only, as the radio core
void radio_req_tx_low(bool on)
{
	view.tx_low = on;
	changed();
}
#if CONFIG_OTAR
// Net keys (otar.md 8): the radio task's keysets, kept in the view as radio_aes.c would show them. The codeplug holds
// AES keys with IDs 1, 7, 77 and 78; the token utc:YYMMDDhhmm sets the clock as GPS would
bool ui_svc_aes_key_there(uint8_t system, uint8_t kid)
{
	(void)system;
	return kid == 1 || kid == 7 || kid == 77 || kid == 78;
}
void radio_req_otar(uint8_t op, uint32_t value)
{
	radio_otar_view_t *o = &view.otar;
	uint32_t mins = (value >> 8) & 0xFFFFu;
	switch (op) {
	case RADIO_OTAR_START:
	case RADIO_OTAR_STOP: {
		bool clock_ok = o->clock_ok;
		uint8_t src = o->clock_src;
		uint32_t now_min = o->now_min;
		memset(o, 0, sizeof *o);
		o->clock_ok = clock_ok;
		o->clock_src = src;
		o->now_min = now_min;
		if (op == RADIO_OTAR_START) {
			o->on = true;
			o->system = view.ch.system;
			o->keyset = 1;
			o->has_kid = true;
			o->kid = (uint8_t)value;
		}
		break;
	}
	case RADIO_OTAR_NEXT:
		if (!o->on || (mins != 0 && !o->clock_ok))
			return;
		if (!o->has_next)
			o->next_keyset = (uint16_t)(o->keyset + 1u);
		o->has_next = true;
		o->next_kid = (uint8_t)value;
		o->changeover = mins != 0 ? o->now_min + mins : 0;
		o->by_clock = mins != 0;
		break;
	case RADIO_OTAR_CLEAR_NEXT:
		o->has_next = false;
		o->next_keyset = 0;
		o->changeover = 0;
		o->by_clock = false;
		break;
	case RADIO_OTAR_NOW:
		if (!o->has_next)
			return;
		o->has_prev = true;
		o->prev_kid = o->kid;
		o->kid = o->next_kid;
		o->keyset = o->next_keyset;
		o->has_next = false;
		o->next_keyset = 0;
		o->changeover = 0;
		o->by_clock = false;
		break;
	case RADIO_OTAR_GPS_TIME:	// a net control's GPS time (otar.md 47): over any clock but GPS
		if (o->clock_ok && o->clock_src == UTC_SRC_GPS)
			return;
		o->clock_ok = true;
		o->clock_src = UTC_SRC_NET;
		o->now_min = otar_minutes((int64_t)value);
		break;
	case RADIO_OTAR_TIME:
		if (o->clock_ok && o->clock_src != UTC_SRC_NET)
			return;
		o->clock_ok = true;
		o->clock_src = UTC_SRC_NET;
		o->now_min = otar_minutes((int64_t)value);
		break;
	case RADIO_OTAR_CLOCK:
		o->clock_ok = true;
		o->clock_src = UTC_SRC_HAND;
		o->now_min = otar_minutes((int64_t)value);
		break;
	default:
		return;
	}
	changed();
}
#endif
