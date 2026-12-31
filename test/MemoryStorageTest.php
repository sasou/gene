<?php

/**
 * Persistent storage regression test.
 *
 *  - Business values (single-block arrays): round trip, COW isolation,
 *    overwrite and delete, with memory_business_zero_copy off and on.
 *  - Leaf -> directory promotion in the config table (used to leak the key).
 *  - LRU order across touch / delete / eviction / table rehash.
 *  - Crashes: abstract class or interface through DI, passing custom
 *    validator on a missing field.
 */

echo "=== Memory Storage Regression Test ===\n\n";

$fail = 0;
function check($name, $cond, $detail = '') {
    global $fail;
    if ($cond) {
        echo "✓ $name\n";
    } else {
        $fail++;
        echo "✗ $name" . ($detail !== '' ? " -- $detail" : '') . "\n";
    }
}

/* Runs code in a child process so INI_SYSTEM values apply and a crash is a failure, not an abort. */
function child($code, $ini = '') {
    $f = tempnam(sys_get_temp_dir(), 'gms');
    file_put_contents($f, "<?php\n" . $code);
    $args = getenv('GENE_TEST_PHP_ARGS') ?: '';
    exec(escapeshellarg(PHP_BINARY) . " $args $ini " . escapeshellarg($f) . ' 2>&1', $lines, $rc);
    unlink($f);
    return [$rc, trim(implode("\n", $lines))];
}

$roundTrip = <<<'PHP'
$m = new Gene\Memory('ms');
$row = ['id' => 1, 'name' => 'n', 'tags' => ['a', 'b'], 'meta' => []];
$rows = [];
for ($i = 0; $i < 50; $i++) { $row['id'] = $i; $row['name'] = "n$i"; $rows[] = $row; }
$holes = [1, 2, 3, 4, 5]; unset($holes[1], $holes[4]);
$ref = 'r'; $withRef = ['x' => &$ref, 'y' => [&$ref]];
$wide = []; for ($i = 0; $i < 300; $i++) { $wide["key_$i"] = ["key_" . ($i % 40) => $i, 'z' => "v$i"]; }
$numeric = ['a' => ['b' => 1]]; $obj = new ArrayObject(); $obj['7'] = 'seven'; $numeric['c'] = $obj->getArrayCopy();
$cases = [
    'empty' => [], 'nested empty' => [[], ['a' => []]], 'list' => range(1, 1000), 'rows' => $rows,
    'holes' => $holes, 'sparse' => [100 => 'a', -5 => 'b', 7 => 'c', PHP_INT_MAX => 'd'],
    'mixed' => ['a' => 1, 0 => 'z', 'b' => 1.5, 1 => null, 'c' => true, 'd' => false, '' => "bin\0ary"],
    'refs' => $withRef, 'wide' => $wide, 'numeric' => $numeric, 'deep' => [[[[['x' => [1, [2, ['y' => 'z']]]]]]]],
];
$bad = [];
foreach ($cases as $n => $v) {
    for ($pass = 0; $pass < 2; $pass++) {           /* insert, then overwrite */
        $m->set('k', $v);
        $a = $m->get('k');
        if ($a !== $v) $bad[] = "$n/$pass";
        $a['mut'] = 1;                              /* COW: must not reach the table */
        foreach ($a as $kk => $_) { if (is_array($a[$kk])) { $a[$kk][] = 'mut'; } }
        if ($m->get('k') !== $v) $bad[] = "$n/$pass cow";
    }
    $keep = $m->get('k');
    $m->del('k');
    if ($keep !== $v || $m->get('k') !== null && $m->get('k') !== false) $bad[] = "$n del";
}
$m->set('k', [1, 2, 3]); $a = $m->get('k'); $a[] = 4;
if ($a !== [1, 2, 3, 4]) $bad[] = 'append list';
$m->set('k', [5 => 'x']); $a = $m->get('k'); $a[] = 'y';
if ($a !== [5 => 'x', 6 => 'y']) $bad[] = 'append sparse';
$m->set('k', 'scalar'); if ($m->get('k') !== 'scalar') $bad[] = 'array->scalar';
echo $bad ? implode(',', $bad) : 'OK';
PHP;
foreach ([0, 1] as $zc) {
    [$rc, $out] = child($roundTrip, "-d gene.memory_business_zero_copy=$zc");
    check("business values round trip and stay isolated (zero_copy=$zc)", $rc === 0 && $out === 'OK', "rc=$rc $out");
}

$c = new Gene\Config();
$c->set('msleaf.a', 'leaf');
$c->set('msleaf.a.b', 1);
$c->set('msleaf.a.c', [1, 2, 3]);
check('config leaf is promoted to a directory', $c->get('msleaf.a') === ['b' => 1, 'c' => [1, 2, 3]],
    var_export($c->get('msleaf.a'), true));
$c->set('msleaf.a.c.name', 'x');
check('string key can be added to a stored list', $c->get('msleaf.a.c') === [1, 2, 3, 'name' => 'x']);
$c->set('msleaf', 'top');
$c->set('msleaf.z', 2);
check('top level leaf is promoted', $c->get('msleaf') === ['z' => 2]);

if (DIRECTORY_SEPARATOR === '/' && is_readable('/proc/self/status') || extension_loaded('FFI') && DIRECTORY_SEPARATOR === '\\') {
    $priv = function () {
        if (DIRECTORY_SEPARATOR === '/') {
            preg_match('/VmRSS:\s+(\d+)/', file_get_contents('/proc/self/status'), $m);
            return (int)$m[1] * 1024;
        }
        static $k = null;
        $k = $k ?: FFI::cdef('typedef struct{unsigned long cb;unsigned long pf;size_t a,b,c,d,e,f,g,h,priv;} PMC;'
            . 'void* GetCurrentProcess(void); int K32GetProcessMemoryInfo(void*,PMC*,unsigned long);', 'kernel32.dll');
        $p = $k->new('PMC');
        $k->K32GetProcessMemoryInfo($k->GetCurrentProcess(), FFI::addr($p), FFI::sizeof($p));
        return $p->priv;
    };
    $sub = 'msgrow.leaf.sub_' . str_repeat('x', 40);
    $run = function ($n) use ($c, $sub) { while ($n--) { $c->set('msgrow.leaf', 1); $c->set($sub, 1); } };
    $run(2000);
    $b = $priv();
    $run(100000);
    $grow = $priv() - $b;
    check('leaf promotion does not leak', $grow < 1024 * 1024, "$grow bytes");
} else {
    echo "- SKIP leak measurement (needs FFI on Windows or /proc)\n";
}

/* Model check: same operations against a plain PHP ordered map. */
[$rc, $out] = child(<<<'PHP'
mt_srand(7);
$c = new Gene\Cache\Cache(['sign' => 'lru:']);
$h = new class { public $calls = 0; function p($k) { $this->calls++; return [$k]; } };
$cap = 16; $model = []; $bad = 0;
for ($i = 0; $i < 60000; $i++) {
    /* phases: mostly misses, mostly hits, hammering one key */
    $k = 'k' . mt_rand(0, [400, 20, 1][intdiv($i, 500) % 3]);
    if (mt_rand(0, 9) === 0) {
        $c->unsetProcessCached([$h, 'p'], [$k]);
        unset($model[$k]);
        continue;
    }
    $before = $h->calls;
    if ($c->processCached([$h, 'p'], [$k]) !== [$k]) $bad++;
    $hit = $h->calls === $before;
    if ($hit !== isset($model[$k])) $bad++;
    if (!$hit) {
        $model[$k] = 1;
        if (count($model) > $cap) { reset($model); unset($model[key($model)]); }
    }
}
$n = (new Gene\Memory())->stats()['business_cache_items'];
echo $bad === 0 && $n === count($model) ? 'OK' : "bad=$bad items=$n model=" . count($model);
PHP, '-d gene.cache_max_items=16');
check('LRU evicts in the expected order', $rc === 0 && $out === 'OK', "rc=$rc $out");

/* workerReady() reserves nothing; business growth after the freeze must not touch the framework table. */
[$rc, $out] = child(<<<'PHP'
Gene\Application::setRuntimeType('swoole');
$c = new Gene\Config();
for ($i = 0; $i < 50; $i++) $c->set("fz$i.a", ["v$i", 'k' => $i]);
$slots = fn() => (new Gene\Memory())->stats()['cache_table_size'];
$a = $slots();
Gene\Application::workerReady();
Gene\Application::workerReady();
$b = $slots();
$held = $c->get('fz7.a');
$m = new Gene\Memory('fz');
for ($i = 0; $i < 20000; $i++) $m->set("k$i", [$i]);
$ok = $held === ['v7', 'k' => 7] && $m->get('k19999') === [19999];
for ($i = 0; $i < 50; $i++) $ok = $ok && $c->get("fz$i.a") === ["v$i", 'k' => $i];
echo $a === $b && $ok ? 'OK' : "slots $a -> $b ok=" . (int)$ok;
PHP, '-d gene.cache_max_items=10000');
check('workerReady reserves no slots, warns nothing, and frozen reads survive business growth',
    $rc === 0 && $out === 'OK', "rc=$rc $out");

[$rc, $out] = child(<<<'PHP'
abstract class MsAbs {} interface MsIface {}
foreach (['MsAbs', 'MsIface'] as $n) {
    try { Gene\Di::instance($n); echo 'none '; } catch (Error $e) { echo 'Error '; }
}
echo 'alive';
PHP);
check('abstract class and interface through DI throw', $rc === 0 && $out === 'Error Error alive', "rc=$rc $out");

[$rc, $out] = child(<<<'PHP'
$v = new Gene\Validate();
$v->init(['a' => 1]);
$v->addValidator('msok', function ($x = null) { return true; }, 'm');
$v->name('missing')->msok();
var_dump($v->valid());
echo 'alive';
PHP);
check('passing validator on a missing field', $rc === 0 && $out === "bool(true)\nalive", "rc=$rc $out");

echo "\n" . ($fail ? "FAILED: $fail\n" : "All passed\n");
exit($fail ? 1 : 0);
