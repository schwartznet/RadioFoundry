<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# Emergency wipe (zeroize)

The emergency wipe erases the radio's keys, and by default its codeplug, when the owner types a 4-digit wipe code and
`#` on Home or while the keys are locked. It is for a radio about to be lost or taken: the keys stored in it are
erased from the flash, not marked deleted, and the copies in RAM are zeroed. Then the radio restarts on the built-in
channels. Status: built and host-tested (`zeroizeTest`, `nandSectorsTest`, `keyFillTest`, the UI flow tests);
untested on a radio. Switch: `CONFIG_ZEROIZE`.

A wipe only reaches the radio. Codeplug files, backups, the Codeplug Editor's autosave in a computer's browser and
any other radio still hold the keys. A group whose radio was lost must still change its keys (6).

## 1. Files

| Item | Where |
|---|---|
| The code, the key sequence, the wipe | `core/zeroize/zeroize.c` (`zeroize.h`) |
| Flash: erase a range, scrub the settings region, purge | `core/storage/storage.c` (`storage_erase`, `storage_scrub_rest`, `storage_ring_erase`, `storage_scrub`, `storage_purge`) |
| The settings ring emptied and saved again | `core/settings/settings.c` (`settings_scrub`) |
| Secrets out of the codeplug settings area | `core/codeplug/codeplug_kv.c` (`codeplug_kv_remove_range`) |
| The codeplug's regions | `core/codeplug/codeplug.c` (`codeplug_wipe`) |
| NAND: superseded copies erased | `drivers/flash/nand_sectors` (`nand_sectors_purge`), `hal_flash_t.purge` |
| RAM in the radio core | `core/radio/radio_sm.c` (`RREQ_ZEROIZE`), `core/radio/radio_nxdn.c`, `core/radio/radio_aes.c` |
| The AES channel's key schedule (`CONFIG_DMR_AES`) | The same request (`radio_aes_wipe`): zeroed, TX refused; the MI sequence stays, so no position is used twice. The second request finds no traffic key left in the codeplug to reload |
| A key fill session (`CONFIG_KEY_FILL`) | `core/ui/ui_svc_keyfill.c` (`zeroize_ram_hook`), `core/support/entropy.c` (`entropy_wipe`) |
| Radio UI | Settings > Privacy rows, the code screen and the wipe screen (`core/ui/ui_menus.c`), the key sequence (`core/ui/ui_app.c`), `core/ui/ui_svc_zeroize.c` |

## 2. The wipe code

Four digits, set in Settings > Privacy > Zeroize code: typed twice, the same both times. The radio keeps a salted hash,
never the code:

```
hash = first 16 octets of SHA-256( "RFZZ1" | UID | salt | code )
```

| Field | Octets | Value |
|---|---|---|
| Label | 5 | ASCII `RFZZ1` |
| UID | 12 | The MCU's 96-bit unique ID (`hal_system_t.chip`, `uid[0]` first, each word little endian); 12 zero octets on a board without one |
| Salt | 4 | Little endian, chosen when the code is set (below) |
| Code | 4 | The four digits in ASCII |

The salt is the uptime in ms mixed with the previous salt when the code is set. It is not random: the HAL has no
random source. The UID and the salt make the hash differ from radio to radio and from one setting to the next, so a
table of hashes made in advance doesn't help.

**What the hash protects, and what not.** There are 10,000 codes. Anyone who reads the flash (a flash reader, the
debug link's read window, the CPS shim's area 1 reads) and knows the format above tries them all in a moment: the hash
keeps the code from being read at a glance, nothing more. The keys the wipe protects sit in the same flash in plain
text (settings-store.md 3.1), so the code is no weaker than what it guards.

**Where.** In the settings store (the fork's record, settings-fork.md 4, `zz_*` fields), not the codeplug. A codeplug is a file people
copy, share and load into other radios: a wipe code in it would travel with every copy (and its hash with it), and a
radio loaded with a group's codeplug would take a code its owner never chose. The settings store stays with the radio.
For the same reason the Codeplug Editor has no wipe code field: the editor writes codeplugs.

Settings > Privacy > Zeroize code clears the code when it is set (the code screen's first choice). A factory reset clears
it, and so does a wipe of keys and codeplug.

## 3. The key sequence

Typed on Home, or on any screen while the keys are locked:

```
d d d d #
```

Four digit presses (short presses), then `#`, the context key (`ACT_CONTEXT`; `#` on every keypad map). Exactly four
digits: a fifth, any other key, a long press or leaving Home starts the count again. On Home in channel mode the first
digit opens Find as usual; the sequence goes on there.

| What | Rule | Why |
|---|---|---|
| Digits | Never taken: each does what it does without the code (Find, the VFO's frequency entry, the lock's toast) | No digit sequence behaves differently, so channel and frequency entry are unchanged and an observer sees nothing until `#` |
| `#` after the code | Taken: Find closes, the frequency typed is dropped, and the wipe (or its confirmation) starts | The code is never also a channel search or a frequency |
| `#` after other digits | Not taken: it does what it does (tunes the VFO entry, Find's action, the lock's toast) | |
| PTT held on FM | Digits are DTMF and go to the radio core; the UI never sees them, so no wipe | A code typed while transmitting would also go on air: it is never sent as DTMF by the wipe, and never matched from DTMF |
| No code set | `#` is never taken | |

While the keys are locked the digits show the lock's toast as before; `#` after the code passes the lock.

### 3.1 Options

| Setting | Values | Default | Stored |
|---|---|---|---|
| Zeroize code | Set, Off | Off | `zz_flags` bit 0, `zz_salt`, `zz_hash` |
| Zeroize what | Everything, Keys only | Everything | `zz_flags` bit 1 set: keys only |
| Zeroize confirm | On, Off | On | `zz_flags` bit 2 set: off |
| Zeroize after | Off, 3, 5, 10 wrong codes | Off | `zz_flags` bits 4-7 |

**Confirm On.** After the code, the wipe screen asks once: **OK** wipes, any other key cancels and goes back (still
locked if it was). One extra press. **Off**: the wipe starts at `#`.

**Zeroize after n wrong codes.** Counted only while the keys are locked: four digits and `#` that aren't the code. On the
nth the wipe starts at once, with no confirmation. Unlocking the keys, or a restart, starts the count again. Not
counted on Home with the keys unlocked, where four digits and `#` are an ordinary frequency entry (`1462#` tunes
146.2 MHz) and counting them would wipe a radio in normal use. It guards a locked radio against someone trying codes;
someone who unlocks it first is not counted.

### 3.2 Clear all keys

Settings > Privacy > **Zeroize all** erases every key on the radio and keeps the channels, zones and contacts: the
privacy slots, the traffic keys (AES and the other modes' keys), their copies in RAM and a running key fill session.
An OTAR net goes with them: the radio's key pair, its keysets and the net's roster (4.1), in a build without OTAR
too. Such a build has no Net screen to leave a net by, so this is how a radio that joined a net under a build with
OTAR is taken out of it there; better, leave the net before installing an image without OTAR.
It runs the same steps as a wipe with Zeroize what at Keys only (4.1, 4.2, 4.5), whatever Zeroize what is set to, and the
radio restarts. It needs no wipe code and always asks first, whatever Zeroize confirm says: **OK** clears, any other key
goes back. A failure shows as for the wipe (4.5), and **OK** tries the keys again.

It is for handing a radio on, or loading a new key set over a test one: the keys go with real sector erases, not by
overwriting a field. As with the wipe (6), copies of the keys in backups and CPS files on a PC are not touched.

## 4. The wipe

A storage job on the housekeeping task (settings-store.md 3.0), like other codeplug writes. The UI shows the wipe
screen while it runs. Steps, in this order:

### 4.1 Keys in the flash

Erased with sector erases, read back blank.

| Keys | Where | Keys only | Keys + codeplug |
|---|---|---|---|
| Traffic keys (0x1900-0x1CFF) and system secrets (0x0300-0x03FF) | The codeplug settings area, EEPROM image 0xE000 ([codeplug-settings.md](codeplug-settings.md), [channel-modes.md](channel-modes.md) 5.4, 7.4) | The two families removed, the rest kept: one journaled rewrite of the area's sector. An area that can't be read as ours (damaged, a later version, the sector buffer taken by a CPS session) or rewritten may hold keys all the same: its sector is erased | The area's sector and its reserved continuation (0xF000) erased |
| Privacy key slots | The settings ring ([settings-store.md](settings-store.md) 3.1) | The slots zeroed in the live copy, then the scrub below | The settings back to their defaults, then the scrub |
| Key names (0x7E40-0x7E5F; [key-check.md](key-check.md) 6) | The codeplug settings area | Kept: a name labels a key slot, not a key, and the slot's next key keeps it (zeroize = keys) | Erased with the area |
| An OTAR net's roster (0x1E00-0x1E3F; [otar.md](otar.md) 13, 31) | The codeplug settings area, as the traffic keys | Removed in the same rewrite. It holds public keys, no secret, but it names who may command the radio: left behind, a net control of the net wiped away would still be listed in the next net the radio joins | Erased with the area |
| The OTAR net in the settings: the radio's key pair and net, its keysets, the randomness pool's seed, the net's channel, its net controls' DMR IDs and message numbers, a withdrawn keyset, an open rekey run, the mark of a net control's wipe still owed ([otar.md](otar.md) 7.5) | The settings ring | Zeroed in the live copy, then the scrub. The radio's own message number is kept (it only goes up). The wipe's mark stays when a flash step failed (4.6). In every build, with OTAR or without: the fields are in every build's settings, key fill keeps the pool's seed without OTAR, and a radio that was in a net under a build with OTAR still holds the rest. Until 2026-11-29 a build without OTAR kept them all through every wipe | The settings back to their defaults, then the scrub |

**The scrub** (`settings_scrub`). Every old settings record holds the keys of its day, so zeroing the live copy and
saving isn't enough. Under the storage lock, in this order:

1. Both journal sectors are erased and read back blank (J1 holds a copy of the last sector the journal rewrote, which
   may be the settings area; J0 a patch transaction's data), and the staging area's non-blank sectors (a TFTP or fast
   CPS image waiting there holds a whole codeplug, settings area included; a pending commit there is dropped)
   (`storage_scrub_rest`).
2. One sector of the ring that holds no page of the set in force is erased (`storage_ring_erase`).
3. The live settings are saved into it from slot 0. Page 0's commit word puts them in force.
4. The sectors that held the old set are erased, then every other sector but the new set's, each read back blank.

The scrub is power-safe: at every instant the ring holds a whole valid set, the old one until step 3's commit word and
the new one after it. A power cut never brings the radio up on its defaults (the key PIN off, the wipe code off), and
the region never looks foreign. After a cut before step 3 completes the radio still has its old settings, the keys in
them included; after a cut in step 4 it has the new ones and some old sectors still hold old records. Neither is
finished at the next start by the store itself: the caller runs the scrub again (a wipe by its mark, 4.6; Leave is
open concern 1 below). When the scrub returns true, no old record is left.

A ring of two sectors with the set in force across both has no free sector: an ordinary save first draws the set
into one. When a step fails (a sector that doesn't erase or a save that doesn't read back), the scrub falls back on
what it did before it was power-safe, because the wipe's promise comes first: every sector of the ring erased
(`storage_scrub`), the ownership mark written (settings-store.md 5), and the live settings saved as the first record
of the empty ring. Only that path has the window without a settings record.

**The ring alone** (`settings_scrub_ring`): steps 2 to 4 without step 1 and without the fallback, for a scrub at run
time that is not a wipe (Leave the net, a removal by the net's authority: [otar.md](otar.md) 32). The journal and the
staging area are not touched, so a codeplug being sent to the radio is not lost. It answers `SETTINGS_SCRUB_BUSY`
and touches nothing under a settings hold (the debug link's detour: the live settings are the detour's, and saving
them would lose the state the release returns to) and while a codeplug write is under way (`storage_write_pending`:
the shared sector buffer taken, or a commit record in the staging area). `SETTINGS_SCRUB_FAILED`: a step failed, a
valid set is still in force, nothing more was erased, old copies may remain. The caller tries again later.

Open concern 1: a power cut between Leave's save and the end of its scrub leaves the key pair's old copies in the ring
until the ring comes round, and nothing asks for the scrub again after the restart (`net.want_scrub` is RAM). Closing
it needs one stored bit ("scrub owed"), set with the Leave and cleared by the scrub.

### 4.2 Keys in RAM

| Copy | Cleared by |
|---|---|
| The radio core's privacy key and type, the call stack's and the data layer's key contexts | `RREQ_ZEROIZE`: privacy off, the copies zeroed, DMR reconfigured |
| The NXDN engine's scramble keys | The same request (`radio_nxdn_wipe`) |
| The settings store's copies (`live`, `saved`, `before`), its slot buffers | `settings_scrub` |
| The storage's shared sector buffer and slot buffers | `storage_scrub_rest` (the scrub's step 1) |
| A key fill session | `zeroize_ram_hook()` (below) |
| The OTAR engine's pair keys, a TEK waiting to be stored, an open rekey run's key, the private key's octets the fingerprint is kept by (`CONFIG_OTAR`) | `zeroize_otar_hook()` (below) |

`zeroize_ram_hook()` is a weak function with an empty default (`zeroize.h`). A feature that holds keys in RAM of its
own defines it and zeroes them there. It runs on the housekeeping task, after the flash steps and after the radio
core's request was posted, with no lock held. It must not block for long or take the storage lock.

Key fill (`CONFIG_KEY_FILL`) defines it in `core/ui/ui_svc_keyfill.c`, built only with both switches on: an emergency
wipe clears a running session ([key-fill.md](key-fill.md) 5). The session and the randomness pool belong to the UI
task, so the hook wipes them in place with the scheduler suspended: the session's secrets, its messages and the store
job's key, then the pool (`entropy_wipe`). The session is left marked ending, with nothing to send; the UI task frees
the wiped block on its next tick (the pointer is cleared before the block is freed, so the hook never writes to a freed
block), and a store job not yet run stores nothing. With the scheduler running again the hook closes the transport
(`key_fill_open(false)`: the held message cleared, its queued message canceled) and gives back the low power override
(`radio_req_tx_low(false)`). A computation the UI task was in the middle of when the wipe came (an X25519 step) may
still write its result into the ending session; the UI task wipes it with the block on its next tick, and the restart
follows a wipe that went.

The OTAR engine (`CONFIG_OTAR`) has a hook of its own, `zeroize_otar_hook()` (`core/ui/ui_svc_otar.c`; weak and empty
without it), called right after under the same rules. With the scheduler suspended it zeroes the pair keys kept from
the last message, a TEK waiting to be stored, the key of an open rekey run where it lies on the heap, and the octets
of the private key the Net screen's fingerprint is kept by. The UI task frees the run on its next tick: the wipe took
the net out of the settings before, so the engine finds itself out of the net, and a message a tick was building when
the wipe came is dropped unsent. A store job still to run stores nothing (an all-zero key is never stored). The same
wipe runs on Leave the net and when the radio is told it is removed ([otar.md](otar.md) 34).

The radio core's request goes twice. First at the start of the wipe, without waiting: the radio core saves the key in
use with the channel (settings-store.md 2), so it must drop its key before the settings are scrubbed, or it could
write it back. The housekeeping task waits for it (up to 1 s, `radio_zeroize_busy`) just before the settings step.
Then again with the other RAM steps, waited for the same way before the restart. A radio core that doesn't answer in
time is reported (`radio RAM`).

### 4.3 The codeplug (Keys + codeplug)

| Region | Erased |
|---|---|
| The open-firmware EEPROM image, 64 KB (channels 1-128, zones, general settings, boot text, DTMF and APRS records, the settings area) | Every sector |
| The flash image's codeplug, 0x7B000-0x8EFFF (channels 129-1024, contacts, RX group lists) | Every sector |
| The native area | `storage_native_erase`: only when it holds our data, as a factory reset |
| The radio's settings | Back to the defaults (4.1) |

Each sector that isn't blank is erased and read back blank (`storage_erase`). `storage_erase` refuses any range outside
the open-firmware images, the native area and the staging area, and any range that touches the calibration window, the
settings ring or the journal.

Kept: the firmware (MCU flash, never written), the calibration (factory and working copy), the DMR ID database, the
voice prompts and the custom data area (boot image, melody: flash image 0x00000), which hold no keys. A radio with
another firmware's codeplug in the open-firmware area has it erased too.

### 4.4 NAND

A NAND flash behind the sector layer is copy on write ([nand-sectors.md](nand-sectors.md)): a sector erase or rewrite
writes a new record and leaves the old one in its block until garbage collection. The last flash step is
`storage_purge`, which calls `hal_flash_t.purge` when the board offers it (`nand_sectors_purge`): every block that may
hold a superseded record has its current records moved out and is erased. A block the layer retired (a failed program
or erase) can't be erased and may keep what it held; one with foreign data is never touched. A SPI NOR flash erases in
place and has no purge.

### 4.5 Then

All steps done: the radio restarts (`hal_system_t.reboot`) and comes up on the built-in channels (Keys + codeplug) or
its codeplug without keys (Keys only).

A step that fails doesn't stop the others: every step runs, RAM is cleared, and the wipe screen lists what failed
("Not finished: keys area, settings, codeplug, purge") and stays, with no restart, so the radio is never left half
wiped without saying so. OK on that screen runs the wipe again.

| Storage | The wipe |
|---|---|
| No flash map, or a flash that didn't start | Nothing was ever stored: only RAM is cleared, and the wipe says done |
| Another firmware's settings area ([settings-store.md](settings-store.md) 5), not claimed, or whose claim failed | The keys in the codeplug can't be erased (every write goes through the journal, which is in that area): `keys area` is reported and nothing restarts. Until 2026-11-29 the wipe said done and restarted with the keys still stored |

A wipe started from another screen than its own (the PIN screen's "Settings lost" wipe and the Nth wrong PIN,
[key-pin.md](key-pin.md) 4.1, 5.1; a net control's, [otar.md](otar.md) 7.5) is a storage job like any other, and the
job slot may hold another write at that moment. The UI's tick posts it once the slot is free (`ui_svc_wipe_poll`).
Until 2026-11-29 only the wipe's own screen and the OTAR engine asked again, so such a wipe could wait for good while
the radio said it was wiping. When a wipe of that kind ends with a step failed, the same tick says so with a toast,
"Zeroize unfinished: service the radio": there is no screen to list what failed.

### 4.6 A wipe owed at the start

A wipe must not be lost to a power cut, so a mark is saved before anything is erased (`settings_t.otar_wipe_pend`).
The Nth wrong key PIN ([key-pin.md](key-pin.md) 4.1; in every build with the wipe) and a net control's wipe
([otar.md](otar.md) 7.5, 32) save it before they answer. Every other wipe (the wipe code, Zeroize all) saves it as
its first step (`zeroize_run`). A whole wipe owed stays a whole one.

| Bits of `otar_wipe_pend` | Meaning |
|---|---|
| 0-1 | What is owed: 0 nothing, 1 the keys (the keys-only wipe from its first step), 2 the whole radio, 3 the clean-up alone (below) |
| 2-3 | 0. Any other value: no mark, nothing runs |
| 4-7 | The runs of this wipe that came to their end with a flash step failed, saturating at 15 |

1 and 2 with no count are what every firmware since the mark exists writes, and they mean what they did. A firmware
from before 2026-11-29 reads a mark with a count, or 3, as no mark: flashed back to it, a radio forgets a wipe whose
run failed.

The mark stays through the wipe. The settings scrub (4.1) puts the new set in force first and erases the old
records after, so the new set holds the mark too. The wipe clears it with one more save after its last flash step,
and only when every flash step went. A power cut anywhere before that leaves a radio that starts with the mark.
Until 2026-11-29 the mark was cleared before the scrub: a cut during the scrub's erases left old records, keys in
them, behind a valid new set, and nothing finished the job. The key PIN's count of wrong tries is set to 0 by the
same last save ([key-pin.md](key-pin.md) 4.1).

**The clean-up alone.** Once the keys are out of the codeplug and the settings, what a failed or interrupted wipe
still owes is old copies: the settings scrub and the purge. The mark says so (3): in the set the scrub of a keys-only
wipe saves, and at the end of any wipe whose keys and codeplug steps went and whose scrub or purge didn't. A run for
that mark scrubs and purges and does nothing else: no key is taken out of the codeplug or the settings, and the radio
core drops none. Until 2026-11-29 the mark stayed a wipe's, so a radio whose scrub kept failing wiped the keys its
owner had loaded since, at every start and without a word. A whole wipe whose codeplug or native step failed stays
a whole wipe owed.

**The save that clears the mark fails.** The wipe reports `settings` and nothing restarts. The flash still holds the
mark, and a restart would wipe and restart again for as long as that save fails. The settings store tries the save
again by itself (the poll's retry, [settings-store.md](settings-store.md) 4).

A radio that starts with the mark runs what it names (`zeroize_boot`, called by the start-up task in `app.c`): after
the radio core is up, so it can drop its keys (4.2), and before the keypad, the UI and the cable start. Then it
restarts, as after any wipe. The display stays blank for that second. It doesn't depend on OTAR: until 2026-11-29
only the OTAR engine looked for the mark, so a build without OTAR never ran a wipe the key PIN owed.

| Case | What happens |
|---|---|
| A build with OTAR | The start has run the wipe and cleared or counted the mark before the OTAR engine looks for it (`zz_follow`: a mark of 1 or 2 with no count, at the engine's start only), so nothing is wiped twice. Until 2026-11-29 the engine looked again whenever the net opened: a mark left by a failed run wiped the keys of a join made after it |
| A flash step failed | No restart: the radio comes up and says "Zeroize unfinished: service the radio" (a toast at the UI's first tick). The mark stays, counted. The radio core not answering in time (4.2) is not such a step |
| It failed at 3 runs (`ZEROIZE_BOOT_TRIES`) | The start leaves the mark alone: nothing is erased or written, the radio comes up as it is and says the same at every start. A flash that fails the same step every time is not worn further, and nothing more is wiped behind the user's back. The owner's own wipe (the wipe code, Zeroize all) still runs, and ends it when it goes through. The Nth wrong key PIN makes a keys-only mark afresh (a whole wipe owed stays one, with its count) |
| The power is cut during this wipe | The mark is still there, and the run isn't counted (only a run that came to its end is): the next start runs it again, from its first step. Cutting the power never uses up a try |
| The power is cut during the save that clears the mark | The set before it is in force, with the mark: one more run on a radio that holds no key |
| The count can't be saved (the ring takes no save at all) | The mark in the flash is as it was: every start runs it and says "unfinished". Nothing bounds that; such a radio can't save a setting either |
| A detour's hold ([debuglink.md](debuglink.md) 7.4) | The mark is stored during the hold with the key PIN's fields, and the release keeps it (`settings.c`, `kp_through`) |

Not done: key fill and the cable's key writes are not refused while a mark is stored. With the clean-up alone owed
they lose nothing; with a wipe of 1 or 2 still owed (its keys' step failed) keys loaded now go at the next start that
still has a try, and the toast at each start is the only warning.

The mark of lost settings (`kp_flags` bit 1, [key-pin.md](key-pin.md) 5.1) is cleared by a wipe of either scope when
the keys' step went. It stays when that step failed, and on a radio whose storage the wipe can't write. A claim of
the settings area that was asked for and hasn't run yet ([settings-store.md](settings-store.md) 5) is done by the
wipe first, as the housekeeping task's poll does it (`settings_poll`: the claim, the settings store attached to the
claimed ring, the settings saved there with the mark of lost settings). So the wipe the PIN screen starts on such a
radio (key-pin.md 5.1) erases the keys whichever of the two the housekeeping task reaches first, its own mark is in
the flash before the first key goes, and the scrub is the power-safe one. A power cut at any flash unit of the claim
and the wipe leaves a radio that is locked again or that starts with the wipe's mark, never one that starts open
with a key stored.

### 4.7 Why the keys are gone (as built, 2026-11-29)

Found on the bench: after the Nth wrong key PIN the radio wiped, restarted to Home with NO KEY, and nothing said why.
A wipe started without the owner at the keypad now leaves its cause in the settings (`zz_why`, was `zz_reserved[0]`:
an older record reads 0, nothing to say), set with the wipe's mark and kept through a whole wipe's defaults:

| `zz_why` | Set by | Said at the next start |
|---|---|---|
| 2 `SETTINGS_WHY_PIN` | the Nth wrong key PIN (`keypin_try`) | "Zeroized: too many wrong PINs" |
| 3 `SETTINGS_WHY_NET` | a net control's ZEROIZE or WIPE taken ([otar.md](otar.md) 7.5) | "Zeroized by net control" |
| 1 `SETTINGS_WHY_WIPE` | the emergency wipe (the wipe code, the Nth wrong code while locked, the wipe screen) | "Keys wiped" |

Clear all keys from the menu sets nothing: the owner asked for it there. At the UI's first tick after a start, with
no wipe owed any more (`zeroize_owed() == 0`), the cause is said once as a toast and cleared (`ui_svc_wipe_why`). A
cause stored under a detour's hold (key PIN tries during a codeplug write) is not carried by the hold: the notice is
then lost, not the wipe.

## 5. Settings store fields

Page 1, appended after `reserved11` (an older record reads no code and the defaults):

| Field | Size | Meaning |
|---|---|---|
| `zz_flags` | 1 | Bit 0 a code is set; bit 1 keys only; bit 2 no confirmation; bit 3 reserved (0); bits 4-7 wrong codes before a wipe, 0 off |
| `zz_reserved` | 3 | 0 |
| `zz_salt` | 4 | The salt (2) |
| `zz_hash` | 16 | The hash (2) |

## 6. What a wipe does not do

- Copies elsewhere: a codeplug file, a backup of the flash, the Codeplug Editor's autosave in a browser, another
  radio. The keys are still there.
- A key already heard: traffic recorded off air can be decrypted with a copy of the key. Change the keys.
- A flash read before the wipe.
- Erase a retired NAND block (4.4).
- Wipe a radio whose keys aren't locked against PTT: the code typed with PTT held on FM is DTMF on air (3).

## 7. Tests

- `tests/host/zeroizeTest.c`: the hash (salt and UID change it, the code isn't stored), the key sequence (the right
  code, a wrong one, five digits, a key between, no code set), wrong codes counted only when locked; a whole wipe on a
  simulated flash in both scopes: the regions erased are exactly the expected ones (sector by sector), the
  calibration window, the ID database, the voice prompts and the custom data survive, no old settings record or
  journal copy keeps a key, the staging area is empty, the settings that remain are kept (keys only), the codeplug
  reads as the built-in set (keys + codeplug); RAM copies cleared, the hook called, a failed erase reported.
  `test_owed_at_start`: a wipe owed (4.6) runs at the start in both scopes and restarts, nothing runs without the
  mark or at the start after it, a failed keys' step keeps the mark. `test_lost_mark`: the mark of lost settings
  goes with the keys and stays when the keys' step failed or the storage isn't ours; a wipe on another firmware's
  area that isn't claimed, or whose claim fails, reports the keys' step. `wipe_cut_run`: a wipe of each
  scope with the power cut after every flash unit of it (9,602 and 1,402 cut points), then a start as the firmware
  makes it: no copy of a key is left in the flash, the wipe that ran to its end leaves no mark and the PIN's
  count at 0, no cut run says "done" with the mark still stored, and none is counted as a failed run.
  `lost_claim_cuts`: the claim and the wipe the PIN screen starts on another firmware's settings area, cut after
  every flash unit (11,018 cut points, the area full of foreign bytes and with one foreign sector): the start after
  it is locked again or wipes by its mark, never open with a key stored. `test_unfinished` (4.6): a wipe whose scrub
  keeps failing leaves the clean-up's mark, the starts after it take no key loaded since, the third failed run is
  the last a start makes, and a keys' step that keeps failing is bounded the same way. `test_wipe_job`: a wipe
  started while the job slot is taken is posted by the UI's tick, and an unfinished one is said once.
  `zeroizeTestNoOtar` is the same test built without OTAR: the keys-only wipe clears the net's fields and the pool's
  seed there too.
- `tests/host/keyFillTest.c`: key fill's hook with no session, a listening receiver and a receiver whose store job
  hasn't run: the session zeroed in place, nothing sent after, the port closed, the low power override given back, the
  block freed by the UI task's next tick, nothing stored; the randomness pool as at power on.
- `tests/host/nandSectorsTest.c`: a sector's old content is in the NAND after a rewrite and gone after the purge; the
  current content and the mount survive.
- `tests/host/uiFlowTest.c`: the settings rows, setting and clearing the code, the code on Home and while locked
  with the confirmation on and off, a wrong code, wrong codes while locked, Find and the VFO entry with other digits
  and with the code, the code with PTT held; the toast for a wipe the start left unfinished and for one the PIN
  screen started that failed.
- `tests/host/otarEngineTest.c`: the engine starts a wipe for a mark of 1 or 2 at its start only, not when the net
  opens, and not for a counted mark or the clean-up's.
