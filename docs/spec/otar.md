<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# Over-the-air rekeying (OTAR)

Status: **phases 1-4 built** (keysets and the changeover; key pairs, the roster, joining; rekeying over the air: 14),
host-tested (`otarKeysTest`, `otarCryptoTest`, `keyStoreTest`, `radioCoreTest`, `settingsTest`, `uiFlowTest` flows
`O ...`). Phases 1 and 2 checked on air on three radios (17, 18); phase 3 and the work before phase 4 too (19, 20). Phase 4 is built and checked on air (21); the rest of 7 and 9 too (22).

A net of handhelds changes its AES-256 traffic keys over the air on a schedule, the way professional systems do, but
with no server: the key management facility is a handheld. One radio is **net control (NC)**. It makes new traffic
keys, sends each radio its copy wrapped under that radio's own key-encryption key, sees which radios acknowledged,
retries the rest, and schedules the changeover. If NC is lost, the next radio on the **succession list** takes over. A
lost radio is left out of the next rekey and can't read the net after the changeover.

## 1. How this follows professional OTAR

Professional OTAR (P25, TIA-102.AACA; TETRA and MOTOTRBO have their own, licensed with a key management facility) is
built from a small set of parts. This design keeps each of them and changes only where the server lives.

| Professional OTAR | Here |
|---|---|
| Key Management Facility (KMF): a server | Net control: a handheld, up to 4 ranked (the succession list). Each holds what it needs to act alone (5) |
| Key variable loader (KVL): loads a radio's first keys by cable | Key fill ([key-fill.md](key-fill.md)): radio to radio, X25519 and a six-digit code. Used once, to join (6); the net's active key follows over the air at once (9) |
| Unique key-encryption key (UKEK) per radio, loaded by the KVL, held by the KMF | A UKEK per radio and NC pair, derived from X25519 key pairs (5). No NC holds a copy of every radio's secret |
| Traffic encryption key (TEK) wrapped under the UKEK | The same: AES-256 TEKs wrapped with AES key wrap ([RFC 3394](https://www.rfc-editor.org/rfc/rfc3394), NIST SP 800-38F) |
| Key ID (KID) and algorithm ID sent with each call | Unchanged: DMRA AES-256, ALG 0x25 and the KID in the PI header and late-entry signaling |
| Keysets: active and inactive, switched at changeover | Two keysets, active and next, each up to 4 TEKs, one per common key reference (CKR) (8) |
| Key management messages (KMM): P25 defines several dozen (rekey, acknowledgement, hello, inventory, changeover, zeroize, and many more) | A small set of our own with the same jobs for the parts used here (7), plus roster, time and takeover for the serverless parts. Not P25's formats, and not all of its messages (23) |
| The KMM encrypted as a whole (the outer layer, under a key the radio holds), the TEKs in it wrapped again under the KEK | The same two layers: each message body encrypted with AES-256-CTR ([NIST SP 800-38A](https://csrc.nist.gov/pubs/sp/800/38/a/final)) under a key from that message's MAC key (7.6), the TEK inside wrapped under the UKEK. The outer key is the pair's (or, for a group message, the keyset's), never only the channel's, so a radio behind on keys can still be reached (23) |
| Message authentication and message numbers against replay | AES-256-CMAC (NIST SP 800-38B; [RFC 4493](https://www.rfc-editor.org/rfc/rfc4493) is the same mode for AES-128) under keys from the UKEK; message numbers per sender (7) |
| The KMF queues updates for radios that are off | NC retries 1, 2, 4, then every 8 minutes until the changeover; a radio coming back asks for keys with HELLO (a rekey request) until NC answers, and NC answers at once: its key, or "up to date" (9) |
| Crypto period: TEKs changed daily, weekly or monthly | NC's rekey schedule: by hand, or every 1, 7 or 30 days (9) |

It does not speak TIA-102.AACA's message formats: no P25 KMF can reach a DMR radio, and MOTOTRBO's OTAR is
proprietary, so there is nothing on DMR to interoperate with. The message formats are our own, built from public
standards (X25519 RFC 7748, HKDF RFC 5869, AES key wrap RFC 3394, AES-CMAC NIST SP 800-38B) on RadioFoundry's DMR data service.
The voice they protect stays standard DMRA AES-256: a radio of another make, loaded by hand with the current TEK under
its KID, still talks to the net.

## 2. Terms

| Term | Meaning |
|---|---|
| Net | The radios sharing one OTAR-managed AES system. A 2-octet net ID chosen at setup |
| Member | A radio on the net's roster |
| Net control (NC) | A member allowed to rekey and change the roster. Up to 4, rank 1 (first) to 4 |
| Radio key pair | Each member's own X25519 key pair, made on the radio from the randomness pool ([key-fill.md](key-fill.md) 6). The private key never leaves the radio |
| Roster | Each member's DMR ID, NC rank (0: not NC), revoked flag and public key. Public |
| UKEK | The key-encryption key of one member and one NC (5) |
| TEK | An AES-256 traffic key |
| CKR | Common key reference, 1-4: which of a net's TEKs a channel uses. A net with one key uses CKR 1 only |
| Keyset | Up to 4 TEKs (one per CKR), with a keyset number and a changeover time. A member holds the **active** keyset and at most one **next** |
| Keyset number | 1, 2, 3, ...; only ever goes up |
| Changeover | The moment the next keyset becomes the active one |

## 3. What it does

| Function | How |
|---|---|
| Rekey | NC makes new TEKs and sends each member a REKEY with each TEK wrapped under that member's UKEK |
| Acknowledgement | Each member answers ACK with each new key's check value. NC shows who has it |
| Retry and rekey request | NC resends to members that haven't answered; a radio that was off asks for keys with HELLO when it comes back, again until answered, and NC rekeys it or says it is up to date (resynchronization) |
| Scheduled changeover | Each keyset carries a UTC changeover time. Radios with a clock switch by themselves; NC's CHANGEOVER switches the rest |
| Overlap | Receivers hold the active and next keysets and choose by each over's KID, so radios that switch a little apart still hear each other (8) |
| Inventory | NC asks a member what it holds: keyset numbers, KIDs, check values. Never a key |
| Revocation | NC revokes a lost member and rekeys; the revoked radio gets no REKEY |
| Succession | Any NC can act. If NC 1 is lost, NC 2 takes over, revokes NC 1 and rekeys (10) |
| Roster changes | NC adds, ranks and revokes members over the air; a new member joins in person (6) |
| Time | NC broadcasts UTC for radios without a clock |
| Zeroize | Allowed by the net's policy (58.2), on by default: NC tells one member to wipe its keys ([zeroize.md](zeroize.md)) |
| Get location | Allowed by the net's policy (58.2), on by default: NC asks one member where it is, and the member answers with its position, encrypted and authenticated under their pair keys (7.7) |

## 4. Switches, files and size

| Item | Value |
|---|---|
| Switch | `CONFIG_OTAR`, on where `CONFIG_DMR_AES` and `CONFIG_KEY_FILL` are |
| Protocol | `core/otar/otar.{h,c}`: building, checking and opening messages; AES-KW and AES-CMAC over the AES-256 in `dmrAes.c`, which gains AES decryption for unwrapping (about 1 KB; it only encrypts today). Pure: no RTOS, no allocation |
| Service | `core/otar/otar_svc.c`: UDP port 4103, NC's rekey run, member answers, the changeover timer |
| Keys in use | `core/radio/radio_aes.c`: the active, next and previous keysets for an OTAR system; `DMR_AES_KEY_SLOTS` 1 to 3 |
| UI | Tools > Net and its screens (12, 58.1), Settings > Privacy rows |
| Tests | `tests/host/otarCryptoTest.c` with the RFC 3394 and NIST SP 800-38B AES-256 test vectors, `otarEngineTest.c` (the engine's rules), `uiFlowTest` flows `O ...` |

**Other modes later.** DMR only for now, but the code is split so P25 (or NXDN) can join without a rewrite:

| Layer | Knows about the mode? | Later for P25 |
|---|---|---|
| Key management: keysets, roster, UKEKs, the messages' contents, NC's logic (`otar.c`, most of `otar_svc.c`) | No: it moves bytes and keys | Nothing to change |
| Transport: send and take a message (`otar_svc.c`, one small adapter) | Yes: DMR data, UDP port 4103 | A P25 packet data adapter, or keep delivering on a DMR channel |
| Key users: the voice path asks the key store for "this net's active TEK for CKR n" | Yes: `radio_aes.c` for DMR | P25 AES voice asks the same store |

A keyset's TEKs carry no DMR-only fields, and a CKR is a reference any mode's channel can hold. Nothing for P25 is
built now.

Estimated from the key features already measured ([feature-matrix.md](../feature-matrix.md)): about 16-20 KB flash
over all phases (14), about 300 B static RAM, about 1 KB of RTOS heap while NC's net status screen is open (64
members). Phase 1's measured size is in the feature matrix; whether the rest fits is a board's free flash and RAM there.

## 5. UKEKs

Professional systems load one UKEK per radio and keep a copy of every radio's UKEK in the KMF, so whoever holds the
KMF's database holds every radio's UKEK. Here each member and each NC derive a UKEK they share without sending it, so
a backup NC needs no copy of anyone's secret:

```
shared = X25519(own private key, the other radio's public key)      all zeros: refused (RFC 7748 6.1)
PRK    = HKDF-Extract(salt = "RFOTAR1" | net ID | lower DMR ID (3) | higher DMR ID (3), IKM = shared)
UKEK   = HKDF-Expand(PRK, "RFOTAR1 ukek", 32)       AES-256 key wrap
K_mac  = HKDF-Expand(PRK, "RFOTAR1 mac", 32)        AES-CMAC
K_enc  = HKDF-Expand(K_mac, "RFOTAR2 enc", 32)      AES-256-CTR, the message body (7.6)
```

A member computes its UKEKs with the NCs (at most 4) at start-up and keeps them in RAM; an NC computes a member's
when it sends to it. Only the two radios can wrap for or authenticate as each other. Changing a radio's key pair
changes all its UKEKs (the professional "change UKEK"); NC sends the new public key with ROSTER.

## 6. Setup and joining (the key loader's job)

1. NC 1: Tools > Net > **Start a net**, then the net PIN (58.3). The radio makes its key pair if it has none, a net ID, and the first
   keyset (Generate a key, [group-key-fill.md](group-key-fill.md) 8), and becomes rank 1 of a roster of one.
2. Each new member, in person with any NC: member **Join a net**, NC **Add a member** with its DMR ID. They run key
   fill's exchange ([key-fill.md](key-fill.md) 2-4, the six-digit code on both screens) with a new payload class 3:
   member to NC its public key; NC to member the net ID and its own rank and public key. The member's HELLO 20 s
   later gets the net's active key from the NC as a REKEY to change over to at once (9). A member that already holds
   it (its codeplug was loaded with it) needs nothing more. A member that didn't manage keys starts managing the AES
   channel it joined on, with that channel's key as its active one (as Rekey > Turn on OTAR), so its HELLO goes out;
   joined on another channel, it stays unmanaged until Turn on key updates. Joining empties the member's roster first (31):
   the net control it joined at is then its only entry, and no net control of a net it was in before is left listed.
3. NC sends the new roster entry to every other member (ROSTER). NC 1 gives ranks 2-4 on the roster.

The roster can also be built in the web editor and written with the codeplug (public keys only). A radio's private
key never goes into the codeplug, a file or the editor.

## 7. Key management messages

UDP, port **4103**, over the data service's IP bearer on the net's AES channel. The messages protect themselves (7.6):
the body is encrypted and every message authenticated under keys only its sender and receivers hold, so the data layer
sends them without the channel's AES data privacy ([dmr-data.md](dmr-data.md) 13.5) and a radio that doesn't hold the
channel's current key still hears them. At most 72 octets. Big-endian.

Header, 10 octets:

| Octets | Field |
|---|---|
| 0 | 0x4F ('O') |
| 1 | Version 4 (3: ACK without the echo; 2: HELLO with key IDs, TIME to the talkgroup; 1: the body in the clear, under the channel's key only) |
| 2 | Type |
| 3-4 | Net ID |
| 5-8 | Message number: per sender, only goes up, saved across restarts |
| 9 | The sender's NC rank, 0 for a member |

The body (every octet after the header, before the MAC) is encrypted (7.6). Every message ends with an 8-octet MAC:
AES-CMAC over the sender's and the receiver's DMR IDs (3 + 3; the receiver's is the talkgroup for a group message) and
every octet before the MAC, the encrypted body included (encrypt then MAC), truncated to its first 8 octets.

| Type | Name | From, to | Carried | Body after the header | MAC key |
|---|---|---|---|---|---|
| 1 | REKEY | NC to a member | Individual, confirmed | keyset number (4), CKR (1), KID (1), changeover in UTC minutes (4), flags (1), TEK wrapped (40) | the pair's K_mac |
| 2 | ACK | member to NC; NC to member, answering its HELLO | Individual, confirmed | keyset number (4), CKR (1), result (1), check value (3), the message number of the message it answers (4) | the pair's K_mac |
| 3 | CHANGEOVER | NC to the talkgroup | Group, 3 copies 2 s apart | keyset number (4), KID (1) | from the next keyset (7.3) |
| 4 | HELLO | member to its best-ranked NC | Individual, confirmed | active keyset number (4), next keyset number (4, 0 none), flags (1: bit 0 a next keyset is held, bit 1 the sender has no clock, 32; bit 2 no next keyset is held and the three low octets of the next keyset's field are the check value of the active key, bit 3 the sender's clock is from GPS or a net control's time, 38; bit 4 from its own GPS, bit 5 the sender asks for the time, 48.1) | the pair's K_mac |
| 5 | INVENTORY | NC to a member | Individual, confirmed | none: the member answers an ACK for each TEK it holds | the pair's K_mac |
| 6 | ROSTER | NC to a member | Individual, confirmed | DMR ID (3), rank (1), flags (1: revoked), public key (32); for a member that has a name, then the name (10, zero-padded: 45) | the pair's K_mac |
| 7 | TIME | NC to each member in turn | Individual, confirmed | UTC seconds (4), flags (1: bit 0 from GPS, 47; an older NC's 22 octets have none) | the pair's K_mac |
| 8 | ZEROIZE | NC to a member | Individual, confirmed | the member's DMR ID (3) | the pair's K_mac |
| 9 | TAKEOVER | NC to the talkgroup (reserved, not built: 22) | Group | DMR ID of the NC it replaces (3), the keyset number it will rekey to (4) | from the active keyset; each member then gets a ROSTER (10) |
| 10 | LOCATE | NC to a member | Individual, confirmed | none: the member answers POSITION (7.7) | the pair's K_mac |
| 11 | POSITION | member to the NC that asked | Individual, confirmed | the LOCATE's message number (4), result (1), latitude and longitude in 1e-7 degree (4 + 4, signed), altitude in meters (2, signed; 0x8000 unknown), the fix's age in seconds (2, at most 65535) | the pair's K_mac |
| 12 | NETCHAN | NC to a member | Individual, confirmed | the net's channel (7.8): receive and transmit frequencies in Hz (4 + 4), color code and timeslot (1), name (16); the net's rekey schedule (44): its coding (1) and the next rekey in UTC minutes (3) | the pair's K_mac |
| 13 | WITHDRAW | NC to a member | Individual, confirmed | keyset number (4), KID (1): the next keyset to drop (7.9) | the pair's K_mac |
| 14 | SILENCE | NC to a member | Individual, confirmed | on (1): 1 radio silence on, 0 off (7.11) | the pair's K_mac |
| 15 | WIPE | NC to a member | Individual, confirmed | the member's DMR ID (3): wipe the whole radio (7.10) | the pair's K_mac |
| 16 | MOVE | NC to a member | Individual, confirmed | NETCHAN's body: where the net goes, the member going too (7.13) | the pair's K_mac |
| 19 | ZSEG | any radio of the net to a radio or the talkgroup | Individual, confirmed; or group | one segment of a sealed zone (47): not authenticated itself, longer than 72 octets | none: the ZONE it carries |
| 20 | ZONE | NC to a member; any radio of the net to a radio or the talkgroup | carried in ZSEG segments | a zone-share record, sealed (47) | the pair's K_mac (NC to a member), else from the active keyset (7.3, label "zs") |
| 29 | POLICY | NC to a radio | Individual, confirmed | the net's policy: flags (1), changeover in minutes (2), key expiry's default (1); to a net control the PIN's salt (4) and hash (16) (58.4) | the pair's K_mac |
| 31 | KILL | NC to a member | Individual, confirmed | the member's DMR ID (3): wipe the whole radio, then stay dead until a PC writes a codeplug (65.3) | the pair's K_mac |

Types 17 (SAYHELLO) and 18 (LEFT) are in 43.3 and 43.4. ZONE is the one message longer than 72 octets: it never goes
alone, only reassembled from its ZSEG segments (47.2).

A receiver drops and counts, and doesn't show, a message of another length, version or net, from a sender not on the
roster or revoked, with a message number not above the last one taken from that sender, or whose MAC doesn't check
(compared in constant time). Nothing is ever sent in answer to a bad MAC. A message whose MAC checks but whose number
is old isn't acted on either; a member answers that one, at most once every few minutes, "old message number" (7.6).

### 7.1 REKEY

The TEK is wrapped with AES-256 key wrap (RFC 3394) under the pair's UKEK: 32 octets in, 40 out, its integrity check
included. One TEK per message; a keyset of 4 TEKs is 4 messages. The member takes a REKEY only for a keyset number above
its active one and not below its next one, stores the TEK in its next keyset under the net's keyset number (not a count
of its own), then ACKs with the check value ([key-check.md](key-check.md)) of what it stored. A REKEY for a TEK it
already holds, same keyset, key ID and check value, is ACKed again (NC's retry). Another key under the number of the
next keyset it holds is taken only from the authority (10), whose key replaces the one held; from any other NC it is
refused. So no NC can move a member back to an older keyset. A keyset more than 8 above the active
one, above 65535, or, not flagged now, a key ID the active or previous keyset uses is refused too: one sender can't
park the net on a number the others never reach, or overwrite the key in use before the changeover. The exception is
the catch-up (9): a REKEY flagged now
from the member's best-ranked net control is the net's own keyset, taken however far above the active one (never above
65535), so a radio off through many rekeys, or cleared and joined again, catches up (23.4). A REKEY flagged now for the
keyset the member holds as its next (it missed a changeover by hand) is HELD and changes it over.

Flagged now, a REKEY is the net's active key, and three more rules follow (34):

- Its key ID may be the one the member's active or previous keyset names. Key IDs are one octet: after 255 rekeys the
  net uses an ID again, and a member back after that holds a stale key under it. The higher keyset number says the key
  is new; the record is replaced and the member changes over to it.
- From the authority, it is taken under the member's own active keyset number when the key differs (the member took
  another NC's key under that number and changed over to it, 10), and under a number between the member's active and
  next keysets (a member that was behind and already holds an open run's key). It becomes the active keyset under that
  number, the key it replaces is erased, and a next keyset above it stays with its number and changeover. From any
  other NC both are "old", as before.
- A net control takes it only from an NC ranked above it, as a wipe (7.5): flagged now, with or without drop or reset,
  it changes the radio over at once to a key maybe no other radio holds (7.12), and net control 4 must not be able to
  cut net control 1 off. A member takes it from any NC; a REKEY not flagged now is taken from any NC by all.

Changeover time: whole UTC minutes since 2026-01-01; 0 = on NC's CHANGEOVER only. Flags: bit 0 change over at the
changeover time by the member's clock; bit 1 the net's active key, which the member changes over to as soon as it is
stored (a member that joined after the rekey or missed the changeover, 9); bit 2, with bit 1, drop the keyset changed
over from at once and erase its key, with no overlap (a silent revoke, 7.12); bit 3, with bit 1, reset: from the
authority, taken whatever its number by a radio that joined in the last 10 minutes, its keysets started again from it
(7.12); bit 4, with bit 0, no TIME went with this rekey: the net control holds the member's clock GPS (48.1).

### 7.2 ACK results

| Result | Meaning | Answers |
|---|---|---|
| 0 | stored | REKEY, ROSTER |
| 1 | already held (a resend, or INVENTORY's "I hold this keyset") | REKEY, ROSTER, INVENTORY |
| 2 | older keyset refused | REKEY |
| 3 | couldn't store | REKEY, ROSTER |
| 4 | wrap check failed | REKEY |
| 5 | not managed: the radio manages no keys | REKEY, INVENTORY, HELLO (from NC) |
| 6 | refused | REKEY, ROSTER, ZEROIZE |
| 7 | asked: the user is asked first (a take over, 10) | ROSTER |
| 8 | wiped: taken, the wipe follows this ACK (7.5) | ZEROIZE |
| 9 | up to date: NC has nothing to send; keyset is NC's active one, with its key's check value (9; zeros from a build before 2026-11-28) | HELLO (from NC) |
| 10 | old message number: keyset carries the last number taken from that sender (7.6) | REKEY, ROSTER, INVENTORY, ZEROIZE, TIME |
| 11 | dropped: the next keyset named isn't held (7.9) | WITHDRAW |
| 12 | silent: radio silence on once this ACK has gone (7.11) | SILENCE |
| 13 | speaking: radio silence off (7.11) | SILENCE |
| 14 | moving: the net's channel stored, the radio going there once this ACK has gone (7.13) | MOVE |
| 15 | no channel: the net's channel stored, but the radio has no AES channel there on the net's keys and stays (7.13) | MOVE |
| 18 | held: the net control holds this member for approval (key expiry, 46); keyset 0, no check value | HELLO (from NC) |
| 19 | killed: taken, the kill follows this ACK (65.3) | KILL |

Results 8-10 have CKR 0 and came without a new protocol version: a version 4 radio from before ignores an ACK it isn't
waiting for, and counts one it waits for with CKR 0 and an unknown result as a roster entry not taken. Mixed nets keep
working during an update; the older radios just don't answer ZEROIZE, HELLO or an old number the new way. A new
version would have cut such a net in two (any other version is dropped), so the version stays 4.

Each ACK echoes the message number of the REKEY, ROSTER, INVENTORY, ZEROIZE or HELLO it answers, and the NC counts it only for the
message it sent last to that member (and a REKEY's only with the sent key's check value). A recorded ACK of an earlier
message doesn't count. A radio never sends a message numbered 0 (no saved reservation yet, 7.6): its answer waits for
the sender's retry.

### 7.3 Group message keys

A group message can't use a pair's key, so its MAC key comes from a keyset:
`HKDF-Expand(HKDF-Extract("RFOTAR1 group", the keyset's CKR 1 TEK), label, 32)` with the label "co" for CHANGEOVER
(the next keyset), the only group message. HELLO and TIME went to the talkgroup under such keys once; both are now
individual, under the pair's keys (7.4). A revoked radio never gets the next keyset, so it can't make a
CHANGEOVER; a member can, but all it can do with that is bring the changeover forward.

### 7.4 Clocks and TIME

A member's clock, in order: GPS; TIME from the net control's GPS (48); the RTC where the board keeps it through
power-off (`board.toml` `clock` = "backed", [feature-matrix.md](../feature-matrix.md)); a time set by hand. A radio with
no clock waits for CHANGEOVER.

A net control sends TIME only while its own clock is from GPS, and marks it so (flags bit 0). It never sends a time set
by hand, its board's clock or a net time of its own. A member without its own GPS time takes a GPS-marked TIME over any
other clock, however far off, and keeps it in its board's clock where it has a backed one; its clock source is then
"net". A member with GPS time keeps its own. TIME goes after every HELLO the net control answers whose clock flag
(bit 3) is clear, at the start of every rekey by the clocks (but to a member whose clock is its own GPS, 48.1), and
by Net > Send the time (48).

An older net control's TIME (22 octets, no flags) only sets a clock that has none of the others, or the net's, and
moves it at most 48 hours.

TIME goes to each member on its own, under the pair's keys, and is checked against that net control's message numbers.
It went to the talkgroup under a key from the active TEK until an independent review (2026-11-24) found that any radio
holding the TEK, a lost one included, could forge it: with the net control's ID and the highest message number it
moved every member's counter for that net control to the top, after which every REKEY, ROSTER and ZEROIZE from it was
refused as old, so the lost radio could stop the very rekey meant to shut it out (23).

### 7.5 ROSTER and ZEROIZE

ROSTER adds a member, changes a rank or a public key, or revokes. Revoking an NC of higher rank than the sender asks
the member's user first (10). A radio told it is revoked shows "Removed from the net".

A revoked radio is never sent a REKEY, whenever the revoke comes (31). A net control looks the radio up on its roster
before every REKEY and every WITHDRAW of a run, and drops a revoked radio's HELLO unanswered. Remove and Remove silently
are taken during a rekey run: the radio leaves the run at once (Key status counts the others, "1 of 1 have it"), and
its revoked entry goes to the net between the run's REKEYs. A key the radio took before it was revoked stays with it:
Cancel new key (7.9) while the run is open, or a rekey after the changeover, is the answer to that.

Since 58 the net's policy decides it while the radio is in a net and not removed (Remote zeroize, 58.2): what follows
about Allow wiping is the radio's own switch, which counts only out of a net or revoked.

ZEROIZE is taken only when the member's Net > **Allow wiping** is On. It is On by default, and set On again whenever
the radio joins or starts a net, so a radio updated from an older build gets it at its next join; the radio's user can
turn it Off. The reason: a net control is already trusted to rekey every member, and every other remote control
(REKEY, CHANGEOVER, TIME, INVENTORY, ROSTER) is always taken from it, so it is trusted to wipe a lost radio too. A
compromised net control is answered by revoking it (10), not by leaving every radio unwipeable; an owner who doesn't
want it opts out. The
member wipes its keys only ([zeroize.md](zeroize.md) 3.2). Net > **Allow locating** (7.7), which lets a net control ask where the radio is, is set the same way: On by default, On again at each join or start, Off by the user's choice.

It answers first, so NC learns the wipe happened: on a ZEROIZE it takes (MAC, fresh message number, its own ID) it
builds an ACK with result 8 (wiped), under the pair keys, echoing the ZEROIZE. From then the engine holds nothing secret
outside the flash: the pair keys, a TEK being stored and a rekey run's key are wiped in RAM, and the only thing kept is
the ACK's ciphertext. It takes and sends nothing else. Once the transport has let the ACK go (sent or failed, at most
10 s), or after 60 s whatever happens, the wipe starts. "Wiped" thus means "taken, wiping": a radio switched off in
those few seconds keeps its keys, as it would after an emergency wipe cut short. With Allow wiping Off, or from a
net control that doesn't rank above it, the member answers 6 (refused) and wipes nothing.

Since 2026-11-28 (32) the wipe is owed over a power cut too: before the answer goes out it is marked in the settings
(`otar_wipe_pend`), the answer waits until the mark is saved (at most 3 s), and a radio that starts with the mark
wipes then. The engine follows the wipe it started until the storage job has run, so a job slot taken at that moment
only delays it.

NC tries a ZEROIZE up to 3 times, 20 s apart, and stops at the answer. The member screen shows "Wipe: sending", "wiped",
"refused" or "no answer". No answer doesn't prove the radio kept its keys: it may be off, out of range, or wiped with
its answer lost. A net control is wiped only by one of
a better rank: NC 4 can't wipe NC 1 (the sender's menu refuses it too).

### 7.6 Body encryption

Each message's body is encrypted with AES-256 in counter mode (NIST SP 800-38A 6.5), then the MAC is taken over the
header and the ciphertext; a receiver checks the MAC first and decrypts only a message that passes.

| Item | Value |
|---|---|
| Key | K_enc = HKDF-Expand(the message's MAC key as the PRK, "RFOTAR2 enc", 32) (RFC 5869 2.3). Between two radios: from the pair's K_mac (5). A group message: from its group MAC key (7.3), so CHANGEOVER's comes from the next TEK and TIME's from the active one |
| Counter block | The sender's DMR ID (3), the receiver's (3; the talkgroup for a group message), the type (1), the message number (4), the sender's rank (1), then a 32-bit block counter from 0 |
| Uniqueness | A sender's message numbers only go up, so no counter block repeats under one key. They are reserved 1024 at a time, a new reservation once fewer than 512 are left: `settings_t.otar_msgnum` holds the end of the reservation, saved at once (`settings_end_soon`), and a number is used only once the flash holds a reservation above it (`settings_u32_is_saved`), as the voice MI's. After a restart numbering goes on past the saved end, whatever was unsaved when the power went. Until a reservation is saved nothing is sent; a reply built meanwhile carries number 0, which every receiver refuses, and is tried again. Every try of a message is a new number, so a net control trying a member that never answers spends one a try; reserved 64 at a time that was a settings save every 32 tries, about every 44 minutes at the old one-minute retries (2026-12-05). At 1024 it is a save every 512 numbers, and a restart skips at most 1024 of the 2^32 |
| Length | Unchanged: counter mode adds nothing, and the header carries the counter block's parts |
| In the clear | The header: type, net ID, message number, the sender's rank. The data header shows the DMR IDs anyway |

A REKEY's TEK is wrapped under the UKEK inside the encrypted body: two layers, as P25's KMM (23).

Replay state: a member keeps the last message number taken from each net control in four counters, each marked with
the DMR ID it belongs to (`settings_t.otar_seen_id`). A sender not yet counted takes a free counter, or one whose
owner is no longer a net control here. Joining, starting or leaving a net clears them, safely, because the radio then
has a new key pair: Start and Join make one, Leave wipes it.

Design rule: a group message never moves a counter that guards individual messages. A key that many radios hold (a
TEK, and so any group key from it) can be used by any of them to forge a group message; if such a message could raise
the counter that individual REKEY, ROSTER and ZEROIZE are checked against, one holder could lock a net control out of
every member (found and fixed 2026-11-24, 23.1). Today CHANGEOVER, the only group message, isn't checked against a
counter at all (an old one fails under another keyset's key). If a group message ever needs replay numbers, it gets a
counter of its own per sender, apart from the individual one. P25 keeps separate numbers per kind of destination for
the same reason.

**Old message number.** A message whose MAC checks under the pair keys but whose number isn't above the last taken from
its sender is not acted on. The member answers it with an ACK, result 10, whose keyset field carries the last number it
took from that sender and whose echo is the old message's number, at most once every 5 minutes per sender counter
(RAM only: a restart may send one more). The legitimate case is a net control whose own numbers went back (its
settings restored from an earlier copy): until now its members dropped it in silence, for good. NC takes the answer
only for a message it is waiting on (a rekey run's REKEY, a ROSTER, an INVENTORY, a ZEROIZE), from that member, echoing
that message's number. It then moves its own next number past the member's, if that is at most 65536 ahead, and sends
again at once; numbers only need to be unique and rising, so skipping some is always safe. Further ahead, the member
shows "Out of sync: rejoin" (a rejoin makes a new key pair, so counting starts again) and "out of sync" in Net
status, and the run doesn't try it again. The skip is capped so even a member with valid pair keys can't use up NC's
32-bit numbers.

Can this answer be abused? Only a message whose MAC checks gets it, so an outsider needs a recording of a real message
from a net control to this radio under the present key pair. Playing it back makes the member transmit one short ACK
at most once every 5 minutes per net control, up to four, whatever the rate of the replay: bounded, and less than the
HELLO retries a member sends on its own. The answer is encrypted and says nothing a listener can use: the message
numbers in the headers are in the clear anyway. It confirms the radio is on and in range, which its own traffic shows
too. A forged message (bad MAC) still gets no answer at all, so an attacker without a recording can't make the radio
transmit, and each forged message still costs at most the X25519 the receiver already pays for any message. The
counter isn't moved by an old number, and NC moves its own counter only forward, on an authenticated answer echoing a
message it sent. One case it doesn't fix: a net control restored from an old copy reuses its numbers, so the first
message after the restore to each member may repeat a counter block under that pair's key (its keystream) before the
member's answer comes. Its body is mostly a wrapped key or public data, but avoiding that needs a restored radio to
make a new key pair, left for later.

### 7.7 LOCATE and POSITION

A net control asks one member where it is: Net > Members > OK on a radio > 5 Get location. LOCATE (type 10, 18
octets, no body) goes under the pair's MAC key; the member answers POSITION (type 11, 35 octets) under the same pair
keys, so its position is encrypted (7.6) and authenticated like every other body: a listener sees only that a short
message went from the member to that net control.

The member takes a LOCATE only from a net control on its roster, not revoked, with a fresh message number (7.6), as it
takes INVENTORY and ZEROIZE; a radio that is only a member can't ask, and one that merely holds the traffic key can't
forge it. Its answer echoes the LOCATE's message number and carries a result:

| Result | Meaning |
|---|---|
| 0 | position: latitude, longitude, altitude (0x8000 when not known) and how old the fix is |
| 1 | no fix: the radio has no position now |
| 2 | refused: its Allow locating is Off |

The position is the one an LRRP answer would carry ([dmr-data.md](dmr-data.md)): the position service's (the board
GPS, a host feeding NMEA, or the fixed position, by the Position source setting), with the ambiguity setting applied.
A fixed position counts as a position, its age 0.

Net > **Allow locating** on the member, under Allow wiping: On by default, and set On again whenever the radio joins
or starts a net (`settings_t.otar_loc_off`, 0 = share, so a radio already in a net when it updates shares too), for the reason 7.5 gives for Allow wiping: a net control is trusted with
far more than this already. The radio's user can turn it Off; the net control then sees "refused" rather than silence.

Limits: a member answers one net control at most once every 10 s, whatever arrives; a LOCATE played back has an old
number and gets at most the rate-limited "old message number" (7.6), never a POSITION. Under radio silence
([radio-silence.md](radio-silence.md)) the member doesn't answer at all: where the radio is, said by itself, is the
last thing a radio that keeps quiet should send. The net control sees "no answer".

NC side: one LOCATE in flight at a time, tried up to 3 times 20 s apart until the POSITION echoing its last try comes;
it checks the POSITION only when it waits for one from that radio (the X25519 a MAC needs isn't spent on others). A
second Get location while one is asking says "Still asking". The answer shows on a screen of its own (the member
screen's body has room for two lines on a 128x64 display) and under the member screen's other lines once back:
"Location: asking", "no fix", "refused", "no answer", or "Location: -33.86885, 151.20930" (5 decimals) and below it the
distance and compass point from this radio's own position when it has one ("850 m NE", "1.2 km NE") with the fix's age
("40s ago", counting on while shown), or the age alone.

A radio from before LOCATE drops type 10 unread (an unknown type, `otar_peek`), so asking it ends in "no answer".
Get status (57) asks the same way for the rest: battery, last transmit and receive, key, clock, and whether there
is a fix, never where.
The protocol version stays 4, as for the ACK results of 7.2.

### 7.8 The net's channel (NETCHAN)

A net has no channel of its own: its messages go on whatever channel each radio is on, so a member tuned elsewhere
hears none of them and keeps asking for keys where nobody listens (found on the bench, 2026-11-26: a member on a
repeater channel said HELLO for minutes while net control 1 listened on the simplex channel, and nothing told its user
why; moved over, it had its keys in seconds). The net therefore has a channel that each radio knows, and the Net screen
says when the radio is away from it. Net channel alone moves no radio; Move net to channel (7.13) does.

**What it is.** Receive and transmit frequencies, color code and timeslot, and the channel's name for the screen
(`otar_chan_t`, in the fork's settings record: [settings-fork.md](settings-fork.md) 4). It is described by those, not by a
channel number, because radios in a net don't always share a codeplug: a radio is on the net's channel when it is on
DMR with the same frequencies, color code and timeslot, whatever its channel is called there. The talkgroup isn't part
of it: the messages to one radio don't use one. The name is the net control's, so the screen says what its user calls it.

**Where it comes from.** A radio that starts a net, or joins one, takes the channel it is on (none when it isn't on
DMR). Net control 1 then sets the net's: Net > **Net channel**, on the channel wanted, asks "Make AES TEST the net's
channel? Every member is told" and on OK stores it and sends NETCHAN (type 12, 47 octets; 43 before the schedule was added, 44) to every member not revoked,
one at a time, each waiting for its ACK (CKR 0, result 0 stored) and tried up to 3 times, as the roster's entries are
(7.5); the Net screen counts "Channel: sending, 2 sent, no answer 1". It goes out again:

- after the entries of every Send member list, and of Add a member's run to the new member, so a radio joined later
  learns it;
- after every HELLO net control 1 answers (9), once, its ACK not waited for: a member that was off when it changed
  learns it at its next start, on the net's channel.

**Who sets it.** A member takes NETCHAN only from the authority (10: the best-ranked net control not revoked, net
control 1 until a take over), with a fresh message number under the pair keys (7.6), and answers a backup net
control's with result 6 (refused), changing nothing: as with ranks, a backup net control can't move where its members
think the net is. On the net control's side the row says "Only the senior net control". A member's Net channel row
shows it and says "Set by the net control".

**On the screen.** Net > Net channel shows its name (its frequency when it has none, "None" before one). Tuned away
from it, the Net screen says "The net is on AES TEST" under the net's name, above "Asking for the key", on a member and on
a net control alike. Leave the net clears it.

A radio from before NETCHAN drops type 12 unread (`otar_peek`): its net control sees "no answer" for it and nothing
else changes. The protocol version stays 4.

### 7.9 Moving or cancelling a planned change (WITHDRAW)

A rekey sends the next keyset ahead of its changeover (7.1), so a net control can change its mind before the key goes
live: a changeover set for the wrong time, or a key that shouldn't be used at all (made in a hurry, or the radio that
made it lost). Without a way back, the only fix was another rekey on top and a changeover at a time nobody planned.

**Change switch time.** While a rekey run has its key made, the net control's Net screen shows Change switch time and Cancel
the change after Send member list (rows 8 and 9: Switch to new key stays 6). It takes the Key change row's choice (by hand, in 5 min, 1 h, 6 h, 24 h, counted from now) and asks "Key 90:
change over in 1 h? Every member is told". On OK the net control's own next keyset takes the new changeover,
every member is marked waiting again and is sent the REKEY again (a new message number, the same keyset, key ID and
key, the new changeover and its flag), and TIME goes out first when it is by the clocks, as at a rekey (7.4). A member
that holds that keyset as its next, with the same key ID and key (its check value), answers HELD as before and now also
takes the changeover from it; a different key under that number is still refused (7.1). Key status counts them again,
"Key 90: 2 of 3 have it".

**Cancel new key.** Cancel new key asks "Key 90: cancel it? Every member drops it". On OK the net
control drops its own next keyset and erases its key from the codeplug (the radio task's `RADIO_OTAR_DROP_NEXT`: only
the next keyset named by that key ID, never the active or previous one), wipes the key from the run, keeps the keyset's
number and key ID in its settings (`otar_cut`, [settings-store.md](settings-store.md)), and turns the run into a cancel
run: each member is sent WITHDRAW (type 13, 23 octets: keyset number and key ID, under the pair keys, its body
encrypted) in turn, waiting for the ACK and trying again after a minute, as REKEY is. Key status shows "Key 90
cancelled: 1 of 2 dropped it".

A member takes WITHDRAW only from a net control on its roster, not revoked, with a fresh message number (7.6), and
answers with an ACK (CKR 1, the keyset's number, echoing the WITHDRAW):

| The member holds | It does | ACK result |
|---|---|---|
| That keyset as its next, under that key ID | Drops it and erases its key (`RADIO_OTAR_DROP_NEXT`) | 11 dropped |
| That keyset as its next, under another key ID | Nothing (another net control's key) | 6 refused |
| That keyset as its active one | Nothing: it changed over already, too late | 2 old |
| Neither (never got it, or dropped it already) | Nothing | 11 dropped |

The net control counts "dropped" as done; "old" shows the member out of sync and isn't tried again (it changed over
alone: it is back with the net at the next rekey's catch-up, which takes a number above it, below). The cancel run ends
once every member is done, or after 10 minutes. A member that was off meanwhile is told when it comes back: its HELLO
carries its next keyset (9), and a net control that withdrew that number (and isn't above it yet) answers with WITHDRAW
before anything else. That works after the net control's restart too, the number being in its settings.

A revoked radio gets no WITHDRAW, not from the cancel run and not at its HELLO: the net sends a revoked radio nothing
but its own "Removed from the net" entry (7.5), and it leaves the cancel run, which counts and ends on the other
members. Nothing is lost by that: a cancelled key is never used, whether or not that radio drops it.

**The next rekey.** The withdrawn number is never used again for another key: a member that missed the WITHDRAW still
holds it with the old key and would refuse a different one under it. Send new key numbers its keyset above it (the step
limit of 7.1 still applies) and tells its own radio that number (`RADIO_OTAR_NEXT_KS`). A member holding the withdrawn
keyset takes the new one as its next in its place. Send new key during a cancel run ends the run: the new keyset reaches
the members still holding the withdrawn one. Switch to new key sends CHANGEOVER for the next keyset's own number.
Leaving, starting or joining a net forgets the withdrawn number.

A radio from before WITHDRAW drops type 13 unread (`otar_peek`): its net control sees "no answer" for it, and the
radio keeps the withdrawn keyset until the next rekey replaces it. It does take a moved changeover's REKEY, answering
HELD, but keeps its old changeover. The protocol version stays 4.

### 7.10 Wiping the whole radio (WIPE)

Net > Members > a member > **Wipe whole radio** (asks first, and takes OK held, [ui.md](ui.md) 2.6: "Wipe the whole radio? Keys and channels"). WIPE is ZEROIZE's
message under a type of its own, and takes ZEROIZE's path in every other way (7.5): only with the member's Allow wiping
on, only from a net control that ranks above it, WIPED answered first and the wipe after it (or a minute on), REFUSED
otherwise, 3 tries 20 s apart, the member screen showing "Radio wipe: sending, wiped, refused, no answer". The
member wipes its keys and its codeplug: the emergency wipe's Keys + codeplug scope ([zeroize.md](zeroize.md) 4),
whatever its own Wipe what says, then restarts on the built-in channels.

A type of its own, not a scope octet in ZEROIZE: a radio from before drops type 15 unread (its net control sees "no
answer"), and keeps taking ZEROIZE as it did. A wipe of the keys can't be read as a wipe of the radio, or the other way
round, by a radio of another build. The protocol version stays 4.

### 7.11 Radio silence from the net control (SILENCE)

Net > Members > a member > **Radio silence** turns that member's radio silence ([radio-silence.md](radio-silence.md))
on, or off when the last answer was on. It is taken only when the member's Net > **Allow silencing** is On (the
default, set On again at each join or start, Off by the user's choice, as Allow wiping: the user's rule for remote
controls) and from a net control that ranks above it; otherwise REFUSED.

- **On:** the member answers SILENT first, then turns silence on once the transport has let the ACK go (or a minute
  on): nothing is answered under silence (radio-silence.md 3). The silence is saved as the user's own is, and marked
  as the net control's (settings `otar_sil`).
- **Off:** only a silence a net control turned on ends here, then SPEAKING. The user's own silence stays, and the
  radio can't answer under it: the net control sees "no answer". A silence the net control turned on that the user
  turned off is the user's from then on.
- **Already silent:** no answer, as under any silence. The net control shows "no answer"; it can't tell a silent
  radio from one that is off.

The member's user can always turn silence off themselves. The net control's screen shows "Silence: sending, On, Off,
refused, no answer". A radio from before drops type 14 unread.

### 7.12 Silent revoke

Net > Members > a member > **Remove silently** (asks first, and takes OK held, [ui.md](ui.md) 2.6: "Remove silently? It isn't told. Can't be undone") takes a
radio out of the net without telling it:

1. The net control makes a throwaway key from the randomness pool and never stores it (with the pool short, as after a
   key fill, the receiver's noise is gathered first, as for a rekey's key). It sends it to that member
   alone as a REKEY flagged now and drop (7.1): a keyset number above every number of the net's (its active, its next
   and a withdrawn one), a key ID none of the net's keysets uses (a new one each try).
2. The member stores it, changes over to it at once and erases the key it held: no overlap. It answers STORED as for
   any REKEY. From then it can neither hear nor be heard on the net, and its screen shows nothing new.
3. The net control revokes it on its roster and the net's (a ROSTER to every other member), but sends the radio
   itself no ROSTER: it never shows "Removed from the net". Its HELLOs are dropped (a revoked sender), and no later
   rekey reaches it.

Tried 3 times 20 s apart. With no answer (off, out of range, or lost) the radio is revoked all the same, and the
screen says "Removed, no key taken: send a new key": only a rekey of the net locks out a radio that still holds the key.
A rekey is also the answer when the radio's key may have been copied before the revoke.

**Joining again.** The radio keeps its keyset numbers when it leaves (Leave the net keeps them, so a member that joins
again works at once), and after a silent revoke those are the throwaway's: a number above the net's, which the net's
key, an older number, never replaces (7.1). Net control 1 (the authority) sends such a radio its active key as the
catch-up REKEY flagged now and **reset** (bit 3) when its HELLO names a keyset above the net's active one that isn't
its next one or a withdrawn one (one this net never had), and to any member it added by key fill in the last 10
minutes whatever number it names: a HELLO names keyset numbers, not keys, and the throwaway may carry the net's own
number by then (found on the bench: the net had reached keyset 17 with another key, and the radio on the throwaway's
17 was told "up to date"). A radio takes a reset only from the authority and
only within 10 minutes of joining by key fill (the moment its user stands at net control 1, which is current then): its
keysets start again from the net's active one (`RADIO_OTAR_RESET`) and every other key it held is erased, the
throwaway too. At any other time, and from any other net control, a reset is an older keyset and refused (OLD): no net
control can push an older key on a radio that is a member. Found on the bench: the radio silently revoked and joined
again answered "keyset 17 differs", and its texts didn't reach the net. Nothing else runs meanwhile
(Remove, Send new key and the member list wait). Silent only in that the radio isn't told: its user will notice that the net
went quiet.

A silent revoke is taken during a rekey run too (31): the radio leaves the run, the throwaway is numbered above the
run's keyset, and the run's REKEYs to the other members wait while the throwaway's ACK is awaited.

### 7.13 Moving the net (MOVE)

Net channel (7.8) tells the members where the net is, on whatever channel the net control is on, and moves no radio:
moving a net from simplex to a repeater meant telling everyone by voice, each user changing channel by hand, and the
net control's NETCHAN going out on the repeater, where the members still on simplex couldn't hear it. Professional
radios have the console send them to the new channel. Move net to channel does that.

**The net control.** Net control 1 only (the authority, 10, as for Net channel): Net > **Move net to channel** lists this
radio's DMR AES channels on the system whose keys it manages and on the net's key (a key reference that is CKR 1, the
only one the net rekeys: a key ID 1 to 3 is CKR 2 to 4, with no key there), but the net's channel now, the only channels a net can move to (a clear channel
would have its members talk in the clear; one under other keys would leave them deaf to each other). OK on one asks
"Move net to channel to RPT AES? Every member goes, then this radio", and OK again:

1. the channel becomes the net's (7.8);
2. MOVE (type 16, NETCHAN's 43 octets, the channel never "none") goes to every member not revoked, one at a time on the
   channel this radio is on now, each waiting for its ACK and tried up to 3 times, as Net channel's NETCHAN;
3. once every member is done, answered or not, this radio goes to the channel itself, last, so no member is left behind
   on the old one with nobody there.

The Net screen counts "Move: telling, 2 moved, no channel there 1, no answer 1", then "Move: ...". A member that
didn't answer (off, out of range) is on the old channel with its net control gone: its user is told by voice, as
before, and at its next HELLO on the new channel it gets NETCHAN as usual (7.8). A member of an older build drops
type 16 (`otar_peek`) and counts as no answer: a type of its own, not a flag in NETCHAN's color code octet, which an
older radio would have stored and then never matched (always "away").

**The member.** MOVE is taken from the authority only, under the pair keys with a fresh message number (7.6); a backup
net control's is refused (REFUSED), changing nothing. Taken, the channel is stored as the net's (7.8), and the radio
looks for a channel to go to: a DMR AES channel on the managed system and on the net's key (CKR 1) with the same receive and transmit
frequencies, color code and timeslot, the one on view first, then in channel number order (its name doesn't matter,
as for NETCHAN). The ACK says MOVING (14) when there is one, NO_CHANNEL (15) when there isn't (none, or keys not
managed). Once the ACK has gone (under radio silence at once: nothing goes out), the UI goes to that channel (the zone
in use when it holds it, else the first zone that does) and shows "Net moved to RPT" on a banner that stays until
Back (found on the bench: a banner gone after 8 s went unseen, and a channel changed from afar is not to be missed). With no channel
there, or one in no zone, it stays where it is, and the banner says why: "No AES channel here on its keys: add one",
"Its channel is in no zone: add it to one". Its Net screen then says "The net is on RPT" (7.8) until it gets there.

An answer to a HELLO after a move is NETCHAN, as ever, not MOVE: only the move's own run sends MOVE (found on the
bench: the HELLO's answer was a MOVE again, and the member went there again and showed its banner again).

A move doesn't change keys: the net's keyset is the same on the new channel. **A member without the channel makes**
**it** (as built 2026-12-10; found on the bench: a member without the new channel stayed behind on the old one and
missed the next rekey there): a copy of its first DMR AES channel on the managed system and the net's key (contact,
power and key reference kept) with the MOVE's name, frequencies, color code and timeslot, added at the end of the
zone in use, and the ACK says MOVING. In the VFO, or with that zone full, the channel is made in no zone (the banner
says so). A MOVE sent again finds the made channel: no second copy. The user can go elsewhere afterwards, as from any
channel. NO_CHANNEL is left for a radio with no AES channel on the net's key to copy (keys not managed here), no free
channel number, or a failed flash write.

## 8. Keys in use

On an OTAR system a channel names a CKR, not a key ID. The radio transmits with the active keyset's TEK for that CKR
and its KID. It receives with the active, next and, for 30 minutes after a changeover, the previous keyset, chosen by
the KID in the over's PI header or late-entry signaling. After those 30 minutes the previous TEKs are wiped: a radio
captured later can't read traffic from before the last changeover.

KIDs: NC picks them: the first free key ID after the one in use, so consecutive keysets never share one.

As built, a keyset holds one TEK, CKR 1: a rekey sends CKR 1 only and INVENTORY answers for CKR 1. The format and the
keysets carry CKR 1-4, so CKR 2-4 can come without a format change.

## 9. Net control

**Key status** (NC only): a row per member, "4670501 OK 7", "4670502 waiting", "4670511 removed", and "18 of 20 have
keyset 7". OK on a row: inventory, resend, revoke, or (if that radio allows it) zeroize. A member that answered a
REKEY without taking the key (refused, an older keyset, keys not managed, another key's check value) shows "refused",
one whose ACK didn't come "no answer"; both are tried again after a minute. Found on the bench 2026-11-27: a member
that answered each REKEY showed "no answer", and nothing told the two apart.

**Rekey:** by hand (Send new key) or on a schedule (every 1, 7 or 30 days). NC fills the pool, generates the TEKs, takes
the changeover time (in 5 min, 1 h, 6 h, 24 h, at a time, or on command), then sends REKEY to every member one at a time. It
retries unanswered members 1, 2, 4, then every 8 min until the changeover, in the background while NC stays on the net's
channel. A HELLO from a member that hasn't the run's key gets its REKEY at once. At the changeover time NC sends
CHANGEOVER.
A restart of NC during a run doesn't end it (31): NC remembers that its next keyset is one it made (settings
`otar_run`) and, back on, sends the REKEY to every member again, one at a time as before. A member that has the key
answers "held" at once; one not reached before the restart gets it now. The CHANGEOVER goes at the changeover, also
when that came while NC was off. With a changeover by the clock, NC waits for its clock before it takes the run up.
Outside a rekey run, a HELLO whose active keyset number is below NC's gets NC's active key as a REKEY with flag bit 1: a member that
just joined, or that was off through a changeover, catches up and changes over to it at once. Its old key stays as the
overlap ([key-fill.md](key-fill.md)) as after any changeover.

**Rekey request (HELLO).** A member asks for keys 20 s after it starts or joins, and with Net > Ask for the key. NC answers
every HELLO it works on: with the run's REKEY or the catch-up REKEY as above, or else with an ACK, result 9 (up to
date, its own active keyset) or 5 (it manages no keys). A member behind while a run is going, holding the run's key,
gets the active key too, and takes it under its next keyset (7.1, 34). "Up to date" carries the check value of NC's
active key: a HELLO names keyset numbers, not keys, so a member that holds another key under NC's number (10) sees
that it differs and asks again at once, naming no keyset; NC then sends its active key flagged now, which the member
takes from the authority under its own number (7.1). Unanswered, the member asks again after 1 minute, 5
minutes, 15 minutes and then every 15 minutes, until NC's ACK echoing its last HELLO comes, or a REKEY from that NC
that it holds or has stored: one it refuses doesn't end the asking, and the Net screen goes on saying "Asking for the
key" (34). So
a member that came on while NC was off or out of range catches up when NC is back, without a restart, and a net
whose NC stays away costs the channel one short message per member every quarter of an hour. Its Net screen shows
"Asking for the key", "Key up to date" or "Key received".

NC doesn't check members' message numbers (19), so a recorded HELLO played back is valid. NC therefore works on at most
one HELLO every 2 s and answers each member at most once every 2 minutes, keeping the last 8 answered: at most 8
answers in any 2 minutes, however many recordings are played in turn. A HELLO newer than the one NC last answered from
that member (a higher message number, its MAC checked) is answered at once even within the 2 minutes: the member said
it again because the answer was lost (it restarted, or was off air; found on the bench, where a member restarted during
the answer waited 5 minutes for its next retry). A recording is never newer than what it recorded, so the bound above
holds. A genuine HELLO caught by the limit is asked again by its member's next retry. P25 has the same pair: a radio's rekey request answered either by keys or by "nothing
for you", and resynchronization of a radio's keys (23); P25's "warm start" is something else (a temporary key for a
radio that can't decrypt management messages), which the pair keys make unnecessary here.

## 10. Succession

Every NC on the roster can rekey and change the roster. Two rekeys at once: a member keeps the higher keyset number;
for the same number, the authority's key (the best-ranked NC not revoked, below). "The one it took first", the rule
until 2026-11-28, left each member on whichever key reached it first, and the net in two halves at the changeover; the
code then replaced the key held by any later one under another key ID, which is no better. Now (34):

- A member that holds a next keyset takes another key under that number only from the authority, and replaces the one
  it holds, whoever sent that. Any other NC's is refused.
- A backup NC sees "refused" in Key status for the members that hold the authority's key. Once the authority's REKEY
  reaches the backup NC itself, its own run ends: it takes the authority's key as its next keyset in place of its
  own and sends its own to nobody more. The authority's run retries every member each minute until the changeover, so
  every radio ends on the authority's key. The authority never gives way: with a run open it doesn't answer another
  NC's REKEY (that NC shows "no answer").
- When the authority sent no key, the backup NC's is the only one and every radio, the authority too, takes it as
  before. Two backup NCs at once with no key from the authority are not settled by themselves (each member keeps the
  first, each NC sees the other's members "refused"): the authority's Send new key settles it, its key replacing both.
- A radio that changed over to the wrong key all the same (it was out of reach of the authority's run) hears nothing
  and asks (30.1); its HELLO is not answered "up to date" by its number alone (9).

Ranks are sent by the authority alone, on its own radio too: NC 1, and after a take over the best-ranked NC left (until
2026-11-28 only rank 1 could send them, so after a take over nobody could). It gives member or a rank below its own.

Ranks: a ROSTER entry is refused when it ranks a radio above its sender, when it changes the sender's own entry, or
when it gives or changes a rank, adds a radio or changes a public key and its sender isn't the authority: the
best-ranked NC not revoked on the receiving radio's roster (NC 1 until a take over). Any NC may revoke a member; nobody
un-revokes over the air (a radio revoked joins again). So a backup NC can't make itself or another radio NC 1, revoke
the real one without the question below, bring back a revoked radio, add radios of its own, or swap a member's key so
the authority's REKEYs go to someone else.

**Take over:** NC 2 (or 3, 4), Tools > Net > Take over, names the lost NC. It sends TAKEOVER, sends each member a
ROSTER revoking that NC, then rekeys without it. A member asked to revoke an NC of higher rank than the sender shows
"NC 2 says NC 1 is lost. Accept?" and acts only on the user's yes, so a captured low-rank NC can't quietly take over a
net. Confirm on voice. As built ([ui.md](ui.md) 2.6), both ends ask and take OK held, not a press: Take over on the
net control ("Take over? NC 1 is removed for good") and Accept the take over on each radio ("NC 2 takes over? NC 1 is
revoked for good"). An accept while this radio is writing its roster does nothing and says "Busy saving: try again";
the take over still waits.

## 11. Security

| Threat | What stops it |
|---|---|
| A listener without keys | Every KMM body is encrypted under a key from its pair's (or keyset's) secret (7.6), and each TEK inside REKEY is wrapped again under a UKEK. A listener sees the DMR IDs, the message types and their times: that a rekey happened and which radios took part, not a key or the roster |
| A lost member | Revoked and left out of the next rekey. Until the changeover it can still read the net; after it, not |
| A lost NC | The next NC takes over (10). Until members accept, the lost NC can still rekey: the confirmation on each radio and the voice check are the guard |
| A net control wiping radios | Allow wiping is on by default in a net (7.5): an NC is trusted with every member's keys already, so with their wipe too. A lost or captured NC could wipe the members until it is revoked (10), which it could make unable to talk by a rekey all the same. Only a better-ranked NC wipes an NC. A radio's owner can turn it off |
| A captured NC's database | There is none: an NC holds only its own private key. It can rekey until revoked, but can't impersonate other members to each other |
| A forged REKEY, ROSTER or ZEROIZE | Needs the pair's K_mac, which only that NC and that member can derive |
| A forged CHANGEOVER | Needs the next keyset, which a radio left out of the rekey doesn't have; a revoked sender is refused |
| A forged TIME | Needs the pair's K_mac (7.4): holding the traffic key isn't enough |
| Tracking a member | Only a net control of its roster can ask where it is (LOCATE, 7.7), under the pair keys; the answer is encrypted to that net control. A replay gets no position, a member answers one net control at most every 10 s, and never under radio silence. Its owner can turn Allow locating off |
| Replay | Message numbers per sender, kept by the sender's DMR ID (7.6), and keyset numbers only go up (7.1). A radio makes a new key pair for each net it joins or starts and Leave wipes it, so a message recorded before a rejoin doesn't check under the new pair keys |
| A backup NC raising its rank | Refused by the members (10) |
| A radio in the middle of a join | The six-digit code ([key-fill.md](key-fill.md) 4): the sender's fresh nonce is committed before the other radio answers, so even with long-lived public keys the code can't be steered (1 in a million) |
| Past traffic from a captured radio | Previous TEKs are wiped 30 minutes after a changeover. Traffic since the last changeover isn't protected from that radio |
| Keys in flash | No secure element: anyone who opens a radio can read its flash ([settings-store.md](settings-store.md) 3.1). The emergency wipe and remote zeroize are the answers |
| Weak randomness | The pool's credit comes from key press timing ([key-fill.md](key-fill.md) 6); a hardware noise source would strengthen every key |
| Jamming | Nothing; a member that missed a rekey keeps its keys and asks again with HELLO |

## 12. Radio UI

| Where | Rows |
|---|---|
| Tools > Net (58.1) | Not in a net: Start a net, Join a net, This radio. A member: Roster, Request rekey (HELLO, 9; the status line under it), Net policy (Net channel, Rekey every, Remote zeroize, Remote silence, Remote locate: read only, 58.2), This radio, Leave the net, Send a zone (47.1), Net log (50) |
| Tools > Net (a net control, 58.1) | Roster (Add to roster first, then each member's page), Roll call, Rekey (Rekey now, Rekey status, Change over now; while a rekey is in progress, last of all, Move changeover and Cancel rekey: 35), Send (Send roster, Send the time, Send a zone: 47.1), Move net, Policy (Net channel, Rekey every, Changeover, Remote zeroize, Remote silence, Remote locate, Send GPS time, Change PIN, Sanitize the net: behind the net PIN, 58.2), This radio, Take over, Leave the net; with no digit Net log (50), Positions (53) and, while another net control asks, Agree and Refuse (51). A member's Remove from roster, Zeroize, Sanitize and the rest are on its own page (29, 58.1) |
| Net policy | Remote zeroize, Remote locate, Remote silence: the net's policy, fixed while in a net (40.1, 58.2) |
| Settings > Privacy | Clock source |
| Home | The AES256 badge as today; the KID on the chips line; `OFF NET` on the status strip while a member is off its net's channel (below) |

As built, every row that changes the net or a key asks first ([ui.md](ui.md) 2.6): Back says no, a digit never
answers, and what can't be undone (Leave the net, Change over now, Take over, Accept the take over, a member's
Revoke, Zeroize, Sanitize and Silent revoke) takes OK held, not a press. Change over now names the
key and how many members hold it, and warns that the others can't hear the net (23.3). Accept and Refuse the take over
are the last rows of Net, so no row moves when a take over arrives. Refuse asks too ("Refuse the take over?", a
press of OK): as the last row it is one Up from the first, and Up then OK refused a take over nobody had read.
OTAR > Change over now asks "Change this radio over to key 77?": it changes this radio over alone, and until
2026-11-29 it used the Net screen's "Change over to key 77?", which changes every member over.

**Off the net channel on Home.** After the banner (35) the status strip says `OFF NET` in the warning color for as
long as the member stays off its net's channel, and no longer once it is back (or the net's channel is this one, or
the radio has left the net): the banner is said once and goes, and a member that missed it stayed a channel away with
nothing on the screen. It stands after the mode word where both fit (128x64), else in the mode's place (the strips
of the 160x128 displays have room for three letters after the mode), and as `NET?` when the padlock and another
mark leave no room for that. With the padlock, the envelope and the GPS mark all shown, the larger fonts have no room
for either: an open point. `OFF NET` comes before `SIL`, which follows where there is room. The UI keeps the mark
(`ui_state_t.net_away`, set by `UI_EV_NET_AWAY`, dropped when `ui_svc_net_on_chan` says the radio is on the channel,
and when a scan, dual watch or a roaming zone starts: the engine is not "away" there (36) and says so again, banner
first, if that ends off the channel. Until 2026-11-29 the mark stayed through all three. Open: a member made net
control while away keeps the mark until it is next on the channel).

**A revoked member.** Its screen says "Must join again" under its DMR ID for as long as it is listed, revoked by
Revoke or Silent revoke: it stays out whatever key the net sends, until it joins again by key fill. The toast after
Revoke keeps its advice ("Revoked: rekey to lock it out"): the revoked radio still holds the key in use. The value
"revoked" is on the Revoke row alone (beside the old "Remove silently" it left "Remove ...lently" on a 160x128
display), and the question of Silent revoke is "Silent revoke for good? It isn't told", whole in the two lines a
128x64 display has under the DMR ID.

**What the radio calls things (2026-11-29: military terms).** The owner's rule, "keep all terms military terms",
reverses the plain words of 2026-11-28 (4b1e40ac2) on every key, net and privacy screen. Each is one word for one
thing on every label, value, question, toast and banner, in the radio's English; this spec uses the same words, with
the message names in capitals:

| This spec | On the radio |
|---|---|
| key management on a system (section 8) | OTAR: Turn on OTAR, Turn off OTAR, "OTAR on", "OTAR off" |
| rekey, a rekey run (REKEY) | Rekey; Rekey status; "Rekey in progress", "No rekey in progress"; the scheduled one is Rekey every, "Next rekey: 14:05", "Rekey due: change over first"; a member's HELLO by hand is Request rekey ("Requesting rekey", "No key: request rekey") |
| changeover (CHANGEOVER) | Changeover (when), Change over now (now), "Changeover at 14:10", "Changed over"; Move changeover (a move), Cancel rekey (WITHDRAW) |
| keyset number | keyset: "In use: key 77, keyset 2", Key inventory's "Its key: keyset 2 OK" |
| roster (ROSTER), the roll call, INVENTORY | Roster, Add to roster, Send roster ("Roster: sending, ..."), Roll call, Key inventory |
| revoke, a silent revoke | Revoke, Silent revoke, "revoked"; the radio itself says "Revoked" |
| ZEROIZE (keys only) | Zeroize (a member), Remote zeroize (the radio's switch), Zeroize all, Zeroize code, Zeroize what, Zeroize confirm, Zeroize after, PIN zeroize after, Emergency zeroize; the notice "Zeroized: too many wrong PINs", "Zeroized by net control" |
| WIPE (everything: keys, codeplug, settings; a factory reset) | Sanitize (a member), Sanitize the net's "Sanitize net", Emergency sanitize, "Sanitize this radio" |
| LOCATE's and SILENCE's switches | Remote locate, Remote silence; a member's LOCATE is Locate |
| MOVE (7.13), NETCHAN (7.8) | Move net (every radio goes to another channel); Net channel (which channel is the net's) |
| the authority (10): net control 1, and after a take over the best-ranked net control left | the senior net control: "Only the senior net control", the one refusal of every row that is the authority's alone (ranks, Net channel, Move net, Cancel rekey, Sanitize the net). It stays true after a take over, when it is no longer net control 1 |

Kept as they were: Net control, Net channel, Radio silence, Key fill, Key PIN, `OFF NET`, Join a net, Leave the net,
Take over, Start a net. The rule everywhere: zeroize is the keys alone, sanitize is everything. Member is a radio in
the net, radio the thing itself; key is singular where the net's one traffic key is meant. Shortened for the 128x64
displays: Settings > Privacy > Zeroize what's value Keys+codeplug became Everything (beside the longer label it was
cut). The es, it, fr and zh catalogs use their languages' military words where they exist (puesta a cero,
azzeramento, remise à zéro / RAZ; zh within the radio's 16x16 font: 清除密钥 for zeroize, 全机擦除 for sanitize, 撤销 for
revoke, as 零, 彻 and 吊 have no glyph): they need a native speaker's review.

## 13. Storage

| What | Where | Size |
|---|---|---|
| Radio private key | Its own flash record, never the codeplug or a file; erased by the emergency wipe | 32 B |
| Net ID, rank, own public key | Settings record | about 40 B |
| Roster | Codeplug records (public). Emptied by Leave, Start a net and Join a net, and by every wipe, the keys-only one and a net control's ZEROIZE too ([zeroize.md](zeroize.md) 4.1): it names who may command the radio | 40 B per member, up to 64 |
| Members' names (45) | Codeplug records 0x7E00-0x7E3F (the fork's keys), one per named member; emptied with the roster | 7-17 B per named member, none for the others |
| A net control's open rekey run | Settings record (`otar_run`): a flag and the key ID of the next keyset it made | 2 B |
| A net control's wipe taken and not yet done | Settings record (`otar_wipe_pend`): 1 the keys, 2 the whole radio (7.5, 32). The start runs it, not the engine when the net opens; what the octet says after a run that failed is in [zeroize.md](zeroize.md) 4.6 | 1 B |
| Keysets | Traffic key records of the OTAR system, plus a record with keyset numbers, changeover time and state | 32 B per TEK + 16 B |
| Message numbers | Settings record: own, and the last taken from each NC | 20 B |
| The net's channel (7.8) | Settings record | 28 B |
| The net's policy and the net PIN's salted hash (58) | Codeplug record 0x7E66 (the fork's keys), emptied with the roster | 25 B |

## 14. Phases

| Phase | What | Flash (est.) | Needs |
|---|---|---|---|
| 1 | Keysets (active, next, previous) and CKRs; 3 receive slots by KID; changeover by clock or by hand | 3 KB | #758 |
| 2 | Radio key pair, roster, joining in person (key fill class 3), UKEKs; AES-256 decryption, AES-KW and AES-CMAC with their test vectors | 6 KB | #950 |
| 3 | REKEY, ACK, HELLO, INVENTORY, CHANGEOVER, TIME; NC's rekey run, schedule and net status | 5-6 KB | phases 1, 2 |
| 4 | ROSTER changes, revocation, succession and TAKEOVER, remote zeroize | 3 KB | phase 3, #951 |
| Rest | The rekey schedule, TIME, INVENTORY, a revoked radio told (22) | 3.6 KB flash, 48 B RAM as measured on one board ([feature-matrix.md](../feature-matrix.md)) | phase 4 |

Each phase is its own PR with host tests and UI flows, and useful alone: phase 1 already gives scheduled changeovers
with keys loaded by key fill or group key fill.

## 15. Open decisions

1. Roster size: 64 proposed.
2. Remote zeroize: in, on by default in a net, each radio may opt out (decided 2026-11-26, 7.5).
3. Grace time after a changeover: 30 minutes proposed.
4. Members change over by their own clock by default when they have GPS or a kept RTC: proposed yes.
5. Upstream: propose it to RadioFoundry as an issue first, since it goes beyond ETSI and DMRA.

## 16. Tests

`otarCryptoTest`: AES-256 decryption against FIPS-197 C.3, AES-KW against RFC 3394 4.6 (a 256-bit key wrapped under a 256-bit KEK), AES-256-CMAC against the NIST SP 800-38B examples; UKEKs agree both ways and differ
for every other pair; each message built and checked, every field and MAC octet altered, wrong net, wrong sender,
revoked sender, replayed message number; REKEY rules (keyset numbers, ranks, resend); changeover by time, by message
and with clock skew; the previous keyset's wipe; a revoked radio can't make a CHANGEOVER; takeover with and without
the user's OK. UI flows for each screen.

## 17. Phase 1 as built

| Part | What it does |
|---|---|
| State | `settings_t.otar` (`otar_keys_t`, [settings-store.md](settings-store.md)): one managed system, its active, next and previous keysets as key IDs per CKR, keyset numbers, the changeover minute and whether it goes by the radio's clock. The radio's own: the codeplug is shared and not written |
| Keys in use | `radio_aes.c`: on the managed system a channel's key reference 1-4 is its CKR, anything else CKR 1. TX uses the active keyset's key; RX holds the active, next and (through the 30-minute overlap) previous keys, `DMR_AES_KEY_SLOTS` 3, chosen by each call's key ID. Changes happen between overs only |
| Changeover | By hand (Switch to next key), or at the changeover minute when the radio has a clock. The overlap is RAM: a restart ends it. When it ends, the previous keyset's keys that no keyset still names are removed from the codeplug by a storage job (`codeplug_kv_remove`; the flash sector keeps the bytes until the area is rewritten, as for any removed record) |
| Clock | `core/support/utc_clock.c`, RAM only: GPS once a minute (`position_utc_fields`, with `CONFIG_SATELLITE_TLE`), or set by hand. A board's backed RTC is not read yet (each board's hardware spec has its registers) |
| UI | Tools > Keys > 5 Rekey (was Key updates, then OTAR): Turn on OTAR (the channel on view's system, its key as keyset 1), Next key (typed key ID, which the system must hold: load it by key fill, group key fill or Generate), Change over (by hand, in 5 min, in 1, 6 or 24 h), Switch to next key, Drop the next key, Set the clock (UTC, YYMMDDhhmm), Turn off key updates. The info above the rows: keyset and key, the next key and when, the old key in its overlap, UTC |
| Requests | `radio_req_otar` (RREQ_OTAR): START, STOP, NEXT, CLEAR_NEXT, NOW, CLOCK. Refused while transmitting, except CLOCK |
| Switch | `CONFIG_OTAR`, on where `DMR_AES` and `KEY_CHECK` are |

Not in phase 1: the UI manages CKR 1 only; no over-the-air rekeying (phases 2-4); the RTC; a changeover time typed
as a time of day.

## 18. Phase 2 as built

| Part | What it does |
|---|---|
| Key pair | `settings_t.otar_net` (the fork's settings record, [settings-fork.md](settings-fork.md) 4): the net ID, this radio's rank, flags and its X25519 private key. Made from the randomness pool the first time the radio joins, adds a member or starts a net. The public key is worked out from it when needed. The emergency wipe of the keys clears it with them |
| Roster | Codeplug records 0x7EC0-0x7EFF (the fork's keys, [fork-codeplug-keys.md](fork-codeplug-keys.md); 0x1E00-0x1E3F before 2026-12-13, moved once after the start: that range is upstream's Bluetooth paired list), 37 octets each: DMR ID (3), rank (1), flags (1), public key (32). Public: it may be shared with the codeplug |
| Joining | A key fill session ([key-fill.md](key-fill.md)) where both radios use their key pair instead of a fresh one: the six-digit code the users compare authenticates the two public keys themselves. The net control sends payload class 3 (5 octets: 3, net ID, its rank, 0). The new member stores the net control in its roster and the net in its settings, and answers DONE with its own public key's fingerprint; the net control stores the member in its roster only when that fingerprint is the key the session used. A radio receiving a key (not joining) refuses class 3, and a joining radio refuses classes 1 and 2 |
| UKEK | `otar_pair_keys` (`core/otar/otar_crypto.c`): X25519 of the two key pairs, HKDF-SHA-256 with salt "RFOTAR1", the net ID and both DMR IDs (lower first), expanded to the UKEK and the MAC key (5). Both sides get the same. Used by phase 3's REKEY |
| Crypto | AES-256 decryption (FIPS-197), AES key wrap and unwrap (RFC 3394), AES-256-CMAC (NIST SP 800-38B), checked against those documents' vectors (`otarCryptoTest`) |
| UI | Tools > Keys > 6 Net. Not in a net: Start a net (this radio net control 1; random key presses first), Join a net (key fill's receiver). In a net: Members (each DMR ID, "NC" and its rank, and the fingerprint), Add a member (net control only: the member's DMR ID, then key fill's sender), Leave the net (the roster cleared, the key pair kept). The info line: the net ID and this radio's role, and its fingerprint |
| Settings record | The fork's own record (224 octets, page 8), apart from upstream's pages ([settings-fork.md](settings-fork.md)); the tests' page arithmetic follows `SETTINGS_UP_PAGES` and `SETTINGS_FORK_PAGES` |
| Size | Phases 1 and 2 together: see [feature-matrix.md](../feature-matrix.md) |

Not in phase 2: the roster isn't sent to other members (each member knows only its net control); rekeying over the
air (phase 3); revoking, succession and remote zeroize (phase 4).

## 19. Phase 3 as built

| Part | What it does |
|---|---|
| Messages | `core/otar/otar_msg.c`: REKEY, ACK, HELLO and CHANGEOVER as in 7, header 10 octets, MAC the first 8 octets of AES-256-CMAC over both DMR IDs and the message. REKEY's TEK wrapped with AES key wrap under the pair's UKEK. HELLO goes to the net control alone (under the pair's MAC key), not the talkgroup. INVENTORY, TIME, ROSTER and TAKEOVER are not built |
| Transport | `core/otar/otar_svc.c`: UDP port 4103 through the air queue (owner `AIRQ_OWNER_OTAR`); REKEY, ACK and HELLO individual and confirmed, CHANGEOVER to the channel's talkgroup unconfirmed, 3 copies 2 s apart. Up to 4 received messages held for the UI task while the radio is in a net. On an AES channel the data layer encrypts each packet under the active TEK as well |
| Net control | Net > Send new key: random key presses, then a new TEK under the first free key ID after the one in use, stored in the managed system and made this radio's next keyset; the changeover by Net > Key change (in 5 min, 1 h, 6 h, 24 h, or by hand; 5 min first), by hand when the radio has no clock. A member's Net menu is Members and Leave the net. Then REKEY to each roster member in turn: an ACK within 20 s, else "no answer" and again after 1, 2, 4, then every 8 minutes; a member's HELLO brings its REKEY at once. Key status lists each member (waiting, sent, OK, no answer, refused) and "Key 34: 1 of 2 have it". Net > Switch to new key: CHANGEOVER to the talkgroup, then this radio's own changeover. The run ends when this radio has changed over |
| Member | A REKEY from a net control on its roster, checked (MAC, unwrap, a message number above the last one taken), stores the TEK in the managed system (a storage job), makes it the next keyset with the REKEY's changeover time, and ACKs with its check value; a resend of a key it holds is ACKed "held". A member not managing keys answers "not managed". A CHANGEOVER checked under the next TEK changes over at once. 20 s after start (and after joining) a member says HELLO to its net control |
| Message numbers | `settings_t.otar_msgnum` (this radio's, one up per message) and `otar_seen` (the last taken from net control 1); 20 adds net controls 2-4 |
| Not yet | ACK and HELLO replay checks at the net control (their worst effect is a resend), several net controls, revocation, INVENTORY, TIME (radios use GPS or a hand-set clock) |

## 20. Before phase 4 (as built)

What succession needs before it can work, built on phase 3:

| Part | What it does |
|---|---|
| Message numbers per net control | A member keeps the last message number taken from each net control rank: `otar_seen` for rank 1, `otar_seen_nc[3]` for ranks 2-4 ([settings-store.md](settings-store.md)). The rank is the sender's on this radio's roster, not the header's. So NC 2's numbers, lower than NC 1's, aren't refused as replays. Starting, joining or leaving a net clears them: another net's net control 1 counts from its own numbers |
| ROSTER | Type 6 as in 7 (55 octets): one roster record under the pair's MAC key. A member takes it from a net control on its roster (not revoked; message number above the last from that rank), stores the entry (a storage job) and ACKs with CKR 0, keyset 0 and the entry's fingerprint as the check value: stored, already held, couldn't store, or refused (6). Refused: an entry that would change a net control of higher rank than the sender's, or would revoke this radio; both wait for phase 4's confirmation (10). An entry for the radio itself sets its rank (how NC 1 will name NC 2) |
| Roster run | The net control sends each wanted (member, entry) pair in roster order, one at a time, waiting 20 s for the ACK and sending each up to 3 times. A member that answers none of an entry's 3 is off or out of reach: its other entries are skipped and it counts once in "no answer" (until 2026-12-09 each entry had its own 3 tries: two members off held the channel 20 minutes after a revoke, and a key fill on it failed). After Add a member: the new member's entry to every other member and every entry but the net control's to the new member. Net > 7 Send member list: every entry to every member. The Net screen shows "List: sending, 2 sent" and "Roster: 4 sent, no answer 1". A rekey and a roster run don't run at once |
| A member's Key updates | A net's member gets its next key and changeover from the net control: Key updates shows it Switch to next key (a CHANGEOVER missed while off), Set the clock and Turn off key updates, not Next key, Change over (when) or Drop |
| Clock across a restart | On a board whose real-time clock is backed (`board.toml` `clock` rtc = "backed", [feature-matrix.md](../feature-matrix.md); the board provides `hal_rtc.h`), the radio task sets it from GPS (the first fix after a start, then every 6 hours) and from Set the clock, counting days from 2026-01-01, and marks it trusted (`settings_t.otar_rtc`). After a restart it reads it twice, 3 s apart, and takes the time only when the clock counted those seconds (within one), unless GPS came first: the clock source is then "RTC" until GPS takes over. On one radio of three the chip held the loaded time but never ran (it read a date years off at 00:00:00): the check leaves such a clock out and the radio waits for GPS. Every read and set is logged with all registers (`rtc` lines in the debug log) A clock this firmware never set (another firmware's, or after a factory reset) isn't read. Boards without one link `hal_rtc_*` defaults that hold nothing |
| Requests during an over | The radio task holds an OTAR request that comes while it transmits (up to 4, in order) and makes it between overs, instead of dropping it: a net control asks to change over as its last CHANGEOVER copy goes out, and a member to make a stored key next while traffic may be on. Found on air: the net control's own changeover was lost, so it kept sending under the old key the members had erased |
| Net control's menu | 1 Members, 2 Add a member, 3 Send new key, 4 Key switch, 5 Key status, 6 Switch to new key, 7 Send member list, 8 Leave the net. A member's: 1 Members, 2 Leave the net |

## 21. Phase 4 as built

| Part | What it does |
|---|---|
| Ranks | Net control 1: Net > Members, OK on a radio, 1 Rank cycles member, NC 2, NC 3, NC 4. The entry is stored in its own roster, then sent to every member as ROSTER, the radio itself included, which takes its new rank (20). Only net control 1 sets ranks |
| Remove (revoke) | Any net control: 2 Remove on a member or a lower net control. Its entry, flagged revoked, goes to every other member (not to the revoked radio). A rekey leaves revoked radios out, and no radio takes REKEY, ROSTER, CHANGEOVER or ZEROIZE from a revoked sender, nor sends HELLO to one. A net control of the same or higher rank can't be revoked this way: Take over is for that |
| Take over | Net control 2-4: Net > Take over takes the highest-ranked net control above it that isn't revoked as lost: revoked in its own roster and sent to every member. A member that gets a lower net control's ROSTER revoking a higher one (only the revoked flag changed) doesn't store it: it answers ACK result 7 (asked) and its Net screen shows "NC 2 says NC 1 is lost" with Accept the take over and Refuse the take over. The net control's Net screen counts these ("asked 2"). Then the net control rekeys without the lost one. The TAKEOVER group message (7, type 9) is not built: the per-member ROSTER carries it |
| Backup net controls | A net control takes REKEY and CHANGEOVER from another net control like any member, so a backup holds the net's keys; it doesn't while its own rekey run is going |
| Allow wiping | Net > Allow wiping: On (the default, and set again at each join or start, 7.5) or Off, per radio (`settings_t.otar_wipe`). ZEROIZE (type 8, 21 octets: the target's DMR ID, under the pair's MAC key) from a net control on the roster, not revoked, with a fresh message number and this radio's ID wipes its keys as Wipe all keys does ([zeroize.md](zeroize.md)) and restarts, after its ACK "wiped" has gone (7.5). With Allow wiping off it is answered "refused". A net control sends it with 3 Wipe its keys on a member, up to 3 times until answered |
| Member screen | Net > Members > OK on a radio (a net control only): 1 Rank, 2 Remove, 3 Wipe its keys, and the radio's ID and fingerprint (later 4 Check its key, 22, and 5 Get location, 25). Members shows "revoked" after a revoked radio's ID |

Checked on air 2026-11-23/24 with three radios: net control 1 made 4678512 net control 2, which wiped net control 1's
keys remotely, took over (the member asked first: "NC 2 says NC 1 is lost", then Accept), rekeyed to key 38 leaving
the revoked radio out ("Key 38: 1 of 1 have it"), and changed the net over: both calls AES-256 under key ID 0x26.

## 22. The rest of 7 and 9 (as built)

| Part | What it does |
|---|---|
| Rekey schedule | Net > New key every: Off (default), 1 day, 7 days, 30 days, on each net control (`settings_t.otar_sched` and `otar_sched_at`, [settings-store.md](settings-store.md)); it needs a clock. The Net screen shows "Next rekey: 2026-11-30 14:05". When it is due and no rekey, roster run or next key is under way, the net control starts a rekey whose changeover is 60 minutes later by the clocks, and sets the next one. Its key is made when the pool is full: the radio's own key presses fill it, as for Send new key |
| CHANGEOVER at the changeover | A rekey run that changes over by the clocks ends with the net control's own changeover; it then sends CHANGEOVER (3 copies) for members without a clock. Not after Switch to new key, which sent its own |
| TIME | Type 7 (23 octets: UTC seconds since 2026-01-01, flags: bit 0 from GPS) to each member in turn, under the pair's keys (7.4; it went to the talkgroup under a group key before 23.1). Net > Send the time, at the start of every rekey that changes over by the clocks, and after every answered HELLO whose clock flag is clear. Sent only from GPS (48; until 2026-12-04 also from the board's clock or a time set by hand). A member takes it from a net control on its roster, not revoked, with a fresh message number. Marked from GPS, the radio task takes it over any clock but the radio's own GPS, with no limit to the move, and writes it to the board's backed clock (48). An older net control's 22-octet TIME, unmarked, is kept only when the radio has no clock or only the net's, moving that one at most 48 hours |
| INVENTORY | Type 5 (18 octets, no body) from a net control: Net > Members > OK on a radio > 4 Check its key. The member answers an ACK (result 1, CKR 1) for its active keyset and one for its next, each with that key's check value; never a key. The member screen shows "Keys: keyset 7 OK, keyset 8 OK" (the key matches this radio's of that keyset), "differs", "asking" or "no answer" |
| Removed from the net | Remove now tells the revoked radio too: its own entry, revoked. It takes it from a net control above its own rank (any net control, for a member), stores it, ACKs, and its Net screen shows "Removed from the net"; it says no HELLO after that. Leave the net clears it. A take over still doesn't tell the lost net control |
| Joining after a rekey | Key fill goes in the clear on the AES channel ([dmr-data.md](dmr-data.md) 13.5), so a radio whose codeplug holds only an older key can still join. Found on air: before, the joining radio dropped the net control's key fill under the new key and the join failed. The join itself carries no key: on air the joined radio stayed on its old key, its HELLO and the net control's REKEYs each dropped under the other's channel key. Section 23 fixes that |
| TAKEOVER | Not built: the ROSTER each member gets (21) carries it and is answered member by member, which a group message wouldn't be. Type 9 stays reserved |
| Net control's menu | 1 Members, 2 Add a member, 3 Send new key, 4 Key switch, 5 Key status, 6 Switch to new key, 7 Send member list, (8 Take over on net control 2-4), New key every, Send the time, Allow wiping, Allow locating (25), Leave the net |

Checked on air 2026-11-24 (net control 2 and one member): Check its key showed "Keys: keyset 7 OK"; New key every 1 day showed the next rekey a day on; Send the time went out (the member, with GPS, kept its own clock, as 7.4 says; the rule for a radio without a clock is host-tested in `radioCoreTest`); revoking the member made it show "Removed from the net". Then, in a fresh net: a rekey to key 78 "in 5 min"; the member, its GPS turned off and restarted (its board clock doesn't run), had no clock and changed over at 01:23 on the net control's CHANGEOVER (3 data bursts 2 s apart at the changeover); Send the time then set its clock (source "net"). A scheduled rekey firing is not yet seen on air (host flows only).

## 23. Messages that protect themselves (as built)

Found on air 2026-11-24: a radio that joined net 8B16 after its rekey to key 78 held only key 77. The join worked
(key fill goes in the clear), but OTAR's messages went under the channel's AES data privacy, under each radio's own
active key: the member dropped the net control's 8 REKEY packets under key 78, and the net control dropped the member's
HELLO under key 77 (`data.privacy_rx_dropped`). A member switched off through a changeover would be stuck the same way.

| Part | What it does |
|---|---|
| Version 2 | The body encrypted under K_enc (7.6), encrypt then MAC. Version 1 messages are refused (all radios of a net run the same build) |
| In the clear at the data layer | Port 4103, like key fill's 4101 (`dmrDataUdpClear`, [dmr-data.md](dmr-data.md) 13.5): no privacy header, not refused on an AES channel, taken by any radio |
| Catching up | A HELLO outside a rekey run whose active key isn't the net control's gets its active key as a REKEY flagged "now" (7.1, 9) |
| Message numbers | Reserved 1024 at a time (64 until 2026-12-05) and used only once the reservation is in the flash (7.6) |
| Joining unmanaged | A radio that joins without managing keys starts managing the AES channel it is on (6). Found on air: a fresh radio joined, answered Check its key with "Keys: none", and said no HELLO, so it never caught up |

**Compared with P25 OTAR.** A P25 key management message has three protections: the TEKs inside wrapped under the
radio's KEK, the message body encrypted again under a traffic key (the outer layer), and a MAC with message numbers
against replay. Each has its counterpart here:

| P25 KMM | Here |
|---|---|
| TEK wrapped under the radio's UKEK | TEK wrapped under the pair's UKEK, AES-256 key wrap (RFC 3394 / NIST SP 800-38F KW) (5, 7.1) |
| KMM body encrypted (outer layer), the key named in the KMM | Body encrypted with AES-256-CTR (SP 800-38A) under the pair's or the keyset's K_enc (7.6). The key is implied by the sender, receiver and type, never the channel's alone |
| MAC and message numbers | AES-256-CMAC (SP 800-38B) truncated to 64 bits over both DMR IDs, the header and the ciphertext; message numbers per sender (7) |
| First keys loaded by a KVL in person | Key fill in person or over the air with the six-digit code ([key-fill.md](key-fill.md)); the active key follows by REKEY (6, 9) |
| UKEK held by the KMF | Derived by both radios from X25519 key pairs (RFC 7748) through HKDF-SHA-256 (RFC 5869); no radio holds another's |

What it is not: it doesn't speak TIA-102.AACA's formats (1), and no part is certified (no P25 CAP testing, no FIPS 140
validated module). The algorithms are the published ones above, each checked against its standard's test vectors in
`otarCryptoTest`.

Checked against the standard (TIA-102.AACA-D, 2026-11-26, compared section by section, nothing taken from its text):
the inner layer is the same key wrap with the same key field (AACA-D 13.3); the MAC is the same AES-256 CMAC truncated
to 8 octets (13.5.2.2); and sending the messages self-protected over UDP with no link-layer encryption is the
standard's own model for IP delivery (12.3). The differences are deliberate: the outer layer's key here comes from the
pair (or the keyset for CHANGEOVER), where P25 uses a traffic key the radios share, so another radio holding that key
can neither read nor forge an individual message here; the outer mode is CTR with an implied counter block where P25
uses OFB with a sent MI; and the MAC key comes from HKDF over the pair secret, where P25 derives one per message from a
traffic key with an SP 800-108 KDF. Message numbers are 32-bit and only rise, where P25 uses 16 bits with a window.
The comparison also found the gaps this design now closes: ZEROIZE answered before the wipe (7.5), HELLO always
answered and retried (9), and an authenticated answer to an old message number (7.6); and the rule that group and
individual messages don't share a replay counter (7.6). What the comparison left open is settled in 26: withdrawing or
rescheduling a next keyset over the air is built (7.9); the other three aren't, for the reasons given there.

Checked on air 2026-11-24, net 8B16: both radios flashed with this build; the member, joined after the rekey and
still on key 77, restarted, said HELLO and got key 78 from the net control as a REKEY flagged now. 45 s after start its
Key updates showed "Keyset 2: key 78", old key 77 heard; `data.privacy_rx_dropped` stayed 0 on both (nothing went under
the channel's key).

Then a fourth radio, fresh from stock firmware with only key 77 in its codeplug and no keys managed, joined net 8B16
(code compared) on this section's last change. With no further step it started managing the channel's keys, said HELLO
and took key 78: the net control's Check its key showed "Keys: keyset 2 OK". All four radios hold key 78.

Missed changeover, on air the same day: with 4675810 switched off, the net control rekeyed by hand to key 79 (Net
status "Key 79: 2 of 3 have it", the off radio "no answer") and changed the net over. Switched back on, 4675810 said
HELLO from key 78 and took key 79 as a REKEY flagged now: 45 s after start its Key updates showed "Keyset 3: key 79", old
key 78 heard, `data.privacy_rx_dropped` 0.
A call from the net control then reached both cabled members as AES-256 (PI header algorithm 0x25) under key ID 79.

Tests: `otarCryptoTest` (a body's octets aren't in the message, the same body under the next message number encrypts
differently, a changed ciphertext octet fails the MAC, opening leaves the message unchanged, version 1 refused);
`dmrDataServiceTest` (port 4103 goes in the clear, mixed ports don't).

### 23.5 Through a repeater

Result: **passed on 2026-11-29**, one radio in a car and the net control at the bench, through the UHF repeater
451.650 / 456.650 (about 16.6 km from the bench). Net 0E95 on 19f88d72 (Off Grid). The car radio, 4670501, joined at
the bench on AES TEST (464.5 simplex), then drove off; out of simplex range its user put it on the repeater channel and
the net control was put on it over the debug link. The other members stayed on AES TEST at the bench (side by side,
radios overload each other through a repeater, key-fill.md 2.1).

| Check | Result |
|---|---|
| Voice, car to bench | Two calls heard by the net control at -89 / -90 dBm, AES-256 under the net's key (PI key 77, then 78 after the change), clean ends |
| Key inventory (INVENTORY) | "Its key: keyset 1 OK" |
| Rekey by hand (key 78, changeover by hand) | the car radio "OK" (stored and ACKed); the three bench members "no answer", as they couldn't hear the net control there |
| Change over now | sent; the car radio's next call came under key 78 |
| Get location (LOCATE / POSITION) | one answered with a position, two "no answer" while driving (every try failed at the data layer: no link ACK through the repeater) |

Found on the way:

- **Key reference.** The bench codeplug's repeater channel SNT TAC A is on key ID 1 (key reference 2), which OTAR
  takes as CKR 2 (otar_keys.c `otar_ckr`): the net rekeys CKR 1 only, so the channel had no key on the net control
  (Home showed NO KEY, `dmr.privacy` 0; it can't transmit there, never in the clear). Its twin 84 AES RPT (same
  frequencies, key ID 77, so CKR 1) carries the net's key. Move net offered SNT TAC A all the same (it checked the
  system, not the CKR): fixed, it and a member's MOVE take only channels on CKR 1 (7.13).
- **A revoke tells the net** (7.5), one member at a time, tries included, and a second revoke waits for it ("Busy: the
  roster is going out"): with members out of reach, each revoke costs minutes. Not changed yet.
- **Bench state afterwards:** 4675810 was revoked during the test and joined again (code compared, a new key pair);
  the bench members took key 78 with Request rekey once the net control was back on AES TEST.

Still to try: a member that hears the net only through the repeater during a timed changeover, and the roster sent
through it.

Tried from the bench on two repeaters, neither could be used:

| Repeater | What happened |
|---|---|
| UHF pair 451.650 / 456.650, about 16.6 km | The net control, moved, reached it at times (voice through, both ways, at times); a member at the bench received its OTAR messages and ACKed them at the link layer, but none of its ACKs reached the net control. OTAR retried and reported "no answer", as it should |
| VHF pair 152.300 / 157.560, about 8.7 km (an AES tag put on a clear channel for the test, removed after) | `dmr.tx_error=no_repeater` on 9 of 10 wake-ups; once it opened, the over dropped within half a second. A stock-firmware radio at the same spot transmitted a clean call (SDR on the input: colour code 01, group call) that the repeater never repeated (SDR on the output: nothing): stock firmware talks without the repeater's answer, ours waits for it. With our net control (better placed) set to the stock radio's talkgroup, it heard none of those calls either; what sounded like a connection was the stock radio's own key-up beep. So the path, not the firmware |

To finish it: the radios farther apart, each with a solid path to the repeater (outdoors, a window, an outside
antenna, or a repeater with line of sight). Radios close together also fail through a repeater for another reason:
the repeater's output overloads a receiver next to the sender (key-fill.md 2.1). The test then is the roster, a rekey
and a changeover through it, as in 23.3.

### 23.4 A radio cleared and joined again (2026-11-25)

The test: 4674131 had every key cleared (Settings > Privacy > Wipe all keys: traffic keys, key pair, net and keysets),
stayed on the AES TEST channel, joined net 8B16 again by key fill from the net control (code compared, OK on both), and
had to get the net's active key (keyset 12, key 89) over the air, all without the channel's key. Three bugs stood in the
way; each was fixed with a host test that fails without the fix, then checked on air.

| Found | Fix |
|---|---|
| The member heard key fill's offer and never answered: `data.tx_gave_up` 9. 13.5's queue let clear self-protected packets through, but the start of each transmission still asked for the channel's key | Each list carries whether it may go on `canTransmitClear` (a clear self-protected packet, a link response). `dmrDataServiceTest` now checks the list starts, not that it was built |
| Joined, it stayed "Key updates off": a radio started managing the channel's keys on joining only when it held the channel's key, so it never said HELLO | A radio not managing keys yet starts on any AES channel (6); the catch-up brings the key (`otarEngineTest`). One that manages them already (Leave the net keeps them) keeps its keysets: starting again would put it back on keyset 1 (found in review) |
| Managing from keyset 1, it refused the net's catch-up REKEY for keyset 12: more than 8 ahead (23.2) | The best-ranked net control's catch-up, flagged now, is taken however far ahead (7.1). Any other REKEY keeps the limit, none passes 65535 |

After the three fixes: the rejoined member said HELLO 20 s after start, took key 89 as a REKEY flagged now and changed
over. Its Key updates showed "Keyset 12: key 89", and a 2 s call from it reached the net control as AES-256
(`call.rx_encrypted_calls` 1, 90 frames, none dropped). Both radios: `airq.failed` 0, `data.tx_gave_up` 0.

On air after the review's fix: a member on keyset 12 left the net and joined again by key fill (code compared on
both screens); its Key updates still showed "Keyset 12: key 89".

Left, documented (review): a member that a backup net control joined has only that net control on its roster until net
control 1 is added, and ROSTER from the backup can't add a better rank, so that backup is its authority and its catch-up
may jump the member's keyset. It needs a backup net control that is compromised or broken.

Also seen: with its keys cleared the radio refused PTT on the AES channel (no frame sent), so nothing went out in the
clear. The debug view's `tx_deny` shows the last refused PTT only, not whether the channel can transmit now.

### 23.3 On air, 2026-11-24 night and 2026-11-25

Four radios, net 8B16. Each finding below was fixed, tested on the host and then on air unless it says otherwise.

| Found | Fix |
|---|---|
| Storing a new traffic key reused a slot in use: the net control's active key 85 was overwritten | A new key goes after the highest slot in use, else the first free one (`codeplug_traffic_key_set`). The net control got key 85 back by key fill on a channel without encryption |
| An AES channel without its key refused every transmission, so that net control could send no OTAR message at all | Clear self-protected packets and link responses still go ([dmr-data.md](dmr-data.md) 13.5, `canSendClear`). Tested on the host only, not provoked on air |
| Link responses were dropped on a channel that encrypts data: every confirmed packet went its full tries and was reported failed (Send member list: 3 failed, about 14 clear drops) | Responses are taken. Afterwards: net control 6 sent 0 failed, member 4 sent 0 failed, `data.clear_rx_dropped` 0 on both |
| A stray key press in Net changed the net over to key 87 before the members had it (one caught up by HELLO after a restart) | Switch to new key and Leave the net ask first (12) |

2026-11-25: Send new key by hand to key 89 from the receiver's noise, no key pressed. Key status went from sent to OK on
its own, "3 of 3 have it" about 40 s after the start. (The night before, the screen was thought not to refresh. It does:
it redraws every second, and `uiFlowTest` "a member's ACK" checks it.) Switch to new key then showed "Change over to
key 89? 3 of 3 have it". A second 6 and then Back left the net on keyset 11; 6 then OK changed all four radios to keyset
12. On a member, Leave the net showed "Leave the net? Rejoining needs a key fill" and Back kept it in the net. The host
tests also pass under ASan and UBSan (91.1 % of lines).

### 23.2 Second review (2026-11-24)

A second reviewer, given the code and specs after 23.1, found among others these, each confirmed against the code and
fixed:

| Finding | Fix |
|---|---|
| One passing noise grab credited the whole pool; the health tests catch a broken source, not a crafted one: a strong carrier modulated into a staircase could pass them | Credited only on a quiet channel (signal at -100 dBm or below before and after the grab); a saved seed ([key-fill.md](key-fill.md) 6.1) |
| Any NC could un-revoke a radio, add radios or swap a member's public key on every radio, NC 1 included | Only the authority adds radios, changes keys or ranks; nobody un-revokes over the air (10) |
| Keyset numbers had no upper bound: one REKEY of keyset 65535 flagged now left every later rekey "old"; a REKEY's key ID could be the active key's | At most 8 above the active keyset, never above 65535, no key ID in use (7.1); an NC at 65535 starts a new net |
| A member holding the next keyset that missed a changeover by hand answered the catch-up HELD and stayed behind | HELD and changes over (7.1) |
| ZEROIZE ignored rank: NC 4 could wipe NC 1 | Only from a better rank, on both sides (7.5) |
| The NC took any ACK of the right keyset, roster ACKs with no check at all, so a recorded ACK could report a revocation as delivered; a member could send ACKs numbered 0, two sharing a counter block | ACK echoes the request's number (version 4, 7.2); nothing is sent numbered 0 |
| A member's replay counter was saved after changes rested; a demoted NC's counter could be reused from 0 | Saved at the next poll (`settings_end_soon`); a counter is reused only for a radio gone from the roster or revoked |

Left, documented: a roster change from a lower NC isn't held for NC 1's user (it is limited to revocations); a fifth
NC (after demotions) finds no counter while four NCs are on the roster; a TIME delivered up to 48 h late can move a
clockless member's clock back; replaying members' HELLOs in turn still makes the NC answer (this said once per 2 minutes each; the single slot it kept really let two members' HELLOs in turn through every 2 s, bounded since 2026-11-26 to 8 answers per 2 minutes, 9);
the noise grab blocks the radio task for about 120 ms; a Leave cut off by a power loss leaves the old roster for the
next join. `otarEngineTest` covers each new rule (56 checks, each rule disabled in turn fails it); the wipe's rank
check and the noise gate's signal reading are checked by reading the code and on air, not by host tests.

On air the same night, all four radios on this build: Send new key on NC 1 with no key pressed made key 84 from the
receiver's noise (3 grabs: 2 credited nothing as "loud", the signal then -101 dBm against the -100 gate, 1 passed) and
reached all three members, each ACK echoing its REKEY ("Key 84: 3 of 3 have it"). The same radio's floor read -90 to
-92 dBm minutes later: a fixed -100 dBm gate turned many grabs down on a busy bench. The gate now follows a floor the
radio learns while idle, plus 6 dB, capped at -85 dBm ([key-fill.md](key-fill.md) 6.1).

### 23.1 Independent review (2026-11-24)

A reviewer given only the code and these specs found, among others, five issues confirmed against the code and fixed:

| Finding | Fix |
|---|---|
| TIME, under a key every TEK holder has, moved the counter that guards REKEY: one forged TIME blocked every later rekey (critical) | TIME goes to each member under the pair's keys (7.4) |
| A member ignored the REKEY's keyset number, so any NC could move it back to an older key; HELLO went to the first NC on the roster and compared 8-bit key IDs | Members take the net's keyset numbers (`RADIO_OTAR_NEXT_KS`) and only a higher keyset (7.1); a resend is HELD only with the same check value; HELLO carries keyset numbers and goes to the best-ranked NC (version 3) |
| A backup NC could raise its own rank to 1, then revoke NC 1 without the take-over question | Rank rules in ROSTER (10) |
| Message numbers cleared at a rejoin while the pair keys stayed the same: recorded REKEY, ROSTER and ZEROIZE replayed; counters were per rank | A new key pair per net, counters per sender ID (7.6) |
| The join's code didn't bind long-lived public keys: a radio in the middle could search a million keys offline | Key fill version 2: the sender's fresh nonce in the commitment ([key-fill.md](key-fill.md) 4.1) |

Also fixed: CHANGEOVER from a revoked NC is refused; a member works its pair keys out again after a ROSTER (a changed
public key); key presses a host injects over the debug link aren't counted as randomness ([key-fill.md](key-fill.md) 6).

On air the same day, all four radios on this build: a rekey "in 5 min" from NC 1 found every member waiting and the
net control's new key already due. The changeover had been fixed when Send new key was chosen, and the 32 key presses
took longer than 5 minutes: the net control changed over by its own clock at once and no REKEY went out. It is now
counted from when the key is made. The three members, left on key 79, each said HELLO from keyset 3 after a restart
and took key 80 under the net's keyset number 4 ("keyset 4 OK"). The next rekey, to key 81, reached all three: Net
status "Key 81: 3 of 3 have it, change over at 19:47", the members "Next: key 81 at 19:47". At 19:47 the net control and
the member checked both showed "Keyset 5: key 81", old key 80 heard.

The review's lower findings, then fixed:

| Finding | Fix |
|---|---|
| An ACK counted for the keyset number alone: an old ACK of the same keyset (a run stopped and started again) or another NC's key under that number marked a member done | The NC counts an ACK only with the check value of the key its run sent |
| Message numbers were saved within 2 s but not before use: a power loss with more than 1024 unsaved could repeat a counter block | Reserved 64 at a time, used only once the reservation is in the flash (7.6) |
| A replayed REKEY still got an ACK, a replayed HELLO a catch-up REKEY each time, and any forged source made the NC work out X25519 before the MAC check | A member drops a REKEY with an old message number without ACKing it (since 2026-11-26 it answers "old message number" at most once every 5 minutes, 7.6); the NC sends one member the active key at most every 2 minutes, and works on an ACK only from a member it waits for and on at most one HELLO every 2 s |
| Key fill and OTAR went in the clear by port number alone, so a host could send its own traffic on those ports unencrypted through the gateway; and on an AES channel a clear packet reached every service, so anyone could inject a clear text | Clear only for the two services' own packets (`DMR_IPS_SELF_PROTECTED`); on a channel that encrypts data a clear packet is taken only on those ports ([dmr-data.md](dmr-data.md) 13.5) |

On air the same evening, all four radios on this build: a rekey to key 82 "in 5 min" from NC 1, with the ACK counted
only on the check value of the key sent: Key status "Key 82: 3 of 3 have it, change over at 21:00"; two members checked
on their own screens showed "Next: key 82 at 21:00", then at 21:00 "Keyset 6: key 82", old key 81 heard.

Left as they are, documented: CHANGEOVER has no message number (an old one is for another key and fails its MAC; a
radio holding the next key can only bring the changeover forward, and every member holds that key); K_enc comes from
K_mac as an HKDF PRK (sound, if less tidy than a third label from the pair's PRK); group keys don't name the net (each
comes from that net's own random TEK); X25519 uses a constant-time ladder and a fixed-exponent inversion, read but not
measured. Open: the randomness credit per key press is generous and the pool starts empty at each power-on (the
receiver's noise is the planned source, [key-fill.md](key-fill.md) 6). The engine's rules are host-tested in
`otarEngineTest`: the real engine, roster, messages and crypto, with the radio core, codeplug, settings and transport
faked, the test playing the other radio with real messages. It checks keyset order (an older keyset refused, a resend
HELD only with the same key, a REKEY flagged now changing over at once), a replayed REKEY getting no ACK, TIME taken
under the pair's keys and a forged group TIME ignored (with the counter attack after it), HELLO to the best-ranked net
control, each ROSTER rank rule on its own, counters per sender, the net control's catch-up and its 2-minute limit,
an ACK counted only with the sent key's check value, and nothing sent before a message number reservation is saved.
Each of those rules, disabled in turn, fails the test.

## 24. After the P25 comparison (as built, 2026-11-26)

| Part | What it does |
|---|---|
| ZEROIZE answered | The member's ACK "wiped" (or "refused") under the pair keys, handed to the transport before the wipe starts; NC's 3 tries and the member screen's "Wipe:" line (7.5) |
| HELLO answered and retried | NC answers every HELLO it works on, "up to date" when it has nothing to send; the member asks again after 1, 5, 15 minutes and every 15 minutes until answered; Net > Ask for the key (9) |
| Old message number | A rate-limited, authenticated answer with the last number taken; NC skips past it or shows "Out of sync: rejoin" (7.6) |
| HELLO limit | NC answers at most 8 members per 2 minutes, each at most once (9). The single slot before let two recorded HELLOs played in turn bring a catch-up REKEY every 2 s |
| Allow wiping | On by default in a net, set again at each join or start (7.5) |
| Protocol version | Still 4: the new ACK results are ignored or counted as "not taken" by version 4 radios (7.2) |

Tests: `otarEngineTest` (170 checks) adds the ZEROIZE ACK built and handed over before the wipe and nothing else
answered meanwhile, the wipe after 60 s when the transport never finishes, NC's tries and its stop at the answer;
HELLO answered "up to date", behind answered by the catch-up, a member not answered twice in 2 minutes, two recorded
HELLOs in turn answered once each, ten at once answered 8 and the others later; the member's HELLO schedule, its stop
at the answer, and Ask for the key; an old number answered once with the last number taken, not again within 5 minutes,
a bad MAC never answered; NC skipping its numbers and resending, and "out of sync" beyond the skip; Allow wiping on
after joining. Each fails against the engine from before (the behavior wasn't there); the old-number limit, the
ZEROIZE's order and the 8-member HELLO limit were also taken out one at a time, and the test fails each time. Not
checked on air yet.

## 25. Get location (as built, 2026-11-26)

| Part | What it does |
|---|---|
| LOCATE, POSITION | Types 10 and 11 (7, 7.7): a net control asks one member where it is, and the member answers under their pair keys, its position encrypted and authenticated. Type 9 stays reserved for TAKEOVER (22) |
| Allow locating | Net > Allow locating on every radio in a net, under Allow wiping: On by default and set again at each join or start (`settings_t.otar_loc_off`, [settings-store.md](settings-store.md)); Off answers "refused" |
| Get location | Net > Members > OK on a radio > 5 Get location: a screen with "Location: asking", then the position, the distance and compass point from this radio and the fix's age, or "no fix", "refused", "no answer" (3 tries, 20 s apart). Back returns to the member screen, which shows the same lines under its others |
| Limits | One LOCATE asked at a time; a member answers each net control at most once per 10 s, never a replay, never under radio silence (7.7) |
| During a rekey run | Get location (and Check its key) go at once during a rekey run too. Before 2026-11-27 they waited for the run to end, and a run by the clocks stays open until its changeover (up to a day), so Get location sat on "asking" (found on the bench) |
| How old | "no fix", "refused" and "no answer" show how long ago they came ("no fix - 9h ago"), as a position shows its age: an old answer isn't taken for today's |
| Old radios | Drop type 10 (an unknown type): "no answer". The protocol version stays 4 |

Tests: `otarEngineTest` adds the member's answer (position, south and west, altitude unknown, the fix's age), Share
location off answered "refused", no fix answered "no fix", nothing under radio silence, a LOCATE from a roster member
that isn't a net control, from a radio off the roster or with a bad MAC ignored, a replay never answered with a
position, a fresh one within 10 s not answered; the net control's tries (3, 20 s apart, then "no answer"), a POSITION
echoing another number or from a radio not asked ignored, the answer's age counting on, the distance from this radio's
own position, and Allow locating set again at a join. The authority check, the 10 s limit, radio silence and the
echo check were each taken out in turn, and the test fails each time. `otarCryptoTest` builds and opens both messages:
negative coordinates, altitude unknown, the body not in the clear, a MAC the other way round refused, an unknown result
or a latitude past the pole refused. `uiFlowTest` covers the row, asking, each answer, Back to the member screen, one
at a time, and Allow locating On after joining and Off once chosen; `uiSim --layout` checks the screens at every
display size. Not checked on air yet.

## 26. Moving or cancelling a planned change (as built, 2026-11-27)

| Part | What it does |
|---|---|
| Change switch time | Net control, with a rekey run's key made: the Key change choice becomes the changeover, here and on every member (the REKEY sent again; a member holding it answers HELD and takes the new changeover) (7.9) |
| Cancel new key | Net control: its next keyset dropped and its key erased, then WITHDRAW (type 13) to each member, which drops it and erases its key, answering ACK 11 dropped (7.9) |
| A member that was off | Told at its HELLO: the withdrawn keyset is kept in the net control's settings (`otar_cut`, offsets 467-469) |
| Numbering | The next rekey takes a keyset number above the withdrawn one, so a member that still holds it never sees two keys under one number |
| Protocol version | Still 4: a radio from before drops WITHDRAW (net control: "no answer") |

The P25 comparison's other open items (23), and why they aren't built:

- **The net control checking members' message numbers.** Every message a member sends a net control answers one the
  net control sent (an ACK or POSITION echoes its message number, 7.2, 7.7), and the net control takes only an answer
  to a message it is still waiting for, so a recording of an old answer is never taken. The one exception, HELLO, is
  answered at most once per 2 minutes per member, at once only for a newer HELLO (9), and the answer goes under that
  member's pair keys, so a recording only brings the member a key it may already hold. A counter per member would cost a
  settings slot per member for no attack it stops.
- **A key-pair change after a restore.** The key pair lives in the radio's settings record, which no backup or
  codeplug tool writes back (a codeplug restore leaves it as it was, as on the bench 2026-11-26), and every join or start
  makes a new one (23.1). A radio whose settings went back anyway is caught by the message numbers: its net control's
  messages answer "old message number" and it shows "Out of sync: rejoin" (7.6).
- **An algorithm ID and a 16-bit key ID in the format.** The net carries one algorithm, AES-256, and DMR's privacy
  header names an 8-bit key ID, so the fields would always hold the same values. A second algorithm would be a new
  protocol version: the version byte already makes an older radio drop what it can't read.

Tests: `otarEngineTest` (305 checks) adds the member's side (a moved changeover by the clocks and back to by hand, a
moved changeover with another key refused, WITHDRAW of another key ID refused, the right one dropped with its key
erased, a replay not answered, not held answered "dropped", the active keyset answered "old", a WITHDRAW from a radio
that isn't a net control ignored) and the net control's (nothing to move or cancel without a run, the move here and in
the REKEY sent again, the cancel here with its key erased and the number kept, a late answer to the REKEY not counted,
"dropped" ending the run, a HELLO holding the withdrawn keyset answered by WITHDRAW and one holding another answered
"up to date", the next rekey numbered past it, Send new key replacing a cancel run, and Leave forgetting it).
`settingsTest` pins the new offsets. `uiFlowTest` covers both rows: each asks first, a digit never says yes, Back
keeps the change, a move by the clocks needs one, the cancelled run in Key status and a member's answer counted, and
a cancelled change can't be changed over. Eighteen parts of the change were each taken out in turn, and the test fails
every time.

## 27. Radio silence (as built, 2026-11-27)

Under radio silence ([radio-silence.md](radio-silence.md) 3) OTAR sends only what its user starts. A member sends no
answers at all (its ACKs, POSITION, "old message number"), though it still takes what a message carries (a REKEY's
key is stored, a WITHDRAW drops the keyset, a ZEROIZE wipes); its HELLO at start waits until silence ends, and Net >
Ask for the key goes. A net control answers no HELLO and sends no ACK or POSITION. What its user starts or scheduled goes,
with its retries: Send new key and a scheduled rekey (New key every, the user's own schedule) with the CHANGEOVER at their
changeover by the clocks (members without a clock wait for it), Switch to new key, Send member list, Send the time, a
wipe, Check its key, Check members (30.2), Get location, the net's channel and Move or Cancel new key. A reply is dropped, not held (`silenced`, counted in `eng.silence_dropped`).

Tests: `otarEngineTest` (333 checks) adds a member under silence (no HELLO at start, a REKEY stored without its ACK,
an INVENTORY unanswered, Ask for the key sent, answers again once silence ends, a ZEROIZE wiping with no ACK) and a net
control (no answer to a HELLO behind or up to date, Send new key and its retry sent, a HELLO answered again after), and a
scheduled rekey under silence (its REKEY sent, then its CHANGEOVER to the talkgroup). Each gate was taken out in turn,
and the scheduled rekey and its CHANGEOVER held back in turn, and the test fails each time.

## 28. Third review: moving and cancelling made safe (2026-11-27)

Two independent reviews of 7.9, 26 and 27 (one by another model, given only the code and this spec) found ways a
cancel could leave members on a withdrawn key while the net control stayed on the old one, and smaller holes. Each was
traced in the code before it was fixed; each fix has a test that fails without it.

| Found | Fix |
|---|---|
| A cancel run gave up after 10 minutes. A member on air but out of reach meanwhile kept the withdrawn keyset and changed over to it alone by its clock (only a HELLO, at start, would have told it) | The run stays open until 5 minutes past the withdrawn changeover by the clocks (at least 10 minutes), its tries backing off to 1, 2, 5, then every 15 minutes. After a restart net control 1 takes the run up again while the withdrawn keyset is above the active one (`cut_resume`, open 25 hours: its changeover isn't known any more) |
| Send new key ended a cancel run before its own checks, so a refused rekey (BUSY) left no run; a scheduled rekey fell due over a cancel run | The cancel run ends only once the new run exists. A schedule waits while any run is open |
| The net control's own drop of the keyset was asked once and never checked: lost, or made after its clock changed it over | The cancel run asks it again every 2 s until the view shows the keyset gone. If this radio changed over first, the cancel is too late: no more WITHDRAW, the withdrawn number forgotten, and every member sent the key flagged now instead, so the net stays together. Cancel new key is refused within 2 minutes of a changeover by the clocks ("Too close to the key switch") |
| A member answered DROPPED as soon as it asked its radio task to drop the keyset; its clock could change it over first | DROPPED is answered once the view shows the keyset gone, OLD if it became the active one; asked again twice, then REFUSED (`wd_answer`). The answer is built under the pair keys of the net control that sent the WITHDRAW, worked out again if other traffic came meanwhile |
| Ask for the key under radio silence repeated its HELLO every 15 minutes for as long as silence lasted (no answer comes under it) | At most 3 HELLOs under silence; the HELLO waits for silence to end after that |
| A failed send was blamed on every job waiting for an answer (a LOCATE's failure marked the member in the rekey run as failed) | The transport's failure counts only for the job whose message it was (its type and receiver) |
| A member's INVENTORY answers were built in the REKEY ACK's fields: a REKEY between the two answers took the INVENTORY's echo or keyset | The INVENTORY's answers have their own fields |
| A withdrawn key stayed in the codeplug when the overlap's erase was running, the job couldn't be posted, or the remove failed; a next keyset replaced by another key ID left its old key | Erases are queued and made one job at a time; a key still there after its remove is queued again; a replaced next keyset's key is queued; a key a keyset names again is kept. The withdrawn key is saved as pending (settings `otar_erase`, [settings-store.md](settings-store.md)) and erased again after a restart |
| Any net control could cancel, but only net control 1's withdrawn number is known to members' HELLOs and to the next rekey | Cancel new key is net control 1's (the authority, 10) alone ("Only net control 1 cancels"); members take WITHDRAW from it alone |
| After a move, an ACK of the REKEY sent before it could still count when another request made that member's ACKs wanted | Move clears each member's last message number, so only an answer to the moved REKEY counts |
| A REKEY's changeover past the radio's 24-bit minute count would wrap | Refused |
| A catch-up REKEY, NETCHAN or WITHDRAW queued in answer to a HELLO went out after radio silence began | Dropped when silence begins |

Not changed, and why: the review's request IDs and generations for the radio task's requests (the request queue is in
order and each drop names the key ID it may drop, checked when made); a keyset number pushed past the 8-step window by
many cancels in a row without a changeover (each later rekey numbers above the last cut; past the window the next one
falls back to the active one plus one, which only a member that missed several WITHDRAWs and every later REKEY could
still hold).

Tests: `otarEngineTest` (420 checks) adds the cancel run past 10 minutes and its back-off, a cancel too late refused,
the own drop lost and asked again, a cancel overtaken by the clock turned into the key flagged now, a schedule over a
cancel run, a LOCATE's failure during a rekey's ACK, a stale ACK after a move with Check its key outstanding, a backup
net control refused, the member's DROPPED held until the drop and OLD when the clock came first, a changeover past 24
bits refused, an INVENTORY and a REKEY interleaved, a WITHDRAW from a backup net control ignored, and three HELLOs only
for Ask for the key under silence. `radioCoreTest` adds the withdrawn key erased while the overlap's erase runs, the
pending erase saved and cleared, and a replaced next key erased. Every fix was taken out in turn, and a test fails each
time.

## 29. Every action on one member (as built, 2026-11-27)

The member screen (Net > Members > a member) now holds everything the net does to one radio: Rank, Remove, Wipe its
keys, Check its key, Get location, **Wipe whole radio** (7.10), **Radio silence** (7.11) and **Remove silently** (7.12).
Remove, Remove silently and both wipes wait for OK. The Net screen gains **Allow silencing**, after Allow locating.

New: messages 14 (SILENCE) and 15 (WIPE), ACK results 12 and 13, the REKEY flag drop (bit 2), the radio request
`RADIO_OTAR_DROP_PREV` (`radio_aes.c`: the previous keyset ended at once, its key erased), `ui_svc_wipe_all_start`
(`ui_svc_zeroize.c`: keys and codeplug whatever Wipe what says) and the settings byte `otar_sil`
([settings-store.md](settings-store.md)).

Found on the bench (four handhelds, 2026-11-27): radio silence on and off from net control 1 to a member, and Wipe the
radio (the member came back on the built-in channels, out of the net), then the radio joined again by key fill. Two
fixes came of it: a silent revoke right after a key fill, which had emptied the pool, waited for randomness without
asking for the receiver's noise (`pool_wanted`), so it stayed "sending"; and a radio joined again still showed what it
answered before ("Radio wipe: wiped"): a member added by key fill now clears those lines (`ui_svc_net_member_added`).
Then the silent revoke worked (the radio, not told, still showed "member"; the net no longer read its texts nor it the
net's, while the others went on), but the radio joined again stayed on the throwaway's keyset 17: the reset (7.12).

Tests: `otarEngineTest` (539 checks) adds WIPE refused and taken (the whole radio wiped after its ACK, not Clear all
keys) and sent as WIPE; SILENCE on answered before silence starts, no answer while silent, off ending only the net
control's silence and never the user's own, a silence the user ended becoming theirs, Allow silencing off refused and
set on again at a join, and the net control's tries, answers and "no answer"; a REKEY flagged drop changing over and
erasing the old key at once (and without drop keeping the overlap); a silent revoke's throwaway key (to the member
alone, above the net's number, a key ID the net doesn't use, never stored), the member revoked with no ROSTER to it,
nothing else allowed meanwhile, revoked all the same after three tries with no answer, the noise asked for while the
pool is short, a radio joined again shown without its old answers, and the reset: taken from net control 1 just after
a join (the throwaway erased, normal rekeys after it), refused before a join, past 10 minutes and from another net
control, and sent only for a keyset the net never had (not for one behind, nor the net's next) or to a member just added,
for 10 minutes.

## 30. Asking for keys by itself, and Check all members (as built, 2026-11-27)

### 30.1 Asking for keys on the net's voice

A member that missed a rekey (off, out of range, or on another channel while the rekey went out) heard the net's voice
as silence until the next HELLO retry, up to 15 minutes later, or until the user thought of Net > Ask for the key. A member
that hears the net's voice under a key the radio doesn't hold now asks at once.

| Part | What happens |
|---|---|
| What is counted | The call stack counts a call not played for want of the key the call's PI header names, once per call, with the header's algorithm and key ID (`dmr_call_view_t.key_missed`, `_alg`, `_kid`; `rx_enc_dropped`, [dmr-voice.md](dmr-voice.md), counts the bursts). The radio task copies the three into the radio view (`radio_dmr_view_t`). A late entry heard without a PI header names no key and isn't counted: the radio may well hold the key |
| When the member asks | The count went up, and: the radio is a member (rank 0, not removed) managing keys; the radio is on the channel whose system the radio manages (DMR, an AES channel, the managed system); the call was AES-256 under a key ID that none of the radio's keysets (active, next, previous in the overlap) names; no HELLO is pending; radio silence is off; and the last request of this kind was at least 3 minutes ago (`AUTO_REQ_GAP_MS`) |
| What goes out | The HELLO of 9, as Ask for the key sends one but not marked as the user's: unanswered, the usual retries follow (1, 5, then 15 minutes), and radio silence holds them as the silence holds the HELLO at start. The Net screen shows "Asking for the key", then "Key received" or "Key up to date" |
| What doesn't ask | Traffic on another system or another channel, a call under a key the radio holds (lost for another reason), a call heard under radio silence (no request later either) |

The net's voice under an outsider's key on the same channel makes a member ask at most once every 3 minutes, each
HELLO to the member's own net control under the pair keys: one short message, less than the HELLO retries cost
already. The net control answers one member at most once every 2 minutes (9).

Tests: `otarEngineTest` adds a member hearing the net's voice under a key the radio doesn't hold (one HELLO, shown as
asking, the HELLO's own retries meanwhile, none again within 3 minutes, another after them) and the cases that don't
ask (a key the radio holds, another algorithm, another channel, under radio silence and after, keys not managed, a net
control). `radioCoreTest` adds the count in the radio view: a call played isn't counted, one not played is counted
once, with the call's algorithm and key ID.

### 30.2 Check all members (roll call)

Check its key (9) asks one member at a time, from the member's screen: checking a net before a change over meant
opening each member in turn. Net > **Check members** asks every member.

| Part | What happens |
|---|---|
| Where | A net control's Net screen, after Send member list and, while a rekey run has the key made, after Move and Cancel new key: row 8, or row 10 during such a run. Rows 1-7 (Switch to new key at 6) stay where they were |
| What goes out | INVENTORY (7, type 5) to each member on the roster but this radio and the revoked, one at a time, as Check its key sends one: the answers within 20 s of the send, the active keyset's ACK, then the next keyset's (waited for 8 s more). A member that doesn't answer is asked again after the others, up to 3 times. The member asked least goes first, so every member is asked once before any is asked again |
| What shows | Check members: a row per member, the DMR ID and "OK" (this radio's active keyset, the same key), "OK, next 8" (this radio's next keyset too, the same key), "behind: 6", "other key: 7" (the same number under another key, or ahead); the values are short so the DMR ID is never shortened, "no keys" (the member manages none), "no answer", "asking..." or "waiting"; above, "3 of 4 OK" (", checking" while the check runs) and "This radio: keyset 7" |
| Running | Back leaves the check running in the engine; the row opens the screen again on the progress. Once done, the answers stay until the row is chosen again, which starts a new check, or the net is left |
| Alongside | One INVENTORY at a time: Check its key says "Still asking" while a check runs. INVENTORY goes during a rekey run (f25d4a0da), and the run's REKEYs take the transport between: a check waits for each answer, the run sends meanwhile |
| Radio silence | The user starts the check, so the INVENTORYs go ([radio-silence.md](radio-silence.md) 3), as Check its key does; members under their own silence don't answer (27) and show "no answer" |
| Protocol | Nothing new: INVENTORY and the ACKs as before (7.2), the version still 4 |

The answers live in RAM, on the heap (about 770 octets for a full roster, `rollcall_t`), taken at the first check and
freed when the net is left.

Tests: `otarEngineTest` (489 checks) adds Check members with three members and one revoked: one INVENTORY in
flight, each member asked once before any is asked twice, OK with the next keyset, behind, no answer after 3 tries,
the revoked member never asked, Check its key refused during the check and taken after, a second check refused while
the first runs and started again once done (OK alone, another key, no keys), INVENTORY sent under radio silence, a
rekey run's REKEY sent while the check waits, and Leave forgetting the answers. `uiFlowTest` adds the row (row 8 on a
net control, row 10 during a rekey, none on a member, "No members" without any), the Check members screen asking and each
answer, the count, Back leaving the check running and a finished check started again. `uiSim --layout` checks the
screen at every display size.

## 31. Fourth review: a revoke during a rekey, the roster at a join, a restart during a rekey (as built, 2026-11-28)

Three findings of an independent review of the engine, each confirmed in the code and fixed.

| Found | Fix |
|---|---|
| A revoked radio could still be sent the next key. The run's member list was made once, at Send new key, and a run stays open until its changeover (up to a day). The net control with the run open answered its own Revoke "A new key is going out"; a revoke by another net control was stored, and the run kept sending. The revoked radio's HELLO got the run's REKEY at once, and outside a run was answered "up to date" | The roster is read before every REKEY and WITHDRAW of a run and for every HELLO (`member_ok`): a radio revoked or gone from the roster leaves the run (`rk_drop`) and its HELLO is dropped unanswered. Remove and Remove silently no longer wait for a rekey run: the radio leaves the run in the same call, before the roster write, and a revoke's one entry goes to the net between the run's REKEYs (the run sends nothing between a ROSTER or a throwaway REKEY and its ACK). A ROSTER from another net control that revokes takes the radio out of this radio's run as it is accepted. Rank changes, Take over, Send member list and the net's channel still wait for the run |
| What Key status shows | The revoked radio's row goes and the count is of the others ("Key 38: 1 of 1 have it"); Members shows it "removed". A cancel run ends once the others dropped the key |
| A revoked radio and WITHDRAW | Not sent (7.9): the net tells a revoked radio nothing more, as at its HELLO (`wd_send`), and a cancelled key is never used |
| What a revoke can't do | Take back a key the radio already took from the open run. Key status showed it "OK" before the revoke: Cancel new key, then Send new key, or a rekey after the changeover (7.5). The Revoke prompt doesn't say so yet |
| Joining a net kept the last net's roster: join only added the net control joined at. A radio that had been in net A (then wiped with keys only, or passed on) and joined net B still listed A's net controls, and whoever held one of their keys could wipe, silence, rekey or locate it in B | Join empties the roster, then stores the new net control (`otar_roster_join`, one storage job). The net goes into the settings only after both: a power cut on the way leaves the radio in no new net with an emptied or part-emptied roster, which nobody can use, never the new net with an old net control listed. An entry that can't be removed fails the join ("write failed") and the new net control isn't stored |
| The keys-only wipe, Wipe all keys and a net control's ZEROIZE left the roster and the net's other traces | They remove the roster records (0x7EC0-0x7EFF) with the keys, in the same journaled rewrite, and clear the net's channel, the net controls' IDs and message numbers, a withdrawn keyset and an open run from the settings ([zeroize.md](zeroize.md) 4.1). This radio's own message number is kept: it only goes up |
| A net control restarted during a rekey run (a battery swap) kept the next key and changed over on time, but sent the key to nobody else and no CHANGEOVER: only a cancel run was taken up again. Members not yet reached were left to notice by themselves (30.1) | The run is remembered: `settings_t.otar_run` (two octets that were reserved, [settings-store.md](settings-store.md)) holds a flag and the key ID from the moment the radio holds the key it made as its next keyset, until the run ends (the changeover, Cancel new key, or leaving the net). At the start a net control that finds the mark and still holds that key as its next keyset builds the run again (`rk_resume`): the key from the key store, the number and changeover from its keysets, every member on the roster not revoked. Who had the key isn't known any more, so each is sent the REKEY again, one at a time with the usual wait for its ACK: a member holding it answers "held" (7.2) and counts. When the changeover came while it was off, it sends the CHANGEOVER and has no run. With a changeover by the clock and no clock yet (before a GPS fix), it waits for the clock: it can't tell whether the changeover has passed, and members that changed over would answer every REKEY "old", minute after minute. TIME goes out first when the changeover is by the clocks, as at a rekey (7.4) |
| A run started after 24.8 days without a restart sent nothing: each member's "due" was 0, which the wrapping millisecond clock reads as far ahead | Each member is due from the moment the run is made (`rk_fill`), in a rekey, a cancel run taken up and a rekey taken up |

A resumed run costs one REKEY and one ACK per member, once, paced as any run; a member that doesn't answer is tried
again as in any run: 1, 2, 4, then every 8 minutes.

Tests: `otarEngineTest` (825 checks, with a run and both kinds of run taken up at 28 days of uptime) gains a second member and a restart (the engine's RAM state gone, the settings,
key store and roster kept): Remove taken during a run, the radio out of the run and its entry sent while the run is
open; no retry and no HELLO answer to a radio another net control revoked; no "up to date" to a revoked radio outside
a run; no WITHDRAW to one in a cancel run, which ends on the others; an ACK still counted for the right member after
an earlier one left the run; Remove silently during a run; the roster at a join (the old net's entries gone, a failed
clear storing nothing); a restart during a run (the same key, number and changeover to every member, one at a time,
"held" counted, the CHANGEOVER at the changeover, nothing after the next restart), a restart through the changeover,
a restart without a clock (nothing until it has one), a cancelled change taken up as a cancel run, a member revoked before the restart left out. `zeroizeTest` adds the
roster record and the net's settings to the keys-only wipe. Each new check fails with its fix taken out. The call in
key fill that picks `otar_roster_join` for a join isn't covered by a host test (`keyFillTest` builds without OTAR).

## 32. Fourth review, second part: wipes during a rekey, old keys, Leave, clocks, a missed changeover (as built, 2026-11-28)

The review's items 5 to 9, 11 and 12. Each was checked against the code first; all seven were real.

| Found | Fix |
|---|---|
| A wipe (ZEROIZE, WIPE), a SILENCE and the catch-up key for a member's HELLO waited for an open rekey run to end, and a run by the clocks stays open until its changeover, up to a day (25 hours for a cancel run taken up again). A lost radio was wiped a day late. Remove silently already went during a run (31) | They go during a run, between its REKEYs, one message at a time through the engine's one outgoing message, as LOCATE and INVENTORY do (25). The run doesn't wait for their answers. The time and the net's channel sent after a HELLO go during a run too |
| The catch-up during a run | A member behind the active key that says HELLO during a run is sent the active key flagged now first; its REKEY of the run follows 20 s later (the time an ACK takes), because the run's key taken first would make it refuse the active one as old (7.1). A member that already holds the run's key as its next keyset gets no catch-up for that reason: it changes over with the net, as before |
| Old traffic keys could stay in the codeplug. When the overlap ended while the storage job slot held another write, the erase was given up for good ("the keys stay"). And a changeover while an erase was still waiting, with an older previous keyset in its overlap, overwrote that keyset's key IDs before they were erased | The previous keyset's key IDs go through the same queue as a withdrawn key (`erase_later`, `radio_aes.c`): erased at a later poll, after an erase still running, asked again while the job slot is taken, and never a key a keyset names |
| The job slot itself was tested and then set without a lock, and is posted from the UI task (priority 1) and the radio task (4): the radio task could take the slot between the two, and the UI's set then replaced its job, which never ran while the radio task waited for it (no key erased from then on) | The test and set are one critical section (`storage_job_enter` / `storage_job_exit`, `storage_rtos.c`; empty in the host tests, which post from one thread) |
| Leave zeroed the key pair in the live settings only: the settings ring's older records still held it until they were overwritten | After Leave the ring is scrubbed as the emergency wipe scrubs it (`settings_scrub`, [zeroize.md](zeroize.md) 4.1): a storage job, a second or so, one erase per sector of the ring, once per Leave; tried three times when it fails. A power cut during that second loses the settings (they return to their defaults), as during a wipe: see the open points below |
| A radio told it is revoked kept its key pair until its user chose Leave | The key pair goes when the revoke is stored, after the answer was built under the pair keys, and the ring is scrubbed the same way. The radio still shows "Removed from the net" until it leaves; joining again makes a new key pair, as it always did. A net control's ZEROIZE (keys only) needed nothing: that wipe scrubs the ring already |
| A clock set back froze the schedule. With the clock ahead when the schedule was set (a time set by hand, a wrong board clock) and set right later (GPS), the next rekey stayed that far in the future | The next rekey is never more than one interval away: further than that, it is set to one interval from now (`sched_tick`) |
| A next keyset that never changed over (a rekey by hand nobody changed over, another net control's, one whose changeover is far away) held the schedule back with nothing shown | `ui_net_view_t.sched_held`: the schedule is due and waits for a next keyset or a run. The Net screen says "New key due: switch first" in place of "Next rekey:" and its date |
| A rekey by the clocks made while the clock was ahead kept its changeover that far away after the clock was set right, on every member | The net control that has the run open times the changeover again, the time the run asked for from now, when it finds it more than 10 minutes further away than that (`rk_step`); every member is sent the REKEY again as at Change switch time (7.9), and one holding the key takes the new time with its "held". A run taken up after a restart counts from what was left then. A member that was off keeps the old time until its HELLO, which gets the REKEY (in the run) or the active key (after the changeover) |
| After 49.7 days without a restart a clock set once (by hand, by TIME, by the board's clock at the start) jumped back 49.7 days: the millisecond clock wrapped | The radio task moves the clock's base up to now once it is 24 days old (`utc_clock_keep`) |
| A member without a clock that missed the three CHANGEOVER copies held the next key (so it heard the net) and went on transmitting under the old one, which the others drop after the overlap. It never asked: asking by itself (30.1) is for a key it doesn't hold | The radio task counts the calls heard under the managed system's next keyset's key (`radio_otar_view_t.next_heard`, once per call). Nobody transmits under a key before the net changed over to it, so on such a call from a radio on the roster (not revoked) the member says HELLO, within the 3 minute limit of 30.1; its net control's answer, the active key flagged now, changes it over. Not when its own clock changes it over within 2 minutes (a member whose clock runs a little ahead is heard under the next key by all the others) |
| TIME with the answer | A HELLO says when its sender has no clock (flags bit 1, 7); the net control then sends it TIME after the answer, if it has a clock itself. A radio from before reads only bit 0 and sends bit 1 clear, so nothing changes for it. The protocol version stays 4 |
| Every member asked at the same instant: the HELLO 20 s after a start of the whole net, each retry, and the HELLO on a call nobody could decrypt. A net control works on one HELLO per 2 s and answers 8 per 2 minutes | A HELLO the radio sends by itself waits a slot of 2 s picked by its DMR ID among as many slots as the roster has entries, at most 30 (a minute): the start, every retry, and both kinds of asking by itself. Ask for the key from the menu doesn't wait. A net of 4 spreads over 8 s, one of 30 over a minute |
| A rekey whose key was made while the net control transmitted was given up after 30 s, though the radio task had only held the request back until the over ended. It then made the key its next keyset with no run: the net control changed over alone | The 30 s don't count while the radio transmits or PTT is held. When the run is given up all the same, the engine asks the radio task to drop that key by name (DROP_NEXT), and the radio task makes its requests in the order asked: one that comes after the over, before the held ones are made, goes behind them. So the key can't become the next keyset after the engine gave it up |
| The schedule moved on when a scheduled rekey was asked for, also when that run never started | It moves on when the run has its key as the next keyset. A scheduled rekey that didn't start is tried again 10 minutes later |
| The radio task holds four requests over an over; a fifth was dropped silently, and a net control's DROP_NEXT, asked again every 2 s, filled the four during a long over | A request already held isn't held twice. One that finds no room is counted: `otar.defer_lost` on the debug link |
| A remote wipe could be lost after "wiped" was answered: when the job slot held another write at the moment the wipe started, the wipe waited for a second try that only the wipe's own screen made, a screen a remote wipe never opens | The engine follows a wipe it started until it has run (`zz_follow`), which posts it once the slot is free |
| The answer went out before the wipe and the wipe was owed in RAM only: a power cut in between kept the keys (7.5) | The wipe is marked in the settings (`otar_wipe_pend`: 1 the keys, 2 the whole radio, [settings-store.md](settings-store.md)) before the answer: the answer is held until the mark is saved, at most 3 s (a radio whose settings can't be saved still answers and wipes). A radio that starts with the mark wipes then. The wipe clears it; a keys-only wipe whose key erase failed leaves it, and the next start tries again |

Open points:

- (Done since, 43.5.) The scrub after Leave erased the whole settings ring and then saved the settings again; a power cut in that second left no settings record. The emergency wipe had the same window.
- (Done 2026-11-28, 34.) A member behind the active key that was reached by the run's REKEY before its HELLO held the run's key as its next and got no catch-up: it heard nothing until the changeover. It now takes the authority's active key between its own active and next keysets (7.1).
- (Done 2026-11-28.) A wiped radio stayed in an open run and was tried every minute until the changeover. Its "wiped"
  answer now takes it out of the run (`rk_drop_id`), as a revoke does; it stays on the roster until it joins again.
- The clock that was ahead is seen only by the net control with the run open. A member whose own clock is wrong is covered by the HELLO on the net's voice under its next key.
- The radio task's hook that counts calls under the next key isn't told which radio sent the call: the engine reads the caller from the radio view at its next tick.

Tests: `otarEngineTest` (966 checks) adds a wipe and a silence sent and answered during a run, with the run going on; the catch-up before the run's REKEY and none to a member holding the run's key; the scrub after Leave, three tries when it fails, and after a revoke (the answer still under the pair keys); a wipe started with the job slot taken, the answer held until the mark is saved and for at most 3 s, a restart with the mark (keys, whole radio, any other value nothing); the schedule after a clock set back, the schedule held and shown, a changeover timed again once; a run that waits through a 45 s over, one given up with its key dropped, a scheduled rekey that didn't start; a HELLO on a call under the next key (not from a radio off the roster, not when the clock changes over within 2 minutes), the wait before every HELLO sent by itself, the no clock flag and TIME after the answer. `radioCoreTest` adds the count of calls under the next key, the erase after an overlap that ended with the job slot taken and after a changeover during a waiting erase, requests in the order asked, the count of requests that found no room, and the clock carried over 50 and 90 days. `zeroizeTest` adds the wipe's mark cleared by the keys-only wipe. Each new check fails with its fix taken out (24 fixes taken out in four batches, the tree restored and compared after each). Not covered by a host test: the critical section around the job slot (the host posts from one thread) and the radio task's call of `utc_clock_keep`. Not checked on air.

## 33. Moving the net (as built, 2026-11-28)

Built as 7.13. `otarEngineTest` (`test_move_member`, `test_move_nc`) covers:
- the member: MOVE taken from net control 1, the channel stored, the ACK MOVING and only then the UI told (the AES
  channel on the managed system there, the one on view first);
- NO_CHANNEL for a clear channel there, one under other keys, the AES one on another timeslot or color code, and
  for a radio managing no keys, the net's channel stored all the same;
- a backup net control's MOVE refused, one going nowhere dropped;
- the net control: only an AES channel on its managed system taken (clear, other keys and no channel refused), MOVE
  sent rather than NETCHAN, MOVING and NO_CHANNEL counted apart, no answer after 3 tries, and the net control going
  there only once every member is done, answered or not; Net channel alone still sends NETCHAN and moves nobody;
  not managing keys and a backup net control refused.

Each guard taken out (the system, the AES kind, the timeslot, the net control going last, the AES-only check, MOVE
rather than NETCHAN, NO_CHANNEL counted apart) fails a check. `uiFlowTest` flows `O move the net ...`, `O back keeps
the net where it is`, `O a member can't move the net`, `O a member goes where the net moved` and `O a member with no
channel there stays` cover the picker (only the AES channels on the net's keys), the question, the count on the Net
screen, the banner and the channel change, at every display size. The handheld's every-feature build: +2.5 KB flash, +328 B RAM, every task's
stack fits.

**On air, 2026-11-28 night**, net A9DC on four handhelds: net control 1 4678512 and members 4675810 and 4674131 with a
copy of AES TEST on timeslot 2 (AES TEST 2, channel 85, the same key), member 4674719 without it. Move net to channel to AES
TEST 2: the two members took it and went there within 8 and 16 s, 4674719 answered no channel and stayed, the net
control counted "Move: 2 moved, no channel there 1" and went last. A member's Ask for the key on AES TEST 2 was answered
("Key up to date"). Moved back to AES TEST: every radio there. Three faults found and fixed on the way: the banner
gone after 8 s unseen (now held until Back), the net's own channel offered in the list (now left out), and a HELLO's
answer after a move sent as MOVE (the member moved again, its banner back; now NETCHAN). The hourly rekey (keyset 36)
ran on this build before the second run. Not tried through a repeater (23.5).

## 34. Fourth review, third part: the lower-priority findings (as built, 2026-11-28)

The review's lower-priority list and its reviewers' notes, each checked against the code first. All but the
translations were real.

| Found | Fix |
|---|---|
| Key IDs are one octet and come round after 255 rekeys (10.6 days on the hourly schedule). A member back after that, whose stale active key had the ID the net uses now, refused the catch-up ("a key ID in use"), and its HELLO counted as answered by that REKEY: it stayed off the net until the next rekey | Flagged now, a REKEY's key ID may be the one the member's active or previous keyset names (7.1): the keyset number says the key is new, the record is replaced and the member changes over. Not flagged now it is refused as before (the active key's record would be overwritten before the changeover) |
| A HELLO was marked answered by any REKEY from its net control, a refused one too | It is answered by a key the member holds or has stored (9). One it refuses, or can't store, leaves it asking: after 1, 5, 15 minutes, with "Asking for the key" on the Net screen |
| The new key's ID: "the first free one after the active key's" looked only at the codeplug | Never an ID the active, next or previous keyset names, whether or not the record is there (`ui_svc_net_rekey`) |
| The first 8 octets of the private key stayed in RAM after Leave (the Net screen's fingerprint is kept by them), and a private key that began with the same octets would have shown the old fingerprint. The pair keys with the last radio heard, a TEK waiting to be stored and an open run's key were not in the emergency wipe's RAM step | `eng_scrub`: all of them zeroed on Leave (at once), when the engine finds the net gone (a wipe of the keys), and when the radio is told it is removed, after its ACK, with a backup net control's own run. The emergency wipe calls `zeroize_otar_hook` ([zeroize.md](zeroize.md) 4.2). A message built for a net the radio is no longer in is dropped unsent, and a store job never stores an all-zero key |
| "Remove, then wipe" couldn't be done: a wipe to a removed radio was refused on the net control | Allowed (`ui_svc_net_wipe`), by rank as for any radio. A radio removed silently (7.12), or one that was off when it was removed, still holds its key pair and the roster, and takes the wipe as a member does. One that was told "Removed" erased its key pair then (32): nothing reaches it, and the wipe shows "no answer". So Remove still says "If it's lost, wipe it first", and the prompts are unchanged |
| After a take over nobody could set a rank: the net control's own check wanted rank 1 | The authority sets ranks (10): `ui_svc_net_set_rank`, and the Rank row, which offers member and the ranks below this radio's own. The toast for the others still says "Only net control 1 sets ranks", as the other authority-only rows do |
| Two net controls sending a new key under one keyset number: the spec said a member keeps the first, the code replaced it with a later one under another key ID. Either way the net could split at the changeover | The authority's key is the net's (10): a member replaces the next key it holds only with the authority's, a backup net control's own run gives way to the authority's REKEY, the authority doesn't answer a backup's while its own run is open |
| A HELLO was answered "up to date" by keyset number alone | The answer carries the check value of the net control's active key (7.2; no change of length or version, zeros from an older build). A member whose key differs under that number asks again at once naming no keyset, and takes the authority's active key, flagged now, under its own number (7.1) |
| A member behind the active key that the run's REKEY reached before its HELLO got no catch-up until the changeover (32's open point) | The net control sends it; the member takes the authority's active key between its active and next keysets and keeps the next (7.1). The radio task's reset request has a flag for it (`OTAR_RESET_KEEP_NEXT`, `radio_aes.c`): a next keyset above the new active number stays, and nothing goes back to a lower number |
| A net control could be sent a REKEY flagged now (with drop, a silent removal's) by one ranked below it: net control 4 could cut net control 1 off | A net control takes a REKEY flagged now only from one ranked above it, as a wipe (7.1, 7.5). Reset already needed the authority; a REKEY not flagged is still taken from any net control |
| A forged or recorded HELLO took the net control's 2 s slot before its MAC was checked: one every 2 s kept every genuine HELLO out | The slot is taken by a HELLO whose MAC checked and that may be answered (`hello_answer`). A forged one costs its X25519 and nothing more; a recorded one takes a slot as often as it is answered, 8 times in 2 minutes at most |
| The 10 minutes after a join (the member's reset, the net control's "just added") were kept as times alone, and opened again whenever the millisecond clock came round, every 49.7 days | Each ends once: the engine clears it when the 10 minutes are over |

Open points:

- A catch-up or a silent removal from a build before this one is not affected. A member of an older build answers the
  catch-up between its keysets "old", as before, and "up to date" without a check value is taken as before.
- (Done 2026-11-29, 35.) Two backup net controls sending at once with no key from the authority were settled only by
  the authority's Send new key (10).
- (Done 2026-11-29, 35.) A forged HELLO made the net control work out one X25519 each.
- The Rank row's refusal names "net control 1" after a take over too.
- The flags and the new rules are host-tested only. Not checked on air.

Tests: `otarEngineTest` (1211 checks) adds `test_kid_wrap`, `test_two_runs`, `test_behind_with_next`, `test_now_rank`,
`test_ram_wiped`, `test_wipe_removed_and_ranks` and `test_hello_slot_and_windows`; three older checks changed with
the rule of 10 (the authority's key under a held number is taken, not refused; the catch-up to a member holding the
run's key). `radioCoreTest` adds the reset that keeps the next keyset, `zeroizeTest` the engine's hook, `uiFlowTest`
the Rank row on net control 2 before and after its take over. The debug link's DMR data test links again. Each new
check fails with its fix taken out (33 fixes taken out in four batches, the tree restored and compared after each).

## 35. Off the net channel, two backups, kept MAC keys, and the fifth review (as built, 2026-11-29)

Host-tested only (`otarEngineTest`, 1396 checks; `uiFlowTest`); nothing here was checked on air.

| Found | As built |
|---|---|
| A member off its net's channel fell behind silently (on the bench one click of the channel knob left a member a channel further in its zone; it missed two key changes, nothing on screen) | `away_tick`: off the net's channel (7.8) for 3 s, the member is told once per leaving: the banner "Off the net channel / The net is on NAME" (`UI_EV_NET_AWAY`); the Net screen says where the net is all along. A HELLO it sends by itself (the start, a retry, 30.1) isn't sent from another channel: it waits until the radio is back. Back after 10 s or more away it asks for the key at once, with the wait every HELLO sent by itself has (32). Ask for the key from the menu still goes from where the radio is. A net with no channel set is never "away"; a net control isn't told this way (Move net to channel and Net channel are its own); a MOVE that leaves the radio behind says so itself |
| Two backup net controls sending a new key at once, the authority off the air (34's open point) | The better-ranked net control's key is the net's. A backup with a run open gives way to the REKEY of a net control ranked above it under the same keyset number, as it does to the authority's (its run ends, its key is replaced), and doesn't answer one ranked below it. A member replaces the next key it holds when the new one comes from a net control ranked above the one that sent the key held (`eng.next_by`, RAM), else refuses. After a member's restart who sent its key isn't known: only the authority's replaces it then (open point) |
| A forged or unknown-sender HELLO cost one X25519 each | A net control keeps the MAC keys with the last four members it worked them out for (`eng.kc`, 168 octets of RAM; found by DMR ID and the first octets of the public key on the roster, so a member that joined again never meets its old key; wiped by `eng_scrub` and the emergency wipe's hook). A HELLO or an ACK from a member kept costs no X25519; a HELLO from any other costs one, at most one per 2 s whatever the IDs. An entry no message ever checked under goes first, so forged HELLOs under one ID after another don't push out the members really heard. The time and the net's channel sent after a HELLO use the kept key too |
| A net control's run taken up after a restart was given up when it couldn't be done at that moment (no memory; the CHANGEOVER can't go from a channel with no talkgroup; the key gone) | `rk_resume` says whether it is done; the mark stays and it is tried every 2 s; the Net screen says "New key waits: go to the net channel", or "New key lost: send a new key" when the key is gone |
| The cancel run after a restart waited for a clock (a regression of 31) | Only the rekey run waits for one |
| No net control ever said HELLO, so none of the recoveries of 32 and 34 reached a backup net control | A backup net control asks the authority as a member does (the start, a call under a key it doesn't hold or under its next key), and takes its answer; the authority has nobody to ask. The net control that made a key and restarted without a clock changes over when it hears a member on the roster under that key, then sends the CHANGEOVER |
| Wipe, SILENCE, the catch-up, TIME, NETCHAN, INVENTORY and LOCATE went while the run waited for a member's ACK, and the run sent while a wipe's or a silence's answer was awaited | One transmission and one awaited answer at a time: none goes while the run waits for an ACK, and the run's next REKEY waits for a wipe's or a silence's answer (20 s at most, three times) |
| TIME for a member without a clock followed the catch-up REKEY at once, into the member's ACK | The time and the net's channel wait 20 s after a catch-up; TIME is sent a second time 20 s after the first |
| The scrub after Leave or a removal was the emergency wipe's (journal and staging area too, also under a hold), its three tries on three ticks | `settings_scrub_ring`: the ring alone; "busy" (a hold, a codeplug write pending) is asked again every 2 s and spends no try; a failure is tried again after 2 s, 10 s and 60 s |
| A WITHDRAW waiting for a member when a new run started held every later catch-up back | Dropped when a rekey run is open: the run's key replaces the withdrawn one at that member |
| The engine test's restart only left the net for 200 ms | `ui_svc_net_test_reset` zeroes the engine's RAM (the settings, the key store and the roster kept); every restart check passes against it |

Open points:

- "The authority" is judged by each radio's own roster (34). After a take over, a member that hasn't stored the
  removal of the old authority (it was off, or answered "asked") refuses the new authority's key under a number it
  holds, while the others take it. Closed in 43.1 without a change of the REKEY.
- A backup's next key that can't change over (that radio lost) is replaced by a better-ranked backup's Send new key
  now, not only by the authority's; a worse-ranked one still can't, and its schedule waits ("New key due: switch first").
- Who sent the next key is kept in RAM: after a member's restart only the authority's key replaces it.
- A flood of forged HELLOs under more than four members' IDs, one every 2 s, keeps a member not among the kept four
  from being worked on while it lasts; the members heard lately are still answered.
- The run's owner without a clock takes no time from the net (a TIME request would be a new message): it changes over
  on hearing its key in use.
- Not done from this review: the old-key erase queue kept across a power cut and its overflow (`radio_aes.c`), an
  orphan key record when arming is given up after a lost request, the store-failure retry every 10 s without end, a
  re-timed key switch checked against the radio task's view, one member with a fast clock making others ask for
  keys, `storage_job_post` refusing on demand in the engine test.

### 35.1 Mixed builds

The wire format is unchanged (version 4). Between a radio of the build of 2026-11-27 ("old") and this one ("new"):

| Change | New sender, old receiver | Old sender, new receiver |
|---|---|---|
| HELLO "no clock" flag | ignored: no TIME | not set: no TIME |
| "Up to date" carries the active key's check value | ignored: another key under the same number isn't noticed | zeros: taken as before |
| MOVE, and its answers | dropped unanswered ("no answer"): the net control moves and leaves it behind | never sent |
| A REKEY flagged now refused by a net control from an equal or lower rank | still taken | refused: an old lower-ranked net control's silent removal of it shows "refused" |
| Another key under the next number held: the authority's, or a better-ranked backup's | the old member takes whichever came last: with two net controls sending at once the two builds end on different keys | a new member refuses an old backup's replacement |
| The catch-up during a run | answered "old" (one wasted REKEY and ACK per HELLO) | no catch-up during a run: a new member behind waits for the changeover, asking at 1, 5, 15 minutes |
| A HELLO is answered only by a key held or stored | n/a | a new member keeps asking where an old one stopped |
| A backup net control says HELLO | an old authority answers it as a member | never sent |
| A removed radio's HELLO dropped; "wiped" takes a radio out of the run | the new net control's own | an old net control still answers a removed radio: update net controls first |

Update order: the authority first, then the backup net controls, then the members. No Send new key from a backup net
control while builds are mixed.

## 36. A key every hour for years: the top of the keyset numbers, key ID 0, the scrub owed (as built, 2026-11-29)

Host-tested only (`otarEngineTest`, 1572 checks; `radioCoreTest`, 8357); nothing here was checked on air.

A net may send a new key every hour for good: 8,760 rekeys a year on every radio. Three things were looked at for
that: the keyset number, the key ID, and what a power cut leaves behind after Leave.

| Found | As built |
|---|---|
| The keyset number is 16 bits and ended at 65,535. From there Send new key was refused ("busy"), a scheduled rekey never started and Remove silently was refused: 7.5 years into a key an hour, the net could not change its key any more | The numbers go round: after 65,535 comes 2 (`otar_ks_after`, `otar_keys.h`). 0 stays "none" and 1 stays the number a radio starts on (below). "Newer" is by the way round (`otar_ks_newer`): from 2 to 65,535 a number is newer than another when it is 1 to 32,766 steps further on (the ring has 65,534 numbers; at exactly half way, 32,767 steps, neither is newer: 38). Every place that compared two numbers uses it: a REKEY taken or answered "old" (7.1), the active key taken between the active and the next keyset, the step of at most 8, the answer to a HELLO (behind, ahead, up to date), the withdrawn keyset's mark (7.9), the number of the silent removal's throwaway key (7.12), Check all members (30), and the radio task's requests (the next keyset's number, the reset that keeps the next keyset; `radio_aes.c`) |
| A radio that starts managing keys, or joins, counts from keyset 1 whatever the net's number is. By the way round alone, such a radio would look ahead of a net past 32,768, not behind it | Keyset 1 is older than every other number and is never a net's number again after its first rekey (the numbers come round to 2). So a radio on keyset 1 is behind, and takes the authority's active key however far on, as it always did |
| A member that was off across the top | Its HELLO names the number it holds; the net control sees it behind (65,533 against 3) and sends the active key flagged now; the member sees 3 as newer than 65,533, stores it and changes over. This holds as long as it missed fewer than 32,767 rekeys (3.7 years at a key an hour). Past that it can't tell newer from older and answers "old": it has to leave and join again, and then takes the authority's reset in the 10 minutes after the join (7.12) |
| The withdrawn keyset's mark (`otar_cut`) was never cleared: it only stopped counting because the active number had passed it. With numbers that come round, an old mark would count again 32,768 rekeys later | The mark is cleared once the active keyset has reached or passed its number (`cut_live`), whenever it is looked at: a HELLO, Send new key, Remove silently, the start. At the top: keyset 65,535 withdrawn, the next key is numbered 2 |
| A message carries the keyset number in 32 bits; a REKEY with a number past 65,535 was refused late in the checks | Refused at once: no keyset has such a number. In a HELLO it is neither behind nor ahead |
| Key IDs are one octet; the net control took "the next free one", and after 255 that is 0 | Key ID 0 is never picked for a new key (`ui_svc_net_rekey`): the IDs go 1 to 255 and round again. What was checked: nothing reads key ID 0 as "none". The codeplug stores a key under ID 0 like any other, a channel names it as reference 1, a call's PI header carries it, and each mark that holds a key ID has a flag or a number of its own beside it (`otar_run[0]`, `otar_erase[0]`, the withdrawn keyset's number). But those marks do hold 0 when there is none, the key screens offer 0 last, and the silent removal's key never takes it. A member still takes a key under ID 0 (from a net control of an older build, or a net whose first key has ID 0) |
| The scrub of the settings ring after Leave or after "Removed from the net" (32, 35) was owed in RAM only. A power cut before it ran left the old key pair in the ring's older records, and nothing ran the scrub again | Owed in the settings: bit 2 of the net's flags (`OTAR_NET_SCRUB`, `otar_net.flags`), set in the same save that zeroes the key pair, cleared when the scrub says it is done. A radio that starts with the bit runs the scrub then, in a net or not. Every reader of the flags tests single bits, so the bit changes nothing else; a join or a new net started before the scrub ran writes the flags anew, and the bit is put back while a try is still wanted |
| After the four tries (at once, 2 s, 10 s, 60 s) a scrub that kept failing was given up | It stays owed: one more try every 10 minutes, and four again at the next start |

### 36.1 Why the numbers go round

Two ways were weighed. A renumbering announced by the authority needs a new message or a new flag, which a radio of an
older build drops or ignores, and a member that is off when it is sent comes back with numbers of before and nothing
to tell it which side of the renumbering it is on. Numbers that go round need no message: the format, the version (4)
and every length stay as they are, and a member that was off works it out from the two numbers alone.

The price is the window: "newer" can only be told for half the way round. A member 32,767 rekeys or more behind, or
a backup net control that stale that sends a key of its own, is not seen as behind (at exactly 32,767 neither number
is newer; past that it is judged the wrong way). For a net
control the step of at most 8 (7.1) still refuses its key; for a member the way out is to join again.

The messages already carry 32 bits. Keeping 32 bits in the radio would put the top out of reach, but it changes the
keysets in the settings record, the radio task's view and its requests (the reset carries the number in 16 bits
beside a flag), and a radio of an older build refuses a number past 65,535 all the same. Not done.

### 36.2 Mixed builds at the top

Nothing changes below 65,535: a radio of an older build ("old") and this one ("new") compare the same way, except
that a new radio judges a number more than 32,767 away the other way round. At the top:

| Who is old | What happens |
|---|---|
| The net control that sends the keys | It stops at 65,535: Send new key is refused, the schedule doesn't start a rekey, Remove silently is refused. The net stays on keyset 65,535 until that radio is updated |
| A member, or a backup net control | It answers the REKEY numbered 2 "old" (Key status: "refused", tried again every minute) and stays on keyset 65,535. After the changeover it hears the net for the 30 minutes of the overlap and then no more. Its HELLO gets the active key flagged now, which it answers "old" again. It comes back by an update, or by leaving and joining again: a radio that just joined takes the authority's reset whatever the number (7.12) |
| A net control of an older build picks key ID 0 | A new member takes it, as before |
| The scrub's bit | An old build tests the bits it knows and ignores this one; its own Leave writes the flags as 0. A new build finds no bit and runs no scrub |

So: every radio of a net is updated before the net reaches keyset 65,535.

Open points:

- A member that missed 32,767 rekeys or more has to join again; nothing on its screen said so (done in 43.2).
- The Net keys screen shows the keyset number ("no. 2"): after the top it starts again from 2.
- Who is "behind" in Check all members is by the way round too: a member 32,767 or more behind was shown as
  holding another key (done in 43.2).
- The fallbacks "the number after the active one" for a next keyset with no number (`rk_resume`,
  `ui_svc_net_change_over`) can't be reached with a keyset from this build and have no test.
- Key fill's join (`ui_svc_keyfill.c`) has no host test with OTAR built in; that a join keeps the scrub owed is tested
  by writing the flags as the join does.
- The scrub's bit is saved with the settings' usual delay after Leave: a power cut before that save leaves the radio
  in the net with its key pair, as before Leave.
- The engine test's radio double erases a previous key the moment its overlap ends, as `radio_aes.c` does today. The
  check of the key store allows such a key to stay for up to 30 minutes after the overlap (`PREV_LINGER_MS`). Since
  2026-11-29 `radioCoreTest` has a soak of its own through `radio_aes.c` (38).

Tests: `otarEngineTest` adds `test_keyset_top` (the net control from 65,533 to 3 with one member off, who then
catches up by HELLO; a member taking 65,535 and 2, refusing 65,534, 1 and a number past 16 bits; a member off across
the top catching up; 32,534 on taken and 32,834 on "old"; a radio on keyset 1 taking keyset 40,000; the withdrawn
mark at 65,535 and at 2, cleared once passed, its cancel run after a restart; the silent removal's number; Check all
members across the top), `test_scrub_owed` (Leave and a power cut before the scrub; "Removed" and a power cut; a join
and a new net before the scrub ran; every try failed, the try 10 minutes on and at the next start) and
`test_rekey_soak`: 620 rekeys through the engine as net control and 620 as a member, a key every 40 minutes and
every seventh 10 minutes into the overlap before, the key ID round more than twice and the keyset number over the
top, changeovers by the clock and by CHANGEOVER, overlaps ended by time, by the next changeover and by a restart. At
each step the key store holds the active key, a next key and the previous key in its overlap and no other, and key
ID 0 is never used. `radioCoreTest` adds the next keyset's number and the reset that keeps it across the top. Each
new check fails with its fix taken out (30 fixes taken out in nine batches, the tree restored and compared after
each).

### 36.3 The sixth review: H1, M2, M4, M5, M6 (as built, 2026-11-29)

Host-tested only (`otarEngineTest`, 1671 checks; `radioCoreTest`, 8361).

| Found | As built |
|---|---|
| H1. A net control that made the next key changed over when it "heard a member under that key": by hand runs always, by the clock runs after a restart without a clock, and then it sent the CHANGEOVER too. What it heard was a key ID in a voice header and a DMR ID as the source. Neither needs a key: one forged voice header switched the net control early | DMR AES voice carries nothing a radio could check: the call hook takes a call as "under a key" when the header's key ID is one it holds, and deciphering is a keystream that fits any data (`dmrAesCallHook`). So voice proves nothing. The owner changes over on a member's HELLO, its MAC checked, that names the run's keyset as its active one (`run_proof`), and only when the switch is by the clock and the owner has no clock. Never for a switch by hand: the owner presses the row. A backup net control still asks the authority by HELLO on such a call and takes its answer |
| H1, the member side. A call under its next key, or under a key ID it doesn't hold, makes a member say HELLO (30.1, 32). Forged headers could make every member ask every 3 minutes for as long as they were sent | A forged header can do no more than that one HELLO: the answer is checked, and nothing changes over on voice. The HELLOs are bounded: the gap between two HELLOs a radio sends by itself doubles with each one no key came of (3, 6, 12, 24, 48 minutes, then an hour) and goes back to 3 minutes when a key does come. Headers forged without end draw 6 HELLOs from a member in the first 3 hours, then one an hour: on a net of 30, one HELLO every 2 minutes at worst, each spread by the wait of 32 |
| M2. The kept MAC keys (35) took the 2 s between two X25519 before the MAC was checked. A forged HELLO every 2 s, under the ID of any member not among the four kept, kept every such member's genuine HELLO out | Two X25519 per 2 s for HELLOs from members not kept (`KC_HELLO_N`). One forged HELLO no longer takes the window: a forger has to send two in every 2 s, each a transmission of its own. The cost stays bounded: two per 2 s at most |
| M4. Which backup net control sent the next key was kept in RAM. A member that restarted between two backups' runs refused the better-ranked backup's key and was alone on the other at the switch | Kept with the next keyset in the settings: bits 5 to 7 of the keysets' flags (`OTAR_F_BY_MASK`, `otar_keys.h`; the rank 1 to 4, 0 the authority's or not known, as a record from before reads). The engine gives it to the radio task with the next keyset's number (bits 16 to 18 of that request); it goes when the next keyset is dropped or changes over |
| M5. A member with a wrong stored net channel (filled at the desk, the NETCHAN missed) held its own HELLO for ever: the answer that carries the right channel never came | The HELLO waits for the net's channel 5 minutes at most (`AWAY_HOLD_MS`), then goes from where the radio is, with its usual retries |
| M5. Every return to the net's channel after 10 s away sent a HELLO, and drew an answer, the time twice and the net's channel | The HELLO at a return is one of the HELLOs a radio sends by itself: at most one in 3 minutes |
| M5. Scan, dual watch and roaming were not looked at | While a scan or dual watch runs (`radio_view_t.scan`), or the zone is a roaming zone, the radio is not "away": the channel on view moves by itself there. Nothing is said, no HELLO is held, and none is sent at a "return" |
| M6. "One transmission, one awaited answer" held for the run and the roster only. A catch-up, the time, the net's channel, LOCATE and INVENTORY went while a wipe's or a silence's answer was awaited; the run sent into a LOCATE's or an INVENTORY's; wipe, silence and LOCATE did not wait for each other | One question for every sender (`quiet`): nothing goes while an answer is awaited from the run's member, a roster entry, a wipe, a silence, a silent removal, a LOCATE or an INVENTORY. Each wait ends by its own time-out, so nothing waits for ever. A wipe and a silence asked together now go one after the other |
| M6. What followed a HELLO's answer had one place for all members and one 20 s hold: a second member's HELLO within 20 s took the first one's time and net channel away | Each answered member has its own (`eng.hans[].todo`, `ans_step`): the WITHDRAW or the catch-up, then the time (twice) and the net's channel, with its own wait after the catch-up. Up to 8 members at once, as many as are answered in 2 minutes |

Open points:

- The net control that made a key by the clock and restarted with no clock waits for a clock, or for a member's HELLO
  that names the new keyset and its key (38). Members that changed over don't say HELLO for that reason alone, so it
  waited until one restarted or asked. Done in 43.3: it asks them (SAYHELLO).
- A member's HELLO isn't checked for a newer message number (19): a recorded one works as proof. Since 38 it names
  the key: it can only have been recorded after that member changed over to that very key, which is what it proves.
- (Changed 2026-11-29, 38.) A forger that sent two forged HELLOs in every 2 s kept members not among the four kept
  from being worked on while it lasted.
- A net that really is on a channel other than the stored one is found by the HELLO after 5 minutes; nothing learns
  the channel from the traffic heard there.
- Roaming is not built into the host test: that a roaming zone is not "away" is compiled for the radios that build roaming and not run.
- The reset that keeps the next keyset (7.1) loses the sender's rank: only the authority's key replaces that next
  key afterwards.
- A wipe asked while a silence, a LOCATE or an INVENTORY waits for its answer goes up to 20 s later than before.

Tests: `otarEngineTest` changes `test_nc_asks` (a call under the run's key and a HELLO under a wrong MAC key do
nothing, the member's checked HELLO changes the net control over, never a run by hand or an owner with a clock),
`test_backup_runs` (the
better-ranked backup's key taken after a restart, a worse-ranked one's refused), `test_hello_keys_kept` (a genuine
HELLO within 2 s of a forged one is answered; two forged ones in 2 s make a member not kept wait), `test_away` (the
HELLO held 5 minutes, then sent), `test_auto_request` (the doubled gap) and the roll call beside a run; it adds
`test_forged_header` (headers forged for 3 hours draw 6 HELLOs and change no keyset; a key received sets the gap
back), `test_away_bounds` (the wrong stored channel, one HELLO for four returns, a scan) and `test_one_at_a_time` (a
catch-up waits for a wipe's answer, a wipe for a silence's, the run for a LOCATE's, two members' HELLOs 3 s apart
each get the key, the time
twice and the channel). `radioCoreTest` adds the rank saved with the next keyset. Each check fails with its fix
taken out (the fixes taken out with the editor, the tree restored and compared after each batch).

## 37. A key every hour: one write of the key area per rekey (as built, 2026-11-29)

Host-tested only (`radioCoreTest`, `zeroizeTest`, `codeplugKvTest`); nothing here was checked on air.

A net that sends a new key every hour makes 8,760 rekeys a year on every radio. Each rekey rewrote the sector of the
codeplug settings area twice (the new key stored; 75 minutes later the old key removed), and with it the two journal
sectors: 5.7 years to the 100,000 erases a serial NOR flash is rated for ([settings-store.md](settings-store.md) 4).

| Found | As built |
|---|---|
| Two rewrites of the key area per rekey | One. When the previous keyset's overlap ends (30 minutes after the key switch) the radio stops hearing calls under that key, as before, but in a net its erase waits for the next key: the store of that key removes the old one in the same rewrite of the sector (`codeplug_traffic_key_set` asks `radio_aes.c` `owed_ids` what is owed). On the hourly schedule the next key is stored 45 minutes after the key switch, 15 minutes after the overlap's end |
| How long an old key can stay | At most 30 minutes after its overlap (`OTAR_OWED_MS`; 20 until 38): with no store by then it is erased alone, as before. So an old key is gone at most 60 minutes after the key switch. A schedule of 2 hours or more, a rekey by hand, or a member the run reaches only after its key switch pays the second rewrite |
| A power cut between the overlap's end and the erase | The erase is owed in the settings: `OTAR_F_OWED` in the keyset flags, saved in the same record that ends the overlap, with the old key IDs still named. A radio that starts with it erases those keys at once. The mark goes only when the keys are gone (the store's rewrite done, or the erase job finished with no failure). Where the keysets have to forget the key before its erase ran (a key switch, key updates turned off, started again or reset), the saved erase mark names it instead (38). Until 2026-11-29 the record said "no previous keyset" before the erase had run, and a cut in between left the key with nothing naming it (the fifth review's L2) |
| Not in a net, leaving, wipes | A radio in no net (key updates by hand) erases at the overlap's end, as before: no key is coming. A radio that leaves its net with an erase owed erases at the next poll. The keys-only wipe, Wipe all keys and ZEROIZE remove every traffic key at once, the owed one with them. Turn off key updates, a reset of the keysets and a silent removal's "drop the old key" erase what is owed at once |
| A key stored under the owed key's ID | Written over by that store, not removed. A key loaded by key fill or the cable under an ID that is owed is erased with it, as one loaded during the overlap always was |
| The radio task held one "change over now" when two were asked with a new next key between them (the second was taken for a repeat) | Only a request equal to the last one held is a repeat |
| The erase queue took four keys for a job and dropped the rest | The rest stay queued for the next job. Keys queued when key updates are turned off are still erased |
| An all-zero key stored by a build from before 2026-11-28 is seen by no reader, so an OTAR erase finds no record and reports it gone; its octets stayed | The next rewrite of the area, for any key, takes it out ([codeplug-settings.md](codeplug-settings.md) 4) |

A build from before ignores `OTAR_F_OWED` and keeps the bit as it is: a radio taken back to it with an erase owed
keeps that old key until a later build starts.

A radio flashed back to a firmware without the owner tag and forward again returns to its settings from before,
but not to its net ([settings-store.md](settings-store.md), `settings.stale`): the key pair, the keysets and the net
controls' counters are dropped and it must join again. Its own message number is kept from the old set, so leave the
net before going back, or wipe after.

Wear at one rekey an hour, counted over 600 rekeys by `zeroizeTest` `test_rekey_wear` in both orders:

| Sector | Erases per rekey, before | Years to 100,000 | Now | Years | With the key log (proposal) | Years |
|---|---|---|---|---|---|---|
| the key area (EEPROM image 0xE000) | 2 | 5.7 | 1 | 11.4 | 0 | - |
| journal J0, J1 | 2 | 5.7 | 1 | 11.4 | 1/89, 2/89 | about 1,000 and 500 |
| the key log (0xF000) | - | - | - | - | 1/89 | about 1,000 |
| a settings ring sector | 0.12 | 96 | 0.12 | 96 | 0.12 | 96 |

The key log ([codeplug-settings.md](codeplug-settings.md) 2.5) is a proposal, not built: keys OTAR delivers in a
sector of their own, added into erased bytes and destroyed by programming them to 0, the sector erased once in about
89 rekeys. It also ends the 30 minutes above: the old key would go at the overlap's end.

Open points:

- The engine's own tests run against a copy of the radio task's keyset logic (`otarEngineTest`), which erases at the
  overlap's end; the wait is tested in `radioCoreTest` against the real one, since 38 with a soak of 620 rekeys.
- An orphan key record when arming is given up after a lost request, and the store-failure retry every 10 s without
  end (35), are as they were.

Tests: `radioCoreTest` (in a net: the old key no longer heard and still stored after the overlap, the mark saved;
gone with the next key's store in one write, the mark cleared; erased alone after `OTAR_OWED_MS` and not before; a
store for another system leaves it; leaving the net erases it; a restart with the mark erases it; change over now
twice with a new key between; six keys queued behind a held job slot all erased). `zeroizeTest` `test_rekey_wear`
counts the erases per sector with the old key removed by its own write (2 per rekey) and by the next key's store
(1), and finds no old key's octets in any sector either way. `codeplugKvTest` `test_zero_secret_dropped`. Each new
check fails with its fix taken out (eight fixes in four batches, the tree restored and compared after each).

## 38. The seventh review: proof by the key, who pays for a forged HELLO, the erase mark, a soak of the real erase (as built, 2026-11-29)

Host-tested only (`otarEngineTest`, 1756 checks; `radioCoreTest`, 15573; `otarCryptoTest`); nothing here was checked
on air.

| Found | As built |
|---|---|
| M2. The net control that made a key by the clock and restarted with no clock changed over on a member's HELLO naming the new keyset's number (36.3). A number is not a key: a radio joined again that still held a silent removal's throwaway under that number counted, and so did a key of another net control under it | The HELLO names the key. Where the sender holds no next keyset, the next keyset's field carries the check value of its active key in its three low octets (flag bit 2, `OTAR_HELLO_KCV`). The owner changes over only when that check value is the one of the key it made (`run_proof`). No length or version changes: every build reads that field only with bit 0 set, and reads only the flag bits it knows |
| M2. One member whose clock was set an hour fast by hand changed over early, and its HELLO moved the owner and, by the owner's CHANGEOVER, every member without a clock | The HELLO says where the sender's clock is from (flag bit 3, `OTAR_HELLO_CLOCK`: GPS or a net control's time; not a clock set by hand, not a backed clock whose setting nobody knows). Only such a member's HELLO is proof |
| M5. Two X25519 per 2 s for HELLOs from members not among the four kept (36.3) were anybody's: two forged HELLOs in every 2 s kept every such member out | Still two per 2 s, but it counts who they are for. An ID under which a HELLO failed its MAC after an X25519 was spent on it is charged: all charged IDs have one of the two between them, so the other stays for a member nobody forged. A member whose last message checked (every member that ACKed a run) has one more when both are gone; a forged HELLO under its ID spends that once and makes the ID charged until a message of its own checks again. A failed MAC under a kept key costs nothing and marks nothing. RAM: 16 octets (`eng.kc_ok`, `eng.kc_bad`: a bit per member, by DMR ID modulo 64) |
| L1. `otar_ks_newer` was true both ways at exactly 32,767 steps (half of the 65,534 numbers): the net control saw such a member both behind and ahead | Newer is 1 to 32,766 steps further on. At exactly half way neither is newer; such a member answers "old" and has to join again, as one further behind does |
| L2. The keysets forgot a key still to erase before the erase ran, in four places: a key switch inside the previous keyset's overlap or before its owed erase (`change_over`), and key updates started again, turned off or reset with an erase owed. Only the queue in RAM named the key: a power cut in the second before the erase job left it in the codeplug with nothing naming it | The saved erase mark (`settings_t.otar_erase`, the withdrawn key's of 7.9) names it, written in the settings record that forgets it (`forget_keys`, `radio_aes.c`), and goes when the erase job ran. A start that finds the mark erases the key. The mark holds the key's system too (`otar_erase[0]`: the system + 2), so a start with key updates off, or on for another system, erases it where it is. Not done the way 37 does it (the keysets naming the key until it is gone): at a key switch the record needs that place for the new previous keyset, and key updates turned off must stay off over a power cut |
| L3. `otar_owed` writes up to `OTAR_CKRS` key IDs into the store's list of `CODEPLUG_TRAFFIC_OWED` | A `_Static_assert` beside `owed_ids` |
| L4. The engine's 620-rekey soak ran a copy of the keyset logic, not `radio_aes.c` | `radioCoreTest` `otar_soak`: 620 rekeys through the radio task's own keysets, erase queue, marks and the store's coalesced erase, on the hourly schedule |
| L5. "One write per rekey" held only for members the run reached in its first 5 minutes: the old key waited 20 minutes after its overlap, the next key is made 15 minutes after the overlap's end | The old key waits 30 minutes (`OTAR_OWED_MS`), as long as the overlap. On a key an hour the key switch is 30 minutes after the overlap's end, so every member the run reaches before its key switch pays one write. An old key is gone at most 60 minutes after the key switch (50 before) |

The hourly schedule, in minutes after a key switch: the overlap ends at 30; the next key is made at 45 (15 minutes
before its switch, a quarter of the interval); the old key is erased alone at 60 if no key was stored; the next switch
is at 60. Before, the old key was erased alone at 50.

### 38.1 Mixed builds

| Who is of a build before this | What happens |
|---|---|
| A member | Its HELLO carries no check value and no clock flag. It is answered as ever, and is no proof: the owner without a clock waits for a clock, as it does when no member asks |
| The net control that made the key | It reads the flag bits it knows and the next keyset's field only with bit 0: a member's HELLO naming the number is proof to it, as before |
| A radio taken back to it with an erase mark saved | It reads any mark as "pending" and erases that key ID in the managed system, as before; a mark it writes itself is 1, which this build reads as "the managed system's" |

Open points:

- A net whose clocks are all set by hand gives the owner without a clock no proof: its user sets its clock.
- One member with a wrong time from GPS or from a net control still decides alone: two members were not required.
- A forger that sends one forged HELLO under every member's ID makes them all charged; they then have one X25519 per
  2 s between them and the forger, as all members not kept had before. The member whose own ID is forged waits for
  the first 2 s the forger leaves it. The marks are in RAM: a restart of the net control clears them.
- Two members whose DMR IDs are the same modulo 64 share a mark.
- The erase mark names one key. With more than one CKR in use, with a withdrawn key's mark still pending at that
  moment, and for the other keys a reset erases (the active, next and previous ones), the queue in RAM alone names
  the rest, as before.
- Not changed (the sixth review's L3 b, c): the erase queue has one system for all its keys, and drops a key past
  eight queued.
- On a schedule of 2 hours or more the old key is still erased by a write of its own.
- The flags and the rules are host-tested only.

Tests: `otarEngineTest` `test_nc_asks` (a HELLO naming the number alone, with another key's check value, from a
member whose clock was set by hand, or with a next keyset named changes nothing; the right key and a clock from GPS
changes the owner over), `test_member` (the HELLO's check value and flags), `test_hello_forger` (two forged HELLOs
that both cost an X25519 in every 2 s: a member never heard is answered by the fourth 2 s, one whose last message
checked in the same 2 s; a forged HELLO under such a member's ID has the one more once; the member forged under
waits, and is answered in the first 2 s left to it), `test_keyset_top` (32,766 steps taken, 32,767 "old", the
helper both ways). `otarCryptoTest`: the HELLO with a check value, the same length. `radioCoreTest`: a key switch
inside the overlap, key updates turned off, started again and reset with an erase owed, each with the job slot
taken and a power cut before the erase (the start erases the key, in its system, and clears the mark); and
`otar_soak`: 621 rekeys, the next key stored 45 minutes after a switch and the switch on the hour, of which 368
with exactly one write of the key area (74 of them reached a minute before the switch), 78 with the key stored early
and two switches 10 minutes apart while the first old key's erase is owed, 42 with the next key stored under the
owed key's own ID, 33 with a power cut between the store and the mark's clearing, 22 with a power cut in the
overlap. After every step each traffic key of the system is named by the saved keysets or the saved erase mark, the
active key is there and holds its octets, and there are at most three. The key IDs go round twice and the keyset
number over the top. Each new check fails with its fix taken out (the fixes taken out one at a time with an exact
replace, the file compared with its saved copy after each).

## 39. Old net keys that nothing names, and a member without its key (as built, 2026-11-29)

Found on the bench (all four radios on 34fa630de, net A9DC at keyset 51 / key 127): the net control still held key
86 from 11-25, two members held 114 and 115 from the night's soak. Every erase so far was of a key a dropped keyset
named (7.9, 37, 38); a key whose keyset record went away by other means stayed for good: a Leave and a join, a
codeplug restored from a backup taken while the key was live, another firmware run in between. And a member that came
back from another firmware still in its net but with key updates off and no key showed nothing, and Request rekey
did nothing.

| Found | As built |
|---|---|
| A key OTAR stored can't be told from one loaded by hand: a system may hold both (the bench's SNT: keys 1-32 and 77 by hand) | A traffic key record's flags octet ([channel-modes.md](channel-modes.md) 5.4), bit 0 `CODEPLUG_TRAFFIC_F_OTAR`: set by every key OTAR stores (`codeplug_traffic_key_set`, its only caller: a REKEY's key, a catch-up, a net control's own new key). Never set by key fill (`key_store_put` clears it from the payload's flags) or by hand. A codeplug written back by the editor keeps the bit as it was read |
| Old OTAR keys stay | A sweep removes every record of the managed system with the bit set that no keyset names (active, next, previous, of every CKR) and that isn't owed an erase (37), nor the key stored last (its keyset may not name it yet: a request held over an over). It runs in the rewrite every store makes anyway (`codeplug_traffic_key_set`, with the owed erase: no extra write on the hourly schedule), with every erase job, and in a job of its own at each start (no write when nothing is found). At most 8 records a call |
| Leave and removal kept the keysets and their keys (a member that left kept the net's key and could still listen) | `RADIO_OTAR_FORGET`: key updates off; the active keyset's key (not keyset 1's: that is the channel's own key the radio started on, the user's) and the next keyset's are erased whether marked or not, the active one named by the saved erase mark over a power cut; then every marked key of the system. Sent by Leave the net and by "Revoked". Rejoining: the radio starts on the channel's key as any joining radio (`manage_joined`) and catches up |
| OTAR keys stored before the mark (86, 114, 115 on the bench) | Nothing tells them from keys loaded by hand: they are not erased by themselves. Settings > Privacy > Stored keys: a held OK on a traffic key asks "Zeroize SNT #114?", a held OK erases that record (a storage job). Refused for a key a keyset names: "Key in use", a toast and the screen's body until the next key (41). The user knows which keys are theirs |
| A member in its net with key updates off and no key: Request rekey answered "Turn on OTAR first", which needs the key it lacks; the HELLO never went | Request rekey (and Turn on OTAR, when the key isn't stored) on the net's AES channel starts key updates on the channel's key reference and says HELLO naming no keyset: the net control answers with the net's active key flagged now (9), which the member stores and switches to. Off the net's AES channel: "Needs an AES channel on the net's keys". No key pair, or no net control left on the roster (a codeplug restored or erased since the join): "Join the net again", the only thing that helps. With key updates on and the key's record gone, the HELLO names the keyset, the net control's "up to date" carries its key's check value, the member can't match it and asks again naming none (10), and takes the key under the same number |
| The Net screen said nothing | A member without its net's key (key updates off, or the channel's key not stored, on the net's channel) reads "No key: request rekey", or "Join the net again" without a key pair, in place of the request's state |

Open points:

- A power cut between Leave's save and its erase job leaves the next keyset's key and the unmarked ones; the marked
  ones go at the next store or start with key updates on for that system, or by hand.
- Keyset 1's key (the channel's own) was erased by the existing rule when the radio's first catch-up made it the
  previous keyset and its overlap ended (37): joining a net on a channel erased the key loaded by hand. Settled in 41:
  an overlap's end erases only keys with the OTAR mark.
- The sweep keeps the key stored last. A key stored and never named keeps one place until the next store.

Tests: `radioCoreTest` (two orphaned marked keys: the next store removes the older in its own rewrite, one write;
after a key switch the next store removes the other; unmarked 77 and 86 stay; a marked key restored into the codeplug
goes at the start, a second start writes nothing; FORGET erases the active, the next and a key stored last, keeps 77
and 86 and clears the mark), `keyStoreTest` (key fill never stores the bit), `otarEngineTest` `test_key_lost` (key
updates off and the store emptied: not on an AES channel, then the HELLO naming none, the catch-up taken; the key's
record gone with key updates on: the check value differs, the second HELLO, the key taken under the same number; no
net control on the roster, no key pair: "join again") and `test_leave_forgets` (Leave and Removed send FORGET). Each
fails with its fix taken out.

## 40. In a net the net decides; Sanitize the net (as built, 2026-11-29)

The owner's rules: a radio in a net is controlled by the net, and the senior net control can destroy every key (or
everything) on every radio of the net at once.

### 40.1 The net decides

While a radio is in a net and not removed, its three permissions (Remote zeroize 7.5, Remote locate 7.7, Remote
silence 7.11) are on and stay on: the rows read "On", dimmed, and OK says "Set by the net"
(`ui_svc_net_decides`); the setters keep them on. Since 58 the net decides them by its policy (58.2): all on by default,
and the senior net control may turn each off for the whole net. A radio that turned one off under an earlier build has it on again
when its net opens at the next start (`engine_tick`, saved). Radio silence a net control turned on
(`SETTINGS_OSIL_BY_NC`) can't be ended by the user while in the net (side key and Settings: "Set by the net"); the
net control's SILENCE off ends it, and so does leaving the net. The user's own radio silence stays the user's. Leave
the net is the only way out of all of it: a held OK and, with a key PIN set, the PIN typed fresh (also on a radio
unlocked a moment ago). Revoked, the rows are the user's again.

A "left the net" notice to the net control: done in 43.4.

### 40.2 Sanitize the net

Threat: radios lost or captured, or the net believed compromised; the senior net control (the authority, 10) ends
the net's secrets on every radio it can reach. The row "Sanitize the net" is the authority's alone (a backup net
control sees no row). Up/Down picks before the held OK (and a fresh key PIN when one is set):

| Choice | Each other radio gets | It ends as |
|---|---|---|
| Zeroize net (first) | the keys-only ZEROIZE of 7.5 (a member's Zeroize) | every traffic key, the key pair and the net gone; channels and settings kept |
| Sanitize net | the whole-radio WIPE of 7.10 (a member's Sanitize) | keys, the codeplug (channels, zones, contacts, systems), every setting to its default; it restarts in its factory state (zeroize.md 4.3) |

The messages are the existing per-member ones, each under that member's own pair keys and MAC: never a group
message, which any holder of the traffic key could forge. The member list is walked in turn (removed members
included: one removed silently still holds its pair keys), one member at a time through the single wipe's machinery
and its tries (3, 20 s apart). The Net screen says "Sanitizing: 2 of 3 done, no answer 1" and the first three
members that didn't answer. No member is added and no new key goes out meanwhile. When every member answered
"wiped", the net control wipes itself the same way, which ends the net. Otherwise the row becomes "Zeroize this
radio" (or "Sanitize this radio", as chosen), whose question says how many radios didn't answer and keep their keys. A radio that is off or out of range
can't be reached: it keeps everything until it is.

Tests: `otarEngineTest` `test_sanitize_net` (a backup refused; keys only with one member answering and one never:
the ZEROIZE to each, the count, the net control waits and wipes itself when told; everything: the WIPE, then its own
whole wipe by itself), `test_net_decides` (the three permissions forced on at the start and kept on, the net
control's silence held, a removed radio's own again); `uiFlowTest` (the fixed rows and their toast; Sanitize the
net: its question, the choice, a press of OK says nothing, the progress, who didn't answer, the last step; Leave with
a key PIN asks it, a wrong PIN leaves nothing). Each fails with its fix taken out.

## 41. Military terms; a key loaded by hand outlives OTAR; Key in use (as built, 2026-11-29)

**Terms.** Every key, net and privacy screen uses the military words of the table in 12 (OTAR, Rekey, Changeover,
Roster, Roll call, Key inventory, Revoke, Zeroize, Sanitize, Remote zeroize/locate/silence, Locate, Move net). The
kind decides the word wherever both can happen: a member's line reads "Zeroized" or "Sanitized" when it answered
(was "Wipe: wiped"), the toast "Zeroize sent" or "Sanitize sent", Sanitize the net's last row "Zeroize this radio"
or "Sanitize this radio", and the emergency screen "Emergency zeroize" or "Emergency sanitize" by Zeroize what, read
as it opens (a sanitize resets that setting before its screen says "Sanitized. Restarting"), with "Zeroize now" or
"Sanitize now", "Zeroizing. Don't switch off" or "Sanitizing. ...". "Wipe incomplete:" became "Not finished:".

**A key loaded by hand outlives OTAR.** A radio that joins a net starts on its channel's key, keyset 1, a key the
user loaded by hand (no `CODEPLUG_TRAFFIC_F_OTAR`, 39). The first catch-up made it the previous keyset, and an hour
later its overlap's end erased it, from every other channel that used it too. Now the end of an overlap erases only
keys OTAR stored: `radio_aes.c` `otar_stored` keeps the marked ones of the previous keyset's key IDs (`drop_prev`, a
changeover cutting an overlap short; `owed_now`, the erase alone; `owed_out`, at a start, stop or reset of the
keysets), and the store's own rewrite removes an owed key only when its record has the mark
(`codeplug_traffic_key_set`; `codeplug_traffic_key_otar` reads the mark). A key stored before the mark (39) is
therefore kept too: Stored keys erases it by hand. Unchanged: Leave's FORGET (39: the active and next keysets' keys,
marked or not, never keyset 1's), a withdrawn or replaced next keyset, and a RESET after a silent revoke.

**Key in use.** Stored keys refused OK held on a key a keyset names with a toast only, and on the bench nothing was
seen. It now says "Key in use" twice: the toast, and the screen's body until the next key. Entering the screen
clears a question or refusal left from an earlier visit. OTAR > Turn on OTAR, refused the same way on the bench (a
net control after a sanitize and a codeplug restored: the channel's key reference names a key that is gone), says
"Channel has no key: load or generate one" (or "Needs an AES channel with its key" off an AES channel) by a toast
and under "OTAR off" until the next OK or the screen is left; a member's Turn on OTAR is a Request rekey and shows
its outcome there the same way.

Tests: `radioCoreTest` (the hand-loaded key 0 at keyset 1, unmarked: after the changeover and the overlap's end it
is still stored, nothing owed, no erase mark; fails without `otar_stored`; then the same keys marked are erased as
before), `uiFlowTest` (Stored keys: "Key in use" by toast and body, until the next key; Turn on OTAR on a channel whose key is gone, a net control and a member; a key no keyset names asks
"Zeroize NXDN Ops #5?"; the O label flows walk every relabelled row on every display), `uiSim --layout` (0
problems).

## 42. Through a repeater, and a net that starts and runs by itself (as built, 2026-11-29 night)

Found on air through a repeater (a member in the field, the net control indoors) and on the bench, then an
independent review of the night's changes.

**A radio with nothing set up joins.** A member that joins on a plain DMR channel or the VFO (a new radio, or one
sanitized over the air) has nowhere to keep the net's key. It saves an AES channel "NET" and the net's number on the
same frequencies, color code and timeslot, on the system Generate a key makes, under key ID 4 (CKR 1: key IDs 1-3
are other CKRs, 23.5); one saved before on the same frequencies is used again, not saved twice. The channel it joined
on stays as it was. The radio goes there (asked again every 3 s for 30 s, from Home only: a channel change is dropped
while the radio transmits), and key updates start on it. A member in the net with key updates off on the net's
channel, an AES channel on the net's key, starts them by itself at most every 10 s, so a net channel reached later
(in no zone at first, the radio in a menu) works too. Add to roster answered from Receive a key says "The other radio
isn't joining: pick Net > Join a net on it". `ui_svc_otar.c` `manage_joined`, `jc_job`; a join's leftovers are reset
at the next join and when the radio leaves (`join_state_reset`).

**A new net's keys.** A net control's Rekey with key updates off, on an AES channel on the net's key, turns them on
there under the channel's key ID (held or not) and runs: the run hands every member a new key. A member answered
"not managed" asks again, more slowly each time (1, 5, then 15 minutes), instead of stopping. Neither a member nor a
net control in a net is offered Turn off OTAR any more: a net control turned off and on again starts its keysets from
1 under the members' numbers, and every member refuses its next key as a keyset it holds already. Leave the net or
Sanitize the net ends a net.

**Answers a radio can't give twice.** A member that wipes (ZEROIZE, WIPE) or goes silent (SILENCE on) can't answer
the net control's later tries, so one lost answer used to read "no answer". It now sends its WIPED or SILENT twice,
2.5 s apart (not under radio silence), before it acts. The net control takes such an answer to any of its tries, also
after the last try's wait, for LATE_MS (5 minutes); when none came the member's screen says "sent, unconfirmed" (and
for silence "on sent, unconfirmed" or "off sent, unconfirmed"), and Radio silence's row reads "On?" after an
unanswered on, so OK sends off (before, it sent on again and a silenced radio couldn't be given its voice back).
Sanitize the net keeps the first members' tries (UI_WN_SHOW) and counts a late WIPED as wiped; the last one within
WN_GRACE_MS (1 minute) of the run's end still starts the net control's own wipe, later it is only counted.

**Revokes.** A revoke during a roster run is stored at once and dropped from any rekey run, and told to the net by a
run of its own after the one going on. The revoked radio's own notice gets one try, not three: its tries held the
channel while the net needed it. Waiting revokes were first kept in RAM (up to four), so a net control switched off
before their runs kept them revoked but never told the net. Since 2026-11-30 a revoke is stored with a mark of the
net control's own, `OTAR_M_UNTOLD` (0x02 in the roster record's flags, never sent: a ROSTER's entry carries
`OTAR_M_REVOKED` alone, and a member keeps no other flag from one). Between runs, and at the start, the net control
looks for a marked entry, runs it, and clears the mark once the run is over (`untold_step`); its member screen says
"Net not told yet" meanwhile. There is no limit on waiting revokes.

**Found later on 2026-11-30, through the repeater.** A member that answers "wiped" has its old inventory answer
dropped (`inv_forget`). Send the time on the Net screen counts its TIMEs a member's radio link-ACKed and not
(`ui_svc_net_time_view`); the automatic ones at a rekey or a HELLO aren't counted. A member just added is sent no
revoked member's entry (each was a message and its tries through the repeater; a revoked net control's still goes, it
ranks the net's controls). The roster run's and Send the time's results show their age and go after an hour
(`status_old`). A link response repeated by the repeater (a lone header carried on for about 12 frames) is dropped
within 1 s of its last copy ([dmr-data.md](dmr-data.md), `data.rx_response_repeats`).

**Speed.** The authority is found from one walk of the roster (`otar_roster_each`) and kept until the roster
changes (`codeplug_kv_serial`) or 2 s: the Net screen asked for it many times a draw, each a walk per member, and the
net control's UI task stayed in flash reads past the watchdog's 3 s.

**The data link through a repeater.** A confirmed packet's ACK is waited for 4.5 s after each try on a channel through
a repeater (3 s otherwise): ACKs through the repeater came after 3 s and were thrown away. The debug link shows
`ip.cnf_ack_ms`, `ip.cnf_ack_ms_max` and `ip.cnf_late_ms` ([dmr-data.md](dmr-data.md)).

**Radio silence on a DM-32.** SIL showed on no DM-32 (the strip's GPS mark and battery percent left no room after the
mode): it now takes the mode's place when it doesn't fit, and wins over OFF NET. Silence kept over a restart was not
applied at the start, so a radio switched on under silence (its user's, or the net control's) transmitted as if it
had none; `radio_sm_init` now applies it ([radio-silence.md](radio-silence.md)). The debug link's view has
`silence=`.

What the repeater test showed beyond the firmware: a radio's own USB charging cable raised the noise on 451.650 by
about 20 dB, and a radio a metre from the transmitting net control can't hear the repeater's answer (its receiver is
swamped by the net control's 456.650). From a pool house about 100 ft out, the member heard the net control through
the repeater every time but woke the repeater with 2 of 5 key-ups: a weak path into the repeater's input, not the
firmware.

Tests: `otarEngineTest` (each item above, each failing without its fix), `uiFlowTest` (no Turn off OTAR in a net; the
new wording), `radioCoreTest` (silence from the start after a restart), `dmrDataServiceTest` (the repeater's ACK
wait), `codeplugEditTest` (a sanitized radio's first contact).

## 43. The last open points (as built, 2026-11-30)

### 43.1 A take over a member missed

A member that hasn't stored a take over (it was off, or its user hasn't accepted it) still holds the old net control
as the authority, so it refused the new authority's key under a number it held (35). It now answers that REKEY
`OTAR_ACK_ROSTER` (16): the sender is a net control on its roster but not its authority, so the roster may be behind.
The key is not taken, as before. A net control that gets that answer during its run sends the take over's entry, the
best-ranked revoked net control above it (`took_over_from`), to every member as a one-entry roster run between the
run's REKEYs, and sends that member the key again `ROS_RETRY_MS` (20 s) later. The member asks its user about the take
over as it always did ("NC 2 says NC 1 is lost"); once accepted, the next try is taken. Once per member and run
(`rk_member_t.ros_sent`): asked again, it is refused and tried later as any refusal.

The REKEY is unchanged, so there is no new version: the header already carries the sender's rank. A member of an
older build answers REFUSED, as before, and a net control of an older build takes ROSTER as a refusal (any result but
STORED or HELD), so mixed builds work as they did. A backup net control's REKEY that a member refuses by the rule of 10
is answered ROSTER too; with no take over behind it the backup has no entry to send and treats it as refused.

Tests: `otarEngineTest` (`test_takeover_roster`: the entry sent, the key again, no second roster; five earlier checks of
a backup's refused key now expect ROSTER). Each new check fails with its fix taken out.

### 43.2 A member 32,767 rekeys or more behind

Past half the ring a member can't tell the net's key from an old one (36), so it answers the authority's active key
"old" and could only join again; its Net screen went on saying "Requesting rekey". A member that gets the authority's
active key (flagged now) under a number its own keyset looks 16,384 to 32,767 steps ahead of (`ks_far_ahead`; no
radio is that far ahead of the net, so it is that far behind) stops asking (`UI_HELLO_REJOIN`) and its Net screen says
"Join the net again". Keyset 1 is never far: it is always behind and takes the net's key. On the authority, Check all
members shows a member whose keyset looks that far ahead as "must join again" (`UI_RC_REJOIN`), not "other key". A
radio a few rekeys behind across the top (65,534 against 5) is still "behind".

Tests: `otarEngineTest` (`test_far_behind`: the member stops asking, the roll call row, one a few behind across the top
untouched), `uiFlowTest` (the row's text). Each new check fails with its fix taken out.

### 43.3 A net control that restarted without a clock asks for HELLOs

A net control that made the next key, its switch by the clock, and restarted with no clock waits: it can't tell whether
the switch time has passed (31, 38). Its proof is a member's HELLO naming the new keyset with that key's check value
and a clock from GPS or the net (`run_proof`), but members that changed over say no HELLO for that reason alone, so the
wait lasted until one restarted or asked. While it waits it now asks: SAYHELLO (type 17, 18 octets: the header and the
MAC, under the pair's MAC key) to one member a minute, round the roster, never to itself or a revoked radio
(`sh_step`). A member that gets one, its MAC checked and its number fresh, says its HELLO as it would by itself (the
usual wait, `hello_jit`), at most one a minute (`on_sayhello`); not under radio silence, not from a radio off its
roster or revoked, and never on the authority. The proof is unchanged: a member's clock is not taken, only its HELLO,
whose key and clock flag decide as before.

Not a time request: the member's time would be taken from one radio, which 38 refuses for the HELLO's own proof. And
not INVENTORY: its answer names the key but not where the member's clock came from.

A build before this one drops type 17 unread, as it drops every type it doesn't know (checked against 743be97f:
`len_of` gives -1 and `otar_peek` refuses the message), so with older members the net control waits as it did.

Tests: `otarEngineTest` (`test_sayhello_member`: the HELLO, nothing under another MAC key, one a minute; the
no-clock restart now sends SAYHELLO and nothing else). Each new check fails with its fix taken out.

### 43.4 Left the net

Until now a radio that chose Leave the net said nothing: the net control kept it on its roster, and every rekey run
tried it for a while. It now tells its authority: LEFT (type 18, 18 octets: the header and the MAC under the pair's MAC
key), sealed in Leave before the key pair is erased (`left_notice`) and handed to the transport once though the net is
gone (`left_keep`; other messages built for a net the radio has left are still dropped unsent). Not sent by the
authority itself (nobody to tell), by a radio already removed (its key pair went then), or while the transport is
busy: then nothing is said, as before.

The authority takes a LEFT from a radio on its roster, not revoked and not a net control ranked above it, its MAC
checked and its number fresh, as a revoke (`on_left`): the entry marked revoked and not yet told (`OTAR_M_UNTOLD`,
43's revokes survive a restart), told to the net by the usual run, and marked `OTAR_M_LEFT`, this radio's own flag, never
sent: its member screen says "Left the net". Joining again works as after any revoke.

Checked before sending a new type: a build of 743be97f drops a type it doesn't know (`len_of` -1, `otar_peek` false),
as this one does, so an older net control ignores LEFT and nothing changes for it.

Tests: `otarEngineTest` (`test_left`: Leave sends LEFT sealed under the pair's key; the authority revokes, marks and tells
the net; a LEFT under another MAC key changes nothing). Each new check fails with its fix taken out.

### 43.5 The scrub's power-cut window (34's open point): already closed

Reviewed on 2026-11-30: the open point of 34 was closed by f2003c918 and is struck there. Both scrubs write the live
settings into a freshly erased sector of the ring first, with page 0's commit word putting them in force, and only then
erase the old set's sectors and the rest (`scrub_in_place`, `settings.c`): Leave and "Removed from the net"
(`settings_scrub_ring`, the ring alone) and the emergency wipe (`settings_scrub`, the journal and staging area too). A
power cut at any moment leaves the old set or the scrubbed one in force, never the defaults. `settingsTest`
(`test_scrub_cuts`) cuts the power after every flash unit of both scrubs, on rings of 8 and 2 sectors and with the set
at a sector's end, start and round the ring: about 700 cut points each, defaults 0.

The one window left is the wipe's own: when the power-safe way fails (a sector that won't erase), `settings_scrub`
erases the whole ring and saves the settings after, because the wipe's promise (no old copy left) comes first. Leave's
scrub has no such fallback: it fails, stays owed (36) and is tried again.

### 43.6 A member never learnt of a take over (found on air)

On the bench on 2026-11-30 a member that missed a take over (net control 1 cut off, net control 2 took over) got net
control 2's roster and refused the take over's entry, so it never asked its user and went on holding net control 1 as
its authority. The rule of 2026-11-24 that refuses a roster entry ranked above its sender (10: a backup can't add or
rank a net control above itself) was checked before the take over's own case, and a take over's entry is ranked above
its sender by its nature. Since that day no member that missed a take over could learn of it, and no host test had a
member get one. The rule now passes the take over's entry (the same DMR ID and public key, the same rank, marked revoked,
from a net control ranked below it), which is asked about as before (10); any other entry ranked above its sender is
still refused. With 43.1 this closes the gap: the member asks for the roster, gets the take over and asks its user.

Tests: `otarEngineTest` (`test_missed_takeover_roster`: the member asking the lost net control for keys gets the take
over's entry, answers ASKED and, accepted, revokes it; a new entry ranked 1 from net control 2 is still refused). The new
check fails with the fix taken out.

### 43.7 Pair keys after a member joins again (found on air)

A member zeroized and joined again has a new key pair under the same DMR ID. A net control keeps the pair keys it
worked out last (`eng.ukek`, `eng.kmac`, for `eng.pair_id`) and checked only the DMR ID before using them again, so until
it restarted it sealed that member's ROSTER entries, the net's channel, INVENTORY and the rest under the old key pair;
the member dropped them unread (a MAC that doesn't check is never answered). On air: a roll call after a zeroize and
rejoin got "no answer" while the member had taken the net's key (the REKEY and the HELLO's answer use keys worked out
afresh); the join's own roster run showed "no answer" for every entry; a restart of the net control (a flash) cleared
it. The pair keys are now used again only while the roster is unchanged since they were worked out (`pair_fresh`:
`codeplug_kv_serial`, which every roster write moves on, a join's too). Earlier, on 2026-11-30, the old build was
blamed for this on a member: the member was never at fault.

Tests: `otarEngineTest` (`test_rejoin_pair_keys`: an INVENTORY to a member before and after its entry gets a new public
key opens under the new pair keys). It fails with the fix taken out.

### 43.8 A revoked radio that joins again (found on air, 2026-12-10)

A radio revoked and later joined again in person comes back under the same DMR ID with a new key pair. The net
control's own roster shows it as a member again, but every other member refused its new entry: "nobody un-revokes over
the air" (23.2) made no exception. The members kept it revoked under its old public key, and took neither its new key
nor its name. On air, a D578 rejoined at net control 1 was named "BASE 5" and the roster sent; ALPHA 1 and DELTA 4
answered REFUSED and still listed "4679709 revoked" with the old fingerprint.

A member now takes an entry that clears the revoked flag only when the authority sends it **and** its public key is new.
A new key pair only comes from a join in person (6), so a lost radio, which still holds its old key, is never let back
over the air. A revoke cleared under the old key is refused as before, from anyone. A new key from a net control below
the authority is refused as before (10).

Tests: `otarEngineTest` (`test_names`: the authority revokes a member; the old key un-revoked is refused; a new key from
net control 2 is refused; the new key from the authority is stored, not revoked, with its name). Both halves fail with
the rule taken out.

## 44. Key check-in: a member off the net's channel gets each new key by itself (as built, 2026-12-01)

The user's goal is a new key every hour, permanently, with members free to scan and work other channels. A member off
the net's channel hears no REKEY and no CHANGEOVER there, so it fell behind every hour and caught up only when its user
went back (35). A commercial radio's answer, a second receiver or a site that pages it, isn't available on a
one-receiver handheld. So each member knows the net's schedule and goes to fetch the key itself.

**The schedule travels with the net's channel.** NETCHAN and MOVE grow by 4 octets (47): the authority's schedule as
`settings_t.otar_sched` codes it (a count, bit 7 hours; 0 none) and its next rekey in UTC minutes (24 bits, as
`otar_sched_at`). A count of 0 with bit 7, or a schedule without a time, is refused (`otar_open`). NETCHAN already goes
to every member at the join (the join's roster run), after every Send member list, and after every HELLO the authority
answers, so a member learns the schedule at the join and has it checked at every key request; a new schedule set on
net control 1 goes to every member at once in a channel-only run (as Net channel's), else at their next HELLO. A
member keeps it in `settings_t.otar_msched`, `otar_msched_at` (settings-fork.md 4; saved only when it changed, so the
NETCHAN after every answer costs no flash). The 43-octet NETCHAN of an older net control is still taken: the member
keeps the schedule it has. An older member drops the 47-octet one, so every radio of a net needs this build.

**The check-in.** A member (rank 0, in the net, not removed, with a clock) works out the cycle the clock is in: the
rekey minute at or before now, at + q * every. From HOP_AFTER_MIN (2) minutes into the cycle, plus a spread of up to
90 s by its DMR ID (so a crowd doesn't go in the same second), while off the net's channel and without the cycle's key:

1. It waits for its own channel to be quiet: nothing received or sent for 5 s (`last_rx_ms`, `last_tx_ms`, the radio
   idle), no OTAR message of its own in flight, not its user's own Ask for the key, no radio silence (the check-in
   transmits), no dual watch, a zone or VFO scan only while it listens (not stopped on a signal).
2. The UI goes to the net's channel (`UI_EV_NET_HOP`, the AES channel on the net's key that MOVE would pick,
   `move_find`) from Home with no key pressed for 5 s, or from any screen left alone for 2 minutes (back to Home),
   stopping a running scan; it says "Checking the net key" in a toast. Otherwise it answers that it can't
   (`ui_svc_net_hop_went(false)`) and the engine tries again a minute later. A banner doesn't hold it: as first
   built, any banner did, and a held one held every check-in until the user came back (found on air, below).
3. There the HELLO goes at once (the spread was the wait). The answer (the run's key, the catch-up key flagged now, or
   "up to date") and what follows it (the time, the net's channel with the schedule) are taken as anywhere.
4. Back 4 s after the answer once nothing is being sent, at most 20 s after arriving, at once when the user presses
   a key (the UI tells the engine, `ui_svc_net_hop_user`) or keys PTT (after the transmission): the UI restores the
   zone and position or the VFO, and the scan (`UI_EV_NET_HOP_BACK`). The radio counts as away as before and already
   told: no "Off the net channel" banner after each check-in. Until it has left the net's channel, its own "back on
   the channel" HELLO (35) is held (found in the tests: it asked again from the user's channel 5 minutes later).

The cycle is done when the next keyset is held (the run's key reached it), when the answer came after the changeover
(the key it got is the active one), when it was on the net's channel at the changeover, when any HELLO of its own was
answered with the key or "up to date" after the changeover (its start's, its user's, a return's: found on air, a
member restarted without a clock would otherwise have said "Key check failed" for a key it held), or when the answer
says it must join again. "Up to date" before the changeover without a next key means the net control's run is late (a held
schedule): once more 5 minutes later. No answer: again a minute later until the changeover, then every 5 minutes until
the next rekey. At the changeover without the key the user is told once, "Key check failed / Go to AES TEST"
(`UI_EV_NET_HOP_FAIL`, a held banner), and only by a clock from GPS or a net control's TIME; a later check-in that
gets the key takes that banner down. No AES channel on the net's key in the codeplug: no check-in, told at the
changeover.

The way back is asked again (up to 3 times, 5 s apart, each once the radio isn't transmitting) while the radio is
still on the net's channel 5 s after it was asked: the radio drops a retune that comes while it transmits, and a reply
of its own can start between the answer and the way back. A key pressed on the way back is the user taking over: not
asked again. Found on air 2026-12-03: amid the net control's run a member stayed on the net's channel for good after
its second check-in of the hour (the net's channel then counted as its own, so no later check-in brought it back).

**Cost.** Per member and rekey: a few seconds off its own channel and one HELLO with its answer (about 3 s on air),
plus the NETCHAN that follows. For an hourly net of 64 members all away, about 3 minutes of air time spread over the
90 s after HOP_AFTER_MIN, which the net control answers at its usual pace (one HELLO every 2 s).

**Not covered.** Dual watch (the second channel can't be restored the way a zone position is): no check-in, told at the
changeover. A call that starts on the user's channel during the few seconds away is missed. A member whose clock is
not set doesn't know the cycle: it catches up as before (35, 9).

Tests: `otarEngineTest`: `test_checkin` (the schedule kept from net control 1's NETCHAN and a wrongly coded one
dropped; no check-in on the net's channel; the check-in at 2 minutes plus the spread and not before, nothing sent from
the user's channel; the HELLO at once there, the key taken, back to zone 2 position 5, the way back asked again while
still there and not while transmitting, and not after a key pressed on the way; nothing more that hour; no answer
gives back after 20 s and again a minute later; the UI refusing, a key pressed, a call heard, radio silence, dual
watch and a scan on a signal each hold it; a listening zone scan goes and comes back scanning; the failure said once at
the changeover, then every 5 minutes; no schedule, no check-in; a key held already, none) and `test_checkin_nc` (the
schedule in every NETCHAN, a new one sent to the members at once, none as zeros). Each check fails with its line of
the engine taken out or changed (19 changes tried).

**Found on air (2026-12-01, the member flashed at 17:49 UTC).** Its real-time clock came up at day 1152 (2029) and
was taken as the time until GPS put it right 20 minutes later. By that clock the cycle was past its changeover, so it
said "Key check failed" at once, a held banner; and the UI refused every check-in while a banner was up, so the
18:32 one never went, the 18:45 changeover passed it and it stayed a keyset behind. Now a banner holds no check-in, a
successful one takes "Key check failed" down, and the failure is said only by a clock from GPS or the net. Tests:
`test_checkin` (a real-time clock three years ahead says nothing; back on GPS time the next check-in takes the key).

**A member a keyset behind (found in review, 2026-12-01).** Asking during a run, it is sent the net's active key
first (the catch-up, flagged now) and the run's key ACK_WAIT_MS (20 s) later (9). The check-in came back 4 s after the
first, without the run's key, and the member was a keyset behind again at that changeover, and so every hour. With a
catch-up taken, no next key and the changeover still ahead, it now stays up to ACK_WAIT_MS + 6 s for the run's REKEY.
The catch-up alone, or "up to date", before the changeover: once more 5 minutes later. Tests: `test_checkin` (a member
an hour behind stays for the run's key and holds both; it fails with the wait taken out).

## 45. Members' names (as built, 2026-12-03)

The roster showed each member by its DMR ID ("4674719 revoked 2652C1"). A member can now be given a name, shown
everywhere it is listed: the roster (Net > Roster), its own screen, Rekey status, Roll call and the location screen.
Until it is named, a member is its DMR ID, so nothing changes for a net that names nobody.

**Who names.** The senior net control (the authority, 10: net control 1, or after a take over the best-ranked net
control left), as it alone gives ranks. On it, Net > Roster, a member, 1 Edit name; its own row has Edit name alone (a member's own row has nothing else to do). Edit name also opens from Rekey
status and Roll call: OK on a member there opens the same screen. The radio's text screen (the channel editor's: keys
cycle letters, # switches ABC/123/abc, Back deletes) starts from the name it has, empty while it has none (a name is
typed, not 7 digits deleted first). OK sends it ("Name sent to the net"); an empty name names it back to its DMR ID;
Back on an empty field leaves the name as it was. A space typed first or last isn't kept. A backup net control is told
"Only the senior net control" before typing. A member has no member screens.

**What a name is.** 1 to 10 letters (A-Z, a-z), digits and spaces, no space first or last (the user's choice,
2026-12-03). A roster row is about 22 characters on the 240-pixel screens: 10 leaves room for "NC1" or "revoked" and
the 6-character fingerprint, and covers a callsign, "TRUCK 12", "SGT SMITH" and the 7-digit DMR ID it replaces.
Punctuation, Latin-1 and Chinese, which the text screen can type for channel names, aren't taken: "Letters, digits,
space only" (`UI_NET_BAD_NAME`).

**Storage.** A record per named member, apart from the roster record: codeplug key 0x7E00 + n (n < 64, the fork's
keys 0x7E00-0x7EFF), DMR ID (3) then the name (0 to 10 octets, no terminator). Found by DMR ID, not by the roster
record's place. Not in the roster record: its 37 octets are what the web editor, the CPS tools (`cps_client`) and every
earlier build read, and a longer record would be dropped by all of them (an earlier build would lose its whole roster
after a downgrade). Space: the settings area is one 4 KB sector shared with the traffic keys and channel tags; a full
roster takes about 2.6 KB (13), and names add at most 64 x 17 = 1.1 KB, only for members named. A name that doesn't fit
is "couldn't store" as a roster entry that doesn't. A record with no name means "named back to its DMR ID": kept so the
net control still sends it (below). Emptied with the roster (Leave, Start a net, Join a net: `otar_roster_clear`) and
by the keys-only wipe and ZEROIZE ([zeroize.md](zeroize.md) 4.1). Not guarded by the key PIN: a name says nothing about
keys (a locked cable can't change the roster, 13, but can change a name).

**On the air.** ROSTER grows by the name: the entry (37), then the name zero-padded to 10, 65 octets in all
(`OTAR_ROSTER_N_LEN`; the body encrypted as before). A name is letters, digits and spaces then zeros; anything else and
the message is malformed (not answered). The net control sends the 65-octet form for a member that has a name record, and the
55-octet form for one that never had one. The version stays 4: `otar_peek` takes only its own version, so a bump would
cut every radio of this build off from every earlier one for every message, not just ROSTER; a new length, as
NETCHAN's (44), cuts off only the named entries. A member takes:

| ROSTER from | 65 octets (a name) | 55 octets (no name said) |
|---|---|---|
| The authority | The entry as before, and the name when it changes what this radio holds (none held and none sent is the same): stored, ACK "stored"; the same entry and name: "held", nothing written | The entry as before; the name this radio holds kept |
| Another net control | The entry as before (10); its name never taken | The same |

So members, the lower net controls among them, show the senior net control's names, and a member can't name anyone.

**Sent when.** Edit name stores the name on the net control, then runs that entry to every member at once, the member
named included (a revoked one is sent nothing): a one-entry roster run as a revoke's. Like a revoke, and unlike a rank, it
isn't held by an open rekey run (on a net that rekeys every hour one is open most of the time): the entry goes between
the run's REKEYs. Only another roster write or roster run makes it "Busy". Send roster carries every
named entry, and also sends each member its own entry when it is named (a whole roster's run sent no member its own
entry, which it holds; now a rename it missed is put right). Joining: the new member gets every entry, named ones with
their names, as before.

**Missed names (2026-12-03, found on air).** A member off the net's channel at a rename (the key check-in keeps
members on their own channels, 44) answered none of its run's tries and kept the old name until someone ran Send
roster while it was back. Now a ROSTER carrying a name that a member doesn't take (no answer after its tries, or any
result but stored or held) marks that member owed on the net control: `OTAR_M_OWED` (0x08) in its roster record, the
net control's own like `OTAR_M_UNTOLD`, never sent, kept over a restart; stored between runs and other roster writes
(`owed_step`). At the member's next HELLO the net control first answers it as before (the key, the time, the net's
channel), then sends it every named entry, its own included, alone (a names run, `eng.ros.names_to`), between an open
rekey run's REKEYs as a revoke's run goes: at an hourly net's check-in a run is open. When the names run ends with
nothing missed, the mark is cleared. The member on a check-in stays on the net's channel while they come: its 4 s
settle counts from the end of its own last sending (each message it is sent, the net's channel, the time, a name, it
ACKs), and it goes back 60 s after arriving whatever comes (`HOP_NAMES_MS`): about 8 entries at 1.7 s on air each way;
a net with more names finishes them over the next check-ins or a Send roster. Found on air the first hour (15:17): the
settle counted from the answer alone, and the member left before the first name came, behind the net's channel and
its ACK; the names run ended "0 sent, no answer 1". Two members checking in together: the second's HELLO finds the
first's names run under way and starts none; it gets its names at a later HELLO.

**Mixed builds.** A radio of an earlier build drops the 65-octet ROSTER as a length it doesn't know: the net control
counts it as no answer for that entry. A net that names nobody works as before. Once any member is named, flash every
radio of the net with this build.

**Not covered.** Two radios can be given the same name. A name isn't shown on the voice screen for a call (the
contact list's names are; a net's names are the roster's). Since 2026-12-08 the names go into the contact list too (62).

**Edit name is the first row (found on the bench, 2026-12-03).** As first built it was the last, row 9, so no other row
moved. But the member screen puts the member's answers above its rows (its key, radio silence, its location), and with
them row 9 was below the bottom of the DM-32's screen: the user saw no Edit name, though 9 still opened it. It is row 1
now, where no answer pushes it off, and the others moved down one: 2 Rank, 3 Revoke, 4 Zeroize, 5 Key inventory,
6 Locate, 7 Sanitize, 8 Radio silence, 9 Silent revoke.
The roster's hint said "Back" alone, so nothing told the user OK opens a member: on a net control it says "OK edit
Back" now (a member's roster, where OK does nothing, still "Back").

Tests: `otarEngineTest` `test_names` (the names allowed: 10 letters, digits and spaces, no punctuation; a member is its
DMR ID by default, Send roster in the 55-octet form; names that aren't one, a radio not on the roster; named on the net
control and sent at once in the 65-octet form, the entry
unchanged; Send roster carries it, to the member itself too, the net control's unnamed entry still 55 octets; the net
control names itself; an empty name, the DMR ID again, still sent; the roster place for Rekey status and Roll call;
Leave clears the names; a rename during an open rekey run, sent between its REKEYs; `test_names_owed_nc` (a missed rename owed, sent at the member's next
HELLO and the mark cleared, nothing at the HELLO after, a run without names owes nothing, during an open rekey run);
`test_names_checkin` (a member on a check-in stays while names come and goes back after, never past 60 s); a backup net control and a member can't name; on a member: the authority's name stored, the
same again held with nothing written, the 55-octet form keeps the name, new members with and without names, named
back to the DMR ID, punctuation not answered; a backup net control's name not taken), `otarCryptoTest` (the 65-octet
round trip, 10 characters, an empty name, a control character and punctuation refused, other lengths), `zeroizeTest` (the
keys-only wipe erases the names), `uiFlowTest` (the text screen, a name sent and shown on the
member's screen, in the roster and on the location screen, punctuation refused, starting from the name, empty back to the DMR ID, Back keeping it, a trailing space
dropped, the net control naming itself, a backup told first, edited from Rekey status and from Roll call; Edit name the
first row and on screen under a member's answers (it fails with Edit name last again); a backup's
own row still has nothing). Each check fails with its line taken out or changed (36 changes tried).

## 46. Key expiry: a member out of touch loses the net's keys (as built, 2026-12-03)

The user's case: a radio in a riskier place. If it goes off the net, it should not be rekeyed by itself when it comes
back, and what it holds should go. Professional systems tie a radio's keys to a key management facility that has to
hear from it; this net has no server, so the member and the net control each keep the rule.

**The limit.** Net control 1 sets it per member: Net > Roster > a member > Key expiry (row 9). Off (the default),
2 h, 4 h, 6 h, 12 h, 24 h, 2 days, 7 days. The question works as Rank's: OK on the row shows the next value, Up and
Down step it, OK sends it. Net control 1 only (as ranks: members take entry changes from the authority, 10); never a
net control's entry. At most 9 members have a limit (`UI_NET_FULL`: "9 members have one already"): a net control
saves 3 bits for each (below).

**On the air.** The limit is bits 4-6 of the member's roster entry flags (`OTAR_M_XP_MASK`, `otar_net.h`); a ROSTER
now carries those bits with `OTAR_M_REVOKED` (`XP_M_SENT`), and a member keeps them. Setting it is a one-entry run
(as a rank): the entry to every member and to the member itself. A run to every member (Send roster, a join's run)
sends a member its own entry when that entry has a limit; until now a member was never sent its own entry. An older
build masks the bits off and answers the entry as held: nothing breaks, but it never learns its limit. Bit 3 is left
free.

**In touch.** A member is in touch when it takes a net control's message whose MAC checks and whose message number is
new (`take_msgnum_at`): an answered HELLO, a REKEY, the time, the roster, the net's channel, a CHANGEOVER. A recording
played back is never new. A net control hears a member when a message from it checks under its entry and its number
is above the last one heard (`xp_heard`).

**Counting the silence.** Time is counted on the millisecond clock, which never jumps: since the last contact when
there was one since the start; otherwise since the start, plus the time off before it. That part needs a trusted clock
now and the minute of the last contact saved by one:

| Clock now | Time off before the start |
|---|---|
| GPS, a net control's TIME | counted |
| The backed clock, seen counting (`radio_aes_otar.c`) | counted up to 31 days; more is taken for a clock gone wrong (found on air 2026-12-01: three years ahead) and left out |
| Set by hand, or none | not counted: the limit runs from the start |

A member saves the minute of its last contact (`settings_t.otar_xp_touch`) once it moved 10 minutes, forward by any
trusted clock and back only by GPS or TIME. So a restart may count up to 10 minutes more than there was, never less.
A clock behind the saved minute counts no time off. A net control saves less (below).

**The member.** With a limit and half of it silent, on the net's channel, key updates on, no HELLO of its own going and
no check-in under way, it says HELLO by itself (at most every 5 minutes); the answer is a contact. A net without a
schedule stays in touch that way. Off the net's channel the key check-in (44) is its contact. Past the limit:

1. The net's keys are erased with `RADIO_OTAR_FORGET`, the erase Leave uses (39): key updates off, the active and next
   keysets' keys and every key OTAR stored erased. The radio stays in the net: its key pair and roster are kept.
2. The RAM secrets go (`eng_scrub`).
3. A banner held until Back: "Net keys expired / Erased after 6 h out of touch. Ask your NC".
4. `SETTINGS_XP_EXPIRED` is set in `otar_xp_bits`: no second erase and no second banner, also after a restart. The
   next contact clears it.

To get the key back the user asks the net control to approve, then Request rekey on the net's AES channel (39).

**The net control.** It keeps up to 9 members with a limit in RAM (slots: the DMR ID, when heard, the last message
number, held), made from the roster by one walk whenever the codeplug changes: a new limit counts from then, a member
without one any more is forgotten. A member missed for want of a free slot (the slots full of members leaving) gets
one at the next tick's walk. A backup net control has the limits in its roster and keeps them too once it answers. A member silent past
its limit is held:

| What | Held member |
|---|---|
| Its HELLO, a check-in's included | answered only "held" (ACK result 18, within the answers' limit): no REKEY, no catch-up, no "up to date" (`hello_answer`) |
| The rekey run | not sent the key; Rekey status shows "held: approve" (`UI_RK_HELD`); the run ends without it |
| A cancel's WITHDRAW | still sent: it takes a key away |
| Roster, time, net's channel, wipes | as before |

The HELLO that ends a long silence is held first, then heard: the hold doesn't wait for the next tick. Shown on Roster
(" held"), on the member's screen ("Held: needs approval"), and with no rekey running on Rekey status ("1 held for
approval"). Net > Roster > the member > Approve keys (row 10), a held OK: it is heard as of now, and the net's
active key goes to it at once (Approve keys, below). Revoke stays the other answer. A member joined again in person is
approved by that. Approving on one net control approves there only.

**Approve keys.** Until 2026-12-05 approving only cleared the hold: the member got the key at its own next HELLO, up
to 15 minutes later (its tries back off to that), or when someone pressed Request rekey on it (found on air). Now:

| Step | What happens |
|---|---|
| OK | The net's active key, a REKEY flagged now (the HELLO catch-up's message, `act_send`), as soon as the air is free |
| Its ACK (stored, or held already) | Done. In an open rekey run, the run's REKEY next (approve puts it off by up to two ACK waits, so the active key goes first) |
| No ACK in 20 s | Tried again 1, 2, 4 and 8 minutes later: 5 tries in about 17 minutes, then "no answer" |
| Off meanwhile | Not held again until it is heard, however long it stays away: its next HELLO gets the key with no second approval |

A try that sends nothing (the key read or the pair keys failed for a moment, as while the flash is busy with a save)
is tried again 2 s on, up to 10 times in a row, before it says refused; refused at once only when the member is revoked or
gone or this radio manages no keys. Found on the bench 2026-12-06: twice in four approves nothing went and the page
said "Approved, key refused" though the member was fine (it kept "Held" until its next HELLO); `otar.dbg` showed
act_send had sent nothing (0x40). `test_xp_approve_held_key` covers it.

The member's screen shows "Approved, sending key", then "Approved, key sent", "Approved, key refused" or "Approved, no
answer: key when it asks" (`ui_svc_net_approve_state`). The state and the "not held until heard" mark are kept in RAM:
after a net control restart a member approved and not heard since counts its silence again as any other.

**On air (2026-12-06).** A member with a 2 h limit in local radio silence (it hears the net, never sends): held at
the pre-send 2 h after its last ACK, left out of that key, and still on the old key after the changeover. Roster
showed " held". Approve keys (OK asks, a held OK sends) got the net's active key to it within 30 s, without it asking.
The next hourly run sent it the next key with everyone else, though it still wasn't heard. Its unanswered ACKs only add
to the net control's failed sends.

**A net control's restart.** It saves, per member with a limit, at its rank by DMR ID among them: held (1 bit) and
the quarters of its limit gone silent, rounded down (2 bits); with them a 4-bit check of those members' IDs and the
minute by a trusted clock. They are saved when a hold or a quarter changes, and the minute at most every 10 minutes
after a member is heard. With nobody heard since the minute saved, a restart counts at most the true silence from it,
so an idle net control writes nothing between rekeys (it saved every 10 minutes before, 2026-12-05). After a
restart a member not held starts that many quarters in, plus the time off since the minute saved: late by under a
quarter of its limit (30 minutes for 2 h), never early. The exact times stay in RAM: 7 bytes of settings, not the 68
of the first build. A member heard before the first tick builds the slots first, so its message counts.

| After a restart | Holds and quarters |
|---|---|
| The members with a limit are those saved (the check matches) | taken: each at its rank |
| They changed before the bits were saved (a power cut within a second or so of a limit set or removed, or a codeplug written from outside), and a hold was saved | can't be told whose: every member with a limit held |
| They changed, no hold saved | quarters dropped: each starts at the time off alone |

**Settings.** `otar_xp_bits` and `otar_xp_touch` ([settings-fork.md](settings-fork.md) 4), cleared when the radio
joins, starts or leaves a net. `otar_xp_bits` took tx_ext's three reserved bytes (0 in every record before) and one
more, so the fork's record stays one page: a save writes three records.

**Switch.** `CONFIG_OTAR_EXPIRY` (`config/fork.mk`), on with `CONFIG_OTAR`. Off: no rows, no hooks, and a ROSTER
carries `OTAR_M_REVOKED` alone. The code is `core/ui/ui_svc_otar_xp.h`, included by the engine; the engine has one-line
hooks.

**Told it is held (2026-12-06).** Until then a held member's HELLO got no answer, so its screen said "Requesting rekey"
for ever and its user wasn't told why. Now the net control answers "held" (ACK result 18). The member shows "Held: ask
NC to approve" on Net (`UI_HELLO_HELD`) and asks again more slowly (`hello_gap`, up to 15 minutes), so the key comes
by itself once it is approved. The answer is not a contact: its number is taken (a replay is dropped) but the silence
counts on (`xp_take_quiet`), else a held member would keep its keys past its own limit. An older member drops the
unknown result and asks as before; an older net control says nothing, as before. A key stored from any net control
ends "held", also when a check-in had stopped asking. A check-in answered "held" is done for that cycle (no retries
until the next). Found in review: an answer slot reused for the held member kept the work owed to the slot's last
member (a catch-up key, the time, the net's channel), which then went to the held member; the slot's work is now
cleared, and nothing owed goes to a member held since (`ans_step`).

**Not covered.** A member that missed its own entry learns its limit at the next Send roster; until then only the net control's hold
applies. A member whose key updates were off before its limit passed still has the erase (FORGET erases marked keys
either way). A net control's restart rounds a member's silence down to a quarter of its limit (above).

Tests: `otarEngineTest`: `test_xp_member` (the own entry kept with its limit; the HELLO at half the limit, answered,
nothing erased; unanswered, the erase at 2 h, said once; a contact clears the mark; 3 hours off by GPS, erased at the
start; a backed clock three years ahead counts no time off, GPS then right; no clock, the 2 h counted from the start;
"held" shown and not a contact, the erase 2 h after the last one; Off, nothing), `test_xp_nc` (refusals; the entry
with its limit to the member, and its own entry on a run to every member; heard and answered; a recorded HELLO not
heard; held at 2 h, its HELLO answered "held" alone and its replay not at all, held in the rekey run and
sent no key, held after a restart; approved, the key sent; 3 hours off by GPS, held at the start, and its HELLO in the
first tick held first; joined again, released; heard every 20 minutes for 3 hours, then off 10: not held; 1 h 40 min
silent then off 5 minutes: not held 10 minutes on, held by 26; 29 minutes idle by GPS: no save; heard once: the minute
saved once, within 10 minutes; a hold saved for an empty rank: nobody held; the check
changed with a hold saved: held, before the first tick too; heard just after a restart: not held for the time off;
Off: its bits freed; set again: counted from then; no trusted clock: held, saved with no minute, held after a
restart), `test_xp_approve` (approved: the active key flagged now within seconds, "sent" on its ACK; unanswered, 5
tries in 17 minutes then "no answer"; back 3 hours later, past its limit, not held again and its HELLO answered; held
2 h after that) and `test_xp_order` (three members with a limit set out of ID order: each hold stays its member's across a
restart, also after the lowest ID's limit is removed). Of 22 changes to the net control's code, the tests catch 18.
Not caught: the minute saved without a trusted clock (the simulator has no minute then), slots taken again after
leaving and starting a net, the check never 0, and the next tick's walk for a member missed with all 9 slots full.
`uiFlowTest`: Key expiry's question, stepping and value, a held member on Roster, its screen and Rekey status, Approve
held and not held, and the member's banner. `settingsTest`: the offsets; a fork record from before (228 bytes) reads
key expiry's bytes as none.

The debug link's `dmr_data_stats` section shows it, since a member's screen doesn't (the `dmr_data` section is full):

| Key | Value |
| --- | --- |
| `otar.xp_code` | this radio's limit code from its own roster entry (0 Off; 1-7 are 2, 4, 6, 12, 24, 48, 168 h). 0 for a net control or a revoked entry |
| `otar.xp_touch` | `otar_xp_touch`: a member's last contact, a net control's last save (UTC minutes since 2026-01-01, 0 none) |
| `otar.xp_expired` | 1 once a member's keys were erased for the silence, until its next contact |
| `otar.xp_held` / `otar.xp_held_mask` | a net control: members held for approval as saved, and the mask by rank (bit r: the member with the r-th lowest ID among those with a limit) |

`debuglinkDmrDataTest` checks each.

`otar.dbg` (four numbers, `otar_api.h` `OTAR_DBG_*`, 255 none yet) traces Approve keys: the ACK result it took (64: act_send
sent nothing), a member's last REKEY answer, a net control's last unwanted ACK (128 when from the member being approved,
plus the approve's state then), and act_send's last step (65 member, 66 pair keys, 0x5x the key read, 67 built, 68 no
message number, 69 build, 70 outbox).

**Cost** (an `hrc7000` board's Off Grid build: `csky-elf-size`, `nm -S`, `make stack-check`):

| | feat/otar 89620362a | First build 9d6f84a68 | Now | Now, switch off |
|---|---|---|---|---|
| Flash (FLASH line) | 747,516 B | 751,404 B (+3,888) | 751,560 B (+4,044) | 747,612 B (+96) |
| Static RAM (RAM line) | 174,552 B | 174,960 B (+408) | 174,728 B (+176) | 174,568 B (+16) |
| `settings_t` (held 4 times: live, saved, save_copy, st_copy) | 640 B | 708 B | 644 B | 644 B |
| `xp` | | 196 B | 156 B | |
| `nm_xp` | | 1 B | 1 B | |
| ui task stack, deepest / free | 1524 / 344 B | 1592 / 276 B | 1528 / 340 B | 1528 / 340 B |
| Records a settings save writes | 3 | 4 | 3 | 3 |

The ui task's deepest path copies a whole `settings_t` onto its stack (`ui_svc_satellite_selected` > `settings_read`),
so each settings byte costs five. Of the flash, about 300 bytes are the debug link keys (9d6f84a68 has them; ab2eaec32
before them was 751,100 B). Choices: the slots' state bytes sit in their own 9-byte array, not a 24-bit bit field
(104 bytes of flash for 8 of RAM); 16-byte slots would save 164 bytes of flash more for 24 bytes of RAM. Ordering the
slots by roster position cost 580 bytes of flash and was dropped for the rank by ID.

Cycles (from the code, not measured): a net control's tick, once a second, steps its 9 slots (two divisions each);
every 10 minutes and on a change it works out the bits (81 comparisons for the ranks, the check) under the settings
lock; on a codeplug change it walks the roster once. The first build took the settings lock and stepped 9 saved
entries every second. A member's tick is as before.

## 47. Zones over the air (over-the-air programming, as built)

Commercial nets push channels and zones to their radios over the air (over-the-air programming). Here a net control
sends one of its zones to one member or to every member, encrypted and authenticated, and the members take it without
asking: the net decides (40). Any radio of the net may also send a zone to one radio or the whole net, encrypted under
the net's key; the receiver is then asked, as with a zone share. Nothing new is invented for the zone itself: the
record is zone sharing's ([zone-share.md](zone-share.md) 4, with its modes part), sealed the OTAR way (7.6) and carried
in segments, since one zone is up to 1 KB and an OTAR message 72 octets.

### 47.1 Who sends what

| From | To | Sealed under | The receiver |
|---|---|---|---|
| The authority (10) | one member, or every member not revoked (one at a time) | the pair's K_mac | imports at once, without asking (47.5), and answers ACK |
| A backup net control | one member, or every member | the pair's K_mac | is asked (47.6), and answers ACK 7 (asked) |
| Any radio of the net (a member, or a net control choosing the talkgroup) | one radio of the roster, or the talkgroup | a key from the active TEK, label "zs" (7.3) | is asked (47.6); no answer |

The screens, every way in (`uiFlowTest` flows `O send a zone ...`):

| Where | What |
|---|---|
| A zone's **Share zone to...** (Zone options, or Share), on a radio in a net and not removed | **Send to the net** first: 1 Every member, 2 One member (the roster: DMR ID and rank), 3 Any radio (clear), which goes on to zone sharing's Share To as before |
| Tools > Keys > Net > **Send a zone** (every radio in a net, before Leave the net) | the zones, then Send to the net |
| Net > Roster > a member > **Send a zone** (a net control; the member's last row, 9) | the zones; OK sends to that member alone |
| The Net screen's body, while a net control's run goes | "Sending zone OPS: 1 of 3" (members done of those it goes to) |

The row never comes and goes by itself (it is there whenever the radio is in a net), so no row moves under the
selection (ui.md 2.6); Leave the net is still last of the fixed rows. A net control's toast says "Sending to every member" (or "to the
member"), and the run's end a banner: "Zone OPS" with "2 of 3 have it, 1 owed". A member's toast says "Sent to the
net, encrypted"; its Every member goes to the talkgroup of the channel it is on, as CHANGEOVER does (7.3). A second
send while one goes says "Still sending a zone".

### 47.2 The messages

**ZONE** (type 20), at most 1024 octets, the length of zone sharing's reassembly buffer:

| Octets | Field |
|---|---|
| 0-9 | the OTAR header (7): 0x4F, version 4, type 20, net ID, message number, the sender's rank |
| 10 | flags, encrypted: bit 0 sealed under the pair's keys (clear: under the group key); the other bits 0 |
| 11 | net system, encrypted: the 1-based index of the record's system (zone-share.md 4.2) that is the sender's OTAR system, 0 none |
| 12 .. n-9 | the zone-share record, encrypted (up to 1004 octets) |
| n-8 .. n-1 | MAC, as every OTAR message (7): AES-CMAC over the sender's and the receiver's DMR IDs (the talkgroup's for a group send) and octets 0 .. n-9, its first 8 octets |

The body (octets 10 .. n-9) is AES-256-CTR under K_enc from the MAC key (7.6), counter block as 7.6's with type 20. A
sender's record holds what fits 1004 octets (zone_export_zone's limit), so a large zone may go shorter than in the clear
by a channel or two; the toast says how many go, as zone sharing's does.

**ZSEG** (type 19): 0x4F, version 4, type 19, then zone sharing's fragment message as it is (zone-share.md 3.1:
version 1, type 1, transfer number, index and count, offset (2), the chunk), so the fragment rules and the reassembly
are zone sharing's own code: chunks of 322 octets, at most 4 segments sent and 8 taken, the same reassembly rules
(3.2), on port 4103 like every OTAR message. A segment is not authenticated: the ZONE it builds is, as a whole,
before anything is acted on. Segments go confirmed to a radio and unconfirmed to a talkgroup, in the clear at the data
layer (dmr-data.md 13.5), as every OTAR message: so a member a key behind still takes a zone from its net control.

Why on port 4103 and not zone sharing's 4100: a channel that encrypts data drops clear packets but for key fill's and
OTAR's ports (13.5). Port 4100 in the clear there would let anyone's zone share through. A radio from before 47 drops a
segment of more than 72 octets (`dmrDataServiceOtarRx`) and a shorter one as an unknown type (`otar_peek`).

**The answer**: the ACK (type 2) under the pair's keys, CKR 0, echoing the ZONE's number. Results: 0 stored (keyset
field: the channels written; check value octet 0 the channels not in this radio's bands, octet 1 bit 0 an update), 3
couldn't store (keyset field: the zone import's status, `zone_import_status_t`), 6 refused (not in a net, the net's
key not held for a group share), 7 asked (a backup net control's: offered to the user), 10 old message number (7.6).

### 47.3 Checks

A receiver takes a ZONE only:

- in a net, with the net's ID, from a radio on its roster and not revoked, whose MAC checks;
- under the pair's keys: from a net control, its number fresh (`take_msgnum`, the counter the other individual messages
  use: a ZONE is one of them);
- under the group key: from the active, the next or the previous keyset's TEK (tried in turn, as a sender that changed
  over a little earlier uses another). Group messages never move an individual counter (7.6, design rule). A group
  ZONE becomes an offer, so its replay is bounded by the offers' rules (one at a time, 6 an hour, zone-share.md 5.2) and
  imports nothing by itself. The last 4 (sender, number) taken are kept in RAM: the same ZONE again is dropped.

An authority's ZONE that is the same record as the last one this radio imported from it (FNV-1a of the record, kept
in RAM) is answered 0 again without writing: a retry whose ACK was lost costs no flash.

### 47.4 Delivery from the net control

**Every member** is a run over the roster (not revoked, not this radio), one member at a time, as the roster's: the
ZONE is exported from the codeplug and sealed per member, its segments put in the air queue at once, and its ACK
awaited 30 s from the last segment sent (`NZ_ACK_MS`: four confirmed segments take about 6 s on air). Up to 3 tries per
member (`NZ_TRIES`). A member not answering, or answering 3 (couldn't store), is **owed** the zone. **One member** is
the same run with one member.

Owed zones are kept over a restart in the codeplug (key 0x7E65, `NZ_KEY`; it was 0x7E00, member names' slot 0 (45): a
radio in its net moves a list found there and removes it, `nz_migrate_job`): up to 4 zones by name (the oldest dropped
first) and, for each member owed one, its DMR ID and a bit per zone. A member owed a zone gets it once its HELLO is
answered (9), `NZ_CATCH_MS` (15 s) after the answer so the answer's own messages (the key, the time, the net's
channel) go first, and the next zone it is owed right after it has the first. So a radio that was off or away (and its
key check-in, 44) catches up by itself. Sending a zone again (the same name) makes it owed to the members the new run
doesn't reach; reaching one clears its bit. A zone the net control deleted or renamed is no longer owed to anyone.
A revoked member is never sent one (its HELLO isn't answered, and a run passes it over); Leave and Start clear the
list. A zone owed while the list is full (64 members) isn't remembered: that member gets it at the next run. The list
is read again only after its last change is written (`owe_saving`), so a catch-up never works from a stale copy.

The zone is looked for by its name before each try: one the user deletes during a run ends it (the banner counts the
members reached), and one moved in the list is still the one sent, never what took its place. A net control demoted
during a run (another took over) ends it. Leaving the net ends it too; a member that leaves while the net control's
zone is being imported lets zone sharing's buffer go only once the import is done (the storage task reads it
meanwhile), and sends no answer for it.

The run waits its turn with the rest (one transmission and one awaited answer at a time, `quiet`): between a rekey
run's REKEYs, never during a ZEROIZE's or a LOCATE's wait. A run under radio silence sends nothing. One run at a time:
a second Send says "Still sending a zone".

### 47.5 Import on a member: the net's zone

The authority's ZONE is imported at once, as a storage job, while the user is told nothing but a banner after it:
"Net zone OPS" with "Updated, 12 channels" or "Added, 12 channels". The rules differ from a zone share's
(zone-share.md 5.3, 5.4) in four ways, the user's decision (2026-12-04):

| Rule | A share (5.3) | The net's zone |
|---|---|---|
| Which zone it updates | the same sender's same zone ID | the zone **of the same name** (whoever made it), else a new zone of that name |
| What becomes of the zone | the import's own channels replaced, the user's kept after them | **the net's copy wins**: the zone becomes exactly the record's channels. The earlier copy's channels no zone holds any more are deleted (5.4 says which they are: the zone still starting with them unchanged, else those identical to a channel of the new copy). Every other channel that was in it (the user's own, and a channel of the net's the user changed) is taken out of the zone, never deleted |
| Transmit | every channel receive only | **as sent**: a channel the net control can transmit on can transmit here, unless its transmit frequency is outside this radio's bands (then receive only) |
| Key PIN locked | channels of a kind left out (5.6) | **imported whole**: the net control is trusted with this radio's keys already, and its message is authenticated |

AES channels: a channel of the record on the sender's OTAR system (the net system octet, 47.2) comes in on this radio's
own OTAR system, its CKR as sent, so it uses the net's keys here. The sender carries that system as its identity alone
whatever its sharing level (no key, no secret ever goes: zone-share.md 4.1). A channel on any other system follows 5.5.

Bands, contacts, zones full, the undo on failure: as zone sharing's. The import list (`zs_import`, 5.4) remembers the
net's zone under a key of its own (`zone_import_key(0xFF000000 | net ID, FNV-1a of the name)`), so the next copy knows
which channels were its earlier copy's.

### 47.6 A zone the user is asked about

A group ZONE, or a backup net control's, opened and checked, becomes zone sharing's offer: its record is moved to the
start of the reassembly buffer and offered exactly as a share received in the clear (zone-share.md 5.2-5.6), "Zone from
<name>". So it imports receive only, as a share, and asks for the key PIN as a share does. With Accept zone shares Off
it is dropped. Only who could read it changes: a listener without the net's key can't.

### 47.7 Size and buffers

No second 1 KB buffer. Received segments are reassembled into zone sharing's buffer (`zone_share_borrow`), which a
ZONE holds until the engine has checked it and the import has run (an offer pending, or a plain transfer under way,
makes segments wait, `zs.rx_busy`). The record the net control sends is made on the RTOS heap for the moment it is
sealed and queued, as zone sharing's own sends are (zone-share.md 8). The owed list is read from the codeplug when
a HELLO is answered, never kept in RAM.

### 47.8 Mixed builds

A radio from before 47 drops every segment (47.2): its net control sees "owed" for it. The protocol version stays 4.

### 47.9 Tests and the bench

Host:

- `otarEngineTest` `test_net_zone_msg`: seal and open, another key, receiver or direction refused, a flipped bit
  anywhere and a length off by one refused with the buffer untouched, a reserved flag, the largest record; the
  segments reassembled by zone sharing's code in order, out of order, with a duplicate, one lost (never whole, the
  next transfer taken 30 s later), and what an older build makes of them.
- `test_net_zone_member`: the authority's zone imported and answered with the channels, the same zone again answered
  without a write, an import that fails answered "couldn't store", the storage busy; a tampered zone, a replay, a
  stranger, a member claiming the pair flag under the group key, another net, a removed radio: nothing; a backup net
  control's offered and answered ASKED; a member's group zone to the talkgroup and to one radio offered, its replay
  dropped, Accept zone shares Off, a key from outside the net, the next keyset's key.
- `test_net_zone_nc`: every member one at a time under each pair's keys (the revoked passed over), nothing else sent
  while an ACK is awaited, no answer tried 3 times then owed, the banner's counts, the owed list over a restart, the
  catch-up after a HELLO and the second zone owed right after, one member alone, the transport failing, a deleted zone
  owed no more, a refusal, Leave clearing the list. `test_net_zone_review` (what the code review found): two
  members owed the same zone and the first reached (the list saved, the zone not sent again), the list's save held by
  a busy storage (nothing read or sent until it is written), a zone moved then deleted during a run, a net control
  demoted during a run, a member leaving while an import runs. `test_net_zone_member_send`: the group key to the talkgroup and to
  one radio, busy, no talkgroup, no key, out of the net.
- `zoneImportNetTest` and `zoneImportNetModesTest` (zoneImportTest's own checks first): the zone by name, transmit as
  sent within the bands, the net's copy in place with the user's channel kept out of it, a channel the user changed
  kept, the earlier copy's deleted, nothing in band refused; the sender's OTAR system carried as its identity alone
  and put on the receiver's own, transmit kept.
- Fuzz (fuzz.h, seeded; `RFOUNDRY_FUZZ_ITERS` for longer runs, `make SANITIZE=1` for the memory checks):
  `test_net_zone_fuzz` sends the engine 600 mutated ZONEs (cut short, grown, bits flipped, noise), from net control 1
  under the pair keys and from a member under the group key, to this radio and to the talkgroup: none is imported or
  offered, zone sharing's buffer always comes back, and the real ones are taken after. `zoneImportNetTest`'s
  `test_net_fuzz` imports 400 mutated records (a sender holding the net's keys): a refusal writes nothing, a zone taken
  lists only channels that exist. Run clean under ASan and UBSan with 8,000 and 20,000 iterations.
- `zoneShareSvcNetTest` (zoneShareSvcTest's own first): the buffer held for a ZONE, plain shares and other ZONEs kept
  out meanwhile and let in after, each kept out by the other's transfer only until it is stale, a ZONE made the offer
  within the offers' rules.

Each check that guards a rule was tried with that rule's line taken out (mutation check, 47.10). Bench: 47.10.

### 47.10 Size and the bench

DM-32, Off Grid image, against feat/otar 73f98fd2c:

| | Before | After | Change |
|---|---|---|---|
| Flash | 747,616 | 756,076 | +8,460 |
| RAM (`.data` + `.bss`) | 173,872 | 174,084 | +212 |
| UI task stack free | 344 | 344 | 0 |
| Radio task stack free | 896 | 896 | 0 |

The RAM: the engine's state (`nz`, 132 B), the import's result (28 B), the transport's segment state (17 B), a few
flags. No buffer: the ZONE uses zone sharing's reassembly buffer, the record sent the RTOS heap (1 KB while sealed and
queued), the owed list the heap (at most 322 B while a run goes). Cycles: sealing or opening a full ZONE is about 130
AES-256 blocks (counter mode and the MAC) and two SHA-256 compressions, a few milliseconds on the UI task once per
member; a member's X25519 is the pair keys' as for any other message. Idle, the engine's two calls a tick are a few
compares.

Mutation check: 20 rules, each line taken out in turn; every one is caught by a test. The five review fixes (47.4)
were each taken out in turn as well, and each is caught by `test_net_zone_review`; a ZONE accepted without its MAC is
caught by the fuzz test too.

Bench, 2026-12-04, four DM-32 handhelds on net 0E95 (net control 1 4678512; members 4674719, 4674131, 4675810;
a fourth roster member off the bench), all on `rfoundry_dm32_codec_all_netzone_d8b85600b.bin` (all of feat/otar to
c4f7a39ac and this, local branch bench/net-zone-xp), keyset 40 / key 116 at the start:

- **Every member.** A new zone of 3 channels, sent from the net control: "3 of 4" in about 20 s; each member showed
  it with the same 3 channels, nothing asked. The member off the bench was tried three times and the run ended.
- **Changed and sent again** (a channel added, then sent while the hourly rekey's changeover was pending): each
  member's zone of that name went to 4 channels, no second copy. Then a channel taken out: the members took the
  3-channel zone (the whole zone replaces theirs).
- **Catch-up.** One member moved off the net channel ("Off the net channel" shown) missed the 3-channel send; back
  on the channel and restarted, it had the 3-channel zone within a minute of its HELLO, nothing pressed.
- **A member's send.** A member's 1-channel zone to the net: the net control and both other members were offered it
  ("Zone from 4674719"), nothing taken until a user chose; Import took it (with zone sharing's own note that its P25
  trunked channel has no system there), Reject left nothing.
- The rekey's changeover to keyset 41 / key 117 went through on all four during the test.

## 48. GPS net time: a member's wrong clock set right (as built, 2026-12-04)

The user's goal: a radio whose clock is wrong is put right by itself from the net control's GPS, and never from a time
someone typed in. It matters most for radios without GPS. Before, a member took the net's TIME only when it had no
clock at all, so a radio with a wrong hand-set or board clock stayed wrong. Key check-in (44) and key expiry go by the
clock and trust only GPS or the net's time, so on a radio without GPS they never worked.

| What | As built |
|---|---|
| Sent only from GPS | A net control sends TIME only while its clock source is GPS (`gps_clock`; `time_out` reads the source with the time). From a clock set by hand, its board's clock or a net time: no TIME, and Send the time says "No GPS time to send" |
| The mark | TIME grows by one octet to 23: flags, bit 0 from GPS (`OTAR_TIME_GPS`). The other bits are sent 0 and not read. An older net control's 22-octet TIME is still taken, with no flags (as NETCHAN's 43 octets, 44). An older member drops the 23-octet one, so every radio of a net needs this build to be set by the net |
| Taken | From a net control on the roster, not revoked, with a fresh message number (7.4). The engine hands a marked TIME to the radio task as `RADIO_OTAR_GPS_TIME`. Without its own GPS time the radio takes it over a time set by hand, its board's clock or an earlier net time, with no limit to the move: a clock set to the wrong day or year is set right. A radio with GPS time keeps its own. Unmarked: `RADIO_OTAR_TIME`, as before (7.4) |
| Kept | Written to the board's backed clock (`hal_rtc.h`) and marked trusted (`settings_t.otar_rtc`), as GPS does: when it corrected another source, when it moved the net time more than 2 s, or every 6 hours. After a restart the radio starts from that clock (source "RTC") until the net's next TIME |
| Trusted | The clock source is "net" (`UTC_SRC_NET`). The HELLO's clock flag (bit 3, 38) already counts it, so a member set by the net can prove a changeover, say "Key check failed" (44) and go by key expiry |
| When | No new button. After every HELLO the net control answers whose clock flag is clear (no clock, a time set by hand, the board's clock; before, only "no clock"), twice 20 s apart; at the start of every rekey by the clocks, to every member but one on its own GPS (48.1); and Net > Send the time. A member whose clock is GPS or the net's gets none with its answers |
| Seen | The debug link's `otar.clock_src` (0 none, 1 GPS, 2 by hand, 3 board's clock, 4 the net) |

**The 48-hour limit.** Kept for the unmarked TIME (an older net control's). Lifted for the GPS-marked one, the user's
decision (2026-12-04): the net control is on the roster and not revoked, the message is under the pair's keys with a
fresh number, and its time is from GPS, so it may move a member's clock by any amount. A member whose clock is a day
or a year off is set right by one TIME.

**Cost.** Per member with a clock that isn't GPS or the net's: two 23-octet TIMEs after each answered HELLO (about
1 s on air each). Nothing for a member with GPS or the net's time. Flash: a few dozen octets, no switch.

**Not covered.** A member's clock drifts between rekeys; the TIME at each rekey by the clocks puts it right. A net
control without GPS sends no time, so a net with no GPS anywhere goes by hand-set clocks as before. Not checked on
air.

Tests: `otarCryptoTest` (the flags octet; an older net control's 22 octets taken with no flags; no other length).
`otarEngineTest`: `test_gps_time_member` (a marked TIME handed on as GPS time, a replay not; unmarked in both lengths
as before; from a member or a revoked net control, nothing) and the net control's part of `test_missed_changeover`
(the time with the answer marked from GPS, sent to a member with a hand-set clock, none to one whose clock is GPS or
the net's; a net control whose clock is set by hand, its board's or the net's sends none, after a HELLO or by Send the
time). `radioCoreTest`: a hand-set clock an hour slow and a year fast, and a board's clock three days off, set right
and written to the board's clock; the same time again not written; the older TIME still held to 48 hours; a radio
with GPS time keeps it; a board without a backed clock takes the time all the same.

### 48.1 No TIME at a rekey to a member on GPS (as built, 2026-12-05)

A member whose clock is its own GPS drops every TIME (it keeps its own, above). Yet the net control sent one to every
member at the start of every rekey by the clocks: on the 4-member bench, 4 sends an hour for nothing, about 35,000 a
year at the hourly rekey that is the goal. Now it leaves those out, and never on a guess.

| What | As built |
|---|---|
| The member says it | Its HELLO sets bit 4 (`OTAR_HELLO_GPS`) while its clock source is GPS, beside bit 3 (GPS or the net's) |
| The net control remembers | The members whose last HELLO answered set bit 4, in RAM: up to 16 (`gps_ids`, 64 B). A HELLO without it takes the member off. Past 16, and after the net control's restart, the rest get TIME as before. Leaving the net forgets them |
| The rekey's TIME | Left out for those members (`tm_send` when started by `auto_time`). Send the time by hand still goes to every member. The net's policy with Send GPS time off sends none, as before (58.2) |
| Its REKEY says so | Bit 4 (`OTAR_RK_NO_TIME`) with bit 0, while this radio's clock is GPS and the policy sends time, to a member it holds GPS |
| A member that isn't on GPS after all | Its clock set by hand since its HELLO, that HELLO's successor lost, or an old HELLO played back to the net control: a REKEY flagged no TIME, with the key taken (stored or held), makes it say HELLO 20 s later (once its ACK has gone) with bit 5 (`OTAR_HELLO_TIME`), asked until answered. The net control sends the time with that answer (twice, 20 s apart). So a changeover never lands on a clock the net control only believed |
| GPS lost | A HELLO from a member it held GPS that no longer says so gets the time with its answer, even with bit 3 set (a net time): its rekeys go with TIME again from then |
| Older radios | A member from before never sets bit 4, so it always gets TIME. A net control from before never flags a REKEY, so a member never asks. Bits a build doesn't know are sent 0 and not read (7) |

Cost: per rekey, one TIME fewer per member on GPS (23 octets, about 1 s on air each). RAM 64 B for the list.

Tests: `otarEngineTest` `test_rekey_time_gps`: a member whose HELLO said GPS gets no TIME at a rekey by the clocks
and its REKEY is flagged, another member gets its TIME; Send the time by hand reaches both; the member's HELLO without
GPS gets the time and its next REKEY is no longer flagged; a HELLO asking gets the time. As a member: a flagged REKEY
with the clock on GPS, nothing more said; with the clock set by hand, a HELLO asking for the time once the ACK has
gone, asked no more once answered. The HELLO at start of `test_member` carries bit 4.

## 49. Intruder alert (as built, 2026-12-04)

Commercial systems tell a dispatcher when a radio that has no business on a secure talkgroup is heard there. A net
control now does the same on its own radio: a call to the net's talkgroup, on the net's channel, is looked at once it
is 1.5 s in (a late entry's privacy option and PI come in later), and the net control is told when it is

| Why | Banner (amber, held until Back) |
|---|---|
| From a DMR ID not on the roster | "Unknown radio on net", its contact or DMR ID database name and its DMR ID: "... not on roster" |
| From a member the roster marks revoked | "Revoked radio on net", its name: "... revoked" |
| From a member, in the clear (no privacy option, no PI) | "Clear call on net", its name: "... not encrypted" |

| What | As built |
|---|---|
| Who | A net control (rank 1-4) in the net and not removed. A member isn't told |
| Where | The net's talkgroup is the channel's group contact (`target_id`) while the radio is on the net's channel (`ui_svc_net_on_chan`; a net with no channel set: anywhere). Another talkgroup, a private call, this radio's own: nothing |
| How often | Once per call; the same radio for the same reason not again for 10 minutes (4 radios remembered) |
| Cost | `iw_tick` once per UI tick: a few compares; a roster walk (flash reads) once per call heard. RAM 40 B. Flash +632 B. UI stack: none on the deepest path (`iw_tick` and `iw_judge` not inlined) |
| Code | `core/ui/ui_svc_otar_watch.c` (part of `ui_svc_otar.c`), `UI_EV_NET_INTRUDER`, the banner in `ui_app_events_net.h` |

Tests: `test_intruder` in `otarEngineTest` (`otarEngineTest_watch.h`): a stranger said once it is 1.5 s in, once per
call, not again within 10 minutes and again after; a member's encrypted call not said, its clear call said; a revoked
member said; another talkgroup, a private call, this radio's own call, a private channel contact and a member radio:
nothing.

Bench, 2026-12-04, image `rfoundry_dm32_codec_all_secnet_iw1.bin` on all four DM-32s: member 4674719 (named AHT) on
the net's channel encrypted: net control 4678512 heard it, nothing said. The same member from its VFO on 464.500 CC1
TS1 TG 42001 with no key: "Clear call on net / AHT: not encrypted" in about 2 s; again a minute later: nothing (10
minutes). A stranger and a revoked radio take the same path to the roster's answer; not tried on air (no radio off the
roster on the bench).

## 50. Net log (as built, 2026-12-04)

A record of what this radio did in its net and what was done to it, as a commercial key management facility keeps an
audit trail. Tools > Net > Net log, on every radio in a net or once in one: newest first, what happened and with
whom (a member's name, else its DMR ID), and when, as a date and time in UTC like the radio's other clock screens: `12/11/2026 17:11`, or `12/11 17:11`
where the row has less room, or only the time today or the date before.

| Entry | When |
|---|---|
| Net started, Joined the net, Left the net | Start, a join's key fill, Leave |
| Rekey sent | A rekey run started (by hand or the schedule) |
| Key N | The radio changed over to key N (every radio: the active key it holds moved) |
| Revoked, Silent revoke, Zeroize, Sanitize, Sanitize the net, Silenced / Unsilenced, Rank set, Took over from, Approved | A net control's action, when it is taken (the screen's OK) |
| Zeroized by, Sanitized by, Silenced / Unsilenced (": no" when refused) | A member: the command from that net control, after its MAC and number check |
| Keys expired | Key expiry (46) erased the net's keys |
| Alert | An intruder alert (49) |

| What | As built |
|---|---|
| Kept | Fork codeplug record 0x7E01: 32 entries of 10 octets (UTC seconds, 0 without a clock; kind; DMR ID; argument), the oldest goes. Over a restart; Sanitize erases it with the codeplug |
| Written | At once (a storage job), but for the hourly rekey's two entries (Rekey sent, Key N): those wait in RAM until six are waiting or 10 minutes, about one write an hour (36). On the bench a silence on and off kept for the 10 minutes was lost to a restart: every other entry is saved at once since |
| Screen | The record copied to the heap on opening (322 B), freed 10 s after the screen last read it (and when an entry comes) |
| Cost | Flash +1,980 B, RAM +88 B; UI stack unchanged |
| Code | `core/ui/ui_svc_otar_log.c` (`nl_add` at each place above, `nl_tick`), the screen in `ui_menus_net.c`, Keys row 7 in `ui_menus_keys.c` |

Not on the Net screen: any row added there moved the rows its flows (and a user's thumb) count on, as Leave or Accept;
the Keys menu's rows are fixed and 7 is new.

Tests: `test_net_log` (`otarEngineTest_watch.h`): a revoke saved at once; a silence saved at once; a rekey kept in RAM,
shown, saved 10 minutes later; a changeover; 40 alerts keep the newest 32, newest first. uiSim's gallery `net_log`
(every kind, the longest names) on every display: no layout problem.

Bench, 2026-12-04, all four DM-32s: net control 4678512's alert for a clear call from 4674719 (49) still there after a
restart; net control silenced 4674131 and lifted it: both on net control ("Silenced 4674131", "Unsilenced") and on
4674131 ("... 4678512"), both still there after restarting the two radios at once.

## 51. Two-person rule (as built, 2026-12-05)

The actions that can't be undone need a second net control's yes, as commercial key management asks two people for
its most destructive operations: **Sanitize** of one radio (its keys, channels and settings), **Sanitize the net** and
**Zeroize the net**. Zeroize of one radio (its keys) stays one person's: a lost radio is zeroized at once, and a key
fill brings it back.

| Step | As built |
|---|---|
| Asked | The action taken (its Hold OK) while the roster lists another net control, not revoked: nothing is sent to the radio(s); CONSENT (type 21: the action, the radio's DMR ID or 0 for the net) goes to the best-ranked other net control under the pair's keys. "Asking the other NC to agree" |
| Held | The other net control answers ACK HELD at once (it has the question); the asker stops trying (3 tries, 30 s each, until then) and waits 2 minutes for its user. The same question again (a try whose HELD was lost) is HELD again, not asked twice |
| Asked there | Banner "NC asks to agree / Sanitize NAME: Net screen" (held); the Net screen's last rows Agree and Refuse (after a take over's, before a rekey run's). Agree: "NC N asks: Sanitize NAME. Can't be undone. Agree?" and Hold OK; Refuse: OK |
| Answer | ACK STORED (yes) or REFUSED, echoing the question's number. "Agreed by N / Do it again within 2 min", "Refused by N / Nothing was sent", or after the 2 minutes "No answer from N / Nothing was sent", each held until Back |
| Yes | Kept 2 minutes, for that action on that radio, used once: the same action taken again goes as before this rule (its own Hold OK) |
| One net control | A net with no other net control: the rule can't apply, the action goes as before |
| Who may ask | A net control of a better rank than the one asked (a backup asks nobody: it can't sanitize the net, and only a better rank wipes a net control) |
| Logged | Net log (50): Asked, Agreed by, Refused by, No answer; on the other: Asked by, I agreed, I refused |
| Cost | Flash +2,608 B, RAM +48 B; UI stack unchanged |
| Code | `core/ui/ui_svc_otar_tp.c` (`tp_gate` in `ui_svc_net_wipe` and `ui_svc_net_wipe_net`, `tp_step`, `tp_ack`, `tp_on_consent`), CONSENT in `otar_msg.c`, the rows in `ui_menus_net.c`, the banners in `ui_app_events_net.h` |

Tests: `test_two_person` (`otarEngineTest_watch.h`): keys-only Zeroize at once; Sanitize asks (action, member), one
question at a time; a yes lets the same Sanitize go once, not another member's; a no; an answer to an older question
not taken; three tries then no answer; HELD stops the tries and an answer 100 s later is taken, none within 2 minutes
is no answer; a yes unused for 2 minutes goes; Sanitize the net asks; one net control goes at once; the other: asked,
HELD at once, a second try HELD again and not asked twice, Agree and Refuse echo the latest try, a replay isn't asked,
a question unanswered for 2 minutes goes, a worse-ranked net control's question isn't taken. uiSim's gallery
`net_tp_ask`, `net_tp_yes`: no layout problem.

Bench, 2026-12-05, all four DM-32s, member 4674719 made net control 2 for the test: net control 4678512 Sanitize of
4675810: "NC asks to agree" on 4674719 within seconds, nothing sent to 4675810. The first build tried three times in
90 s and gave up while the question was being read (its net log: Asked, No answer; the other's: Asked by three times,
I refused after): HELD added. On the next build: Refuse gave "Refused by 4674719 / Nothing was sent"; asked again,
Agree (Hold OK) gave "Agreed by 4674719 / Do it again within 2 min", left unused; 4675810 kept its keys and channel.
4674719 was made a member again.

## 52. Stun and revive (as built, 2026-12-05)

A net control makes a missing radio unusable without erasing it, as commercial radios' stun (radio inhibit) does: the
radio looks dead to whoever holds it, keeps its keys and settings, still hears its net, and is brought back by a
revive when it is found. Zeroize and Sanitize stay the answer for a radio that won't be found.

| What | As built |
|---|---|
| Message | SILENCE (7.11) with on 2: stun. Off (0) is the revive, and also ends a net control's silence. The answer STUNNED (ACK result 17) is the stun's; SPEAKING the revive's. A radio from before reads 2 as a bad message and drops it |
| Taken | As SILENCE: from a net control on the roster ranked above, not revoked, fresh; Remote silence on (in a net always). STUNNED goes out first, then the radio is stunned (as silence waits for its SILENT). A radio already silent can't answer: stunned at once |
| Stunned | (Changed in 65.4: no radio silence any more, data still goes, so it can be found.) Radio silence on; every transmission refused (the radio settings' `tx_inhibit`, from `otar_sil` bit 2 `SETTINGS_OSIL_STUN`: PTT, data, OTAR answers); the speaker closed (`stunned`, radio_sm's audio decision: the DM-32's knob volume can't be set by the firmware); the screen black and every key dead (ui_app). Kept over a restart (the settings' bit; the fork's record keeps its 232 bytes) |
| Revive | SILENCE off: the bit cleared, the radio's settings reloaded, silence off, SPEAKING answered |
| Net control | Member screen row 10 (0) **Stun**, its value On / Off / On? as Radio silence's. OK asks "Stun it? Dark and silent until revived. Up/Down: revive" or "Revive it? Its voice and screen back. Up/Down: stun", Hold OK sends: the net control may have restarted since its stun and not know it (found on the bench: it offered Stun to a stunned radio). Key expiry moved to row 11 |
| Logged | Net log (50): "Stun", "Revive" on the net control; "Stunned by", "Stunned", "Revived" on the radio |
| Cost | Flash +844 B, RAM 0 (a bool in the radio settings fills padding); UI stack unchanged |
| Code | `core/ui/ui_svc_otar_stun.c`, `on_silence` in `ui_svc_otar.c`, `radio_sm.c` (two lines), `ui_app.c` (two lines), the row in `ui_menus_net.c` |

Tests: `test_stun` (`otarEngineTest_watch.h`): stun answered STUNNED, then stunned, silent and the radio's settings
reloaded; revive answered SPEAKING and everything back; a worse rank's stun refused; the net control sends on 2, takes
STUNNED as on and sends 0 to revive. uiFlowTest: the question, Down to revive, each sent.

Bench, 2026-12-05, all four DM-32s: net control 4678512 stunned 4675810 (Stun: On): its screen black; reflashed and
restarted, still black, `silence=1`, `set.tx_inhibit=1`, a 2 s PTT from the debug link sent nothing, OK did nothing.
The first try, seconds after 4675810's own restart from a flash, went unanswered ("On?"); the next was taken. The
first build muted with the volume override, which the DM-32 can't do (`volume.src=none`): the speaker is closed in the
radio task since. Revived (Down, Hold OK): its screen back, `silence=0`, `tx_inhibit=0`, its keys answered, and a 1 s
PTT was heard by the net control.

## 53. Position tracking (as built, 2026-12-05)

Every member's position on its net control's radio every few minutes, encrypted, as commercial location services
(ETSI LIP, AVL) give a dispatcher; APRS sends positions in the clear for anyone to map.

| What | As built |
|---|---|
| Set | Tools > Keys > 8 **Positions**, row 1 **Tracking**: OK steps Off, 5, 15, 60 minutes, on a net control; kept in fork codeplug record 0x7E02 (1 octet) |
| Told | TRACK (type 22: the minutes, 0 stop) to each member in turn, under the pair's keys; each member's POSITION awaited (2 tries) before the next. A member whose HELLO the net control answers gets it again 20 s later: a member keeps it in RAM only and forgets it at a restart |
| A member | TRACK from a net control on the roster, fresh: POSITION at once (echoing it), then every N minutes by itself (echo 0), to that net control, under the pair's keys: OK with the fix, "no fix", or "refused" (Share location off). None while radio silence is on: one goes as it ends. Stopped by TRACK 0 and Leave |
| The net control | Each POSITION (a LOCATE's goes on to Locate as before) from a member on the roster, not revoked, with a fresh number: kept, the newest 12 members, 20 octets each (`trk_position`) |
| Shown | Positions, below Tracking: each member, its distance and direction from this radio and the fix's age ("4 m E 1m ago"), "no fix" and the answer's age, or "refused" |
| Air | One 35-octet POSITION per member per period (about 1 s on air each) |
| Cost | Flash +2,464 B, RAM +288 B; UI stack unchanged |
| Code | `core/ui/ui_svc_otar_trk.c` (`trk_step`, `on_track`, `trk_position`, `trk_hello`), TRACK in `otar_msg.c`, the screen in `ui_menus_net.c`, Keys row 8 |

Tests: `test_track` (`otarEngineTest_watch.h`): a member answers TRACK at once with its echo, then every 5 minutes with
echo 0, none under silence (one as it ends), none after TRACK 0; the net control sends TRACK, keeps the answer and a
later one by itself, and empties the table at Off. uiSim's gallery `net_positions` (a fix with range, no fix,
refused): no layout problem.

Bench, 2026-12-05 22:15-22:22 UTC, all four DM-32s side by side: net control 4678512 set Tracking 5 min; within 90 s
Positions showed 4675810 "4 m E 1m ago", 4674131 "6 m SE 58s ago", 4674719 "7 m SE 54s ago" (the two absent members:
none). Six minutes later each showed "1m ago" with its new fix ("5 m SE", "4 m SE", "3 m S"): the updates by
themselves came. Set Off afterwards: the table emptied and every member told.

### 53.1 The area (geofence, as built 2026-12-05)

A circle around the net control's position: a member outside it says so at once, and erases the net's keys first
when the net control asked for that, as commercial geofencing alerts a dispatcher or locks a radio that left its
area.

| What | As built |
|---|---|
| Set | Positions, row 2 **Area**: OK steps Off, 1, 5, 25 km around this radio's position now (none without one: "No position here: GPS needed"); row 3 **Outside it**: Alert or Zeroize. Kept with tracking's minutes in 0x7E02 (12 octets) |
| Told | FENCE (type 23: center lat, lon, radius km, 1 erase the keys) to each member in turn, through tracking's run; a POSITION answers. A member whose HELLO is answered gets it again, after its TRACK |
| A member | Keeps the area in fork codeplug record 0x7E03 (15 octets: the net control, center, radius, erase), over a restart; Leave clears it. Every 30 s with a fix: past the radius twice in a row, it is outside: Zeroize erases the net's keys (as key expiry, 46), a POSITION OUTSIDE (result 3, with the fix) goes to that net control, and "Outside the area / Your net control is told" or "Net keys erased. Ask your NC" (held). Back inside 90 % of the radius: a POSITION OK, "Back in the area" |
| The net control | A POSITION OUTSIDE (by itself or answering): the member shown "OUT 5.6 km N 1m" in Positions, "NAME left the area" (held); back: "NAME back in the area" |
| Logged | Area set; Outside NAME; Back in NAME (both radios) |
| Cost | Flash +2,324 B, RAM +72 B; UI stack unchanged (a POSITION for the table is taken from the dispatch, not inside the LOCATE handler's frame, and the banner has its own: the first build took the UI task's free stack from 220 to 172 B) |

Tests: `test_fence` (`otarEngineTest_watch.h`): a member 5 km from the center of a 1 km area: one look not yet,
the second erases the keys, says so (OUTSIDE, echo 0) and the banner; back inside: OK and its banner; the net control
sends FENCE with its own position and shows the member OUTSIDE with its distance and the banner. otarCryptoTest:
POSITION OUTSIDE with its fix; result 4 refused.

Bench, 2026-12-05 22:40-22:46 UTC: net control 4678512 set Area 1 km, Outside it Alert; members answered. 4674131's
position set to fixed 5.6 km north from the debug link (`aprs set pos_src fixed`): within 75 s "Outside the area /
Your net control is told" on it, "4674131 left the area" on the net control, Positions "OUT 5.6 km N". Its own GPS
again (Auto, no fixed position, as before): Positions "2 m N" and the logs' "Back in 4674131". Area set Off after.
Zeroize outside is host-tested only.

## 54. Secure emergency and the duress PIN (as built, 2026-12-05)

The DMR emergency alarm is a CSBK in the clear: anyone hears who is in trouble, and anyone can send one. In a net
the emergency key now also tells the net control under the pair's keys, with where the radio is, and keeps telling
it until it answers; and a duress PIN raises a silent alarm, as commercial radios' covert emergency does.

| What | As built |
|---|---|
| Sent | The emergency key held (on, or its cancel) in a net, beside the clear alarm (which still goes): EMERGENCY (type 24: flags silent 1, cancel 2, fix 4; lat, lon) to the authority, every 10 s until its ACK, at most 30 tries (5 minutes); under radio silence too (its user started it) |
| Answered | The member: "Net control has your emergency" (not for a silent alarm or a cancel) |
| The net control | EMERGENCY from a member on the roster, not revoked, with a fresh number: ACK STORED; "EMERGENCY NAME" with where it is from here ("2 m W"), held, beep and vibrate; "SILENT ALARM NAME" for the duress PIN's; "Emergency over: NAME" for the cancel. The same member's same alarm within 2 minutes (its next tries, an ACK lost) is answered, not said again; a replay neither |
| Duress PIN | Settings > Privacy > Key PIN (once one is set): **Duress PIN** (Off; OK sets one, typed twice, never the key PIN itself; held OK removes it) and **On duress** Alert or Zeroize. Typed at the key PIN's prompt it opens as the PIN does, counts no wrong try, and sends the silent alarm; Zeroize also erases the net's keys quietly (as key expiry, 46), not a wipe that would restart the radio. Nothing on that radio shows it, and its net log gets nothing. Kept in fork codeplug record 0x7E04 (salt, its hash as the key PIN's, flags) |
| Logged | The net control: "EMERGENCY NAME", "Silent alarm NAME", "Emerg. over NAME" |
| Cost | Flash +2,632 B, RAM +56 B; UI stack unchanged |
| Code | `core/ui/ui_svc_otar_em.c`, EMERGENCY in `otar_msg.c`, the key's hook in `ui_app.c`, the duress PIN in `ui_svc_keypin.c` and `ui_menus_keypin.c` |

Tests: `test_emergency` (`otarEngineTest_watch.h`): the member sends with its fix, again 10 s later, stops at the
ACK and says so; its cancel; the duress PIN's silent one erases the keys and says nothing; the net control answers,
says it once with the distance, answers a next try without saying it, ignores a replay, says the cancel and the silent
alarm. uiSim's gallery `key_pin_duress`, `key_pin_duress_new`: no layout problem.

Bench, 2026-12-05 23:00-23:10 UTC, all four DM-32s: 4674719's emergency key held (debug link `key emergency --long`):
net control 4678512 showed the radio's own red EMERGENCY screen (the clear alarm, which covers a banner) and its net log
"EMERGENCY 4674719" (the encrypted one taken); held again: "Emerg. over 4674719". On 4674131, key PIN 1234 and duress
PIN 5678 set; Tools > Keys asked the PIN, 5678 opened the Keys menu with nothing shown, and the net control said
"SILENT ALARM 4674131 / 2 m W". The duress PIN and the key PIN were removed afterwards. Zeroize on duress is
host-tested only.

## 55. Remote listen (as built, 2026-12-05)

A net control hears what is around a member for a few seconds, as commercial radios' remote monitor (ambience
listening) does, for an operator who can't talk: hurt, held, or hiding. As locating and remote zeroize, it is the
net's to decide (40): a member doesn't turn it off.

| What | As built |
|---|---|
| Asked | Member screen row 11 **Listen** (after Stun; the rows counted from the end stay where they were): "Listen 30 s? It transmits to you. Up/Down" (10, 30, 60 s), Hold OK. LISTEN (type 25: the seconds) under the pair's keys, 2 tries, its ACK awaited; the row says asking, on air, refused, no answer |
| A member | LISTEN from a net control on the roster (a net control: one ranked above it), fresh: ACK STORED, then a private call to that net control on the net's channel, encrypted as the channel is, for those seconds: the talk target set to the net control and PTT through the input task as the debug link keys it (radio_req_ptt alone never keyed the radio on the bench), in overs of at most 10 s, 0.3 s apart; then the talk target cleared. Refused under radio silence (no answer goes) and while stunned |
| Seen | The transmission shows on the member's radio as any other: the DM-32's TX light and the strip's TX can't be hidden, so this is not covert |
| Logged | The net control: "Listened to NAME" |
| Cost | Flash +1,704 B, RAM +40 B; UI stack unchanged |
| Code | `core/ui/ui_svc_otar_listen.c`, LISTEN in `otar_msg.c`, the row in `ui_menus_net.c` |

Tests: `test_listen` (`otarEngineTest_watch.h`): a member answers, keys a private call to its net control and lets it
go after the time; under radio silence nothing; from a member nothing; the net control sends LISTEN, takes the ACK as
on air, refuses a second while asking and 61 s. uiFlowTest: the question (30 s), Up to 60 s, sent.

Bench, 2026-12-05 23:28 UTC: the first build keyed with radio_req_ptt and 4674719 never transmitted (its talk target
was set); keyed through the input task: net control 4678512 asked 30 s, received from 23:28:50 to 23:29:15 a private
call 4674719 to 4678512, encrypted (`call.encrypted=1`, `last.to_us=1`); the row "on air"; 4674719's talk target back
to TG 42001 after.

## 56. Key pair rotation (as built, 2026-12-05)

A member's X25519 key pair was made once, at its join. Every REKEY to it is wrapped under pair keys from that key pair,
so whoever records the air for a year and then captures the radio could unwrap every hourly key it was sent, and with
them every recorded call. P25 changes its key-encryption keys on a schedule ("change UKEK"); here each member changes
its key pair, and erases the old private key, so a radio captured later opens only what was sent since its last change.

| What | As built |
|---|---|
| When | Every 24 h of running (from the start), and Tools > Keys > 9 **New key pair** on a member. Without a full randomness pool it waits: the receiver's noise is gathered (as a rekey's key is), then it starts ("Gathering randomness first") |
| Asked | The new key pair made in RAM; KEYPAIR (type 26: the new public key) to the authority under the old key pair's pair keys, 3 tries |
| The authority | KEYPAIR from a member on the roster, not revoked, its MAC under the old pair keys, a fresh number, a key not the one it has: ACK STORED under the old keys, then the member's entry takes the new public key and goes to the net as a rank does (put_and_tell): the backup net controls work out their pair keys from it, and members' rosters show the new fingerprint. Busy (a rekey run, a roster write): no answer, the member tries again |
| Changed over | On the ACK: the new private key into the settings, the old key pair's copies in the settings ring scrubbed (OTAR_NET_SCRUB, as at Leave), every key worked out from the old one forgotten (eng_scrub). No answer: the old key pair stays, tried again an hour later; "Net control didn't answer" when asked |
| Not covered | A net control's own key pair: it changes at a new net (Start) as before. A capture of a net control still opens what it sent; a member's capture no longer opens the past |
| Logged | "New key pair NAME" on both |
| Cost | Flash +1,908 B, RAM +88 B; UI stack unchanged |
| Code | `core/ui/ui_svc_otar_kp.c`, KEYPAIR in `otar_msg.c`, Keys row 9 |

Tests: `test_keypair` (`otarEngineTest_watch.h`): an empty pool waits and starts when it fills; KEYPAIR under the old
keys; the settings' private key changes only at the ACK, to the one whose public key was sent; the next message is
under the new pair keys and not the old; unanswered, the key pair stays and it says so; the authority answers under
the old keys, stores the new public key, and drops a replay.

### 56.1 The fork's codeplug records and the names

The names (45) take one fork record per roster slot, 0x7E00-0x7E3F. The net zones' owed list (47.4) was at 0x7E00, and
the net log (50), tracking (53), the area (53.1) and the duress PIN (54) at 0x7E01-0x7E04: a name in those slots was
overwritten (on the bench KR4KOS M, AHT and TAG 2 were lost from the net control's roster), and the slots stayed
taken. Then key names (key-check.md 6) took 0x7E40-0x7E5F, where these had been moved first. They are at
0x7E60-0x7E64 since, and once after each start a storage job removes from 0x7E00-0x7E3F every record that isn't a
member name (3-13 octets, a DMR ID, name characters) and from 0x7E40-0x7E44 every record that isn't a key name (5-14
octets, name characters after the 4-octet slot): `otar_names_clean`. The three names were given again on the bench.
Test: `test_names_clean`. The next fork record: 0x7E65.

Bench, 2026-12-05, all four DM-32s: 4674131's fingerprint ABF693 on its Net screen and on the net control's roster.
Keys > 9: the first build refused ("Randomness pool not full yet"); the next gathered randomness first, then within a
minute 4674131 showed AEFE90, the net control's roster and member 4674719's roster AEFE90 too; the net control's
Locate of 4674131 answered under the new pair keys ("4 m NW - 13s ago").
## 57. Get status: a member's battery and state, asked by the net control (as built, 2026-12-04)

A net control asks one roster member how it is: Net > Members > OK on a radio > **Get status**, the last row (one Up
from the first, so the digits of the rows above stay where they were). It works as Get location (7.7): one question
at a time, under the pair's keys, the answer encrypted, the result on a screen of its own.

### 57.1 The messages

STATUS_Q (type 27, 18 octets, no body) goes under the pair's MAC key. The member answers STATUS (type 28, 52 octets):
the question's message number (echo, 4 octets), then 30 octets, all encrypted (7.6):

| Octets | Field | Meaning |
|---|---|---|
| 0 | flags | 0x01 a next keyset is held; 0x02 Allow locating On; 0x04 Allow wiping On; 0x08 a position now (octets 27-29 hold); 0x10 the clock is set (octet 27 holds); 0x20 the battery trend holds (octet 4); 0x40 the build had local changes. A bit a build doesn't know is ignored |
| 1-2 | battery | its average voltage, mV; 0 not known |
| 3 | percent | 0-100, 0xFF not known. Over 100 otherwise: the STATUS is refused whole |
| 4 | trend | the battery's change over the last 5 minutes, signed, 10 mV steps (57.2) |
| 5-8 | last PTT | seconds since the user last transmitted; 0xFFFFFFFF not since the radio was switched on. The radio's own data (an ACK, a beacon, this answer) doesn't count |
| 9-12 | last heard | seconds since the radio last received (squelch open or a call played). The question is a reception too: one that ended under 5 s ago is taken for it, and the reception before it is said (found on the bench, 2026-12-05) |
| 13 | signal | the question as heard, dBm (signed); 0 not known |
| 14-17 | on for | seconds since the radio was switched on |
| 18-21 | build | the commit's first 8 hex digits as a number; 0 not known |
| 22-25 | keyset | the active keyset, 0 none |
| 26 | key | its key ID |
| 27 | sources | low 4 bits the clock's (`UTC_SRC_*`), high 4 bits the position's (`POSITION_SRC_*`: GPS, host, fixed) |
| 28-29 | fix age | seconds, at most 65535 |

The position itself is never in it: only whether there is one and how old (Get location says where). So a member's
**Allow locating** doesn't cover Get status, and the member answers with it Off (the user's decision, 2026-12-04; in a
net the net decides, 40). The STATUS carries the switch's state.

### 57.2 Charging: a guess from the voltage

The DM-32UV can't see a charger. Its USB-C socket and its charging cradle are the battery pack's, and the pack charges
itself through its own circuit (hardware-dm32.md 3.11). The radio body has no charge pin or charger signal: it sees
only the battery's voltage (ADC channel C, 3.7). So the member sends the voltage's trend and the net control guesses,
and says it guesses ("Charging?"):

| Trend over 5 minutes | Shown |
|---|---|
| not known (the radio has watched for less than 5 minutes, or transmitted all that time) | not yet |
| +30 mV or more | likely |
| -30 mV or less | no |
| between, the battery at 95% or more | can't tell (a charger may hold a full pack there) |
| between | no sign |

The member samples its battery once a minute, never while it transmits nor in the 30 s after a transmission ends
(the load pulls the voltage down: a sample then would read as a fall). The trend is the newest sample less the
oldest of the last six; with the newest older than 3 minutes (transmitting all the time) there is none. The "Last 5
min" row shows the number ("+60 mV").

### 57.3 Checks and limits

As LOCATE (7.7): the member answers only a net control on its roster, not revoked, under the pair's keys, of its net,
with a fresh message number (7.6); a question played back gets at most the rate-limited "old message number". It
answers one net control at most once every 10 s (4 net controls kept, apart from LOCATE's, so a Get location just
before doesn't hold up a Get status). Under radio silence it doesn't answer at all, and doesn't spend the 10 s on a
question it didn't answer. The net control takes a STATUS only from the member it asked, echoing its last try; it
tries 3 times 20 s apart, then shows "no answer". A radio from before Get status drops types 27 and 28 unread
(`otar_peek`), so asking it ends in "no answer". The protocol version stays 4.

### 57.4 On the net control

The member screen's last row, "Get status", shows the battery percent of the last answer, "asking" or "no answer".
The result screen: the member's name and "answered 40s ago", then a row per fact: Battery ("78% 8.04 V"), Charging?,
Last 5 min, Last PTT ("5m ago", "not since on"), Last heard, Signal ("-87 dBm"), On for ("2h 14m"), Keyset/key
("41 / 117"), Next key (held, none), Clock (GPS, net control, its own (RTC), set by hand, not set), GPS ("fix 12s
ago", "host fix", "fixed position", "no fix"), Allow locating, Allow wiping, Build ("2eb59142", "+" with local
changes). OK on that screen asks again; Back returns to the Get status row. Not built: Status all over the roster
(the user's choice, 2026-12-04), and the channel the member is on.

### 57.5 Code and tests

`core/otar/otar_msg.c` (the two types, `otar_status_pack`/`unpack`, `otar_build_id`), `core/ui/ui_svc_otar_status.c`
(the engine's half, included at the end of `ui_svc_otar.c` with one-line hooks: dispatch, quiet, the "old message
number", a failed send, the join's reset, a member added again, the tick), `core/ui/ui_menus_net.c` (the row and the
screen `net-mstat`).

Tests: `otarEngineTest` (`otarEngineTest_status.h`): the message round trip, a percent over 100 refused, the body
encrypted; the member answers its net control with every field; a replay, a second question within 10 s, a member
saying it is a net control, a radio off the roster, a bad MAC, another net, a revoked net control and radio silence get
nothing; Allow locating Off still answered; the radio's own transmissions aren't PTT; the trend rising, falling, not
sampled in a transmission's dip, none without a battery reading; the net control's 3 tries, its "no answer", a STATUS
from another radio or echoing another number or under the wrong keys not taken, a replay changing nothing, the "old
message number" path, revoked not asked. Mutation-checked: 12 of 13 changes to the checks fail a test; the one that
doesn't, the member's net number check, can't be told apart (the dispatch drops another net's message first).
`uiFlowTest`: the row, asking, the answer, each row, a rising and a falling battery, no answer, Still asking, OK asks
again, Back. `uiSim --layout`: the screen answered, scrolled to its end, and asking, on every display.

### 57.6 Bench (2026-12-05, 4:17-4:20 PM CST)

All four bench radios on bench/status-securenet 52a6e5d2f (secure-net plus this). Net control COM60 (4678512) asked
AHT (COM64, 4674719), 4674131 (COM68) and TAG 2 (COM56, 4675810): each answered in about 4 s on the first try.
Battery 8.31, 8.39 and 8.44 V at 100% (the radios' own debug link read 8,309, 8,399 and 8,452 mV), "Charging?" can't
tell (all on chargers, full), keyset 59 / key 136 on all as the debug link said, clock GPS, GPS fix now, Allow locating
and wiping On, build 52a6e5d2, Last PTT "not since on" (no PTT in 8 hours). Signal -41 dBm on all three (the radios
are a few feet apart; idle noise reads about -100 dBm). Found: "Last heard 0s ago" on all three, the question itself;
fixed as above, not yet on air. Not seen on air: "no answer" from an older build (all four run this one; host test),
the rise of a battery on a charger from below full, the 10 s limit.

## 58. The Net menu, Net policy and the net PIN (as built, 2026-12-05)

The Net screen had grown into one flat list of 20 rows on a net control, standing settings beside one-off actions.
The owner's layout (2026-12-05) splits it by what a row is: actions one press away, standing net-wide rules behind a
PIN.

### 58.1 Where things are

**Tools.** Net is its own tool, digit 0, the row after 9 (the rows without a digit come after it). Keys takes its place
and its 0 in a build without Net, and keeps the key handling done by hand: 1 Receive a key, 2 Send a key, 3 Receive
group key, 4 Generate a key. Rekey, Net, Net log (50), Positions (53) and New key pair (56) left it (the owner's decision 2026-12-05 for the
last three, which came while this was built).

**Tools > Net, not in a net:** 1 Start a net, 2 Join a net, 3 This radio, 4 Net log. Start a net makes the key pair
and the net ID as before (6), then asks for the net PIN (58.3), typed twice. This radio keeps OTAR on a radio in no
net (phase 1: keys loaded by hand, a changeover by the clock).

**Tools > Net, a net control** (the body: the net, this radio's rank, the key in use, the next rekey):

| Row | What |
|---|---|
| 1 Roster ▸ | Add to roster first, then every member (name, NC rank, revoked; its fingerprint). OK on a member opens its page |
| 2 Roll call | Every member's keys, in turn (30.2) |
| 3 Rekey ▸ | 1 Rekey now, 2 Rekey status, 3 Change over now; while a rekey runs, 4 Move changeover and 5 Cancel rekey |
| 4 Send ▸ | 1 Send roster, 2 Send the time, 3 Send a zone (47.1) |
| 5 Move net | The AES channels on the net's keys (7.13) |
| 6 Policy ▸ | The net's standing rules (58.2) |
| 7 This radio ▸ | This radio's keysets: key in use, next key, Change over now, Set the clock (UTC) (8; was Tools > Keys > Rekey) |
| 8 Take over | On a backup net control (10). On the senior net control it says "No higher net control to take over from". Hand over (the senior net control giving its seniority to a backup on purpose) is a later task |
| 9 Leave the net | As before |
| Net log, Positions | With no digit, after Leave: Up from the first row reaches them (50, 53) |
| Agree, Refuse | While another net control asks this one to agree to an action that can't be undone (51): the last rows, as they come and go by themselves |

**A member's page** (Roster ▸ a member, net controls only): 1 Name, 2 Role (member, NC 2-4), 3 Key expiry, 4 Approve
keys (46), 5 Locate, 6 Silence, 7 Zeroize, 8 Remove from roster, 9 Key inventory, 0 Sanitize, then with no digit
Silent revoke, Stun (52), Listen (55), Send a zone (47.1) and Get status (57, the last row: one Up from the first). A
build without key expiry (`CONFIG_OTAR_EXPIRY` off) has no rows 3 and 4, and the rows from Locate move up two. Name is
Edit name (45), Role is Rank, Remove from roster is Revoke; the questions and answers are those of 29. This radio's own
page has Name alone, on the senior net control.

**Tools > Net, a member:** 1 Roster (view only), 2 Request rekey, 3 Net policy (view only: 58.2), 4 This radio ▸,
5 Leave the net, 6 Send a zone (47.1), 7 Net log. The rows Remote zeroize, Remote locate, Remote silence and Net
channel left the Net screen for Net policy. A member's This radio has New key pair (56) after Set the clock.

**A take over** (10) is no longer two rows. When one arrives the radio shows it at once on a screen of its own
(`net-takeover`): "NC 2 says NC 1 is lost. Take over? NC 1 is revoked for good". OK held accepts, Back refuses. Keys
pressed in its first second do nothing, so a press meant for the screen under it answers nothing. It stays until
answered; a radio busy in key fill, a wipe or a PIN screen shows it after.

**The rule.** Policy holds standing rules for the whole net. What is urgent stays one press away without the PIN, even
when it reaches every radio: Move net, Rekey now, Change over now, Send, and Locate, Silence and Zeroize of one radio
(the owner's decision 2026-12-05: a lost radio's zeroize is not slowed by a PIN).

### 58.2 Policy

| Row | Rule | Reaches the members |
|---|---|---|
| 1 Net channel | The channel on view becomes the net's (7.8) | NETCHAN, as before |
| 2 Rekey every | The schedule (9, 44) | NETCHAN, as before |
| 3 Changeover | When a rekey started by hand changes over, and where Move changeover moves it: in 5 min (the default), in 1 h, 6 h, 24 h, or by hand. Was Net's Changeover delay, set back to 5 min each time Net opened | POLICY (below): for a backup that takes over |
| 4 Remote zeroize | Whether a net control may zeroize or sanitize one radio (7.5, 7.10). Off, Sanitize the net is refused too: its messages are the same (40.2) | POLICY |
| 5 Remote silence | Whether a net control may turn one radio's radio silence on and off (7.11) | POLICY |
| 6 Remote locate | Whether a net control may ask where one radio is (7.7) or track it (53); Get status says it (57) | POLICY |
| 7 Send GPS time | Whether the net control sends its GPS time by itself: after a HELLO it answers and at a rekey by the clocks (48). Send ▸ Send the time sends it either way | POLICY |
| 8 Change PIN | The old PIN, then the new one twice | the new PIN's hash, to the backup net controls (58.3) |
| 9 Sanitize the net | As 40.2, after the PIN asked again | |
| 0 Lone worker | Own (each radio's own setting, the default), or 5, 10, 15, 30 or 60 min for every radio of the net (58.6) | POLICY |
| Survival mode | No digit: Own (the default), On, or Low batt, on at each radio's low battery warning (58.6) | POLICY |
| Remote stun | No digit, the last row (after Net data, 60): whether a net control may stun one radio (52, 65.5). Turned off, a radio stunned now is revived | POLICY |

Key expiry's default for a new member (46) is not a Policy row yet: POLICY carries its octet, sent 0 (off) and not
read.

The senior net control (the authority, 10) alone sets Policy, as it alone sets the net's channel: a member takes POLICY
from it only. A backup net control's Policy shows the rules and answers OK with "Only the senior net control". Any row
asks for the PIN first (58.3), once per visit to Policy: back on the Net screen, Policy locks again. Each choice is
asked with Up/Down and OK, as Rekey every is; a switch flips with OK.

**Remote zeroize, silence and locate.** Until now they were on in every net and fixed (40.1). Now the net decides them
through its policy: all on by default, and a net made by an older build is all on too (its radios hold no policy).
While a radio is in a net and not removed, its own switches are not used; the net's policy is, whether that is on or
off. A member's Net policy page shows the three as the net set them, dimmed, and OK says "Set by the net". Remote
silence turned off while a net control holds a radio silent makes that silence the user's: the net control could no
longer end it, so the user can.

**A member sees** Net policy: 1 Net channel, 2 Rekey every, 3 Remote zeroize, 4 Remote silence, 5 Remote locate,
6 Lone worker, 7 Survival mode. No
message is shown when the policy changes (the owner's decision 2026-12-05): a member looks there.

### 58.3 The net PIN

| What | As built |
|---|---|
| Digits | 8, exactly. Typed twice when set |
| Set | At Start a net (58.1); on a net started by an older build, the first time its senior net control opens Policy |
| Asked | To change any Policy row (once per visit), for Change PIN (the old PIN first) and for Sanitize the net (again, even when Policy is open) |
| Never asked | Zeroizing this radio (Settings > Privacy, the emergency wipe), Leave the net, every row outside Policy |
| Stored | Never the digits: a salt (4 random octets from the pool) and the first 16 octets of SHA-256("RFNP1" \| salt \| the 8 digits). No chip ID in it, unlike the key PIN's: the same hash serves the backups |
| Wrong | 5 tries free, then a wait before the next: 30 s, doubled at each wrong try, at most 15 minutes. The count is kept over a restart; the wait counts from the start then |
| Backups | Get the salt and the hash in POLICY, under their pair keys (the owner's decision 2026-12-05): a backup that takes over opens Policy with the same PIN. A member is never sent them, and a radio made a member drops its copy |
| Forgotten | Not recoverable. The net runs on (rekeys, roster, moves, every action outside Policy), but Policy and Sanitize the net stay locked until a new net is started |

The hash is not a defense against someone who reads the radio's flash: 10^8 PINs are tried in seconds. It keeps the
digits out of the flash and off the air. The guard is the wait between wrong tries on the radio.

### 58.4 POLICY (type 29)

The senior net control to one radio, individual, confirmed, under the pair's keys, the body encrypted (7.6). A build
before it drops type 29 unread: its net control counts "no answer", nothing else changes. The version stays 4.

| Octets of the body | Field |
|---|---|
| 0 | Flags: bit 0 no remote zeroize, bit 1 no remote silence, bit 2 no remote locate, bit 3 no GPS time sent; bits 4-7 sent 0 and not read |
| 1-2 | Changeover delay in minutes, 0 by hand |
| 3 | Bits 0-2 key expiry's default (46): 0 off; sent 0 and not read until it is a Policy row. Bits 3-5 lone worker, bits 6-7 survival mode (58.6) |
| 4-7 | To a net control only: the PIN's salt |
| 8-23 | ... the PIN's hash |

22 octets to a member, or to a net control while the net has no PIN; 42 to a net control with the PIN. The receiver
answers an ACK, CKR 0: STORED, or REFUSED from any sender but the authority. A changeover delay it doesn't know keeps
the one it has. A net control sent the 22-octet form drops its copy of the PIN; a member drops a PIN sent to it.

**When it is sent**, as the net's channel is (7.8, 44):

- to every radio at once when the senior net control changes a rule or the PIN: a run of its own, one radio at a
  time, each tried 3 times (taken between an open rekey run's REKEYs, as a revoke's run is: on an hourly net one is
  open most of the time);
- after the net's channel in every run of the whole roster (Send roster, a join's run);
- to a radio made a net control (Role), after its entry;
- after every HELLO the senior net control answers, once, its ACK not waited for: a member off the net's channel gets
  it at its next key check-in (44).

The Net screen counts it as it counts the channel: "Policy: sending, 2 sent, no answer 1".

### 58.5 Storage

One codeplug record, key 0x7E66 (the fork's keys, 45; 0x7E60-0x7E65 are taken on other branches), on every radio of
the net: format (1, now 1), flags (1), the changeover delay as an index (1: 0 5 min, 1 1 h, 2 6 h, 3 24 h, 4 by hand),
octet 3 as POLICY's (1: key expiry's default, lone worker, survival mode), PIN flags (1: bit 0 set, bits 4-7 the wrong tries), salt (4), hash (16): 25 octets. No record
is the default policy and no PIN. Not in the settings: the fork's settings record is full once key expiry is merged,
and a second page would cost every settings save. Written as a storage job, as the roster is; the wrong count is held
in RAM at once and saved after, so a power cut within the second after a wrong try may lose that try. Emptied with the
roster (`otar_roster_clear`: Leave, Start a net, Join a net, the keys-only wipe and ZEROIZE). A cable that reads the
codeplug reads it, as it reads the traffic keys when no key PIN locks them.

Seen on the debug link: `otar.pol_rec` (1 when the record is there), `otar.pol_flags`, `otar.pol_co`, `otar.pin_set`,
`otar.pin_wrong`; never the PIN or its hash.

Tests: `otarCryptoTest` (POLICY both lengths, a flag it doesn't know, any other length refused), `otarEngineTest`
`test_net_pin` (the hash, 8 digits only, right and wrong, the wait after 5 and its doubling, the count kept over a
restart, a net without a PIN, a new net and Leave clearing it), `test_policy` (a rule changed on net control 1 sent to
each member and the backup, the PIN to the backup alone, a member taking it from the authority only, the three
permissions following it, Send GPS time off sending no time after a HELLO, the policy after a HELLO's answer and in
Send roster, a backup made member dropping the PIN), `uiFlowTest` (every new screen by its name: `net-rekey`,
`net-send`, `net-policy`, `net-pin`, `net-takeover`; the PIN set at Start a net, asked once per visit, wrong and the
wait, Change PIN, Sanitize asking it again, an old net asked to set one, a backup's Policy read only, a member's Net
policy, the take over pop-up).

### 58.6 Lone worker and survival mode set by the net (as built, 2026-12-07)

Commercial fleets set lone worker and battery saving centrally; here the senior net control does, from Policy, for
every radio of the net. The rule is the net's (the owner's "the net decides", as for 58.2's three permissions): while
a radio is in the net and the net sets one, the radio can't change it.

| Part | As built |
|---|---|
| Rows | Policy: 0 Lone worker (Own, 5, 10, 15, 30, 60 min), and the last row, no digit, Survival mode (Own, On, Low batt). Added after Sanitize the net, so the rows before keep their digits. The values are short so the row names fit the DM-32's 240 pixels. Each asks as Changeover does: "Lone worker: 15 min? Up/Down changes it", "Survival mode: each radio's own? ...", and OK sets it and tells every radio |
| Own | The default, and a net made before this: each radio keeps its own Settings > Talk > Lone worker and Settings > Power > Survival mode. The net can't force either off: Own is the least it sets |
| On the radio | While it is in the net and not removed, a value the net sets is used in place of the radio's own (`ui_svc_net_lone`, `ui_svc_net_surv`, asked by `ui_svc_setting_get`). The Settings row shows the net's value, dimmed; OK says "Set by the net" and changes nothing. The radio's own value stays stored and is used again when the net sets Own, or the radio leaves or is removed |
| Who | Every radio of the net, net controls too |
| What follows | Each feature as before (lone-worker.md, survival-mode.md). Lone worker turned on by the net counts its minutes from then, not from the last key; survival mode turned on shows its toast and SAVE |
| A member sees | Net policy rows 6 and 7, read only ("Set by the net control") |
| On the air | POLICY's octet 3 (58.4): bits 3-5 lone worker (0 own, 1-5 the minutes in order), bits 6-7 survival mode (0 own, 1 on, 2 at low battery). Bits 0-2 stay key expiry's default. A code this build doesn't know (lone worker 6 or 7, survival 3) is the radio's own. POLICY keeps its lengths; a build before this stores the octet whole and sends it on as it got it (a backup net control on such a build that takes over keeps the choices), but doesn't act on them |
| Stored | The policy record's octet 3 (58.5), as sent |
| Cost | DM-32 standard image: flash +888 B (846,368 -> 847,256 B of 880 KB), RAM unchanged, 0 warnings. Off-grid image: flash +880 B (755,672 -> 756,552 B), RAM +8 B; every task's least free stack unchanged (UI 156 B) |

Tests: `otarEngineTest` `test_policy` (set and sent with the rules kept, this net control following them, an out of
range choice the radio's own) and `test_policy_member` (taken from the authority, the octet kept whole, unknown codes
and a removed radio the radio's own); `uiFlowTest` ("O lone worker ...", "O survival mode ...": the rows, the
questions, a backup refused, a member's view; "W lone worker set by the net ...", "V survival set by the net ...": the
net's minutes over the radio's own, the Settings rows read only, survival on and off from the net); `uiSim --layout`.

Bench, 2026-12-07 (build 4684bebc4 on all three; net 0E95 on AES TEST; net control 4678512 COM60, members 4674719
COM64 and 4674131 COM68; the net had no PIN, so Policy asked for one first: a throwaway bench PIN). Net control set
Lone worker 5 min: both members took it within about 2 min (two members off the bench counted "no answer 2"); a
member's Talk row showed 5 min (its own Off) and OK said "Set by the net". Left alone, all three asked "Are you OK?"
5 min after their last key, and COM68, untouched since before the policy came, 5 min after it came; answered, no
emergency. Unanswered the second time, COM68 sent its emergency and net control showed EMERGENCY 4674131 (cancelled
with the emergency key held). Survival mode On: net control dim with its GPS off at once, both members within 2
min (GPS off, SAVE, the screen dark after 10 s). Both set back to Own: survival off and the GPS back on all three
within about 1 min, COM68's Talk row Off again.

## 59. Fleet status: every member's battery, key and build (as built, 2026-12-06)

Get status (57) asks one member. A net control looking after a fleet wants them all at once: who is low on battery,
who holds the key, who was left on an old build. Net > **Fleet status** asks every member in turn.

| Part | What happens |
|---|---|
| Where | A net control's Net screen, the last row (no digit), after Positions. The digits 1-9 stay where they were; the rows reached with Up from the top move down one (Positions is Up twice, Net log three times) |
| What goes out | Get status's own STATUS_Q (57), one member at a time, every member on the roster but this radio and the revoked; each asked once before one that didn't answer is asked again, twice in all (each try is Get status's three, 20 s apart). Nothing new on the air: a member answers as it answers Get status, at most once per 10 s, never under radio silence |
| What shows | Fleet status: a row per member, its name and "78% key 161" (battery percent, active key ID; "no keys"), or "waiting", "asking...", "no answer". Above: "3 of 4 answered" (", asking" while it runs), and "1 on another build" when a member's build differs from this radio's (found on the bench: TAG 2's older build still had a bug the others' builds had fixed). OK on a row opens the member, where Get status shows the rest |
| Running | In the engine, as Check members (30.2): Back leaves it running, the row shows its progress, a finished run's answers stay until the row is chosen again. A Get status asked by hand meanwhile waits for the run's question in flight, then goes first |
| Memory | The table is on the heap, 24 octets a member, sized to the roster when the run starts (6 members: 147 octets), from the first run until the net is left. A member added during a run waits for the next one |
| Protocol | Nothing new: STATUS_Q and STATUS as 57. A member on a build from before Get status shows "no answer" |
| Cost | DM-32 standard image: flash +1,288 B, RAM +8 B (the table's pointer) |
| Code | `core/ui/ui_svc_otar_fleet.c` (the run, in the engine), the row and its screen in `ui_menus_net.c` (`net-fleet`) |

Tests: `uiFlowTest` (the last row, the screen with a member's battery and key and the count, OK opening the member;
the rows Up reaches moved by one), `uiSim --layout` (the screen at every display size), `otarEngineTest`'s
`test_fleet` (3,336 checks): nothing before the first run, the run refused while it runs, this radio left out, one
question at a time (Get status by hand busy meanwhile), a member's answer kept, a silent member asked 6 times (two runs
of Get status's three) and then no answer, the run done with its answers kept, a hand-asked question answered before a
new run asks, a member refused.

Bench, 2026-12-06 12:08-12:12 CST: net control COM60 (4678512) on the merged feat/otar build (2495c534), four members on
the air. Fleet status: TAG 2 (COM56, older build 52a6e5d2) "100% key 162", 4674131 (COM68) "57% key 162", AHT
(COM64) "100% key 162", KR4KOS M (COM65 4679701, a build from outside this tree, ae6e5fd8, without Get status) "no
answer" after its tries; above, "3 of 4 answered" and "1 on another build" (TAG 2). About 4 minutes in all, most of it
the silent member's six tries.

**Review fix (2026-12-06).** A Get status asked by hand during a run was answered, then replaced on its member's
screen a tick later by the run's next question. The run now waits a minute (`FL_HAND_MS`) after a question asked by
hand, answered or not, before asking again. `otarEngineTest test_fleet` checks the answer is still shown.

## 60. Net data on the repeater's other slot (as built, 2026-12-07)

On a repeater both timeslots come in on one frequency, 30 ms bursts in turn. A net whose radios talk on TS1 can carry
its own traffic (rekeys, roster, policy, status, positions) on TS2, and the other way round, so a rekey run never
holds up a voice call and a member hears net traffic while it listens to a call. The owner's rules (2026-12-06,
2026-12-07): a net policy the senior net control turns on or off, because some groups carry their own traffic on the
second slot; off by default; voice stays on the channel's slot; no new setting for the user; simplex unchanged.

| Part | What |
|---|---|
| Policy | Net > Policy > **Net data**: "Voice slot" (the default, as before) or "Other slot". POLICY's flags octet bit 4 (`OTAR_POL_DSLOT`), kept in the policy record's flags (58.5). A build before it drops the bit (bits 4-7 not read) |
| Turned on only when all can | Each member's HELLO says its build can (`OTAR_HELLO_DSLOT`, 0x40); the net control keeps that in the member's roster flags (`OTAR_M_DSLOT`, bit 7, its own, never sent). Other slot is refused with "2 members need a newer build" while a member on the roster (not revoked, not this radio) hasn't said so. A backup net control taking over checks the same before it sends a policy with the bit |
| Where it applies | A radio in a net (not removed) on a DMR repeater channel (duplex, not DMO). Simplex, a channel off the net, a radio in no net, zone share and IP over DMR outside the net: as before |
| Sending | With the policy on, every OTAR packet this radio starts (UDP port 4103 in the clear: runs, pushes, HELLOs, answers) goes out on the other slot. Key fill (port 4101: a radio joining isn't in the net yet), zone share, IP over DMR, texts and anything else stay on the voice slot. A link-layer answer (a confirmed packet's ACK or selective ACK) goes on the slot of the packet it answers. With the policy off, as before |
| Listening | A radio in the net (not removed) on a repeater channel takes data from both slots, the policy on or off, so a member that missed a change still hears the next message: the modem's slot lock is lifted (not a configuration change: a call in progress isn't touched); the other slot's voice and CSBKs are dropped as before; its data header is taken only when it is to this radio or to the channel's talkgroup (or a group it listens to), so another group's traffic on that slot is left alone. One packet is put together at a time: a burst from the other slot than the packet under way is left for its sender's retry |
| Clear channel | The check before a send (listen before talk) looks at the slot it sends on: the other slot's own activity is kept apart, and a call on the voice slot doesn't hold back data on the other |
| A member that missed the change | It listens on both slots in any case, so whatever slot the net control sends on reaches it; the policy follows every HELLO answer (58.4). A member on an older build never gets "Other slot": the net control refuses it first |
| How the radio is told | The Net service tells the radio task (`RADIO_OTAR_NET_SLOT`: listen, send) on a change and every 10 s. Not on a trunked system (its engine gives the slots), not as an SFR user, not in simplex |
| Transmitting itself | The DM-32 can't hear between its own bursts: what comes while it talks is caught by the sender's retries or the next check-in, as now |
| Protocol | HELLO flag 0x40 and POLICY flag 0x10, both ignored by older builds. Version stays 4 |
| Seen | Debug link `call.net_slot` (the other slot while listening there, else 0), `call.rx_ts_data` (data bursts taken from it), `data.rx_net_slot`, `data.rx_net_slot_dropped` (not to us, a CSBK, or the other slot's packet under way), `data.tx_net_slot` (lists sent there) |
| Tests | `otarEngineTest` (the HELLO flag noted and cleared, the count of members missing, the policy bit sent and taken, the radio told listen and send), `uiFlowTest` (the Policy row: default, refused, on, back, a member's view), `dmrCallTest test_net_slot` (the modem unlocked without a reconfigure, the other slot's data passed with its slot, its voice no call, its activity apart, a list on the slot it names, simplex nothing), `dmrDataServiceTest testNetSlot` (to us taken and ACKed on that slot, to another radio and a CSBK left, one packet at a time, OTAR's port sent there and key fill's not, a channel without it). Each new rule fails its test when taken out (13 changes tried) |
| Not done yet | Checked on air through a repeater that passes both slots (SNT TAC A: the bench note says it drops voice from the bench, so a nearer repeater may be needed) |

## 61. Relay: a member passes the net control's messages on (design, 2026-12-08)

The owner's case: on an hourly net, five radios on a mission are out of the net control's simplex range, but one
member is still in range of the net control and of all five. Today the five miss every rekey until they come back
(9, 44). With a relay the in-range member passes the net control's messages on to them and their answers back. The
messages are sealed end to end under the net control's and the end member's pair keys (5, 7, 7.6), so the relay
carries bytes it can neither read nor change: it never sees a key, and anything it alters fails the end's MAC.

### 61.1 What commercial systems do, and what we take

| Commercial | How an out-of-range radio gets its keys | Here |
|---|---|---|
| Trunked systems (P25, TETRA, MOTOTRBO trunking) | Through the network's sites; a radio out of coverage gets nothing, and the KMF keeps its update queued and sends it when the radio registers again | The net control's retries and the member's HELLO (9) are that queue. The relay adds a path, not a queue |
| Conventional repeater | The repeater repeats everything on its output, key management messages included | Already works (42, 60) |
| Vehicular repeaters (a mobile in the vehicle repeats for the portables near it) and TETRA's direct-mode repeater and gateway | A radio set up as a repeater relays *all* traffic, voice and data, in real time, on a second frequency or in a second timeslot. Needs a radio built for it (two receivers, or a duplexer) | Not possible on a one-receiver simplex handheld, and not needed for keys: key messages are short packets that can wait seconds |
| Key loading before a deployment (several crypto periods loaded by the KVL) | The radio leaves with the keys it will need | The proposed "mission mode" (61.10) |
| APRS digipeaters (amateur, not crypto) | Any station set up for it stores each packet and sends it again, one hop or a few | The model: store and send again, one message at a time, one hop |

So the relay is a **store-and-forward digipeater for the net's sealed messages only**: no voice, no real-time
repeating, no second receiver. Any member can be it, on the net's own channel, picked by the net control when it is
needed, and only while the net's policy allows it (61.6). Commercial systems trust the relay hardware (the vehicular
repeater sees the clear key messages' outer layer as any repeater does); here the relay is trusted with nothing.

### 61.2 CARRY (type 30): the end's message, unchanged, in a wrapper

```
'O' (1) | version 4 (1) | type 30 (1) | net ID (2) | flags (1) | ID (3) | the end's message, every octet unchanged (at most 72)
```

| Field | Meaning |
|---|---|
| Flags bit 0 | 0 **pass on**: to the relay, which sends it on. 1 **passed**: from the relay, to the end |
| Flags bit 1 | The end's message is a group message (CHANGEOVER only, 61.4): passed to the net's talkgroup |
| Flags bits 2-7 | Sent 0. A CARRY with any of them set is dropped (room for later, never read by this build) |
| ID | Pass on: the final destination (the end member, or the net control, or the talkgroup). Passed: the original sender |

The wrapper has no MAC and no message number of its own: it carries no secret and orders nothing the end hasn't
authenticated. The data layer's addresses fill in what the wrapper leaves out: a **pass on** comes from the original
sender (the data header's source), a **passed** goes to the final destination (the data header's destination). So
the end checks the inner message exactly as if it came straight from its sender: the MAC over the original sender's
and its own DMR ID (7), the message number against that sender's counter (7.6), every rule of its type. A message is
at most 72 + 9 = 81 octets in a CARRY; the transport sends the wrapper ahead of the message (as the UDP header is
sent today), so no OTAR buffer grows.

The relay checks only what it can see, and drops (counted, never answered) a CARRY that fails any of these:

- the wrapper: version 4, the net's ID, flags as above, a whole message inside whose header is version 4, the same
  net, and not itself a CARRY (one hop, 61.5);
- the ends: one end a net control on the relay's roster, the other a member on it (not revoked), or the talkgroup
  for a CHANGEOVER from a net control; the inner header's rank octet the same as the roster's rank of its sender. A
  member can't use a relay to reach another member;
- the relay itself: in the net, not removed, allowed by the policy (61.6), not under radio silence (61.7), on the
  net's channel;
- its pace: one message held at a time; a second while it is still sending is dropped (the sender tries again); at
  most 30 passed in any 10 minutes, and at most one per 2 s.

It then sends the same octets on as **passed**: individual and confirmed to a radio, or once, unconfirmed, to the
talkgroup. It keeps nothing afterwards. The relay's own data-layer ACK to the sender means only "the relay has it";
the end's ACK, sealed under the pair's keys and echoing the message number (7.2), is the only proof of delivery.

### 61.3 How the net control learns who needs a relay, and through whom

**Who needs one: the rekey run's "no answer".** A member that hasn't answered its REKEY after two direct tries (3
minutes into the run: tries at 0, 1 and 3 minutes, 9) is tried through a relay from its third try on, while the
policy allows relays. A member that answers directly never costs a relay anything.

**Through whom: tried, then remembered.** The net control keeps a small route table in RAM (8 entries: member, relay,
when it last worked). For a member that needs a relay it tries, one per try:

1. the relay that last worked for that member (within 2 hours);
2. a relay that worked for any member in the last 2 hours (the mission's in-range radio usually reaches all five);
3. the members that answered this run directly, most recent answer first.

A member answering through a relay (its ACK arrives as a **passed** CARRY) makes the route: from then on every
message to it goes that way at once, the next hour's REKEY on its first try. Two relayed tries in a row without an
answer drop the route; the member is tried directly again and then the next candidate. An authenticated message from
the member heard directly drops its route too: it is back in range.

The relay's ACK wait is longer than a direct one's: ACK_WAIT_MS (20 s) becomes 40 s for a relayed try (two legs each
way, each with its own data-layer ACK).

**Members reporting radios they heard (considered, not built first).** Every member could keep a table of the IDs it
heard lately on the net's channel and send it to the net control on request (a query and an answer, 2 new types).
That costs the same air time as one wasted relayed try (two packets) and more flash, and it can be wrong (heard a
voice call does not mean the data gets through; the other way round neither). A relayed try that comes back with the
end's sealed ACK is proof. With the candidates' order above, the mission case finds its relay on the third try of the
first run and keeps it. Reports come later only if the bench or a large net shows the trying is too slow.

**The member's side.** A member that takes a **passed** CARRY from a net control through relay R sends its answers
to that net control through R: its ACKs, POSITION, STATUS and the like, and its own HELLOs (at start, Ask for the key,
the key check-in of 44, coming back to the channel), for 2 hours after the last message that came through R. A message
from that net control heard directly ends it at once. A member whose HELLO goes unanswered twice directly tries its
last relay (if it had one in the last 24 hours) on the next try, and so on in turn. The net control learns the route
from a relayed HELLO too, and answers through the same relay.

### 61.4 What goes through a relay

Every individual message between a net control and a member: REKEY (a run's and the catch-up's), ACK, HELLO and its
answer, ROSTER, NETCHAN, MOVE, POLICY, TIME, INVENTORY, WITHDRAW, ZEROIZE, WIPE, SILENCE, LOCATE and POSITION,
STATUS_Q and STATUS, SAYHELLO, LEFT, KEYPAIR, TRACK, LISTEN, EMERGENCY and CONSENT. Once a route is known, the net
control's send path wraps whatever is going to that member; no message type is changed. ZONE (its ZSEG segments, 47)
does not: it is longer than a CARRY holds and tens of packets long.

CHANGEOVER is a group message. At the changeover, while any route is live, the net control also hands each relay in
use one copy as a **pass on** to the talkgroup (flags bit 1), and the relay sends it once to the talkgroup. A member
out of range without a clock changes over with the others; one with a clock changes over by it anyway.

### 61.5 One hop only

A **passed** CARRY is never passed on, and a CARRY inside a CARRY is dropped. Reasons: each hop doubles the air time;
more hops need routes between members (a mesh), which the net control can't check; and the owner's case is one hop.
A team farther out needs one member of the team in reach of the relay, or mission mode (61.10).

### 61.6 Who may relay: Net policy row

Net > Policy > **Relay**: "Any member" (the default), "Net controls" (only radios ranked as net controls relay), or
"Off" (no relaying: the net control never routes, a member never sends through a relay, a relay passes nothing on).
POLICY's flags octet bits 5-6 (0 any member, 1 net controls, 2 off; 3 read as off), kept in the policy record's flags
(58.5); a member's Net policy page shows it. The relay checks it, so a radio the net didn't allow drops every CARRY to
pass on even if a net control asked. A net made by an older build is "Any member", as its other remote rules are on.

Why "Any member" by default: a relay is picked by the net control only when a member can't be reached, it gains
nothing it doesn't already hold (it is a member: it holds the traffic key already), and the cost is a few seconds of
its transmitter an hour. "Off" is for a net that wants no radio to transmit for another.

### 61.7 Radio silence

A relay under radio silence passes nothing on (a CARRY to pass on is dropped and counted: it would transmit). The net
control doesn't pick a member it holds silent as a relay. A member it doesn't know is silent (its user's own silence)
just fails as a relay and the next candidate is tried. An end member under silence takes what comes through a relay
as it takes what comes directly, and answers nothing (27); the net control sees "no answer" as before.

### 61.8 Air time and battery at hourly rekeys

Per relayed member and rekey: the REKEY and its ACK each go twice (net control to relay, relay to member, and back):
about 4 packets instead of 2, about 6 s of channel time instead of 3 (44's measure of a HELLO and its answer). The
NETCHAN and POLICY that follow a HELLO's answer go twice too.

| Case | Channel time an hour |
|---|---|
| The owner's case: 5 members through one relay, routes known | About 30 s (5 x 6 s), under 1% of the hour |
| The first run that finds the route | Plus 2 wasted relayed tries at most per member the first time: about 1 more minute, once |
| The relay's own transmitter | About 10 packets of under a second each: 5-8 s an hour. At about 1.5 A on high power, about 3 mAh an hour, some 70 mAh a day: 3% of a 2,200 mAh battery |

The end members transmit no more than today (one ACK per REKEY), and less than the HELLO retries they send now when
nothing reaches them.

### 61.9 A relay that is revoked, captured or lying

| What the relay does | What happens | How the net control notices |
|---|---|---|
| Reads | Nothing to read: the body is encrypted under the pair's key and the TEK wrapped again under the UKEK (7.6) | - |
| Changes a message | The end's MAC fails; dropped in silence (7) | No answer through that relay: the route goes, the next candidate is tried |
| Forges | Impossible without the pair's keys. Its own CARRY wrapping a made-up message fails the MAC the same way | As above |
| Drops | The end gets nothing | No answer: after 2 relayed tries the route goes; Key status shows the member "no answer" as today |
| Delays | The message arrives late but still has to be the newest from its sender: a later try already taken makes it old (7.6). A late REKEY obeys every keyset rule (7.1); a late SILENCE or ZEROIZE is still the net control's own order | The ACK comes late or not at all; a late one is counted as for any try (42) |
| Replays | Old message number: not acted on (7.6). A replayed HELLO at the net control is held by its limits (9) | Nothing changes |
| Lies about whom it reaches | It can't claim anything: it is never asked. A route exists only after the end's sealed ACK came through it | - |
| Revoked | The net control never routes through a revoked member (it is out of the run, 7.5). A revoked radio that still passes on what it hears adds nothing and can change nothing; its own roster is the old one, but a net control won't send it anything | - |
| Captured, not yet revoked | It holds the traffic key like any member. As a relay it can only drop or delay | The answer to a captured member is the same as without relays: revoke it and rekey (7.5, 10); the route goes with the revoke |

A relay could hold back the rekey that is meant to shut it out, but only for the members that need it: they are the
members it was asked for, the run shows them "no answer", and the net control's user can see the route (61.11) and
move them to another relay by revoking it.

### 61.10 Fit with mission mode and the key check-in

**Mission mode** (proposed separately: future keysets loaded before a team leaves) covers a team with no path at all.
The relay covers a team with a path through one member. Both put keys in the same keysets (8): a key that comes
through a relay is a REKEY like any other, and a preloaded keyset is held the same way, so a member can have both: the
preloaded keys for the hours it is cut off, and a relayed REKEY that replaces one (a revoke during the mission makes
the preloaded keys unsafe; the relay is how the team gets the replacement while one member still reaches the net).

**Key check-in (44)** needs no change: a member off the net's channel goes there and sends its HELLO, and with a route
that HELLO goes through its relay. A relay is useful only while it is on the net's channel itself: a relay away on its
own check-in, or off the channel, passes nothing on, and the net control's tries go to the next candidate.

**Key expiry (46)** counts a relayed answer as contact: it is the same sealed answer.

### 61.11 Seen on the radio and the debug link

- Net control, Key status: a member reached through a relay shows "OK 7 via 4674719"; its member screen says "Reached
  via 4674719" (or "Relay tried: 4674719" while a try is out).
- Member, Net screen: "Key via 4674719" when its last key came through a relay.
- Debug link: `otar.rl_routes` (routes the net control holds), `otar.rl_passed`, `otar.rl_dropped` (by reason: policy,
  silence, roster, busy, pace, format), `otar.rl_via` (a member's relay to its net control, 0 none).

### 61.12 Storage, protocol and size

RAM only: the net control's route table (8 x 8 octets), a member's relay (8 octets), the relay's counters. No codeplug
record and no setting: a restart learns the routes again on its next run. The protocol version stays 4. A radio of an
older build drops a CARRY (an unknown type): as a relay it is tried once and passed over; as an end it can't be
relayed to. Flash is measured on every board (feature matrix); the DM-32 Full build has 1,828 octets free before this,
so the relay is `CONFIG_OTAR_RELAY`, on where it fits.

### 61.13 Tests

`otarEngineTest`: a CARRY taken and opened at the end (the inner MAC checked against the original sender; one byte
changed, dropped); the relay's checks one by one (policy off, net controls only, silence, revoked end, member to member,
a CARRY in a CARRY, rank mismatch, pace, busy); a rekey run that goes relayed from the third try, finds the route,
uses it at once the next run, drops it after two failed tries and when the member is heard directly; the member's
answers and HELLOs through its relay, and back to direct; a replayed and a delayed message through the relay; the
CHANGEOVER passed to the talkgroup. Each rule fails its test when taken out.

## 62. The net's names in the contact list (as built, 2026-12-08)

The user's ask (2026-12-08): each radio gets a callsign ("Charlie 5"), and every radio of the net shows it in place
of the DMR ID, as a global address list does: the net control sends the roster, each radio adds the names to its
contacts or updates the ones it has, so when the net control renames every station (for security, say) every radio
follows.

| | |
|---|---|
| What | Each member the senior net control named (45) becomes a private contact of its DMR ID and its name, on every radio of the net, the net control's included; not this radio's own entry. Calls, texts, the call log and every screen that names a contact show it, and it can be picked from Contacts for a private call or a text |
| A contact already there | A private contact of that DMR ID takes the net's name, in its slot, its timeslot kept: the net's name wins, as a global address list's. A talkgroup of the same number is never touched. None: one is added in the lowest free slot. A full list: the rest stay their DMR IDs |
| Named back to its DMR ID | The contact goes, if it still has the net's name. One the user renamed since is theirs and stays |
| Leave, Start a net, Join a net | The contacts that still have the net's names go with the names (before the roster is cleared); the user's own stay. A keys-only wipe (zeroize) keeps contacts, as it keeps names' contacts in the user's list; Sanitize erases the codeplug, contacts and all |
| When | A contact write makes the radio task read the codeplug again, so they are written once, not one per name: 15 s after the last name came (a join's or a run's names come 1.7 s apart), on a quiet radio (squelch closed), not on a key check-in, after the net's other storage jobs. Checked once 15 s after each start (a power cut before they were written). A contact already right isn't written: the hourly rekey writes none |
| Cost | DM-32 off-grid: flash +616 B, RAM unchanged, UI task stack 8 B less (140 B free), the rest unchanged |
| Code | `otar_names_contacts`, `otar_name_contact_drop`, `otar_names_contacts_drop` (otar_net.c), net_job 5 and the drops in jobs 1 and 2 (ui_svc_otar.c) |
| Tests | `otarEngineTest` `test_names_contacts`: none added before a name; added after the wait in the lowest free slot, private, the talkgroup untouched; nothing written when right; no contact for this radio's own name; a rename taken in its slot, not while receiving; the user's contact of that ID renamed, not doubled, its timeslot kept; named back removes it, but not one the user renamed; a full list and an unreadable one; Leave removes the net's and keeps the user's. Nine of ten deliberate faults are caught; the check-in guard isn't (the 15 s wait covers it in every case the test makes) |

## 63. An AT-D578UV in the net (bench, 2026-12-09)

The first radio other than a DM-32 in a net: an AT-D578UVIII (AT32 build, with the BT01 hand mic support) joined net
0E95 on 469.550 from net control 1, a DM-32. Its DMR ID came from Tools > Auto DMR ID (4679709; it had none).

| Step | Result |
|---|---|
| Key fill's exchange (6), the D578 on a DMR VFO on the net's frequency | The six-digit code matched on both every time |
| The D578 pressed OK first | Failed: its READY needs a link response, and the D578 heard none ("Couldn't send: check the channel"). Net control first: worked |
| The first join that got through | The D578 reset (out of heap in the net log's save, task start): a member on the D578, not on the net control's roster. Leave and join again set it right. Fixed: its heap is 23 KB with OTAR (was 21) |
| Net control's Send a zone > One member | Refused the D578 ("Not for this radio"). Fixed: the roster's first row on a net control is Add to roster, and the pick took the row for the member's index, so every other row sent the zone to the member below it |
| The zone sent (AES TEST) | The D578 took it; on its "AES 469.55" channel it manages the net's keys and caught up at once: keyset 166, key 243, the net's |

The D578's HELLO, ACKs and READY got their link response about one time in four: on one HELLO the net control
decoded 5 of its 7 transmissions and answered each, and the D578 heard none. Two causes:

- Power. The zone gave the D578 the channel at 45 W and the net control was at 8 W, a metre apart: the D578 heard
  the net control at -24 dBm, and both lost bursts (the first of each transmission garbled, blocks missing, the
  net control's packets sent again and again for one block). At 1 W and 500 mW, 9 packets each way, all ACKed.
- The D578's modem misses a lone response header after its own transmission, sent 120-300 ms after it: 4 ACKs heard
  for 8 packets at low power. Every response now goes with one preamble CSBK in front (`DMR_DATA_REPLY_PREAMBLES`,
  dmr-data.md 12.3): 9 of 9. Holding the response 100 ms longer did not help and was taken out.

## 64. Channel rotation (idea, parked; design, not built)

The owner's question (2026-12-08): could the net move itself from channel to channel on a schedule, so that someone
who finds it on one frequency and leaves a recorder there captures only a short piece? Parked by the owner the same
day as an idea: nothing below is built, and no task is open for it. This section keeps the design so it can be picked
up later.

**What it is worth.** A modest deterrent, not a strong one. Content is already protected by the net's keys (8);
rotation hides only where and when the net talks.

| Against | Rotation |
|---|---|
| A scanner or recorder left on one frequency | Helps: it hears one slot in N |
| Knowing where the net will be tomorrow | Helps: random order needs the key (64.2) |
| A wideband receiver (SDR) watching the band | Doesn't help: every transmission is seen on whatever channel it uses |
| Direction finding while a radio talks | Doesn't help |
| The net's own radios | Costs: a radio that misses a move is lost until it finds the net again (64.5) |

The frequencies in the set must be ones the net's operators are licensed to use.

### 64.1 Policy

One Policy row (58.2), **Channel rotation**, behind the net PIN, the senior net control alone, opens a screen of its
own (`net-rotate`):

| Row | Choices | Default |
|---|---|---|
| 1 Rotation | Off, On | Off |
| 2 Channels | A zone of this radio: its DMR AES channels on the net's key (CKR 1, as Move net's list, 7.13), 2 to 16 of them. Other channels in the zone are skipped and counted ("3 channels skipped: not on the net's key") | none: Rotation On is refused without 2 |
| 3 Order | As listed, Random | As listed |
| 4 Every | 15, 30 min, 1, 2, 4 h | 1 h |
| 5 Rally channel | One channel of the set, or the net's channel (7.8) | the net's channel |

15 minutes is the floor: shorter, and the time spent finding lost radios (64.5) outgrows the time on any channel. The
set's channels must reach every member with the same frequencies, color code and timeslot, as MOVE's (7.13): the
senior net control sends the zone first (Send a zone, 47.1), and Rotation On asks "Send the zone to every member
first?" when it hasn't been sent since it changed.

**On the air.** POLICY's flags octet bit 5 (rotation on; bits 5-7 are free, not read by older builds) and a new
message, **ROTSET** (type 30), the senior net control to one radio, individual, confirmed, under the pair's keys, as
POLICY: order and every (1), the rally channel's index (1, 0xFF the net's channel), count (1), then per channel
receive and transmit frequency (4 + 4), color code and timeslot (1): 3 + 9 * 16 = 147 octets at most. It goes where
POLICY goes (58.4), after it. A member matches each entry to a channel of its codeplug as MOVE does; it answers
MOVING when it holds all of them, NO_CHANNEL with the count it lacks, and its net control's Net screen counts those
("Rotation: 2 lack channels"). Rotation On is refused while a member on the roster lacks one, or hasn't said in its
HELLO that its build can rotate (a HELLO flag, as Net data's, 60).

**Stored** in a second codeplug record next to the policy's (58.5): the ROTSET body as received. Emptied with the
roster.

### 64.2 Where the net is now

Every radio works out the channel itself from the time; nothing is sent at each move.

- Time is cut into **slots** of the Every length, counted in UTC from the start of the rekey cycle (44): slot q runs
  from cycle start + q * every. A rotation slot never crosses a rekey: when the cycle is not a whole number of slots,
  the last slot is shorter.
- **As listed:** slot q of cycle c is on channel (c * slots per cycle + q) mod count.
- **Random:** the index is the first two octets of HMAC-SHA256(the active keyset's TEK, "RFROT1" | net ID | cycle start
  in UTC minutes | q), mod count. When it equals the slot before's, the next index is taken, so the net always moves.
- Without a rekey schedule, the cycle is the UTC day.

Using the active TEK means the order changes at every changeover, and a revoked radio loses it at the next changeover
with no extra message. A radio that lacks the new key at the changeover can't work out the next slots: it goes to the
rally channel (64.5), where it would be lost anyway, since it can't read the net.

### 64.3 Staying clear of key changes

The rekey's messages and the 44 check-ins need every radio in one place. So from the rekey minute until 10 minutes
after the changeover (**the key window**), the net stays on one channel: the channel of slot 0. Slots that fall in the
key window are folded into slot 0, not skipped: the order after it is unchanged. With an hourly rekey, a 5-minute
changeover and Every 15 min, the net is on slot 0's channel from :00 to :15, then moves at :15, :30 and :45.

The 44 check-in's "net's channel" becomes the channel of the current slot: a member away from the net and holding a
clock goes to where the net is now. The check-in comes inside the key window, so it always finds the net on slot 0's
channel.

A Move net (7.13) or a new Net channel turns rotation off and says so. The senior net control turns it on again from
Policy.

### 64.4 The move itself

- At a slot boundary, each radio that is on the net's current channel goes to the next one, as a MOVE does (the UI's
  move, a toast "Net moved to SAFE 3", no held banner: it happens every slot).
- It waits while it receives a call, while PTT is held, or while an OTAR message of its own is in flight, at most 60 s.
  After 60 s it moves anyway, ending the call it is in.
- A spread of up to 5 s by DMR ID, so the radios don't all retune in the same burst. Nobody transmits in the first 5 s
  of a slot except a call already going.
- A radio away from the net's channel (the user on another channel, scanning) is not moved. Its "Off the net channel"
  banner (35) names the current channel, and its check-in finds it (64.3).
- A radio without a clock from GPS or a net control's TIME (48) doesn't rotate. It goes to the rally channel and says
  "No clock: on the rally channel".

### 64.5 A radio that missed a move

A one-receiver handheld can't search for its net while it listens on a channel. The design keeps recovery simple:

| Case | What happens |
|---|---|
| Off or out of range during a move, clock still good | When it comes back it works out the current slot and goes there; its "back on the channel" HELLO (35) checks in |
| No clock | Rally channel. The senior net control (or a member it names) listens there once per slot, for 10 s after the move, and answers a HELLO with TIME and the net's channel: the radio rejoins the rotation |
| No new key after a changeover | Rally channel, as above; the answer to its HELLO gives it the catch-up key (35) |
| Clock wrong by more than 30 s | It arrives early or late. A HELLO not answered within 20 s of a move sends it to the rally channel |

The rally channel is one fixed, predictable place: someone watching it sees only the lost radios' HELLOs and their
answers, not the net's calls. The 10 s visit costs the net control its share of each slot; Rally channel "the net's
channel" puts it where the net already is between rotations.

### 64.6 What it doesn't cover

- **Repeaters.** A repeater stays on its own frequency. Rotation works in direct mode (DMO), or when every channel
  of the set is a repeater the net can use. Net data on the other slot (60) is unchanged.
- **Dual watch and scan** on the net's channel: rotation turns them off while the radio is on the net, and says so.
- **Zone sharing and IP over DMR** follow the radio's channel as now.
- **Air time.** None for the moves themselves; only the lost radios' HELLOs and the net control's rally visits.

### 64.7 Tests to come

- Host: a pure function from (time, schedule, set, TEK) to the channel index (`otar_rot_index`): the order, the key
  window folded into slot 0, the short last slot, a changeover changing the random order, no repeat of the slot
  before. ROTSET's build and parse in `otarCryptoTest`; the member's match and answer, Rotation On refused, and a
  revoked radio losing the order in `otarEngineTest`.
- `uiFlowTest`: `net-rotate` by its name, each row, Rotation On refused without channels and with a member lacking
  them, a member's read-only view, a move at a slot boundary, the wait during a call and its 60 s cap.
- HIL, opt-in: three radios on simplex, Every 15 min, each slot's channel read from a debug link key
  (`otar.rot_ch`, `otar.rot_slot`), one radio powered off over a move and finding the net again.

### 64.8 Size

About the Net policy work (58): one Policy screen, one message, one stored record, the slot function and the move
logic in the Net service. Estimated 2-3 KB of flash. Behind a switch of its own, `CONFIG_OTAR_ROTATE`, off by
default, so an image short of flash doesn't pay for it.

### 64.9 Open questions for the owner

1. The floor: 15 minutes, or longer to lose fewer radios?
2. Random order from the TEK (it changes at every changeover), or a separate seed sent in ROTSET (it survives a missed
   changeover, but a revoked radio keeps it until a new seed is sent)?
3. Who listens on the rally channel: the senior net control, or a member it names?
4. After a 60 s wait during a call, should the move end the call or skip that radio until the call ends?

## 65. Stun, revive and kill: names anyone knows, a stun you can still find, a kill for good (as built, 2026-12-14)

The owner's ask: the remote disable commands should be recognisable whatever radio the user came from, with the other
makers' names beside ours where they differ. Stun and revive are built (52); zeroize (7.5) and sanitize (7.10) are
built. What commercial systems have that we lack is a kill: a radio dead for good, not just erased. And a stunned
commercial radio still answers its system, so it can be found; ours doesn't.

### 65.1 What the makers call them

Stun, revive and kill checked against makers' manuals and dealer pages, 2026-12-13; the key-erase names are from
memory (the user guide prints them; worth a check against a maker's manual):

| Our word | What it does | Motorola MOTOTRBO | Motorola / L3Harris / Kenwood / Tait P25 | Kenwood NXDN, ETSI DMR Tier III, Tait | Low-cost DMR (TYT, Anytone, others) |
|---|---|---|---|---|---|
| **Stun** | Looks dead, keeps everything, undone over the air | Radio Disable (conventional, Capacity Plus); Stun (Capacity Max) | Radio Inhibit | Stun | Remote stun |
| **Revive** | Undoes a stun | Radio Enable; Revive | Radio Uninhibit | Revive | Remote revive (or activate) |
| **Kill** | Dead for good; only a shop (a PC) brings it back | Kill (Capacity Max: back to a repair depot) | (no single command: inhibit plus key erase) | Kill | Remote kill |
| **Zeroize** | Erases the keys only | Key erase | Key zeroize | Key erase | (none) |
| **Sanitize** | Erases everything: a factory reset | (none over the air) | (none over the air) | (none over the air) | (none) |

The trap: Motorola's "Radio Disable" is temporary, a stun. So "disable" never names our kill anywhere: a MOTOTRBO
user reading "disable" would expect to undo it. "Death" is no maker's word and isn't used. The kill gets a type of its
own (65.3), and we keep the military words for keys (zeroize, sanitize, 41).

Upstream's DMR Tier III trunking has its own Stun and Kill (user guide, DMR > Stun and kill): sent by a trunked
system, not by our net, and its kill stops DMR only. The radio's notices say which one it was: "Stunned by the
system" against "Stunned by net control".

### 65.2 Both names on the radio

Each action keeps one word on its row, as 12 and 41 require, and its other names show where there is room, never as
a second name for something else:

| Where | As built |
|---|---|
| A member's rows | `Stun (inhibit)` with its value On / Off / On?; `Kill (permanent)` right after it, no value. Zeroize and Sanitize keep their rows |
| The questions | "Stun (inhibit)? Dark, no PTT, still found. Up/Down: revive"; "Revive (uninhibit)? Voice and screen back. Up/Down: stun"; "Kill for good? Erased, dead until a PC reprograms it"; "Sanitize (factory wipe)? Keys, channels, settings". Zeroize's ("Zeroize its keys? It leaves the net") already says it. On the displays that show one line of a question (the DM-32's) the first words carry it |
| Toasts, net log, banners | The one word: "Stun sent", "Kill sent", "Killed"; the net log's "Kill" and "Kill from"; the two-person question "NC 4678512 asks: Kill 4674131" |
| Net policy | `Remote stun`, a row of its own (65.5). Remote zeroize decides kill too |
| User guide | [09-encrypted-nets.md](../user/09-encrypted-nets.md): the words table gains Stun and Kill and a "Coming from another radio?" table (65.1's, by maker), with the Radio Disable trap said; a member's table gains both rows; "A lost or stolen radio: stun, then kill" |

Not done: aliases in `docs/glossary.json`. It is upstream's file and has no OTAR term at all; fork entries there would
conflict at every weekly merge (the fork layout rule). The guide's table does the job for a reader of the fork.

`uiSim --layout`: 13,700 screens, 0 problems.

### 65.3 Kill

Threat: a radio confirmed stolen or captured. Sanitize (7.10) erases it, but leaves a working factory radio that the
holder can program and use. A kill erases it the same way and then leaves it dead.

| What | As built |
|---|---|
| Message | KILL, type 31 (30 is CARRY's, 61): the member's DMR ID (3), WIPE's body (`otar_kill_build`). A type of its own, as WIPE took one: a radio from before drops it unread and its net control sees "no answer", never a kill taken as something less |
| Taken | WIPE's path (`on_zeroize`, now told the type): from a net control on the roster that ranks above it, not revoked, fresh, Remote zeroize allowed by the net's policy. KILLED (ACK result 19) first, then the wipe; REFUSED otherwise |
| The mark | `SETTINGS_OSIL_KILLED` (settings `otar_sil` bit 3), set with the wipe's mark (`otar_wipe_pend` 2) and saved before KILLED goes, so a power cut leaves a radio that wipes and stays dead at its next start. The whole wipe keeps it through its return to the defaults (`zeroize.c`), and so does the keypad's Factory reset (`ui_svc_storage.c`) |
| Dead | Read as a stun by the radio task and the screen (`ui_svc_net_stunned`): the screen dark, every key dead, the speaker closed, the LEDs dark, no keying but data. A killed radio holds no key and no net, so nothing goes out |
| Undone by | A codeplug written from a PC (the CPS over USB, or over the network: `codeplug_written`): `app.c`'s `accept_sync` sees the codeplug dropped by a write and clears the mark, then the radio task reloads. A firmware update keeps it (the settings stay) |
| Net control | Member page, after Stun: `Kill (permanent)`. A held OK, and the two-person rule (51: CONSENT action 4, `OTAR_TP_KILL`) as Sanitize; a radio from before refuses the unknown action, and the asker sees "No answer / Nothing was sent". The page says "Kill: sending", "Kill: refused", "Kill: sent, unconfirmed", or "Killed". KILLED answers only a kill: a sanitize's WIPED or a kill's KILLED never closes the other. The member stays on the roster, as after a sanitize: it can join again only by key fill after a PC has reprogrammed it |
| Logged | "Kill NAME" on the net control; "Kill from NAME" on the member (erased with the rest by the wipe; kept when refused, ": no") |

What a kill does not do: this is open firmware, and anyone with the USB cable and the tools can reprogram or reflash
the radio. A kill protects the net's secrets (as sanitize does) and leaves a worthless radio to a thief who has no
PC tools; it doesn't brick the hardware. Commercial kills are much the same: a radio shop revives them. The user guide
says so in plain words, and advises: stun a missing radio and locate it; kill it once it won't be recovered (a killed
radio can't be found).

### 65.4 A stunned radio can still be found

MOTOTRBO's disabled radio and a Capacity Max stunned radio keep answering location and remote monitor. Ours turned
radio silence on (52), so it answered nothing: a stunned radio couldn't be found.

| What | As built |
|---|---|
| No silence | The stun, once its STUNNED has gone, sets the stun bit alone (`ui_svc_otar.c`): no radio silence. A stun taken under the holder's own silence is still taken at once and unanswered |
| What it refuses | Every keying but a DMR data burst: `tx_held_as`, `tx_check_as` and `key_tx_as` in `radio_sm.c` take a `data` flag, and only `data_send` and the data path's check (`data_deny_as`) pass it. PTT, VOX, FM, P25, APRS, the hotspot, a repeater role, a CW ID: refused as TX inhibit refuses them. A DMR emergency is refused too (`emergency_tick`: a stunned holder raises no alarm) |
| What it answers | Its net control's LOCATE (7.7), TRACK (53) and STATUS_Q (57), each under its own switch (the net's Remote locate), and the link-layer ACKs that carry them. LISTEN (55) stays refused while stunned, now answered REFUSED rather than nothing (its voice is a PTT, 65.8). It still takes REKEY, ZEROIZE, WIPE, KILL and the revive |
| Its own data | What the data service sends by itself (ARS registration, LRRP answers, the GPS reports a channel asks for) goes too, as Motorola's stunned radios keep sending location updates. The holder can send nothing: every key is dead |
| Unseen | The LEDs stay dark while stunned (`radio_sm.c` after `led_signals`), also while it answers; the screen stays dark |
| Fixed on the way | The stun was folded into the radio's TX inhibit, which `radio_to_settings` saves with the radio's settings: a save while stunned (a settings change from the debug link, a codeplug key's tone) kept TX inhibit on after the revive. And the stun was read only past `rs_stored`: a radio whose own radio settings were never saved (a killed one's are the defaults) wasn't stunned at all. The stun is now its own field, read first |

A member from before 65 keeps its stun as silence and answers nothing; its net control shows "no answer" as before.

Remote listen (55) on a stunned radio: refused, as 55 built it (its voice is a PTT through the input task, which the
stun's dead keys and refused keying both stop); the net control now sees "refused" rather than "no answer".
Commercial remote monitor works on a stunned radio; ours could follow (an open point, 65.8).

### 65.5 Policy

`Remote stun` is a Net policy row (58.2), the last one (after Net data, so every numbered row keeps its digit): the bit
`OTAR_POL_NO_STUN` (0x20 of POLICY's flags; a radio from before sends it 0 and doesn't read it, so stun stays allowed
there). Until now Remote silence decided stun too, and nobody could find it. On by default; when off, a stun is
refused, silence still works, and a radio stunned at that moment is revived as the POLICY arrives (no net control
could revive it any more). A revive is taken under Remote stun or Remote silence. A member's row is read only ("Set by
the net"); a radio outside a net keeps its Remote silence's answer for a stun, as before. Kill stays under Remote
zeroize.

### 65.6 Size and stack

Measured against feat/otar at 797c142cc, every board built with 0 warnings and no task over its stack:

| Board | Flash | RAM | UI task's stack free |
|---|---|---|---|
| DM-32 | 871,916 → 872,852 B (+936) | 180,288 B (0) | 312 B (unchanged) |
| D578 | 529,444 → 529,608 B (+164) | 97,328 B (0) | 96 B (unchanged) |
| D578 AT32 | 774,732 → 775,492 B (+760) | 128,864 B (0) | 136 B (unchanged) |
| DB25-D | 889,028 → 890,024 B (+996) | 181,880 B (0) | 228 B (unchanged) |
| MD-380 | 711,708 → 712,604 B (+896) | 114,616 → 114,608 B (−8) | 144 B (unchanged) |

Under the design's estimate (1.6-2.1 KB): KILL reuses WIPE's path whole, and the stun's change is a flag on the
transmit gates. No new switch: it rides `CONFIG_OTAR`, as stun does. The translation check (`tools/i18n.py --check`)
was already failing on feat/otar (catalogs out of date, 223 strings); 65 adds 8 English strings to it, shown in
English as every fork build is (fork-no-spanish).

### 65.7 Tests

- `otarEngineTest` (3,506 checks): `test_kill`: Remote zeroize off refused and nothing marked; on, KILLED then the
  whole wipe, the mark saved before it, dark; a net control not above refused; the net control sends KILL, shows it as
  a kill, takes KILLED as done, and a later sanitize isn't closed by a KILLED. `test_stun`: stunned and not silent, a
  LOCATE answered with its position while stunned; Remote stun off refuses a stun while silence is still taken. The
  two-person test: a kill asks the other net control. The policy test's unknown flag moved past Remote stun's bit.
- `radioCoreTest` (15,843 checks): `test_net_stun`: PTT refused, the LEDs dark on a call, a save of the radio's settings
  while stunned stores no TX inhibit, a killed record with default radio settings is stunned, a revive keys again.
- `uiFlowTest`: the rows with both names, the questions, Kill asked first, a press of OK not enough, a held OK sent and
  "Killed"; Remote stun's row (default on, turned off, a member's read only); the flows counting rows from the end
  moved by one.
- Each change was broken in turn and its test failed: the PTT gate, the stun read past `rs_stored`, the stun's silence
  back, the kill's mark left out.
- Not yet on the bench: the radios are in another session's net. To do: a DM-32 stunned, located while dark, killed,
  and brought back by a codeplug write from the CPS.

### 65.8 Open points

1. Remote listen on a stunned radio (65.4): commercial remote monitor works there; ours is refused.
2. "Kill the net" as a third choice of Sanitize the net (40.2): not built; a whole net lost at once is a sanitize.
3. A transmit-only stun (some makers offer one: the radio still listens): not built.
