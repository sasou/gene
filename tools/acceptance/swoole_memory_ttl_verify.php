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
if (filter_var(ini_get('gene.swoole_auto_cleanup'), FILTER_VALIDATE_BOOLEAN)) {
    fwrite(STDERR, "BLOCKED: run with -d gene.swoole_auto_cleanup=0 so ctx lifetime is explicit.\n");
    exit(2);
}

$options = getopt('', ['keys::', 'tombstones::', 'max-wave-ms::']);
$keyCount = max(16, (int) ($options['keys'] ?? 96));
$tombstoneCount = max(100, (int) ($options['tombstones'] ?? 900));
$maxWaveBudgetMs = max(50.0, (float) ($options['max-wave-ms'] ?? 500.0));

$warnings = [];
set_error_handler(static function (int $severity, string $message) use (&$warnings): bool {
    $warnings[] = ['severity' => $severity, 'message' => $message];
    return true;
});

function memory_stats_items(Gene\Memory $memory): array
{
    $stats = $memory->stats();
    return [
        'business_cache_items' => (int) ($stats['business_cache_items'] ?? 0),
        'business_cache_num_used' => (int) ($stats['business_cache_num_used'] ?? 0),
        'business_cache_table_size' => (int) ($stats['business_cache_table_size'] ?? 0),
    ];
}

function memory_spawn_ctx_wave(int $count): float
{
    $started = microtime(true);
    $wg = new Swoole\Coroutine\WaitGroup();
    for ($i = 0; $i < $count; $i++) {
        $wg->add();
        go(static function () use ($wg): void {
            try {
                Gene\Context::set('memory_ttl_probe', 1);
                Gene\Application::cleanup();
            } finally {
                $wg->done();
            }
        });
    }
    $wg->wait();
    return (microtime(true) - $started) * 1000;
}

function memory_drive_time_reclaim(Gene\Memory $memory, int $baselineItems, int $waves = 12): array
{
    $samples = [];
    $maxWaveMs = 0.0;
    for ($wave = 0; $wave < $waves; $wave++) {
        $waveMs = memory_spawn_ctx_wave(4);
        $maxWaveMs = max($maxWaveMs, $waveMs);
        $stats = memory_stats_items($memory);
        $samples[] = [
            'wave' => $wave,
            'waveMs' => round($waveMs, 3),
            'business_cache_items' => $stats['business_cache_items'],
        ];
        if ($stats['business_cache_items'] <= $baselineItems) {
            break;
        }
        Swoole\Coroutine::sleep(0.55);
    }
    return [
        'samples' => $samples,
        'maxWaveMs' => round($maxWaveMs, 3),
        'final' => memory_stats_items($memory),
    ];
}

$result = [
    'keys' => $keyCount,
    'tombstones' => $tombstoneCount,
    'phases' => [],
    'passed' => false,
];
$error = null;

Swoole\Coroutine\run(static function () use ($keyCount, $tombstoneCount, $maxWaveBudgetMs, &$result, &$error): void {
    try {
        $memory = new Gene\Memory();

        // Phase 1: expired business keys are never read again; only new-coroutine
        // ctx allocation may drive the once-per-second time-based reclaim.
        $memory->clean();
        $baseline = memory_stats_items($memory)['business_cache_items'];
        $plainWrites = 0;
        for ($i = 0; $i < $keyCount; $i++) {
            $kind = $i % 3;
            if ($kind === 0) {
                $plainWrites += $memory->set('runtime_ttl_plain_set_' . $i, 1, 2) ? 1 : 0;
            } elseif ($kind === 1) {
                $plainWrites += $memory->rateLimit('runtime_ttl_plain_rate_' . $i, 1, 2) ? 1 : 0;
            } else {
                $plainWrites += $memory->lock('runtime_ttl_plain_lock_' . $i, 2) !== false ? 1 : 0;
            }
        }
        $afterWrite = memory_stats_items($memory);
        Swoole\Coroutine::sleep(3.2);
        $beforeTrigger = memory_stats_items($memory);
        $plainReclaim = memory_drive_time_reclaim($memory, $baseline);
        $plainPassed = $plainWrites === $keyCount
            && ($afterWrite['business_cache_items'] ?? 0) >= $baseline + $keyCount
            && ($beforeTrigger['business_cache_items'] ?? -1) >= $baseline + $keyCount
            && ($plainReclaim['final']['business_cache_items'] ?? -1) <= $baseline
            && ($plainReclaim['maxWaveMs'] ?? 999999.0) < $maxWaveBudgetMs;
        $result['phases']['time_driven_ttl'] = [
            'baselineItems' => $baseline,
            'successfulWrites' => $plainWrites,
            'afterWrite' => $afterWrite,
            'beforeTrigger' => $beforeTrigger,
            'reclaim' => $plainReclaim,
            'passed' => $plainPassed,
        ];

        // Phase 2: make both the main business table and the TTL bookkeeping
        // table tombstone-dense, then append expired keys after those slots. The
        // scan must make progress round-robin without one unbounded blocking pass.
        $memory->clean();
        $tombBaseline = memory_stats_items($memory)['business_cache_items'];
        for ($i = 0; $i < $tombstoneCount; $i++) {
            if ($i % 2 === 0) {
                $memory->set('runtime_ttl_tomb_set_' . $i, 1, 60);
            } else {
                $memory->rateLimit('runtime_ttl_tomb_rate_' . $i, 1, 60);
            }
        }
        // Zend hash deletes trim trailing UNDEF slots back off nNumUsed, so a
        // live sentinel after the tombstone range is required to keep them.
        $memory->set('runtime_ttl_tomb_sentinel', 1);
        $tombBaseline++;
        for ($i = 0; $i < $tombstoneCount; $i++) {
            $memory->del($i % 2 === 0 ? 'runtime_ttl_tomb_set_' . $i : 'runtime_ttl_tomb_rate_' . $i);
        }
        $afterTombstones = memory_stats_items($memory);
        for ($i = 0; $i < $keyCount; $i++) {
            $memory->set('runtime_ttl_scan_' . $i, 1, 2);
        }
        $afterInsert = memory_stats_items($memory);
        Swoole\Coroutine::sleep(3.2);
        $beforeScanTrigger = memory_stats_items($memory);
        $scanReclaim = memory_drive_time_reclaim($memory, $tombBaseline, 14);
        $minimumUsedSlots = $tombstoneCount + $keyCount;
        $tombstoneLayoutValid = ($afterInsert['business_cache_num_used'] ?? 0) >= $minimumUsedSlots;
        $scanPassed = ($afterTombstones['business_cache_items'] ?? -1) <= $tombBaseline
            && $tombstoneLayoutValid
            && ($beforeScanTrigger['business_cache_items'] ?? -1) >= $tombBaseline + $keyCount
            && ($scanReclaim['final']['business_cache_items'] ?? -1) <= $tombBaseline
            && ($scanReclaim['maxWaveMs'] ?? 999999.0) < $maxWaveBudgetMs;
        $result['phases']['tombstone_bounded_scan'] = [
            'baselineItems' => $tombBaseline,
            'afterTombstones' => $afterTombstones,
            'afterInsert' => $afterInsert,
            'beforeTrigger' => $beforeScanTrigger,
            'minimumUsedSlotsExpected' => $minimumUsedSlots,
            'tombstoneLayoutValid' => $tombstoneLayoutValid,
            'reclaim' => $scanReclaim,
            'passed' => $scanPassed,
        ];

        Gene\Application::cleanup();
    } catch (Throwable $e) {
        $error = get_class($e) . ': ' . $e->getMessage();
    }
});

$passed = $error === null && count($warnings) === 0;
foreach ($result['phases'] as $phase) {
    $passed = $passed && ($phase['passed'] ?? false);
}
$result['error'] = $error;
$result['warningCount'] = count($warnings);
$result['warningSample'] = array_slice($warnings, 0, 10);
$result['passed'] = $passed;

echo json_encode($result, JSON_PRETTY_PRINT | JSON_UNESCAPED_SLASHES | JSON_UNESCAPED_UNICODE) . PHP_EOL;
exit($passed ? 0 : 1);
