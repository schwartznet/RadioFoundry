# The fork's codeplug settings keys

The keys this fork adds to the codeplug's settings area ([codeplug-settings.md](codeplug-settings.md)). They follow
every rule of that spec (types 3.1, a key present overrides the radio's own copy, storing 5.2); only the numbers are
the fork's own: the block 0x7E00-0x7EFF, far from upstream's keys and below the development range (0x8000 up), so an
upstream key added later never takes one of them.

The block's first numbers hold the fork's own records, written by their features and not settings keys: they have no
row here and no row in the Editor. 0x7E00-0x7E3F the net's member names (otar.md 45), 0x7E40-0x7E5F key names
(`key_name.h`), 0x7E60-0x7E66 the net's records (its log, tracking, area, key PIN, zone, policy), 0x7E67 the fork's
options (lone worker, survival mode), and at the block's top 0x7EC0-0x7EFF the OTAR roster (otar.md 18; 0x1E00-0x1E3F
before 2026-12-13, moved once after the start, since that range is upstream's Bluetooth paired list). The settings
keys start at 0x7E68 and stay below 0x7EC0.

## 1. Where they are

The defines are in `core/codeplug/codeplug_kv_fork.h`, the firmware's rows in `core/radio/radio_keys_fork.h` and the
Codeplug Editor's in the fork's block at the end of `KEYS` (`site/static/js/codeplug/kv.js`). `tools/check_keys.py`
reads this table and that header with upstream's.

## 2. Scan speed

The scan (channel scan, zone scan, dual watch) listens on each channel for the listen time; a channel with nothing heard
is left when it ends. A signal heard holds the scan; when it ends, the scan waits the resume delay before moving on (a
reply comes back on the same channel). A shorter listen time sweeps faster, at the cost of missing a weak signal or one
whose sender keys up slowly (a DMR repeater's first burst, a CTCSS decoder's settle time); 50 ms is the floor, the time
the receiver needs after a retune before a reading belongs to the new channel.

Both are on the radio under Settings > Talk & listen, and on the Codeplug Editor's Radio tab. A change on the radio
writes the key when the codeplug has one (codeplug-settings.md 5.2).

## 3. Keys

| Key | Name | Type | Value | Radio's own copy | Requires |
|---|---|---|---|---|---|
| 0x7E68 | Scan listen time | uint | 50-1000: ms the scan listens on a quiet channel (default 150), 2 bytes | `rs_scan_dwell_ms` | Scan in the build (`CONFIG_SCAN`) |
| 0x7E69 | Scan resume delay | uint | 0-10000: ms the scan stays after a signal ends before moving on (default 2000), 2 bytes | `rs_scan_delay_ms` | `CONFIG_SCAN` |

## 4. Adding a key

The next free number after the last row of 3 (and past the records above), a define in `codeplug_kv_fork.h`, a row in a table of `radio_keys_fork.h` (or a fork
file's own table), a row in the Editor's fork block of `KEYS` and a row in 3 here; then `tools/check_keys.py`.
