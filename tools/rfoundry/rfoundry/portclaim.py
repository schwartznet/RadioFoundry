# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
"""Port claims: one program at a time on a radio's serial port, and a way to reserve a radio for a while.

Several programs (and several people's sessions) can share one computer's radios. Two of them on one port is "Access is
denied" at best; at worst a codeplug write and a firmware flash aimed at the same radio. Every tool that opens a
radio's serial port takes a claim first (docs/dev/port-claims.md):

  hold          COM60.hold in the claim directory, made with an exclusive create before the port is opened and removed
                when it is closed or the tool ends. It names the process (pid, tool, command line, start time, owner)
                and the side it runs on (Windows, a WSL distribution). While it is live no other tool opens the port;
                a stale one is taken over. Made on this side: live while its process runs, whatever the clock says,
                stale when it is gone. Made on the other side, whose pids can't be looked up here: live while its
                time stamp is fresh (a thread touches it every HEARTBEAT s) or still moves; stale when the stamp is
                TTL s old and stays put through one more heartbeat that the taker waits for.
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
/tmp/rfoundry-ports-UID elsewhere; $RFOUNDRY_CLAIM_DIR names another (tests). Under WSL it is the Windows user's
directory, through /mnt/c, and /dev/ttyS60 is claimed as COM60: Windows tools and WSL tools share their claims. A program that doesn't use these tools
(a browser on Web Serial, a terminal, the vendor's CPS) knows nothing of claims: the operating system's own refusal is
all that stops it.
"""
import argparse
import atexit
import json
import os
import re
import socket
import sys
import tempfile
import threading
import time
import uuid

EXIT_BUSY = 75          # the port is held or reserved by somebody else (BSD's EX_TEMPFAIL)
TTL = 30.0              # s without a heartbeat after which a hold is stale, whatever its pid
HEARTBEAT = 5.0         # s between a holder's touches of its files
GRACE = 2.0             # s past a heartbeat that a reader waits before a silent holder is dead
LOCK_STALE = 10.0       # s after which a take-over lock is a dead tool's
ASK_TIMEOUT = 5.0       # s cmd.exe gets to answer from WSL (it takes 0.05 s; interop that hangs never answers)
ASK_AGAIN = 300.0       # s for which a cmd.exe that hung is not asked again, by any tool of this WSL user
DEFAULT_MINUTES = 60
MAX_MINUTES = 24 * 60
TOKENS_ENV = "RFOUNDRY_CLAIM_TOKENS"     # the holds of this process and its parents: a child tool shares them

_cfg = {"tool": None, "write": True, "owner": None, "force": None}
_held = {}              # key -> Claim, this process's holds
_lock = threading.RLock()
_beat = None
_beat_paths = []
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


def wsl_distro():
    """The WSL distribution this Python runs in ("Ubuntu"), None on Windows itself and on any other system"""
    if os.name == "nt":
        return None
    d = os.environ.get("WSL_DISTRO_NAME")
    if d:
        return d
    try:
        with open("/proc/version", "r") as f:
            return "wsl" if "microsoft" in f.read().lower() else None
    except OSError:
        return None


def side():
    """Which side of the computer made a hold: "windows", "wsl:Ubuntu" or "posix". Each has its own pids, so a hold's
    pid says something only to a tool on the same side."""
    if os.name == "nt":
        return "windows"
    d = wsl_distro()
    return "wsl:" + d if d else "posix"


_run_hung = False           # a program _run started did not answer within ASK_TIMEOUT


def _run(args, cwd=None, encoding="utf-8"):
    """A program's first output line (a Windows program's, from WSL), None when it can't be run (interop off) or
    doesn't answer in ASK_TIMEOUT s (_run_hung says which)"""
    global _run_hung
    import subprocess
    try:
        r = subprocess.run(args, cwd=cwd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                           timeout=ASK_TIMEOUT)
    except subprocess.TimeoutExpired:
        _run_hung = True
        return None
    except (OSError, subprocess.SubprocessError):
        return None
    lines = r.stdout.decode(encoding, "replace").strip().splitlines()
    return lines[0].strip() if r.returncode == 0 and lines else None


def _wsl_path(win):
    """C:\\Users\\x as /mnt/c/Users/x: by the drive's usual mount, else by wslpath"""
    m = re.fullmatch(r"([A-Za-z]):[\\/](.*)", win or "")
    if m:
        p = "/mnt/%s/%s" % (m.group(1).lower(), m.group(2).replace("\\", "/"))
        if os.path.isdir(p):
            return p
    p = _run(["wslpath", "-u", win]) if win else None
    return p if p and os.path.isdir(p) else None


_windows_dir = False        # not looked for yet; None: not found


def windows_claim_dir():
    """Under WSL: the Windows user's claim directory, as this side sees it (/mnt/c/Users/x/AppData/Local/Temp/
    rfoundry-ports), so that both sides share one. Asked from cmd.exe once and remembered in ~/.cache/rfoundry; None
    when Windows can't be asked (interop off) or its directory isn't mounted: the claims are then this side's only.

    cmd.exe /u writes UTF-16: without it the answer comes in the console's code page (437, 850, 932 ...), and a user
    name with a letter outside ASCII read as UTF-8 named a directory that isn't there. A cmd.exe that hangs (interop
    present, Windows not answering) is waited for once, ASK_TIMEOUT s, not once per name tried, and not again for
    ASK_AGAIN s by any tool: until then every tool start waited 2 x 10 s."""
    global _windows_dir, _run_hung
    if _windows_dir is not False:
        return _windows_dir
    _windows_dir = None
    cache = os.path.join(os.path.expanduser("~"), ".cache", "rfoundry", "windows-claim-base")
    hung = os.path.join(os.path.dirname(cache), "windows-claim-hung")
    try:
        with open(cache, "r", encoding="utf-8") as f:
            base = f.read().strip()
    except OSError:
        base = ""
    if not base or not os.path.isdir(base):
        base = None
        try:
            ask = abs(time.time() - os.path.getmtime(hung)) >= ASK_AGAIN
        except OSError:
            ask = True
        cwd = "/mnt/c" if os.path.isdir("/mnt/c") else None      # cmd.exe complains about a Linux directory
        _run_hung = False
        for exe in ("cmd.exe", "/mnt/c/Windows/System32/cmd.exe") if ask else ():
            local = _run([exe, "/u", "/c", "echo %LOCALAPPDATA%"], cwd, "utf-16-le")
            if local and "%" not in local:
                p = _wsl_path(local)
                base = os.path.join(p, "Temp") if p and os.path.isdir(os.path.join(p, "Temp")) else None
                break
            if _run_hung:
                break                   # the same program by its full path would hang as long
        try:
            if base or _run_hung:
                os.makedirs(os.path.dirname(cache), exist_ok=True)
                with open(cache if base else hung, "w", encoding="utf-8") as f:
                    f.write(base + "\n" if base else "cmd.exe did not answer\n")
            if ask and not _run_hung and os.path.exists(hung):
                os.remove(hung)
        except OSError:
            pass
    if base:
        _windows_dir = os.path.join(base, "rfoundry-ports")
    return _windows_dir


_own_noted = False          # the note that WSL uses its own directory went out


def claim_dir():
    global _own_noted
    d = os.environ.get("RFOUNDRY_CLAIM_DIR")
    if d:
        return d
    if side() == "windows":
        base = os.environ.get("LOCALAPPDATA")
        base = os.path.join(base, "Temp") if base and os.path.isdir(os.path.join(base, "Temp")) else tempfile.gettempdir()
        return os.path.join(base, "rfoundry-ports")
    if side().startswith("wsl"):
        d = windows_claim_dir()         # one directory for the Windows tools and the WSL ones
        if d:
            return d
    run = os.environ.get("XDG_RUNTIME_DIR")
    if run and os.path.isdir(run):
        d = os.path.join(run, "rfoundry-ports")
    else:
        d = os.path.join("/tmp", "rfoundry-ports-%d" % getattr(os, "getuid", lambda: 0)())
    if side().startswith("wsl") and not _own_noted:
        # Said once by every tool, not only by the listing: two tools on one port, one on each side, is what the
        # claim is there to stop, and a tool that fell back here does not see the other side's holds
        _own_noted = True
        print("note: port claims: the Windows claim directory was not found from WSL (interop off or not answering): "
              "using WSL's own, %s; the Windows tools do not see these claims" % d, file=sys.stderr)
    return d


def port_key(port):
    """The name a port is claimed under: COM60 for com60 and \\\\.\\COM60, and under WSL for /dev/ttyS60 (the same
    device, so Windows tools and WSL tools meet on one claim); elsewhere the device behind a /dev symlink; a serial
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
    if side() == "windows":
        return p.upper()
    real = os.path.realpath(p)
    m = re.fullmatch(r"/dev/ttyS(\d+)", real) or re.fullmatch(r"/dev/ttyS(\d+)", p)
    if m and side().startswith("wsl"):  # WSL's name for Windows' COMn: one key for both sides
        return "COM%d" % int(m.group(1))
    return real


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


def same_side(rec):
    """The hold was made where this tool runs, so its pid can be looked up: the same computer and the same side of it
    (Windows and a WSL distribution share the host name and the claim directory, not their pids). A hold that doesn't
    say (an older tool's) counts as the other side's."""
    return rec.get("host") == host_name() and rec.get("side") == side()


def hold_verdict(rec, age):
    """("live" | "stale" | "silent", why). stale: its process is gone, on this side. silent: nothing here can look
    its process up and its time stamp is old by the clock; only a heartbeat that stays away proves it dead
    (still_silent), since the clock may have been stepped or the computer may have slept."""
    if age is None:
        return "stale", "no file"
    if rec is not None and same_side(rec):
        pid = int(rec.get("pid") or 0)
        if not pid_alive(pid):
            return "stale", "process %d is gone" % pid
        start = pid_start(pid)
        if start is not None and rec.get("pstart") is not None and start != rec.get("pstart"):
            return "stale", "pid %d is another process now" % pid
        return "live", "live"           # its process runs here: never taken over, whatever its time stamp says
    if abs(age) < TTL:
        return "live", "live"
    return "silent", "no heartbeat for %d s" % age if rec is not None else "an unfinished claim file"


def hold_state(rec, age):
    """"live" or why a hold is not ("process 12 is gone", "no heartbeat for 40 s")"""
    return hold_verdict(rec, age)[1]


def _wait(seconds):
    threading.Event().wait(seconds)     # by the monotonic clock; not time.sleep, which tests of the tools patch


def still_silent(path, rec):
    """A silent hold, watched for one heartbeat and a bit: True when its time stamp did not move and it is the same
    hold, so its holder is dead. The holder's touch changes the stamp whatever the clock says."""
    try:
        before = os.stat(path).st_mtime_ns
    except OSError:
        return False
    _wait(HEARTBEAT + GRACE)
    try:
        after = os.stat(path).st_mtime_ns
    except OSError:
        return False
    now, _ = _read(path)
    return after == before and (now or {}).get("token") == (rec or {}).get("token")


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
    """Remove the stale hold file `seen` was read from, and no other: under a lock file (an exclusive create, as the
    hold's own), the hold is read again and removed only when it is still the one that was judged. A hold another
    tool made meanwhile stays; whoever removed the stale one then races for the create like everybody else."""
    lock = path + ".lock"
    for _ in range(40):
        try:
            os.close(os.open(lock, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600))
            break
        except FileExistsError:
            try:
                if abs(_now() - os.stat(lock).st_mtime) > LOCK_STALE:
                    _remove(lock)       # left by a tool that died inside these few lines
                    continue
            except OSError:
                continue
            _wait(0.05)
    else:
        return
    try:
        rec, age = _read(path)
        if age is None or (rec is None and abs(age) < TTL):
            return                      # gone, or a new one being written
        if (rec or {}).get("token") == (seen or {}).get("token"):
            _remove(path)
    finally:
        _remove(lock)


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
                _snapshot()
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


def _snapshot():
    """The held files, for the heartbeat: it must not wait for _lock, which acquire() can hold for seconds"""
    global _beat_paths
    _beat_paths = [c.path for c in _held.values() if c.path]


def _install_hooks():
    """Release at exit, and the heartbeat. No signal is handled here: a tool ends on SIGTERM, SIGHUP or Ctrl+Break
    exactly as it did before claims, by its own handler or the system's. A tool killed that way leaves its hold
    behind; the next tool takes it over at once (this side: its process is gone) or after a missed heartbeat."""
    global _hooks, _beat
    if not _hooks:
        _hooks = True
        atexit.register(release_all)
    if _beat is None or not _beat.is_alive():
        _beat = threading.Thread(target=_heartbeat, name="portclaim", daemon=True)
        _beat.start()


def _heartbeat():
    tick = threading.Event()            # never set: a wait that a test's patched time.sleep can't turn into a spin
    while not tick.wait(HEARTBEAT):
        for p in _beat_paths:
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
                   "side": side(), "tool": tool or tool_name(), "cmd": command_line(), "owner": me, "since": _now(),
                   "write": bool(write), "token": token}
            for _ in range(4):
                if take:
                    try:
                        _write_new(path, rec)
                    except FileExistsError:
                        pass
                    else:
                        c = _held[key] = Claim(key, path, token)
                        _snapshot()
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
                verdict = hold_verdict(other, age)[0]
                if verdict != "live" and not take:
                    return Claim(None)          # a look only: the take decides, and waits if it has to
                if verdict == "stale" or (verdict == "silent" and still_silent(path, other)):
                    _take_over(path, other)
                    continue
                if verdict == "silent":         # it moved in the wait: the same hold's heartbeat, or another hold
                    now = _read(path)[0]
                    if (now or {}).get("token") != (other or {}).get("token"):
                        continue                # another hold now: judged from the start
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
            if clean and hold_verdict(rec, age)[0] == "stale":       # a silent one stays: only a take waits it out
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
                    where = "" if r.get("side") in (None, side()) else " on " + r["side"]
                    print("%-8s open      %s since %s (pid %s%s): %s%s" % (
                        r["port"], who(r), _when(r.get("since") or 0), r.get("pid"), where, r.get("cmd") or "?",
                        "" if r["state"] == "live" else " [%s: the next tool takes it over]" % r["state"]))
                else:
                    print("%-8s reserved  %s since %s until %s%s" % (r["port"], r.get("owner"), _when(r["since"]),
                                                                    _when(r["until"]),
                                                                    ": " + r["note"] if r.get("note") else ""))
            if not rows:
                print("no port is held or reserved")
            # Always: claims are per directory, and a tool run as another user (an elevated shell under an
            # administrator's account, a WSL started by one) has another. Two listings that name two directories
            # are two sets of claims. (WSL on its own directory: claim_dir said so on stderr)
            print("claim directory: %s" % claim_dir())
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
