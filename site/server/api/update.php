<?php
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Keeps this server's copy of the test site the same as the newest release's site-copy.zip (the whole built site plus
// these server files; .github/workflows/test-site.yml makes it and calls this page after each build). Anyone may open
// it: it only ever installs that one file from this one repository, and looks at most once a minute. Files the last
// copy had and the new one hasn't are removed; files that were never part of a copy are left alone.
// From a shell (a scheduled task): php update.php
require __DIR__ . '/_store.php';

const RF_REPO = 'schwartznet/RadioFoundry';
const RF_ASSET = 'site-copy.zip';
const RF_UA = 'radiofoundry-site-copy';

header('Content-Type: text/plain; charset=utf-8');
header('Cache-Control: no-store');
@set_time_limit(300);
ignore_user_abort(true);	// a caller that gives up (the workflow, a proxy's time limit) doesn't stop an install halfway

function say(string $s): void { echo $s, "\n"; @flush(); }
function fail(string $s): never { http_response_code(502); say("not updated: $s"); exit; }

function rf_get(string $url, ?string $to = null): string {
	if (function_exists('curl_init')) {
		$c = curl_init($url);
		$out = $to ? fopen($to, 'wb') : null;
		curl_setopt_array($c, [CURLOPT_FOLLOWLOCATION => true, CURLOPT_USERAGENT => RF_UA, CURLOPT_TIMEOUT => 240,
			CURLOPT_FAILONERROR => true, CURLOPT_HTTPHEADER => ['Accept: ' . ($to ? 'application/octet-stream' : 'application/vnd.github+json')]]
			+ ($out ? [CURLOPT_FILE => $out] : [CURLOPT_RETURNTRANSFER => true]));
		$r = curl_exec($c);
		$err = curl_error($c);
		curl_close($c);
		if ($out) fclose($out);
		if ($r === false) fail("$url: $err");
		return $out ? '' : (string)$r;
	}
	$ctx = stream_context_create(['http' => ['header' => "User-Agent: " . RF_UA . "\r\nAccept: application/vnd.github+json\r\n", 'timeout' => 240]]);
	$r = @file_get_contents($url, false, $ctx);
	if ($r === false) fail("$url: no answer (this server needs curl or allow_url_fopen)");
	if ($to) { file_put_contents($to, $r); return ''; }
	return $r;
}

// once a minute at most, whoever asks
$cli = PHP_SAPI === 'cli';
$state = rf_update('installed', function (array $s) use ($cli): array {
	$s['busy'] = !$cli && time() - ($s['looked'] ?? 0) < 60;
	if (!$s['busy']) $s['looked'] = time();
	return $s;
});
if ($state['busy']) { say('looked less than a minute ago; installed: ' . ($state['tag'] ?? 'nothing yet')); exit; }

// the newest release that carries the file (the site itself is built from the newest release)
$rels = json_decode(rf_get('https://api.github.com/repos/' . RF_REPO . '/releases?per_page=10'), true);
if (!is_array($rels)) fail('no release list');
$pick = null;
foreach ($rels as $r) {
	foreach ($r['assets'] ?? [] as $a) {
		if (($a['name'] ?? '') === RF_ASSET) { $pick = [$r, $a]; break 2; }
	}
}
if (!$pick) fail('no release has ' . RF_ASSET);
[$rel, $asset] = $pick;
$stamp = $asset['id'] . '@' . $asset['updated_at'];
if (($state['stamp'] ?? '') === $stamp && empty($_GET['again'])) { say("up to date: {$rel['tag_name']}"); exit; }
say("installing {$rel['tag_name']} ({$asset['size']} bytes)");

$dir = rf_dir();
$zip = "$dir/incoming.zip";
$stage = "$dir/incoming";
rf_get($asset['browser_download_url'], $zip);
if (filesize($zip) !== (int)$asset['size']) fail('download cut short');

// unpack beside the web folder first; refuse names that would land outside it
function rf_rmtree(string $p): void {
	if (is_link($p) || is_file($p)) { @unlink($p); return; }
	if (!is_dir($p)) return;
	foreach (scandir($p) as $n) if ($n !== '.' && $n !== '..') rf_rmtree("$p/$n");
	@rmdir($p);
}
rf_rmtree($stage);
mkdir($stage, 0750, true);
$names = [];
if (class_exists('ZipArchive')) {
	$z = new ZipArchive();
	if ($z->open($zip) !== true) fail('not a zip');
	for ($i = 0; $i < $z->numFiles; $i++) $names[] = $z->getNameIndex($i);
	foreach ($names as $n) if (str_contains($n, '..') || str_starts_with($n, '/') || str_contains($n, '\\')) fail("bad name in the zip: $n");
	if (!$z->extractTo($stage)) fail('could not unpack');
	$z->close();
} else {
	try { (new PharData($zip))->extractTo($stage, null, true); } catch (Throwable $e) { fail('could not unpack: ' . $e->getMessage()); }
}
$files = [];
$it = new RecursiveIteratorIterator(new RecursiveDirectoryIterator($stage, FilesystemIterator::SKIP_DOTS));
foreach ($it as $f) if ($f->isFile()) $files[] = substr($f->getPathname(), strlen($stage) + 1);
sort($files);
if (!in_array('index.html', $files, true) || !in_array('api/update.php', $files, true)) fail('the zip is not a site copy');

// move each file into place (a rename, so a visitor never gets half a file); then drop the last copy's leftovers
$doc = rf_docroot();
foreach ($files as $rel_) {
	$to = "$doc/$rel_";
	if (!is_dir(dirname($to))) mkdir(dirname($to), 0755, true);
	if (!@rename("$stage/$rel_", $to) && !(copy("$stage/$rel_", "$to.new") && rename("$to.new", $to))) fail("could not place $rel_");
}
$old = rf_read('files')['files'] ?? [];
$gone = array_diff($old, $files);
foreach ($gone as $g) {
	if (str_contains($g, '..')) continue;
	@unlink("$doc/$g");
	for ($d = dirname("$doc/$g"); strlen($d) > strlen($doc) && @rmdir($d); $d = dirname($d));	// empty folders go too
}
rf_update('files', fn() => ['files' => $files]);
rf_update('installed', fn(array $s) => ['looked' => $s['looked'] ?? time(), 'stamp' => $stamp, 'tag' => $rel['tag_name'], 'at' => date('c'), 'count' => count($files)]);
rf_rmtree($stage);
@unlink($zip);
say('installed ' . $rel['tag_name'] . ': ' . count($files) . ' files, ' . count($gone) . ' old ones removed');
