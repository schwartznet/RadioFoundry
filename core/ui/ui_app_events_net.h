// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The OTAR net's events (UI_EV_NET_*: moved, away, a channel made, key check-in). Included by ui_app.c in place, inside handle_event's switch;
// not a header of its own

#if CONFIG_OTAR
	case UI_EV_NET_MOVED: {
		// The net control moved the net (otar.md 7.13): to the AES channel on the net's keys there, and said; a radio
		// with none there, or none in a zone, stays and says why. Its Net screen then says where the net is
		bool went = ev->ok && ui_tune_channel(ev->index);
		sb_str(&b, TR(NET_MOVED_TO, "Net moved to "));
		sb_str(&b, ev->name);
		banner(UI_BANNER_INFO, false, 0, title, went ? "" : !ev->ok ?
			TR(NET_MOVED_NO_CHAN, "No AES channel here on its keys: add one") :
			TR(NET_MOVED_NO_ZONE, "Its channel is in no zone: add it to one"));
		ui_st.banner.hold = true;	// a channel changed from afar, or why it wasn't: not to miss (found on the bench)
		vibrate(UI_VIBE_MESSAGE);
		break;
	}
	case UI_EV_NET_CHAN_MADE: {
		// Joined on a plain channel or the VFO (a new or sanitized radio): the net's key needs an AES channel, saved
		// as "NET" and the net's number on the same frequencies; this radio goes there and key updates start on it
		if (ev->id == 1) {
			// Tuned again (the radio dropped the change while it transmitted): said already, and only from Home,
			// so a menu the user opened meanwhile isn't closed under them
			if (sp == 0 && ev->ok)
				(void)ui_tune_channel(ev->index);
			break;
		}
		bool went = ev->ok && ui_tune_channel(ev->index);
		banner(UI_BANNER_INFO, false, 0,
		       ev->ok ? TR(NET_CHAN_MADE, "Net channel saved") : TR(NET_CHAN_NOT_MADE, "No room for a net channel"),
		       went ? TR(NET_CHAN_MADE_ON, "Going there now: the net's key comes next") :
		       ev->ok ? TR(NET_MOVED_NO_ZONE, "Its channel is in no zone: add it to one") :
		       TR(NET_CHAN_NOT_MADE_WHY, "Free a channel, then join again"));
		ui_st.banner.hold = true;
		vibrate(UI_VIBE_MESSAGE);
		break;
	}
	case UI_EV_NET_HOP: {
		// Key check-in (otar.md 44): to the net's channel for a few seconds, from Home with no key pressed for 5 s, or
		// from a screen left open for 2 minutes (it goes back to Home). A banner doesn't hold it: until 2026-12-01 any
		// banner did, and a held one (its own "Key check failed", a message) held every check-in until the user came
		// back (found on air). A scan running stops (it starts again on the way back)
		const radio_view_t *hv = ui_view();
		uint32_t idle = input_idle_ms();
		bool go = (sp == 0 && idle >= 5000u) || idle >= 120000u;
#if CONFIG_SCAN
		if (go && (hv->scan == SCAN_ZONE || hv->scan == SCAN_VFO))
			(void)ui_svc_scan(false);
#endif
		go = go && ui_tune_channel(ev->index);
		ui_svc_net_hop_went(go);
		if (go) {
			sb_str(&b, TR(NET_HOP_TOAST, "Checking the net key"));
			ui_toast(title);
		}
		break;
	}
	case UI_EV_NET_HOP_BACK: {
		const radio_view_t *hv = ui_view();
		uint16_t zone = (uint16_t)ev->id;
		uint8_t scan = (uint8_t)(ev->id >> 24);
		if (ev->id & 0x10000u) {
			if (!hv->vfo)
				radio_req_vfo(true);
		} else {
			if (hv->vfo)
				radio_req_vfo(false);
			if (hv->zone_index != zone)
				radio_req_zone(zone);
			radio_req_zone_pos(ev->index);
		}
#if CONFIG_SCAN
		if (scan == SCAN_ZONE || scan == SCAN_VFO)
			(void)ui_svc_scan(true);	// in the channel or the VFO restored above: the scan it was
#endif
		ui_st.net_away = scan == SCAN_OFF;	// the strip's mark again (app_tick cleared it on the net's channel)
		// The key came: an earlier "Key check failed" still up is out of date
		if (ev->ok && ui_st.banner.kind != UI_BANNER_NONE &&
		    strcmp(ui_st.banner.title, TR(NET_HOP_FAIL, "Key check failed")) == 0)
			ui_st.banner.kind = UI_BANNER_NONE;
		break;
	}
	case UI_EV_NET_HOP_FAIL: {
		sb_str(&b, TR(NET_HOP_FAIL, "Key check failed"));
		char text[40];
		sbuf_t tb;
		sb_init(&tb, text, sizeof text);
		sb_str(&tb, TR(NET_HOP_FAIL_GO, "Go to "));
		sb_str(&tb, ev->name);
		banner(UI_BANNER_INFO, true, 0, title, ev->name[0] != 0 ? text : "");
		ui_st.banner.hold = true;	// cleared by the next check-in that gets the key (UI_EV_NET_HOP_BACK)
		vibrate(UI_VIBE_MESSAGE);
		break;
	}
#if CONFIG_OTAR_EXPIRY
	case UI_EV_NET_EXPIRED: {
		// Key expiry (otar.md 46): out of touch with the net past the limit its net control set, so the net's keys
		// are erased. Held until Back: the user has to know why calls went quiet, and what brings the key back
		sb_str(&b, TR(NET_XP_BANNER, "Net keys expired"));
		char text[48];
		sbuf_t tb;
		sb_init(&tb, text, sizeof text);
		sb_str(&tb, TR(NET_XP_TEXT, "Erased after "));
		sb_u32(&tb, ev->index, 1);
		sb_str(&tb, TR(NET_XP_TEXT_END, " h out of touch. Ask\037your\037NC"));
		banner(UI_BANNER_INFO, true, 0, title, text);
		ui_st.banner.hold = true;
		vibrate(UI_VIBE_MESSAGE);
		break;
	}
#endif
	case UI_EV_NET_TP: {
		// Two-person rule (otar.md 51), the asker: the other net control's answer. Agreed: the action taken again
		// within 2 minutes goes
		sb_str(&b, ev->index == UI_TP_AGREED ? TR(NET_TP_YES_BANNER, "Agreed by ") :
			   ev->index == UI_TP_REFUSED ? TR(NET_TP_NO_BANNER, "Refused by ") :
			   TR(NET_TP_NONE_BANNER, "No answer from "));
		sb_str(&b, ev->name);
		banner(UI_BANNER_INFO, ev->index != UI_TP_AGREED, 0, title,
		       ev->index == UI_TP_AGREED ? TR(NET_TP_AGAIN, "Do it again within 2 min") :
		       TR(NET_TP_NOT_DONE, "Nothing was sent"));
		ui_st.banner.hold = true;	// the answer to a question this radio's user waits on: until Back
		vibrate(UI_VIBE_MESSAGE);
		break;
	}
	case UI_EV_NET_TP_ASK: {
		// ... the other: held until Back; the Net screen's last rows answer
		sb_str(&b, TR(NET_TP_ASK_BANNER, "NC asks to agree"));
		char text[40];
		sbuf_t tb;
		sb_init(&tb, text, sizeof text);
		sb_str(&tb, ev->index == UI_TPA_SANITIZE_NET ? TR(NET_WIPE_NET, "Sanitize the net") :
			    ev->index == UI_TPA_ZEROIZE_NET ? TR(NET_TP_ZEROIZE_NET, "Zeroize the net") :
			    TR(NL_SANITIZE, "Sanitize "));
		if (ev->index == UI_TPA_SANITIZE)
			sb_str(&tb, ev->name);
		sb_str(&tb, TR(NET_TP_WHERE, ": Net screen"));
		banner(UI_BANNER_INFO, true, 0, title, text);
		ui_st.banner.hold = true;
		vibrate(UI_VIBE_MESSAGE);
		break;
	}
	case UI_EV_NET_KEYPAIR:
		// Key pair rotation (otar.md 56) the user asked for
		ui_toast(ev->index == 1u ? TR(KP_NEW_IN_USE, "New key pair in use") : TR(KP_NEW_FAILED, "Net control didn't answer"));
		break;
	case UI_EV_NET_EMERG:
		// Secure emergency (otar.md 54). The member: its net control has it. The net control: the alarm, held until
		// Back, with where it is from here
		if (ev->index == 3u) {
			ui_toast(TR(EM_NC_HAS_IT, "Net control has your emergency"));
			break;
		}
		sb_str(&b, ev->index == 1u ? TR(EM_SILENT, "SILENT ALARM ") : ev->index == 2u ? TR(EM_CANCEL, "Emergency over: ") :
			   TR(EM_ALARM, "EMERGENCY "));
		sb_str(&b, ev->name);
		{
			char where[24];
			sbuf_t wb;
			sb_init(&wb, where, sizeof where);
			if (ev->ok && ev->ms != 0)
				sb_range(&wb, ev->ms - 1u, (uint16_t)(((uint8_t)ev->text[0] << 8) | (uint8_t)ev->text[1]));
			banner(UI_BANNER_INFO, ev->index != 2u, 0, title, where);
		}
		ui_st.banner.hold = ev->index != 2u;
		vibrate(UI_VIBE_MESSAGE);
		if (ev->index != 2u)
			ui_svc_beep(UI_BEEP_ERROR);
		break;
	case UI_EV_NET_FENCE: {
		// The area (otar.md 53.1): a net control told a member left it (or is back); a member told it is outside
		if (ev->name[0] != 0) {
			sb_str(&b, ev->name);
			sb_str(&b, ev->index == 2u ? TR(FEN_BACK, " back in the area") : TR(FEN_LEFT, " left the area"));
			banner(UI_BANNER_INFO, ev->index != 2u, 0, title, "");
		} else {
			sb_str(&b, ev->index == 2u ? TR(FEN_ME_BACK, "Back in the area") : TR(FEN_ME_OUT, "Outside the area"));
			banner(UI_BANNER_INFO, ev->index != 2u, 0, title,
			       ev->index == 2u ? "" : ev->ok ? TR(FEN_ERASED, "Net keys erased. Ask your NC") :
			       TR(FEN_TOLD, "Your net control is told"));
		}
		ui_st.banner.hold = ev->index != 2u;
		vibrate(UI_VIBE_MESSAGE);
		break;
	}
	case UI_EV_NET_INTRUDER: {
		// Intruder alert (otar.md 49): a call on the net's talkgroup a net control should know of. Held until Back,
		// amber: it may be a radio that has no business on the net. A stranger is named by its contact or the DMR ID
		// database and its DMR ID; a member by its name
		sb_str(&b, ev->index == UI_NET_IW_REVOKED ? TR(NET_IW_REVOKED, "Revoked radio on net") :
			   ev->index == UI_NET_IW_CLEAR ? TR(NET_IW_CLEAR, "Clear call on net") :
			   TR(NET_IW_UNKNOWN, "Unknown radio on net"));
		char text[40], digits[12];
		sbuf_t tb, db;
		sb_init(&db, digits, sizeof digits);
		sb_u32(&db, ev->id, 1);
		sb_init(&tb, text, sizeof text);
		sb_str(&tb, ev->name);
		if (ev->index == UI_NET_IW_UNKNOWN && strcmp(digits, ev->name) != 0) {
			sb_chr(&tb, ' ');
			sb_str(&tb, digits);
		}
		sb_str(&tb, ev->index == UI_NET_IW_CLEAR ? TR(NET_IW_CLEAR_END, ": not encrypted") :
			    ev->index == UI_NET_IW_REVOKED ? TR(NET_IW_REVOKED_END, ": revoked") :
			    TR(NET_IW_NOT_ROSTER, ": not on roster"));
		banner(UI_BANNER_INFO, true, 0, title, text);
		ui_st.banner.hold = true;
		vibrate(UI_VIBE_MESSAGE);
		break;
	}
	case UI_EV_NET_AWAY:
		// A member tuned away from its net's channel (otar.md 35): it hears no new key there. Said once per leaving;
		// the Net screen says where the net is all along
		sb_str(&b, TR(NET_AWAY_BANNER, "Off the net channel"));
		ui_st.net_away = true;	// the strip's mark, once the banner has gone, until the radio is back (app_tick)
		{
			char text[40];
			sbuf_t tb;
			sb_init(&tb, text, sizeof text);
			sb_str(&tb, TR(NET_AWAY, "The net is on "));
			sb_str(&tb, ev->name);
			banner(UI_BANNER_INFO, true, 0, title, ev->name[0] != 0 ? text : "");
		}
		break;
#if CONFIG_ZONE_SHARE
	case UI_EV_NET_ZONE: {
		// The net control's zone (otar.md 47.5), imported without asking: what it did, as a share's banner does
		if (ev->ok) {
			char text[40];
			sbuf_t tb;
			sb_init(&tb, text, sizeof text);
			sb_str(&b, TR(NZ_BANNER_TITLE, "Net zone "));
			sb_str(&b, ev->name);
			sb_str(&tb, ev->id ? TR(NZ_BANNER_UPDATED, "Updated, ") : TR(NZ_BANNER_ADDED, "Added, "));
			sb_u32(&tb, ev->index, 1);
			sb_str(&tb, ev->index == 1 ? TR(UNIT_CHANNEL, " channel") : TR(UNIT_CHANNELS, " channels"));
			banner(UI_BANNER_INFO, false, 0, title, text);
		} else {
			banner(UI_BANNER_INFO, true, 0, TR(NZ_BANNER_FAILED, "Net zone not saved"),
			       TR(NZ_BANNER_FAILED_WHY, "No room: the net control sends it again"));
		}
		break;
	}
	case UI_EV_NET_ZONE_SENT: {
		// A net control's zone run ended (47.4): who has it, and who is owed it (sent at their next key request)
		char text[40];
		sbuf_t tb;
		sb_init(&tb, text, sizeof text);
		sb_str(&b, TR(NZ_SENT_TITLE, "Zone "));
		sb_str(&b, ev->name);
		sb_u32(&tb, ev->index, 1);
		sb_str(&tb, TR(NET_REKEY_OF, " of "));
		sb_u32(&tb, ev->id, 1);
		sb_str(&tb, TR(NZ_SENT_HAVE, " have it"));
		if (ev->ms != 0) {
			sb_str(&tb, ", ");
			sb_u32(&tb, ev->ms, 1);
			sb_str(&tb, TR(NZ_SENT_OWED, " owed"));
		}
		banner(UI_BANNER_RESULT, !ev->ok, 0, title, text);
		break;
	}
#endif
#endif
