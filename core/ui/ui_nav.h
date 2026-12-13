// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Inside the UI: the navigation stack, the screen table and the helpers the screens share (ui_app.c, ui_menus.c,
// ui_find.c). Not for other packages.
#ifndef UI_NAV_H
#define UI_NAV_H

#include <stdint.h>
#include <stdbool.h>
#include "hal_input.h"
#include "radio/radio.h"
#include "ui_screens.h"
#include "ui_svc.h"
#include "i18n.h"
#include "config.h"	// the switches that shape the types below

typedef enum {
	SCR_HOME, SCR_QUICK, SCR_HUB, SCR_FIND, SCR_ACTIONS, SCR_CONTACTS, SCR_MESSAGES, SCR_MESSAGE, SCR_COMPOSE,
	SCR_RECENT, SCR_ZONES, SCR_ZONE, SCR_TOOLS, SCR_SETTINGS, SCR_GROUP, SCR_PICKER, SCR_INFO, SCR_CONFIRM,
	SCR_DIAG, SCR_EMERGENCY, SCR_INCOMING_CALL, SCR_SCAN, SCR_ROAM, SCR_APRS, SCR_APRS_HEARD, SCR_FIXED_POS, SCR_ABOUT,
	SCR_VOLUME,			// the volume editor (VOL key, radios without a knob)
	SCR_CHANNELS, SCR_CHANNEL,	// every codeplug channel by number; one channel's settings (arg = its number)
	SCR_CRASH,			// the crash log's record (arg 1: the prompt after the restart; CONFIG_CRASH_SCREEN)
	SCR_CRASH_TO,			// the crash report's target, picked from the contacts (CONFIG_CRASH_REPORT)
	SCR_TEXT, SCR_CHPICK, SCR_DISCARD,	// the channel editor's name entry, contact / list picker, unsaved changes
	SCR_DUAL, SCR_DUAL_PICK, SCR_DUAL_ZONE,	// dual watch: its actions, a channel for A or B (arg: the pane), a zone
	// Zone sharing (CONFIG_ZONE_SHARE): send the zone or channel (SCR_SHARE only without the zone editor, whose menus
	// send them), to whom; an offer, its channels, the zone a channel joins
	SCR_SHARE, SCR_SHARE_TO, SCR_OFFER, SCR_OFFER_PREVIEW, SCR_OFFER_ZONE,
	SCR_HWOPT,			// the board's hardware options (Settings > Advanced > Hardware; hal_hwopt.h)
	SCR_ZCHANNEL, SCR_ZPICK, SCR_ZONEEDIT, SCR_ZONEDEL,	// the zone editor (ui.md 2.2): Channel actions, Add
								// channel, Zone options, Delete zone
	SCR_CHZONES,			// the channel editor's Zones: in which zones the channel is (arg = its number)
	SCR_DMR_ID,			// the radio's own DMR ID (Settings > My radio)
	SCR_AUTO_ID,			// Tools > Auto DMR ID (CONFIG_AUTO_DMR_ID, docs/spec/auto-dmr-id.md)
	SCR_REF_TRIM,			// the reference trim (Settings > Advanced > Freq trim)
	SCR_GPS,			// Tools > Position's pages (CONFIG_GPS_SKY): status, sky, signal, grid
	SCR_CONTACT_EDIT,		// the contact editor (CONFIG_CONTACT_EDIT): a new contact, from ui_target
	SCR_LANGUAGE,			// Settings > Display > Language: every language, those not built dimmed
	SCR_CP_FOREIGN,			// another firmware's codeplug: what the first edit does with it (ui_svc_codeplug_answer)
	SCR_APRS_TO,			// destination callsign editor for APRS transmission
	SCR_APRS_STATION,		// a heard station's actions
	SCR_MESSAGE_TEXT,		// message body editor
	SCR_MESSAGE_READ,		// a message's whole text, scrolled (the message screen's Full message row)
	SCR_DATA_SERVICES,		// Settings > Connections > Data services: ARS server, IP gateway (CONFIG_DMR_ARS / _IP_GATEWAY)
	SCR_SATELLITE_PASSES,		// Tools > Satellite: predict and select the next installed-TLE passes
	SCR_SATELLITE,			// selected satellite: live pass details and tracking controls
	SCR_SATELLITE_TEXT,		// one 69-character TLE line
	SCR_SIG_CHAIN,			// Settings > Signaling tones: one event's five steps (arg = sig_event_t)
	// Settings > Connections > Bluetooth (UI_BT, ui_bt.c): the page, a search's devices, the paired devices, one,
	// and the question for a device that linked unasked
	SCR_BT, SCR_BT_FOUND, SCR_BT_PAIRED, SCR_BT_DEVICE, SCR_BT_ASK, SCR_BT_FORGET_ALL,
	SCR_KEYS,			// Settings > Privacy > Keys: every stored key and its check value (codeplug/key_store.h)
	SCR_KEY_SEND, SCR_KEY_FILL,	// key fill (CONFIG_KEY_FILL): a stored key's receiver; the session's steps
	SCR_GROUP_KEY,			// group key fill (CONFIG_GROUP_KEY_FILL): arg 0 receive, 1 + a stored key's index send
	SCR_KEY_GEN,			// Generate a key (CONFIG_GROUP_KEY_FILL): the group key session's steps, its own title
	SCR_KEY_DETAIL,			// a stored key's details (KEY_STORE): name, type, system, key ID, check (arg: its index)
	SCR_KEY_GEN_PICK,		// Privacy > Generate a key (CONFIG_GROUP_KEY_FILL): arg 0 the type, 1 + a type its system
	SCR_NET_KEYS,			// Net keys (CONFIG_OTAR): the managed system's keysets and changeover
	SCR_NET, SCR_NET_MEMBERS,	// Net (CONFIG_OTAR): this radio's net, joining, adding; the roster
	SCR_NET_STATUS,			// Net status (CONFIG_OTAR): the net control's rekey run, member by member
	SCR_NET_MEMBER,			// a roster member's actions (CONFIG_OTAR, net control): rank, revoke, wipe its keys
	SCR_NET_LOCATION,		// ... and where it is: Get location's answer (arg: the member, as SCR_NET_MEMBER's)
	SCR_NET_MSTAT,			// ... and its status: Get status's answer (arg: the same; otar.md 57)
	SCR_NET_ROLLCALL,		// Roll call (CONFIG_OTAR, net control): Check all members, member by member
	SCR_NET_FLEET,			// Fleet status (CONFIG_OTAR, net control): every member's battery, key and build
	SCR_NET_GO,			// Move the net (CONFIG_OTAR, net control 1): the AES channels on the net's keys
	SCR_NET_LOG,			// Net log (CONFIG_OTAR, otar.md 50)
	SCR_NET_POS,			// Positions (CONFIG_OTAR, otar.md 53)
	SCR_NET_ZONE_TO, SCR_NET_ZONE_PICK,	// Share zone to... in a net (CONFIG_OTAR, otar.md 47): to whom; one member
	SCR_NET_ZONE_ZONES,		// ... Send a zone from the Net screen or a member: which zone
	SCR_NET_REKEY, SCR_NET_SEND,	// Net > Rekey, Net > Send (CONFIG_OTAR, net control; otar.md 58.1)
	SCR_NET_POLICY, SCR_NET_PIN,	// Net > Policy and the net PIN (CONFIG_OTAR; otar.md 58.2, 58.3)
	SCR_NET_TAKEOVER,		// a take over to answer, shown when it comes (CONFIG_OTAR; otar.md 10, 58.1)
	SCR_WIPE_CODE, SCR_WIPE,	// the emergency wipe (CONFIG_ZEROIZE): its code; the confirmation and the wipe
	SCR_KEY_FILL_MENU,		// Net > Key fill (Tools > Keys in a build without OTAR): radio to radio keys (CONFIG_KEY_FILL)
	SCR_MSG_NEW, SCR_MSG_TO,	// Messages > New message: whom to (CONFIG_DMR_SMS); a contact or a typed ID
	SCR_KEY_PIN,			// the key PIN (CONFIG_KEY_PIN): typed to open the key screens; set, changed, turned off
	SCR_LONE,			// lone worker's "Are you OK?" (CONFIG_LONE_WORKER, docs/spec/lone-worker.md)
#if CONFIG_BACKLIGHT_TEST
	SCR_BL_TEST,			// Settings > Advanced > Backlight tests
#endif
	SCR_COUNT
} ui_scr_t;

// Screen flags
#define SF_LIST		0x01u	// drawn and driven as a list (ui_draw_list)
#define SF_NUMBERED	0x02u	// digits pick the row with that number
#define SF_FILTER	0x04u	// digits type a T9 filter that narrows the rows
#define SF_FIELD	0x08u	// "field use": at most 3 levels from Home (P4)
#define SF_FIND		0x10u	// digits type the query (Find)
#define SF_NO_STRIP	0x20u	// no status strip while the radio is idle (About: the owner's call); RX / TX bring it back
#define SF_HINT_FN	0x40u	// the hint is built when drawn (hint_fn), not a marked text (hint)

typedef struct {
	uint8_t scr;
	uint16_t focus, top;
	uint16_t arg;		// zone index, settings group, message index, info page
} ui_frame_t;

// A station or talkgroup that actions apply to
typedef struct {
	uint32_t id;
	bool group;		// a talkgroup (else a person)
	uint32_t heard_tg;	// a person heard on this talkgroup (0 = privately / unknown)
	bool saved;		// in the contacts
	char name[CODEPLUG_NAME_LEN + 1];
} ui_target_t;

// The Bluetooth pages: only where Settings is built
#define UI_BT		(CONFIG_BT && CONFIG_UI_SETTINGS)
#if UI_BT
// Type a name starting from start (at most max bytes, and the name entry's limit of CODEPLUG_NAME_LEN); done once
// the text is kept, and reads it with ui_menus_text_kept (ui_menus.c)
void ui_menus_text(const char *start, uint8_t max, void (*done)(void));
const char *ui_menus_text_kept(void);
// After bt_tick: the pairing question up or down (ui_bt.c); true when it changed the screen
bool ui_bt_tick(void);
#endif

#if CONFIG_SATELLITE_TLE
void ui_menus_satellite_text(char *target, uint8_t line, void (*done)(void));
void ui_satellite_passes_tick(void);
#endif

// A filtered list's raw row and its label (NULL: empty); false stops the pass
typedef bool (*ui_raw_fn)(uint16_t raw, const char *label, void *ctx);

// A filtered list's rows (SF_FILTER) before filtering, and the text each is matched by. Apart from the screen's
// definition, which only a few screens need it in. raw_count and raw_label are required
typedef struct {
	uint16_t (*raw_count)(void);
	bool (*raw_label)(uint16_t raw, char *buf, uint8_t len);
	// Optional: every raw row's label in one pass, in order (NULL for an empty row), until fn returns false. A long
	// list read a record at a time costs a flash read per row and key: 1024 contacts took 0.2 s a key. labels false:
	// nothing is typed, only which rows exist counts, and a row's label may be any text
	void (*raw_each)(ui_raw_fn fn, void *ctx, bool labels);
	// Optional: whether a raw row exists, without its label. Past the first UI_FILTER_MAX rows of an unfiltered list
	// the cursor steps row by row, so a list of 1024 channels read a name a row
	bool (*raw_used)(uint16_t raw);
} ui_filter_def_t;

typedef struct {
	const char *name;	// the debug link's / simulator's name for it
	uint8_t flags;
	tr_id_t prefix;		// title (TRN; TR_NONE: none)
	union {
		tr_id_t hint;			// TRN; TR_NONE: none
		const char *(*hint_fn)(void);	// SF_HINT_FN: the hint, built in the language in use
	};
	tr_id_t empty;		// shown when count is 0 (TRN; TR_NONE: none)
	uint16_t (*count)(void);
	void (*item)(uint16_t i, ui_item_t *it);
	void (*select)(uint16_t i, bool hold);		// SELECT; hold = long SELECT (save / make permanent)
	void (*context)(uint16_t i);			// CONTEXT (NULL: no actions here)
	bool (*target)(uint16_t i, ui_target_t *t);	// what PTT talks to with this row focused (one-shot)
	const char *(*title)(void);			// title name part (NULL: none)
	const char *(*body)(void);			// text above the rows (NULL: none)
	bool (*key)(const input_event_t *ev);		// screen keys before the list's own (true: used)
	void (*draw)(void);				// own drawing instead of the list
	void (*enter)(void);				// on push
#if CONFIG_BACKLIGHT_TEST || CONFIG_SATELLITE_TLE
	void (*leave)(void);				// on leaving the stack (BACK, Home, replaced)
#endif
	const ui_filter_def_t *filter;			// SF_FILTER: the rows before filtering (NULL: not a filtered list)
} ui_scr_def_t;

extern const ui_scr_def_t *const ui_scr[SCR_COUNT];
extern ui_state_t ui_st;
extern ui_target_t ui_target;		// the target of SCR_ACTIONS / SCR_COMPOSE
// The screens' one zone record for reading a zone and being done with it (a zone is too big for the UI task's stack,
// and a copy per function took about 1 KB): read into it, use it, and call nothing that reads another zone into it
// before the last use. A zone kept across calls (a list's, an editor's) has its own. The same for a channel record
extern zone_t ui_tmp_zone;
extern channel_t ui_tmp_ch;

const radio_view_t *ui_view(void);
ui_frame_t *ui_frame(void);
uint8_t ui_depth(void);
void ui_push(uint8_t scr, uint16_t arg);
void ui_pop(void);
#if CONFIG_BACKLIGHT_TEST
// The backlight tests: hold the light at a percent (0-100) against the dim and off times, or -1 to let it go
void ui_backlight_hold(int16_t percent);
#endif
void ui_go_home(void);
// The emergency wipe's screen (CONFIG_ZEROIZE, docs/spec/zeroize.md 3.1): its confirmation, or the wipe started at once
void ui_wipe_open(bool confirm);
#if CONFIG_KEY_PIN
// The key PIN (docs/spec/key-pin.md 3, 6). The key screens are the protected area: Settings > Privacy and every screen
// it or Net > Key fill (Tools > Keys without OTAR) opens (ui_kp_guarded, ui_menus.c). While a PIN is set and the radio isn't unlocked, ui_push
// into the area from outside it opens the PIN screen instead (ui_kp_ask), and inside it any key but Back asks first.
// Unlocked by the right PIN (ui_kp_unlock), in RAM only; locked again on Home, by the key lock, after 5 minutes
// without a key press and at start-up (ui_app.c)
bool ui_kp_guarded(uint8_t scr, uint16_t arg);
// A key fill session waiting for the other radio or for the code's answer (not while the randomness pool fills, not
// once it is over): each such state has its own time-out (key-fill.md 5), and the key PIN's idle lock waits for it
#if CONFIG_KEY_FILL
bool ui_kf_busy(void);
#else
static inline bool ui_kf_busy(void) { return false; }
#endif
// The PIN screen, then scr with arg once the PIN is right (scr SCR_COUNT: back to the screen under it)
void ui_kp_ask(uint8_t scr, uint16_t arg);
// The PIN screen, then fn back on the screen under it once the PIN is right (Leave the net, Sanitize the net)
void ui_kp_ask_then(void (*fn)(void));
// Settings > Privacy, through the PIN screen while locked: where a quick way to weaken privacy sends the user instead
void ui_kp_open_privacy(void);
#if CONFIG_RADIO_SILENCE
// The PIN screen over wherever the Radio silence side key was pressed: the right PIN goes back there and ends silence
void ui_kp_ask_silence(void);
#endif
// The same target kept for the PIN screen ui_push opens itself; returns that screen's arg
uint16_t ui_kp_target(uint8_t scr, uint16_t arg);
// The row the screen ui_kp_ask continues to opens on (a setting opened through Find)
void ui_kp_focus(uint16_t focus);
bool ui_kp_unlocked(void);
void ui_kp_unlock(void);
void ui_kp_forget(void);	// digits typed on the PIN screen zeroed (going Home, where it may be left by long Back)
#endif
void ui_toast(const char *text);
// Save temporary channel changes and tell the user why a save cannot start
bool ui_try_save_channel(void);
void ui_dirty(void);
bool ui_about_busy(void);	// About is still working out the image hash: redraw it at the fast rate (CONFIG_SUPPORT_INFO)
// The focused row changed: tell the radio what PTT would talk to now
void ui_focus_changed(void);
// Open the actions for a target (SCR_ACTIONS)
void ui_open_actions(const ui_target_t *t);
// The station Home's CONTEXT acts on: the current caller, else the last one heard (false: none)
bool ui_caller_target(ui_target_t *t);
void ui_aprs_compose(const char *call);
#if CONFIG_CONTACT_EDIT
// The contact editor on a new contact for t: its ID, type and name (a talkgroup or ID as its name when it has none)
void ui_new_contact(const ui_target_t *t);
#endif
// Talk to a target: temporary (SELECT) or permanent (long SELECT); goes Home and says what happened
void ui_talk(const ui_target_t *t, bool permanent);
// The board has a key for this action (as a short or a long press)
bool ui_has_action(uint8_t action);
// A setting the UI acts on itself changed (brightness, hints, large text, theme, lock, Home keys, ...)
void ui_apply_setting(uint8_t id, int32_t v);
// Scan on / off (quick 7, Tools 1, long SK2), with a toast that says what scans: the zone, or the band in the VFO
void ui_scan_toggle(void);
void ui_monitor_toggle(void);	// a side key set to Monitor toggle: what quick tile 5 does
void ui_split_key(void);	// a side key set to Talkaround/Rev: repeat, talkaround, reverse in turn
void ui_scan_skip(void);	// a side key set to Scan skip: skip the channel that stopped the scan
// Actions for the last caller (CONTEXT on Home), or a toast when there is none
void ui_open_caller_actions(void);
// A list row's number key ('1'..'9', '0')
void item_num_set(ui_item_t *it, uint16_t n);

#if CONFIG_DUAL_WATCH
// Dual watch (ui_dual.c, docs/ux/dual-watch.md)
void ui_dual_reset(void);			// at ui_app_init
bool ui_dual_start(const ui_dual_ref_t *b);	// A = the channel on view, B = b; false with a toast when it can't
void ui_dual_stop(void);			// off, staying on the selected channel
void ui_dual_select(uint8_t pane);		// PTT and the keys on pane 0 (A) or 1 (B)
void ui_dual_ab_key(void);			// the A/B key: the other channel (a toast when the watch is off)
bool ui_dual_zone_step(int dir);		// the zone keys: the selected channel's zone (false: the watch is off)
bool ui_dual_zone_home(void);			// the Home zone key: the selected channel to the first zone (same)
void ui_dual_key(void);				// the Dual watch key: on (the last B, or the picker) / off
bool ui_dual_home_key(const input_event_t *ev);	// Home's keys while it runs (true: used)
bool ui_dual_tick(const radio_view_t *v, uint32_t now);	// true: redraw
const radio_view_t *ui_dual_view(const radio_view_t *v);	// the view with the selected channel's settings
void ui_dual_back(void);			// Back on Home with nothing to clear: twice stops the watch
bool ui_dual_vfo_key(void);			// the VFO key: the selected channel to / from the VFO (false: off)
#endif

// Filtered lists: row i -> raw index; the filter text
uint16_t ui_filter_count(void);
uint16_t ui_filter_raw(uint16_t i);
const char *ui_filter_text(void);
void ui_filter_reset(void);
void ui_filter_rebuild(void);
void ui_menus_save_failed(void);	// a codeplug write failed: what waited for it is dropped (ui_menus.c)
#if CONFIG_KEY_FILL
// Start key fill on this channel and open its screen: receive (key < 0) or send stored key `key` to dst (ui_menus.c)
void ui_kf_open(int32_t key, uint32_t dst);
// Group key fill (docs/spec/group-key-fill.md 7): receive (key < 0) or send stored key `key` on the channel on view
void ui_gk_open(int32_t key);
#endif
#if CONFIG_OTAR
// Every UI pass (ui_app_tick, ui_menus_net.c): a net just started asks for its PIN; a take over waiting is shown over
// screen top (otar.md 58.1). True: the backlight wanted
bool ui_net_poll(uint8_t top);
#endif
#if CONFIG_LONE_WORKER
// Every UI pass (app_tick, ui_menus_lone.c): lone worker's watch over screen top; UI_LONE_*: the backlight wanted, the
// screen redrawn (its countdown), a beep and a buzz
#define UI_LONE_WAKE	0x01u
#define UI_LONE_DRAW	0x02u
#define UI_LONE_ALERT	0x04u
uint8_t ui_lone_tick(uint8_t top, uint32_t now);
#endif
#if CONFIG_GROUP_KEY_FILL
// Privacy > Generate a key (group-key-fill.md 8.2): a key saved opens its details (app_tick, on the Generate screen)
void ui_kg_poll(void);
#endif
#if CONFIG_CHANNEL_LIST || CONFIG_ZONE_EDIT || CONFIG_OTAR
// Go to channel num: in the zone in use if it holds it, else the first zone that does; Home then. False, with nothing
// said: no zone holds it, or it is locked out (a trunked channel whose system isn't set up says so)
bool ui_tune_channel(uint16_t num);
#endif
#if CONFIG_ZONE_EDIT
// A list shows again, or the codeplug changed under it (ui_menus.c): the zone editor's focus follows its change
void ui_menus_resume(void);
// The codeplug changed and no zone change of ours is queued: the editor's screens read their zone again
void ui_menus_codeplug(void);
#endif
#if CONFIG_ZONE_WRITE
// Zone indexes moved (zone_edit_map from..to; the zone editor's or an import's): the stack's zone screens follow;
// returns the new top (sp)
uint8_t ui_menus_zones_moved(ui_frame_t *stack, uint8_t sp, uint32_t from, uint32_t to);
#endif

// T9 (ui_find.c): the key that types c (letters, digits; others 0xFF)
uint8_t ui_t9_key(char c);
// Does any word of text start with the keys typed (digits '0'..'9')? Digits in the text match themselves
bool ui_t9_match(const char *text, const char *keys);
// Find: rerun the search for ui_st query; the screen's rows
void ui_find_run(void);
void ui_find_set(const char *q);
const char *ui_find_query(void);

// Recent (ui_app.c): newest first
#define UI_RECENT_MAX	12
typedef struct {
	uint32_t src, dst;
	bool group, out, to_us;
	uint32_t ms;
	char name[CODEPLUG_NAME_LEN + 1];	// the other station's (or the talkgroup's, for calls we made) name
	bool gps_range;		// the caller sent its position (ETSI GPS Info) and ours was known: how far, which way
	uint16_t gps_bearing;
	uint32_t gps_dist_m;
} ui_recent_t;
uint8_t ui_recent_count(void);
const ui_recent_t *ui_recent_get(uint8_t i);
// The recent entry as an actions target (the caller of a heard call, the target of one we made)
void ui_recent_target(const ui_recent_t *r, ui_target_t *t);
// Name of a contact by ID from the codeplug ("" if none); talkgroup = a group contact
bool ui_contact_name(uint32_t id, bool group, char *out);

// Diagnostics, emergency, banners (ui_app.c)
#if CONFIG_DMR_TRUNK
void ui_incoming_call_draw(void);
bool ui_incoming_call_key(const input_event_t *ev);
#endif
void ui_emergency_draw(void);
bool ui_emergency_key(const input_event_t *ev);
void ui_diag_draw(void);
bool ui_diag_key(const input_event_t *ev);
void ui_home_draw(void);
bool ui_home_key(const input_event_t *ev);
#if CONFIG_DMR
bool ui_talk_step(int dir);	// Up / Down set to Talk target: the next talk target (false: nothing to step through)
#endif
void ui_quick_draw(void);
bool ui_quick_key(const input_event_t *ev);
void ui_quick_enter(void);
void ui_volume_draw(void);
bool ui_volume_key(const input_event_t *ev);

// The crash log after the restart (ui_menus.c, CONFIG_CRASH_SCREEN): the prompt or the automatic report, and the
// report's end as a toast. reset at ui_app_init, tick every UI tick
void ui_crash_reset(void);
void ui_crash_tick(uint32_t now_ms);

// Text helpers
void ui_sb_target(char *buf, size_t len, const ui_target_t *t);	// "TG 91 World", "Joe 9991234"
void ui_sb_age(char *buf, size_t len, uint32_t ms);

#endif
