<!-- SPDX-License-Identifier: MIT -->

# Lone Worker and Survival Mode

Two settings for working alone or far from a charger. Status: this fork's test build; checked on radios on the bench. The details are in the specs: [lone worker](../spec/lone-worker.md), [survival mode](../spec/survival-mode.md).

## Lone worker

If nobody touches the radio for a while, it asks whether you are all right, and calls for help if you don't answer.

- Turn it on: **Settings > Talk > Lone worker**: Off, 5, 10, 15 or 30 minutes, or 1 hour.
- Any key, the knob or PTT counts as using the radio and starts the time again. A call heard or a message does not.
- When the time is up the screen says **Are you OK? Emergency in 30 s**, with a beep and a buzz every 2 seconds.
  Press any key: "OK: lone worker timer restarted". The key does nothing else.
- No answer in 30 seconds: the radio sends the same emergency as holding the emergency key. In an encrypted net the
  net control also gets the encrypted alarm with your position ([Emergency](11-emergency.md),
  [Encrypted nets](09-encrypted-nets.md)). Cancel it the usual way: hold the emergency key.
- It waits while radio silence is on (so it never gives you away by itself) and while an emergency is already on.
- In an encrypted net, the senior net control can set it for every radio (Net > Policy > Lone worker). Your Settings
  row then shows the net's minutes and says "Set by the net"; your own setting comes back when the net hands it back
  or you leave the net.

## Survival mode

One setting that makes the battery last. It changes nothing you have set: everything goes back when it ends.

- **Settings > Power > Survival mode**: Off, On, or **At low battery** (on at your Low battery warning level, off again
  once the battery reads 15 points higher, as on a charger).
- While it is on:
  - the screen is dim (20% at most) and goes dark 10 seconds after your last key;
  - the GPS is off, unless your net control tracks this radio or it keeps an area (the net needs its position);
  - a scan or dual watch stops as it starts (you can start them again);
  - **SAVE** shows on the status strip.
- In an encrypted net, the senior net control can turn it on, or on at low battery, for every radio (Net > Policy >
  Survival mode). Your Settings row then says "Set by the net" until the net hands it back or you leave.
- It leaves alone your transmit power, the emergency alarm, lone worker and the net's traffic: it never makes the
  radio less able to call for help.
- Settings > Power > Battery saver (the receiver sleeping) works on FM channels only on some radios
  ([feature matrix](../feature-matrix.md)), so survival mode doesn't rely on it.
