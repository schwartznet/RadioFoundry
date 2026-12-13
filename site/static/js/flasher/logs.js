// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Submit logs (the Install page's start, app.js logsView): a running RadioFoundry radio's or BT01's own log, read over
// its USB cable on the debug link (VERSION, VIEW, then LOG from the oldest line kept), and sent with an optional note
// to the self-hosted site's server (site/server/api/logs.php), which keeps it privately and answers with a reference.
// Both copies of the site send there: GitHub Pages has no server of its own.

import { LinkError } from "./link.js";

const LOG = 0x08, VIEW = 0x09;
export const LOGS_HOST = "https://radiofoundry.schwartznet.org/";

// Where a log goes: this server when the page is on it, else the self-hosted copy's
export function logsUrl(loc = globalThis.location) {
	const here = loc && /(^|\.)schwartznet\.org$/i.test(loc.hostname) ? new URL("../../../", import.meta.url).href : LOGS_HOST;
	return new URL("api/logs.php", here).href;
}

// {device, build, text} of the device on link: its board and build, its state (VIEW) and its whole log. A firmware
// that doesn't take LOG's "from the oldest" byte (a radio, an older mic) is asked again without it
export async function readDeviceLog(link, { now = new Date() } = {}) {
	const v = await link.version();
	const dec = new TextDecoder();
	let view = "";
	// A device without VIEW (the BT01 mic) refuses it with a status: its log then has no state section
	try { view = dec.decode(await link.request(VIEW)); } catch (e) { if (!(e instanceof LinkError && e.status !== undefined)) view = `(no state: ${e.message})`; }
	let log = "", dropped = false;
	let from = Uint8Array.of(1);
	for (let i = 0; i < 128; i++) {
		let r;
		try {
			r = await link.request(LOG, from);
		} catch (e) {
			if (i === 0 && from.length && e instanceof LinkError && e.status !== undefined) { from = new Uint8Array(0); i--; continue; }
			throw e;
		}
		from = new Uint8Array(0);
		if (r.length < 5) break;
		if ((r[0] | r[1] | r[2] | r[3]) !== 0) dropped = true;
		log += dec.decode(r.subarray(5)).replace(/\r/g, "");
		if (r[4] === 0) break;
	}
	const device = String(v.board || "?");
	const build = String(v.build || v.git || "?");
	const text = `RadioFoundry ${device} log, read ${now.toISOString()}\nbuild: ${build}\n\n${view ? `---- state ----\n${view.replace(/\r/g, "").trim()}\n\n` : ""}` +
		`---- log ----\n${dropped ? "(older lines dropped: the log keeps the newest)\n" : ""}${log}`;
	return { device, build, text };
}

export class SendError extends Error {
	constructor(message, status) { super(message); this.status = status; }
}

// Sends one log; returns the server's reference. text/plain: no preflight from GitHub Pages
export async function submitLog(entry, { url = logsUrl(), fetchFn = globalThis.fetch } = {}) {
	let r;
	try {
		r = await fetchFn(url, { method: "POST", headers: { "Content-Type": "text/plain" }, mode: "cors",
			body: JSON.stringify({ device: entry.device, build: entry.build, note: entry.note || "", log: entry.text }) });
	} catch (e) {
		throw new SendError(`the server couldn't be reached (${e.message})`, 0);
	}
	let body = {};
	try { body = await r.json(); } catch (e) { /* no answer body */ }
	if (!r.ok || !body.id) throw new SendError(body.error || `the server answered ${r.status}`, r.status);
	return body.id;
}
