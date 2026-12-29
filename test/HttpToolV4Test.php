<?php
use Gene\{Response, Validate, Crypto, Log, Throttle};

function v4Expect(bool $ok, string $label): void {
    if (!$ok) throw new RuntimeException($label);
}

ini_set('gene.json_secure', '1');
ob_start();
Response::json('<&>');
v4Expect(ob_get_clean() === '"\u003C\u0026\u003E"', 'JSON defaults');
ob_start();
Response::redirectJs("/docs\tpage");
v4Expect(str_contains(ob_get_clean(), 'href="/"'), 'redirect fallback');
ob_start();
Response::sseEvent('note', "A\rB\r\nC\nD");
Response::sseEvent('empty', '');
v4Expect(ob_get_clean() === "event: note\ndata: A\ndata: B\ndata: C\ndata: D\n\nevent: empty\ndata: \n\n", 'SSE frames');
foreach ([fn() => Response::sseEvent("a\nb", ''), fn() => Response::sendFile("a\0b")] as $call) {
    try {
        $call();
    } catch (ValueError $e) {
        continue;
    }
    throw new RuntimeException('invalid argument accepted');
}

$v = new Validate();
$v->init(['site' => 'https://example.org/', 'other' => 'ftp://example.org/']);
v4Expect($v->name('site')->rule_url() && !$v->name('other')->rule_url(), 'URL schemes');
$secret = random_bytes(32);
$token = Crypto::hmacToken(['id' => 7], $secret, 60);
v4Expect(Crypto::hmacVerify($token, $secret)['id'] === 7, 'token round trip');
$store = new stdClass();
v4Expect(Throttle::attempt($store, 'test', 1, 60), 'availability mode');
v4Expect(!Throttle::attempt($store, 'test', 1, 60, true), 'strict mode');

$file = tempnam(sys_get_temp_dir(), 'gene-log-');
try {
    Log::setFile($file);
    Log::error("a\r\nb\0c");
    Log::error('next');
    $lines = file($file);
    v4Expect(count($lines) === 2 && str_ends_with($lines[0], "a\\r\\nb\\0c\n"), 'log records');
} finally {
    unlink($file);
}
echo "✓ HTTP/tool V4 OK\n";
