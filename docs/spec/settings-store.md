<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# Settings store and safe flash writes

How the radio keeps its own state across power cycles (`core/settings`) and how the codeplug's flash sectors are
rewritten without a power cut corrupting them (`core/storage`). Both live in the board's SPI NOR. Both are generic:
the board gives the addresses in its `hal_flash_map_t` (`board.flash->map`) and core code never names a radio.

| Section | Topic |
|---|---|
| 1, 2, 3 | Areas, settings records, fields and the append-only rule |
| 4, 5 | The sector journal, the foreign region guard |
| 6 | Testing |

## 1. Areas

The board's flash map (`hal/hal_flash.h`) names these areas. A board without a map runs everything from RAM: the
settings start from the defaults at every boot and nothing can be written.

| Field | Use |
|---|---|
| `settings_addr` / `settings_size` | the settings ring (2), at least 2 sectors |
| `journal_addr` | the sector journal (4), 2 sectors |
| `openfw_eeprom` | the open-firmware 64 KB "EEPROM" image (`open-firmware-cps.md` 7) |
| `openfw_flash` | the open-firmware 1 MB "flash" image |
| `openfw_end` | the end of the area an open-firmware CPS may write |
| `calibration_addr` / `_size` | the calibration working copy (the CPS window, `cps-protocol.md` 2.4); 0 when the board has none |
| `native_addr` / `native_size` | reserved for the native codeplug (`codeplug-native.md` 4) |
| `staging_addr` / `staging_size` | a new codeplug image waits here, checked, before it replaces the stored one (the TFTP write, `tftp.md` 4); never written by the open-firmware CPS (above `openfw_end`); 0 when the board has none |

The settings ring and journal go where no open-firmware tool reads or writes, and the CPS shim refuses to write there.
Each board fixes the values in its `hal_flash_map_t`, and its hardware page lists the map. The usual order, low to
high, is the open-firmware EEPROM image, the settings ring (32 KB, 8 sectors), the journal (2 sectors), the
open-firmware flash image (up to `openfw_end`), the native codeplug (1 MB) and, on boards with room, a 256 KB staging
area. A board that keeps its calibration in the vendor layout lists no calibration window. A map assumes its chip's
size: when the probed chip is smaller than the map's highest area (`hal_flash_map_end`), the driver offers the board's
map for a smaller part if it has one and the chip holds it (`hal_flash_map_for`), else no map, and an address past the
chip fails rather than wrapping to a lower one. A map without a native area makes the factory reset skip that step. The boards are in
[feature-matrix.md](../feature-matrix.md).

The core works in 4 KB erase units (`STORAGE_SECTOR`). A board whose flash erases in other units gets no writes. A
NAND board puts `drivers/flash/nand_sectors` in between, which gives NOR behavior in 4 KB sectors
([nand-sectors.md](nand-sectors.md)).

## 2. Settings records

The settings area is a ring of sectors. Each sector holds 16 slots of 256 bytes, and each slot holds at most one
record (little endian):

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | magic `0x5445534F` ("OSET") |
| 4 | 4 | sequence number, +1 per record (compared modulo 2^32) |
| 8 | 2 | bits 0-3: layout (`SETTINGS_LAYOUT`, now 1); bits 4-11: the owner tag (`SETTINGS_OWNER`, 0x52; 2.2); bits 12-15: the page (2.1). A record of ours reads 0x0521, 0x1521, 0x2521 |
| 10 | 2 | payload length n (at most 236) |
| 12 | n | payload: the page's bytes of `settings_t` as it is in RAM (fixed-width fields, no padding) |
| 12 + n | 4 | CRC-32 (IEEE 802.3) of bytes 0 to 11 + n |
| 252 | 4 | commit word: programmed to 0 last |

**Load** (`settings_init`, once at boot, after `storage_init`): every slot is read. A slot is free when all its
bytes are 0xFF. It is valid when the magic, the length and the CRC match and the commit word is 0. Anything else
(a torn write) is counted in `settings.skipped` and ignored. The valid page 0 record of ours (2.2) with the highest sequence
number is in force (2.1 has the other pages). When its layout is not `SETTINGS_LAYOUT`, or no page 0 record is
valid, the radio starts from the defaults (`settings.load=defaults`). A shorter or longer payload of the same layout
fills the fields both firmwares know, and the rest keep their defaults (`upgraded`).

**Save**: the records go to the next free slots after the newest record. When a sector is full, the next sector of
the ring is erased first. Each record is programmed, then its commit word, then the slot is read back. A cut before
page 0's commit word leaves the previous set in force. A slot that doesn't read back is skipped and the next one is
tried, up to 4 slots per record. No save erases a sector that holds a page of the set in force, or a page this save
already wrote: the walk passes over such a sector to the next one. When every sector is protected that way the save
fails, and the set in force stays. Erases go round the ring: 8 sectors (every board's ring today) hold 128 records,
so with three pages a sector is erased once every 42 saves.

**The copy a save writes** is static (`save_copy`, 636 bytes), not on the saver's stack. On a radio that has cold RAM it is there,
in the SRAM shared with the modem (`RFOUNDRY_COLD_RAM_SECTION`). What the code shows: nothing in the
firmware writes that part, resets the modem or stops its clock at run time, in FM, in DMR or in battery saving (which
only puts the RF chip and the LNA to sleep); the copy is filled and used up inside one save, under the storage lock.
What it can't show is that the modem itself never writes there outside DMR voice, which is all that was measured on
a radio. So a save checks its copy: a CRC taken when the save starts, compared before page 0 is written (the record
that puts the set in force) and once more after it. A copy that changed fails the save, the next save takes a fresh
copy, and `settings.failures` counts it. A settings save is the only use of cold RAM this covers.

### 2.1 Pages

`settings_t` is longer than one slot's payload, so it is stored as pages: page k holds bytes `236 * k` on.
`SETTINGS_PAGES` is the number its size needs (2 now, 436 bytes); the page field allows 16 (3776 bytes). Each page is
a record with its own length, so `settings_t` grows by appending fields, and a short page fills the fields it has.

| Rule | Why |
|---|---|
| A save writes every page, the last first and page 0 last, each with the next sequence number | Page 0's commit makes the set the one in force. A cut before it leaves the previous set |
| Load: the newest page 0, then for each other page k the newest page k older than that page 0 | A page newer than page 0 belongs to a save that was cut |
| `loaded` only when every page is exact (page 0's sequence minus k) and full length, else `upgraded` | A firmware with one page (before pages) writes page 0 alone: the other pages come from the set before it, or their defaults |
| The next save numbers past the newest record of any page | Sequence numbers stay unique |
| No save erases a sector holding a page of the set in force (up to 32 sectors are tracked) | A page that an older firmware left behind stays readable until the next full save |

Firmware from before pages reads a page 1 record as an ordinary record of layout 0x1001, which it doesn't know, and
never sees it as newest: page 0 is always written last.

### 2.2 Whose record it is: the owner tag

Another firmware may keep this record format, magic and layout number and give the fields its own meaning (a
derivative that appended other fields from some byte on). Its records pass every check above. Read as ours, its
bytes land in our fields: a radio flashed with such a firmware and back came up with that firmware's settings as its
own (`load=upgraded`). So a record says whose it is.

**The tag.** Every record this firmware writes has `SETTINGS_OWNER` (0x52) in bits 4-11 of its layout field. A
record with 0 there is untagged: RadioFoundry's from before the tag, or another firmware's. A firmware whose
`settings_t` is not this one field for field must take another value, or none. The tag is in the layout field because
the header has no spare byte and a full page fills its slot, and because every firmware without the tag (an older
RadioFoundry, a derivative of one) then reads a tagged record as a layout it doesn't know: it starts from its
defaults and never reads our fields as its own either. The slot stays valid for it, so the region stays "ours" for
its foreign region guard (5) and it goes on saving after our records.

**Load.**

| The ring holds | The set in force | Why |
|---|---|---|
| a tagged page 0 | the newest tagged page 0, with the pages its own save wrote (sequence minus k, tagged); a missing page takes its defaults (`upgraded`). Untagged records are never read, however new | Every save since the first tagged one was tagged, so an untagged record beside a tagged one was written by another firmware. Pages of two tagged sets are never mixed: only another firmware's erases can leave a page 0 without its pages |
| no tagged record, untagged ones | the newest untagged page 0 and its pages by the rules of 2.1, then saved again, tagged, at the next `settings_poll` though nothing changed (`settings.untagged_read`) | An update from a RadioFoundry without the tag must keep the user's settings. Nothing in such a record says who wrote it (below) |
| only records with someone else's tag | the defaults | Not ours |

`settings.untagged` counts the valid records without our tag seen at load (the ownership mark, 5, is not one).

**Lost.** `settings_stats_t.lost` says the load took the defaults though the area held something: records that
aren't ours, records it can't read, torn slots, or (with `load=foreign`) another firmware's area, which is also what
our own ring looks like once no record in it is valid. A blank ring, with or without the ownership mark, is not
lost: that is a new radio. Nothing in the store acts on it. The key PIN does: settings lost while the codeplug still
holds keys lock the radio until the keys are wiped ([key-pin.md](key-pin.md) 5.1). The debug link shows
`settings.lost=1` when it is set.

**What happens to the other firmware's records.** Nothing: they are not erased, rewritten or reported as an error.
The radio runs on its own newest set (from before the other firmware ran) or, when the ring holds none of ours, see
the table. The next save goes after the newest record of anyone, with a sequence number past it, and the other
firmware's records go as any old record goes, when their sector comes round. Flashed again, the other firmware finds
its own records as long as they last. The region is not treated as foreign (5): the journal and the slot format are
the same, so nothing there can be misread, and a foreign region would refuse every codeplug write until a claim.

**The compatibility rule and its limit.** A ring without one tagged record is read as RadioFoundry's own
(`SETTINGS_UNTAGGED_READ` 1). That is what keeps every user's settings across the update that brings the tag, and it
is right for every radio that only ever ran RadioFoundry. It is a guess for a radio that ran a format-keeping
derivative and holds no tagged record: one never updated to a tagged RadioFoundry before the derivative was flashed,
or one where the derivative ran long enough to erase the whole ring (8 sectors, some 40 of its saves). There its
records are still read as ours, once. No test on the record can tell them apart: the derivative known today started
from RadioFoundry's `settings_t` at 400 bytes and grew to 528, and RadioFoundry's own sizes passed through the same
values. Building with `SETTINGS_UNTAGGED_READ` 0 ends the grace period: untagged records are never read, and a radio
updated from an untagged RadioFoundry starts from its defaults. That is for a later release, when radios in use have
saved a tagged set.

**Going back** to a RadioFoundry without the tag: it reads our tagged records as an unknown layout and starts from
its defaults, then saves untagged records. Updated again, the radio returns to the tagged set from before the
downgrade, and what was set under the older firmware is not read.

**A stale set.** That return brings back everything in the set as it was on the day of the downgrade. For most
settings that is what the owner wants. For an OTAR net it is wrong: the set holds the old key pair, the old keysets
and the net controls' counters, while under the other firmware the radio may have joined the net again (the roster
then holds its new public key), missed rekeys, or sent messages. So the load notes it (`settings.stale`: the set in
force is ours, and a record that isn't ours, the ownership mark aside, has a later sequence number) and drops the
net from the set (`stale_net_drop`): the key pair and the net, the keysets, the net's channel, the net controls' IDs
and counters, a withdrawn keyset, an open run. The radio is out of the net and joins again. Everything else is kept,
this radio's own message number too (it only ever goes up within what this set knows), and the keys in the codeplug.
The change is saved at the first poll; from then on our set is the newest record and nothing is stale. A stale set
with no net in it changes nothing and writes nothing. The same holds after any other firmware that kept the record
format ran and saved.

Not done: the message number the radio used under the other firmware is not read (its records are never read), so
after joining again its own number may be below one a net control has seen from it. The net's roster in the
codeplug stays until the next join rewrites it. The radio shows no notice; it is simply out of the net.

**When**: `settings_begin()` returns the live copy under a short RAM-only lock (`storage_quick_lock`) and
`settings_end(now)` releases it. If anything changed, it notes the time. No flash operation happens inside, so the
radio task may change settings. The housekeeping task calls `settings_poll()` every 100 ms. It saves once the
changes have rested `SETTINGS_SAVE_DELAY_MS` (2 s), so turning the knob through 20 channels writes one record.
`settings_flush()` saves at once: at power-off, on the CPS's "save" (`C 6 0` and `C 6 2`), and before a debug link
restart or boot stub entry (a change still in its save delay would otherwise be lost).

"Anything changed" is asked of a 32-bit sum of the live settings taken at `settings_begin`, not of a copy of them
(a copy was one more `settings_t` of main RAM). Only the time noted depends on it. A change inside one 32-bit word
always changes the sum. A change across several words is missed about once in 2^32: it is then saved when an
earlier change's wait ends or at the next poll, never later than its own wait. Whether there is something to save
is always the full comparison of the live settings with the saved ones.

`settings_end_soon(now)` is `settings_end` for a change that must not wait: whatever is unsaved when the section
ends is saved at the next poll, an earlier change still resting included. It asks the full comparison, not the sum.

**Reading**: `settings_read(&copy)` takes the whole record, a few hundred bytes. A caller deep in a task's stack (a menu's
value getter, the debug link) reads one field instead: `SETTINGS_FIELD(brightness)` is `settings_read_field(offset, size)`
with the field's own type, a 1, 2 or 4 byte value copied under the same lock. A caller that needs a few fields that
belong together and has nowhere to put a copy reads them in place: `settings_peek()` returns the live settings under
the same lock, held until `settings_peek_end()`. It copies the fields out and ends at once: nothing that waits,
writes the settings or takes the storage lock goes in between. A rule or a mapping the record's readers
share (`settings_theme`, `settings_crash_contact`) has an `_of` form that takes the field values.

**Who writes what**:

- The radio core (`radio_sm.c` `persist()`): VFO or channel mode, the zone, the channel number and its position,
  the VFO's frequency and settings, the privacy key in use, and `squelch` when it was changed in the VFO (squelch is
  radio-wide, so a VFO change is the default; a saved channel writes it the same way).
- The radio core, for `radio_set_settings()`: the `rs_*` fields (TOT, busy channel lockout, scan, beeps, VOX,
  battery saving, backlight times; `radio-features.md` 1). `rs_stored` 0 means the radio core's defaults.
- The radio core's data tick, for the DMR data service (`dmr-data.md`; the ARS server and IP gateway follow the
  codeplug's settings area when it has their keys, [codeplug-settings.md](codeplug-settings.md) 5): the `ds_*` fields (ARS server, radio
  check reply, call alert ACK, LRRP reply, the formats). `ds_stored` 0 means the service's defaults.
- The UI and the debug link's radio op 27: `usb_mode`, `net_flags`, `net_link_ip` (`usb-network.md` 5.4); the host
  link reads them at start and on `hostlink_settings_changed()`.
- The UI: brightness.
- The CPS shim: the VFO when a CPS writes a changed VFO A record (`cps-protocol.md` 2.3).

At boot, `apply_prefs` and `restore_vfo` read the squelch, the master power, the VFO step, the radio
name override and the privacy key. The radio name override is the talker alias text; empty means the codeplug's
callsign. The own DMR ID is always the codeplug's.

## 3. Fields and the append-only rule

`settings_t` (`core/settings/settings.h`) is the payload. The rules that keep old records readable:

1. **Fields are only appended.** A new field goes at the end, before nothing. Its default comes from
   `settings_defaults()`, which a record written by an older firmware doesn't overwrite.
2. **No padding.** Members are fixed width and ordered so the compiler adds none. `sizeof` is a multiple of 4, which
   a static assert checks. Page 1 starts at byte 236 (a field there must not straddle the page boundary; a static
   assert checks the first page 1 field's offset).
3. **Reserved bytes stay 0** in records we write. A later firmware may give them a meaning only if 0 means "as
   before".
4. **`SETTINGS_LAYOUT` is bumped only when a field moves or changes meaning.** Old records are then ignored and the
   radio starts from the defaults. Avoid this: append a new field instead.
5. 8-bit "not set" is `SETTINGS_UNSET8` (0xFF), meaning the radio's or the codeplug's default applies.

| Group | Fields |
|---|---|
| position | `vfo`, `squelch`, `zone_index`, `channel`, `zone_pos` (used when the channel number is gone after a codeplug write) |
| VFO | `vfo_rx_hz` (0 = never set), `vfo_tx_hz`, `vfo_step_hz` (0 = auto: the width's step), `vfo_mode` (bits 0-3: FM, DMR or P25 (`radio_mode_t`); a record from before the DMR VFO holds FM, a build without the DMR VFO reads DMR as FM, and one without P25, or a board that can't run it, reads P25 as its default mode), `vfo_bw` (bits 0-3), `vfo_power`, `vfo_cc` (bits 0-3, the color code), `vfo_ts` (bits 0-1, the slot), tone types and values; the DMR VFO's talk target (a 24-bit ID and a private call flag) is packed into bytes that were reserved or hold a small number, so the record stays 236 bytes and an old record reads as no target (ID 0, talkgroup 9): ID bits 0-7 in `vfo_talk_lo` (the old `reserved1`'s second byte; `accent` has the first), bits 8-11 in `vfo_mode` bits 4-7, bits 12-15 in `vfo_bw` bits 4-7, bits 16-19 in `vfo_cc` bits 4-7, bits 20-23 in `vfo_ts` bits 2-5, private call in `vfo_ts` bit 7 (always through `settings_vfo_mode` / `_bw` / `_cc` / `_ts` / `_talk_id` / `_talk_private` and the setters in `settings.h`; appended for the DMR VFO); `net_flags` sits in the VFO block's spare byte (was `reserved0`; 0 = as before): bit 0 refuses TFTP codeplug writes (`tftp.md` 4, appended for mdnstftp), bit 1 control station passthrough, bit 2 the fixed link (`usb-network.md` 5.4, appended for dispatch) |
| preferences | `brightness`, `backlight_s`, `beeps` (0 or 1), `hotspot_allowed`, `master_power`, `usb_mode` (the USB personality at power-on: 0 serial, 1 network; `usb-network.md` 1), `accent` (in the old `reserved1`'s first byte: bits 0-2 the highlight color, 0 the theme's own, 1 red, 2 orange, 3 yellow, 4 teal, 5 light blue, 6 purple, 7 pink; bit 3 set: the status strip not filled; bits 4-5 the crash report mode; bits 6-7 the vocoder's mic options, bit 6 noise reduction off and bit 7 AGC on (`dmr-voice.md` 6), so a record from before them reads as noise reduction on and AGC off; 0 = the defaults, the theme's highlight and the strip filled with it; `ui.md` 8) |
| identity | `unused_dmr_id` (was an own DMR ID override; ignored: the own ID is the codeplug's, which Settings > My radio writes), `radio_name[16]` ("" = the codeplug's callsign) |
| privacy keys | `privacy_key[4]`, `privacy_type[4]`, `privacy_active` (appended for dmr-voice) |
| radio core settings | `rs_tot_s rs_tot_warn_s rs_bcl rs_flags` (roger beep, TX inhibit, scan priority, scan beep, key beep, no talk permit tone: 0 = on, as before; radio silence, bit 6, [radio-silence.md](radio-silence.md): 0 = off, as before) `rs_scan_resume rs_scan_hold_s rs_beep_level rs_scan_delay_ms rs_scan_dwell_ms rs_vox rs_vox_level rs_vox_tail_ms rs_rx_save rs_stored rs_rx_save_idle_s rs_battery_off_s rs_backlight_dim_s rs_backlight_off_s` (appended for radio-features) |
| DMR data settings | `ds_ars_server ds_flags` (radio check reply, call alert ACK, LRRP reply, SMS format ETSI short data, radio check ETSI form, UDP compression off, UDP compression all, SMS format ETSI IP text) `ds_stored` (appended for dmr-data; the ETSI bits for dmr-ext and dispatch, 0 = as before: a record with neither SMS format bit sends TMS, while the default without a record is ETSI IP text, `dmr-data.md` 8), `ds_ip_cnf` (in the old reserved4: confirmed IP tries in bits 0-3, 0 = the default 4; bits 4-5 0 rules, 1 off, 2 all; bit 6 set: the radio check reply bit is the user's choice, clear: a record from before the reply default became On, which answers) and `ds_ip_rule[2]` (appended at the end for sap3: 0 unused, a radio ID, or 0x80000000 \| a UDP port); the two compression bits 0 = auto ([dmr-data.md](dmr-data.md) 11, 12). Page 1: `ds_ip_gateway`, the IP gateway's off-net route (`ipGatewayId`: a gateway radio's DMR ID in bits 0-23, 0 = off-net packets dropped; a record without it reads 0, as before; [usb-network.md](usb-network.md) 3.1) |
| UI settings | `rs_reply_s` (the reply window in s, 0..30; `SETTINGS_UNSET8` = the codeplug's hang times; a radio core setting), `mic_gain` (0..10, default 5 = the board's levels; `radio_set_mic_gain`, radio-features.md 3.6), `auto_lock_s` (0 = off), `long_press_ms`, `repeat_ms` (0 = the input layer's defaults), `gps` (Settings > Location > GPS: `ui_svc_apply` hands it to `board_gps_enable` and `position_gps_enable`, at start-up and on each change, see position.md 2), `pos_format`, `pos_send_s` (stored for a GPS owner, act on nothing yet) (appended for glue) |
| DMR emergency | `em_dst em_mode em_flags` (target is a radio, ETSI alarm FID, no alert tone) `em_alarm_tries em_hot_mic_s em_stored` (appended for dmr-ext, `dmr-emergency.md` 5) |
| hotspot CW ID | `cw_wpm cw_tone_hz` (0 = 20 wpm / 800 Hz; appended for dmr-ext) |
| DMR roaming | `roam_rssi_dbm roam_hyst_db roam_probe roam_stored roam_check_s` (the radio core's roaming settings, taken when `roam_stored` is 1) and `roam_zones[10]` (bit z: zone z is a roaming zone, zones 0..79; written by the radio core on RREQ_ROAM) (appended for roaming, `dmr-roaming.md` 5.1) |
| more UI settings | `theme` (bits 0-1: 0 dark, 1 light, 2 high contrast, 3 night; firmware from before night reads 3 as dark), `ui_flags` (large text, hint row, message tone, talker alias shown, PTT when locked, hear all by default, 0x40 vibrate off, 0x80 `SETTINGS_UI_DUAL_TALK_BACK` dual watch talk back; default hint row, message tone, talker alias and PTT when locked on, and the vibrate-off and talk back bits clear, so vibrate is on and talk back is off), `updown_home` (0 channel, 1 zone, 2 talk target; bit 7 `SETTINGS_HOME_LABEL_FIRST`, Home's talk line with the talkgroup's name first, 0 in older records: the number first), `low_batt_pct` (5..30, default 15; 0 = the radio core's voltage levels only), `auto_off_min` (0 = never) and a reserved u16, now `aprsis_port` (appended for uifix; a record without them keeps these defaults) |
| roaming survey | `roam_beacon_s` (the repeaters' beacon interval, 0 = none, else 10..600, default 60), `roam_beacon_len_s` (1..10, default 4), `roam_survey` (0 off, 1 synced, 2 per site; default 1), `rpt_beacon` (bit 0: our repeater roles' idle beacon, default 0; bits 1-2: an SFR user's receive mode `sfr_rx`, 0 repeater only (default), 1 first copy, 2 dual-path RX, `sfr.md` 4; bits 3-5: the SFR repeater's CW ID interval `sfr_cwid`, 0 off (default), 1 5 min, 2 10 min, 3 15 min, 4 30 min, `sfr.md` 4; a record from before reads 0), `aprs_power` (APRS's RF power, `aprs.md` 11; 0 = the radio's current level, which a record from before it reads as), `aprs_cp_path` (what was last taken from the codeplug APRS record,
`aprs.md` 11: bits 0-2 the path into `aprs_path`, bits 3-7 the SSID into `aprs_ssid`, each + 1, 0 = none yet; through
`settings_aprs_cp_path` / `_ssid`, so a record from before the SSID reads none), `volume` (the speaker volume of a radio without a knob; in the old `reserved6`, so a record from before it reads as the default. 0 = the default step; bit 7 set = `0x80 | (step + 1)` for step 0..16 (0 = mute); 1..11 = step + 1 of the first version's 0..10 range, read as step 0..10 scaled to 0..16 (round(step * 16 / 10): the default 5 is 8, 10 is 16) and rewritten in the new form at the next save; `radio-features.md` 4.2) |
| APRS | `aprs_flags aprs_flags2` (TX, SmartBeaconing, compressed, after PTT, boot, KISS, narrow, RX; iGate, iGate TX, messaging, UDT, to APRS-IS, DMR GPS Info, mute) `aprs_region aprs_ssid aprs_freq_hz aprs_lat aprs_lon aprs_dmr_dst aprs_alt_m aprs_interval_s aprs_distance_m aprs_symbol[2] aprs_path aprs_pos_src aprs_level aprs_txdelay aprs_misc aprs_stored` and a reserved u16, now `snmp_rf_gap_s`; taken when `aprs_stored` is 1 (appended for aprs, `aprs.md` 11) |
| position | In the APRS block, owned by the position service (`position.md` 5): `aprs_pos_src aprs_lat aprs_lon aprs_alt_m`, the DMR GPS Info flag in `aprs_flags2`, `aprs_misc` bits 4-6 (ambiguity). Taken when `aprs_misc` bit 7 (`SETTINGS_APRS_MISC_POSITION`, the position's own stored marker) is set or `aprs_stored` is 1. A record written before the marker has bit 7 clear and reads as before |
| APRS-IS client | `aprsis_ip` (the server's IPv4 address, 0 = off; appended for tcp), `aprsis_port` (0 = 14580; in the old `reserved5`), `aprsis_range_km` (the filter `m/<km>`, 0 = none; in the old `reserved3`) (`tcp-services.md` 7) |
| control station | `net_link_ip` (the radio's fixed link address, 0 = 192.168.10.1; in force with `net_flags` bit 2), 0 = off, the link by DMR ID (appended for dispatch after `aprsis_ip`, `usb-network.md` 5.4) |
| SNMP agent | `snmp_read_hash snmp_write_hash` (FNV-1a hashes of the communities, 0 = "public" / none; appended for snmp after `net_link_ip`), `snmp_rf_manager[3]` (the RF manager's DMR ID, little endian, 0 = none; in the old `reserved2[3]`), `snmp_flags` (in the old `reserved4`), `snmp_rf_gap_s` (0 = 60; in the APRS block's old `reserved7`); all zero = the defaults (`snmp.md` 6) |
| dual watch | `ui_flags` bit 7 (0x80) is talk back (Settings > Talk > Dual watch talk back; off = the bit clear, as in a record from before). Page 1: `dual_b`, the last B: 0 none, 1..1024 a codeplug channel number, 1025 the first VFO, 1026 the second. The UI looks the channel number up again at power-on, in A's zone first, then in the first zone that holds it; if it is gone, the picker opens ([dual-watch.md](../ux/dual-watch.md) 5). `dual_state` bit 0 (`SETTINGS_DUAL_ON`) says the watch was on: the UI starts it again at power-on, with `dual_b` as the channel that wasn't selected and bit 1 (`SETTINGS_DUAL_B_SEL`) set when B was the selected one |
| second VFO | Page 1: `vfo_index` (the VFO in use at power off, 0 or 1) and `vfo2_rx_hz` (0 = never set), `vfo2_tx_hz`, `vfo2_talk` (the DMR talk target: ID in bits 0-23, bit 31 private call), tone values and types, `vfo2_mode`, `vfo2_bw`, `vfo2_power` (`SETTINGS_UNSET8` = default), `vfo2_cc`, `vfo2_ts`: the first VFO's fields, unpacked. Dual watch gives each channel its own VFO ([radio-features.md](radio-features.md) 2.1). A record without page 1 reads as the first VFO in use and no second VFO frequency |
| dual watch wait | Page 1: `rs_dual_delay`, `radio_settings_t.dual_delay_ms` as n - 1 steps of 100 ms (1 = no wait, 11 = 1 s); 0 (never set, or no page 1) = the default, 1 s. Settings > Talk > Dual watch delay |
| broadcast step | Page 1: `rs_bcast_step`, `radio_settings_t.bcast_step` + 1 (1 = 200 kHz on the odd tenths, 2 = 100 kHz); 0 (never set, or no page 1) = the default, 200 kHz. Settings > Talk & listen > FM broadcast step ([airband-and-broadcast.md](airband-and-broadcast.md) 4.4) |
| zone journal | Page 1, appended for the zone editor: `zone_jrn_kind` (0 none, 1 add, 2 delete), `zone_jrn_index` (the index added at or deleted from), `zone_jrn_count` (the stored zone count before it, 0 with only the built-in zone). Written before a zone write that moves zone indexes and cleared in the record that moves `zone_index` and `roam_zones` to match; set at power on, the change is finished from the zone list (`zone_edit_settle`, [ui.md](ui.md) 2.2). 0 (no page 1, an older record) = none |
| language | Page 1, after the zone journal (was reserved): `lang`, the UI's language as its two ISO 639-1 letters (`es`), English `en`; both 0 = never picked, which reads as the build's default language (`CONFIG_LANG_DEFAULT_<CODE>`, else English). A language this image wasn't built with reads as English ([ui.md](ui.md) 4) |
| receive past the band table | Page 1: `cp_flags` bit 1 (`SETTINGS_CP_RX_EXT`), [radio-features.md](radio-features.md) 6.2. Cleared by a factory reset. |
| codeplug acceptance | Page 1, after `lang` (was reserved): `cp_flags` bit 0 (`SETTINGS_CP_ACCEPTED`), the user chose Use anyway for another firmware's codeplug ([codeplug-native.md](codeplug-native.md) 2). Cleared when a CPS or TFTP write of the codeplug commits and by a factory reset. 0 (an older record) = not accepted |
| zone sharing | Page 1: `zs_offers` (zone shares accepted: 0 the default and what an older record reads as, On; 1 On, as the old Ask; 2 Off. A record from before On became the default reads On whatever it stored), then `ref_trim_ppb` (an int16, the reference trim in ppb, -10000..+10000, `radio-features.md` 6.1; in the old `reserved8`, so an older record reads 0, no trim) and `ds_ip_gateway` (DMR data settings). `zs_import[4]` (appended, after the zone journal): the last four zone imports, newest first, each a key (an FNV-1a hash of the sender's ID and the zone ID; 0 unused), the 16-byte name the zone got (not terminated at 16), `sig` (the XOR of the written channels' hashes) and `count` (how many it wrote), then three reserved bytes. Settings > Connections > Zone offers ([zone-share.md](zone-share.md) 5.1, 5.4) |
| volume knob | Page 1, appended after `zs_import`: `sound_flags` (was `knob_flags`) bit 0 (`SETTINGS_KNOB_LOCK`) ignores the knob while the keys are locked, bits 1..3 reserved (0), bits 4..7 the Settings > Sound tones (below); then the VFO SFR bytes, `power_levels`, `t3_stun`, `t3_kill` and `satellite_index`. 0 (an older record) = the knob works. Settings > Key lock > Knob when locked, shown inverted (On = bit clear), on a radio whose MCU reads the knob |
| Settings > Sound tones | Page 1, `sound_flags` bits 4..7 (`settings_tones_off`): `radio_settings_t.tones_off`, the radio's own copy of the tone keys of the codeplug's settings area ([codeplug-settings.md](codeplug-settings.md) 3, 5.2). Bit 4 call end, 5 TOT warning, 6 battery, 7 TX denied: set = the tone is off. 0 (an older record) = every tone on. Firmware from before them changes only bit 0, so it keeps them |
| VFO SFR role | Page 1, after `sound_flags` in the old `reserved9[0..1]`: `vfo_sfr` (the first VFO) and `vfo2_sfr` (the second), each byte A of a codeplug channel's SFR bytes ([sfr.md](sfr.md) 4: role, framing, inbound slot, hang); role bits 0-2 0 = none, as an older record reads. No byte B: the VFO's outbound color code is its own. Written with the VFO, set by RREQ_VFO_SFR and Copy to VFO; then `power_levels` |
| power level count | Page 1, after `vfo2_sfr` (was `reserved9`): `power_levels`, the board's power level count (`board_t.power_count`) that `vfo_power`, `vfo2_power`, `master_power` and `aprs_power` count against. A level is an index into the board's levels, so when a board's levels change the same index names another power, possibly a higher one. A record whose count isn't the board's, an older record's 0 included, loads with those four back to their defaults (not set, and `aprs_power` 0, the current level) and the board's count; the next save stores it |
| Tier III stun | Page 1, after `power_levels` at offset 396: `t3_stun`, a stun kept across a restart ([dmr-trunking.md](dmr-trunking.md) 7.9). Bit 7 (`SETTINGS_T3_STUN`) set: stunned on the codeplug system in slot bits 4-6, whose network ID and model hash to bits 0-3. Written by the radio core when a stun is taken or revived. 0 (an older record) = not stunned. Cleared by a factory reset |
| Tier III kill | Page 1, offset 397: `t3_kill`, bit 0 (`SETTINGS_T3_KILLED`) a kill taken ([dmr-trunking.md](dmr-trunking.md) 7.9): no DMR at all, in any build, until a factory reset clears it; bits 1-7 reserved (0). 0 (an older record) = not killed |
| Satellite selection | Page 1, offset 398 (`reserved10[0]`): `satellite_index`, the installed TLE record index selected in Tools > Satellite; 0 selects the first record. Older records read as 0, not `SETTINGS_UNSET8`. The selection is saved when changed. TLE records and frequency pairs are stored separately ([satellite.md](satellite.md) 5) |
| signaling tones | Page 1, offsets 400-405: `sig_dmr[3]` and `sig_fm[3]`, where the start, end and idle tone sound in DMR and in FM (0 default, 1 off, 2 speaker, 3 on air, 4 speaker + air). Offset 399 is `aprs_cp_freq` ([aprs.md](aprs.md) 11); offsets 406-407 are `reserved11[2]` (0). Older records read these as 0, the radio's own tone. The chains of steps are not here: each event's is its codeplug record (`CODEPLUG_KEY_SIG_BEGIN` + event, [codeplug-settings.md](codeplug-settings.md) 3.3), read at start and on every change, so `settings_t` copies on task stacks stay small. `radio_settings_t.sig_dmr`, `sig_fm`, `sig_hz`, `sig_ms` ([radio-features.md](radio-features.md) 4.3) |
| DMR AES MI reservation | Page 1, offsets 408-411, appended after `reserved11` (a record from before reads 0): `aes_mi_res`, u32, the end of the MI positions reserved for our AES overs ([dmr-voice.md](dmr-voice.md) 5.1.1). 0 = no position yet: the first AES channel with a key seeds one. Written between overs at first use after power-up and renewed as the reservation runs low. A restore while the radio runs can overwrite it; the radio writes back the in-memory end between overs. A restart before that save or a factory reset can still cause keystream reuse |
| emergency wipe | Page 1, offsets 412-435, appended after `aes_mi_res` (a record from before reads no code and the defaults): `zz_flags` (bit 0 a wipe code is set, bit 1 keys only, bit 2 no confirmation press, bits 4-7 the wrong codes typed while locked before a wipe, 0 off), `zz_reserved[3]` (0), `zz_salt` and `zz_hash[16]`, the first 16 octets of SHA-256 over a label, the MCU's UID, the salt and the code: never the code ([zeroize.md](zeroize.md) 2, 5). Here and not in the codeplug, which is shared with other radios. Cleared by a factory reset |
| OTAR keysets | Page 1, offsets 436-459, appended after the emergency wipe (a record from before reads OTAR off): `otar` (`otar_keys_t`, `core/otar/otar_keys.h`): the next keyset's changeover in UTC minutes since 2026-01-01 (u32, 0 = by hand), the active and next keyset numbers (u16 each), the managed system + 1 (0 = off), flags (next held, previous held, change over by own clock), the CKR masks of the active and next (one octet) and previous (one octet) keysets, and the key IDs of the active, next and previous keysets, 4 each. Key IDs only: the keys stay traffic key records ([otar.md](otar.md) 8). Cleared by a factory reset |
| OTAR net | Offset 460 `otar_rtc`: 1 once RadioFoundry set the board's real-time clock to UTC, so its time is trusted after a restart ([otar.md](otar.md) 20; 0 in a record from before, and a clock another firmware set is never read). Offset 461 `otar_wipe`: 1 when a net control may wipe this radio's keys over the air (Net > Remote wipe, [otar.md](otar.md) 7.5, 21): the default, and set again whenever the radio joins or starts a net; 0 when the user turned it off (a record from before reads 0 until the next join). Offset 462 `otar_sched`: a net control's rekey schedule in days (0 by hand), offsets 463-465 `otar_sched_at`: when the next scheduled rekey is due, UTC minutes since 2026-01-01, big-endian ([otar.md](otar.md) 22; 0 none, also in a record from before). Offset 466 `otar_loc_off`: 0 when a net control may ask where this radio is (Net > Share location, [otar.md](otar.md) 7.7): the default, also in a record from before (so a radio already in a net shares after the update, as the user's rule wants), and set again whenever the radio joins or starts a net; 1 when the user turned it off. Offsets 467-468 `otar_cut`: a net control's last withdrawn next keyset (Net > Cancel the change, [otar.md](otar.md) 7.9), big-endian, 0 none (also in a record from before), and offset 469 `otar_cut_kid` its key ID: a member still holding it is told at its HELLO, and the next rekey numbers its keyset above it; cleared when the radio joins, starts or leaves a net. Offsets 470-471 `otar_erase`: a withdrawn next keyset's key still to erase from the codeplug ([otar.md](otar.md) 7.9), or a key the keysets forgot before its erase ran (38): offset 470 is not 0 while it is pending (the key's system + 2; 1 from a build before 2026-11-29: the managed system's), 471 its key ID; set by the radio when it drops the keyset, cleared once the key is erased, and erased again after a restart (0: none, also in a record from before). Then page 2 from offset 472: `otar_net` (`otar_net_t`): the net ID (u16), this radio's rank (0 member, 1-4 net control), flags (bit 0 in a net, bit 1 removed from it by a net control) and its X25519 private key (32 octets, all zeros: none yet) ([otar.md](otar.md) 18). A record from before reads no net and no key. The settings record is 3 pages from here. Cleared by a factory reset; the emergency wipe of the keys clears it too |
| OTAR message numbers | Offsets 508-515: `otar_msgnum`, this radio's last OTAR message number, and `otar_seen`, the last taken from net control 1 ([otar.md](otar.md) 19). A record from before reads 0 |
| OTAR message numbers of net controls 2-4 | Offsets 516-527: `otar_seen_nc[3]`, the last message number taken from net control 2, 3 and 4, so each net control's numbers are checked on their own ([otar.md](otar.md) 20). A record from before reads 0 |
| Randomness seed | Offsets 544-575: `entropy_seed`, a one-way hash of the randomness pool saved when a noise digest is stirred in, stirred back at the next start and credited nothing ([key-fill.md](key-fill.md) 6.1). Wiped with the keys. A record from before reads 0 |
| OTAR net channel | Offsets 576-603: `otar_chan`, the OTAR net's channel ([otar.md](otar.md) 7.8): receive and transmit frequencies (4 + 4), color code and timeslot (1), 3 reserved, the name (16). Set when the radio starts or joins a net and by its net control's NETCHAN, cleared by Leave. A record from before reads none |
| OTAR remote silence | Offset 604 `otar_sil` ([otar.md](otar.md) 7.11): bit 0 the user turned Net > Remote silence off (0: a net control may turn radio silence on and off, the default, also in a record from before; cleared again whenever the radio joins or starts a net), bit 1 radio silence is on because a net control turned it on (its SILENCE off may end it; cleared once silence is off). Offsets 605-606 `otar_run` ([otar.md](otar.md) 9, 31; they were reserved, so a record from before reads none): 605 is 1 while this net control holds a next keyset it made itself and its rekey run is open, 606 that keyset's key ID; set when the radio takes the key as its next keyset, cleared at the changeover, by Cancel the change, by leaving, starting or joining a net and by a wipe. A net control that restarts with it set takes the run up again. Offset 607 `otar_wipe_pend` ([otar.md](otar.md) 7.5, 32; it was reserved, so a record from before reads none): the mark of a wipe owed ([zeroize.md](zeroize.md) 4.6), in every build with the wipe: a net control's ZEROIZE or WIPE taken and not yet done, the Nth wrong key PIN's, any wipe under way. Bits 0-1: 1 the keys, 2 the whole radio, 3 the clean-up alone (the keys went, old copies may be left); bits 2-3 zero, anything else there is no mark; bits 4-7 the runs that ended with a flash step failed (was always 0: a mark of 1 or 2 from before reads the same). Saved before the answer goes out; a radio that starts with it set runs what it names, at up to 3 starts whose run fails; cleared by the wipe when every flash step went |
| key PIN | Offsets 608-631, appended after `otar_sil` (a record from before reads no PIN): `kp_flags` (bit 0 a key PIN is set, bit 1 the settings were lost with keys still stored ([key-pin.md](key-pin.md) 5.1; was reserved: an older record reads 0), bits 2-3 reserved (0), bits 4-7 the consecutive wrong PINs, saturating at 15, kept so a restart doesn't reset the back-off), `kp_wipe` (wipe the keys after this many wrong PINs, 0 off), `kp_reserved[2]` (0), `kp_salt` and `kp_hash[16]`, the first 16 octets of SHA-256 over a label, the MCU's UID, the salt, the PIN's length and the PIN: never the PIN ([key-pin.md](key-pin.md) 2, 5). Cleared by a factory reset and the emergency wipe of keys and codeplug; the keys-only wipe keeps it |
| OTAR member schedule | Offsets 632-635, appended after the key PIN (a record from before reads none): `otar_msched` and `otar_msched_at[3]`, a member's copy of its net's rekey schedule from the authority's NETCHAN ([otar.md](otar.md) 44), coded as `otar_sched` and `otar_sched_at`. The key check-in goes by it |
| OTAR message number owners | Offsets 528-543: `otar_seen_id[4]`, the DMR ID each of the four counters above belongs to (0 free): a counter is a sender's, not a rank's ([otar.md](otar.md) 7.6). A record from before reads 0, and the counters start again |
| crash report | packed into spare bits, so an older record reads as off with no target: the mode (0 off, 1 ask, 2 send at once) in `accent` bits 4-5; the target's codeplug contact number (0 none, else 1..1024, 11 bits) bits 0-5 in `theme` bits 2-7 and bits 6-10 in `updown_home` bits 2-6. `theme` and `updown_home` keep their value in bits 0-1; read and write them through `settings_theme` / `settings_updown_home` and `settings_crash_*` (`settings.h`). Firmware from before reads a `theme` or `updown_home` with these bits as out of range: the dark theme and Up/Down = channel ([crash-log.md](crash-log.md) 5.2) |

All of these are still layout 1: they were appended before any firmware with the settings store shipped. Page 0
is full: its later fields went into reserved bytes where 0 already meant
"as before" (`net_flags`, `snmp_rf_manager[3]`, `aprsis_range_km`, `snmp_flags`, `aprsis_port`, `snmp_rf_gap_s`, `aprs_power`, `aprs_cp_path`, `volume`, `vfo_talk_lo`), or the new defaults (`accent`: the filled status strip, a new look on purpose). No reserved byte is left. One-byte
fields that hold small numbers (`hotspot_allowed`, `usb_mode`) still have free upper bits (`theme` and `updown_home` hold the crash report's target, `updown_home` bit 7 the talk line order;
`accent` bits 6-7 are free); `vfo_power` does not (its "not set" is 0xFF). New settings are appended to page 1 as
plain fields; a page 2 follows when page 1 is full (2.1).

### 3.0 Who writes, and storage jobs

The settings are written through `settings_save` (debounced, written by `settings_poll` on the housekeeping task in
`app.c`). Other flash writes that a screen asks for (save to channel, the permanent talk target, factory reset) are
storage jobs: `storage_job_post(fn, ctx)` hands a function to the housekeeping task, which runs it from
`storage_job_poll` right after `settings_poll`. There is one slot: a second post while a job is pending is refused
(the UI says so), and `storage.job_busy` on the debug link shows a pending job. A job runs with no UI lock held, so
the UI keeps drawing during the flash write; the job reports back through `ui_notify`.

Factory reset (a job): `settings_defaults` into the live copy and save it at once, then `storage_native_erase`.
That erases the native area only when its first word is the native magic `STORAGE_NATIVE_MAGIC` (0x4E52444F, bytes 4F 44 52 4E)
or when it is blank already; anything else is reported as foreign and left alone. The open-firmware codeplug, the
calibration and the foreign-guarded regions (section 5) are never touched; a reset of those would need its own
second confirmation and is not offered.

### 3.1 Privacy key slots (the hook for DMR basic privacy)

The key store for `core/dmr/dmrPrivacy.c` (`dmr-voice.md` 5). System traffic keys use the codeplug settings area
([channel-modes.md](channel-modes.md) 5.4). Four slots, each a key value (`privacy_key[i]`,
u32: 16 bits are used today by Motorola and Anytone basic privacy, and the slot is wide enough for a 32-bit key
later) and a type (`privacy_type[i]`, `dmrPrivacyType_t`). `privacy_active` picks the slot in use radio-wide: 1 to
4, or 0 for privacy off. Turning privacy off keeps the key in its slot.

Today the radio core writes slot 1 when the key is set (the debug link's `RADIO` privacy op) and loads the
active slot at boot, checking it with `dmrPrivacyKeyIsValid`. A per-channel choice of key will be a slot number in
the native channel record (`codeplug-native.md` 3: 0 = the radio-wide choice, 1 to 4 = that slot). The keys
themselves stay in the settings and never go into a codeplug file, so a codeplug can be shared without its keys.

**Open: the keys are stored in plain text in the SPI NOR.** Anyone with the radio and a flash reader, or with the
CPS shim's area 1 reads, can see them. The settings area is outside what the open-firmware CPS reads by region, but area 1
reads any address. Options: refuse area 1 reads of the settings area, or obfuscate with a key from the MCU's UID.
Neither stops a determined reader, and basic privacy is weak anyway.

A slot's key check value ([key-check.md](key-check.md) 2.1) is shown in Settings > Privacy; it doesn't hide a key this
short.

The emergency wipe ([zeroize.md](zeroize.md) 4.1) erases every sector of the ring and both journal sectors, so no old
record keeps a key, then saves the settings without them as the ring's first record (`settings_scrub`,
`storage_scrub`).

## 4. The sector journal

A codeplug edit, or a CPS commit, rewrites a whole 4 KB sector: erase, then program. A cut between the two would
leave the sector erased: channels, zones or contacts gone. The journal (`core/storage/storage.c`) makes the rewrite
repeatable. It uses two sectors at `journal_addr`:

| Sector | Content |
|---|---|
| J0 | header, 16 bytes: magic `0x4C4E4A4F` ("OJNL"), target address, CRC-32 of the copy, CRC-32 of the first 12 bytes; then a "done" byte at offset 16 (0xFF = pending, 0x00 = done) |
| J1 | the new content of the target sector |

`storage_sector_write(addr, data)`:

1. If the target already holds exactly `data`, nothing is done (`storage.sector_skips`).
2. Erase J1, program the copy, read it back and check its CRC.
3. Erase J0, program the header.
4. Erase the target, program `data`, read it back.
5. Program the done byte to 0.

`storage_init()` at boot, before the settings and the codeplug are read: a J0 with a valid header and a pending
done byte means a cut after step 3. If J1's CRC matches, steps 4 and 5 run again (`storage.replays`). A cut before
the header is complete leaves the target untouched, because the header is the commit point. A cut during the replay
is replayed again at the next boot.

`storage_write(addr, buf, len)` writes any range (the codeplug editor's records, names and bitmaps). Open-firmware
channel, zone and contact records don't divide 4 KB, so some cross a sector end; two separate sector rewrites would
leave such a record half old, half new after a cut between them (a channel with the new frequency and the old
timeslot). So a write of up to 4072 bytes, which touches one or two sectors, is one transaction:

| J0 offset | Content |
|---|---|
| 0 | magic `0x324E4A4F` ("OJN2"), then the address, the length and the CRC-32 of bytes 0 to 11 and the data |
| 16 | marks, 0xFF = not yet: first sector staged, first sector done, second sector staged, second sector done |
| 20 | all done |
| 24 | the data |

1. If the flash already holds exactly the data, nothing is done.
2. Erase J0, program the header and the data, read them back (the commit point).
3. For each sector: J1 erased and programmed with the sector merged with the data, "staged"; the sector erased and
   programmed from J1, read back, "done".
4. Program "all done".

Replay: a header with a good CRC and "all done" pending finishes the sectors not done. A sector not staged has not
been erased yet, so it is merged with the data from J0 again; a staged one is copied from J1. A longer write
(none of the core's callers makes one) goes sector by sector through `storage_sector_write`. The bytes are merged
in the shared 4 KB buffer, which is shared with the CPS shim's pending sector (`storage_buffer_acquire`), so an edit
while a CPS write is going on fails cleanly instead of waiting.

A flash that is copy on write underneath offers `hal_flash_t.replace` (a NAND flash, `nand-sectors.md` 5): the
sector rewrite then calls it and checks the result. There is no journal on such a flash (J0 and J1 stay blank), because
the replace is one atomic record, and the replay at boot finds nothing to finish. The patch transaction of
`storage_write` (up to 4 KB across one or two sectors) still uses the journal.

Wear: J0 and J1 are erased once per sector rewrite. A full qdmr write is about 46 sectors, so the journal sectors
take 46 erases per write. At 100,000 cycles, that is about 2,000 full codeplug writes. Spreading the journal over a
ring is possible later. The map has room after 0x01B000.

Wear under an hourly OTAR rekey (`zeroizeTest.c` `test_rekey_wear`, 600 cycles counted on the simulated flash). A
rekey wrote the codeplug settings area twice (the new key stored, the old one removed), each a journaled sector
rewrite, and saves the settings about 5 times. Since 2026-11-29 the old key is removed by the next key's store, in
the same rewrite ([otar.md](otar.md) 37): one write of the area per rekey on an hourly schedule. The test counts both:

| Sector | Erases per rekey, before | Years | Erases per rekey, now | Years to 100,000 erases at one rekey an hour |
|---|---|---|---|---|
| the codeplug settings area (EEPROM image 0xE000) | 2 | 5.7 | 1 | 11.4 |
| J0 | 2 | 5.7 | 1 | 11.4 |
| J1 | 2 | 5.7 | 1 | 11.4 |
| a settings ring sector (15 of the ring's 128 slots per rekey) | 0.12 | 96 | 0.12 | 96 |

Nothing in this layer brings the area's own sector further down: a sector rewritten in place is erased once per
rewrite, and so is the sector holding its copy. What does is key records that are appended into erased space and
destroyed by programming their octets to 0, with a sector rewrite only when their sector is full: the key log
proposed in [codeplug-settings.md](codeplug-settings.md) 2.5 (about one erase per 89 rekeys; the ring's 96 years
are then the limit). An old key leaves no copy: after its removal its octets are in no sector, J1 included (J1 holds
the area as last written, without the key), checked for all 600 in both orders.

**Locks**: `storage_lock()` is a recursive FreeRTOS mutex around every flash sequence of the core: the codeplug
calls, a settings save, a CPS commit. `storage_quick_lock()` guards only RAM: the live settings copy. The radio task
takes only the quick lock on its own, so it never waits for an erase. The two nest one way only: a save or a scrub
holds `storage_lock` and takes the quick lock inside it, for the copy of the live settings it writes (`save_copy`,
static so that it is on no task's stack, in the cold RAM where the board has it). The quick lock is never held
across a call that takes `storage_lock`: a `settings_begin` .. `settings_end` section touches RAM only. A poll with
nothing to save takes neither.

A save from `settings_poll` that fails is tried again after 4 s, then 8, 16, 32 and every 64 s, not at every poll (a
flash whose programs fail took four slots and a sector erase per record ten times a second). A save that works,
`settings_flush` included, ends the wait. A codeplug read from the radio task (a channel
change) does take `storage_lock` and may wait out a sector rewrite (about 100 ms) during a CPS write.

A run of writes (a zone import, a CPS commit) takes and gives `storage_lock` once per record, from a task above the
waiters. A give alone only makes a lower-priority waiter ready, and the writer takes the lock again before it runs, so
the waiter would wait out the whole run (6 s for a zone import on an SPI NOR radio). The last give therefore yields
one tick when a task is waiting: each waiter waits one record at most.

## 5. Foreign region guard

The flash of a radio that ran other firmware may hold that firmware's data where our settings ring and journal go.
Before anything is erased or programmed
there, `storage_init()` classifies the region:

| Part | Ours | Anything else |
|---|---|---|
| settings slot | all 0xFF; a valid record; our magic with a torn rest; a save cut inside the magic (the bytes so far on their way to "OSET", the rest 0xFF) | other bytes |
| J0 | all 0xFF; our header (magic "OJNL"), nothing after the done byte; our patch header ("OJN2"), nothing after its data | other bytes |
| J1 | all 0xFF, or anything once J0 holds our header | non-blank while J0 is blank |

**Foreign** = some part holds other bytes **and** no valid record of ours (a settings record or a J0 header with
a good CRC) exists anywhere in the region. Then:

- `storage_init()` returns false, `storage_ready()` is false, nothing is replayed.
- Every erase and program in the region is refused. `storage_sector_write` and `storage_write` fail
  (`storage.foreign_refusals`), so codeplug edits and CPS commits fail too (the journal is the region). The CPS
  shim refuses `X 1` (`cps-protocol.md` 2.3).
- `settings_init()` returns `SETTINGS_FOREIGN` and the radio runs on the defaults in RAM; changes are kept in RAM
  and not saved.
- The debug link's view shows `settings.load=foreign`, `storage.region=foreign`, `storage.journal=foreign` and
  `storage.foreign_slots` (slots and journal sectors with other bytes).

Junk beside a valid record of ours (a torn erase of our own ring) is not foreign: the slots are skipped and
reused once their sector comes round.

**Ownership mark.** When the region is ours but holds no valid record (a blank flash), `storage_init()` programs
one valid settings slot of layout 0 and sequence 0 (no payload) in the first free slot. The settings load their
defaults past it (no settings layout is 0) and the first real save gets sequence 1. From then on a valid record
always exists, because saves never erase the sector with the newest record, so a power cut inside a journal
rewrite (J0 erased, J1 full) can't make the region look foreign at the next boot.

**Claim.** Only through the debug link, behind the chip UID token like REBOOT (`debuglink.md` 3.13). Two clients
send it:

- The web radio programming utility, right after a full backup (the backup holds the whole SPI flash, the region
  included), when `STORAGE INFO` reports the region foreign. The Codeplug Editor checks before every write and, on a
  foreign region, explains and claims only when the user confirms. Both poll INFO until the region is ours (20 s
  limit).
- `rfoundry_debug.py storage claim --out DIR`:


1. `rfoundry_debug.py storage claim` reads the settings ring, the journal and the calibration copy through the debug
   link's read-only SPI flash window (twice, compared) into `--out DIR` (refused inside any git
   work tree), then sends the claim with the token.
2. The firmware notes the request (`storage.claim_pending`). The housekeeping task (`settings_poll`) runs the claim
   (`storage_claim`, below), then saves the settings the radio is running with.
3. The tool polls until `storage.region=ours`.

`rfoundry_debug.py storage dump` saves the same files without claiming; `storage info` shows the state and addresses.

The debug link's claim is refused while the key PIN guards the keys, which includes a radio locked for its lost
settings ([key-pin.md](key-pin.md) 5.1, 10.3). On such a radio the claim is started on the radio: OK held on the PIN
screen, which then wipes the keys.

**The claim's order** (`storage_claim`). A power cut inside it must not leave a ring that reads as a new radio's
(blank and ours): the settings would load as "nothing lost", and a radio locked for its lost settings would start
open with its keys.

| Step | A cut here leaves |
|---|---|
| 1. A slot with our magic and nothing else is written: into slot 0 of the first ring sector that is blank, or, when none is, of the first sector, erased for it while the others still hold what makes the region foreign. Read back as a torn slot of ours | The region foreign as before |
| 2. Every other ring sector is erased and read back blank | Foreign while other bytes are left; then ours, with a torn slot and no set: `settings.lost` |
| 3. Both journal sectors are erased and read back blank | The same |
| 4. The region is ours; the ownership mark is written | Ours, `settings.lost` |
| 5. `settings_poll` saves the live settings: the first set in the ring | That set loads |

A step that fails stops the claim; the region stays foreign and the claim can be asked for again. Until 2026-11-29
the claim erased the whole ring, then the journal, and wrote the mark: between its last erase and the first save the
ring read as a new radio's.

## 6. Testing

| Test | What |
|---|---|
| `tests/host/settingsTest.c` | load, save, debounce, ring wrap, layout change, older and newer payload sizes; pages (a page 0 alone from an older firmware, a page newer than page 0, a save that passes over a sector holding an old page); power levels stored against another level count reset; a power cut at every flash operation of a save (the previous or the new set is in force, never neither, and never pages of two saves) |
| the journal part of `settingsTest.c` | a power cut at every one of the 701 flash operations of a sequence of sector rewrites, then a boot: every sector holds either its old or its new content, and the replayed ones the new |
| `settingsTest.c` `test_settings_owner` | the owner tag (2.2): an untagged set alone is read and saved again tagged at the next poll, once; another firmware's newer untagged set (528 bytes) beside a tagged one is not read, nothing is written at boot, its records stay, the next save numbers past them; someone else's tag alone gives the defaults; a tagged page 0 without its pages takes their defaults, not an older set's |
| `settingsTest.c` `test_settings_stale` | a stale set (2.2): records that aren't ours older than our set change nothing; newer ones set `settings.stale`, the set is kept, its OTAR net is dropped (the own message number kept) and saved at the first poll, after which nothing is stale; a stale set without a net writes nothing |
| `settingsTest.c` `test_settings_lost` | `settings.lost` (2.2): not for a blank ring, the mark alone or a set that loads; set for records with someone else's tag alone, for the mark beside a torn slot and for a foreign area, where it stays through the claim |
| `settingsTest.c` `test_scrub_cuts` | the scrub (`zeroize.md` 4.1) with a power cut at every flash unit (693 to 1386 cut points per run; rings of 8 and 2 sectors, the set inside a sector, at its end, across two): the radio always comes up on its own settings, old or new, never the defaults, the region is ours; a copy of the secret is left in the flash only while the set in force holds the caller's mark of a scrub owed ([zeroize.md](zeroize.md) 4.6), and the start that finds the mark scrubs again and leaves no copy and exactly one set |
| `settingsTest.c` `test_scrub_ring`, `test_poll_backoff`, `test_utc_clock` | the ring's scrub leaves the journal and the staging area as they were and answers busy, touching nothing, under a hold and during a codeplug write; a minute of polls on a flash that fails makes 4 tries (581 before); the UTC clock read with a `now` just before its base |
| `zeroizeTest.c` `test_rekey_wear` | 600 hourly rekeys' storage calls: erases per sector (4), one stored key at the end of each, no old key's octets in the area, the journal, the ring or the staging area |
| `tests/host/sim/sim_flash.c` | the simulated NOR: program only clears bits (violations counted), erase per 4 KB, a power cut after N operations (a torn program or erase leaves random bits) |
| `tests/host/radioCoreTest.c` `test_persist` | the radio core saves the zone, the channel and the VFO and comes back to them after a reboot |
| `tests/hil/test_cps.py` `test_settings_saved` | on the radio: a channel change is saved within 2 s (the debug link's `storage` view section, `debuglink.md` 3.7) |
| `settingsTest.c` `test_foreign` | another firmware's bytes in the ring / J0 / J1: foreign, no flash operation at all, writes refused, RAM defaults, the read window's limits; claim erases and saves; junk beside our record, our J0 header beside junk, a cut inside a journal rewrite after the mark, a cut inside the first mark: ours |
| `zeroizeTest.c` `lost_claim_cuts` | the claim's order (5): a power cut after every flash unit of a claim and the wipe that follows it never leaves a ring that reads as a new radio's while keys are stored ([zeroize.md](zeroize.md) 7) |
| `cpsTest.c` `test_foreign` | a foreign region: reads answered, `X 1` and codeplug edits refused, flash unchanged; after a claim, CPS writes work |
| `tests/hil/test_cps.py` `test_storage_region` | on the radio: the region state matches the view, reads inside the window work and outside it are refused (skips with instructions when foreign) |
| `tests/hil/test_cps.py` `test_settings_survive_restart` | opt-in `--allow-reboot`: the channel position survives a restart |
