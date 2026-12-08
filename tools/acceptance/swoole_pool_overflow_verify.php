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

$options = getopt('', ['pool::', 'borrowers::', 'wait-timeout::']);
$poolType = ($options['pool'] ?? 'db') === 'redis' ? 'redis' : 'db';
$poolClass = $poolType === 'redis' ? Gene\Cache\RedisPool::class : Gene\Pool::class;
$borrowers = max(2, (int) ($options['borrowers'] ?? 6));
$waitTimeout = max(0.05, (float) ($options['wait-timeout'] ?? 0.2));

$phpErrors = [];
set_error_handler(static function (int $severity, string $message) use (&$phpErrors): bool {
    $phpErrors[] = ['severity' => $severity, 'message' => $message];
    return true;
});

function overflow_error_count(array $errors, string $needle): int
{
    $count = 0;
    foreach ($errors as $error) {
        if (stripos((string) ($error['message'] ?? ''), $needle) !== false) {
            $count++;
        }
    }
    return $count;
}

function overflow_probe_command(string $poolType, object $connection): bool
{
    try {
        if ($poolType === 'redis') {
            $pong = $connection->ping();
            return $pong === true || $pong === 'PONG' || $pong === '+PONG';
        }
        return $connection->query('SELECT 1') !== false;
    } catch (Throwable $e) {
        return false;
    }
}

function overflow_direct_probe(string $poolType): ?string
{
    try {
        if ($poolType === 'redis') {
            if (!class_exists('Redis')) {
                return 'ext-redis is not loaded';
            }
            $redis = new Redis();
            $host = getenv('GENE_REDIS_HOST') ?: '127.0.0.1';
            $port = (int) (getenv('GENE_REDIS_PORT') ?: 6379);
            $timeout = (float) (getenv('GENE_REDIS_TIMEOUT') ?: 3);
            if (!$redis->connect($host, $port, $timeout)) {
                return "Redis connect failed for {$host}:{$port}";
            }
            $password = getenv('GENE_REDIS_PASS');
            if (is_string($password) && $password !== '' && !$redis->auth($password)) {
                return 'Redis AUTH failed';
            }
            $pong = $redis->ping();
            return ($pong === true || $pong === 'PONG' || $pong === '+PONG') ? null : 'Redis PING failed';
        }

        $dsn = getenv('GENE_MYSQL_DSN');
        $user = getenv('GENE_MYSQL_USER');
        if (!is_string($dsn) || $dsn === '' || !is_string($user) || $user === '') {
            return 'set GENE_MYSQL_DSN and GENE_MYSQL_USER';
        }
        $pdo = new PDO(
            $dsn,
            $user,
            getenv('GENE_MYSQL_PASS') ?: '',
            [PDO::ATTR_ERRMODE => PDO::ERRMODE_EXCEPTION, PDO::ATTR_PERSISTENT => false]
        );
        return $pdo->query('SELECT 1') === false ? 'PDO SELECT 1 failed' : null;
    } catch (Throwable $e) {
        return $e->getMessage();
    }
}

function overflow_create_pool(string $poolClass, string $name, string $configKey, int $max, ?int $maxOverflow, float $waitTimeout): object
{
    $options = [
        'min' => 1,
        'max' => $max,
        'idleTimeout' => 0,
        'waitTimeout' => $waitTimeout,
    ];
    if ($maxOverflow !== null) {
        $options['maxOverflow'] = $maxOverflow;
    }
    $pool = $poolClass::create($name, $configKey, $options);
    if (!is_object($pool)) {
        throw new RuntimeException("failed to create named pool {$name}");
    }
    return $pool;
}

function overflow_cap_scenario(
    string $poolType,
    string $poolClass,
    string $configKey,
    string $name,
    int $max,
    ?int $maxOverflow,
    float $waitTimeout,
    int $borrowers
): array {
    $pool = overflow_create_pool($poolClass, $name, $configKey, $max, $maxOverflow, $waitTimeout);
    $held = [];
    $borrowed = [];
    $nullBorrows = 0;
    $commandFailures = 0;
    try {
        for ($i = 0; $i < $max; $i++) {
            $connection = $pool->get();
            if (!is_object($connection)) {
                throw new RuntimeException("unable to saturate {$name}: borrow {$i} returned null");
            }
            if (!overflow_probe_command($poolType, $connection)) {
                $pool->remove();
                throw new RuntimeException("unable to saturate {$name}: liveness command failed");
            }
            $held[] = $connection;
        }

        $wg = new Swoole\Coroutine\WaitGroup();
        for ($i = 0; $i < $borrowers; $i++) {
            $wg->add();
            go(static function () use ($pool, $poolType, &$borrowed, &$nullBorrows, $wg): void {
                try {
                    $connection = $pool->get();
                    if (!is_object($connection)) {
                        $nullBorrows++;
                        return;
                    }
                    $borrowed[] = [
                        'connection' => $connection,
                        'commandOk' => overflow_probe_command($poolType, $connection),
                    ];
                } finally {
                    $wg->done();
                }
            });
        }
        $wg->wait();

        $statsWhileHeld = $pool->stats();
        $successCount = count($borrowed);
        foreach ($borrowed as $item) {
            if (!$item['commandOk']) {
                $commandFailures++;
            }
        }
        while (($item = array_shift($borrowed)) !== null) {
            if ($item['commandOk']) {
                $pool->put($item['connection']);
            } else {
                $pool->remove();
            }
        }
        while (($connection = array_shift($held)) !== null) {
            $pool->put($connection);
        }
        $statsReturned = $pool->stats();

        $expectedSuccesses = $maxOverflow === null ? $borrowers : min($maxOverflow, $borrowers);
        $expectedNulls = $borrowers - $expectedSuccesses;
        $passed = $successCount === $expectedSuccesses
            && $nullBorrows === $expectedNulls
            && $commandFailures === 0
            && ($statsWhileHeld['total'] ?? -1) === $max + $successCount
            && ($statsWhileHeld['overflow'] ?? -1) === $successCount
            && ($statsWhileHeld['using'] ?? -1) === $max + $successCount
            && ($statsReturned['total'] ?? -1) === $max
            && ($statsReturned['idle'] ?? -1) === $max
            && ($statsReturned['using'] ?? -1) === 0;

        return [
            'name' => $name,
            'max' => $max,
            'maxOverflow' => $maxOverflow,
            'borrowers' => $borrowers,
            'expectedSuccesses' => $expectedSuccesses,
            'successes' => $successCount,
            'nullBorrows' => $nullBorrows,
            'expectedNulls' => $expectedNulls,
            'commandFailures' => $commandFailures,
            'statsWhileHeld' => $statsWhileHeld,
            'statsReturned' => $statsReturned,
            'passed' => $passed,
        ];
    } finally {
        foreach ($borrowed as $item) {
            if (is_object($item['connection'] ?? null)) {
                $pool->remove();
            }
        }
        foreach ($held as $connection) {
            if (is_object($connection)) {
                $pool->remove();
            }
        }
        $pool->close();
    }
}

function overflow_driver_fallback_scenario(
    string $poolType,
    string $poolClass,
    string $configKey,
    array $driverBaseConfig,
    string $name,
    float $waitTimeout
): array {
    $pool = overflow_create_pool($poolClass, $name, $configKey, 1, 0, $waitTimeout);
    $held = null;
    try {
        $held = $pool->get();
        if (!is_object($held)) {
            throw new RuntimeException("unable to hold the sole connection in {$name}");
        }
        if (!overflow_probe_command($poolType, $held)) {
            $pool->remove();
            $held = null;
            throw new RuntimeException("held connection in {$name} failed liveness command");
        }

        $driverConfig = $driverBaseConfig;
        $driverConfig['pool'] = $name;
        $constructed = false;
        $exceptionClass = null;
        $exceptionMessage = null;
        $started = microtime(true);
        try {
            if ($poolType === 'redis') {
                $driver = new Gene\Cache\Redis($driverConfig);
            } else {
                $driver = new Gene\Db\Mysql($driverConfig);
            }
            $constructed = is_object($driver);
            unset($driver);
        } catch (Throwable $e) {
            $exceptionClass = get_class($e);
            $exceptionMessage = $e->getMessage();
        }
        $elapsedMs = (microtime(true) - $started) * 1000;

        $pool->put($held);
        $held = null;
        $statsAfterReturn = $pool->stats();
        $refusalFound = is_string($exceptionMessage)
            && stripos($exceptionMessage, 'direct-connect fallback refused') !== false;

        $returnedCleanly = ($statsAfterReturn['total'] ?? -1) === 1
            && ($statsAfterReturn['idle'] ?? -1) === 1
            && ($statsAfterReturn['using'] ?? -1) === 0;

        return [
            'name' => $name,
            'constructed' => $constructed,
            'exceptionClass' => $exceptionClass,
            'exceptionMessage' => $exceptionMessage,
            'elapsedMs' => round($elapsedMs, 3),
            'statsAfterReturn' => $statsAfterReturn,
            'returnedCleanly' => $returnedCleanly,
            'passed' => !$constructed
                && $refusalFound
                && $elapsedMs >= $waitTimeout * 500.0
                && $returnedCleanly,
        ];
    } finally {
        if (is_object($held)) {
            $pool->remove();
        }
        $pool->close();
    }
}

$probeError = overflow_direct_probe($poolType);
if ($probeError !== null) {
    fwrite(STDERR, "BLOCKED: backend direct probe failed: {$probeError}.\n");
    exit(2);
}

$config = new Gene\Config();
$driverBaseConfig = [];
$configKey = '';
if ($poolType === 'db') {
    $dsn = getenv('GENE_MYSQL_DSN');
    $user = getenv('GENE_MYSQL_USER');
    $password = getenv('GENE_MYSQL_PASS') ?: '';
    $configKey = 'acceptance_overflow_db';
    $config->set($configKey, [
        'class' => Gene\Db\Mysql::class,
        'params' => [[$dsn, $user, $password, [2 => 5]]],
    ]);
    $driverBaseConfig = [
        'dsn' => $dsn,
        'username' => $user,
        'password' => $password,
        'options' => [2 => 5],
    ];
} else {
    $redisParams = [
        'host' => getenv('GENE_REDIS_HOST') ?: '127.0.0.1',
        'port' => (int) (getenv('GENE_REDIS_PORT') ?: 6379),
        'timeout' => (float) (getenv('GENE_REDIS_TIMEOUT') ?: 3),
    ];
    $redisPass = getenv('GENE_REDIS_PASS');
    if (is_string($redisPass) && $redisPass !== '') {
        $redisParams['password'] = $redisPass;
    }
    $configKey = 'acceptance_overflow_redis';
    $config->set($configKey, [
        'class' => Gene\Cache\Redis::class,
        'params' => [$redisParams],
    ]);
    $driverBaseConfig = $redisParams;
}

$results = [];
$scenarioError = null;
Swoole\Coroutine\run(static function () use (
    $poolType, $poolClass, $configKey, $driverBaseConfig, $waitTimeout, $borrowers,
    &$results, &$scenarioError, &$phpErrors
): void {
    try {
        $runId = substr(str_replace('.', '', uniqid('', true)), -10);
        $scenarios = [
            ['cap_zero', 2, 0],
            ['cap_one', 2, 1],
            ['legacy_default', 2, null],
        ];
        foreach ($scenarios as [$label, $max, $cap]) {
            $beforeWarnings = overflow_error_count($phpErrors, 'overflow rejected');
            $result = overflow_cap_scenario(
                $poolType,
                $poolClass,
                $configKey,
                "ovf_{$label}_{$runId}",
                $max,
                $cap,
                $waitTimeout,
                $borrowers
            );
            $result['overflowRejectedWarnings'] = overflow_error_count($phpErrors, 'overflow rejected') - $beforeWarnings;
            if ($cap !== null && $result['overflowRejectedWarnings'] < 1) {
                $result['passed'] = false;
                $result['warningFailure'] = 'expected overflow rejection warning was not emitted';
            }
            if ($cap === null && $result['overflowRejectedWarnings'] !== 0) {
                $result['passed'] = false;
                $result['warningFailure'] = 'legacy unlimited overflow emitted a rejection warning';
            }
            $results[$label] = $result;
        }

        $beforeWarnings = overflow_error_count($phpErrors, 'overflow rejected');
        $results['driver_fallback_refused'] = overflow_driver_fallback_scenario(
            $poolType,
            $poolClass,
            $configKey,
            $driverBaseConfig,
            "ovf_driver_{$runId}",
            $waitTimeout
        );
        $results['driver_fallback_refused']['overflowRejectedWarnings'] =
            overflow_error_count($phpErrors, 'overflow rejected') - $beforeWarnings;

        Gene\Application::cleanup();
    } catch (Throwable $e) {
        $scenarioError = get_class($e) . ': ' . $e->getMessage();
    }
});

$poolClass::closeAll();
$poolClass::stopTimers();

$passed = $scenarioError === null;
foreach ($results as $result) {
    $passed = $passed && ($result['passed'] ?? false);
}

echo json_encode([
    'poolType' => $poolType,
    'class' => $poolClass,
    'borrowers' => $borrowers,
    'waitTimeout' => $waitTimeout,
    'results' => $results,
    'scenarioError' => $scenarioError,
    'phpErrorCount' => count($phpErrors),
    'phpErrorSample' => array_slice($phpErrors, 0, 20),
    'passed' => $passed,
], JSON_PRETTY_PRINT | JSON_UNESCAPED_SLASHES | JSON_UNESCAPED_UNICODE) . PHP_EOL;

exit($passed ? 0 : 1);
