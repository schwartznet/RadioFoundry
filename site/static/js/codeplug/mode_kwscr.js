// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Per-channel DMR voice privacy in the Codeplug Editor: kind 6 DMR_KW_SCR (Kenwood 15-bit scrambler) and kind 7
// DMR_BASIC_PRIVACY (Motorola / Anytone / Hytera Basic Privacy), both keyed from a type-6 DMR_KW_SCR system's traffic
// keys.
// The byte layouts match the fengcps reference build so codeplugs round-trip (docs/spec/channel-modes.md 4, the
// KW-SCR / Basic Privacy subsection). Unlike that build these channels transmit too (defaultTx).
import { grow, hex, put16, u16, unhex } from "./modebytes.js";

export const KW_SCR_KIND = 6;
export const DMR_BASIC_PRIVACY_KIND = 7;
// Algorithm ids as stored (also the firmware's dmrPrivacyType_t): 1 Motorola, 2 Anytone, 3 Kenwood, 4 Hytera
const MOTOROLA = 1, ANYTONE = 2, KENWOOD = 3;
export const HYTERA = 4;
// Hytera BP's key is octets, not a 16-bit value: 5 (40-bit), 16 (128-bit) or 32 (256-bit), as hex, first octet first
const HYTERA_BYTES = [5, 16, 32];
const basicTypes = [[MOTOROLA, "editor.kwscr.motorola"], [ANYTONE, "editor.kwscr.anytone"], [HYTERA, "editor.kwscr.hytera"]];
const keyTypes = [[KENWOOD, "editor.mode_name.DMR_KW_SCR"], ...basicTypes];
const keyRange = { [MOTOROLA]: [1, 255], [ANYTONE]: [0, 65535], [KENWOOD]: [1, 32767] };

const recordType = (key) => key.algorithm ?? KENWOOD;
const hyteraOk = (key) => typeof key === "string" && /^[0-9A-F]*$/.test(key) && HYTERA_BYTES.includes(key.length / 2) &&
	/[1-9A-F]/.test(key);	// not all zero: no keystream, the call would go clear
const validKey = (algorithm, key) => {
	if (algorithm === HYTERA) return hyteraOk(key);
	const range = keyRange[algorithm];
	return !!range && Number.isInteger(key) && key >= range[0] && key <= range[1];
};
// What was typed in the Key column: a number in the scheme's range, or Hytera's key in hex
const parseKey = (s, r, t) => {
	if (recordType(r) === HYTERA) {
		const x = s.replace(/[\s:-]/g, "").toUpperCase();
		return hyteraOk(x) ? { value: x } : { error: t("editor.err.hytera_key") };
	}
	const range = keyRange[recordType(r)], n = Number(s);
	return range && Number.isInteger(n) && n >= range[0] && n <= range[1] ? { value: n } :
		{ error: t("editor.err.range", { min: range?.[0], max: range?.[1] }) };
};
const keyOptions = (r, algorithm) => {
	const ids = new Set((r.system?.trafficKeys ?? []).filter((k) => recordType(k) === algorithm).map((k) => k.id));
	if (r.params?.keyId != null) ids.add(r.params.keyId);
	return [[null, "editor.none"], ...[...ids].sort((a, b) => a - b).map((id) => [id, String(id)])];
};
const assignment = (r, p, problem, algorithm) => {
	if (!r.system?.trafficKeys?.some((k) => recordType(k) === algorithm && k.id === p.keyId))
		problem.warn("system", "mode_no_secret");
};

export const kwScrKind = {
	id: KW_SCR_KIND, feature: "DMR_PRIVACY", systemType: KW_SCR_KIND,
	contacts: true, ownFreqs: true, defaultTx: true,
	recordFields: ["contact", "rxList", "dmrId", "colorCode", "timeslot", "dmo", "noBeep"],
	flags: {}, newParams: () => ({ keyId: null }),
	decode: (v) => ({ keyId: v?.length >= 2 ? u16(v, 0) : null }),
	encode(p, prev) {
		if (p.keyId == null) return new Uint8Array(0);
		const v = grow(prev, 2);
		put16(v, 0, p.keyId);
		return v;
	},
	// the channel transmits scrambled once a key is chosen (None: plays clear, no scrambler)
	encryptsTx: (c, p) => p?.keyId != null,
	fields: () => [{ key: "keyId", label: "editor.kwscr.id", type: "select", dynamic: true, options: (r) => keyOptions(r, KENWOOD) }],
	validate: (r, p, problem) => assignment(r, p, problem, KENWOOD),
};

export const basicPrivacyKind = {
	...kwScrKind,
	id: DMR_BASIC_PRIVACY_KIND, feature: "DMR_PRIVACY",
	newParams: () => ({ algorithm: MOTOROLA, keyId: null }),
	decode(v) {
		return { algorithm: v?.[2] ?? MOTOROLA, keyId: v?.length >= 3 ? u16(v, 0) : null };
	},
	encode(p, prev) {
		if (p.keyId == null) return new Uint8Array(0);
		const v = grow(prev, 3);
		put16(v, 0, p.keyId);
		v[2] = p.algorithm;
		return v;
	},
	fields: () => [
		{ key: "algorithm", label: "editor.kwscr.type", type: "select", options: () => basicTypes,
			write: (r, algorithm) => { r.params = { ...r.params, algorithm, keyId: null }; } },
		{ key: "keyId", label: "editor.kwscr.id", type: "select", dynamic: true,
			options: (r) => keyOptions(r, r.params?.algorithm) },
	],
	validate: (r, p, problem) => assignment(r, p, problem, p.algorithm),
};

export const kwScrSystem = {
	id: KW_SCR_KIND, feature: "DMR_PRIVACY", label: "editor.kwscr.system", conventional: true,
	idLen: 0, defaultTx: true, sharingHelp: "editor.kwscr.sharing",
	newFields: () => ({}), decode: () => ({}), encode: (_, prev) => grow(prev, 0),
	identity: () => "", classes: [], ownedKeys: () => [], fields: () => [], validate() {},
	// Record: system, algorithm (1 Motorola, 2 Anytone, 3 Kenwood, 4 Hytera), key ID (u16), flags, then the key: a u16
	// (Motorola, Anytone, Kenwood) or Hytera's 5, 16 or 32 octets
	traffic: {
		max: 256,
		labels: { title: "editor.aes.keys", add: "editor.kwscr.add", show: "editor.kwscr.show" },
		keyIdentity: (k) => `${recordType(k)}:${k.id}`,
		columns: [
			{ key: "algorithm", label: "editor.kwscr.type", type: "select", options: () => keyTypes, default: KENWOOD },
			{ key: "id", label: "editor.kwscr.id", type: "int", min: 0, max: 65535 },
			{ key: "key", label: "editor.kwscr.key", type: "int", min: (r) => keyRange[recordType(r)]?.[0] ?? 0,
				max: (r) => keyRange[recordType(r)]?.[1] ?? 0, parse: parseKey, secret: true },
		],
		decode(v) {
			const algorithm = v[1];
			if (algorithm === HYTERA) {
				const key = hex(v.subarray(5));
				return v.length > 5 && hyteraOk(key) ? { algorithm, id: u16(v, 2), key, flags: v[4] } : null;
			}
			if (v.length !== 7) return null;
			const key = u16(v, 5);
			return validKey(algorithm, key) ? { algorithm, id: u16(v, 2), key, flags: v[4] } : null;
		},
		encode(system, { id, key, algorithm = KENWOOD, flags = 0 }) {
			if (!Number.isInteger(id) || id < 0 || id > 65535 || !validKey(algorithm, key))
				throw new Error("Invalid DMR privacy key");
			const octets = algorithm === HYTERA ? unhex(key) : null;
			const v = new Uint8Array(5 + (octets ? octets.length : 2));
			v.set([system, algorithm, 0, 0, flags]);
			put16(v, 2, id);
			if (octets) v.set(octets, 5);
			else put16(v, 5, key);
			return v;
		},
	},
};
