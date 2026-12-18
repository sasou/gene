<?php
declare(strict_types=1);

// CLI microbenchmark, not HTTP throughput. Run each build in a fresh process
// with -d gene.runtime_type=1 and =2 (without Swoole, 2 uses a resident ctx).
use Gene\Application;
use Gene\Request;

$injected = (int) ini_get('gene.runtime_type') >= 2;
$iterations = max(1000, (int) ($argv[1] ?? 100000));
$req = new class {
    public $server = ['request_method' => 'GET', 'request_uri' => '/items?q=abc'];
    public $header = ['accept' => 'application/json'];
    public $get = ['q' => 'abc'];
    public function rawContent(): string { return ''; }
};

function readBags(bool $injected, object $req): void
{
    if ($injected) {
        Request::initSwoole($req);
    }
    Request::get('q');
    Request::post('page');
    Request::header('accept');
    Request::server('REQUEST_METHOD');
    Request::request('q');
}

// Include the first resident context allocation, before it can enter the pool.
// The FPM-style default context is part of module globals, outside this delta.
$before = memory_get_usage();
readBags($injected, $req);
$bytes = memory_get_usage() - $before;
if ($injected && (Request::request('q') !== 'abc' || Request::server('HTTP_ACCEPT') !== 'application/json')) {
    throw new RuntimeException('Injected request mismatch');
}
Application::cleanup();
$times = [];
for ($round = 0; $round < 8; ++$round) {
    $start = hrtime(true);
    for ($i = 0; $i < $iterations; ++$i) {
        readBags($injected, $req);
        Application::cleanup();
    }
    if ($round > 0) {
        $times[] = (hrtime(true) - $start) / $iterations;
    }
}
sort($times);
printf("%s iterations=%d median_ns=%.1f first_read_zend_bytes=%d\n",
    $injected ? 'resident-injected' : 'cli-superglobals', $iterations, $times[3], $bytes);
