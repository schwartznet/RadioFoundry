<!-- SPDX-License-Identifier: MIT -->

# Port claims and the destination check

Two guards for a computer with more than one radio on it, or more than one person or program using them. They are in
every host tool that opens a radio's serial port.

| Guard | Stops | Where |
|---|---|---|
| Port claim | Two tools on one port at once; any tool changing a radio somebody reserved | `tools/rfoundry/rfoundry/portclaim.py`, `tools/portclaim.py` |
| Destination check | A flash or a codeplug write into another radio than the one meant | `tools/rfoundry/rfoundry/radiocheck.py`, `--expect-id` / `--expect-uid` |

## The port claim

Before a tool opens a serial port it takes a claim on it, and gives it up when it closes the port or ends.

| | Hold | Reservation |
|---|---|---|
| Made by | every tool, by itself, for as long as it has the port open | `portclaim.py claim PORT --owner X --minutes N --note "..."` |
| File | `PORT.hold` in the claim directory, made with an exclusive create | `PORT.reserve` |
| Holds | pid, tool, command line, start time, owner, host | owner, note, since, until |
| Ends | when the tool closes the port or exits (also on SIGTERM); a killed tool's hold goes stale | at its "until" time, or `portclaim.py release PORT` |
| For another tool | the port is not opened: one line, exit status 75 | a command that changes the radio is refused (75); one that only reads runs, with a one-line notice |

The refusal is one line on stderr:

```
COM60 is in use by otar-2 (stubtool.py) since 21:04:10 (pid 18244): stubtool.py COM60 --rfoundry-enter --write-app app.bin
COM60 is reserved by otar-2 since 20:30:00 until 22:00:00: OTAR soak, do not flash
```

- **The owner** is a label: `--owner X` on the tool, else `$RFOUNDRY_OWNER`. A reservation doesn't stop its owner's
  tools. A tool with no owner label is nobody's, so a reserved radio refuses it.
- **A stale hold is taken over**: its process is gone (or the pid belongs to another process now), or its file's time
  stamp is older than 30 s. A live holder touches its files every 5 s.
- **`--force-port`** (or `RFOUNDRY_FORCE_PORT=1`) opens the port anyway, with a notice. The operating system may
  still refuse: a port that a program has open stays that program's on Windows.
- **The directory** is per user: `%LOCALAPPDATA%\Temp\rfoundry-ports` on Windows, `$XDG_RUNTIME_DIR/rfoundry-ports`
  or `/tmp/rfoundry-ports-UID` elsewhere; `$RFOUNDRY_CLAIM_DIR` names another (the tests use it). When it can't be
  written the tools warn once and work without claims.
- **Port names**: `COM60`, `com60` and `\\.\COM60` are one port; a `/dev` symlink is its device. `udp:` and `dmrip:`
  links are not claimed.
- **A child tool** started by a tool that holds the port shares its parent's hold.

```
python3 tools/portclaim.py list                       # who has what (--json for scripts)
python3 tools/portclaim.py claim COM60 --owner otar-2 --minutes 90 --note "OTAR soak, do not flash"
python3 tools/portclaim.py release COM60 --owner otar-2
```

`claim` refuses (75) a port somebody else reserved or has open; the owner's second `claim` extends the time (24 h at
most). `--force` on `claim` and `release` overrides.

### What counts as changing the radio

| Tool | Reads (run on a reserved radio, with a notice) | Changes (refused on a reserved radio) |
|---|---|---|
| `tools/rfoundry_debug.py` | `ping version diag view screenshot log chip dump peek iddb support`, `storage info/dump`, the status and show operations (`READ_ONLY` in the tool) | everything else: `key`, `ptt`, `radio`, `data`, `reboot`, `storage claim`, `reset`, register writes |
| `stub/stubtool.py` | reads, verifies, `--probe`, `--peek` from a stub that is up (`--attach`) | `--write-app`, `--write-q128`, `--write-secreg`, `--write-test`, `--boot`, the LED tests, and every run that loads the stub (`--rfoundry-enter`, the power-on load) |
| `tools/cps_client.py`, `tools/cps_fast.py` | `info`, `read`, `verify` | `write` |
| `tools/serial_loader.py` | `--probe` | a flash |
| `tools/aprs_gate.py`, `tools/mmdvm_probe.py`, `tools/split_duplex_host.py`, `tools/bench/mmdvm_hotspot.py`, `tools/rfoundry_fault_trace.py`, the `rfoundry` installer, and any script on `DebugLink` or `cps_client` that doesn't say otherwise | | all of it |

`stubtool.py` keeps its hold until it exits, so a radio that sits in the stub between two steps of one run is not
opened by another tool. Between two runs (`--write-app`, then `--attach --boot reset`) only a reservation protects it.

### Limits

A claim is an agreement between these tools. A program that doesn't use them knows nothing of it: a browser on Web
Serial (the web flasher, the Codeplug Editor), a terminal, qdmr, the vendor's CPS. Against those only the operating
system's own exclusive open helps, where it has one. A radio whose port name changes (a replug) is a new port to the
claim: reserve it again, and use the destination check.

### In a new tool

```python
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "rfoundry"))
from rfoundry import portclaim

portclaim.add_arguments(ap)                               # --owner, --force-port
a = ap.parse_args()
portclaim.from_args(a, write=changes_the_radio, tool="mytool.py")
claim = portclaim.acquire(port)                           # before the open; ends the tool with status 75 if refused
...
claim.release()                                           # or leave it to the exit
```

`rfoundry_debug.DebugLink` and `cps_client.SerialTransport` do the `acquire` themselves; a tool built on them only
calls `from_args` (without it the tool counts as changing the radio).

## The destination check

`--expect-id DMRID` and `--expect-uid UID` on `stub/stubtool.py`, `tools/serial_loader.py`, `tools/cps_client.py
write` and `tools/cps_fast.py write`. Before anything is sent the tool asks the radio who it is over the debug link on
the same cable: `dmr.own_id` of GET_VIEW's `dmr` section, and the chip UID of INFO_CHIP (24 hex digits, as
`rfoundry_debug.py chip` and `tools/dmrid_from_uid.py` print them).

| The radio | Result | Exit status |
|---|---|---|
| answers with the expected ID | one line saying so, then the write | |
| answers with another ID | `COM60 is DMR ID 4675810, not the expected 4678512: wrong port? Nothing was written` | 76 |
| can't tell (stock firmware, update mode, a boot stub, a firmware without the debug link) | nothing is written, the line says why | 77 |
| can't tell, and `--no-id-check` is given | a notice, then the write | |

`--no-id-check` never lets through a radio that answers with another ID.

| Tool | When it can ask |
|---|---|
| `stubtool.py --rfoundry-enter` | always: RadioFoundry still runs when the check is made, before the stub is loaded |
| `stubtool.py` at power-on, `--attach` | never: the boot ROM or the stub has the port. Check first (`rfoundry_debug.py --port PORT view --section dmr`), then `--no-id-check` |
| `serial_loader.py` | never: the update loader has the port. As above |
| `cps_client.py write`, `cps_fast.py write` | when the firmware has the debug link on the CPS port (every current build) |

```
python3 stub/stubtool.py COM60 --rfoundry-enter --write-app rfoundry_dm32.bin --expect-id 4678512
python3 stub/stubtool.py COM60 --attach --board dm32 --boot reset --expect-id 4678512 --no-id-check
python3 tools/cps_fast.py --port COM60 write codeplug.bin --expect-id 4678512
```

## Tests

`tools/rfoundry/tests/test_portclaim.py` (run with the package's tests, `python3 -m unittest discover -s
tools/rfoundry/tests`): holds, stale holds, reservations, the command line, real child processes, the check against a
fake radio, and each tool's use of both. `tests/host/cpsClientTest.py` and `cpsFastClientTest.py` run `--expect-id`
against `cpsSim`, which has no GET_VIEW: a radio that can't tell.
