<?php
// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// This server copy's own totals (api/count.php): visitors, page views, downloads and installs per radio, by US Central
// day. Totals only: nothing here names a person. ?json=1 gives the same as JSON. To keep it to yourself, password-protect
// the stats folder in the host's panel.
require __DIR__ . '/../api/_store.php';

$days = rf_read('counts');
krsort($days);
$installed = rf_read('installed');

// one day's keys split by what they count
function rf_parts(array $t): array {
	$p = ['views' => 0, 'visitors' => 0, 'pages' => [], 'downloads' => [], 'runs' => []];
	foreach ($t as $k => $n) {
		if ($k === 'views' || $k === 'visitors') $p[$k] += $n;
		elseif (str_starts_with($k, 'page ')) $p['pages'][substr($k, 5)] = $n;
		elseif (str_starts_with($k, 'download ')) $p['downloads'][substr($k, 9)] = $n;
		elseif (preg_match('~^(install|update|backup) (.*)\|(.*)\|(ok|failed)$~', $k, $m)) $p['runs'][] = ['task' => $m[1], 'radio' => $m[2], 'build' => $m[3], 'ok' => $m[4] === 'ok', 'n' => $n];
	}
	return $p;
}

$all = ['views' => 0, 'visitors' => 0, 'pages' => [], 'downloads' => [], 'radios' => [], 'builds' => []];
$rows = [];
foreach ($days as $day => $t) {
	$p = rf_parts($t);
	$ok = $bad = 0;
	foreach ($p['runs'] as $r) {
		if ($r['task'] === 'backup') continue;
		if ($r['ok']) $ok += $r['n'];
		else $bad += $r['n'];
		$key = $r['radio'];
		$all['radios'][$key] ??= ['ok' => 0, 'failed' => 0, 'last' => $day, 'build' => $r['build']];
		$all['radios'][$key][$r['ok'] ? 'ok' : 'failed'] += $r['n'];
		$bk = $r['radio'] . ' · ' . $r['build'];
		$all['builds'][$bk] ??= ['ok' => 0, 'failed' => 0];
		$all['builds'][$bk][$r['ok'] ? 'ok' : 'failed'] += $r['n'];
	}
	$dl = array_sum($p['downloads']);
	$rows[] = [$day, $p['visitors'], $p['views'], $ok, $bad, $dl];
	$all['views'] += $p['views'];
	$all['visitors'] += $p['visitors'];
	foreach ($p['pages'] as $k => $n) $all['pages'][$k] = ($all['pages'][$k] ?? 0) + $n;
	foreach ($p['downloads'] as $k => $n) $all['downloads'][$k] = ($all['downloads'][$k] ?? 0) + $n;
}
arsort($all['pages']);
arsort($all['downloads']);
uasort($all['radios'], fn($a, $b) => ($b['ok'] + $b['failed']) <=> ($a['ok'] + $a['failed']));
uasort($all['builds'], fn($a, $b) => ($b['ok'] + $b['failed']) <=> ($a['ok'] + $a['failed']));

header('Cache-Control: no-store');
header('X-Robots-Tag: noindex');
if (!empty($_GET['json'])) {
	header('Content-Type: application/json');
	echo json_encode(['installed' => $installed, 'totals' => $all, 'days' => $days], JSON_PRETTY_PRINT | JSON_UNESCAPED_SLASHES);
	exit;
}
$e = fn($s) => htmlspecialchars((string)$s, ENT_QUOTES);
$sum = fn(array $a, string $k) => array_sum(array_column($a, $k));
?><!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="robots" content="noindex">
<title>Site stats · RadioFoundry</title>
<style>
:root { color-scheme: light dark; font-family: system-ui, sans-serif; }
body { max-width: 60rem; margin: 2rem auto; padding: 0 1rem; line-height: 1.4; }
.tiles { display: grid; grid-template-columns: repeat(auto-fit, minmax(9rem, 1fr)); gap: .75rem; margin: 1rem 0 2rem; }
.tile { border: 1px solid #8884; border-radius: .5rem; padding: .75rem; }
.tile b { display: block; font-size: 1.8rem; }
table { border-collapse: collapse; width: 100%; margin-bottom: 2rem; }
th, td { text-align: left; padding: .3rem .5rem; border-bottom: 1px solid #8883; }
td.n, th.n { text-align: right; font-variant-numeric: tabular-nums; }
.muted { opacity: .7; }
.bad { color: #c33; }
</style>
</head>
<body>
<h1>RadioFoundry site stats</h1>
<p class="muted">radiofoundry.schwartznet.org · days in US Central time · totals only, nobody is identified ·
site version <?= $e($installed['tag'] ?? 'unknown') ?><?= isset($installed['at']) ? ', updated ' . $e(date('M j, g:i a', strtotime($installed['at']))) : '' ?></p>

<div class="tiles">
<div class="tile"><b><?= $all['visitors'] ?></b>visitors (one a day each)</div>
<div class="tile"><b><?= $all['views'] ?></b>page views</div>
<div class="tile"><b><?= $sum($all['radios'], 'ok') ?></b>installs that worked</div>
<div class="tile"><b class="<?= $sum($all['radios'], 'failed') ? 'bad' : '' ?>"><?= $sum($all['radios'], 'failed') ?></b>installs that failed</div>
<div class="tile"><b><?= array_sum($all['downloads']) ?></b>files downloaded by hand</div>
</div>

<h2>Installs per radio</h2>
<table><tr><th>Radio</th><th class="n">Worked</th><th class="n">Failed</th><th>Last</th></tr>
<?php foreach ($all['radios'] as $r => $v): ?><tr><td><?= $e($r) ?></td><td class="n"><?= $v['ok'] ?></td><td class="n<?= $v['failed'] ? ' bad' : '' ?>"><?= $v['failed'] ?></td><td><?= $e($v['last']) ?> (<?= $e($v['build']) ?>)</td></tr>
<?php endforeach; if (!$all['radios']): ?><tr><td colspan="4" class="muted">none yet</td></tr><?php endif; ?>
</table>

<h2>By day</h2>
<table><tr><th>Day</th><th class="n">Visitors</th><th class="n">Page views</th><th class="n">Installs worked</th><th class="n">Failed</th><th class="n">Downloads</th></tr>
<?php foreach (array_slice($rows, 0, 60) as $r): ?><tr><td><?= $e($r[0]) ?></td><td class="n"><?= $r[1] ?></td><td class="n"><?= $r[2] ?></td><td class="n"><?= $r[3] ?></td><td class="n<?= $r[4] ? ' bad' : '' ?>"><?= $r[4] ?></td><td class="n"><?= $r[5] ?></td></tr>
<?php endforeach; if (!$rows): ?><tr><td colspan="6" class="muted">nothing counted yet</td></tr><?php endif; ?>
</table>

<h2>Installs per build</h2>
<table><tr><th>Radio · build</th><th class="n">Worked</th><th class="n">Failed</th></tr>
<?php foreach ($all['builds'] as $b => $v): ?><tr><td><?= $e($b) ?></td><td class="n"><?= $v['ok'] ?></td><td class="n<?= $v['failed'] ? ' bad' : '' ?>"><?= $v['failed'] ?></td></tr>
<?php endforeach; ?>
</table>

<h2>Files downloaded by hand</h2>
<table><tr><th>File</th><th class="n">Times</th></tr>
<?php foreach ($all['downloads'] as $f => $n): ?><tr><td><?= $e($f) ?></td><td class="n"><?= $n ?></td></tr>
<?php endforeach; ?>
</table>

<h2>Pages</h2>
<table><tr><th>Page</th><th class="n">Views</th></tr>
<?php foreach (array_slice($all['pages'], 0, 40, true) as $pg => $n): ?><tr><td><?= $e($pg) ?></td><td class="n"><?= $n ?></td></tr>
<?php endforeach; ?>
</table>
</body>
</html>
