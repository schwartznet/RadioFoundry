<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# Key PIN

The key PIN is an optional 4 to 8 digit PIN the radio asks for before it opens its key management: Settings > Privacy
(the stored keys, the key's settings, Zeroize all, the wipe code's settings) and Tools > Net > Key fill (sending and
receiving a key, Generate, the group key, OTAR, Net and everything a net control does from it). Commercial radios
guard key management with a password in the same way. Someone holding a radio without the PIN can still use it (talk,
listen, change channel) but can't send the net's keys to another radio, look at the stored keys or manage the net.
Status: built and host-tested (`keypinTest`, the UI flow tests); untested on a radio. Switch: `CONFIG_KEY_PIN`.

The radio never shows a key's bytes, only check values ([key-check.md](key-check.md)): "seeing the keys" means these
screens, and what can be done from them.

## 1. Files

| Item | Where |
|---|---|
| The PIN's hash, set / check / clear, the back-off, settings lost with keys stored (5.1) | `core/keypin/keypin.c` (`keypin.h`; the back-off's times are header only) |
| At start-up: the look for lost settings (5.1), a wipe owed (4.1) | `core/app/app.c` (`keys_stored`, `keypin_lost_check`, `zeroize_boot`) |
| Stored | `settings_t.kp_*` (`core/settings/settings_fork_fields.h`, [settings-fork.md](settings-fork.md) 4) |
| For the UI | `core/ui/ui_svc_keypin.c` (`ui_svc_keypin_*`, `ui_svc.h`) |
| The gates, the unlock and its lifetime | `core/ui/ui_app.c` (`ui_push`, `kp_key`, `kp_open`) |
| Which screens are guarded, the PIN screen, the Privacy row | `core/ui/ui_menus.c` (`ui_kp_guarded`, `key_pin_screen`) |
| Debug link | `core/debuglink/debuglink_view.c` (the `link` section, 8); the refusals (10.3) in `debuglink.c`, `dl_chip.c` (`dl_keypin_refuses`), `debuglink_cpkv.c`, `debuglink_crash.c` and `core/stubentry/stub_load.c` |
| Unlocked, for every task | `core/keypin/keypin_state.c` (`keypin_open`, `keypin_guard`; RAM only) |
| What the cable sees and writes | `core/codeplug/codeplug_kv.c` (`codeplug_kv_read`, `codeplug_kv_redact`, `codeplug_kv_commit`), `codeplug_kv.h` (`codeplug_kv_secret`, `codeplug_kv_guarded`), `core/cps/cps_openfw.c` (areas 1 and 5) |
| A zone share while locked | `core/codeplug/zone_import.c` ([zone-share.md](zone-share.md) 5.6) |
| Codeplug Editor | `site/static/js/codeplug/channelmodes.js` (`keyHidden`), `site/static/js/editor/modesview.js` |

## 2. The PIN and its hash

4 to 8 digits, set in Settings > Privacy > Key PIN: typed twice, the same both times. The radio keeps a salted hash,
never the PIN:

```
hash = first 16 octets of SHA-256( "RFKP1" | UID | salt | length | PIN )
```

| Field | Octets | Value |
|---|---|---|
| Label | 5 | ASCII `RFKP1` |
| UID | 12 | The MCU's 96-bit unique ID (`hal_system_t.chip`, `uid[0]` first, each word little endian); 12 zero octets on a board without one |
| Salt | 4 | Little endian, chosen when the PIN is set: the uptime in ms mixed with the previous salt (the HAL has no random source) |
| Length | 1 | The number of digits, 4 to 8, so `1234` and `12340000` can't share a hash |
| PIN | 4-8 | The digits in ASCII |

The compare is constant time, and the PIN typed and the hashes are zeroed on the stack after use. It is the
emergency wipe's construction ([zeroize.md](zeroize.md) 2) with its own label, built on its own: the key PIN doesn't
need `CONFIG_ZEROIZE`.

**Where.** In the settings store, not the codeplug, for the reason the wipe code is ([zeroize.md](zeroize.md) 2): a
codeplug is copied to other radios, a PIN in it would travel with it.

## 3. Unlocked, and for how long

The radio is locked at start-up. Typing the right PIN unlocks it; it locks again at the first of:

- the Home screen shown (Back to Home, long Back, or anything else that goes Home);
- the key lock engaging (long `*`, a side key, auto lock);
- 5 minutes without a key press (PTT is not one: talking doesn't keep it unlocked). A key fill that waits for the
  other radio or for the code's answer counts as use (`ui_kf_busy`): each of its waits has its own time-out
  ([key-fill.md](key-fill.md) 5: 5 minutes listening, 2 minutes at the code), so the 5 minutes start when it ends.
  Until 2026-11-29 the lock ended a receiver left waiting, without saying why. A fill still asking for random key
  presses waits for the user alone and doesn't count;
- a restart.

When it locks with a key screen on top (the 5 minutes, the key lock), the radio goes Home: the stored keys' check
values or the member list don't stay on the display of a locked radio (`kp_hide`, `ui_app.c`; until 2026-11-29 the
screen stayed and only its keys asked for the PIN).

The unlock is in RAM only (`keypin_state.c`), never stored. It is one byte, and so is the RAM copy of "a PIN is set":
each is written whole, which is atomic on every MCU built for, so the host paths on other tasks read them without a
lock (10). A Zeroize all confirmation left open when the PIN locks again stays (a wipe is followed to its end on its
screen) and asks for the PIN at the next key (6), Back still cancelling.

## 4. The back-off

The first 3 wrong PINs in a row cost nothing. After them each further try waits, from the last wrong one: 30 s, then
1, 2, 4, 8 minutes, then 15 minutes for every one after. While a wait runs, OK doesn't try the PIN at all (not even the
right one) and says how long is left; the PIN screen says it too. The right PIN starts the count again.

The count of wrong PINs is stored (`kp_flags` bits 4-7, saturating at 15), so switching the radio off and on doesn't
reset it; after a restart the wait counts from start-up. The debug link can inject key presses
([debuglink.md](debuglink.md) 3.4), so this back-off is what limits guessing through it: at 15 minutes a try, 10,000
four-digit PINs take over three months.

**Counted before it is compared.** `keypin_try` counts every try as a wrong one and stores the count in the flash
(`settings_flush`: the record written and read back, on the UI task) before it hashes and compares the PIN. Only then
does the radio say right or wrong, on the screen and in the debug link's `keypin.unlocked`. So a rig that cuts the
power the moment it sees "wrong" finds the try counted at the next start; cutting it during the save tells it nothing,
the PIN not having been looked at yet. The right PIN sets the count back to 0, saved at the next settings poll: a
power cut in that tenth of a second leaves one try counted, never one too few.

| Case | What happens |
|---|---|
| The save fails on a radio that has a settings area | The PIN isn't compared and the try isn't counted (`KEYPIN_UNSAVED`): the PIN screen says "Couldn't save: try again", not "Wrong PIN" |
| No settings area (the settings, and the PIN with them, are in RAM until the restart) | Counted in RAM, compared as before |
| The count is at 15 | Nothing to store: no write |
| A detour's hold ([debuglink.md](debuglink.md) 7.4), which saves nothing and whose release puts the settings back | The key PIN's fields are no part of it (`settings.c`, `kp_through`): a try is stored during the hold, and the release keeps the fields as they are. The mark of a wipe owed (4.1) goes with them |

Flash wear: one settings save for a wrong try, two for the right PIN (the count, then its reset). The back-off limits
the first; the second is once per unlock.

### 4.1 Zeroize after N wrong PINs

Settings > Privacy > **PIN zeroize after**: Off (the default), 5 wrong or 10 wrong (`settings_t.kp_wipe`; the row after
Key PIN, behind the PIN like the rest of Privacy; in a build with the emergency wipe, `CONFIG_ZEROIZE`). With it set,
the Nth wrong PIN in a row wipes every key and keeps the channels: the keys-only wipe, the one Zeroize all and the
wipe code's Zeroize after run ([zeroize.md](zeroize.md) 3.2), then the restart. The radio says "Too many wrong PINs:
zeroizing" and goes Home. The PIN and this setting stay (the keys-only wipe keeps them, 5). Radio silence ends
with this wipe ([radio-silence.md](radio-silence.md) 4): its Off is behind the PIN that stays. The count stays at
N until the wipe is done: the wipe's last save sets it to 0 with the mark below. Until 2026-11-29 the Nth try set it
to 0 itself, so a power cut before the wipe could buy N fresh tries with no wait.

| Case | What happens |
|---|---|
| The right PIN before the Nth wrong one | The count starts again, as for the back-off |
| A further wrong PIN before the wipe has run (it failed, or the power was cut and the start's wipe failed too) | The back-off's wait first, then "wipe" again |
| The Nth wrong PIN under a detour's hold | The mark is stored with the count during the hold and kept by the release (4) |
| The back-off | Unchanged: 5 wrong PINs take at least 1.5 minutes, 10 about 45 minutes |
| Power cut at the moment of the Nth wrong PIN | `keypin_try` sets the mark of a keys-only wipe owed (`otar_wipe_pend`, [otar.md](otar.md) 32; the field is in every build) in the save that stores the count, flushed before it answers. A radio that starts with the mark wipes then, with OTAR or without: the start-up task runs the wipe before the UI, the keypad and the cable start (`zeroize_boot`, [zeroize.md](zeroize.md) 4.6), then the radio restarts. Until 2026-11-29 only a build with OTAR read the mark at the start; without OTAR, cutting the power in that instant kept the keys |
| The right PIN at count N-1, then a power cut within the settings poll (a tenth of a second) | One try stays counted (4), so the count reads N-1 + 1 at the start: nothing is wiped by the count alone, only by a wrong try |
| Turning the PIN off | The setting stays, and counts again once a PIN is set |

Injected key presses (the debug link) meet the same rule: with it set, guessing through the keypad ends at N.

## 5. Stored

| Field | Octets | Value |
|---|---|---|
| `kp_flags` | 1 | Bit 0 a PIN is set; bit 1 the settings were lost with keys still stored (5.1; was reserved, an older record reads 0); bits 2-3 reserved (0); bits 4-7 consecutive wrong PINs (4), saturating at 15 |
| `kp_wipe` | 1 | Wipe the keys after this many wrong PINs in a row (4.1): 0 off, 5 or 10. Was reserved: an older record reads off |
| `kp_reserved` | 2 | 0 |
| `kp_salt` | 4 | The salt (2) |
| `kp_hash` | 16 | The hash (2) |

Appended at offsets 608-631 of `settings_t`, in the fork's settings record ([settings-fork.md](settings-fork.md) 4): a record from before reads 0, no PIN. The emergency
wipe of keys and codeplug clears it (`settings_defaults`). The keys-only wipe and Zeroize all keep it: the radio's
owner still chose it.

**Factory reset.** It resets the settings, the PIN with them, and never touches the codeplug, so the keys stay: a
radio with a PIN and keys would come back with the keys and no PIN. So with a PIN set, Settings > Advanced > Factory
reset asks for the PIN first, also on a radio that is unlocked right now (a PIN typed for this, `SA_RESET`), its
question says "The key PIN goes too; keys and channels stay", and the question is a key screen (`ui_kp_guarded`):
left open when the PIN locks, the radio goes Home. Until 2026-11-29 two presses removed the PIN and left the keys,
from the keypad or by injected keys. An owner who forgot the PIN wipes the radio (the emergency wipe, or the vendor's
update mode) and loads the keys again.

### 5.1 Settings lost with keys still stored

The PIN is in the settings store, the keys are in the codeplug. A settings ring found damaged, or holding only
another firmware's records, reads as the defaults: no PIN. Until 2026-11-29 the radio then came up with its keys and
no lock. Now it never drops the PIN silently while keys remain.

**When.** At start-up, after the settings are read (`app.c`):

| The settings load | Keys in the codeplug settings area (a system secret or a traffic key, 10) | The radio |
|---|---|---|
| A set of ours (`loaded`, `upgraded`) | any | As stored: the PIN that is set, or none |
| The defaults over a blank ring (a new radio: only the ownership mark) | any | No PIN, open. Nothing was lost |
| The defaults over a ring that holds something: records that aren't ours, records of a layout it can't read, torn slots (`settings.lost`, [settings-store.md](settings-store.md) 2.2) | none | No PIN, open: nothing to guard |
| The same | some | **Locked** |
| Another firmware's settings area, or ours damaged until no record is valid (`settings.load=foreign`) | none | No PIN, open |
| The same | some | **Locked** |

**Locked** means what a set PIN means while it isn't typed: the key screens ask (6), the cable is guarded
(`keypin_guard`, 10), Factory reset asks for the PIN (5). But no PIN opens it: there is none, and a new one can't be
set (`keypin_set` refuses). The PIN screen says "Settings lost: hold OK to zeroize". A press says "Hold OK to
wipe the keys". OK held runs the keys-only wipe ([zeroize.md](zeroize.md) 3.2): every key goes, the channels stay,
the radio restarts open with no PIN, and the owner sets a PIN and loads the keys again. The emergency wipe of keys
and codeplug ends it too. Nothing else does: the firmware has no settings restore that could bring the old PIN back.
One gate is left open: the Radio silence side key ends silence without the PIN screen (6), since no PIN could be
typed there, and the wipe from the PIN screen ends radio silence too.

**Stored.** `kp_flags` bit 1 (`SETTINGS_KP_LOST`), set at that start and saved at the next settings poll, so the
first record written after the loss carries it and every later start is locked by the record. A power cut before
that save changes nothing: the ring still reads as lost. A wipe clears the bit only when the keys' step went
(`zeroize_run`). At a start where the bit is set and no key is stored any more, it is cleared. A detour's hold keeps
it (the key PIN's fields are no part of a hold, 4).

**Another firmware's settings area.** The radio saves nothing there until it is claimed
([settings-store.md](settings-store.md) 5), so the mark stays in RAM and each start finds the same again. A wipe
can't write that storage either. So OK held on the PIN screen claims the area first, then wipes the keys: the owner
asked for it under "Settings lost", and the claim erases only the settings ring and the journal. The debug link's
claim is refused on a locked radio (10.3), as is the read `rfoundry_debug.py storage claim` makes before it: on such
a radio the wipe from the PIN screen is the way.

The lock holds through that claim and wipe, whenever the power is cut:

| The cut falls | The next start finds | The radio |
|---|---|---|
| In the claim | The area still another firmware's, or a ring of ours with one torn slot and no set: the claim writes a slot with only our magic before it erases the ring, so the ring never reads as a new radio's ([settings-store.md](settings-store.md) 5) | Locked again: `settings.lost` with keys stored. OK held starts over |
| After the claim's save, before the wipe's mark | A set of ours with the mark of lost settings (the live settings are saved into the claimed ring at once) | Locked by the record |
| In the wipe | The same set with the wipe's mark, saved before the first key goes ([zeroize.md](zeroize.md) 4.6) | Wipes by itself before the UI starts |

Until 2026-11-29 the claim left a blank ring of ours and the wipe saved nothing before the keys went: a cut right
after the claim gave a radio that started open, with no PIN and its keys still stored, and a cut before that cost
nothing, so it could be tried again. When the claim fails (a sector that doesn't erase) the wipe reports the keys'
step and nothing restarts; the radio says "Zeroize unfinished: service the radio" and stays locked.

**What can't be told apart, and which way it fails.**

- A ring erased blank and a new radio's. Both read as "nothing lost": open. Whoever can erase the flash raw can read
  the keys raw too (9), so this guards nothing an attacker hasn't got already.
- A radio that lost its settings and had a PIN, and one that lost them and never had one. Both lock when keys are
  stored: an owner who never set a PIN wipes the keys and loads them again. The safe side.
- A new radio whose very first save was cut by the power (the mark and one torn slot) with keys already loaded by
  cable. It locks. The safe side again, and a rare one.

**Builds.** Only with the emergency wipe (`CONFIG_ZEROIZE`), which is the way out. A build with the key PIN and
without the wipe behaves as before: lost settings come up with no PIN.

**Debug link.** `keypin.lost=1` in the `link` section (8); `keypin.set` reads 1 and `keypin.unlocked` 0.
`rfoundry_debug.py` then says to wipe the keys on the radio, not to unlock it.

## 6. The gates

While a PIN is set and the radio is locked:

| Way in | What happens |
|---|---|
| Settings > Privacy (the Settings list, the Privacy row or its digit) | The PIN screen, then Privacy |
| Find, a Privacy setting by name (`ui_open_setting`) | The PIN screen, then Privacy on that setting's row |
| Tools > Net > Key fill | The PIN screen, then Key fill |
| A key screen already open when the PIN locked again (5 minutes, the key lock) | The radio goes Home (3). The Zeroize all question stays: Back works as ever, any other key asks for the PIN first, does nothing else, and the right PIN goes back to it |
| Settings > Advanced > Factory reset | The PIN screen, also while unlocked, then the question (5) |
| Net > Leave the net, Sanitize the net and its Sanitize this radio ([otar.md](otar.md) 40) | The question and its held OK, then the PIN screen, also while unlocked; the right PIN does it, back on the Net screen (`ui_kp_ask_then`) |

One central check does it, in `ui_push`: a push of a guarded screen from a screen that isn't one opens the PIN screen
instead, and the screen asked for follows the right PIN with its argument (and, for Find, its focused row). The guarded
screens (`ui_kp_guarded`) are Settings > Privacy and every screen it or Key fill opens: Stored keys, Send this key, the
key fill session, the group key and Generate, OTAR, Net, Roster, Rekey status, a member and its location, Roll call,
the Zeroize code screen, Zeroize all and the Key PIN screen when it sets or changes the PIN. A push from one guarded
screen to another isn't asked again: inside them every key but Back already went through the PIN (the last row above).

**Weakening a channel.** Outside the key screens, what would make a channel talk in the clear or under another key
asks for the PIN too (injected key presses meet the same gates):

| Where | While a PIN is set and locked |
|---|---|
| The channel editor on a channel of a kind (a tag: AES, and every other kind, since the generic layer doesn't know which encrypt), stored or a copy of one | The rows are shown and the list scrolls; Go to channel and Zones work. OK on any other row, and every save (hold OK, Save, Save as new, the "settings will be removed" answer), opens the PIN screen (`ced_kp_ask`); the right PIN comes back to the editor with its changes |
| The channel editor on a plain channel | Edited and saved as ever. The AES key and Encrypted only rows ask first; a channel the Mode row made one of a kind asks at the save |
| The quick menu's Privacy | On at once. Off goes to Settings > Privacy through the PIN screen, whatever the unlock (Home is always locked) |
| Back on Home ("Changes undone") | Doesn't turn privacy off |
| The Radio silence side key ([radio-silence.md](radio-silence.md) 4) | On at once, on any screen. Off opens the PIN screen over the screen the key was pressed on: Radio silence is a Privacy row, and ending it makes the radio answer and beacon again. The right PIN ends silence with no second press ("Radio silence off") and goes back to that screen; Back or a wrong PIN leaves silence on. Unlocked (inside the key screens), off at once. Until 2026-11-29 the side key ended silence with no PIN. Under "Settings lost" (5.1) off at once: no PIN exists. A forgotten PIN: the wipe after N wrong PINs ends silence (4.1); the other ways out are in [radio-silence.md](radio-silence.md) 4 |

Not reachable, so not gated: the radio has no delete for a channel; a temporary mode change, the VFO copy and the debug
link's RADIO ops for them are refused by the radio core on a channel of a kind; saving temporary changes keeps the
tag; Generate and the group key make an AES channel from the key screens.

Not gated:

- **The emergency wipe.** Its code and `#` on Home or while locked ([zeroize.md](zeroize.md) 3) open its own screen,
  which is not a key screen: a wipe never waits for a PIN, and a radio about to be lost is wiped as before.
- **A zone share's offer.** Its screens aren't key screens. Import asks for the PIN only when the offer has channels
  of a kind or the zone it updates has tagged ones, and then imports whole; an import that starts locked leaves every
  tagged channel as it is and brings none ([zone-share.md](zone-share.md) 5.6).
- **Anything arriving over the air.** No incoming key fill, group key or OTAR message opens a screen: receiving a key
  needs the user to open Receive a key or Receive group key first (behind the PIN), and a net control's OTAR messages
  (rekey, roster, wipe, silence, location) are handled by the OTAR service without the UI, under the net's own keys and
  each radio's Remote controls ([otar.md](otar.md) 7). They expose nothing on the screen and stay as they are.
- **Using the keys.** An AES channel talks and listens with its key as before: the PIN guards managing keys, not
  using them.

## 7. Setting it

Settings > Privacy > **Key PIN** shows Off or On (the row before Radio silence). Opening it:

- **Off:** New PIN: 4 to 8 digits, OK, then the same again ("Again"), OK. The same twice: "Key PIN set", back to
  Privacy, and the radio is unlocked (its owner is already past the gate). Different: "Not the same: type the PIN
  again", from the start.
- **On:** Change PIN (a new PIN, typed twice, as above) or Turn off ("Key PIN off"). Both need no PIN typed again:
  the screen is behind the gate already. Turn off takes OK held ([ui.md](ui.md) 2.6): it removes the gate itself, and
  a press says "Hold OK to turn the PIN off".

A new PIN is in the flash before "Key PIN set" is said (`keypin_set` flushes the settings and reads the record back;
turning it off flushes too): a radio switched off right after starts with the PIN it showed. A save that fails leaves
the PIN as it was and says "Couldn't save: try again".

On the PIN screen digits are shown as `*`, Back takes the last one back and with none typed leaves (the screen asked
for stays shut), OK takes them; fewer than 4 says "The PIN has 4 to 8 digits" and isn't a try. A wrong PIN says "Wrong
PIN", and once the back-off runs "Wrong PIN. Wait 30 s". The row is dimmed on a radio without digit keys.

## 8. Debug link

The `link` section of GET_VIEW ([debuglink.md](debuglink.md) 3.7) has `keypin.set` (1 a PIN is set),
`keypin.unlocked` (1 while the right PIN has been typed and it hasn't locked again), `keypin.wrong` (the
consecutive wrong PINs) and `keypin.lost` (1 when the settings were lost with keys still stored, 5.1: `keypin.set`
reads 1 then, and no PIN unlocks). Never the PIN or its hash.

## 9. What it doesn't protect

- **A cable while the radio is unlocked.** Once the right PIN is typed on the radio, every cable path sees and loads
  keys as without a PIN (10): that is how the owner backs keys up or loads them on purpose. It locks again as in 3.
- **A flash dump with a debugger** (SWD, or the chip desoldered): the keys are in the flash in plain text
  ([settings-store.md](settings-store.md) 3.1), whatever the PIN.
- **Brute force from a flash dump.** Whoever has the flash has the salt, the UID and the hash, and tries every PIN
  offline in a moment: 10,000 for four digits, 100 million for eight. The back-off (4) only limits tries made through
  the radio's keys or the debug link. The hash keeps the PIN from being read at a glance, nothing more; a longer PIN is
  better.
- **Someone who watched the PIN typed**, or a radio left unlocked on a key screen for less than 5 minutes.
- **The radio's own update mode.** The vendor loader a radio enters with keys held at power-on runs before this
  firmware and outside it: whoever starts it can write another firmware, and where that loader reads flash, read it.
  The PIN guards the firmware's own way into a loader (the debug link's STUB, the ROM loader, 10.3), not this one.
- **A look-alike channel.** Neither a locked cable nor the keypad can change a channel that has a tag (6, 10.2), but
  either can add a plain channel with the same name and frequency and put it in a zone, or take the tagged one out.
  A zone share can do the same: while locked it changes no tagged channel and brings none ([zone-share.md](zone-share.md)
  5.6), but it can add a zone of plain channels. Home shows the mode and the lock of the channel selected.

## 10. The cable

While a PIN is set (or the settings were lost with keys still stored, 5.1, where nothing unlocks but a wipe of the
keys) **and** the radio is locked (`keypin_guard`), no host path hands out key material, takes new keys,
changes who gets the keys or which channels use them, or hands the cable the radio's memory or its processor. With no
PIN set, or once the right PIN is typed on the radio (until it locks again, 3), every path works as before, so the
owner can back up and load keys, and flash, on purpose. Secrets are the system secrets (keys 0x0300-0x03FF) and the
traffic keys (0x1900-0x1CFF) of the codeplug settings area ([codeplug-settings.md](codeplug-settings.md) 3,
[channel-modes.md](channel-modes.md) 8). The basic privacy keys are in the settings store, which no cable path reads as
a codeplug; its raw reads are refused (10.3).

**Guarded records** (`codeplug_kv_guarded`) hold no secret, so a locked cable still reads them as stored, but it can't
change, add or remove one (10.2, 10.3):

| Keys | Record | Why |
|---|---|---|
| 0x0400-0x07FF | Channel tags ([channel-modes.md](channel-modes.md) 2): a channel's kind, system, key reference, encrypted only | A tag changed or removed leaves a channel that talks in the clear, or under another key |
| 0x1D00-0x1DFF | Zone tags (reserved, [channel-modes.md](channel-modes.md) 5.6) | The same, for a zone |
| 0x1E00-0x1E3F | The OTAR roster ([otar.md](otar.md) 18): each member's DMR ID, rank, flags and public key. No private key: those are in the settings store | A net control sends the net's keys to every member on it, and a member obeys the net controls on it: a radio added by cable would be sent the keys, or could rekey and wipe |

Not guarded, and written by a locked cable as before: system records and entries (0x0100-0x02FF: a change can stop a
channel from transmitting, never make it talk in the clear, since an AES channel refuses an over it can't encrypt),
a kind's radio-wide record, targets and target lists, the Tier III records, the scalar settings, and every channel
without a tag, zone, contact and list of the open-firmware layout.

### 10.1 What a codeplug read sees

One function shapes the area's bytes for every host path, `codeplug_kv_redact`. Each path reads its image bytes from
the flash through `codeplug_kv_read`, which reads and redacts under one hold of the storage lock (the live VFO's
overlay follows): the CPS shim's area 1 and 2 reads, the fast codeplug protocol's READ and SUMS (also over the debug
link's CODEPLUG command, 0x1C) and TFTP's `codeplug.bin`. Every rewrite of the area runs under that lock, so the
layout the redaction walks is the one the bytes were read in: a tag saved or a key stored by another task between
the two would move the entries and leave a key's octets where the redaction no longer looks. The lock is held for one
read (a chunk, at most a sector), not while the bytes go out; a rewrite between two chunks gives the host a mixed
image whose CRC fails, each chunk still redacted.

| Bytes | As the cable sees them |
|---|---|
| A system secret's value | Every octet 0 |
| A traffic key's value | Octets 0-4 kept (system, algorithm, key ID, flags: which key it is), the key's octets 0 |
| The header's data CRC (offset 8) | The CRC of the data as shown, so the area still checks and parses |
| Past the data, to the sector's end | 0xFF |
| Everything else | As stored: the layout, every other key, the lengths |
| An area that isn't valid (damaged, a later version) | The whole sector 0xFF: its secrets can't be told apart |

The pattern is all zeros: a real key of all zero octets is no key anyone uses, and the Codeplug Editor shows such a
value as **Hidden (radio key PIN)**. Reads of any size and offset see the same bytes (the CPS shim reads 32 at a time).
A key's check value can't be shown for a hidden key (it is computed from the key); the radio's own Stored keys list
still shows it. A hidden key is never stored again, by any path, locked or not (10.5).

### 10.2 What a codeplug write does

Every path (the CPS shim, the fast codeplug protocol, TFTP) commits every sector through `codeplug_kv_commit`, which
merges first while locked, in the sector the path already holds (no buffer of its own). In the area's sector, for the
secrets and the guarded records alike (`codeplug_kv_locked`):

| The file's area has | Kept |
|---|---|
| A secret the radio holds, hidden (all 0) | The radio's value: a read, edit and write while locked loses no key |
| A secret or guarded record the radio holds, with another value | The radio's value: loading keys, changing the roster or a channel's tag needs the PIN |
| A secret or guarded record the radio doesn't hold | Not added |
| No entry for a secret or guarded record the radio holds (deleted) | The radio's, appended to the area |
| Every other key | As the file has it, as without a PIN |

In every other sector, **a channel number that has a stored tag keeps its stored record and its in-use bit**, where
they lie in the sector (a record across two sectors keeps each part). A tag counts only while the record under it is
the one it was written for ([channel-modes.md](channel-modes.md) 2.3): renamed, opened for TX, made FM or dropped
from the in-use bitmap, the record would leave a plain channel that talks in the clear, with the tag untouched. So a
tagged channel is frozen whole while locked, of any kind (the generic layer doesn't know which kinds encrypt); every
channel without a tag, and everything else in those sectors, is written as the file has it. A stale tag the radio
keeps as found freezes its channel number too.

What the owner sees: a read, edit and write while locked changes everything but the keys, the roster and the tagged
channels. Where the file differs from what the radio kept, the Codeplug Editor's check after the write reports that
the radio's codeplug doesn't match, and says why from what the radio reports, not from the file: it asks the link
view's `keypin.set` and `keypin.unlocked` (8), and for a locked radio says that the radio kept its keys, encrypted
channels and net members, that the rest was written, and that the PIN typed on the radio lets the same write change
those too. A file whose keys are hidden never loads keys, with the PIN typed either (10.5).

The rest of the transfer rule is as before ([codeplug-settings.md](codeplug-settings.md) 6): a file without a valid
area never erases the radio's, a later version's area is never written. A merge that doesn't fit the sector fails the
write (the path reports its usual flash error). While locked, a valid area in the file over a radio without one
brings no secret and no guarded record.

A fast CPS or TFTP commit cut by a power loss is finished at the next start-up after the settings are read and the
PIN state set (`keypin_init`, locked): it merges like any locked write, so a power cut can't load or delete keys. This
fails closed: keys staged by an owner who had typed the PIN are not loaded by the resumed commit, and are loaded again
with the PIN typed.

### 10.3 What is refused

| Path | While locked |
|---|---|
| CPS shim area 1 (raw flash) | Served only inside the EEPROM image or the flash image and clear of the settings store, the journal, the staging and native areas (the keys in the image read hidden, 10.1); any other read refused (`-`). qdmr's and the open-firmware CPS's reads stay inside the images |
| Debug link STORAGE READ | `DL_ST_REFUSED` |
| Debug link STORAGE CLAIM (the erase of another firmware's settings area, [settings-store.md](settings-store.md) 5) | `DL_ST_REFUSED`: the ring holds the PIN and the mark of lost settings (5.1). On a locked radio the owner claims by OK held on the PIN screen. INFO answers |
| Debug link READ_MEM | `DL_ST_REFUSED`: RAM and the program flash may hold keys |
| CPS shim area 5 (the MCU's program flash) | Refused (`-`), as READ_MEM |
| Debug link CPKV SET and REMOVE of a secret or a guarded record (10) | `DL_ST_REFUSED` (GET of a secret is refused always; a guarded record reads) |
| Debug link RADIO op 19 (`DL_OP_DMR_PRIVACY`, a basic privacy key in RAM) | `DL_ST_REFUSED` |
| Debug link STUB BEGIN, DATA and ENTER (also the stub entry's own listener) | `DL_ST_REFUSED` with reason byte 2 (`STUB_REFUSE_KEYPIN`): the RAM monitor it loads reads all of flash and RAM. INFO answers. An ENTER accepted just before the PIN locked again is dropped. To flash, the owner types the PIN on the radio first |
| Debug link REBOOT mode 1 (the ROM loader) | `DL_ST_REFUSED`, reason 6 (`DL_REBOOT_KEYPIN`), checked again before the reset. A normal reboot works: the radio starts locked |
| Debug link CRASH (CLEAR and TEST) | `DL_ST_REFUSED`. The crash view section leaves out the registers and the stack words (`crash.hidden=1`): they are what the crashed code held |
| Debug link CHIP_REG (RF chip and SoC registers, read and write) | `DL_ST_REFUSED`: pins and buses a host could drive to read the data flash |
| Debug link RX2 BRIDGE (the cable handed to the second SoC's loader) | `DL_ST_REFUSED`. INFO and RESTART work |
| Debug link T3 op 14 (AUTH, a staged system's authentication key in RAM) | `DL_ST_REFUSED`, as RADIO op 19 |
| Debug link AUDIO_PROBE, every operation but STATUS (0) | `DL_ST_REFUSED`: it reads and writes the modem chip's registers and RAM (as CHIP_REG), drives pins, and hands out the PCM stream, which carries received voice after decryption. STATUS (levels and counters) answers |
| Debug link SPLIT op 1 (VARIANT, split-duplex builds: raw modem register values for the next key-up) | `DL_ST_REFUSED`, as CHIP_REG. The view (op 2) answers |

The whole-command refusals are one rule, `dl_keypin_refuses` (`core/debuglink/dl_chip.c`), asked by the dispatcher, so
the debug link over the air follows it too. `stubtool.py` and `rfoundry_debug.py` say "the radio's key PIN is locked:
unlock it on the radio" (the STUB and REBOOT reasons; for any other refusal `rfoundry_debug.py` reads the link view's
`keypin.set` and `keypin.unlocked`, 8).

### 10.4 Every host path

What each path can do to keys while locked. "Use" means what a person holding the radio can do with its keys anyway (6).

| Path | Verdict |
|---|---|
| Debug link PING, VERSION, GET_DIAG, RESET_COUNTERS, INFO_CHIP, IDDB, HWOPT, SATELLITE, SNMP, APRS, SPLIT (but op 1), T3 (but op 14), DMR_DATA, WATCHDOG, SUPPORT (text and one hash of the whole image), AUDIO_PROBE STATUS | No key material, no memory. Open |
| GET_VIEW | Text the firmware chose: never a key or the PIN. The crash section hides its registers and stack (10.3). Open |
| GET_LOG | Log lines: none prints a key. Open |
| SCREENSHOT, KEY, PTT, RADIO (but op 19), AIR | Use: the screen never shows a key's octets, injected keys meet the PIN screen and its back-off (4). Open |
| READ_MEM, STORAGE READ, STUB, REBOOT mode 1, CRASH, CHIP_REG, RX2 BRIDGE, RADIO op 19, T3 op 14, AUDIO_PROBE (but STATUS), SPLIT op 1 | Refused (10.3) |
| STORAGE INFO, CLAIM | CLAIM erases only a settings region another firmware left, never one of ours. Open |
| REBOOT mode 0, RX2 RESTART, WATCHDOG tests | A restart: the radio starts locked. Open |
| CPKV | GET of a secret refused always; SET and REMOVE of a secret or guarded record refused (10.3); SET of an all-zero key `DL_ST_BAD_ARG` always (10.5); the rest open |
| T3 op 14 (AUTH) with an all-zero key | `DL_ST_BAD_ARG` always, locked or not (10.5): the key held in RAM stays |
| CODEPLUG (fast protocol), the CPS shim's area 1, 2 reads and writes, TFTP `codeplug.bin` | Read hidden (10.1), written merged (10.2) |
| CPS shim area 5 | Refused (10.3) |
| CPS shim area 9 (radio info), area 10 (the flash chip's security registers: calibration), the control commands (screen text, save, a normal reboot) | No key material. Open |
| TFTP `iddb.bin` | The DMR ID database. Open |
| DETOUR and DMRIP (bench builds) | A detour runs requests through the same dispatcher and rules; the over-the-air key is its own, no traffic key. Open |
| HTTP and `/ws` (status, the view, channel and zone selection, APRS-IS settings, USB network), rigctld, KISS, SNMP | Use and status: no key, no memory, no codeplug. Open |

Not covered: a debugger on SWD or a flash chip read off the board, and the radio's own update mode (9).

### 10.5 A hidden key is never stored

A codeplug read while locked holds each key as hidden: its key octets all 0 (10.1). That file, or the Codeplug
Editor's copy of it, may be written later to a radio that is unlocked, or that has no PIN at all, by any tool. Written
as sent, every key would become an all-zero key, the write would check, and the encrypted channels would go on working
under a key anyone can guess. So the firmware treats all-zero key octets as **no key**, everywhere, whether or not a
PIN is set (`codeplug_kv_hidden`: a system secret whose octets are all 0, a traffic key whose octets after the 5
metadata octets are all 0; an empty value or a traffic key's metadata alone is not one):

| Where | Rule |
|---|---|
| Every codeplug write (`codeplug_kv_commit`: the CPS shim, the fast protocol direct and staged, TFTP, a commit finished at start-up), locked or not | A hidden secret in the file's area keeps the radio's stored value, whole (its metadata too). When the radio holds no such record, or holds an all-zero one itself, the record is dropped, with any later entry of its key |
| Every write of one key (`codeplug_kv_write`: the radio's own key entry, key fill, OTAR, zone import, the debug link's CPKV) | A set that would leave a secret with all-zero key octets fails, and the batch with it. CPKV SET answers `DL_ST_BAD_ARG` |
| Every reader (`codeplug_kv_next`, `codeplug_kv_get`: the key store, the traffic key look-up, a system's secret) | A stored secret with all-zero key octets is passed as if absent, a later entry of its key too: a radio that took such a key from an earlier firmware doesn't use it, and its next codeplug write drops it |
| The debug link's T3 op 14 (AUTH: a staged Tier III system's authentication key, in RAM) | A key of 16 zero octets answers `DL_ST_BAD_ARG` and the key held stays as it is. The empty payload still clears the key. Until 2026-11-29 an all-zero key was taken |

The Codeplug Editor marks a key hidden by the same octets, so the mark lasts through a saved codeplug file and no
file from a locked read is taken for real keys. Unlocked, a write of such a file changes everything else and leaves
the radio's keys as they were; the check after the write then differs in the settings area, and the editor says that
the file's keys are hidden, that the radio kept its own, and to read the radio again.

One limit: a key whose octets are really all 0 can't be stored. No such key should be used.

That holds for a Tier III system's authentication key too (the system secret, [dmr-trunking.md](dmr-trunking.md)
7.10, 12.3). Nothing in the standard's procedure or in this repository's trunking documents names an all-zero K as a
network's default, and a network that authenticates with a key anyone can guess authenticates nobody. So the refusal
stays: the debug link's T3 AUTH refuses 16 zero octets whatever the PSN, and a system whose stored secret is all 0
reads as having no key (the radio answers a challenge "not supported"). One gap is left as found: a stored secret of
16 zero key octets followed by a PSN that isn't 0 is not all 0 and is still read as a key.
