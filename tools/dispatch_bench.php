<?php
// Single-process dispatch only; no transport or Swoole scheduling.
$router = new Gene\Router();
$calls = 0;
Gene\Di::set('bench', new stdClass());
$router->get('/bench', static function () use (&$calls) {
    if (Gene\Di::get('bench') instanceof stdClass) {
        ++$calls;
    }
});
for ($i = 0; $i < 10000; ++$i) {
    $router->run('get', '/bench');
}
if ($calls !== 10000) {
    throw new RuntimeException('Warmup failed');
}
$samples = [];
$start = hrtime(true);
for ($i = 0; $i < 1000000; ++$i) {
    $t = hrtime(true);
    $router->run('get', '/bench');
    if ($i % 100 === 0) {
        $samples[] = hrtime(true) - $t;
    }
}
$elapsed = hrtime(true) - $start;
if ($calls !== 1010000) {
    throw new RuntimeException('Dispatch count mismatch');
}
sort($samples);
printf("%.0f dispatch/s P99 %.2f us\n", 1e15 / $elapsed, $samples[9899] / 1000);
