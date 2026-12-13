// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Visit, download and install totals for the self-hosted copy of the test site (radiofoundry.schwartznet.org). Its own
// server keeps day totals only (site/server/api/count.php): which page, which file, which radio and build, worked or
// not. No cookies, no names, no addresses. The one thing kept in the browser is the day of the last visit, so that a
// visitor is counted once a day. From any other host (GitHub Pages, a local preview) nothing is sent.

const HOSTS = /(^|\.)schwartznet\.org$/i;
const on = () => !!globalThis.location && HOSTS.test(location.hostname) && !!navigator.sendBeacon;
// the site's root: this file is <root>static/js/count.js
const ROOT = new URL("../../", import.meta.url);

// kind: visit, download, install, backup, update. what: short strings only (the server trims and filters them again)
export function count(kind, what = {}) {
	if (!on()) return;
	try { navigator.sendBeacon(new URL("api/count.php", ROOT), JSON.stringify({ kind, ...what })); } catch (e) { /* never in the way */ }
}

// the page path under the root, e.g. "flash/" or "bt01.html"; "" for the home page
const pagePath = () => decodeURIComponent(location.pathname).slice(decodeURIComponent(ROOT.pathname).length) || "/";

function today() {
	const d = new Date();
	return `${d.getFullYear()}-${d.getMonth() + 1}-${d.getDate()}`;
}

export function countVisit() {
	if (!on()) return;
	let first = false;
	try {
		first = localStorage.getItem("rfoundry-seen") !== today();
		if (first) localStorage.setItem("rfoundry-seen", today());
	} catch (e) { /* private mode: counted as a page view only */ }
	count("visit", { page: pagePath(), first });
	// the totals page lives on this server only (site/server/stats): a link to it in the footer, on this host alone
	const row = document.querySelector(".site-footer .footer-row p");
	if (row && !row.querySelector(".stats-link")) {
		const l = document.createElement("a");
		l.className = "stats-link";
		l.href = new URL("stats/", ROOT).href;
		l.textContent = "Site stats";
		row.append(" · ", l);
	}
	// a file downloaded by hand: a link to a firmware file or the downloads folder
	document.addEventListener("click", (e) => {
		const a = e.target.closest?.("a[href]");
		if (!a) return;
		const u = new URL(a.href, location.href);
		if (u.origin !== location.origin) return;
		if (a.hasAttribute("download") || /\/downloads\/|\.(bin|spi|cdi|cdd|zip|json)$/i.test(u.pathname))
			count("download", { file: decodeURIComponent(u.pathname.split("/").pop()) });
	});
}
