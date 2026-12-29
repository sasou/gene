<?php
// Standalone: php test/v4_db_regression.php (gene + pdo_sqlite).
function checkDbV4($ok, string $case): void {
    if (!$ok) throw new RuntimeException($case);
}
function rejectDbV4(callable $fn): void {
    try { $fn(); } catch (ValueError $e) { return; }
    throw new RuntimeException('Expected ValueError');
}
class DbV4Row extends Gene\Orm\Model {
    protected static $table = 'items';
    protected static $primaryKey = 'order';
    protected static $fields = ['order', 'label', 'flag'];
    protected static $connection = 'db_v4';
    protected static $versionKeys = ['items.label' => 'label', 'items.order' => 'order'];
}
$db = new Gene\Db\Sqlite(['dsn' => 'sqlite::memory:']);
Gene\Di::set('db_v4', $db);
$cache = new class {
    public array $calls = [];
    public function updateVersion($fields) { $this->calls[] = $fields; return true; }
};
Gene\Di::set('cache', $cache);
$db->sql('CREATE TABLE items ("order" INTEGER PRIMARY KEY, label TEXT, flag INTEGER DEFAULT 0)')->execute();
$db->batchInsert('items', [['order'=>1,'label'=>'a'], ['label'=>'b','order'=>2]])->affectedRows();
checkDbV4(DbV4Row::find(2)['label'] === 'b', 'batch order and reserved primary key');
rejectDbV4(fn() => $db->batchInsert('items', [['label'=>'a'], ['flag'=>1]]));
foreach (['=', '!=', '<>', '<', '>', '<=', '>=', 'LIKE', 'not  like', 'IN', 'not in', 'is null', 'is not null'] as $op) {
    $value = in_array($op, ['IN','not in'], true) ? ['a'] : 'a';
    $rows = DbV4Row::findAll(['label'=>[$value, $op], 'order'=>[1, '=', 'Or']]);
    checkDbV4(count($rows) >= 1, $op);
}
foreach ([[], [1,2], [1,'unknown'], [1,'=','other'], [1=>'=']] as $bad) {
    rejectDbV4(fn() => DbV4Row::updateBy(['flag'=>0,'order'=>$bad], ['flag'=>1]));
}
checkDbV4(count($db->select('items')->in('flag IN ( ? )', [4=>0,8=>3])->all()) === 2, 'sparse binds');
rejectDbV4(fn() => $db->select('items')->in('', [1]));
checkDbV4(ini_set('gene.db_strict_identifiers', '1') !== false, 'INI');
rejectDbV4(fn() => $db->select('items i'));
rejectDbV4(fn() => $db->select('items', 'count(*)'));
checkDbV4(count($db->select('items','items.label')->limit(1,1)->all()) === 1, 'strict path');
ini_restore('gene.db_strict_identifiers');
foreach ([
    fn() => DbV4Row::createMany([['order'=>3,'label'=>'c']]),
    fn() => DbV4Row::insertIgnore(['order'=>4,'label'=>'d']),
    fn() => DbV4Row::updateOrCreate(['order'=>2], ['label'=>'new']),
    fn() => DbV4Row::updateOrCreate(['order'=>5], ['label'=>'e']),
    fn() => DbV4Row::toggle(1, 'flag'),
] as $write) {
    $cache->calls = [];
    $write();
    checkDbV4($cache->calls !== [], 'version invalidation');
}
$cache->calls = [];
DbV4Row::insertIgnore(['order'=>4,'label'=>'d']);
checkDbV4(!$cache->calls, 'ignored row');
$db->insert('items', ['label'=>'lazy']);
$db->lastId();
$db->affectedRows();
checkDbV4(count(DbV4Row::findAll(['label'=>'lazy'])) === 2, 'repeat execution');
$db->free();
try { $db->select('items')->all(); }
catch (Throwable $e) {
    checkDbV4(str_contains($e->getMessage(), 'no PDO connection'), 'free');
    echo "OK\n";
    exit(0);
}
throw new RuntimeException('Expected closed connection error');
