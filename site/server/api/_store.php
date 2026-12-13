<?php
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Shared by count.php, update.php and stats/: the folder this server copy keeps its own files in (the day totals, the
// installed release and its file list). It sits beside the web folder when the host lets it, else in a hidden folder
// inside it; either way each file starts with a PHP exit line, so a web request for it shows nothing.
declare(strict_types=1);
if (realpath($_SERVER['SCRIPT_FILENAME'] ?? '') === __FILE__) { http_response_code(404); exit; }
date_default_timezone_set('America/Chicago');

const RF_GUARD = "<?php http_response_code(404); exit; ?>\n";

// the web folder: this file is <web folder>/api/_store.php
function rf_docroot(): string {
	return dirname(__DIR__);
}

function rf_dir(): string {
	static $dir = null;
	if ($dir !== null) return $dir;
	$doc = rf_docroot();
	foreach ([dirname($doc) . '/rf-site-data', $doc . '/.rf-data'] as $d) {
		if ((is_dir($d) || @mkdir($d, 0750, true)) && is_writable($d)) return $dir = $d;
	}
	http_response_code(500);
	exit("no folder to keep data in\n");
}

function rf_path(string $name): string {
	return rf_dir() . '/' . $name . '.php';
}

function rf_decode(string $raw): array {
	if (str_starts_with($raw, RF_GUARD)) $raw = substr($raw, strlen(RF_GUARD));
	$d = json_decode($raw, true);
	return is_array($d) ? $d : [];
}

function rf_read(string $name): array {
	$raw = @file_get_contents(rf_path($name));
	return $raw === false ? [] : rf_decode($raw);
}

// read, change and write one file under a lock: $fn gets the data and returns it changed
function rf_update(string $name, callable $fn): array {
	$f = fopen(rf_path($name), 'c+');
	if (!$f) { http_response_code(500); exit; }
	flock($f, LOCK_EX);
	$d = $fn(rf_decode((string)stream_get_contents($f)));
	ftruncate($f, 0);
	rewind($f);
	fwrite($f, RF_GUARD . json_encode($d, JSON_UNESCAPED_SLASHES));
	fflush($f);
	flock($f, LOCK_UN);
	fclose($f);
	return $d;
}
