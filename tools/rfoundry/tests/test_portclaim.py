# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
"""The port claim (rfoundry/portclaim.py), the destination check (rfoundry/radiocheck.py) and their use in the serial
tools: temp directories, fake pids, fake serial ports and fake radios. No real port is opened."""
import contextlib
import importlib
import io
import json
import os
import struct
import subprocess
import sys
import tempfile
import time
import types
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(os.path.dirname(HERE))
REPO = os.path.dirname(TOOLS)
sys.path.insert(0, os.path.dirname(HERE))

from rfoundry import debuglink, portclaim, radiocheck  # noqa: E402


def tool(name):
    """A tool script as a module (tools/, stub/), leaving sys.path as it was: the scripts add their own directories,
    and other tests here count on a path without them"""
    saved = list(sys.path)
    sys.path[:0] = [TOOLS, os.path.join(REPO, "stub")]
    try:
        return importlib.import_module(name)
    finally:
        sys.path[:] = saved


class ClaimCase(unittest.TestCase):
    """A claim directory of its own, the process's settings as a tool starts with them, every pid alive"""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.saved_env = {k: os.environ.get(k) for k in ("RFOUNDRY_CLAIM_DIR", "RFOUNDRY_OWNER", "RFOUNDRY_FORCE_PORT",
                                                         portclaim.TOKENS_ENV)}
        os.environ["RFOUNDRY_CLAIM_DIR"] = self.tmp.name
        for k in ("RFOUNDRY_OWNER", "RFOUNDRY_FORCE_PORT", portclaim.TOKENS_ENV):
            os.environ.pop(k, None)
        self.saved_cfg = dict(portclaim._cfg)
        portclaim._cfg.update(tool=None, write=True, owner=None, force=None)
        self.saved_fn = (portclaim.pid_alive, portclaim.pid_start)
        self.alive = set()
        portclaim.pid_alive = lambda pid: pid == os.getpid() or pid in self.alive
        portclaim.pid_start = lambda pid: 1000 + pid
        # the wait for a silent holder's heartbeat: recorded, never slept; on_wait plays the holder meanwhile
        self.saved_more = (portclaim._wait, portclaim.side, portclaim.wsl_distro, portclaim._run, portclaim._wsl_path,
                           portclaim._windows_dir)
        self.waits = []
        self.on_wait = None

        def wait(seconds):
            self.waits.append(seconds)
            if self.on_wait:
                self.on_wait()
        portclaim._wait = wait

    def tearDown(self):
        portclaim.release_all()
        (portclaim._wait, portclaim.side, portclaim.wsl_distro, portclaim._run, portclaim._wsl_path,
         portclaim._windows_dir) = self.saved_more
        portclaim.pid_alive, portclaim.pid_start = self.saved_fn
        portclaim._cfg.clear()
        portclaim._cfg.update(self.saved_cfg)
        for k, v in self.saved_env.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v
        self.tmp.cleanup()

    def other_hold(self, port="COM60", pid=4242, owner="alice", age=0, **kw):
        """A hold file as another process's tool would have made it, on this side unless side= says otherwise
        (side=None: a tool from before holds said their side)"""
        rec = {"port": port, "pid": pid, "pstart": 1000 + pid, "host": portclaim.host_name(),
               "side": portclaim.side(), "tool": "stubtool.py",
               "cmd": "stubtool.py %s --rfoundry-enter --write-app app.bin" % port, "owner": owner,
               "since": time.time() - 60, "write": True, "token": "feed%d" % pid}
        rec.update(kw)
        if rec["side"] is None:
            del rec["side"]
        path = os.path.join(self.tmp.name, port + ".hold")
        with open(path, "w", encoding="utf-8") as f:
            json.dump(rec, f)
        if age:
            os.utime(path, (time.time() - age, time.time() - age))
        return path

    def acquire(self, *a, **kw):
        """(claim or None, the PortBusy or None, what went to stderr)"""
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            try:
                return portclaim.acquire(*a, **kw), None, err.getvalue()
            except portclaim.PortBusy as e:
                return None, e, err.getvalue()


# a side that is not the one these tests run on: its pids are never looked up
OTHER_SIDE = "wsl:Ubuntu" if portclaim.side() == "windows" else "windows"


class TestTwoSides(ClaimCase):
    """Windows tools and WSL tools on one computer: one claim directory, one port name, two pid spaces"""

    def as_wsl(self):
        portclaim.side = lambda: "wsl:Ubuntu"
        portclaim.wsl_distro = lambda: "Ubuntu"

    def as_windows(self):
        portclaim.side = lambda: "windows"
        portclaim.wsl_distro = lambda: None

    def other_process(self):
        """Forget this process's holds without releasing them: what follows is another tool"""
        portclaim._held.clear()
        portclaim._snapshot()
        os.environ.pop(portclaim.TOKENS_ENV, None)

    def test_one_port_name(self):
        self.as_wsl()
        self.assertEqual(portclaim.port_key("/dev/ttyS60"), "COM60")
        self.assertEqual(portclaim.port_key("COM60"), "COM60")
        self.assertNotEqual(portclaim.port_key("/dev/ttyUSB0"), "COM0")      # usbipd's device is no COM port
        portclaim.side = lambda: "posix"                                    # a real Linux: ttyS60 is its own
        portclaim.wsl_distro = lambda: None
        self.assertNotEqual(portclaim.port_key("/dev/ttyS60"), "COM60")

    def test_wsl_uses_the_windows_directory(self):
        self.as_wsl()
        del os.environ["RFOUNDRY_CLAIM_DIR"]
        home = os.path.join(self.tmp.name, "home")
        local = os.path.join(self.tmp.name, "mnt-c", "Users", "me", "AppData", "Local")
        os.makedirs(os.path.join(local, "Temp"))
        saved = {k: os.environ.get(k) for k in ("HOME", "USERPROFILE", "XDG_RUNTIME_DIR")}
        os.environ["HOME"] = os.environ["USERPROFILE"] = home
        os.environ.pop("XDG_RUNTIME_DIR", None)
        asked = []

        def run(args, cwd=None, encoding="utf-8"):
            asked.append(args)
            return "C:\\Users\\me\\AppData\\Local"
        try:
            portclaim._run = run
            portclaim._wsl_path = lambda win: local if win == "C:\\Users\\me\\AppData\\Local" else None
            portclaim._windows_dir = False
            want = os.path.join(local, "Temp", "rfoundry-ports")
            self.assertEqual(portclaim.claim_dir(), want)
            self.assertEqual(portclaim.claim_dir(), want)
            self.assertEqual(len(asked), 1)                 # cmd.exe is asked once a process
            self.assertEqual(asked[0][1:], ["/u", "/c", "echo %LOCALAPPDATA%"])
            portclaim._windows_dir = False                  # the next tool: from the cache file, cmd.exe not run
            portclaim._run = lambda args, cwd=None, encoding=None: self.fail("cmd.exe was asked again")
            self.assertEqual(portclaim.claim_dir(), want)
            # interop off and nothing remembered: WSL's own directory, no error
            portclaim._windows_dir = False
            os.environ["HOME"] = os.environ["USERPROFILE"] = os.path.join(self.tmp.name, "home2")
            portclaim._run = lambda args, cwd=None, encoding=None: None
            with contextlib.redirect_stderr(io.StringIO()):
                own = portclaim.claim_dir()
                self.assertIn("rfoundry-ports", own)
                self.assertNotEqual(own, want)
                portclaim._windows_dir = False                  # cmd.exe that doesn't expand the variable
                portclaim._run = lambda args, cwd=None, encoding=None: "%LOCALAPPDATA%"
                self.assertEqual(portclaim.claim_dir(), own)
        finally:
            for k, v in saved.items():
                if v is None:
                    os.environ.pop(k, None)
                else:
                    os.environ[k] = v

    def wsl_home(self, user="me"):
        """A WSL tool with no claim directory named and nothing remembered: a home of its own, no XDG_RUNTIME_DIR.
        Returns the Windows user's AppData\\Local as WSL would see it mounted (with its Temp), and its Windows name"""
        self.as_wsl()
        saved = {k: os.environ.get(k) for k in ("RFOUNDRY_CLAIM_DIR", "HOME", "USERPROFILE", "XDG_RUNTIME_DIR")}
        flags = (portclaim._own_noted, portclaim._run_hung)

        def back():
            portclaim._own_noted, portclaim._run_hung = flags
            for k, v in saved.items():
                if v is None:
                    os.environ.pop(k, None)
                else:
                    os.environ[k] = v
        self.addCleanup(back)
        del os.environ["RFOUNDRY_CLAIM_DIR"]
        os.environ["HOME"] = os.environ["USERPROFILE"] = os.path.join(self.tmp.name, "home")
        os.environ.pop("XDG_RUNTIME_DIR", None)
        portclaim._windows_dir = False
        portclaim._own_noted = portclaim._run_hung = False
        local = os.path.join(self.tmp.name, "mnt-c", "Users", user, "AppData", "Local")
        os.makedirs(os.path.join(local, "Temp"))
        return local, "C:\\Users\\%s\\AppData\\Local" % user

    def fake_subprocess(self, answer):
        """subprocess.run as portclaim._run calls it: answer(args, timeout) gives the output bytes, or raises.
        Returns the list of calls made, (args, timeout)"""
        calls = []

        def run(args, **kw):
            calls.append((list(args), kw.get("timeout")))
            return subprocess.CompletedProcess(args, 0, stdout=answer(args, kw.get("timeout")), stderr=b"")
        saved = subprocess.run
        subprocess.run = run
        self.addCleanup(setattr, subprocess, "run", saved)
        return calls

    def test_windows_user_name_outside_ascii(self):
        # cmd.exe answers in the console's code page unless /u asks for UTF-16: a name with letters outside ASCII,
        # read as UTF-8, named no directory, and WSL quietly used its own (review 2026-11-29, L12a)
        local, win = self.wsl_home("J\u00fcrgen \u0160imi\u0107")
        portclaim._wsl_path = lambda w: local if w == win else None

        def answer(args, timeout):
            text = win + "\r\n" if "echo %LOCALAPPDATA%" in args else ""
            return text.encode("utf-16-le") if "/u" in args else text.encode("cp850", "replace")
        calls = self.fake_subprocess(answer)
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            self.assertEqual(portclaim.claim_dir(), os.path.join(local, "Temp", "rfoundry-ports"))
        self.assertEqual(err.getvalue(), "")
        self.assertEqual(len(calls), 1)

    def test_hung_cmd_is_waited_for_once(self):
        # Interop present, Windows not answering: one wait of a few seconds, not one per name of cmd.exe, not at
        # every tool start, and a note that the claims are WSL's only (L12c, L12b)
        local, win = self.wsl_home()
        portclaim._wsl_path = lambda w: local if w == win else None
        hang = [True]

        def answer(args, timeout):
            if hang[0]:
                raise subprocess.TimeoutExpired(args, timeout)
            return (win + "\r\n").encode("utf-16-le")
        calls = self.fake_subprocess(answer)
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            own = portclaim.claim_dir()
            self.assertEqual(portclaim.claim_dir(), own)        # the same process: remembered
        self.assertNotIn("mnt-c", own)
        self.assertEqual(len(calls), 1)                         # the full path would hang as long
        self.assertLessEqual(calls[0][1], 5.0)
        self.assertEqual(err.getvalue().count("\n"), 1)         # one line, once
        self.assertIn("using WSL's own, " + own, err.getvalue())
        self.assertIn("Windows tools do not see", err.getvalue())
        portclaim._windows_dir = False                          # the next tool start: not asked again so soon
        portclaim._own_noted = False
        with contextlib.redirect_stderr(err):
            self.assertEqual(portclaim.claim_dir(), own)
        self.assertEqual(len(calls), 1)
        self.assertEqual(err.getvalue().count("\n"), 2)         # but it says where its claims are
        # ASK_AGAIN later Windows answers: asked again, the shared directory from then on, the mark gone
        mark = os.path.join(self.tmp.name, "home", ".cache", "rfoundry", "windows-claim-hung")
        old = time.time() - portclaim.ASK_AGAIN - 1
        os.utime(mark, (old, old))
        hang[0] = False
        portclaim._windows_dir = False
        portclaim._own_noted = False
        with contextlib.redirect_stderr(err):
            self.assertEqual(portclaim.claim_dir(), os.path.join(local, "Temp", "rfoundry-ports"))
        self.assertEqual(len(calls), 2)
        self.assertFalse(os.path.exists(mark))
        self.assertEqual(err.getvalue().count("\n"), 2)

    def test_interop_off_is_not_a_hang(self):
        # cmd.exe that can't be started fails at once: both names are tried, nothing is remembered, the note goes out
        self.wsl_home()

        def answer(args, timeout):
            raise FileNotFoundError(args[0])
        calls = self.fake_subprocess(answer)
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            own = portclaim.claim_dir()
        self.assertEqual(len(calls), 2)
        self.assertFalse(os.path.exists(os.path.join(self.tmp.name, "home", ".cache", "rfoundry")))
        self.assertIn("using WSL's own, " + own, err.getvalue())

    def test_list_names_the_directory(self):
        # A tool run as another Windows user (an elevated shell) has another directory: the listing says which one it
        # read, with claims and without (L12b)
        rc, out, _ = TestReservation.run_cli(self, "list")
        self.assertEqual(rc, 0)
        self.assertIn("no port is held or reserved\n", out)
        self.assertIn("claim directory: %s\n" % self.tmp.name, out)
        self.alive.add(4242)
        self.other_hold("COM64")
        rc, out, _ = TestReservation.run_cli(self, "list")
        self.assertRegex(out, r"COM64 +open ")
        self.assertTrue(out.endswith("claim directory: %s\n" % self.tmp.name))
        self.assertIsInstance(json.loads(TestReservation.run_cli(self, "list", "--json")[1]), list)

    def test_wsl_hold_stops_a_windows_tool(self):
        self.as_wsl()
        c, _, _ = self.acquire("/dev/ttyS60", tool="cps_fast.py")
        rec = json.load(open(c.path, encoding="utf-8"))
        self.assertEqual((rec["port"], rec["side"]), ("COM60", "wsl:Ubuntu"))
        self.other_process()
        self.as_windows()
        portclaim.pid_alive = lambda pid: self.fail("the other side's pid %d was looked up" % pid)
        _, busy, _ = self.acquire("COM60")           # its pid means nothing here: live by its heartbeat
        self.assertIn("COM60 is in use by cps_fast.py", busy.message)
        self.assertTrue(os.path.exists(c.path))

    def test_windows_hold_stops_a_wsl_tool(self):
        self.as_windows()
        c, _, _ = self.acquire("COM60", tool="stubtool.py")
        self.other_process()
        self.as_wsl()
        portclaim.pid_alive = lambda pid: self.fail("the other side's pid %d was looked up" % pid)
        self.assertIn("COM60 is in use by stubtool.py", self.acquire("/dev/ttyS60")[1].message)

    def test_silent_other_side_is_watched_for_a_heartbeat(self):
        # an old stamp by the clock (the PC slept, the time was set), and the holder's heartbeat arrives in the wait
        path = self.other_hold(side=OTHER_SIDE, age=portclaim.TTL + 400)
        portclaim.pid_alive = lambda pid: pid == os.getpid()         # 4242 is nobody on this side

        def beat():
            st = os.stat(path)
            os.utime(path, (st.st_atime, st.st_mtime + 1))          # moved, and still old by the clock
        self.on_wait = beat
        _, busy, _ = self.acquire("COM60")
        self.assertIn("in use by alice", busy.message)
        self.assertEqual(self.waits, [portclaim.HEARTBEAT + portclaim.GRACE])
        self.assertEqual(json.load(open(path, encoding="utf-8"))["pid"], 4242)

    def test_dead_other_side_is_taken_over_after_the_wait(self):
        path = self.other_hold(side=OTHER_SIDE, age=portclaim.TTL + 5)
        c, busy, _ = self.acquire("COM60")
        self.assertIsNone(busy)
        self.assertEqual(self.waits, [portclaim.HEARTBEAT + portclaim.GRACE])      # one heartbeat was waited for
        self.assertEqual(json.load(open(path, encoding="utf-8"))["pid"], os.getpid())

    def test_fresh_other_side_is_live_without_a_wait(self):
        self.other_hold(side=OTHER_SIDE)
        self.assertIsNotNone(self.acquire("COM60")[1])
        self.assertEqual(self.waits, [])

    def test_hold_that_names_no_side_is_judged_by_heartbeat(self):
        self.other_hold(side=None)                  # from a tool before sides: maybe WSL's, its pid proves nothing
        self.assertIsNotNone(self.acquire("COM60")[1])
        self.other_hold(side=None, age=portclaim.TTL + 5)
        self.assertIsNone(self.acquire("COM60")[1])
        self.assertEqual(len(self.waits), 1)

    def test_replaced_during_the_wait_is_not_taken_over(self):
        path = self.other_hold(side=OTHER_SIDE, age=portclaim.TTL + 5)

        def replaced():                             # the silent one went, another tool took the port meanwhile
            self.alive.add(777)
            self.other_hold(pid=777, owner="carol")
        self.on_wait = replaced
        _, busy, _ = self.acquire("COM60")
        self.assertIn("in use by carol", busy.message)
        self.assertEqual(json.load(open(path, encoding="utf-8"))["pid"], 777)

    def test_looks_and_lists_never_wait(self):
        path = self.other_hold(side=OTHER_SIDE, age=portclaim.TTL + 5)
        self.other_hold("COM61")                    # this side, process gone
        self.assertIsNone(portclaim.check("COM60"))
        rows = portclaim.listing()
        self.assertEqual(self.waits, [])
        self.assertEqual([(r["port"], r["state"]) for r in rows], [("COM60", "no heartbeat for %d s" % (portclaim.TTL + 5))])
        self.assertTrue(os.path.exists(path))        # a silent hold is only removed by a tool that waited
        self.assertFalse(os.path.exists(os.path.join(self.tmp.name, "COM61.hold")))

    def test_take_over_lock(self):
        path = self.other_hold()
        lock = path + ".lock"
        open(lock, "w").close()                     # another tool is in its take-over right now
        portclaim._take_over(path, {"token": "feed4242"})
        self.assertTrue(os.path.exists(path))        # not ours to remove while it works
        self.assertGreater(len(self.waits), 5)
        os.utime(lock, (time.time() - 60, time.time() - 60))         # that tool died there
        portclaim._take_over(path, {"token": "feed4242"})
        self.assertEqual(os.listdir(self.tmp.name), [])

    def test_no_signal_handler_is_installed(self):
        import signal
        before = {n: signal.getsignal(getattr(signal, n)) for n in ("SIGTERM", "SIGHUP", "SIGBREAK", "SIGINT")
                  if hasattr(signal, n)}
        portclaim._hooks = False
        self.acquire("COM60")
        for n, h in before.items():
            self.assertIs(signal.getsignal(getattr(signal, n)), h, n)


class TestHold(ClaimCase):
    def test_port_names(self):
        self.assertEqual(portclaim.port_key("com60"), "COM60")
        self.assertEqual(portclaim.port_key("\\\\.\\COM60"), "COM60")
        self.assertEqual(portclaim.port_key("rfc2217://Host:4000"), "rfc2217://host:4000")
        for p in ("udp:192.168.7.1", "dmrip:4678512", "loop://", "", None):
            self.assertIsNone(portclaim.port_key(p), p)
        if os.name != "nt":
            self.assertEqual(portclaim.port_key("/dev/../dev/ttyUSB7"), "/dev/ttyUSB7")

    def test_hold_and_release(self):
        c, busy, _ = self.acquire("COM60", tool="t.py")
        self.assertIsNone(busy)
        path = os.path.join(self.tmp.name, "COM60.hold")
        rec = json.load(open(path, encoding="utf-8"))
        self.assertEqual((rec["pid"], rec["tool"], rec["port"]), (os.getpid(), "t.py", "COM60"))
        self.assertIn(rec["token"], os.environ[portclaim.TOKENS_ENV])
        c.release()
        self.assertFalse(os.path.exists(path))
        self.assertNotIn(rec["token"], os.environ[portclaim.TOKENS_ENV])
        c.release()                                 # once more changes nothing

    def test_same_process_opens_again(self):
        a, _, _ = self.acquire("COM60")
        b, busy, _ = self.acquire("com60")           # a port closed and opened again, or a second link object
        self.assertIsNone(busy)
        self.assertIs(a, b)
        a.release()
        self.assertTrue(os.path.exists(os.path.join(self.tmp.name, "COM60.hold")))
        b.release()
        self.assertFalse(os.path.exists(os.path.join(self.tmp.name, "COM60.hold")))

    def test_live_hold_refuses_with_one_line(self):
        self.alive.add(4242)
        self.other_hold()
        c, busy, err = self.acquire("COM60")
        self.assertIsNone(c)
        self.assertEqual(busy.code, portclaim.EXIT_BUSY)
        self.assertEqual(portclaim.EXIT_BUSY, 75)
        self.assertRegex(busy.message, r"^COM60 is in use by alice \(stubtool\.py\) since [0-9:]+ \(pid 4242\): "
                                       r"stubtool\.py COM60 --rfoundry-enter --write-app app\.bin$")
        self.assertEqual(err.count("\n"), 1)
        self.assertTrue(err.startswith(busy.message))
        self.assertTrue(os.path.exists(os.path.join(self.tmp.name, "COM60.hold")))     # theirs still

    def test_reader_is_refused_by_a_live_hold_too(self):
        self.alive.add(4242)
        self.other_hold()
        self.assertIsNotNone(self.acquire("COM60", write=False)[1])

    def test_dead_pid_is_taken_over(self):
        self.other_hold()                           # 4242 isn't running
        c, busy, _ = self.acquire("COM60")
        self.assertIsNone(busy)
        rec = json.load(open(os.path.join(self.tmp.name, "COM60.hold"), encoding="utf-8"))
        self.assertEqual(rec["pid"], os.getpid())
        self.assertEqual([n for n in os.listdir(self.tmp.name) if "stale" in n], [])

    def test_live_pid_on_this_side_is_never_taken_over(self):
        self.alive.add(4242)
        path = self.other_hold(age=portclaim.TTL + 500)      # the PC slept, or the clock was stepped: its process runs
        _, busy, _ = self.acquire("COM60")
        self.assertIn("in use by alice", busy.message)
        self.assertEqual(self.waits, [])
        self.assertEqual(json.load(open(path, encoding="utf-8"))["pid"], 4242)
        os.utime(path, (time.time() + 9000, time.time() + 9000))     # a stamp from the future, the clock stepped back
        self.assertIsNotNone(self.acquire("COM60")[1])

    def test_reused_pid_is_taken_over(self):
        self.alive.add(4242)
        self.other_hold(pstart=7)                   # pid 4242 is another process now
        self.assertIsNone(self.acquire("COM60")[1])

    def test_other_computers_hold_lives_by_its_heartbeat(self):
        self.other_hold(host="elsewhere")           # its pid can't be looked up here
        self.assertIsNotNone(self.acquire("COM60")[1])
        portclaim.release_all()
        self.other_hold(host="elsewhere", age=portclaim.TTL + 5)
        self.assertIsNone(self.acquire("COM60")[1])

    def test_unfinished_file_is_live_while_fresh(self):
        path = os.path.join(self.tmp.name, "COM60.hold")
        open(path, "w").close()                     # created, not written yet
        _, busy, _ = self.acquire("COM60")
        self.assertIn("COM60 is in use", busy.message)
        os.utime(path, (time.time() - 100, time.time() - 100))
        self.assertIsNone(self.acquire("COM60")[1])

    def test_force(self):
        self.alive.add(4242)
        path = self.other_hold()
        c, busy, err = self.acquire("COM60", force=True)
        self.assertIsNone(busy)
        self.assertIn("going ahead (--force-port)", err)
        c.release()
        self.assertEqual(json.load(open(path, encoding="utf-8"))["pid"], 4242)      # their file is not ours to remove
        os.environ["RFOUNDRY_FORCE_PORT"] = "1"
        self.assertIsNone(self.acquire("COM60")[1])

    def test_parents_hold_is_shared(self):
        self.alive.add(4242)
        path = self.other_hold()
        os.environ[portclaim.TOKENS_ENV] = "feed4242"        # as a child of the tool that holds the port
        c, busy, err = self.acquire("COM60")
        self.assertIsNone(busy)
        self.assertEqual(err, "")
        c.release()
        self.assertTrue(os.path.exists(path))

    def test_take_over_puts_back_a_new_hold(self):
        self.alive.add(4242)
        path = self.other_hold()
        portclaim._take_over(path, {"token": "an older one"})        # judged stale, replaced before the rename
        self.assertEqual(json.load(open(path, encoding="utf-8"))["pid"], 4242)
        self.assertEqual(os.listdir(self.tmp.name), ["COM60.hold"])

    def test_heartbeat_touches_the_file(self):
        saved = portclaim.HEARTBEAT
        portclaim.HEARTBEAT = 0.05
        try:
            portclaim._beat = None                  # a thread with the short period
            c, _, _ = self.acquire("COM61")
            old = time.time() - 20
            os.utime(c.path, (old, old))
            end = time.time() + 3
            while time.time() < end and os.stat(c.path).st_mtime < old + 10:
                time.sleep(0.05)
            self.assertGreater(os.stat(c.path).st_mtime, old + 10)
        finally:
            portclaim.HEARTBEAT = saved
            portclaim._beat = None

    def test_unusable_directory_turns_claims_off(self):
        blocker = os.path.join(self.tmp.name, "file")
        open(blocker, "w").close()
        os.environ["RFOUNDRY_CLAIM_DIR"] = os.path.join(blocker, "sub")
        portclaim._warned = False
        c, busy, err = self.acquire("COM60")
        self.assertIsNone(busy)
        self.assertIn("port claims are off", err)
        c.release()

    def test_check_takes_nothing(self):
        self.assertIsNone(portclaim.check("COM60"))
        self.assertEqual(os.listdir(self.tmp.name), [])
        self.alive.add(4242)
        self.other_hold()
        self.assertIn("in use by alice", portclaim.check("COM60"))


class TestReservation(ClaimCase):
    def test_writer_refused_reader_told(self):
        portclaim.reserve("COM60", "alice", 30, "OTAR soak, don't flash")
        c, busy, err = self.acquire("COM60", write=True, owner="bob")
        self.assertEqual(busy.code, 75)
        self.assertRegex(busy.message, r"^COM60 is reserved by alice since [0-9: -]+ until [0-9: -]+: OTAR soak, don't flash$")
        self.assertFalse(os.path.exists(os.path.join(self.tmp.name, "COM60.hold")))
        c, busy, err = self.acquire("COM60", write=False, owner="bob")
        self.assertIsNone(busy)
        self.assertEqual(err.count("\n"), 1)
        self.assertIn("reserved by alice", err)
        self.assertIn("this command only reads", err)

    def test_nobody_is_not_the_owner(self):
        portclaim.reserve("COM60", "alice", 30)
        self.assertIsNotNone(self.acquire("COM60")[1])               # no --owner, no $RFOUNDRY_OWNER

    def test_owner_works_as_usual(self):
        portclaim.reserve("COM60", "alice", 30)
        os.environ["RFOUNDRY_OWNER"] = "alice"
        c, busy, err = self.acquire("COM60")
        self.assertIsNone(busy)
        self.assertEqual(err, "")
        c.release()
        os.environ["RFOUNDRY_OWNER"] = "bob"
        portclaim.configure(owner="alice")          # --owner wins over the environment
        self.assertIsNone(self.acquire("COM60")[1])

    def test_force_and_expiry(self):
        rec = portclaim.reserve("COM60", "alice", 30)
        c, busy, err = self.acquire("COM60", owner="bob", force=True)
        self.assertIsNone(busy)
        self.assertIn("going ahead", err)
        c.release()
        rec["until"] = time.time() - 1
        with open(os.path.join(self.tmp.name, "COM60.reserve"), "w", encoding="utf-8") as f:
            json.dump(rec, f)
        self.assertIsNone(self.acquire("COM60", owner="bob")[1])
        self.assertFalse(os.path.exists(os.path.join(self.tmp.name, "COM60.reserve")))

    def test_reserve_rules(self):
        portclaim.reserve("COM60", "alice", 30)
        with self.assertRaises(portclaim.PortBusy):
            portclaim.reserve("COM60", "bob", 30)
        first = portclaim.reservation("COM60")
        again = portclaim.reserve("COM60", "alice", 90, "longer")    # the owner renews
        self.assertEqual(again["since"], first["since"])
        self.assertGreater(again["until"], first["until"])
        self.assertEqual(portclaim.reserve("COM60", "bob", 5, force=True)["owner"], "bob")
        with self.assertRaises(portclaim.PortBusy):
            portclaim.unreserve("COM60", "alice")
        self.assertTrue(portclaim.unreserve("COM60", "bob"))
        self.assertFalse(portclaim.unreserve("COM60", "bob"))
        for bad in (dict(owner=""), dict(owner="x", minutes=0), dict(owner="x", minutes=10 ** 6)):
            with self.assertRaises(ValueError):
                portclaim.reserve("COM60", **bad)
        self.alive.add(4242)
        self.other_hold("COM61", owner="alice")      # open in alice's tool right now
        with self.assertRaises(portclaim.PortBusy):
            portclaim.reserve("COM61", "bob", 5)
        portclaim.reserve("COM61", "alice", 5)

    def run_cli(self, *argv):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            rc = portclaim.main(list(argv))
        return rc, out.getvalue(), err.getvalue()

    def test_cli(self):
        self.assertEqual(self.run_cli("list")[0], 0)
        self.assertEqual(self.run_cli("claim", "COM60")[0], 2)       # nobody named
        rc, out, _ = self.run_cli("claim", "COM60", "--owner", "alice", "--minutes", "20", "--note", "soak")
        self.assertEqual(rc, 0)
        self.assertIn("COM60 is reserved by alice", out)
        self.alive.add(4242)
        self.other_hold("COM64", owner="")
        self.other_hold("COM67", pid=5151)           # stale: listed nowhere, and cleaned
        rc, out, _ = self.run_cli("list")
        self.assertRegex(out, r"COM60 +reserved +alice since .* until .*: soak")
        self.assertRegex(out, r"COM64 +open +stubtool\.py since .* \(pid 4242\)")
        self.assertNotIn("COM67", out)
        self.assertFalse(os.path.exists(os.path.join(self.tmp.name, "COM67.hold")))
        rows = json.loads(self.run_cli("list", "--json")[1])
        self.assertEqual(sorted((r["port"], r["kind"]) for r in rows), [("COM60", "reservation"), ("COM64", "hold")])
        rc, _, err = self.run_cli("claim", "COM60", "--owner", "bob")
        self.assertEqual(rc, 75)
        self.assertIn("reserved by alice", err)
        self.assertEqual(self.run_cli("release", "COM60", "--owner", "bob")[0], 75)
        self.assertEqual(self.run_cli("release", "COM60", "--owner", "alice")[0], 0)
        self.assertIsNone(portclaim.reservation("COM60"))


class TestProcesses(ClaimCase):
    """Real processes and the real pid checks: a child tool that holds a port and then ends without releasing it"""

    CHILD = ("import os, sys, time\n"
             "sys.path.insert(0, %r)\n"
             "from rfoundry import portclaim\n"
             "portclaim.acquire('COM77', tool='child.py')\n"
             "print('held', flush=True)\n"
             "sys.stdin.read()\n"
             "os._exit(0)\n" % os.path.dirname(HERE))       # no atexit: as a killed tool

    def test_child_holds_then_dies(self):
        portclaim.pid_alive, portclaim.pid_start = self.saved_fn
        env = dict(os.environ)
        env.pop(portclaim.TOKENS_ENV, None)
        p = subprocess.Popen([sys.executable, "-c", self.CHILD], stdin=subprocess.PIPE, stdout=subprocess.PIPE, env=env)
        try:
            self.assertEqual(p.stdout.readline().strip(), b"held")
            self.assertTrue(portclaim.pid_alive(p.pid))
            self.assertIsNotNone(portclaim.pid_start(os.getpid()) if os.name == "nt" or sys.platform == "linux" else 1)
            _, busy, _ = self.acquire("COM77")
            self.assertIn("in use by child.py", busy.message)
            self.assertIn("(pid %d)" % p.pid, busy.message)
        finally:
            p.stdin.close()
            p.wait(10)
            p.stdout.close()
        self.assertFalse(portclaim.pid_alive(p.pid))
        self.assertTrue(os.path.exists(os.path.join(self.tmp.name, "COM77.hold")))     # left behind
        self.assertIsNone(self.acquire("COM77")[1])                                    # and taken over

    def test_tool_exit_releases(self):
        code = ("import sys\nsys.path.insert(0, %r)\nfrom rfoundry import portclaim\n"
                "portclaim.acquire('COM78')\nsys.exit(3)\n" % os.path.dirname(HERE))
        self.assertEqual(subprocess.run([sys.executable, "-c", code]).returncode, 3)
        self.assertEqual(os.listdir(self.tmp.name), [])

    def test_refused_tool_exits_75(self):
        portclaim.reserve("COM79", "alice", 5)
        code = ("import sys\nsys.path.insert(0, %r)\nfrom rfoundry import portclaim\n"
                "portclaim.acquire('COM79')\nprint('opened')\n" % os.path.dirname(HERE))
        r = subprocess.run([sys.executable, "-c", code], capture_output=True, text=True)
        self.assertEqual(r.returncode, 75)
        self.assertEqual(r.stdout, "")
        self.assertEqual(len(r.stderr.strip().splitlines()), 1)
        self.assertIn("COM79 is reserved by alice", r.stderr)


# ── the destination check ──

def dl_reply(cmd, seq, status, data=b""):
    return debuglink.frame(cmd | 0x80, seq, bytes([status]) + data)


class FakeRadio:
    """The debug link's side of a byte stream: GET_VIEW's dmr section with own_id, INFO_CHIP with the UID. Other
    commands (and all of them with answers=False) get the unknown command status, as a firmware without them gives."""

    UID_WORDS = (0x68455CAF, 0x2855394B, 0x401065E4)     # u0, u1, u2 of UID 401065E42855394B68455CAF

    def __init__(self, dmr_id=4678512, answers=True, silent=False):
        self.dmr_id, self.answers, self.silent = dmr_id, answers, silent
        self.out = bytearray()
        self.wrote = bytearray()

    def write(self, b):
        self.wrote += b
        if self.silent:
            return
        for cmd, seq, payload in debuglink.parse_frames(bytes(b)):
            if self.answers and cmd == radiocheck.CMD_GET_VIEW and payload[:1] == bytes([radiocheck.VIEW_DMR]):
                text = "section=dmr\ndmr.built=1\ndmr.own_id=%d\ndmr.cc=1\n" % self.dmr_id
                self.out += dl_reply(cmd, seq, 0, struct.pack("<IB", 1234, 3) + text.encode())
            elif self.answers and cmd == radiocheck.CMD_INFO_CHIP:
                self.out += dl_reply(cmd, seq, 0, struct.pack("<IH3I", 0x413, 1024, *self.UID_WORDS) + bytes(12))
            else:
                self.out += dl_reply(cmd, seq, 2)

    def read(self, n=1, timeout=0):
        r = bytes(self.out[:n])
        del self.out[:n]
        return r

    def request(self):
        return radiocheck.stream_requester(self.write, self.read, timeout=0.05, tries=1)


def args(**kw):
    a = types.SimpleNamespace(expect_id=None, expect_uid=None, no_id_check=False)
    a.__dict__.update(kw)
    return a


class TestRadioCheck(unittest.TestCase):
    UID = "401065E42855394B68455CAF"

    def verify(self, a, radio, **kw):
        said = []
        try:
            return radiocheck.verify(a, radio.request() if radio else None, "COM60", out=said.append, **kw), None, said
        except radiocheck.WrongRadio as e:
            return None, e, said

    def test_no_check_asked_sends_nothing(self):
        r = FakeRadio()
        self.assertEqual(self.verify(args(), r)[:2], (None, None))
        self.assertEqual(r.wrote, b"")

    def test_identity(self):
        self.assertEqual(radiocheck.read_identity(FakeRadio().request()), {"dmr_id": 4678512, "uid": self.UID})
        self.assertEqual(radiocheck.read_identity(FakeRadio(answers=False).request()), {"dmr_id": None, "uid": None})
        self.assertEqual(radiocheck.read_identity(FakeRadio(silent=True).request()), {"dmr_id": None, "uid": None})

    def test_right_radio(self):
        text, bad, said = self.verify(args(expect_id=4678512, expect_uid="4010 65e4-2855394b:68455caf"), FakeRadio())
        self.assertIsNone(bad)
        self.assertEqual(text, "COM60 is DMR ID 4678512 and UID %s, as expected" % self.UID)
        self.assertEqual(said, [])

    def test_wrong_radio(self):
        _, bad, said = self.verify(args(expect_id=4675810), FakeRadio())
        self.assertEqual(bad.code, 76)
        self.assertEqual(said, ["COM60 is DMR ID 4678512, not the expected 4675810: wrong port? Nothing was written"])
        _, bad, _ = self.verify(args(expect_uid="401065E42B0B2D4B6B1B48AF", no_id_check=True), FakeRadio())
        self.assertEqual(bad.code, 76)              # --no-id-check never passes a radio that says it is another one

    def test_radio_that_cant_tell(self):
        for radio in (FakeRadio(answers=False), FakeRadio(silent=True), None):
            _, bad, said = self.verify(args(expect_id=4678512), radio)
            self.assertEqual(bad.code, 77)
            self.assertIn("can't tell its DMR ID", said[0])
            self.assertIn("--no-id-check", said[0])
            text, bad, said = self.verify(args(expect_id=4678512, no_id_check=True), radio)
            self.assertIsNone(bad)
            self.assertIn("not checked (--no-id-check)", text)
        _, bad, said = self.verify(args(expect_id=1), None, why_silent="a radio in update mode runs its loader")
        self.assertIn("a radio in update mode runs its loader", said[0])

    def test_only_what_was_asked_for_is_sent(self):
        # Review L11 (wave 1): the stream may be another firmware, which has to throw every frame away. --expect-id
        # alone sent INFO_CHIP too (two questions, each with its retry: four frames into a silent radio)
        def sent(radio):
            return [cmd for cmd, _, _ in debuglink.parse_frames(bytes(radio.wrote))]
        for radio in (FakeRadio(), FakeRadio(silent=True)):
            self.verify(args(expect_id=4678512), radio)
            self.assertEqual(sent(radio), [radiocheck.CMD_GET_VIEW])
        for radio in (FakeRadio(), FakeRadio(silent=True)):
            self.verify(args(expect_uid=self.UID), radio)
            self.assertEqual(sent(radio), [radiocheck.CMD_INFO_CHIP])
        radio = FakeRadio()
        self.assertIsNone(self.verify(args(expect_id=4678512, expect_uid=self.UID), radio)[1])
        self.assertEqual(sent(radio), [radiocheck.CMD_GET_VIEW, radiocheck.CMD_INFO_CHIP])

    def test_bad_uid_argument(self):
        with self.assertRaises(ValueError):
            radiocheck.normalize_uid("1234")


# ── the tools ──

class FakeSerialModule:
    """pyserial for a tool: every open is recorded with the claim files there at that moment; the port is a FakeRadio"""

    class SerialException(Exception):
        pass

    def __init__(self, claim_dir):
        self.claim_dir = claim_dir
        self.opens = []
        self.radio = FakeRadio()

    def serial_for_url(self, port, *a, **kw):
        self.opens.append((port, sorted(os.listdir(self.claim_dir))))
        radio = self.radio

        class Port:
            in_waiting = 0
            timeout = 0.02
            write = staticmethod(radio.write)
            read = staticmethod(radio.read)

            def reset_input_buffer(self):
                pass

            def close(self):
                pass
        return Port()

    Serial = serial_for_url


class TestDebugTool(ClaimCase):
    def setUp(self):
        super().setUp()
        rfoundry_debug = tool("rfoundry_debug")
        self.rd = rfoundry_debug
        self.saved_serial = rfoundry_debug.serial
        self.fake = rfoundry_debug.serial = FakeSerialModule(self.tmp.name)

    def tearDown(self):
        self.rd.serial = self.saved_serial
        super().tearDown()

    def run_tool(self, *argv):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            try:
                rc = self.rd.main(list(argv))
            except SystemExit as e:
                rc = e.code
        return rc, out.getvalue(), err.getvalue()

    def test_link_claims_before_open_and_releases(self):
        link = self.rd.DebugLink("COM60")
        self.assertEqual(self.fake.opens, [("COM60", ["COM60.hold"])])      # claimed first, then opened
        link.close()
        self.assertEqual(os.listdir(self.tmp.name), [])

    def test_given_port_object_claims_nothing(self):
        self.rd.DebugLink("COM60", s=object())
        self.assertEqual(os.listdir(self.tmp.name), [])

    def test_busy_port_is_never_opened(self):
        self.alive.add(4242)
        self.other_hold()
        rc, _, err = self.run_tool("--port", "COM60", "view", "--section", "dmr")
        self.assertEqual(rc, 75)
        self.assertIn("COM60 is in use by alice (stubtool.py)", err)
        self.assertEqual(self.fake.opens, [])

    def test_reserved_radio_reads_but_takes_no_key(self):
        portclaim.reserve("COM60", "alice", 30, "soak")
        rc, out, err = self.run_tool("--port", "COM60", "view", "--section", "dmr")
        self.assertEqual(rc, 0)
        self.assertIn("dmr.own_id=4678512", out)
        self.assertIn("reserved by alice", err)
        self.assertIn("this command only reads", err)
        sent = len(self.fake.radio.wrote)
        for cmd in (["key", "ok"], ["reboot"], ["storage", "claim"], ["radio", "channel", "+1"]):
            rc, _, err = self.run_tool("--port", "COM60", *cmd)
            self.assertEqual(rc, 75, cmd)
            self.assertIn("COM60 is reserved by alice", err)
        self.assertEqual(len(self.fake.radio.wrote), sent)                   # not a byte reached the radio
        self.assertEqual(len(self.fake.opens), 1)
        rc, _, err = self.run_tool("--port", "COM60", "--owner", "alice", "key", "back")
        self.assertNotEqual(rc, 75)                  # the owner's key goes out (the fake then gives no KEY answer)
        self.assertGreater(len(self.fake.radio.wrote), sent)
        self.assertEqual(os.listdir(self.tmp.name), ["COM60.reserve"])       # the hold is gone with the tool


class TestStubtool(ClaimCase):
    def setUp(self):
        super().setUp()
        stubtool = tool("stubtool")
        tool("f4stub")                              # stubtool.main imports it by name
        self.st = stubtool

    def test_what_changes_the_radio(self):
        def a(**kw):
            base = dict(write_app=None, write_q128=None, write_secreg=None, write_test=None, boot=None, led_test=False,
                        led_seq=None, attach=False)
            base.update(kw)
            return types.SimpleNamespace(**base)
        self.assertTrue(self.st.changes_radio(a(write_app="app.bin", attach=True)))
        self.assertTrue(self.st.changes_radio(a(boot="reset", attach=True)))
        self.assertTrue(self.st.changes_radio(a()))                  # loading the stub takes the radio over
        self.assertFalse(self.st.changes_radio(a(attach=True)))      # reads from a stub that is up

    def test_open_port_claims(self):
        fake = FakeSerialModule(self.tmp.name)
        self.st.open_port(fake, "COM60")
        self.assertEqual(fake.opens, [("COM60", ["COM60.hold"])])
        portclaim.release_all()
        portclaim.reserve("COM60", "alice", 30)
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(portclaim.PortBusy):
            self.st.open_port(fake, "COM60")
        self.assertEqual(len(fake.opens), 1)

    def expect(self, radio, **kw):
        a = args(**dict(dict(rfoundry_enter=True, port="COM60"), **kw))
        r = self.st.Radio.__new__(self.st.Radio)     # the debug link request alone, no stub
        r.port = types.SimpleNamespace(write=radio.write, read=radio.read, reset_input_buffer=lambda: None)
        r.set_timeout = lambda t: None
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            try:
                return self.st.expect_radio(a, r), None, err.getvalue()
            except radiocheck.WrongRadio as e:
                return None, e, err.getvalue()

    def test_expect_id_over_the_debug_link(self):
        radio = FakeRadio()
        text, bad, _ = self.expect(radio, expect_id=4678512)
        self.assertIsNone(bad)
        self.assertEqual(text, "COM60 is DMR ID 4678512, as expected")
        _, bad, err = self.expect(radio, expect_id=4674131)
        self.assertEqual(bad.code, 76)
        self.assertIn("COM60 is DMR ID 4678512, not the expected 4674131", err)

    def test_expect_id_in_the_stub(self):
        radio = FakeRadio()
        _, bad, err = self.expect(radio, expect_id=4678512, rfoundry_enter=False)
        self.assertEqual(bad.code, 77)
        self.assertIn("--no-id-check", err)
        self.assertEqual(radio.wrote, b"")           # nothing is sent to a boot ROM or a stub
        text, bad, _ = self.expect(radio, expect_id=4678512, rfoundry_enter=False, no_id_check=True)
        self.assertIsNone(bad)

    def test_main_checks_before_the_stub_goes_in(self):
        image = os.path.join(self.tmp.name, "app.bin")
        with open(image, "wb") as f:
            f.write(bytes(4096))
        fake = FakeSerialModule(self.tmp.name)
        fake.SerialTimeoutException = fake.SerialException
        saved = sys.modules.get("serial")
        sys.modules["serial"] = fake
        # any radio this tool's own stub serves: the check comes before anything of the board is used
        board = sorted(b.id for b in self.st.rfoundryboards.BOARDS.values()
                       if b.stub and b.stub["tool"] == "stubtool")[0]
        try:
            err = io.StringIO()
            with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
                with self.assertRaises(SystemExit) as cm:
                    self.st.main(["COM60", "--rfoundry-enter", "--board", board, "--write-app", image,
                                  "--expect-id", "4675810"])
        finally:
            if saved is None:
                del sys.modules["serial"]
            else:
                sys.modules["serial"] = saved
        self.assertEqual(cm.exception.code, 76)
        self.assertIn("not the expected 4675810", err.getvalue())
        sent = [cmd for cmd, _, _ in debuglink.parse_frames(bytes(fake.radio.wrote))]
        self.assertEqual(sent, [radiocheck.CMD_GET_VIEW, radiocheck.CMD_INFO_CHIP][:len(sent)])    # no STUB command


class TestCpsTools(ClaimCase):
    def test_transport_claims_and_releases(self):
        cps_client = tool("cps_client")
        fake = FakeSerialModule(self.tmp.name)
        saved = sys.modules.get("serial")
        sys.modules["serial"] = fake
        try:
            t = cps_client.SerialTransport("COM60")
            self.assertEqual(fake.opens, [("COM60", ["COM60.hold"])])
            t.close()
            self.assertEqual(os.listdir(self.tmp.name), [])
            portclaim.reserve("COM60", "alice", 30)
            portclaim.configure(write=False)         # info, read, verify
            with contextlib.redirect_stderr(io.StringIO()):
                cps_client.SerialTransport("COM60").close()
            portclaim.configure(write=True)          # write
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(portclaim.PortBusy):
                cps_client.SerialTransport("COM60")
            self.assertEqual(len(fake.opens), 2)
        finally:
            if saved is None:
                del sys.modules["serial"]
            else:
                sys.modules["serial"] = saved

    def test_destination_check_on_the_cps_stream(self):
        cps_client = tool("cps_client")
        radio = FakeRadio()
        a = args(expect_id=4678512)
        self.assertEqual(cps_client.check_destination(a, radio, "COM60"), "COM60 is DMR ID 4678512, as expected")
        self.assertIsNone(cps_client.check_destination(args(), radio, "COM60"))
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(radiocheck.WrongRadio) as cm:
            cps_client.check_destination(args(expect_id=1), radio, "COM60")
        self.assertEqual(cm.exception.code, 76)

    def test_parsers_take_the_options(self):
        cps_client = tool("cps_client")
        cps_fast = tool("cps_fast")
        for mod in (cps_client, cps_fast):
            err = io.StringIO()
            with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
                with self.assertRaises(SystemExit) as cm:
                    mod.main(["--owner", "x", "--force-port", "write", "--expect-id", "1", "--expect-uid", "2",
                               "--no-id-check", "--help"])
            self.assertEqual(cm.exception.code, 0, err.getvalue())


class TestSerialLoader(ClaimCase):
    def test_update_mode_cant_tell(self):
        serial_loader = tool("serial_loader")
        image = os.path.join(self.tmp.name, "fw.bin")
        with open(image, "wb") as f:
            f.write(bytes(8192))
        model = sorted(serial_loader.MODELS)[0]
        err = io.StringIO()
        with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
            with self.assertRaises(SystemExit) as cm:
                serial_loader.main(["--model", model, image, "--port", "COM250", "--yes", "--expect-id", "4678512"])
        self.assertEqual(cm.exception.code, 77)
        self.assertIn("update mode", err.getvalue())
        self.assertEqual(os.listdir(self.tmp.name), ["fw.bin"])      # the port was never claimed, let alone opened


if __name__ == "__main__":
    unittest.main(verbosity=1)
