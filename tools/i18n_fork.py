# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
"""A fork's catalog overlays for tools/i18n.py.

core/ui/lang/<code>.po stays upstream's, byte for byte, so an upstream merge never conflicts there. The fork's
entries are in core/ui/lang/fork/<code>.po: every key the upstream catalog doesn't have, and every upstream key whose
English, translation or fuzzy mark the fork changed. The build and the checks read the two as one catalog, the
overlay's entry winning; --sync writes only the overlay. An overlay entry that comes to match the upstream catalog
(upstream took the fork's string) is dropped at the next --sync.

Without a core/ui/lang/fork directory nothing changes: i18n.py works on its catalogs alone, as upstream's does.
The CJK font: build it with --po core/ui/lang/zh.po --chars-file core/ui/lang/fork/zh.po, so the fork's glyphs are in.
"""
import os


def overlay_dir(i18n):
    return os.path.join(i18n.LANG_DIR, "fork")


def active(i18n):
    return os.path.isdir(overlay_dir(i18n))


def overlay_path(i18n, code):
    return os.path.join(overlay_dir(i18n), code + ".po")


def overlay_paths(i18n):
    """The overlays there are, for --rename"""
    if not active(i18n):
        return []
    return [p for p in (overlay_path(i18n, c) for c in i18n.catalogs()) if os.path.exists(p)]


def read_overlay(i18n, code):
    p = overlay_path(i18n, code)
    return i18n.read_po(p)[1] if os.path.exists(p) else []


def body(i18n, code, main_body):
    """The catalog the build reads: the upstream entries with the overlay's in their place, then the overlay's own"""
    if not active(i18n):
        return main_body
    over = read_overlay(i18n, code)
    keys = {k for k, _, _, _ in over}
    return over + [e for e in main_body if e[0] is None or e[0] not in keys]


def synced(i18n, code, path, source):
    """i18n.synced over the upstream catalog and the overlay as one: (headers, every entry in source order, refs)"""
    if not active(i18n):
        return i18n.synced(path, source)
    headers, main_body = i18n.read_po(path)
    merged = body(i18n, code, main_body)
    # i18n.synced reads a file: give it the merged catalog through a scratch copy of the upstream one
    tmp = overlay_path(i18n, code) + ".merged.tmp"
    try:
        i18n.write_po(tmp, headers, merged, {})
        return i18n.synced(tmp, source)
    finally:
        if os.path.exists(tmp):
            os.remove(tmp)


def overlay_entries(i18n, path, entries):
    """The entries the overlay holds: those the upstream catalog lacks or has otherwise"""
    _, main_body = i18n.read_po(path)
    main = {k: (m, s, f) for k, m, s, f in main_body if k is not None}
    return [e for e in entries if main.get(e[0]) != (e[1], e[2], e[3])]


def write(i18n, code, path, headers, entries, refs):
    """--sync: the overlay rewritten (the upstream catalog never is); True when it changed"""
    if not active(i18n):
        return i18n.write_po(path, headers, entries, refs)
    over = overlay_entries(i18n, path, entries)
    p = overlay_path(i18n, code)
    if not over:
        if os.path.exists(p):
            os.remove(p)
            return True
        return False
    return i18n.write_po(p, headers, over, refs)


def outdated(i18n, code, path, entries):
    """--check: the overlay isn't what --sync would write"""
    if not active(i18n):
        return i18n.read_po(path)[1] != entries
    return read_overlay(i18n, code) != overlay_entries(i18n, path, entries)
