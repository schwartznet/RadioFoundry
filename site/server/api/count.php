<?php
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Takes one count from the site's pages (static/js/count.js) and adds it to today's totals (US Central days). Kept: the
// page, the file name, the radio, build and whether it worked. Never kept: addresses, browsers, cookies, anything
// about the person.
require __DIR__ . '/_store.php';

if (($_SERVER['REQUEST_METHOD'] ?? '') !== 'POST') { http_response_code(405); exit; }
// crawlers and empty user agents are not people
$ua = $_SERVER['HTTP_USER_AGENT'] ?? '';
if ($ua === '' || preg_match('~bot|crawl|spider|slurp|headless|preview~i', $ua)) { http_response_code(204); exit; }

$j = json_decode((string)file_get_contents('php://input', false, null, 0, 4096), true);
if (!is_array($j)) { http_response_code(400); exit; }
$clean = fn($v, int $n): string => substr(preg_replace('~[^A-Za-z0-9 ._/+#-]~', '', is_scalar($v) ? (string)$v : ''), 0, $n);

$kind = $clean($j['kind'] ?? '', 12);
$keys = [];
switch ($kind) {
	case 'visit':
		$keys[] = 'views';
		$keys[] = 'page ' . ($clean($j['page'] ?? '', 80) ?: '/');
		if (!empty($j['first'])) $keys[] = 'visitors';
		break;
	case 'download':
		$file = $clean($j['file'] ?? '', 80);
		if ($file === '') { http_response_code(400); exit; }
		$keys[] = "download $file";
		break;
	case 'install':
	case 'update':
	case 'backup':
		$radio = $clean($j['radio'] ?? '', 32) ?: '?';
		$build = $clean($j['build'] ?? '', 48) ?: '?';
		$keys[] = "$kind $radio|$build|" . (!empty($j['ok']) ? 'ok' : 'failed');
		break;
	default:
		http_response_code(400);
		exit;
}

$day = date('Y-m-d');
rf_update('counts', function (array $d) use ($day, $keys): array {
	$t = $d[$day] ?? [];
	foreach ($keys as $k) {
		if (!isset($t[$k]) && count($t) >= 3000) continue;	// a flood of made-up names stops growing the file
		$t[$k] = ($t[$k] ?? 0) + 1;
	}
	$d[$day] = $t;
	return $d;
});
http_response_code(204);
