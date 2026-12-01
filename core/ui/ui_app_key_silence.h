// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The radio silence key (ACT_SILENCE, radio-silence.md). Included by ui_app.c in place, inside ui_app_key's action switch;
// not a header of its own

#if CONFIG_RADIO_SILENCE
		case ACT_SILENCE: {
			// Radio silence (radio-silence.md): saved like Settings > Privacy > Radio silence, so it holds over a
			// restart (nothing registers at power-on while it is on)
			bool on = ui_svc_setting_get(UI_SET_SILENCE) == 0;
#if CONFIG_OTAR
			// The net control's silence is its own to end while in its net (otar.md 40)
			if (!on && ui_svc_net_silence_held()) {
				ui_toast(TR(NET_SET_BY_NET, "Set by the net"));
				return;
			}
#endif
#if CONFIG_KEY_PIN
			// Off is the weaker way, and the setting is a Privacy row: with a key PIN set and locked the PIN comes
			// first, then silence ends without a second press (key-pin.md 6). On stays one key away. Not once the
			// settings were lost (key-pin.md 5.1): no PIN exists then, the PIN screen opens for none, and this key,
			// which turned silence on, would have no way back but wiping the keys
			if (!on && kp_set() && !ui_svc_keypin_lost() && !keypin_open()) {
				if (stack[sp].scr != SCR_KEY_PIN)
					ui_kp_ask_silence();
				return;
			}
#endif
			ui_svc_setting_set(UI_SET_SILENCE, on);
			ui_svc_apply(UI_SET_SILENCE, on);
			ui_toast(on ? TR(SILENCE_TOAST_ON, "Radio silence: only PTT transmits") :
				TR(SILENCE_TOAST_OFF, "Radio silence off"));
			return;
		}
#endif
