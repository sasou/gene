<?php
// Standalone: php -d gene.cache_max_items=2 test/cache_v4_regression.php
use Gene\Cache\Cache;
use Gene\Di;

function verifyV4($ok, string $label): void {
    if (!$ok) throw new RuntimeException($label);
}

$source = new class {
    public int $calls = 0;
    public function read(...$args) {
        ++$this->calls;
        return $args[0];
    }
};
$store = new class {
    public array $items = [];
    public function get($key) {
        return is_array($key) ? array_intersect_key($this->items, array_flip($key)) : ($this->items[$key] ?? null);
    }
    public function set($key, $value, $ttl = 0) {
        $this->items[$key] = $value;
        return true;
    }
    public function incr($key, $step = 1) {
        return $this->items[$key] = ($this->items[$key] ?? 0) + $step;
    }
};
Di::set('v4store', $store);
$cache = new Cache(['sign' => 'v4:', 'versionSign' => 'version:', 'hook' => 'v4store']);
$cb = [$source, 'read'];
verifyV4($cache->cached(new stdClass(), ['ignored']) === null && !$store->items, 'non-array callback');
foreach ([false, null, '', 'a-b', 1, '1', ['nested' => false]] as $value) {
    $before = $source->calls;
    verifyV4($cache->cached($cb, [$value]) === $value, 'fill');
    verifyV4($cache->cached($cb, [&$value]) === $value && $source->calls === $before + 1, 'typed hit');
}
verifyV4($cache->cached($cb, ['a', 'b']) === 'a', 'argument boundaries');
verifyV4($cache->cachedBatch([[$cb, [false]], [$cb, [null]]]) === [false, null], 'batch');
try {
    $cache->processCached([$source], []);
    throw new RuntimeException('callback validation');
} catch (ValueError $expected) {}

$fields = ['group' => 7, 'item' => 9];
$cache->cachedVersion($cb, ['versioned'], $fields);
$before = $source->calls;
$cache->cachedVersion($cb, ['versioned'], $fields);
verifyV4($source->calls === $before, 'cold-cache bootstrap hit');
foreach ($store->items as $key => $_) {
    if (str_starts_with($key, 'version:')) {
        unset($store->items[$key]);
        break;
    }
}
$cache->cachedVersion($cb, ['versioned'], $fields);
verifyV4($source->calls === $before + 1, 'missing version');
$cache->cachedVersion($cb, ['versioned'], $fields);
verifyV4($source->calls === $before + 1, 'recreated version hit');

$memory = new Gene\Memory('cache-v4');
$memory->set('session', 'active', 60);
for ($i = 0; $i < 8; ++$i) $cache->processCached($cb, [$i]);
verifyV4($memory->get('session') === 'active', 'pinned Memory');
$before = $source->calls;
$cache->processCached($cb, ['short'], '1');
$cache->processCached($cb, ['short'], 1);
verifyV4($source->calls === $before + 1, 'normalized TTL');
sleep(2);
$cache->processCached($cb, ['short'], 1);
verifyV4($source->calls === $before + 2, 'expired');

$driver = new class {
    public array $values = [];
    public $ttl;
    public function set($key, $value, ...$unused) {
        $this->values[$key] = $value;
        return true;
    }
    public function setEx($key, $ttl, $value) {
        $this->ttl = $ttl;
        return $this->set($key, $value);
    }
    public function get($key, ...$unused) { return $this->values[$key] ?? false; }
    public function getMulti($keys) { return $keys ? [42 => 'number'] : false; }
};
$redis = (new ReflectionClass(Gene\Cache\Redis::class))->newInstanceWithoutConstructor();
$redis->obj = $driver;
foreach (['[1,2]', 'GENE4:1:[]', ['a' => 5]] as $value) {
    $redis->set('roundtrip', $value, '9');
    verifyV4($driver->ttl === 9 && $redis->get('roundtrip') === $value, 'Redis roundtrip');
}
$mem = (new ReflectionClass(Gene\Cache\Memcached::class))->newInstanceWithoutConstructor();
$mem->obj = $driver;
verifyV4($mem->get(['42']) === [42 => 'number'], 'numeric key');
verifyV4($mem->get([]) === false, 'getMulti failure');
$driver->values['literal'] = 'a:0:{}';
verifyV4($mem->get('literal') === 'a:0:{}', 'raw mode');
echo "cache v4 OK\n";
