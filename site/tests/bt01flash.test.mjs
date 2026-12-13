// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The BT01 page's installer (static/js/bt01flash.js): the firmware set's checks (the mic's model, the application
// area from 0x08004000, never the startup program below it) and a whole install against the simulated update mode
// (fakeanytone.js), including a device that isn't the mic, which gets nothing written. Run with site/tests/run.sh.

import { test } from "node:test";
import assert from "node:assert/strict";

import { MIC, micSet, install } from "../static/js/bt01flash.js";
import { AnytoneError } from "../static/js/flasher/anytone.js";
import { FakeAnytone } from "../static/js/flasher/fakeanytone.js";

// A set as AnyTone's updater reads it: the .CDI's one entry (address, length, offset at 256), the .spi's two model
// fields (at 14 and 26), the image in the .CDD
function set({ model = MIC.model, addr = MIC.base, image = Uint8Array.from({ length: 100 }, (_, i) => i) } = {}) {
	const cdi = new Uint8Array(278);
	const dv = new DataView(cdi.buffer);
	dv.setUint32(256, addr, true);
	dv.setUint32(260, image.length, true);
	dv.setUint32(264, 0, true);
	const spi = new Uint8Array(51).fill(0x20);
	const name = new TextEncoder().encode(model);
	spi.set(name, 14);
	spi.set(name, 26);
	return { cdd: image, cdi, spi };
}

test("bt01: a set for the mic is taken; another model's, or one that would write the startup program, is refused", () => {
	const s = micSet(set());
	assert.equal(s.addr, MIC.base);
	assert.equal(s.image.length, 100);
	assert.throws(() => micSet(set({ model: "D578UV" })), AnytoneError);
	assert.throws(() => micSet(set({ addr: 0x08000000 })), AnytoneError);
	assert.throws(() => micSet(set({ image: new Uint8Array(MIC.end - MIC.base + 32) })), AnytoneError);
});

test("bt01: an install writes the image from 0x08004000 on a mic in update mode", async () => {
	const fake = new FakeAnytone({ model: MIC.model, nakEvery: 5 });
	const s = micSet(set());
	const steps = [];
	const id = await install(fake.stream, s, { onFrame: (i, n) => steps.push([i, n]) });
	assert.equal(id.model, MIC.model);
	assert.equal(id.frames, 4);
	assert.deepEqual(steps.at(-1), [4, 4]);
	assert.equal(Math.min(...fake.mem.keys()), MIC.base);
	assert.deepEqual([...fake.image().subarray(0, 100)], [...s.image]);
});

test("bt01: a device that isn't the mic gets nothing written", async () => {
	const fake = new FakeAnytone({ model: "D578UV" });
	await assert.rejects(install(fake.stream, micSet(set())), AnytoneError);
	assert.equal(fake.mem.size, 0);
});
