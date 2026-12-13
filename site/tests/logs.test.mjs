// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Submit logs (static/js/flasher/logs.js): a device's log read whole over the debug link (a mic that takes LOG's
// "from the oldest" byte, a radio that refuses it and is asked again without), and the send to the server. Run with
// site/tests/run.sh.

import { test } from "node:test";
import assert from "node:assert/strict";

import { readDeviceLog, submitLog, logsUrl, SendError, LOGS_HOST } from "../static/js/flasher/logs.js";
import { Link, frame, parseFrames } from "../static/js/flasher/link.js";
import { concat } from "../static/js/flasher/bytes.js";

// A device on its debug link: VERSION, VIEW and LOG in parts. fromByte: it takes LOG 01 (else status 2 for a payload)
function device({ board = "BT01", build = "BT01 mic test firmware Alpha 70", fromByte = true, view = true, parts = ["[1.0] a\r\n", "[2.0] b\r\n"], dropped = 0 } = {}) {
	const d = { logAt: 0, asked: [] };
	const s = {
		buf: new Uint8Array(0),
		clear() { this.buf = new Uint8Array(0); },
		take(n) { this.buf = this.buf.slice(n); },
		async write(b) {
			for (const f of parseFrames(b)) {
				const reply = (body, st = 0) => { s.buf = concat(s.buf, frame(f.cmd | 0x80, f.seq, Uint8Array.of(st, ...body))); };
				if (f.cmd === 0x02) reply(new TextEncoder().encode(`board=${board}\nbuild=${build}\n`));
				else if (f.cmd === 0x09) view ? reply(new TextEncoder().encode("state=run\r\n")) : reply([], 2);
				else if (f.cmd === 0x08) {
					d.asked.push([...f.payload]);
					if (f.payload.length && !fromByte) { reply([], 2); continue; }
					if (f.payload[0] === 1) d.logAt = 0;
					const i = d.logAt++;
					const text = new TextEncoder().encode(parts[i] || "");
					reply([i === 0 ? dropped : 0, 0, 0, 0, i + 1 < parts.length ? 1 : 0, ...text]);
				}
			}
		},
	};
	return { d, link: new Link(s, { timeout: 500 }) };
}

test("logs: a mic's whole log, its state and build, from the oldest line", async () => {
	const { d, link } = device({ dropped: 1 });
	const r = await readDeviceLog(link, { now: new Date("2026-12-13T21:00:00Z") });
	assert.equal(r.device, "BT01");
	assert.match(r.build, /Alpha 70/);
	assert.match(r.text, /^RadioFoundry BT01 log, read 2026-12-13T21:00:00.000Z\nbuild: BT01 mic test firmware Alpha 70/);
	assert.match(r.text, /---- state ----\nstate=run\n/);
	assert.match(r.text, /older lines dropped/);
	assert.match(r.text, /\[1\.0\] a\n\[2\.0\] b\n$/);
	assert.doesNotMatch(r.text, /\r/);
	assert.deepEqual(d.asked, [[1], []]);
});

test("logs: a device without a state view (the mic) gives no state section", async () => {
	const { link } = device({ view: false });
	const r = await readDeviceLog(link);
	assert.doesNotMatch(r.text, /state|status/);
	assert.match(r.text, /---- log ----\n\[1\.0\] a\n/);
});

test("logs: a radio that refuses the from-the-oldest byte is asked again without it", async () => {
	const { d, link } = device({ board: "D578UV", build: "8cd2e7d0", fromByte: false, parts: ["[5.0] radio\r\n"] });
	const r = await readDeviceLog(link);
	assert.equal(r.device, "D578UV");
	assert.match(r.text, /\[5\.0\] radio\n$/);
	assert.deepEqual(d.asked, [[1], []]);
});

test("logs: sent as text/plain JSON; the server's reference comes back", async () => {
	let seen;
	const fetchFn = async (url, opts) => { seen = { url, ...opts }; return { ok: true, status: 200, json: async () => ({ id: "1213-ABC123" }) }; };
	const id = await submitLog({ device: "BT01", build: "Alpha 70", note: "cut out", text: "log" }, { url: "https://x/api/logs.php", fetchFn });
	assert.equal(id, "1213-ABC123");
	assert.equal(seen.method, "POST");
	assert.equal(seen.headers["Content-Type"], "text/plain");
	assert.deepEqual(JSON.parse(seen.body), { device: "BT01", build: "Alpha 70", note: "cut out", log: "log" });
});

test("logs: a refusal or no server is an error with why", async () => {
	const refuse = async () => ({ ok: false, status: 429, json: async () => ({ error: "too many logs today" }) });
	await assert.rejects(submitLog({ text: "x" }, { url: "u", fetchFn: refuse }), (e) => e instanceof SendError && e.status === 429 && /too many/.test(e.message));
	const down = async () => { throw new TypeError("Failed to fetch"); };
	await assert.rejects(submitLog({ text: "x" }, { url: "u", fetchFn: down }), (e) => e instanceof SendError && e.status === 0);
});

test("logs: GitHub Pages sends to the self-hosted copy; that copy to itself", () => {
	assert.equal(logsUrl({ hostname: "schwartznet.github.io" }), new URL("api/logs.php", LOGS_HOST).href);
	assert.equal(logsUrl(undefined), new URL("api/logs.php", LOGS_HOST).href);
	assert.match(logsUrl({ hostname: "radiofoundry.schwartznet.org" }), /\/api\/logs\.php$/);
});
