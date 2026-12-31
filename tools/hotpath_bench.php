<?php
/**
 * In-process hot path micro benchmark for A/B comparison of two gene builds.
 *
 *   php -n -d extension=<dll> tools/hotpath_bench.php [--json] [--filter=lru]
 *
 * Prints the best of 5 rounds in ns/op plus request-heap growth, so allocator
 * noise and turbo jitter are damped. It measures C paths only: no transport,
 * no FPM process model, no Swoole scheduling.
 */
$json = in_array('--json', $argv, true);
$filter = '';
foreach ($argv as $a) {
    if (strpos($a, '--filter=') === 0) {
        $filter = substr($a, 9);
    }
}

$benches = [];
$bench = static function (string $name, int $n, callable $setup) use (&$benches) {
    $benches[$name] = [$n, $setup];
};

class BenchCtl extends Gene\Controller
{
    public function run($p = null)
    {
        return null;
    }
}

$row = [];
for ($i = 0; $i < 20; $i++) {
    $row[] = ['id' => $i, 'title' => "title number $i", 'status' => 1, 'price' => 9.9, 'tag' => 'abc'];
}

$bench('memory.get scalar', 300000, static function () {
    $m = new Gene\Memory('b1');
    $m->set('k', 1);
    return static function ($n) use ($m) { while ($n--) $m->get('k'); };
});
$bench('memory.get rows(20x5)', 30000, static function () use ($row) {
    $m = new Gene\Memory('b2');
    $m->set('k', $row);
    return static function ($n) use ($m) { while ($n--) $m->get('k'); };
});
$bench('memory.get list(1000 int)', 10000, static function () {
    $m = new Gene\Memory('b3');
    $m->set('k', range(1, 1000));
    return static function ($n) use ($m) { while ($n--) $m->get('k'); };
});
$bench('memory.set rows(20x5)', 10000, static function () use ($row) {
    $m = new Gene\Memory('b4');
    return static function ($n) use ($m, $row) { while ($n--) $m->set('k', $row); };
});
$bench('memory.set scalar', 200000, static function () {
    $m = new Gene\Memory('b5');
    return static function ($n) use ($m) { while ($n--) $m->set('k', $n); };
});
$bench('memory.incr', 200000, static function () {
    $m = new Gene\Memory('b6');
    $m->set('k', 0);
    return static function ($n) use ($m) { while ($n--) $m->incr('k'); };
});
$bench('processCached hit', 100000, static function () {
    $c = new Gene\Cache\Cache(['sign' => 'b7:']);
    $h = new class { function p($k) { return ['k' => $k, 'v' => 'x']; } };
    $c->processCached([$h, 'p'], ['a']);
    return static function ($n) use ($c, $h) { while ($n--) $c->processCached([$h, 'p'], ['a']); };
});
$bench('processCached lru churn (full)', 20000, static function () {
    $c = new Gene\Cache\Cache(['sign' => 'b8:']);
    $h = new class { function p($k) { return $k; } };
    for ($i = 0; $i < 12000; $i++) {
        $c->processCached([$h, 'p'], ["w$i"]);
    }
    return static function ($n) use ($c, $h) {
        static $s = 0;
        while ($n--) $c->processCached([$h, 'p'], ['c' . $s++]);
    };
});
$bench('di.get', 500000, static function () {
    Gene\Di::set('bench', new stdClass());
    return static function ($n) { while ($n--) Gene\Di::get('bench'); };
});
$bench('config.get a.b', 300000, static function () {
    $c = new Gene\Config();
    $c->set('bcfg', ['host' => ['name' => 'x']]);
    return static function ($n) use ($c) { while ($n--) $c->get('bcfg.host.name'); };
});
$bench('dispatch closure', 100000, static function () {
    $r = new Gene\Router();
    $r->clear();
    $r->get('/bench/a/b', static function () {});
    return static function ($n) use ($r) { while ($n--) $r->run('get', '/bench/a/b'); };
});
$bench('dispatch controller', 100000, static function () {
    $r = new Gene\Router();
    $r->clear();
    $r->get('/bench/a/b', 'BenchCtl@run');
    return static function ($n) use ($r) { while ($n--) $r->run('get', '/bench/a/b'); };
});
$bench('dispatch controller :id', 100000, static function () {
    $r = new Gene\Router();
    $r->clear();
    $r->get('/bench/:id', 'BenchCtl@run');
    return static function ($n) use ($r) { while ($n--) $r->run('get', '/bench/42'); };
});
$bench('request init+get+cleanup', 100000, static function () {
    $g = ['a' => '1', 'b' => '2'];
    $s = ['REQUEST_METHOD' => 'GET', 'REQUEST_URI' => '/x', 'HTTP_HOST' => 'h'];
    return static function ($n) use ($g, $s) {
        while ($n--) {
            Gene\Request::init($g, [], [], $s);
            Gene\Request::get('a');
            Gene\Application::cleanup();
        }
    };
});
$bench('context set+get', 300000, static function () {
    return static function ($n) {
        while ($n--) {
            Gene\Context::set('u', $n);
            Gene\Context::get('u');
        }
    };
});
$bench('validate 3 rules', 50000, static function () {
    $d = ['m' => '13800138000', 'e' => 'a@b.com', 's' => 'abc'];
    return static function ($n) use ($d) {
        while ($n--) {
            $v = new Gene\Validate();
            $v->init($d);
            $v->name('m')->required()->mobile();
            $v->name('e')->required()->email();
            $v->name('s')->required()->max(10);
            $v->valid();
        }
    };
});
$bench('json encode', 200000, static function () use ($row) {
    $r = $row[0];
    return static function ($n) use ($r) { while ($n--) Gene\Json::encode($r); };
});
$bench('view.e', 500000, static function () {
    return static function ($n) { while ($n--) Gene\View::e('hello <b>world</b>'); };
});

$out = [];
foreach ($benches as $name => [$n, $setup]) {
    if ($filter !== '' && strpos($name, $filter) === false) {
        continue;
    }
    try {
        $fn = $setup();
        $fn(intdiv($n, 10) + 1);
        $best = INF;
        $mem = memory_get_usage();
        for ($r = 0; $r < 5; $r++) {
            $t = hrtime(true);
            $fn($n);
            $best = min($best, (hrtime(true) - $t) / $n);
        }
        $out[$name] = [round($best, 1), memory_get_usage() - $mem];
    } catch (Throwable $e) {
        $out[$name] = [null, get_class($e) . ': ' . $e->getMessage()];
    }
    unset($fn);
}
if ($json) {
    echo json_encode($out), "\n";
} else {
    foreach ($out as $name => [$ns, $mem]) {
        printf("%-34s %10s ns/op  heap %s\n", $name, $ns ?? 'ERR', is_int($mem) ? sprintf('%+d', $mem) : $mem);
    }
}
