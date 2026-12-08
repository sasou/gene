<?php
/**
 * Lifecycle primitives (Context / Json / Crypto / SSE / Memory lock).
 */

class LifecycleTest
{
    public function __construct()
    {
        echo "=== Gene Lifecycle Primitives Test Suite ===\n\n";
    }

    public function testContext()
    {
        echo "Testing Gene\\Context:\n";
        \Gene\Context::set('request_id', 'abc123');
        \Gene\Context::set('user', ['id' => 1]);
        \Gene\Context::set('nullable', null);
        $id = \Gene\Context::get('request_id');
        $missing = \Gene\Context::get('nope', 'dflt');
        $all = \Gene\Context::all();
        if ($id === 'abc123' && $missing === 'dflt' && isset($all['user']['id'])
            && \Gene\Context::has('nullable') && !\Gene\Context::has('nope')) {
            echo "✓ set/get/has/all works\n";
        } else {
            echo "✗ Context round-trip failed\n";
        }
        echo "\n";
    }

    public function testLogMergesRequestId()
    {
        echo "Testing Log merges request_id:\n";
        \Gene\Context::set('request_id', 'rid-log');
        $tmp = sys_get_temp_dir() . DIRECTORY_SEPARATOR . 'gene_log_rid.log';
        @unlink($tmp);
        \Gene\Log::setFile($tmp);
        \Gene\Log::info('hello', ['ip' => '1.1.1.1']);
        $line = @file_get_contents($tmp);
        if (is_string($line) && strpos($line, 'rid-log') !== false && strpos($line, '1.1.1.1') !== false) {
            echo "✓ Log context includes request_id\n";
        } else {
            echo "✗ Log did not merge request_id: " . var_export($line, true) . "\n";
        }
        @unlink($tmp);
        echo "\n";
    }

    public function testJson()
    {
        echo "Testing Gene\\Json:\n";
        $s = \Gene\Json::encode(['zh' => '你好', 'p' => '/a/b']);
        if (strpos($s, '你好') !== false && strpos($s, '/a/b') !== false && strpos($s, '\\/') === false) {
            echo "✓ encode UNESCAPED_UNICODE|UNESCAPED_SLASHES\n";
        } else {
            echo "✗ encode flags: $s\n";
        }
        $d = \Gene\Json::decode($s);
        if (is_array($d) && ($d['zh'] ?? '') === '你好') {
            echo "✓ decode object → array\n";
        } else {
            echo "✗ decode failed\n";
        }
        try {
            \Gene\Json::decode('{bad');
            echo "✗ invalid JSON did not throw\n";
        } catch (\Throwable $e) {
            echo "✓ invalid JSON throws\n";
        }
        echo "\n";
    }

    public function testRequestJson()
    {
        echo "Testing Request::json():\n";
        \Gene\Request::init([], [], [], [], null, [], null, [], '');
        $empty = \Gene\Request::json();
        if ($empty === null) {
            echo "✓ empty body → null\n";
        } else {
            echo "✗ empty body expected null\n";
        }
        \Gene\Request::init([], [], [], [], null, [], null, [], '{"ok":true,"n":1}');
        $j = \Gene\Request::json();
        if (is_array($j) && ($j['ok'] ?? false) === true) {
            echo "✓ object body → array\n";
        } else {
            echo "✗ object body failed\n";
        }
        try {
            \Gene\Request::init([], [], [], [], null, [], null, [], '{');
            \Gene\Request::json();
            echo "✗ invalid body did not throw\n";
        } catch (\Throwable $e) {
            echo "✓ invalid body throws\n";
        }
        try {
            \Gene\Request::init([], [], [], [], null, [], null, [], 'null');
            \Gene\Request::json();
            echo "✗ JSON null did not throw\n";
        } catch (\Throwable $e) {
            echo "✓ JSON null (non-empty) throws\n";
        }
        \Gene\Request::init(['same' => 'get', 'get' => 1], ['same' => 'post'], [],
            ['CONTENT_TYPE' => 'application/problem+json'], null, [], null, [], '{"same":"json","json":2}');
        $input = \Gene\Request::input();
        if ($input === ['same' => 'json', 'get' => 1, 'json' => 2]
            && \Gene\Request::input('missing', 'default') === 'default'
            && \Gene\Request::rawContent() === '{"same":"json","json":2}') {
            echo "✓ input merges GET/POST/JSON and preserves raw bytes\n";
        } else {
            echo "✗ input merge failed: " . json_encode($input) . "\n";
        }
        \Gene\Request::init([], [], [], ['CONTENT_TYPE' => 'text/plain'], null, [], null, [], '{bad');
        if (\Gene\Request::input() === []) echo "✓ input ignores non-JSON body\n"; else echo "✗ input parsed non-JSON body\n";
        $topLevelRejected = false;
        try {
            \Gene\Request::init([], [], [], ['CONTENT_TYPE' => 'application/json'], null, [], null, [], '[]');
            \Gene\Request::input();
        } catch (\Throwable $e) {
            $topLevelRejected = true;
        }
        if ($topLevelRejected) echo "✓ input rejects top-level list\n"; else echo "✗ input accepted top-level list\n";
        \Gene\Request::init([], [], [], ['CONTENT_TYPE' => 'application/json'], null, [], null, [], '{"v":1}');
        $first = \Gene\Request::json();
        $second = \Gene\Request::input('v');
        \Gene\Request::init([], [], [], ['CONTENT_TYPE' => 'application/json'], null, [], null, [], '{"v":2}');
        $controller = new \Gene\Controller();
        $hook = new \Gene\Hook();
        $controllerInput = new \ReflectionMethod(\Gene\Controller::class, 'input');
        $hookInput = new \ReflectionMethod(\Gene\Hook::class, 'input');
        if (($first['v'] ?? null) === 1 && $second === 1 && \Gene\Request::input('v') === 2
            && $controller->input('v') === 2 && $hook->input('v') === 2
            && $controllerInput->getParameters()[1]->getName() === 'default_value'
            && $hookInput->getParameters()[1]->getName() === 'default_value') {
            echo "✓ json/input share cache, proxies work, and init invalidates it\n";
        } else {
            echo "✗ request JSON cache lifecycle failed\n";
        }
        $bearerCases = [
            'Bearer abc' => 'abc', 'bearer   token' => 'token', "Bearer\txyz" => 'xyz',
            'Basic abc' => null, 'Bearerxxx' => null, 'Bearer:' => null, 'Bearer ' => null,
        ];
        $bearerOk = true;
        foreach ($bearerCases as $authorization => $expected) {
            \Gene\Request::init([], [], [], [], null, [], null, ['Authorization' => $authorization], '');
            $bearerOk = $bearerOk && \Gene\Request::bearer() === $expected;
        }
        \Gene\Request::init([], [], [], [], null, [], null, ['AuThOrIzAtIoN' => 'Bearer mixed'], '');
        $bearerOk = $bearerOk && \Gene\Request::bearer() === 'mixed';
        if ($bearerOk) echo "✓ bearer accepts only strict Bearer scheme\n"; else echo "✗ bearer scheme matrix failed\n";
        \Gene\Request::init(['outer' => 1], ['shared' => 'outer'], [], [], null, [], null, [], '');
        $outer = \Gene\Request::request();
        \Gene\Request::scope(['inner' => 2], ['shared' => 'inner']);
        $inner = \Gene\Request::request();
        if ($outer === ['outer' => 1, 'shared' => 'outer']
            && $inner === ['inner' => 2, 'shared' => 'inner']) {
            echo "✓ scope evicts and lazily rebuilds materialized REQUEST\n";
        } else {
            echo "✗ scope retained stale REQUEST: " . json_encode([$outer, $inner]) . "\n";
        }
        echo "\n";
    }

    public function testSseWrite()
    {
        echo "Testing Response::write / SSE:\n";
        ob_start();
        \Gene\Response::write('chunk-a');
        \Gene\Response::sseStart();
        \Gene\Response::sseEvent('ping', 'hi');
        \Gene\Response::sseEvent('msg', ['k' => 'v']);
        $out = ob_get_clean();
        if (strpos($out, 'chunk-a') !== false
            && strpos($out, "event: ping\n") !== false
            && strpos($out, "data: hi\n") !== false
            && strpos($out, 'event: msg') !== false) {
            echo "✓ write + sseEvent frames\n";
        } else {
            echo "✗ SSE output: " . var_export($out, true) . "\n";
        }
        echo "\n";
    }

    public function testCrypto()
    {
        echo "Testing Gene\\Crypto:\n";
        $enc = \Gene\Crypto::base64UrlEncode("\xfb\xff");
        $dec = \Gene\Crypto::base64UrlDecode($enc);
        if ($dec === "\xfb\xff" && strpos($enc, '+') === false && strpos($enc, '/') === false) {
            echo "✓ base64url round-trip\n";
        } else {
            echo "✗ base64url failed\n";
        }
        $tok = \Gene\Crypto::hmacToken(['uid' => 7, 'purpose' => 'login'], 's3cret', 60);
        $payload = \Gene\Crypto::hmacVerify($tok, 's3cret');
        if (($payload['uid'] ?? 0) === 7 && isset($payload['exp'])) {
            echo "✓ hmacToken / hmacVerify\n";
        } else {
            echo "✗ hmac verify payload\n";
        }
        try {
            \Gene\Crypto::hmacVerify($tok, 'wrong');
            echo "✗ bad secret did not throw\n";
        } catch (\Throwable $e) {
            echo "✓ bad secret throws\n";
        }
        $rid = \Gene\Crypto::randomId('usr_', 8);
        if (strpos($rid, 'usr_') === 0 && strlen($rid) === 4 + 16) {
            echo "✓ randomId prefix+hex\n";
        } else {
            echo "✗ randomId: $rid\n";
        }
        if (!extension_loaded('openssl')) {
            // [GENE_FIX:2026-09-23 S5] encrypt/decrypt needs ext-openssl —
            // a missing extension used to fatal the whole suite (exit 255)
            // instead of skipping per test/README's "无环境时 SKIP" rule.
            echo "SKIP AES-256-GCM (ext-openssl not loaded)\n";
        } else {
            $key = str_repeat('k', 32);
            $c = \Gene\Crypto::encrypt('plain-text', $key);
            $p = \Gene\Crypto::decrypt($c, $key);
            if ($p === 'plain-text') {
                echo "✓ AES-256-GCM round-trip\n";
            } else {
                echo "✗ GCM decrypt mismatch\n";
            }
        }
        echo "\n";
    }

    public function testMemoryRateLimitLock()
    {
        echo "Testing Memory::rateLimit / lock:\n";
        $m = new \Gene\Memory('lifecycle');
        $k = 'rl_' . bin2hex(random_bytes(4));
        $ok1 = $m->rateLimit($k, 2, 30);
        $ok2 = $m->rateLimit($k, 2, 30);
        $ok3 = $m->rateLimit($k, 2, 30);
        if ($ok1 && $ok2 && $ok3 === false) {
            echo "✓ rateLimit allows 2 then false\n";
        } else {
            echo "✗ rateLimit: " . var_export([$ok1, $ok2, $ok3], true) . "\n";
        }
        $lk = 'lock_' . bin2hex(random_bytes(4));
        $t = $m->lock($lk, 10);
        $t2 = $m->lock($lk, 10);
        $unlocked = is_string($t) && $m->unlock($lk, $t);
        $bad = $m->unlock($lk, 'nope');
        if (is_string($t) && $t2 === false && $unlocked && $bad === false) {
            echo "✓ lock NX + compare-and-del unlock\n";
        } else {
            echo "✗ lock/unlock: " . var_export([$t, $t2, $unlocked, $bad], true) . "\n";
        }
        // [audit T4] window/ttl are zend_long and must not truncate through
        // (int): 2^32+1 collapsed to 1s under the old cast, so after it
        // elapses the entry must still be alive (clamped to INT_MAX).
        $wk = 'rl_win_' . bin2hex(random_bytes(4));
        $w1 = $m->rateLimit($wk, 2, 4294967297);
        $w2 = $m->rateLimit($wk, 2, 4294967297);
        $lk2 = 'lock_win_' . bin2hex(random_bytes(4));
        $lt = $m->lock($lk2, 4294967297);
        sleep(2);
        $w3 = $m->rateLimit($wk, 2, 4294967297);
        $lt2 = $m->lock($lk2, 4294967297);
        if ($w1 && $w2 && $w3 === false && is_string($lt) && $lt2 === false) {
            echo "✓ rateLimit/lock honor zend_long windows (no int truncation)\n";
        } else {
            echo "✗ window truncation: " . var_export([$w1, $w2, $w3, $lt, $lt2], true) . "\n";
        }
        $bk = 'rl_big_' . bin2hex(random_bytes(4));
        $b1 = $m->rateLimit($bk, 1, PHP_INT_MAX);
        $b2 = $m->rateLimit($bk, 1, PHP_INT_MAX);
        if ($b1 && $b2 === false) {
            echo "✓ rateLimit PHP_INT_MAX window not immediately expired\n";
        } else {
            echo "✗ rateLimit PHP_INT_MAX: " . var_export([$b1, $b2], true) . "\n";
        }
        echo "\n";
    }

    public function testMemoryRateLimitTtlReclaim()
    {
        echo "Testing Memory::rateLimit TTL reclaim without re-read:\n";
        $m = new \Gene\Memory('lifecycle_ttl');
        $p = 'rlx_' . bin2hex(random_bytes(4)) . '_';
        for ($i = 0; $i < 64; $i++) {
            $m->rateLimit($p . $i, 5, 1);
        }
        $before = $m->stats()['business_cache_items'] ?? -1;
        sleep(2);
        for ($i = 0; $i < 64; $i++) {
            $m->rateLimit($p . 'n' . $i, 5, 60);
        }
        $after = $m->stats()['business_cache_items'] ?? -1;
        if ($before >= 0 && $after < $before + 64) {
            echo "✓ rateLimit inserts sweep expired keys (before=$before after=$after)\n";
        } else {
            echo "✗ rateLimit TTL reclaim: before=$before after=$after\n";
        }
        echo "\n";
    }

    public function testRedisRateLimitLock()
    {
        echo "Testing Redis::rateLimit / lock:\n";
        if (!extension_loaded('redis')) {
            echo "SKIP Redis (ext-redis not loaded)\n\n";
            return;
        }
        try {
            $r = new \Gene\Cache\Redis([
                'host' => '127.0.0.1',
                'port' => 6379,
                'timeout' => 0.3,
                'serializer' => 0,
            ]);
            $r->__call('script', ['flush']);
            $k = 'gene:rl:' . bin2hex(random_bytes(4));
            $ok1 = $r->rateLimit($k, 2, 30);
            $ok2 = $r->rateLimit($k, 2, 30);
            $ok3 = $r->rateLimit($k, 2, 30);
            if ($ok1 && $ok2 && $ok3 === false) {
                echo "✓ Redis rateLimit allows 2 then false\n";
            } else {
                echo "✗ Redis rateLimit: " . var_export([$ok1, $ok2, $ok3], true) . "\n";
            }
            $lk = 'gene:lock:' . bin2hex(random_bytes(4));
            $t = $r->lock($lk, 10);
            $t2 = $r->lock($lk, 10);
            $unlocked = is_string($t) && $r->unlock($lk, $t);
            if (is_string($t) && $t2 === false && $unlocked) {
                echo "✓ Redis lock NX + Lua unlock\n";
            } else {
                echo "✗ Redis lock/unlock: " . var_export([$t, $t2, $unlocked], true) . "\n";
            }
            $r->free();
        } catch (\Throwable $e) {
            echo "SKIP Redis (" . $e->getMessage() . ")\n";
        }
        echo "\n";
    }

    public function runAllTests()
    {
        $this->testContext();
        $this->testLogMergesRequestId();
        $this->testJson();
        $this->testRequestJson();
        $this->testSseWrite();
        $this->testCrypto();
        $this->testMemoryRateLimitLock();
        $this->testMemoryRateLimitTtlReclaim();
        $this->testRedisRateLimitLock();
        echo "=== Lifecycle Primitives Test Suite Complete ===\n";
    }
}

if (basename(__FILE__) === basename($_SERVER['SCRIPT_NAME'])) {
    $test = new LifecycleTest();
    $test->runAllTests();
}
