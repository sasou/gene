<?php

/**
 * Request::header() FPM fallback regression test
 *
 * The HEADER bag (request_attr index 7) used to be populated only by
 * Request::init()/initSwoole(); under php-cgi/FPM no caller filled it, so
 * Request::header() silently returned NULL for every header. The bag is now
 * materialized lazily: keys from the request's server bag (or the real
 * $_SERVER when none was injected) are normalized the same way Swoole/PSR
 * callers do — HTTP_* loses its prefix, underscores become dashes, names are
 * lowercased; CONTENT_TYPE and CONTENT_LENGTH (no HTTP_ prefix) are mapped.
 *
 * CLI note: writing $_SERVER from userland separates the array, so the C side
 * keeps seeing the pre-write copy. This file therefore exercises the injected
 * server-bag path (identical code path as FPM's materialize) plus an optional
 * real-$_SERVER check driven by a preset HTTP_X_CLI_TEST env var.
 */

use Gene\Request;

echo "=== Request::header() FPM Fallback Test ===\n\n";

$fail = 0;
function check($name, $cond) {
    global $fail;
    if ($cond) {
        echo "✓ $name\n";
    } else {
        $fail++;
        echo "✗ $name\n";
    }
}

// Check the real SAPI carrier before injecting anything. On Windows,
// escapeshellarg() replaces quotes in a child php -r snippet with spaces.
if (isset($_SERVER['HTTP_X_CLI_TEST'])) {
    check("real \$_SERVER path (HTTP_X_CLI_TEST env)",
        Request::header('x-cli-test') === $_SERVER['HTTP_X_CLI_TEST']);
} else {
    echo "- SKIP real-\$_SERVER check (set env HTTP_X_CLI_TEST to enable)\n";
}

// Injected server bag (init without header arg) -> header() materializes from
// it on first access. This is the same lazy path FPM takes against $_SERVER.
$req = new Request();
$req->init(
    null, null, null,
    [
        'REQUEST_METHOD' => 'GET',
        'REQUEST_URI' => '/',
        'HTTP_X_REGRESSION_HDR' => 'regv',
        'HTTP_SEC_FETCH_SITE' => 'cross-site',
        'CONTENT_TYPE' => 'application/x-test',
    ]
);

check("lowercase lookup resolves HTTP_* key", Request::header('x-regression-hdr') === 'regv');
check("uppercase lookup resolves via lowercase fallback", Request::header('X-REGRESSION-HDR') === 'regv');
check("dashed name maps underscored server key", Request::header('sec-fetch-site') === 'cross-site');
check("CONTENT_TYPE mapped without HTTP_ prefix", Request::header('content-type') === 'application/x-test');
check("missing header returns default", Request::header('x-absent-hdr', 'dflt') === 'dflt');
check("missing header returns null", Request::header('x-absent-hdr') === null);

$all = Request::header();
check("header() without name returns whole bag", is_array($all) && ($all['x-regression-hdr'] ?? null) === 'regv');
check("non HTTP_/CONTENT_ server keys excluded", !isset($all['request_method']) && !isset($all['request_uri']));

// Materialized bag must hold its own references: dropping it (re-init) must
// not free values still owned by the server bag.
$srv = ['HTTP_X_REF_HDR' => str_repeat('r', 8) . mt_rand()];
$req->init(null, null, null, $srv);
$v1 = Request::header('X-Ref-Hdr');
$all = Request::header();
$req->init(null, null, null, $srv);
check("by-name probe without bag", $v1 === $srv['HTTP_X_REF_HDR']);
check("server value intact after bag drop", Request::server('HTTP_X_REF_HDR') === $srv['HTTP_X_REF_HDR']);
check("bag value intact", ($all['x-ref-hdr'] ?? null) === $srv['HTTP_X_REF_HDR']);

// Swoole-shaped header bag: underscored names never reach the server view.
$req->init(null, null, null, ['request_uri' => '/'], null, null, null,
    ['x-forwarded-for' => '1.1.1.1', 'x_forwarded_for' => '6.6.6.6', 'authorization' => 'Bearer tok']);
$view = Request::server();
check("underscored header dropped from server view", ($view['HTTP_X_FORWARDED_FOR'] ?? null) === '1.1.1.1');
check("bearer direct probe", Request::bearer() === 'tok');

// An explicit init() header bag replaces the materialized one.
$req->init(null, null, null, null, null, null, null, ['x-init-hdr' => 'initv']);
check("init() header bag is authoritative", Request::header('x-init-hdr') === 'initv');
check("init() bag replaces materialized bag", Request::header('x-regression-hdr') === null);

$req->init(null, null, null, [], null, null, null, ['x-scope' => 'outer']);
Request::snapshot();
$req->init(null, null, null, [], null, null, null, ['x-scope' => 'inner']);
check('inner server view', (Request::server()['HTTP_X_SCOPE'] ?? null) === 'inner');
check('restore request snapshot', Request::restore());
check('server view follows restored headers', (Request::server()['HTTP_X_SCOPE'] ?? null) === 'outer');

Request::init(['id' => 'g'], ['id' => 'p'], ['c' => 1], ['request_uri' => '/'],
    ['env' => 'kept'], ['file' => 'original'], null, ['x-scope' => 'top'], '{"n":1}');
Request::snapshot();
Request::scope(['id' => 'middle'], [], [], ['id' => 'explicit']);
Request::snapshot();
Request::clear();
Request::init(['id' => 'deep'], [], null, null, null, [], null, ['x-scope' => 'deep'], '{"n":2}');
check('nested request has independent JSON and CGI view',
    Request::json() === ['n' => 2] && Request::server()['HTTP_X_SCOPE'] === 'deep');
check('restore explicit merged bag after clear',
    Request::restore() && Request::get('id') === 'middle' && Request::request('id') === 'explicit');
check('restore outer merged bag, files, headers and JSON',
    Request::restore() && Request::get('id') === 'g' && Request::request('id') === 'p'
    && Request::files('file') === 'original' && Request::server()['HTTP_X_SCOPE'] === 'top'
    && Request::json() === ['n' => 1] && !Request::restore());

Request::init([], [], [], ['request_uri' => '/'], null, [], null, []);
$copy = Request::request();
$copy['local'] = true;
check('empty request separates on write', Request::request() === [] && $copy === ['local' => true]);
Request::snapshot();
Request::scope([], ['id' => 7]);
check('POST-only scope restores empty request',
    Request::request() === ['id' => 7] && Request::restore() && Request::request() === []);

foreach ([0, 1, 7, 8, 15, 16, 17, 65] as $count) {
    $headers = [];
    $expected = ['REQUEST_URI' => '/'];
    for ($i = 0; $i < $count; ++$i) {
        $headers["x-key-$i"] = $expected["HTTP_X_KEY_$i"] = (string) $i;
    }
    Request::init([], [], [], ['request_uri' => '/'], null, [], null, $headers);
    check("CGI view retains $count headers in order", Request::server() === $expected);
}

echo "\n=== " . ($fail ? "$fail FAIL" : "all PASS") . " ===\n";
exit($fail ? 1 : 0);
