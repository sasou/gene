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

$options = getopt('', ['ready-delay-ms::']);
$readyDelayMs = max(20.0, (float) ($options['ready-delay-ms'] ?? 20.0));

$warnings = [];
set_error_handler(static function (int $severity, string $message) use (&$warnings): bool {
    $warnings[] = ['severity' => $severity, 'message' => $message];
    return true;
});

function readiness_warning_count(array $warnings, string $needle): int
{
    $count = 0;
    foreach ($warnings as $warning) {
        if (stripos((string) ($warning['message'] ?? ''), $needle) !== false) {
            $count++;
        }
    }
    return $count;
}

$app = Gene\Application::getInstance();

// Outside a coroutine no other execution context on this thread can mark the
// worker ready, so waitWorkerReady must fail fast instead of blocking.
$beforeWarningCount = readiness_warning_count($warnings, 'worker not ready');
$nonCoroutineStarted = microtime(true);
$app->waitWorkerReady();
$nonCoroutineMs = (microtime(true) - $nonCoroutineStarted) * 1000;
$nonCoroutineWarnings = readiness_warning_count($warnings, 'worker not ready') - $beforeWarningCount;
$nonCoroutinePassed = $nonCoroutineMs < 200.0 && $nonCoroutineWarnings >= 1;

$heartbeats = 0;
$waiting = true;
$coroutineMs = -1.0;
$immediateMs = -1.0;
$error = null;

Swoole\Coroutine\run(static function () use ($app, $readyDelayMs, &$heartbeats, &$waiting, &$coroutineMs, &$immediateMs, &$error): void {
    try {
        go(static function () use ($app, $readyDelayMs): void {
            Swoole\Coroutine::sleep($readyDelayMs / 1000.0);
            $app->workerReady();
        });
        go(static function () use (&$heartbeats, &$waiting): void {
            while ($waiting) {
                $heartbeats++;
                Swoole\Coroutine::sleep(0.005);
            }
        });

        $started = microtime(true);
        $app->waitWorkerReady();
        $coroutineMs = (microtime(true) - $started) * 1000;
        $waiting = false;

        $immediateStarted = microtime(true);
        $app->waitWorkerReady();
        $immediateMs = (microtime(true) - $immediateStarted) * 1000;
    } catch (Throwable $e) {
        $error = get_class($e) . ': ' . $e->getMessage();
        $waiting = false;
    }
});

// With the current 1ms -> 50ms exponential backoff, a 20ms readiness delay is
// observed at the ~31ms wake-up (1+2+4+8+16). A fixed 1ms poll would complete
// much closer to the delay itself, so the lower bound is meaningful while the
// upper bound stays generous for loaded CI hosts.
$backoffLowerBoundMs = $readyDelayMs + 5.0;
$coroutinePassed = $error === null
    && $coroutineMs >= $backoffLowerBoundMs
    && $coroutineMs < 1000.0
    && $heartbeats >= 2;
$immediatePassed = $immediateMs >= 0.0 && $immediateMs < 100.0;
$passed = $nonCoroutinePassed && $coroutinePassed && $immediatePassed;

echo json_encode([
    'readyDelayMs' => $readyDelayMs,
    'nonCoroutine' => [
        'elapsedMs' => round($nonCoroutineMs, 3),
        'warningCount' => $nonCoroutineWarnings,
        'passed' => $nonCoroutinePassed,
    ],
    'coroutine' => [
        'elapsedMs' => round($coroutineMs, 3),
        'backoffLowerBoundMs' => round($backoffLowerBoundMs, 3),
        'heartbeats' => $heartbeats,
        'passed' => $coroutinePassed,
    ],
    'afterReady' => [
        'elapsedMs' => round($immediateMs, 3),
        'passed' => $immediatePassed,
    ],
    'error' => $error,
    'warnings' => array_slice($warnings, 0, 10),
    'passed' => $passed,
], JSON_PRETTY_PRINT | JSON_UNESCAPED_SLASHES | JSON_UNESCAPED_UNICODE) . PHP_EOL;

exit($passed ? 0 : 1);
