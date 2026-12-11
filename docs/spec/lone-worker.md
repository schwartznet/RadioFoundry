# Lone worker

A radio whose user stops using it raises the alarm by itself. Commercial radios sell this as "lone worker": after a
set time without a key press the radio asks its user to answer, and sends an emergency if nobody does. It is the
closest a radio without a motion sensor comes to "man down": it can't tell a fall, only silence.

## 1. What it does

| What | As built |
|---|---|
| Setting | Settings > Talk > **Lone worker**: Off (the default), 5, 10, 15, 30 min or 1 h. Kept in fork codeplug record 0x7E67, byte 0 (the minutes; byte 1 is survival mode's, survival-mode.md) |
| Counts as use | Any key, the knob, PTT (the input engine's key activity, `input_key_idle_ms`), and an action a host sends (the debug link, a PC). A call heard, a message or a banner does not: they light the screen (`input_idle_ms`) but say nothing about the user |
| The question | No use for the minutes set: the **Lone worker** screen, "Are you OK? Emergency in 30 s", counting down, over whatever screen was open. The backlight stays on; a beep (the call alert tone) and the emergency buzz every 2 s |
| Answered | Any key on the screen: the screen closes, the key does nothing else, "OK: lone worker timer restarted", and the time starts again. PTT answers too (after 2 s, so a key on the screen is its handler's) |
| Not answered | After 30 s: what holding the emergency key sends (otar.md 54): the DMR emergency alarm, and in a net the encrypted EMERGENCY with the fix to the net control, repeated until it answers. "Lone worker: EMERGENCY sent: hold Emergency to cancel" (or "alarm sent to net control" when only the net's went, or why neither could). Cancelled as any emergency: the emergency key held |
| Afterwards | Nothing more while the emergency is on. When it ends (cancelled here, by a key or the debug link), the watch starts again from then: a full time, not at once because the last key was long ago |
| Set by the net | In a net whose senior net control sets it (otar.md 58.6): the net's minutes, the Talk row dimmed ("Set by the net"); the radio's own setting again when the net hands it back or the radio leaves |
| Paused | Under radio silence: the user chose silence, and an automatic transmission could give the radio's position away. While an emergency is already on. With the setting Off. Every pause's end (and every answer) starts the watch from then |

## 2. Why these choices

- **Time from the last key, not from a fixed clock.** A user who works the radio is never asked; one who sets it
  down and walks off is asked once the time runs out.
- **30 s to answer, fixed.** Long enough to find the radio on a belt, short enough to matter. Commercial radios let
  the dealer set it; one fixed value keeps the setting to one row.
- **The emergency key's own alarm.** Nothing new on the air: net control and every other radio already know it.
- **Radio silence wins.** The net's own radio silence (otar.md 7.11) and the user's both pause it.

## 3. Cost

DM-32 standard image: flash +1,144 B (892,512 -> 893,656 B of 880 KB), RAM +88 B, 0 warnings. Off-grid bench image:
798,480 B flash, 176,776 B RAM; the UI task's least free stack unchanged (212 B).

## 4. Code

`core/ui/ui_menus_lone.c` (the watch, the screen; included by `ui_menus.c`), `core/ui/ui_svc_opts.c` (the record, shared with survival mode),
`core/ui/ui_menus_talk_rows.h` (the Talk row), the tick's hook in `ui_app_tick_keys.h`, `input_key_idle_ms` in
`core/input/input_task.c`, `CONFIG_LONE_WORKER` in `config/fork.mk`.

## 5. Tests

uiFlowTest (`uiFlowTest_fork_flows.h`, "W lone worker"): the Talk row, off by default, never asks when off; asks after
its minutes and not before; turned on long after the last key, it still waits its minutes; keys keep it quiet; a key answers and it asks again a full time later; no answer sends
the emergency; no new question while the emergency is on; radio silence pauses it. The simulator's `lone:<min>` token
sets it and `emergency=` reads the alarm.

## 6. Later, maybe

- **No movement.** A GPS fix that hasn't moved for the minutes set, as well as no key: closer to man-down for a user
  who carries the radio but can't press anything.

## 7. Bench, 2026-12-06

COM64 (4674719, member of the AES TEST net), Lone worker 5 min. No key for 5 min: the Lone worker screen with its
countdown; not answered: COM64 sent the emergency and net control COM60 (4678512) showed EMERGENCY 4674719. Answered
with a key: "OK: lone worker timer restarted". Found there: after the emergency was cancelled the question came back at
once (the last key was long ago, and debug link actions didn't count as use); fixed by starting the watch at a pause's
end and counting host actions. Retested on the fixed build (bcf752053): 5 min after the restart the
emergency went again and net control showed it; cancelled, COM64 stayed on Home with no new question. Lone worker set
back to Off on COM64 afterwards. On the combined feat/otar build (2495c534), 12:22 CST: the
question answered with PTT (1 s) instead of a key: "OK: lone worker timer restarted", no emergency sent.

## 8. Review fixes, 2026-12-06

- **A key held or stuck** (pressed against the body after a fall) kept the question from coming: the idle time counted
  any held key as activity. It counts key presses and releases now (`input_engine_t.last_change_ms`); a held key
  counts once. A host action counts only once there was one (a counter at 0 read as one just after the clock wrapped).
- **Nothing could be sent** (an FM channel, no DMR ID, no net): it showed a toast and went quiet, waiting for a key the
  user may not be able to give. Now it beeps and vibrates every 10 s and tries the emergency again every minute (the
  channel may have changed) until a key. `uiFlowTest`: "nothing sent, it keeps alarming", "a key ends the alarm"
  (token `emfail:1`).
- **A save that couldn't be posted** (the storage job slot busy) left the new value in RAM, so "try again" did nothing
  and the old value came back at the next start. RAM is put back on a failed post (`ui_svc_opts.c`, survival mode's
  setting too).
