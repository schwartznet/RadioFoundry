// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The fork's script tokens (key fill, group key, OTAR, wipe, key PIN). Included by ui_sim.c in place, inside the script token parser;
// not a header of its own

	if (strcmp(t, "kg2sys") == 0) {	// two DMR AES systems for Privacy > Generate a key to pick from (kg_sim)
		kg_sim.two_aes = true;
		return true;
	}
#if CONFIG_KEY_FILL
	if (strcmp(t, "kf") == 0 && arg != NULL) {	// kf:full, kf:peer, kf:abort, kf:fail, kf:rpt (kf_sim)
		if (!kf_sim_token(arg)) {
			snprintf(err, len, "kf:%s: not now", arg);
			return false;
		}
		advance(200);
		return true;
	}
#endif
#if CONFIG_OTAR
	if (strcmp(t, "loc") == 0 && arg != NULL) {	// loc:pos, loc:nofix, loc:refused, loc:none: Get location's answer
		if (!sim_loc_token(arg)) {
			snprintf(err, len, "loc:%s: not now", arg);
			return false;
		}
		advance(200);
		return true;
	}
	if (strcmp(t, "gs") == 0 && arg != NULL) {	// gs:got, gs:charging, gs:none: Get status's answer
		if (!sim_gs_token(arg)) {
			snprintf(err, len, "gs:%s: not now", arg);
			return false;
		}
		advance(200);
		return true;
	}
	if (strcmp(t, "wn") == 0 && arg != NULL && wn_sim.on) {	// wn:all, wn:done: Sanitize the net asked everyone
		wn_sim.on = false;
		wn_sim.tried = true;
		bool all = strcmp(arg, "all") == 0;
		wn_sim.wiped = (uint8_t)(all || wn_sim.total == 0 ? wn_sim.total : wn_sim.total - 1u);
		wn_sim.failed = (uint8_t)(wn_sim.total - wn_sim.wiped);
		if (wn_sim.failed != 0)
			wn_sim.no_ans[0] = net_sim.ids[net_sim.n - 1u];
		if (all)
			wn_self++;	// as the engine: every member wiped, this radio's own wipe follows
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "rk") == 0 && arg != NULL) {	// rk:ack, rk:fail: the rekey run's next member
		if (!rk_sim_token(arg)) {
			snprintf(err, len, "rk:%s: not now", arg);
			return false;
		}
		advance(200);
		return true;
	}
	if (strcmp(t, "rc") == 0 && arg != NULL) {	// rc:ok, rc:next, rc:behind, rc:other, rc:nokeys, rc:none
		if (!rc_sim_token(arg)) {
			snprintf(err, len, "rc:%s: not now", arg);
			return false;
		}
		advance(200);
		return true;
	}
	if (strcmp(t, "netmoved") == 0 && arg != NULL) {	// netmoved:n: the net control moved the net to channel n (0: none
		ui_event_t ev;						// here on its keys), the name "Net there" (otar.md 7.13)
		memset(&ev, 0, sizeof ev);
		ev.kind = UI_EV_NET_MOVED;
		ev.index = (uint16_t)atoi(arg);
		ev.ok = ev.index != 0;
		snprintf(ev.name, sizeof ev.name, "Net there");
		ui_notify(&ev);
		advance(200);
		return true;
	}
	if (strcmp(t, "otarkey") == 0) {	// Stored keys' traffic key is the one OTAR's active keyset names
		sim_key_otar = true;
		changed();
		return true;
	}
	if (strcmp(t, "netaway") == 0) {	// the radio tuned away from the net's channel (otar.md 7.8)
		net_sim.away = true;
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "netawaysaid") == 0) {	// ... for 3 s: the engine says so once (UI_EV_NET_AWAY)
		ui_event_t ev;
		net_sim.away = true;
		memset(&ev, 0, sizeof ev);
		ev.kind = UI_EV_NET_AWAY;
		snprintf(ev.name, sizeof ev.name, "NET CH");
		ui_notify(&ev);
		advance(200);
		return true;
	}
	if (strcmp(t, "netback") == 0) {	// ... and back on it
		net_sim.away = false;
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "nettp") == 0) {	// net control 1 asks this one to agree to Sanitize 4674131 (otar.md 51)
		tp_sim_q.from = 4678512u;
		tp_sim_q.target = 4674131u;
		tp_sim_q.action = UI_TPA_SANITIZE;
		tp_sim_on = true;
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "netpend") == 0) {	// net control 2 says net control 1 is lost: a take over to accept or refuse
		net_sim.pend = true;
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "netbusy") == 0 || strcmp(t, "netidle") == 0) {	// a roster write under way / done
		net_sim.busy = t[3] == 'b';
		advance(200);
		return true;
	}
#if CONFIG_SURVIVAL
	if (strcmp(t, "surv") == 0 && arg != NULL) {	// surv:0|1|2: Settings > Power > Survival mode off, on, auto
		ui_svc_setting_set(UI_SET_SURVIVAL, atoi(arg));
		advance(200);
		return true;
	}
	if (strcmp(t, "gpsset") == 0 && arg != NULL) {	// gpsset:0|1: Settings > Location > GPS, stored and applied
		ui_svc_setting_set(UI_SET_GPS, atoi(arg));
		ui_svc_apply(UI_SET_GPS, atoi(arg));
		advance(200);
		return true;
	}
	if (strcmp(t, "netgps") == 0 && arg != NULL) {	// netgps:on|off: the net needs this radio's position
		sim_net_gps = strcmp(arg, "on") == 0;
		advance(200);
		return true;
	}
#endif
#if CONFIG_LONE_WORKER
	if (strcmp(t, "emfail") == 0 && arg != NULL) {	// emfail:1: the emergency can't go (as on an FM channel)
		emergency_fail = atoi(arg) != 0;
		return true;
	}
	if (strcmp(t, "lone") == 0 && arg != NULL) {	// lone:<min>: Settings > Talk > Lone worker, no key pressed
		ui_svc_setting_set(UI_SET_LONE, atoi(arg));
		advance(200);
		return true;
	}
#endif
	if (strcmp(t, "netpin") == 0 && arg != NULL && otar_pin_valid(arg, (uint8_t)strlen(arg))) {	// a net PIN set
		memcpy(pol_sim.pin, arg, OTAR_PIN_LEN);
		pol_sim.pin_set = true;
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "netopts") == 0 && arg != NULL) {	// netopts:<lw>,<sv>: lone worker and survival mode set by the net
		pol_sim.lw = (uint8_t)(atoi(arg) % OTAR_POL_LW_N);
		const char *c = strchr(arg, ',');
		pol_sim.sv = c != NULL ? (uint8_t)(atoi(c + 1) % OTAR_POL_SV_N) : 0u;
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "dslotmiss") == 0 && arg != NULL) {	// dslotmiss:<n>: members whose build can't take net data on TS2
		pol_sim.dslot_miss = (uint16_t)atoi(arg);
		return true;
	}
	if (strcmp(t, "netpolicy") == 0 && arg != NULL) {	// netpolicy:<flags>: the net's rules (OTAR_POL_*)
		pol_sim.flags = (uint8_t)(atoi(arg) & OTAR_POL_FLAGS);
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "netheld") == 0) {	// the scheduled rekey due, held back by a next key not changed over
		net_sim.held = true;
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "netxpheld") == 0) {	// key expiry (otar.md 46): every member but this radio silent past its limit
		for (uint8_t i = 0; i < net_sim.n; i++)
			if (net_sim.ranks[i] == 0)
				net_sim.flags[i] |= (uint8_t)(UI_NET_M_HELD | (3u << UI_NET_M_XP_SHIFT));
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "netexpired") == 0) {	// ... a member's own limit passed: the engine erased the keys and says so
		ui_event_t ev;
		memset(&ev, 0, sizeof ev);
		ev.kind = UI_EV_NET_EXPIRED;
		ev.index = 6;
		(void)ui_notify(&ev);
		advance(200);
		return true;
	}
	if (strcmp(t, "netnc2") == 0) {		// this radio, a member, made net control 2 (Take over is its row)
		for (uint8_t i = 0; i < net_sim.n; i++)
			if (net_sim.ranks[i] == 0)
				net_sim.ranks[i] = 2;
		net_sim.rank = 2;
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "nethello") == 0) {	// a member's request for keys not answered yet (Asking for keys)
		net_sim.hello = UI_HELLO_ASKING;
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "net") == 0 && arg != NULL && strcmp(arg, "full") == 0) {	// net:full: Start a net's pool full
		if (!net_sim.starting) {
			snprintf(err, len, "net:%s: not now", arg);
			return false;
		}
		net_sim.left = 0;
		net_sim.seen = presses;
		advance(200);
		return true;
	}
#endif
#if CONFIG_GROUP_KEY_FILL
	if (strcmp(t, "gk") == 0 && arg != NULL) {	// gk:aes, gk:got, gk:copy, gk:fail, gk:timeout (gk_sim)
		if (!gk_sim_token(arg)) {
			snprintf(err, len, "gk:%s: not now", arg);
			return false;
		}
		advance(200);
		return true;
	}
#endif
	if (strcmp(t, "chipuid") == 0) {	// the chip reports a UID (Tools > Auto DMR ID)
		sim_chip_uid = true;
		return true;
	}
