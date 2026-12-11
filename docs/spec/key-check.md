<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# Key check values

A key check value (KCV) is three octets computed from a key, shown as six hex digits (`3FA2C1`). Two radios, or a
radio and the Codeplug Editor, show the same KCV for the same key, so their owners can see they hold the same key
without either key being shown. Status: built and host-tested (`keyCryptoTest`, the UI flow tests, `kcv.test.mjs`);
untested on a radio.

Sources: FIPS-197 (AES), FIPS 180-4 (SHA-256). The AES form is the check value key management tools commonly show for
a block cipher key. The hashed form is ours.

## 1. Files

| Item | Where |
|---|---|
| Check values | `core/support/kcv.c` (`kcv.h`) |
| The stored keys as one list | `core/codeplug/key_store.c` (`key_store.h`) |
| Radio UI | Settings > Privacy: Key check, Stored keys, a key's details (`core/ui/ui_menus_keys.c`, `ui_svc_privacy_kcv`, `ui_svc_key`) |
| Key names | `core/codeplug/key_name.c` (`key_name.h`); the page's names and a rename by a storage job in `core/ui/ui_svc_keys.c` |
| Codeplug Editor | `site/static/js/codeplug/kcv.js`; the Key check column of a system's traffic key table (`site/static/js/editor/modesview.js`) |
| Vectors | `tests/vectors/key-check.txt`, read by the C and the JS tests |

Switch: `CONFIG_KEY_CHECK`, on by default (`config/features.mk`). SHA-256 is in the image already (support info).

## 2. The hashed check value

For every key that is not a block cipher key (3):

```
KCV = first 3 octets of SHA-256( "RFKCV1" | class | a | b | length | key )
```

| Field | Octets | Value |
|---|---|---|
| Label | 6 | ASCII `RFKCV1` |
| Class | 1 | 1 a privacy key slot (2.1), 2 a traffic key (2.2) |
| a | 1 | The privacy type, or the system type |
| b | 1 | 0, or the traffic key's algorithm id |
| Length | 2 | The key's octets, big endian |
| Key | length | 2.1, 2.2 |

The label keeps this value apart from any other SHA-256 of the same octets. The class, type and algorithm keep two
kinds of key with the same octets apart: an NXDN seed and a basic privacy key of the same number give different
values.

### 2.1 A privacy key slot

A slot of the settings store ([settings-store.md](settings-store.md) 3.1): a = its type (`dmrPrivacyType_t`: 1
8-bit BP, 2 16-bit BP), b = 0, the key = its value as 4 octets, big endian. 8-bit key 1 is `9507A7`.

### 2.2 A traffic key

A record of the traffic key family ([channel-modes.md](channel-modes.md) 5.4): a = its system's type, b = its
algorithm id, the key = the record's octets from offset 5. The key ID and the system's number are not covered: the
same key under another ID, or on another radio's system n, has the same KCV.

## 3. The AES check value

A traffic key whose algorithm is AES: the first 3 octets of AES under the key of 16 zero octets. Only 32-octet
(AES-256) keys; another length has no KCV. `kcv.c` lists the (system type, algorithm) pairs that are AES. A mode whose
keys are AES adds its row when it claims its ids ([channel-modes.md](channel-modes.md) 4), with its AES code
(`CONFIG_DMR_AES`). A build without AES shows `-` for such a key. The Codeplug Editor marks a type's traffic keys as AES
with `traffic.kcv = "aes"`.

## 4. Where it shows

| Where | What |
|---|---|
| Settings > Privacy > Key check | Slot 1's KCV, `-` with no key. OK says how to use it. Dimmed until a key type is picked. Only with the radio-wide key (`CONFIG_RADIO_BP`; not on the fork's builds, where Stored keys shows every key's) |
| Settings > Privacy > Stored keys | Every stored key, one row each: `Privacy 1 8-bit` (the type's short name, 8-bit or 16-bit), a traffic key's name (6) or the system's name and `#` key ID, its KCV as the value. The privacy slots that hold a valid key first, then the traffic keys whose system exists, in the area's order. A key with no KCV in this build shows `-`. OK opens the key's details (6); OK held on a traffic key asks to zeroize it ([otar.md](otar.md) 39). From Tools > Net > Key fill > Send a key the same list sends the key on OK ([key-fill.md](key-fill.md) 9) |
| Key details | The key's check value on its Check row (6) |
| Codeplug Editor, a system's traffic keys | A Key check column, computed from the row as typed, `-` while a field doesn't parse. Shown when the key itself is hidden |

## 5. What a KCV gives away

A KCV of a key with few possible values names the key: 8-bit BP has 255, 16-bit BP and NXDN seeds 65,536 and
32,767, and anyone can try them all. For these keys the KCV is a convenience, not a secret; the radio shows the key
itself in Settings anyway. For a 256-bit key, three octets narrow nothing an attacker can use: about one key in 16.7
million shares a KCV, and finding one still means searching the whole key space. Two different keys can share a KCV
(1 in 16.7 million): a match says the keys are almost surely the same, a mismatch that they differ.

## 6. Key details and key names

OK on a stored key opens its details, a list:

| Row | Shows | OK |
|---|---|---|
| Name | The key's name, else its label in Stored keys | A traffic key: the text screen, its name to start from; OK stores it, an empty name removes it. A privacy slot: "Only traffic keys take a name" |
| Type | The scheme in plain words: AES-256, AES-128, ARC4 (DMR AES system, by the PI algorithm ID); Motorola BP, Anytone BP, Kenwood SCR (type 6 system, algorithms 1-3); AES-256, ADP (P25 system, 0x84 and 0xAA); Scrambler (NXDN). A privacy slot: Basic privacy 8-bit, Basic privacy 16-bit, Kenwood SCR. Another: the system type's short name | - |
| System | The system's name (traffic keys only) | - |
| Key ID | The key ID (traffic keys only) | - |
| Check | The KCV, `-` with none in this build. Never the key | How to compare it |
| Send key | With key fill: Send this key, as OK on the list did before ([key-fill.md](key-fill.md) 9); a key longer than 32 octets is refused | |
| Zeroize key | With OTAR, traffic keys only: asks "Zeroize <system> #<key ID>?", a held OK says yes and goes back to the list; a key an OTAR keyset names is refused ("Key in use"), as OK held on the list ([otar.md](otar.md) 39) | |

**Key names.** A traffic key may have a name of up to 10 letters, digits and spaces, not starting or ending with a
space (the rules of a net member's name, [otar.md](otar.md) 45), shown in Stored keys and its details instead of the
system's name and key ID. A name belongs to the key slot, not to the key: the system's number, the algorithm ID and
the key ID, as a commercial radio labels a key slot. A rekey of that key ID, or the key zeroized and loaded again,
keeps the name; nothing of the key's octets goes into it. Privacy slots take no name.

Storage: one record per named key in the fork's codeplug keys, `0x7E40 + n`, n < 32 (`0x7E40-0x7E5F`; OTAR's member
names are `0x7E00-0x7E3F`): system (1 octet), algorithm ID (1), key ID (2, little endian), then the name (1 to 10
octets, no terminator). A record over the same slot is rewritten; a new one takes the first free key; 32 named keys at
most ("No room for more names"). An empty name removes the record. A record whose name breaks the rules shows no name.
The write is a storage job on the housekeeping task, as every UI codeplug write. Stored keys reads its rows a page at a
time; the page's names come with the page from one walk of the 32 keys, so a row drawn reads no flash.

A zeroize of the keys keeps the names (zeroize = keys, [zeroize.md](zeroize.md) 4.1: its ranges don't include them),
so a net that rekeys keeps its labels. A sanitize (keys and codeplug) erases the whole settings area, the names with
it. A name isn't a secret: a codeplug read shows it, as it shows the systems' names.

## 7. Tests

- `tests/host/keyCryptoTest.c`: the vectors, the AES form with `CONFIG_DMR_AES`, and that the AES form is refused
  without it.
- `tests/host/keyStoreTest.c`: the Stored keys list: a page read in one walk the same as one entry at a time. Key
  names: the rules, stored, renamed over the same record, removed by an empty name, kept through a rekey of the same
  key ID and through the key erased and loaded again, a page named from one walk, 32 at most, a damaged record.
- `tests/host/zeroizeTest.c`: a key's name kept by the keys-only wipe, gone from the flash after a sanitize.
- `tests/host/uiFlowTest.c`: Key check after a key is typed, its why-not, the Stored keys screen; OK on a key opens
  its details with its type, a key named and listed by its name, an empty name, punctuation refused, Send key, a
  privacy slot's details; with OTAR Zeroize key from the details (asked, held OK, Back, a key in use).
- `site/tests/kcv.test.mjs`: the same vectors through `kcv.js`, and the traffic key record form.
