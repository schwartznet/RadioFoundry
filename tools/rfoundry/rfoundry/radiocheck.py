# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
"""The destination check of the tools that write to a radio: --expect-id DMRID and --expect-uid UID.

Port names move (two cables with one serial number swap them; a radio comes back on another one), and on a bench with
several radios a flash or a codeplug write on the wrong port goes into a radio that somebody else is using. With
--expect-id or --expect-uid the tool asks the radio who it is before it writes, over the debug link on the same cable:
the DMR ID in use (GET_VIEW's dmr.own_id, docs/spec/debuglink.md 3.7) and the chip's UID (INFO_CHIP, 24 hex digits as
`rfoundry_debug.py chip` and tools/dmrid_from_uid.py print them). Another radio than the expected one: nothing is
written, exit status 76. A radio that can't say (the stock firmware, the update mode's loader, a boot stub, a
firmware without the debug link): nothing is written either, exit status 77, unless --no-id-check says to go ahead.
"""
import struct
import sys
import time

from . import debuglink

EXIT_WRONG_RADIO = 76       # the radio answered, and it is not the expected one
EXIT_NO_ANSWER = 77         # the radio can't tell who it is, and --no-id-check wasn't given
CMD_GET_VIEW, CMD_INFO_CHIP = 0x09, 0x0B
VIEW_DMR = 2                # the section with dmr.own_id


class WrongRadio(SystemExit):
    """Not the expected radio, or one that can't say. A SystemExit with the status, its line already printed."""

    def __init__(self, code, message):
        super().__init__(code)
        self.message = message

    def __str__(self):
        return self.message


def add_arguments(ap):
    ap.add_argument("--expect-id", type=int, metavar="DMRID", help="before writing, ask the radio for its DMR ID over "
                    "the debug link and refuse (exit status 76) when it is another one")
    ap.add_argument("--expect-uid", metavar="UID", help="the same with the chip's UID (24 hex digits, as "
                    "`rfoundry_debug.py chip` prints it)")
    ap.add_argument("--no-id-check", action="store_true", help="with --expect-id / --expect-uid: write also when the "
                    "radio can't tell who it is (update mode, a boot stub, the stock firmware). A radio that answers "
                    "with another ID is still refused")


def wanted(a):
    return getattr(a, "expect_id", None) is not None or bool(getattr(a, "expect_uid", None))


def normalize_uid(text):
    s = str(text).strip().replace(" ", "").replace(":", "").replace("-", "")
    if s.lower().startswith("0x"):
        s = s[2:]
    if len(s) != 24:
        raise ValueError("a UID is 24 hex digits (96 bits), got %d: %r" % (len(s), text))
    return bytes.fromhex(s).hex().upper()


def uid_text(reply):
    """INFO_CHIP's reply after the status (idcode u32, flash_kb u16, uid 3 x u32) as the tools print a UID"""
    if reply is None or len(reply) < 18:
        return None
    u0, u1, u2 = struct.unpack_from("<3I", reply, 6)
    return "%08X%08X%08X" % (u2, u1, u0)


def read_identity(request, dmr_id=True, uid=True):
    """{"dmr_id": int or None, "uid": text or None} of the radio behind request(cmd, payload), which returns a reply's
    bytes after an OK status, or None when the radio doesn't answer or refuses. dmr_id / uid False: not asked for
    (None). Only what the check needs is sent: on a stream that may not carry the debug link at all (another
    firmware in its CPS mode) every frame is bytes that firmware has to throw away."""
    out = {"dmr_id": None, "uid": None}
    if dmr_id:
        r = request(CMD_GET_VIEW, bytes([VIEW_DMR]))
        if r is not None and len(r) >= 5:
            v = debuglink.parse_kv(r[5:].decode("ascii", "replace")).get("dmr.own_id")
            if v is not None and v.isdigit():
                out["dmr_id"] = int(v)
    if uid:
        out["uid"] = uid_text(request(CMD_INFO_CHIP, b""))
    return out


def stream_requester(write, read, timeout=0.7, tries=2):
    """request() for read_identity() over a byte stream that carries the debug link: write(bytes), and read(max bytes,
    seconds) returning what arrived in that time (may be empty)."""
    seq = [0x60]

    def request(cmd, payload=b""):
        for _ in range(tries):
            seq[0] = (seq[0] + 1) & 0xFF
            write(debuglink.frame(cmd, seq[0], payload))
            buf = bytearray()
            end = time.monotonic() + timeout
            while time.monotonic() < end:
                buf += read(1100, 0.05)
                for rcmd, rseq, data in debuglink.parse_frames(bytes(buf)):
                    if rseq == seq[0] and rcmd in (cmd | 0x80, 0xFF):
                        return bytes(data[1:]) if data and data[0] == 0 and rcmd != 0xFF else None
        return None
    return request


def port_requester(s, timeout=0.7):
    """The same for an open pyserial port (its own read timeout must be short)"""
    return stream_requester(s.write, lambda n, t: s.read(n), timeout)


def verify(a, request, port="the radio", why_silent=None, out=None):
    """The check before a write. a: the parsed arguments (add_arguments). request: as read_identity() takes, or None
    when the radio is in a state that can't answer (why_silent says which). Returns the line that says who the radio
    is (None when no check was asked for); raises WrongRadio after printing its line."""
    if not wanted(a):
        return None
    out = out or (lambda text: print(text, file=sys.stderr))
    want_id = a.expect_id
    want_uid = normalize_uid(a.expect_uid) if a.expect_uid else None
    ident = (read_identity(request, want_id is not None, want_uid is not None) if request is not None else
             {"dmr_id": None, "uid": None})
    wrong = []
    if want_id is not None and ident["dmr_id"] is not None and ident["dmr_id"] != want_id:
        wrong.append("DMR ID %d, not the expected %d" % (ident["dmr_id"], want_id))
    if want_uid is not None and ident["uid"] is not None and ident["uid"] != want_uid:
        wrong.append("UID %s, not the expected %s" % (ident["uid"], want_uid))
    if wrong:
        text = "%s is %s: wrong port? Nothing was written" % (port, " and ".join(wrong))
        out(text)
        raise WrongRadio(EXIT_WRONG_RADIO, text)
    silent = [n for n, want, got in (("DMR ID", want_id, ident["dmr_id"]), ("UID", want_uid, ident["uid"]))
              if want is not None and got is None]
    if silent:
        why = why_silent or "its firmware doesn't answer the debug link (stock firmware, update mode, switched off?)"
        if not getattr(a, "no_id_check", False):
            text = ("%s can't tell its %s: %s. Nothing was written; check the radio another way, then add --no-id-check"
                    % (port, " or ".join(silent), why))
            out(text)
            raise WrongRadio(EXIT_NO_ANSWER, text)
        text = "%s: %s not checked (--no-id-check): %s" % (port, " and ".join(silent), why)
        out("note: " + text)
        return text
    seen = ["DMR ID %d" % ident["dmr_id"]] if want_id is not None else []
    seen += ["UID %s" % ident["uid"]] if want_uid is not None else []
    return "%s is %s, as expected" % (port, " and ".join(seen))
