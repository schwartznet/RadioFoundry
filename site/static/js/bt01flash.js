// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The BT01 mic's page: install its firmware from the page, over the mic's own update mode (mic off, hold PTT + PF3,
// then power). The mic's bootloader speaks AnyTone's update protocol (flasher/anytone.js, the same frames as the
// radios): hello, identify, which must answer BT-MIC, then the image from 0x08004000, the address its startup program
// starts the application at. The 16 KB startup program below it is never written, so the update mode always comes back
// and a failed install is simply run again. The files are the AnyTone updater's set (.spi, .CDI, .CDD): this page's
// RadioFoundry build, or a set the user picks (AnyTone's own V1.03 to go back). Nothing leaves the page.

import { AnytoneUpdate, AnytoneError, stockSet, sortSet, framesNeeded } from "./flasher/anytone.js";
import { serialSupported, SerialStream } from "./flasher/link.js";
import { page } from "./i18n.js";

export const MIC = {
	model: "BT-MIC",
	base: 0x08004000,		// the application's start: the startup program below it is never written
	end: 0x08100000,		// the end of the chip's flash (1 MB)
	filters: [{ usbVendorId: 0x2e3c, usbProductId: 0x5740 }],	// the mic in update mode
	baud: 921600,
};

// A set of {cdd, cdi, spi} bytes as {addr, image, models}, checked for the mic: its model in the .spi, the image in the
// application area. Throws AnytoneError with why
export function micSet(files) {
	const set = stockSet(files);
	if (!set.models.includes(MIC.model))
		throw new AnytoneError(`this firmware is for ${set.models.join(" or ")}, not the BT01 (${MIC.model})`);
	if (set.addr !== MIC.base || set.addr + set.image.length > MIC.end)
		throw new AnytoneError(`the image (${set.image.length} bytes at 0x${set.addr.toString(16)}) is not inside the mic's application area`);
	return set;
}

// Write a checked set to a mic in update mode on stream: the identity first, which must be the BT01's. Returns
// {model, hw, version, frames}
export async function install(stream, set, { onFrame = () => {}, log = () => {}, signal } = {}) {
	const u = new AnytoneUpdate(stream, { log });
	await u.hello();
	const id = await u.identify();
	log(`identify: model ${id.model}, hardware ${id.hw}, protocol ${id.version}`);
	if (id.model !== MIC.model) throw new AnytoneError(`the device says it is ${JSON.stringify(id.model)}, not the BT01 (${MIC.model}): nothing written`);
	const frames = await u.write(set.addr, set.image, { onFrame, signal });
	return { ...id, frames };
}

// ---------------------------------------------------------------------------------------------------------------
// the page

const root = globalThis.document?.getElementById("bt01-install");
if (root) setup(root);

function setup(root) {
	const { t } = page;
	const $ = (id) => root.querySelector(`#${id}`);
	const go = $("bt01-go"), status = $("bt01-status"), bar = $("bt01-bar"), pick = $("bt01-files"), all = $("bt01-all");
	const say = (text, kind = "info") => { status.className = `notice ${kind}`; status.textContent = text; status.hidden = false; };
	let everyPort = false, chosen = null;

	if (!serialSupported()) {
		say(t("bt01.web.no_serial"), "bad");
		go.disabled = true;
		return;
	}
	all?.addEventListener("click", (e) => { e.preventDefault(); everyPort = true; say(t("bt01.web.all_ports")); });
	pick?.addEventListener("change", async () => {
		chosen = null;
		const files = await Promise.all([...pick.files].map(async (f) => ({ name: f.name, data: new Uint8Array(await f.arrayBuffer()) })));
		try {
			const s = sortSet(files);
			chosen = { set: micSet(s), name: s.names.spi };
			say(t("bt01.web.picked", { name: chosen.name }), "ok");
		} catch (e) {
			say(t("bt01.web.bad_files", { why: e.message }), "bad");
		}
	});

	// this page's build: its three files, fetched from the site
	async function ours() {
		const urls = JSON.parse(root.dataset.files || "[]");
		const files = await Promise.all(urls.map(async (u) => {
			const r = await fetch(u);
			if (!r.ok) throw new Error(`${u}: HTTP ${r.status}`);
			return { name: u.split("/").pop(), data: new Uint8Array(await r.arrayBuffer()) };
		}));
		return micSet(sortSet(files));
	}

	go.addEventListener("click", async () => {
		go.disabled = true;
		bar.hidden = true;
		let stream = null;
		try {
			const set = chosen ? chosen.set : await ours();
			say(t("bt01.web.choose_port"));
			const port = await navigator.serial.requestPort(everyPort ? {} : { filters: MIC.filters });
			stream = await SerialStream.open(port, MIC.baud);
			say(t("bt01.web.connecting"));
			bar.max = framesNeeded(set.image.length);
			bar.value = 0;
			let shown = false;
			const id = await install(stream, set, {
				log: (l) => console.info("bt01:", l),
				onFrame: (i, n) => {
					if (!shown) { shown = true; bar.hidden = false; say(t("bt01.web.writing")); }
					bar.value = i;
					if (i === n) say(t("bt01.web.finishing"));
				},
			});
			bar.value = bar.max;
			say(t("bt01.web.done", { frames: id.frames }), "ok");
		} catch (e) {
			if (e?.name === "NotFoundError") say(t("bt01.web.no_port"), "warn");
			else say(t("bt01.web.failed", { why: e?.message || String(e) }), "bad");
		} finally {
			try { await stream?.close(); } catch (e) { /* the mic restarted */ }
			go.disabled = false;
		}
	});
}
