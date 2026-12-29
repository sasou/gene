<?php
/**
 * V4 correctness fixes: version-cache seeding, lost-connection recovery,
 * IN column form, Http redirect options. No external service needed.
 */

function v4Case(string $label, callable $fn): void
{
    try {
        $ok = $fn();
    } catch (Throwable $e) {
        $ok = false;
        $label .= ' [' . get_class($e) . ': ' . $e->getMessage() . ']';
    }
    echo $ok ? "✓ $label\n" : "✗ $label\n";
}

/** Runs $fn and returns the message of whatever it throws. */
function v4Error(callable $fn): string
{
    try {
        $fn();
    } catch (Throwable $e) {
        return $e->getMessage();
    }
    return '';
}

class V4Source
{
    public int $calls = 0;

    public function read($value)
    {
        ++$this->calls;
        return $value;
    }
}

class V4Store
{
    public array $items = [];

    public function get($key)
    {
        return is_array($key) ? array_intersect_key($this->items, array_flip($key)) : ($this->items[$key] ?? null);
    }

    public function set($key, $value, $ttl = 0)
    {
        $this->items[$key] = $value;
        return true;
    }
}

class V4CountingStore extends V4Store
{
    public function incr($key, $step = 1)
    {
        return $this->items[$key] = ($this->items[$key] ?? 0) + $step;
    }

    public function dropVersion(): void
    {
        foreach ($this->items as $key => $_) {
            if (str_starts_with($key, 'ver:')) {
                unset($this->items[$key]);
                return;
            }
        }
    }
}

function v4Cache(string $name, V4Store $store): Gene\Cache\Cache
{
    Gene\Di::set($name, $store);
    return new Gene\Cache\Cache(['sign' => $name . ':', 'versionSign' => 'ver:', 'hook' => $name]);
}

echo "Version cache\n";
$methods = ['cachedVersion', 'processCachedVersion', 'cachedVersionBatch', 'processCachedVersionBatch'];
if (function_exists('apcu_fetch') && ini_get('apc.enable_cli')) {
    array_push($methods, 'localCachedVersion', 'localCachedVersionBatch');
} else {
    echo "SKIP: UNCOVERED localCachedVersion* (apcu not enabled)\n";
}
foreach ($methods as $method) {
    v4Case("$method: seeds missing versions, hits, invalidates", function () use ($method) {
        $store = new V4CountingStore();
        $cache = v4Cache('v4' . strtolower($method), $store);
        $source = new V4Source();
        $fields = ['group' => 7, 'item' => 9];
        $read = function () use ($cache, $method, $source, $fields) {
            $cb = [$source, 'read'];
            return str_ends_with($method, 'Batch')
                ? $cache->$method([[$cb, ['a']], [$cb, ['b']]], $fields, 60) === ['a', 'b']
                : $cache->$method($cb, ['a'], $fields, 60) === 'a';
        };
        $step = str_ends_with($method, 'Batch') ? 2 : 1;
        $ok = $read() && $source->calls === $step;
        $ok = $ok && $read() && $source->calls === $step;
        $cache->updateVersion(['item' => 9]);
        $ok = $ok && $read() && $source->calls === 2 * $step;
        $ok = $ok && $read() && $source->calls === 2 * $step;
        $store->dropVersion();
        $ok = $ok && $read() && $source->calls === 3 * $step;
        return $ok && $read() && $source->calls === 3 * $step;
    });
}
v4Case('store without incr(): never serves unverifiable data', function () {
    $cache = v4Cache('v4plain', new V4Store());
    $source = new V4Source();
    $cache->processCachedVersion([$source, 'read'], ['a'], ['item' => 1], 60);
    $cache->processCachedVersion([$source, 'read'], ['a'], ['item' => 1], 60);
    return $source->calls === 2;
});
v4Case('empty version fields: hit by default, refused in strict mode', function () {
    $cache = v4Cache('v4empty', new V4CountingStore());
    $source = new V4Source();
    $cache->cachedVersion([$source, 'read'], ['a'], [], 60);
    $cache->cachedVersion([$source, 'read'], ['a'], [], 60);
    $default = $source->calls;
    $cache->cachedVersion([$source, 'read'], ['a'], [], 60, true);
    return $default === 1 && $source->calls === 2;
});

echo "Http options\n";
v4Case('follow / max_redirects are known options', function () {
    $notices = [];
    set_error_handler(function ($no, $msg) use (&$notices) {
        $notices[] = $msg;
        return true;
    });
    v4Error(fn() => Gene\Http::request(['url' => 'http://127.0.0.1:1/', 'timeout' => 1, 'follow' => true, 'max_redirects' => 2]));
    restore_error_handler();
    return !preg_grep('/unknown option/', $notices);
});

if (!extension_loaded('pdo_sqlite')) {
    echo "SKIP: UNCOVERED database cases (pdo_sqlite missing)\n";
    exit(0);
}

/** A connection that dies on demand, in prepare() like a native-prepare driver. */
class V4DyingPdo extends PDO
{
    public bool $dead = false;
    public bool $open = false;
    public string $error = 'SQLSTATE[HY000]: General error: 2006 MySQL server has gone away';

    private function check(): void
    {
        if ($this->dead) {
            throw new PDOException($this->error);
        }
    }

    #[ReturnTypeWillChange]
    public function prepare($query, $options = [])
    {
        $this->check();
        return parent::prepare($query, $options);
    }

    public function beginTransaction(): bool
    {
        $this->check();
        return $this->open = parent::beginTransaction();
    }

    public function commit(): bool
    {
        $this->check();
        $this->open = false;
        return parent::commit();
    }

    public function rollBack(): bool
    {
        $this->check();
        $this->open = false;
        return parent::rollBack();
    }

    public function inTransaction(): bool
    {
        return $this->open;
    }
}

$file = tempnam(sys_get_temp_dir(), 'v4db');
$setup = new PDO('sqlite:' . $file);
$setup->exec('CREATE TABLE items (id INTEGER PRIMARY KEY, platform TEXT)');
$setup->exec("INSERT INTO items VALUES (1,'a'),(2,'b'),(3,'c')");
$setup = null;

$slot = new ReflectionProperty(Gene\Db\Sqlite::class, 'pdo');
$slot->setAccessible(true);
$open = function (bool $dead = true) use ($file, $slot): array {
    $db = new Gene\Db\Sqlite(['dsn' => 'sqlite:' . $file]);
    $pdo = new V4DyingPdo('sqlite:' . $file, null, null, [PDO::ATTR_ERRMODE => PDO::ERRMODE_EXCEPTION, PDO::ATTR_DEFAULT_FETCH_MODE => PDO::FETCH_ASSOC]);
    $pdo->dead = $dead;
    $slot->setValue($db, $pdo);
    return [$db, $pdo];
};
$fresh = fn($db): bool => is_object($slot->getValue($db)) && !$slot->getValue($db) instanceof V4DyingPdo;
$count = fn(): int => (int) (new PDO('sqlite:' . $file))->query('SELECT count(*) FROM items')->fetchColumn();

echo "Lost connection\n";
$replayed = [
    'IN list and a column containing "for"' => 'SELECT platform FROM items WHERE id IN (?,?)',
    'aggregate' => 'SELECT count(*) FROM items WHERE id IN (?,?)',
    'subquery' => "SELECT id FROM items WHERE platform <> 'x for y' AND id IN (SELECT id FROM items WHERE id = ? OR id = ?)",
];
foreach ($replayed as $label => $sql) {
    v4Case("plain read is repeated once: $label", function () use ($open, $fresh, $sql) {
        [$db] = $open();
        return count($db->sql($sql, [1, 2])->all()) >= 1 && $fresh($db);
    });
}
$refused = [
    'unknown function' => 'SELECT random() FROM items',
    'quoted function' => 'SELECT "random"() FROM items',
    'row lock' => 'SELECT id FROM items FOR UPDATE',
    'row lock after a quoted name' => 'SELECT id FROM "items" FOR UPDATE',
    'comment' => 'SELECT id FROM items -- x',
    'several statements' => 'SELECT id FROM items; DELETE FROM items',
];
foreach ($refused as $label => $sql) {
    v4Case("not repeated: $label", function () use ($open, $fresh, $sql) {
        [$db] = $open();
        return str_contains(v4Error(fn() => $db->sql($sql)->all()), 'gone away') && $fresh($db);
    });
}
v4Case('write is not replayed, the handle recovers', function () use ($open, $fresh, $count) {
    [$db] = $open();
    $before = $count();
    $error = v4Error(fn() => $db->insert('items', ['platform' => 'w'])->affectedRows());
    $kept = $count() === $before;
    $db->insert('items', ['platform' => 'w'])->affectedRows();
    return str_contains($error, 'gone away') && $kept && $fresh($db) && $count() === $before + 1;
});
v4Case('inside a transaction the connection is not swapped until rollBack()', function () use ($open, $fresh, $count) {
    [$db, $pdo] = $open(false);
    $before = $count();
    $db->beginTransaction();
    $pdo->dead = true;
    $first = v4Error(fn() => $db->insert('items', ['platform' => 't'])->affectedRows());
    $second = v4Error(fn() => $db->sql('SELECT id FROM items')->all());
    $same = !$fresh($db);
    v4Error(fn() => $db->rollBack());
    return str_contains($first, 'gone away') && str_contains($second, 'gone away')
        && $same && $fresh($db) && $count() === $before;
});
v4Case('nested transaction(): only the outermost level reconnects', function () use ($open, $fresh, $count) {
    [$db, $pdo] = $open(false);
    $before = $count();
    $seen = new stdClass();
    $error = v4Error(fn() => $db->transaction(function () use ($db, $pdo, $fresh, $seen) {
        $pdo->dead = true;
        v4Error(fn() => $db->transaction(fn() => $db->insert('items', ['platform' => 'n'])->affectedRows()));
        $seen->swapped = $fresh($db);
        $db->insert('items', ['platform' => 'n'])->affectedRows();
    }));
    return $seen->swapped === false && str_contains($error, 'gone away') && $fresh($db) && $count() === $before;
});
v4Case('transaction(): recovers when the callback hides the disconnect', function () use ($open, $fresh) {
    [$db, $pdo] = $open(false);
    $error = v4Error(fn() => $db->transaction(function () use ($pdo) {
        $pdo->dead = true;
        throw new RuntimeException('wrapped');
    }));
    return $error === 'wrapped' && $fresh($db);
});
v4Case('failed reconnect is retried by the next statement', function () use ($open, $slot, $file) {
    [$db] = $open();
    $config = new ReflectionProperty(Gene\Db\Sqlite::class, 'config');
    $config->setAccessible(true);
    $good = $config->getValue($db);
    $config->setValue($db, ['dsn' => 'sqlite:' . $file . '/missing/x.db'] + $good);
    $first = v4Error(fn() => $db->sql('SELECT id FROM items')->all());
    $config->setValue($db, $good);
    return str_contains($first, 'gone away') && count($db->sql('SELECT id FROM items')->all()) >= 3;
});
v4Case('other errors leave the connection alone', function () use ($open, $fresh) {
    [$db] = $open(false);
    return v4Error(fn() => $db->sql('SELECT nope FROM items')->all()) !== '' && !$fresh($db);
});

echo "IN()\n";
v4Case("in('id', [..]) column form", function () use ($file) {
    $db = new Gene\Db\Sqlite(['dsn' => 'sqlite:' . $file]);
    return count($db->select('items')->in('id', [1, 3])->all()) === 2
        && count($db->select('items')->in('id in(?)', [1, 3])->all()) === 2
        && v4Error(fn() => $db->select('items')->in('id', [])->all()) !== '';
});
v4Case('Query write on a versionKeys model survives a throwing error handler', function () use ($file) {
    eval('class V4Versioned extends Gene\Orm\Model {
        protected static $table = "items"; protected static $primaryKey = "id";
        protected static $fields = ["id", "platform"]; protected static $connection = "v4orm";
        protected static $versionKeys = ["items.id" => "id"];
    }');
    Gene\Di::set('v4orm', new Gene\Db\Sqlite(['dsn' => 'sqlite:' . $file]));
    set_error_handler(function ($no, $msg) { throw new ErrorException($msg); });
    try {
        return V4Versioned::query()->where(['id' => 1])->update(['platform' => 'z']) === 1;
    } finally {
        restore_error_handler();
    }
});
unset($open);
gc_collect_cycles();
@unlink($file);

echo "Standalone V4 scripts\n";
$args = getenv('GENE_TEST_PHP_ARGS') ?: '';
foreach (['cache_v4_regression.php' => '-d gene.cache_max_items=2', 'v4_db_regression.php' => '', 'v4_defense.php' => ''] as $script => $extra) {
    v4Case($script, function () use ($script, $extra, $args) {
        $lines = [];
        exec(escapeshellarg(PHP_BINARY) . " $args $extra " . escapeshellarg(__DIR__ . DIRECTORY_SEPARATOR . $script) . ' 2>&1', $lines, $code);
        if ($code !== 0) {
            throw new RuntimeException(implode(' | ', $lines));
        }
        return str_ends_with((string) end($lines), 'OK');
    });
}
