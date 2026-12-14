<!-- SPDX-License-Identifier: MIT -->

# Encrypted Nets (OTAR)

Over-the-air rekeying (OTAR) keeps a group of radios on the same AES-256 key and changes that key over the air, with
no server and no computer in the field. One radio is the **net control**: it adds radios to the net, makes each new
key, sends it to every member and tells them when to switch. The other radios are **members**.

Status: this fork's test build, DM-32UV only. It is not reviewed or released by the RadioFoundry project. Checked on
four radios on the bench and through a UHF repeater from a radio about 45 minutes away. The design and every message
are in the [OTAR spec](../spec/otar.md).

What you need first:

- A DMR **AES channel with its key** on every radio ([DMR](09-dmr.md#privacy)). The net manages that channel's key. Make
  one with the Codeplug Editor, or on the radio with **Tools > Net > Key fill > Generate a key** on a DMR channel.
- A **clock** for changes at a set time: GPS, **Set the clock (UTC)** under **This radio**, or the net control's time.
  Without one, changes are made by hand. A net control with GPS sets every member's clock by itself: a member without
  GPS whose clock is wrong (set by hand to the wrong time, day or year) is set right when it next asks for the key or
  at the next rekey, and keeps that time through a restart. A net control without GPS sends no time.

The net is **Tools > Net**, the last row of Tools (key **0**). Keys loaded by hand (Receive a key, Send a key, Receive
group key, Generate a key) are its last row, **Net > Key fill**, in a net or not
([DMR](09-dmr.md#loading-a-key-from-another-radio)).

| Tools > Net | Rows |
|---|---|
| Not in a net | 1 Start a net, 2 Join a net, 3 This radio, 4 Net log, 5 Key fill |
| Net control | 1 Roster, 2 Roll call, 3 Rekey, 4 Send, 5 Move net, 6 Policy, 7 This radio, 8 Take over, 9 Leave the net, then Net log, Positions, Fleet status and Key fill (press **Up** from the first row) |
| Member | 1 Roster, 2 Request rekey, 3 Net policy, 4 This radio, 5 Leave the net, 6 Send a zone, 7 Net log, 8 Key fill |

**This radio** is the radio's own keys: the key in use, the next one and when it takes over, Turn on OTAR, Change over
now, Set the clock (UTC), and on a member New key pair.

The rule: **Policy** holds the net's standing rules and is guarded by an 8-digit **net PIN**. Anything urgent stays one
press away without the PIN: Move net, Rekey now, Change over now, Send, and Locate, Silence and Zeroize of one radio.

## Words used here

| Word | Meaning |
|---|---|
| Net control | A radio that runs the net. There can be up to four, ranked 1 to 4; rank 1 is the **senior net control** |
| Member | Any radio in the net that isn't a net control |
| Roster | The list of radios in the net, with each one's rank and fingerprint |
| Rekey | The net control makes a new key and sends it to every member, wrapped so only that radio can open it |
| Changeover | The moment the net switches to the new key. Until then everyone keeps talking on the old one |
| Net PIN | 8 digits that guard the net's Policy. Set when the net starts |
| Keyset | The number of the key change, so radios can tell which key is newer |
| Zeroize | Erase the keys only |
| Sanitize | Erase everything: keys, channels, contacts, settings (a factory reset) |
| Stun | Make a radio look dead until a net control revives it. Nothing is erased |
| Kill | Sanitize a radio, then leave it dead until it is reprogrammed from a PC |

**Coming from another radio?** Other makers use other words for the same things:

| Here | Motorola MOTOTRBO | P25 (Motorola, L3Harris, Kenwood, Tait) | Kenwood NXDN, DMR Tier III, Tait |
|---|---|---|---|
| Stun | Radio Disable (Stun on Capacity Max) | Radio Inhibit | Stun |
| Revive | Radio Enable (Revive on Capacity Max) | Radio Uninhibit | Revive |
| Kill | Kill (Capacity Max) | no single command | Kill |
| Zeroize | Key erase | Key zeroize | Key erase |

Careful with Motorola's **Radio Disable**: it is a stun, undone over the air. A kill here is never undone over the air.

## Starting a net

On the radio that will be the senior net control:

1. Go to the AES channel the net will use.
2. **Tools > Net > Start a net**, and press keys at random until it is done.
3. Type the **net PIN**, 8 digits, then **OK**; type it again, **OK**. Write it down somewhere safe: it can't be
   recovered (below).

The radio makes its own key pair and a net ID, and becomes net control 1 of a net of one. The Net screen shows "Net
A9DC: net control 1" and the radio's fingerprint, six characters that identify it.

Once the members are added, **Rekey > Rekey now**: if key updates aren't on yet it turns them on, on the AES channel
the radio is on, and gives every member a new key. Nothing has to be loaded or generated first.

While a radio is in a net, net control or member, **Turn off OTAR** isn't offered: the net keeps every radio's keys
in step, and **Leave the net** (or **Sanitize the net**) is how a net ends.

## Adding a radio to the net

Adding a radio is the one step that needs both people to check something: a six-digit code. After it, everything comes
over the air.

1. Put both radios on the **same channel**. Any DMR channel works, clear or AES: the exchange protects itself.
2. On the new radio: **Tools > Net > Join a net**. It says "Ready. This radio: 4675810".
3. On the net control: **Tools > Net > Roster > Add to roster**, type the new radio's DMR ID, **OK**.
4. Both screens show the **same six-digit code** and the other radio's DMR ID.

   <img src="../ux/screens/160x120i5/key_fill_compare.png" width="200" alt="The code to compare on both radios">

5. Compare the codes **over a path that isn't the radio**: look at the other screen, or read them on a phone call with
   a voice you know. A code read out on any radio channel proves nothing, because whoever is in the middle can answer
   on it. If they match, press **OK** on both radios; if not, press **Back**.
6. The new radio says "Key stored". About 20 seconds later it asks the net control for the net's key, gets it and
   switches to it.

The order of steps 2 and 3 doesn't matter. On a simplex channel the radios use their lowest power for the exchange.

A radio with nothing set up (new, or wiped by **Sanitize**) can join too, on a plain DMR channel or the VFO: it saves an
AES channel named `NET` and the net's number (for example `NET 0E95`) on the same frequencies, says "Net channel
saved", goes to it and takes the net's key there. The channel it joined on is left as it was.

If the net control says "The other radio isn't joining: pick Net > Join a net on it", the new radio was on **Receive a
key**, which takes no join: start again with **Join a net**.

**Through a repeater:** it works, but keep the radios apart (another room or farther): next to each other, the
repeater's output drowns the receiving radio. From a car, a handheld inside the car may need a few tries; hold it near
a window or stop.

## Rekeying

On a net control, **Tools > Net > Rekey**:

| Row | What it does |
|---|---|
| Rekey now | Makes a new key from the radio's own randomness and sends it to every member, one at a time. It takes over at the Policy's **Changeover** (5 minutes unless changed). A time needs a clock |
| Rekey status | Each member and where it stands: waiting, sent, OK, no answer, out of sync, refused |
| Change over now | Switches the whole net to the new key now. It names the key and how many members have it, and warns that the others can't hear the net. Hold **OK** |
| Move changeover, Cancel rekey | Only while a rekey is in progress: move when it takes over (to the Policy's Changeover from now), or call it off (every member drops the new key) |

The schedule, **Rekey every**, is in Policy (below).

A member that was off or out of range catches up on its own: when it comes back, or hears the net on a key it doesn't
have, it asks the net control for the key. On a member, **Tools > Net > Request rekey** asks at once.

A net control that restarts with no clock in the middle of a rekey timed by the clock can't tell whether the
changeover time has passed. It asks one member a minute to check in, and the first answer from a member that has
already changed over is its proof: it changes over too. Members on an older build don't answer that ask; the net
control then waits for a clock (GPS, **Set the clock**) as before.

A member 32,767 or more rekeys behind (a radio left off for years at a key an hour) can't tell the net's key from an
old one. It stops asking and its Net screen says "Join the net again".

## Watching the net

On a net control:

| Row | What it does |
|---|---|
| Roster | Add to roster, then the members. Pick one for its page (below) |
| Roll call | Asks every member, in turn, which key it holds: OK, behind, other key, no keys, no answer, or must join again |
| Fleet status | Asks every member, in turn, how it is: one row each with its battery and key ("78% key 161"), or "no answer". Above: how many answered, and how many run a different firmware build from this radio (a radio left on an old build). Pick a member for its page, where **Get status** shows the rest. Back leaves it asking; a member that doesn't answer is asked twice, so a whole fleet takes a few minutes. A radio on firmware from before Get status shows "no answer" |
| Send > Send roster | Sends the roster to every member |
| Send > Send a zone | Sends a zone to every member, encrypted |
| Send > Send the time | Sets every member's clock from this one's GPS time now. Needs GPS: "No GPS time to send" without it. The screen then says how many radios took it: "Time: 2 delivered" |
| Move net | Moves the whole net to another channel (below) |

The result of Send roster, Net channel, a Policy change, Move net and Send the time stays on the Net screen for an
hour, with its age ("5 sent, 12 min ago").

## Policy and the net PIN

**Tools > Net > Policy** holds the net's standing rules. Every radio in the net follows them.

| Row | What it does |
|---|---|
| Net channel | Makes the channel this radio is on the net's channel. Members away from it show `OFF NET` on Home |
| Rekey every | Rekeys on a schedule: off, every 1, 6 or 12 hours, every 1, 7 or 30 days. Needs a clock |
| Changeover | When a new key takes over after Rekey now: in 5 min, 1 h, 6 h, 24 h, or by hand |
| Remote zeroize | Whether a net control may zeroize or sanitize one radio. Off also stops Sanitize the net, which uses the same message |
| Remote silence | Whether a net control may turn one radio's radio silence on and off |
| Remote locate | Whether a net control may ask where one radio is |
| Send GPS time | Whether this radio sends its GPS time by itself (after a member asks for the key, and at a rekey by the clock). **Send the time** works either way |
| Change PIN | The old PIN, then the new one twice |
| Sanitize the net | Erases every radio's keys, or everything (below). Asks for the PIN every time |
| Lone worker (0) | **Own** (each radio's own setting, the default), or 5, 10, 15, 30 or 60 minutes for every radio of the net ([Lone worker](11-lone-worker-survival.md)) |
| Survival mode | **Own** (the default), **On**, or **Low batt** (on at each radio's low battery warning) for every radio of the net |
| Remote stun (last row) | Whether a net control may stun one radio. When turned off, a radio stunned now is revived |

- The first change on each visit asks for the **net PIN**; leaving Policy locks it again. Each choice shows what OK
  will set; **Up** and **Down** change it before **OK**.
- After 5 wrong PINs the radio makes you wait before the next try: 30 seconds, doubling each time, at most 15
  minutes. Switching off doesn't reset it.
- Only the **senior net control** changes Policy. A backup net control sees the rules and gets the PIN by itself, so
  it can use Policy with the same PIN if it ever takes over.
- **A forgotten PIN can't be recovered.** The net keeps working (rekeys, the roster, moving it, every action on one
  radio), but Policy and Sanitize the net stay locked until a new net is started.
- A net started before this firmware has no PIN: the first time its senior net control opens Policy, the radio asks
  for one.
- A change reaches each member at once on the net's channel. A member away gets it the next time it asks for the key
  (its key check-in). Members aren't told by a message: they can look under **Net policy**.
- Zeroizing your own radio (Settings > Privacy) never asks for the net PIN.

## One member's actions

**Tools > Net > Roster**, then pick a member. Its page shows its DMR ID, fingerprint and the last answer it gave.

| Row | What it does |
|---|---|
| Name | The name the roster shows for it (the senior net control sets it) |
| Role | Member, or net control 2 to 4 (the senior net control sets it) |
| Locate | Asks where it is. It answers with its GPS position, or "no fix" |
| Silence | Turns its radio silence on or off: it stops transmitting anything it doesn't have to |
| Zeroize | Erases its keys. Hold **OK** |
| Remove from roster | Takes it out of the net for good. Hold **OK**, then rekey: it still holds the key in use until the next one |
| Key inventory | Asks which key it holds: "Its key: keyset 2 OK" |
| Sanitize | Erases everything on it: keys, channels, contacts, settings. Hold **OK** |
| Silent revoke | Takes it out without telling it: it gets a throwaway key and is dropped from the net. Hold **OK** |
| Stun (inhibit) | Makes it look dead until you revive it: dark screen, no sound, no PTT, every key dead. It keeps its keys and still answers Locate and Get status, so it can be found (Listen is refused while it is stunned). **Down** turns the question into Revive. Hold **OK** |
| Kill (permanent) | Sanitizes it, then leaves it dead until it is reprogrammed from a PC. Can't be undone over the air. Hold **OK** |

With key expiry built in, **Key expiry** and **Approve keys** come right after Role, and the rows from Locate move down
two. Sanitize is then **0**; Silent revoke, Stun, Kill, Listen, Send a zone and Get status follow without a number (press
**Up** from the first row for the last ones).

Locate, Silence and Zeroize need no PIN: they are urgent. Whether a member allows them is the net's Policy (Remote
zeroize, Remote silence, Remote locate: all on unless the senior net control turns one off). A member's own switches
don't count while it is in the net; **Leave the net** (hold **OK**) is the way out, and a revoked radio gets its
switches back.

A revoked radio shows "Must join again" on the roster; one that left by itself shows "Left the net" too. Revoking tells every member, one at a time. A second revoke
made meanwhile takes effect on the net control at once and is told to the net after the first; only for a moment,
while the roster is being written, does it say "Busy: the roster is going out". Until the net has been told, the
member's screen on the net control says "Net not told yet"; a net control switched off before then tells the net
when it is back on.

A radio told to go silent, or to zeroize or sanitize, can't answer once it has, so its last reply can be lost: the
member screen then says "sent, unconfirmed" (for silence "on sent, unconfirmed", and the row reads **On?**: **OK** then
sends off). A silenced radio shows `SIL` on Home.

### A lost or stolen radio: stun, then kill

1. **Stun** it first. Whoever has it sees a dead radio: no screen, no sound, no PTT, no lights. It still answers you,
   so **Locate** shows where it is. Found it? **Revive** it and it works as before, keys and all.
2. **Kill** it once you know it won't come back. It erases everything (as **Sanitize**) and stays dead after that.
   Only reprogramming it from a PC (writing a codeplug with the CPS) brings it back, and then it needs a key fill to
   join a net again.

A kill protects the net: the radio's keys and channels are gone for good. It does not destroy the radio. Anyone with
the USB cable and the free PC tools can reprogram it, as a radio shop can bring back a killed commercial radio. Kill,
like Sanitize, needs a second net control's yes when the net has one.

**Remote stun** in Policy decides whether the net allows stuns; Kill follows **Remote zeroize**. A radio that is
switched off or out of range gets neither until it is back.

## Moving the net

**Move net** on the senior net control lists the channels the net can move to: AES channels on the **net's key**. Pick
one and press **OK** twice. Every member is told on the channel the net is on now, then goes to the new one, and the
net control goes last.

- A member with no such channel stays where it is and says "No AES channel here on its keys: add one".
- A channel counts as on the net's key when it uses the net's key system and a key ID other than 1, 2 or 3. Key IDs 1
  to 3 are separate key slots the net doesn't rekey: a channel on one of them has no key once the net changes over.
- Members that didn't answer stay on the old channel. Tell them by voice.

## On a member

**Tools > Net** shows the net, the radio's fingerprint and its key status ("Key up to date", "Requesting rekey", "Join
the net again"), then:

| Row | What it does |
|---|---|
| Roster | The net's radios and their ranks |
| Request rekey | Asks the net control for the net's key now |
| Net policy | What the net set: its channel, its rekey schedule, what a net control may do to this radio (Remote zeroize, Remote silence, Remote locate), and lone worker and survival mode. Read only |
| This radio | This radio's keys and clock |
| Leave the net | Tells the net control, then erases the radio's key pair and leaves. The net control shows it "Left the net" and tells the rest of the net, as for a revoke. Rejoining needs the code check again. Hold **OK** |

A banner says when the net control changes something: "Net moved to RPT AES", "Zeroized by net control". Home shows
`OFF NET` while the radio is away from the net's channel.

### Key check-in

When the net rekeys on a schedule (**Rekey every**), members know the schedule and fetch each new key themselves. A
member on another channel, or scanning, goes to the net's channel about two minutes after each scheduled rekey, asks
for the key and comes back to where it was, with its scan running again. It takes a few seconds and shows "Checking
the net key". It waits while a call is on its channel, while a menu is open or a key was pressed in the last few
seconds, and never goes under radio silence or in dual watch. If it can't get the key before the switch to it, it
shows "Key check failed / Go to" and the net's channel; going there gets the key at once.

Every radio in the net needs this firmware: an older member drops the net channel message that carries the schedule.

## Taking over

If the senior net control is lost, net control 2 (or the next one) uses **Take over** (row 8). Each member is asked at
once, whatever screen it is on: "NC 2 says NC 1 is lost. NC 2 takes over? NC 1 is revoked for good". Hold **OK** to
accept, press **Back** to refuse. Keys pressed in the first second do nothing, so a press meant for something else
doesn't answer it.

A member that was off during the take over is asked when it next hears from the new net control: at its next **Send
roster**, or at its next rekey, when the member says it needs the roster first and gets the take over before the key.
Until its user accepts, it keeps the old key and the new net control's Rekey status shows it as refused.

A member that was zeroized and has joined again gets everything from the net control under its new key pair at once;
until 2026-11-30 the net control had to be restarted first.

## Known limits

- Through a repeater, the net control and the members must each reach the repeater's input: a net control indoors
  may need a window or a better antenna.
- DM-32UV only, in this test build.
