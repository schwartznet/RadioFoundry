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
  one with the Codeplug Editor, or on the radio with **Tools > Keys > Generate a key** on a DMR channel.
- A **clock** for changes at a set time: GPS, **Set the clock (UTC)** on the Rekey screen, or the net control's time.
  Without one, changes are made by hand. A net control with GPS sets every member's clock by itself: a member without
  GPS whose clock is wrong (set by hand to the wrong time, day or year) is set right when it next asks for the key or
  at the next rekey, and keeps that time through a restart. A net control without GPS sends no time.

Everything is under **Tools > Keys**, the last row of Tools:

| Row | What it is |
|---|---|
| Receive a key, Send a key, Receive group key, Generate a key | Loading keys by hand ([DMR](09-dmr.md#loading-a-key-from-another-radio)) |
| Rekey | This radio's own keys: the key in use, the next one and when it takes over, Turn on OTAR, Change over now, Set the clock (UTC) |
| Net | The net: start or join one, the roster, and every net control action |

## Words used here

| Word | Meaning |
|---|---|
| Net control | A radio that runs the net. There can be up to four, ranked 1 to 4; rank 1 is the **senior net control** |
| Member | Any radio in the net that isn't a net control |
| Roster | The list of radios in the net, with each one's rank and fingerprint |
| Rekey | The net control makes a new key and sends it to every member, wrapped so only that radio can open it |
| Changeover | The moment the net switches to the new key. Until then everyone keeps talking on the old one |
| Keyset | The number of the key change, so radios can tell which key is newer |
| Zeroize | Erase the keys only |
| Sanitize | Erase everything: keys, channels, contacts, settings (a factory reset) |

## Starting a net

On the radio that will be the senior net control:

1. Go to the AES channel the net will use.
2. **Tools > Keys > Net > Start a net**.

The radio makes its own key pair and a net ID, and becomes net control 1 of a net of one. The Net screen shows "Net
A9DC: net control 1" and the radio's fingerprint, six characters that identify it.

Once the members are added, press **Rekey** on the Net screen: if key updates aren't on yet it turns them on, on the
AES channel the radio is on, and gives every member a new key. Nothing has to be loaded or generated first.

While a radio is in a net, net control or member, **Turn off OTAR** isn't offered: the net keeps every radio's keys
in step, and **Leave the net** (or **Sanitize the net**) is how a net ends.

## Adding a radio to the net

Adding a radio is the one step that needs both people to check something: a six-digit code. After it, everything comes
over the air.

1. Put both radios on the **same channel**. Any DMR channel works, clear or AES: the exchange protects itself.
2. On the new radio: **Tools > Keys > Net > Join a net**. It says "Ready. This radio: 4675810".
3. On the net control: **Tools > Keys > Net > Add to roster**, type the new radio's DMR ID, **OK**.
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

On a net control, **Tools > Keys > Net**:

| Row | What it does |
|---|---|
| Rekey | Makes a new key from the radio's own randomness and sends it to every member, one at a time |
| Changeover delay | When the new key takes over: by hand, 5 min, 1 h, 6 h or 24 h after the rekey. A time needs a clock |
| Rekey status | Each member and where it stands: waiting, sent, OK, no answer, out of sync, refused |
| Change over now | Switches the whole net to the new key now. It names the key and how many members have it, and warns that the others can't hear the net. Hold **OK** |
| Rekey every | Rekeys on a schedule: off, every 1, 6 or 12 hours, every 1, 7 or 30 days. Needs a clock |
| Move changeover, Cancel rekey | While a rekey is in progress: change when it takes over, or call it off (every member drops the new key) |

A member that was off or out of range catches up on its own: when it comes back, or hears the net on a key it doesn't
have, it asks the net control for the key. On a member, **Tools > Keys > Net > Request rekey** asks at once.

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
| Roster | The members. Pick one for its actions (below) |
| Roll call | Asks every member, in turn, which key it holds: OK, behind, other key, no keys, no answer, or must join again |
| Send roster | Sends the roster to every member |
| Send the time | Sets every member's clock from this one's GPS time now. Needs GPS: "No GPS time to send" without it. The Net screen then says how many radios took it: "Time: 2 delivered" |
| Net channel | Makes the channel this radio is on the net's channel. Members away from it show `OFF NET` on Home |
| Move net | Moves the whole net to another channel (below) |

The result of Send roster, Net channel, Move net and Send the time stays at the top of the Net screen for an hour,
with its age ("5 sent, 12 min ago").

## One member's actions

**Tools > Keys > Net > Roster**, then pick a member. Its screen shows its DMR ID, fingerprint and the last answer it
gave.

| Row | What it does |
|---|---|
| Rank | Member, or net control 2 to 4 (the senior net control sets it) |
| Key inventory | Asks which key it holds: "Its key: keyset 2 OK" |
| Locate | Asks where it is. It answers with its GPS position, or "no fix" |
| Radio silence | Turns its radio silence on or off: it stops transmitting anything it doesn't have to |
| Zeroize | Erases its keys. Hold **OK** |
| Sanitize | Erases everything on it: keys, channels, contacts, settings. Hold **OK** |
| Revoke | Takes it out of the net for good. Hold **OK**, then rekey: it still holds the key in use until the next one |
| Silent revoke | Takes it out without telling it: it gets a throwaway key and is dropped from the net. Hold **OK** |

While a radio is in the net, these remote actions are always allowed: on the member, **Remote zeroize**, **Remote
locate** and **Remote silence** read "On" and can't be turned off. **Leave the net** (hold **OK**) is the way out; a
revoked radio gets the switches back.

A revoked radio shows "Must join again" on the roster; one that left by itself shows "Left the net" too. Revoking tells every member, one at a time. A second revoke
made meanwhile takes effect on the net control at once and is told to the net after the first; only for a moment,
while the roster is being written, does it say "Busy: the roster is going out". Until the net has been told, the
member's screen on the net control says "Net not told yet"; a net control switched off before then tells the net
when it is back on.

A radio told to go silent, or to zeroize or sanitize, can't answer once it has, so its last reply can be lost: the
member screen then says "sent, unconfirmed" (for silence "on sent, unconfirmed", and the row reads **On?**: **OK** then
sends off). A silenced radio shows `SIL` on Home.

## Moving the net

**Move net** on the senior net control lists the channels the net can move to: AES channels on the **net's key**. Pick
one and press **OK** twice. Every member is told on the channel the net is on now, then goes to the new one, and the
net control goes last.

- A member with no such channel stays where it is and says "No AES channel here on its keys: add one".
- A channel counts as on the net's key when it uses the net's key system and a key ID other than 1, 2 or 3. Key IDs 1
  to 3 are separate key slots the net doesn't rekey: a channel on one of them has no key once the net changes over.
- Members that didn't answer stay on the old channel. Tell them by voice.

## On a member

**Tools > Keys > Net** shows the net, the radio's fingerprint and its key status ("Key up to date", "Requesting
rekey", "Join the net again"), then:

| Row | What it does |
|---|---|
| Roster | The net's radios and their ranks |
| Request rekey | Asks the net control for the net's key now |
| Remote zeroize, Remote locate, Remote silence | On while in a net (above) |
| Net channel | The net's channel |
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

If the senior net control is lost, net control 2 (or the next one) uses **Take over**. Each member is asked: "NC 2 says
NC 1 is lost", then **Accept the take over** or **Refuse the take over**, the last rows of its Net screen.

A member that was off during the take over is asked when it next hears from the new net control: at its next **Send
roster**, or at its next rekey, when the member says it needs the roster first and gets the take over before the key.
Until its user accepts, it keeps the old key and the new net control's Rekey status shows it as refused.

A member that was zeroized and has joined again gets everything from the net control under its new key pair at once;
until 2026-11-30 the net control had to be restarted first.

## Known limits

- Through a repeater, the net control and the members must each reach the repeater's input: a net control indoors
  may need a window or a better antenna.
- DM-32UV only, in this test build.
