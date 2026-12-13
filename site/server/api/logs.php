<?php
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Takes one device log from the Install page's Submit logs (static/js/flasher/logs.js): a RadioFoundry radio's or a
// BT01's own log, its state and build, read over USB, and an optional note from the person sending it. Kept privately
// in this server's data folder (logs/, never served: each file starts with the PHP exit line), for the developers to
// read. Answers with the reference the page shows. Both copies of the site send here: this server and GitHub Pages.
// Limits: 256 KB a log, 10 a day from one address (kept only as a one-way hash, for the day), 300 a day in all, the
// newest 1000 kept.
require __DIR__ . '/_store.php';

const RF_LOG_MAX = 262144;
const RF_LOG_ORIGINS = ['https://radiofoundry.schwartznet.org', 'https://schwartznet.github.io'];

$origin = $_SERVER['HTTP_ORIGIN'] ?? '';
if (in_array($origin, RF_LOG_ORIGINS, true)) {
	header("Access-Control-Allow-Origin: $origin");
	header('Access-Control-Allow-Methods: POST');
	header('Access-Control-Allow-Headers: Content-Type');
	header('Vary: Origin');
}
header('Cache-Control: no-store');
header('Content-Type: application/json');
$method = $_SERVER['REQUEST_METHOD'] ?? '';
if ($method === 'OPTIONS') { http_response_code(204); exit; }
function rf_answer(int $code, array $body): never { http_response_code($code); echo json_encode($body), "\n"; exit; }
if ($method !== 'POST') rf_answer(405, ['error' => 'POST only']);

$raw = (string)file_get_contents('php://input', false, null, 0, RF_LOG_MAX + 1);
if (strlen($raw) > RF_LOG_MAX) rf_answer(413, ['error' => 'too large']);
$j = json_decode($raw, true);
if (!is_array($j) || !is_string($j['log'] ?? null) || trim($j['log']) === '') rf_answer(400, ['error' => 'no log']);
// one line of printable text: no markup, no line breaks
$line = fn($v, int $n): string => substr(trim((string)preg_replace('~[^\P{C}]+~u', ' ', is_scalar($v) ? (string)$v : '')), 0, $n);
$device = $line($j['device'] ?? '', 40);
$build = $line($j['build'] ?? '', 120);
$note = substr(str_replace("\r", '', is_string($j['note'] ?? null) ? $j['note'] : ''), 0, 2000);
$log = str_replace("\r", '', $j['log']);

// the day's limits: per address (a hash of it, with the day, so it can't be looked up later) and in all
$day = date('Y-m-d');
$who = substr(hash('sha256', ($_SERVER['REMOTE_ADDR'] ?? '') . "|$day|rf-logs"), 0, 16);
$ok = true;
rf_update('log-limits', function (array $d) use ($day, $who, &$ok): array {
	if (($d['day'] ?? '') !== $day) $d = ['day' => $day, 'all' => 0, 'by' => []];
	if ($d['all'] >= 300 || ($d['by'][$who] ?? 0) >= 10) { $ok = false; return $d; }
	$d['all']++;
	$d['by'][$who] = ($d['by'][$who] ?? 0) + 1;
	return $d;
});
if (!$ok) rf_answer(429, ['error' => 'too many logs today: try again tomorrow, or send the file another way']);

$dir = rf_dir() . '/logs';
if (!is_dir($dir) && !@mkdir($dir, 0750, true)) rf_answer(500, ['error' => 'no folder for logs']);
$id = date('md') . '-' . strtoupper(bin2hex(random_bytes(3)));
$head = "RadioFoundry log $id\nreceived: " . date('Y-m-d H:i:s T') . "\ndevice: $device\nbuild: $build\n" .
	($note !== '' ? "note:\n$note\n" : "note: (none)\n") . "\n";
if (file_put_contents("$dir/$id.php", RF_GUARD . $head . $log . "\n", LOCK_EX) === false) rf_answer(500, ['error' => 'not saved']);
// the newest 1000 kept
$all = glob("$dir/*.php") ?: [];
if (count($all) > 1000) {
	usort($all, fn($a, $b) => filemtime($a) <=> filemtime($b));
	foreach (array_slice($all, 0, count($all) - 1000) as $f) @unlink($f);
}
rf_answer(200, ['id' => $id]);
