// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// NXDN Type-C system and site entries (docs/spec/nxdn-type-c-codeplug.md).

import { grow, u8, u16, u24, put16, put24 } from "./modebytes.js";
import { UNIT_MAX } from "./mode_nxdn.js";

// TS 1-A 6.5.2. The all-zero and all-one codes are reserved.
const limits = [
	{ system: 1022, site: 4094 },	// Global
	{ system: 131070, site: 30 },	// Local
	{ system: 16382, site: 254 },	// Regional
];
const categoryName = ["editor.nxdnc.global", "editor.nxdnc.local", "editor.nxdnc.regional"];
const categoryLetter = ["G", "L", "R"];
const groupLabel = "editor.nxdnc.site_index";
const channelMax = 1023;
const inRange = (value, min, max) => Number.isInteger(value) && value >= min && value <= max;
const readSite = (b) => ({ siteCode: u16(b, 0), rate9600: !!(u8(b, 2) & 1), direct: !!(u8(b, 2) & 2) });

export const nxdnTypeCSystem = {
	id: 7,
	label: "editor.mode_name.NXDN_TRUNK_C",
	idLen: 4,
	ownIdMax: UNIT_MAX,
	usesOwnIdForRx: true,
	ownIdHelp: "editor.nxdnc.own_id_help",
	defaultTx: false,
	noTx: () => true,
	newFields: () => ({ category: 1, systemCode: 0 }),
	decode: (b) => ({ category: u8(b, 0), systemCode: u24(b, 1) }),
	encode(f, prev) {
		const v = grow(prev, 4);
		v[0] = f.category;
		put24(v, 1, f.systemCode);
		return v;
	},
	identity: (f) => `${categoryLetter[f.category] ?? "?"}${f.systemCode.toString(16).toUpperCase()}`,
	fields: () => [
		{ key: "category", label: "editor.nxdnc.category", type: "select", options: () => categoryName.map((name, id) => [id, name]) },
		{ key: "systemCode", label: "editor.nxdnc.system_code", type: "hex", min: 1, max: 131070, digits: 5 },
	],
	classes: [
		{
			cls: 1, name: "nxdnc_sites", group: true, groupLabel, groupMax: 254,
			newEntry(rows) {
				const groups = new Set(rows.map((e) => e.group));
				let group = 0;
				while (group < 254 && groups.has(group)) group++;
				return { group, siteCode: 1, rate9600: false, direct: false };
			},
			decode: readSite,
			encode(e, body) {
				const v = grow(body, 3);
				put16(v, 0, e.siteCode);
				v[2] = (v[2] & ~3) | (e.rate9600 ? 1 : 0) | (e.direct ? 2 : 0);
				return v;
			},
			fields: [
				{ key: "siteCode", label: "editor.nxdnc.site_code", type: "int", min: 1, max: 4094 },
				{ key: "rate9600", label: "editor.nxdn.rate", type: "select",
					options: () => [[false, "editor.nxdn.rate4800"], [true, "editor.nxdn.rate9600"]] },
				{ key: "direct", label: "editor.nxdnc.assignment", type: "select",
					options: () => [[false, "editor.nxdnc.numbered"], [true, "editor.nxdnc.direct"]] },
			],
		},
		{
			cls: 0, name: "nxdnc_channels", group: true, groupLabel, groupMax: 254, control: true,
			newEntry: (rows) => ({ group: rows.at(-1)?.group ?? 0, chan: 0, rxHz: 0, txHz: 0, control: !rows.length }),
			decode: () => ({}),
			encode: (_, body) => body,	// the generic channel body is the complete record
			fields: [
				{ key: "control", label: "editor.nxdnc.control", type: "bool" },
				{ key: "chan", label: "editor.nxdnc.channel_number", type: "int", min: 0, max: channelMax },
				{ key: "rxHz", label: "editor.col.rx", type: "freq" },
				{ key: "txHz", label: "editor.col.tx", type: "freq", zero: true },
			],
		},
	],
	secret: null,
	ownedKeys: () => [],
	validate(s, f, entries, problem) {
		const limit = limits[f.category];
		if (!limit) problem.err("fields", "nxdnc_category");
		else if (!inRange(f.systemCode, 1, limit.system))
			problem.err("fields", "nxdnc_system_code", { max: limit.system });
		const sites = new Map(), siteCodes = new Set(), controls = new Set(), numbers = new Set();
		for (const site of entries.filter((e) => e.cls === 1)) {
			if (!limit || !inRange(site.siteCode, 1, limit.site))
				problem.err("entries", "nxdnc_site_code", { max: limit?.site ?? 0 });
			if (sites.has(site.group) || siteCodes.has(site.siteCode)) problem.err("entries", "nxdnc_site_duplicate");
			sites.set(site.group, site);
			siteCodes.add(site.siteCode);
		}
		if (!sites.size) problem.err("entries", "nxdnc_no_site");
		for (const e of entries.filter((e) => e.cls === 0)) {
			const site = sites.get(e.group);
			if (!site) problem.err("entries", "nxdnc_channel_site", { site: e.group });
			if (e.control) controls.add(e.group);
			if (!inRange(e.chan, e.control || site?.direct ? 0 : 1, channelMax))
				problem.err("entries", "nxdnc_channel_number");
			if (!inRange(e.rxHz, 1, 0xFFFFFFFF) || !inRange(e.txHz ?? 0, 0, 0xFFFFFFFF))
				problem.err("entries", "nxdnc_frequency");
			if (e.chan) {
				const key = `${e.group}:${e.chan}`;
				if (numbers.has(key)) problem.err("entries", "nxdnc_channel_duplicate", { channel: e.chan, site: e.group });
				numbers.add(key);
			}
		}
		for (const site of sites.values())
			if (!controls.has(site.group)) problem.err("entries", "nxdnc_site_control", { site: site.group });
	},
};

export const nxdnTypeCKind = {
	id: 8,
	systemType: 7,
	contacts: true,
	ownFreqs: false,
	defaultTx: false,
	recordFields: ["contact", "rxList", "dmrId"],
	flags: {},
	newParams: () => ({ followAll: false }),
	decode: (b) => ({ followAll: !!(u8(b, 0) & 1) }),
	encode(p, prev) {
		const v = grow(prev, 1);
		v[0] = (v[0] & ~1) | (p.followAll ? 1 : 0);
		return v;
	},
	fields: () => [{ key: "followAll", label: "editor.p25.follow_all", type: "bool" }],
	validate(c, p, problem) {
		if (c.contact?.type === "private" || (c.contact?.id ?? 0) > 0xFFFF)
			problem.err("contact", "nxdnc_group");
		if (c.dmrId > UNIT_MAX)
			problem.err("dmrId", "nxdn_unit_range", { max: UNIT_MAX });
	},
};
