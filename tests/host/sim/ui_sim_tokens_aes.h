// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The aeschan script token (a DMR AES channel on Home). Included by ui_sim.c in place, inside the script token parser;
// not a header of its own

	if (strcmp(t, "aeschan") == 0) {	// the channel on Home is a DMR AES one with its key (Home's padlock)
		view.ch.mode = RADIO_MODE_DMR;
		view.ch.kind = CODEPLUG_KIND_DMR_AES;
		view.ch.system = 2;	// chkind:n,aes's: Move the net lists those
		view.ch.aes_ref = 2;
		view.dmr.privacy = true;	// the radio loaded its key (radio_aes_configure)
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "aeschan0") == 0) {	// the same with no key bound: no padlock
		view.ch.mode = RADIO_MODE_DMR;
		view.ch.kind = CODEPLUG_KIND_DMR_AES;
		view.ch.aes_ref = 0;
		view.dmr.privacy = false;
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "aeschanlost") == 0) {	// bound to key 2, which the store doesn't hold (ui_svc_aes_key_there)
		view.ch.mode = RADIO_MODE_DMR;
		view.ch.kind = CODEPLUG_KIND_DMR_AES;
		view.ch.system = 2;
		view.ch.aes_ref = 3;
		view.dmr.privacy = false;
		changed();
		advance(200);
		return true;
	}
	if (strcmp(t, "aeschangone") == 0) {	// a key bound, but not in the store (wiped): the radio loaded none
		view.ch.mode = RADIO_MODE_DMR;
		view.ch.kind = CODEPLUG_KIND_DMR_AES;
		view.ch.aes_ref = 2;
		view.dmr.privacy = false;
		changed();
		advance(200);
		return true;
	}
