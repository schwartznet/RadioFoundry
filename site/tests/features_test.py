# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
"""The feature list the flasher's chooser is built from (site/rfoundrysite/repo.py): what each switch needs.

    python3 site/tests/features_test.py
"""
import os
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
from rfoundrysite import repo  # noqa: E402


class Dependencies(unittest.TestCase):
	def test_or_after_a_parenthesis_is_an_any(self):
		# "needs CONFIG_APRS_AFSK=y (with FM) or CONFIG_APRS_DMR=y (with DMR)" is one of two, not both
		deps = repo.dependencies('$(error CONFIG_APRS=y needs CONFIG_APRS_AFSK=y (with FM) or CONFIG_APRS_DMR=y (with DMR))')
		self.assertEqual(deps["APRS"], {"all": [], "any": ["APRS_AFSK", "APRS_DMR"]})

	def test_no_group_needs_itself_in_a_cycle(self):
		# the chooser draws a feature under the one it needs; a cycle left a whole branch out of the list (#723)
		feats = {f["name"]: f for f in repo.features()}
		for name, f in feats.items():
			seen, todo = set(), list(f["needs"]["all"])
			while todo:
				n = todo.pop()
				if n == name:
					self.fail("%s needs itself through %s" % (name, sorted(seen)))
				if n not in seen and n in feats:
					seen.add(n)
					todo += feats[n]["needs"]["all"]



class Variants(unittest.TestCase):
	def variants(self, files):
		with tempfile.TemporaryDirectory() as root:
			os.makedirs(os.path.join(root, "config", "variants"))
			for name, text in files.items():
				with open(os.path.join(root, "config", "variants", name + ".mk"), "w", encoding="utf-8") as f:
					f.write(text)
			with mock.patch.object(repo, "ROOT", root):
				return repo.variants()

	def test_a_variant_marked_first_comes_before_the_full_build(self):
		# a fork's own preset (## first: yes) is the first card, and the flasher starts with it
		NL = chr(10)
		vs = self.variants({"amateur": NL.join(["## title: Amateur", "CONFIG_DMR_AES ?= n", ""]),
				    "offgrid": NL.join(["## title: Off Grid", "## first: yes", "# needs the internet", "CONFIG_APRS_IGATE ?= n", ""])})
		self.assertEqual([v["id"] for v in vs], ["offgrid", "full", "amateur"])
		self.assertTrue(vs[0]["first"])
		self.assertEqual(vs[0]["off"], [{"name": "APRS_IGATE", "why": "needs the internet"}])
		self.assertNotIn("first", vs[1])

	def test_without_a_mark_the_full_build_is_first(self):
		self.assertEqual([v["id"] for v in self.variants({"amateur": "## title: Amateur" + chr(10)})], ["full", "amateur"])

	def test_only_one_variant_can_be_first(self):
		with self.assertRaises(repo.SourceError):
			mark = chr(10).join(["## title: {0}", "## first: yes", ""])
			self.variants({"a": mark.format("A"), "b": mark.format("B")})


if __name__ == "__main__":
	unittest.main()
