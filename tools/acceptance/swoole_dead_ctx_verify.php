<?php
declare(strict_types=1);

require __DIR__ . '/bootstrap.php';

if (!extension_loaded('swoole') || !extension_loaded('gene')) {
    fwrite(STDERR, "BLOCKED: requires loaded swoole and gene extensions.\n");
    exit(2);
}
if (Gene\Application::getRuntimeType() < 2) {
    fwrite(STDERR, "BLOCKED: run with gene.runtime_type=2 or 3.\n");
    exit(2);
}

$options = getopt('', ['mode::', 'leakers::', 'probers::']);
$mode = ($options['mode'] ?? 'probe') === 'sweep' ? 'sweep' : 'probe';
$leakers = max(16, (int) ($options['leakers'] ?? ($mode === 'sweep' ? 144 : 128)));
$probers = max(16, (int) ($options['probers'] ?? ($mode === 'sweep' ? 96 : 256)));
$autoCleanup = filter_var(ini_get('gene.swoole_auto_cleanup'), FILTER_VALIDATE_BOOLEAN);
if ($autoCleanup) {
    fwrite(STDERR, "BLOCKED: run with -d gene.swoole_auto_cleanup=0; the probe path is bypassed when defer cleanup is enabled.\n");
    exit(2);
}

$warnings = [];
set_error_handler(static function (int $severity, string $message) use (&$warnings): bool {
    $warnings[] = ['severity' => $severity, 'message' => $message];
    return true;
});

function ctx_memory_stats(): array
{
    $stats = Gene\Monitor::stats();
    return is_array($stats['memory'] ?? null) ? $stats['memory'] : [];
}

function ctx_selected_stats(array $stats): array
{
    $keys = [
        'co_contexts_items', 'co_contexts_max', 'co_contexts_watermark',
        'co_contexts_sweep_count', 'co_contexts_sweep_scanned', 'co_contexts_sweep_us',
        'co_contexts_sweep_skipped', 'co_contexts_probe_reclaimed',
        'ctx_pool_size', 'ctx_pool_max',
    ];
    $selected = [];
    foreach ($keys as $key) {
        $selected[$key] = $stats[$key] ?? null;
    }
    return $selected;
}

function ctx_spawn_batch(int $firstId, int $count, bool $cleanup, bool $checkIsolation, ?float $sleepSeconds, int &$isolationFailures): void
{
    $wg = new Swoole\Coroutine\WaitGroup();
    for ($i = 0; $i < $count; $i++) {
        $id = $firstId + $i;
        $wg->add();
        go(static function () use ($id, $cleanup, $checkIsolation, $sleepSeconds, &$isolationFailures, $wg): void {
            try {
                Gene\Context::set('dead_ctx_id', $id);
                if ($sleepSeconds !== null) {
                    Swoole\Coroutine::sleep($sleepSeconds);
                }
                if ($checkIsolation && Gene\Context::get('dead_ctx_id') !== $id) {
                    $isolationFailures++;
                }
                if ($cleanup) {
                    Gene\Application::cleanup();
                }
            } finally {
                $wg->done();
            }
        });
    }
    $wg->wait();
}

$before = ctx_memory_stats();
$isolationFailures = 0;
$liveContextLost = false;
$maxProbeBatchMs = 0.0;
$error = null;

Swoole\Coroutine\run(static function () use (
    $mode, $leakers, $probers, &$isolationFailures, &$liveContextLost, &$maxProbeBatchMs, &$error
): void {
    try {
        if ($mode === 'probe') {
            $batchSize = 16;
            for ($offset = 0; $offset < $leakers; $offset += $batchSize) {
                ctx_spawn_batch($offset, min($batchSize, $leakers - $offset), false, true, 0.001, $isolationFailures);
                Swoole\Coroutine::sleep(0.01);
            }

            $probeBatch = 32;
            for ($offset = 0; $offset < $probers; $offset += $probeBatch) {
                $batchStarted = microtime(true);
                ctx_spawn_batch(100000 + $offset, min($probeBatch, $probers - $offset), true, false, null, $isolationFailures);
                $maxProbeBatchMs = max($maxProbeBatchMs, (microtime(true) - $batchStarted) * 1000);
            }
        } else {
            $stopLive = false;
            $liveWg = new Swoole\Coroutine\WaitGroup();
            $liveWg->add();
            go(static function () use (&$stopLive, &$liveContextLost, $liveWg): void {
                try {
                    Gene\Context::set('sweep_live_value', 'alive');
                    while (!$stopLive) {
                        Swoole\Coroutine::sleep(0.01);
                        if (Gene\Context::get('sweep_live_value') !== 'alive') {
                            $liveContextLost = true;
                            break;
                        }
                    }
                    if (Gene\Context::get('sweep_live_value') !== 'alive') {
                        $liveContextLost = true;
                    }
                    Gene\Application::cleanup();
                } finally {
                    $liveWg->done();
                }
            });

            // Batches must exceed co_contexts_max with simultaneously live
            // coroutines: the incremental probe otherwise keeps the table
            // below the cap and the sweep path is never reached.
            $batchSize = max(48, (int) ini_get('gene.co_contexts_max') + 16);
            for ($offset = 0; $offset < $leakers; $offset += $batchSize) {
                ctx_spawn_batch($offset, min($batchSize, $leakers - $offset), false, true, 0.002, $isolationFailures);
                Swoole\Coroutine::sleep(0.01);
            }

            $stopLive = true;
            $liveWg->wait();

            $probeBatch = 24;
            for ($offset = 0; $offset < $probers; $offset += $probeBatch) {
                $batchStarted = microtime(true);
                ctx_spawn_batch(200000 + $offset, min($probeBatch, $probers - $offset), true, false, null, $isolationFailures);
                $maxProbeBatchMs = max($maxProbeBatchMs, (microtime(true) - $batchStarted) * 1000);
            }
        }
    } catch (Throwable $e) {
        $error = get_class($e) . ': ' . $e->getMessage();
    }
});

$after = ctx_memory_stats();
$beforeSelected = ctx_selected_stats($before);
$afterSelected = ctx_selected_stats($after);
$deltas = [];
foreach (['co_contexts_sweep_count', 'co_contexts_sweep_scanned', 'co_contexts_sweep_us', 'co_contexts_probe_reclaimed'] as $key) {
    $deltas[$key] = (int) ($after[$key] ?? 0) - (int) ($before[$key] ?? 0);
}

$finalItems = (int) ($after['co_contexts_items'] ?? -1);
if ($mode === 'probe') {
    $passed = $error === null
        && $isolationFailures === 0
        && $finalItems === 0
        && $deltas['co_contexts_probe_reclaimed'] > 0
        && $deltas['co_contexts_sweep_count'] === 0
        && $maxProbeBatchMs < 500.0;
} else {
    $passed = $error === null
        && $isolationFailures === 0
        && !$liveContextLost
        && $finalItems === 0
        && $deltas['co_contexts_sweep_count'] > 0
        && $deltas['co_contexts_sweep_scanned'] > 0;
}

echo json_encode([
    'mode' => $mode,
    'autoCleanup' => $autoCleanup,
    'leakers' => $leakers,
    'probers' => $probers,
    'isolationFailures' => $isolationFailures,
    'liveContextLost' => $liveContextLost,
    'maxProbeBatchMs' => round($maxProbeBatchMs, 3),
    'before' => $beforeSelected,
    'after' => $afterSelected,
    'deltas' => $deltas,
    'error' => $error,
    'warningCount' => count($warnings),
    'warningSample' => array_slice($warnings, 0, 10),
    'passed' => $passed,
], JSON_PRETTY_PRINT | JSON_UNESCAPED_SLASHES | JSON_UNESCAPED_UNICODE) . PHP_EOL;

exit($passed ? 0 : 1);
