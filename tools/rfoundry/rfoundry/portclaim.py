# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
"""Port claims: one program at a time on a radio's serial port, and a way to reserve a radio for a while.

Several programs (and several people's sessions) can share one computer's radios. Two of them on one port is "Access is
denied" at best; at worst a codeplug write and a firmware flash aimed at the same radio. Every tool that opens a
radio's serial port takes a claim first (docs/dev/port-claims.md):

  hold          COM60.hold in the claim directory, made with an exclusive create before the port is opened and removed
                when it is closed or the tool ends. It names the process (pid, tool, command line, start time, owner).
                While the process lives and the file's time stamp is fresh (a thread touches it every HEARTBEAT s), no
                other tool opens the port. A hold whose process is gone, or whose stamp is older than TTL s, is stale
                and is taken over.
  reservation   COM60.reserve, made by `portclaim.py claim COM60 --owner X --minutes N --note "..."`: no process holds
                it; it ends at its "until" time or with `portclaim.py release COM60`. Tools run by the same owner
                (--owner or $RFOUNDRY_OWNER) work as usual. For anybody else a tool that changes the radio (a flash, a
                codeplug write, a reboot, a key press) refuses; one that only reads says so in one line and goes on.

A refusal is one line on stderr, "COM60 is in use by X (tool.py) since 21:04:10 (pid 1234): tool.py --port COM60 ...",
and exit status 75 (EXIT_BUSY). --force-port (or RFOUNDRY_FORCE_PORT=1) goes ahead anyway, with a notice.

    portclaim.py list [--json]
    portclaim.py claim PORT --owner X [--minutes N] [--note TEXT] [--force]
    portclaim.py release PORT [--owner X] [--force]

The directory is per user: %LOCALAPPDATA%\\Temp\\rfoundry-ports on Windows, $XDG_RUNTIME_DIR/rfoundry-ports or
/tmp/rfoundry-ports-UID elsewhere; $RFOUNDRY_CLAIM_DIR names another (tests). A program that doesn't use these tools
(a browser on Web Serial, a terminal, the vendor's CPS) knows nothing of claims: the operating system's own refusal is
all that stops it.
"""
import argparse
import atexit
import json
import os
import re
import signal
import socket
import sys
import tempfile
import threading
import time
import uuid

EXIT_BUSY = 75          # the port is held or reserved by somebody else (BSD's EX_TEMPFAIL)
TTL = 30.0              # s without a heartbeat after which a hold is stale, whatever its pid
HEARTBEAT = 5.0         # s between a holder's touches of its files
DEFAULT_MINUTES = 60
MAX_MINUTES = 24 * 60
TOKENS_ENV = "RFOUNDRY_CLAIM_TOKENS"     # the holds of this process and its parents: a child tool shares them

_cfg = {"tool": None, "write": True, "owner": None, "force": None}
_held = {}              # key -> Claim, this process's holds
_lock = threading.RLock()
_beat = None
_hooks = False
_warned = False


class PortBusy(SystemExit):
    """The port is somebody else's. A SystemExit with status EXIT_BUSY, so a tool that doesn't catch it ends with the
    one line already printed and that status; .message is the line."""

    def __init__(self, message):
        super().__init__(EXIT_BUSY)
        self.message = message

    def __str__(self):
        return self.message


def configure(tool=None, write=None, owner=None, force=None):
    """What this process is, for every claim it takes: the tool's name, whether the command changes the radio (True
    until told otherwise), the owner label and --force-port. None leaves a value as it was."""
    for k, v in (("tool", tool), ("write", write), ("owner", owner), ("force", force)):
        if v is not None:
            _cfg[k] = v


def add_arguments(ap):
    """--owner and --force-port, for a tool's argument parser"""
    ap.add_argument("--owner", help="who runs this, for the port claim (default $RFOUNDRY_OWNER): the owner of a "
                    "reservation made with tools/portclaim.py works on the reserved radio as usual")
    ap.add_argument("--force-port", action="store_true", help="open the port although another tool holds it or "
                    "somebody else reserved the radio (tools/portclaim.py list shows who)")


def from_args(a, write=True, tool=None):
    """configure() from a parser's result (add_arguments)"""
    configure(tool=tool, write=bool(write), owner=getattr(a, "owner", None) or None,
              force=True if getattr(a, "force_port", False) else None)


def owner_label(owner=None):
    return (owner or _cfg["owner"] or os.environ.get("RFOUNDRY_OWNER") or "").strip()


def forced(force=None):
    if force is not None:
        return bool(force)
    if _cfg["force"] is not None:
        return bool(_cfg["force"])
    return os.environ.get("RFOUNDRY_FORCE_PORT", "") not in ("", "0")


def tool_name():
    return _cfg["tool"] or os.path.basename(sys.argv[0] or "python") or "python"


def command_line():
    args = [os.path.basename(sys.argv[0] or "python")] + list(sys.argv[1:])
    return " ".join(a if a and not re.search(r"\s", a) else '"%s"' % a for a in args)[:300]


def claim_dir():
    d = os.environ.get("RFOUNDRY_CLAIM_DIR")
    if d:
        return d
    if os.name == "nt":
        base = os.environ.get("LOCALAPPDATA")
        base = os.path.join(base, "Temp") if base and os.path.isdir(os.path.join(base, "Temp")) else tempfile.gettempdir()
        return os.path.join(base, "rfoundry-ports")
    run = os.environ.get("XDG_RUNTIME_DIR")
    if run and os.path.isdir(run):
        return os.path.join(run, "rfoundry-ports")
    return os.path.join("/tmp", "rfoundry-ports-%d" % os.getuid())


def port_key(port):
    """The name a port is claimed under: COM60 for com60 and \\\\.\\COM60, the device behind a /dev symlink, a serial
    URL in lower case. None for what isn't one radio's cable (a UDP or over-the-air link, pyserial's test URLs)."""
    p = str(port or "").strip()
    low = p.lower()
    if not p or low.startswith(("udp:", "dmrip:", "loop:", "spy:", "alt:", "hwgrep:")):
        return None
    if "://" in p:
        return low
    m = re.fullmatch(r"(?:[\\/]{1,2}\.[\\/])?(com\d+)", low)
    if m:
        return m.group(1).upper()
    if os.name == "nt":
        return p.upper()
    return os.path.realpath(p)


def _path(key, ext):
    return os.path.join(claim_dir(), re.sub(r"[^A-Za-z0-9._-]", "_", key) + ext)


def host_name():
    return socket.gethostname()


def pid_alive(pid):
    """Whether a process with this pid runs on this computer"""
    if pid <= 0:
        return False
    if os.name == "nt":
        import ctypes
        from ctypes import wintypes
        k = ctypes.WinDLL("kernel32", use_last_error=True)
        k.OpenProcess.restype = wintypes.HANDLE
        k.OpenProcess.argtypes = (wintypes.DWORD, wintypes.BOOL, wintypes.DWORD)
        h = k.OpenProcess(0x1000, False, pid)           # PROCESS_QUERY_LIMITED_INFORMATION
        if not h:
            return ctypes.get_last_error() == 5         # access denied: somebody's process; else no such pid
        try:
            code = wintypes.DWORD()
            k.GetExitCodeProcess.argtypes = (wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD))
            return bool(k.GetExitCodeProcess(h, ctypes.byref(code))) and code.value == 259     # STILL_ACTIVE
        finally:
            k.CloseHandle.argtypes = (wintypes.HANDLE,)
            k.CloseHandle(h)
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    except OSError:
        return False
    return True


def pid_start(pid):
    """When the process started, as a number that differs for a later process with the same pid; None where the system
    doesn't tell"""
    try:
        if os.name == "nt":
            import ctypes
            from ctypes import wintypes
            k = ctypes.WinDLL("kernel32", use_last_error=True)
            k.OpenProcess.restype = wintypes.HANDLE
            k.OpenProcess.argtypes = (wintypes.DWORD, wintypes.BOOL, wintypes.DWORD)
            h = k.OpenProcess(0x1000, False, pid)
            if not h:
                return None
            try:
                t = [wintypes.FILETIME() for _ in range(4)]
                k.GetProcessTimes.argtypes = (wintypes.HANDLE,) + (ctypes.POINTER(wintypes.FILETIME),) * 4
                if not k.GetProcessTimes(h, *[ctypes.byref(x) for x in t]):
                    return None
                return (t[0].dwHighDateTime << 32) | t[0].dwLowDateTime
            finally:
                k.CloseHandle.argtypes = (wintypes.HANDLE,)
                k.CloseHandle(h)
        with open("/proc/%d/stat" % pid, "rb") as f:
            return int(f.read().rsplit(b")", 1)[1].split()[19])     # starttime, after the name (which may hold spaces)
    except (OSError, ValueError, IndexError, AttributeError):
        return None


def _now():
    return time.time()


def _read(path):
    """(record or None, age of the time stamp in s); (None, None) when there is no file"""
    try:
        age = _now() - os.stat(path).st_mtime
        with open(path, "r", encoding="utf-8") as f:
            text = f.read()
    except OSError:
        return None, None
    try:
        rec = json.loads(text)
        return (rec if isinstance(rec, dict) else None), age
    except ValueError:
        return None, age            # being written, or cut short: its age decides


def hold_state(rec, age):
    """"live" or why a hold is stale ("the process is gone", "no heartbeat for 40 s")"""
    if age is None:
        return "no file"
    if rec is None:
        return "live" if age < TTL else "an unfinished claim file"
    if age >= TTL:
        return "no heartbeat for %d s" % age
    if rec.get("host") == host_name():
        pid = int(rec.get("pid") or 0)
        if not pid_alive(pid):
            return "process %d is gone" % pid
        start = pid_start(pid)
        if start is not None and rec.get("pstart") is not None and start != rec.get("pstart"):
            return "pid %d is another process now" % pid
    return "live"


def _when(t):
    lt = time.localtime(t)
    return time.strftime("%H:%M:%S" if lt[:3] == time.localtime(_now())[:3] else "%Y-%m-%d %H:%M", lt)


def who(rec):
    owner, tool = (rec.get("owner") or "").strip(), rec.get("tool") or "?"
    return "%s (%s)" % (owner, tool) if owner else tool


def busy_text(key, rec):
    if rec is None:
        return "%s is in use by another tool (its claim is being written)" % key
    return "%s is in use by %s since %s (pid %s): %s" % (key, who(rec), _when(rec.get("since") or 0), rec.get("pid"),
                                                       rec.get("cmd") or "?")


def reserved_text(key, rec):
    note = rec.get("note") or ""
    return "%s is reserved by %s since %s until %s%s" % (key, rec.get("owner") or "?", _when(rec.get("since") or 0),
                                                         _when(rec.get("until") or 0), ": " + note if note else "")


def reservation(key):
    """The port's reservation in force (a dict), or None. One past its time is removed."""
    path = _path(key, ".reserve")
    rec, age = _read(path)
    if age is None:
        return None
    if rec is None or float(rec.get("until") or 0) <= _now():
        if rec is not None or age >= TTL:
            _remove(path)
        return None
    return rec


def _remove(path):
    try:
        os.unlink(path)
    except OSError:
        pass


def _warn(e):
    global _warned
    if not _warned:
        _warned = True
        print("warning: port claims are off, the claim directory %s can't be used (%s)" % (claim_dir(), e),
              file=sys.stderr)


def _write_new(path, rec):
    """Create path with rec, only if it doesn't exist (FileExistsError)"""
    fd = os.open(path, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        json.dump(rec, f)


def _take_over(path, seen):
    """Remove the stale hold file `seen` was read from. Renamed away first: of several tools that found it stale one
    wins the rename, and a hold that another tool made meanwhile is put back."""
    aside = "%s.%s.stale" % (path, uuid.uuid4().hex[:8])
    try:
        os.rename(path, aside)
    except OSError:
        return                      # gone already: the create decides
    rec, _ = _read(aside)
    if rec is not None and seen is not None and rec.get("token") != seen.get("token"):
        try:                        # not the file that was judged: a new hold, taken between the read and the rename
            os.link(aside, path)
        except (OSError, AttributeError, NotImplementedError):
            try:
                if not os.path.exists(path):
                    os.rename(aside, path)
            except OSError:
                pass
    _remove(aside)


class Claim:
    """A hold on one port. release() gives it up (also done when the process ends); a claim that is shared (a parent
    tool's, or taken with --force-port over somebody's) owns no file and releases nothing."""

    def __init__(self, key, path=None, token=None, notice=None):
        self.key, self.path, self.token, self.notice = key, path, token, notice
        self.count = 1

    def release(self):
        with _lock:
            if self.count <= 0:
                return
            self.count -= 1
            if self.count or self.path is None:
                return
            if _held.get(self.key) is self:
                del _held[self.key]
            rec, _ = _read(self.path)
            if rec is not None and rec.get("token") == self.token:
                _remove(self.path)
            _env_tokens(remove=self.token)

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.release()


def _env_tokens(add=None, remove=None):
    tokens = [t for t in os.environ.get(TOKENS_ENV, "").split(",") if t]
    if add and add not in tokens:
        tokens.append(add)
    if remove and remove in tokens:
        tokens.remove(remove)
    if add or remove:
        os.environ[TOKENS_ENV] = ",".join(tokens)
    return tokens


def release_all():
    with _lock:
        for c in list(_held.values()):
            c.count = 1
            c.release()


def _on_signal(signum, frame):
    sys.exit(128 + signum)          # through atexit, which releases


def _install_hooks():
    global _hooks, _beat
    if not _hooks:
        _hooks = True
        atexit.register(release_all)
        for name in ("SIGTERM", "SIGHUP", "SIGBREAK"):
            sig = getattr(signal, name, None)
            try:
                if sig is not None and signal.getsignal(sig) == signal.SIG_DFL:
                    signal.signal(sig, _on_signal)
            except (ValueError, OSError):       # not the main thread: the tool's own handling stays
                pass
    if _beat is None or not _beat.is_alive():
        _beat = threading.Thread(target=_heartbeat, name="portclaim", daemon=True)
        _beat.start()


def _heartbeat():
    tick = threading.Event()            # never set: a wait that a test's patched time.sleep can't turn into a spin
    while not tick.wait(HEARTBEAT):
        with _lock:
            paths = [c.path for c in _held.values() if c.path]
        for p in paths:
            try:
                os.utime(p, None)
            except OSError:
                pass


def check(port, write=None, owner=None, force=None):
    """Whether this process may use the port now, without taking it: None, or the refusal's line"""
    try:
        c = acquire(port, write=write, owner=owner, force=force, quiet=True, take=False)
    except PortBusy as e:
        return e.message
    c.release()
    return None


def acquire(port, write=None, tool=None, owner=None, force=None, quiet=False, take=True):
    """Take the hold on a port before opening it; returns the Claim. Raises PortBusy (after printing its line unless
    quiet) when another tool holds the port, or somebody else reserved it and this command changes the radio (write;
    the process's setting from configure() when None). force goes ahead with a notice. Never raises anything else: a
    claim directory that can't be used turns claims off with one warning."""
    key = port_key(port)
    if key is None:
        return Claim(None)
    write = _cfg["write"] if write is None else write
    me = owner_label(owner)
    force = forced(force)

    def refuse(text):
        if not quiet:
            print(text + " (tools/portclaim.py list; --force-port goes ahead anyway)", file=sys.stderr)
        raise PortBusy(text)

    def note(text):
        if not quiet:
            print("note: " + text, file=sys.stderr)

    with _lock:
        mine = _held.get(key)
        if mine is not None:                    # this process has it already (a port closed and opened again)
            mine.count += 1
            return mine
        try:
            os.makedirs(claim_dir(), exist_ok=True)
            res = reservation(key)
            if res is not None and (not me or (res.get("owner") or "") != me):
                if force:
                    note(reserved_text(key, res) + "; going ahead (--force-port)")
                elif write:
                    refuse(reserved_text(key, res))
                else:
                    note(reserved_text(key, res) + "; this command only reads")
            path = _path(key, ".hold")
            token = uuid.uuid4().hex
            rec = {"port": key, "pid": os.getpid(), "pstart": pid_start(os.getpid()), "host": host_name(),
                   "tool": tool or tool_name(), "cmd": command_line(), "owner": me, "since": _now(),
                   "write": bool(write), "token": token}
            for _ in range(4):
                if take:
                    try:
                        _write_new(path, rec)
                    except FileExistsError:
                        pass
                    else:
                        c = _held[key] = Claim(key, path, token)
                        _env_tokens(add=token)
                        _install_hooks()
                        return c
                other, age = _read(path)
                if age is None:
                    if not take:
                        return Claim(None)
                    continue                    # gone between the create and the read: once more
                if other is not None and other.get("token") in _env_tokens():
                    return Claim(key)           # a parent tool's hold, lent to this one
                state = hold_state(other, age)
                if state != "live":
                    if not take:
                        return Claim(None)
                    _take_over(path, other)
                    continue
                if force:
                    note(busy_text(key, other) + "; going ahead (--force-port)")
                    return Claim(key)
                refuse(busy_text(key, other))
            refuse("%s: its claim keeps changing hands, try again" % key)
        except OSError as e:
            _warn(e)
            return Claim(None)


# ── reservations ──

def reserve(port, owner, minutes=DEFAULT_MINUTES, note="", force=False):
    """Reserve a port for owner; returns the record. Raises PortBusy when somebody else has it reserved or open."""
    key = port_key(port)
    if key is None:
        raise ValueError("%s is not a serial port that can be claimed" % port)
    if not owner:
        raise ValueError("a reservation needs an owner: --owner or $RFOUNDRY_OWNER")
    if not 0 < minutes <= MAX_MINUTES:
        raise ValueError("--minutes takes 1 to %d" % MAX_MINUTES)
    os.makedirs(claim_dir(), exist_ok=True)
    res = reservation(key)
    if res is not None and res.get("owner") != owner and not force:
        raise PortBusy(reserved_text(key, res))
    hold, age = _read(_path(key, ".hold"))
    if age is not None and hold_state(hold, age) == "live" and not force and (hold or {}).get("owner") != owner:
        raise PortBusy(busy_text(key, hold))
    now = _now()
    rec = {"port": key, "owner": owner, "note": note or "", "since": res["since"] if res and res.get("owner") == owner
           else now, "until": now + minutes * 60, "pid": os.getpid(), "host": host_name(), "cmd": command_line()}
    path = _path(key, ".reserve")
    tmp = "%s.%s.tmp" % (path, uuid.uuid4().hex[:8])
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(rec, f)
    os.replace(tmp, path)
    return rec


def unreserve(port, owner="", force=False):
    """Drop a port's reservation; True if there was one. Somebody else's needs force (PortBusy otherwise)."""
    key = port_key(port)
    if key is None:
        return False
    res = reservation(key)
    if res is None:
        return False
    if res.get("owner") != owner and not force:
        raise PortBusy(reserved_text(key, res))
    _remove(_path(key, ".reserve"))
    return True


def listing(clean=True):
    """Every claim in the directory: dicts with kind ("hold", "reservation"), port, state and the record's fields.
    Stale holds and reservations past their time are removed (clean)."""
    out = []
    try:
        names = sorted(os.listdir(claim_dir()))
    except OSError:
        return out
    for n in names:
        path = os.path.join(claim_dir(), n)
        if n.endswith(".hold"):
            rec, age = _read(path)
            state = hold_state(rec, age)
            if state != "live" and clean:
                _take_over(path, rec)
                continue
            out.append(dict(rec or {}, kind="hold", state=state, port=(rec or {}).get("port") or n[:-5]))
        elif n.endswith(".reserve"):
            rec, age = _read(path)
            if rec is None:
                continue
            if float(rec.get("until") or 0) <= _now():
                if clean:
                    _remove(path)
                continue
            out.append(dict(rec, kind="reservation", state="live"))
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(prog="portclaim.py", description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("list", help="who holds or reserved which port")
    p.add_argument("--json", action="store_true")
    p = sub.add_parser("claim", help="reserve a radio's port for a while, with no program holding it")
    p.add_argument("port")
    p.add_argument("--owner", default=os.environ.get("RFOUNDRY_OWNER", ""))
    p.add_argument("--minutes", type=float, default=DEFAULT_MINUTES)
    p.add_argument("--note", default="")
    p.add_argument("--force", action="store_true", help="over somebody else's reservation or open port")
    p = sub.add_parser("release", help="end a reservation")
    p.add_argument("port")
    p.add_argument("--owner", default=os.environ.get("RFOUNDRY_OWNER", ""))
    p.add_argument("--force", action="store_true", help="somebody else's too")
    a = ap.parse_args(argv)
    try:
        if a.cmd == "list":
            rows = listing()
            if a.json:
                print(json.dumps(rows, indent=1))
                return 0
            for r in rows:
                if r["kind"] == "hold":
                    print("%-8s open      %s since %s (pid %s): %s" % (r["port"], who(r), _when(r.get("since") or 0),
                                                                    r.get("pid"), r.get("cmd") or "?"))
                else:
                    print("%-8s reserved  %s since %s until %s%s" % (r["port"], r.get("owner"), _when(r["since"]),
                                                                    _when(r["until"]),
                                                                    ": " + r["note"] if r.get("note") else ""))
            if not rows:
                print("no port is held or reserved (%s)" % claim_dir())
            return 0
        if a.cmd == "claim":
            rec = reserve(a.port, a.owner.strip(), a.minutes, a.note, a.force)
            print(reserved_text(rec["port"], rec))
            return 0
        if unreserve(a.port, a.owner.strip(), a.force):
            print("%s: reservation ended" % port_key(a.port))
        else:
            print("%s: not reserved" % (port_key(a.port) or a.port))
        return 0
    except PortBusy as e:
        print("%s (--force overrides)" % e.message, file=sys.stderr)
        return EXIT_BUSY
    except (ValueError, OSError) as e:
        print("error: %s" % e, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
