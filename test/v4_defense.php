<?php
// Standalone CLI regression. Run with the newly built extension.
function checkV4(bool $ok, string $case): void {
    if (!$ok) throw new RuntimeException($case);
}
final class V4Controller {
    public function mixedAction($params) { return $params; }
}
ob_start();
$enabled = ini_get('gene.enable_execute');
checkV4($enabled !== false && class_exists(Gene\Execute::class, false) === (bool)(int)$enabled, 'Execute registration');
checkV4(ini_set('gene.enable_execute', '1') === false, 'system only');
$router = new Gene\Router();
$method = 'GeT';
$router->__call($method, ['/v4check', 'V4Controller@mixedAction']);
checkV4(bin2hex($method) === '476554', 'method unchanged');
$action = 'MixedAction';
checkV4(Gene\Router::dispatch(V4Controller::class, $action, [42]) === [42], 'dispatch');
checkV4(bin2hex($action) === '4d69786564416374696f6e', 'action unchanged');
Gene\Di::set('v4Store', new class {
    public function get($key) { return null; }
    public function set($key, $value, $ttl = 0) { return true; }
    public function delete($key) { return true; }
});
$seen = [];
for ($i = 0; $i < (int)($argv[1] ?? 100); ++$i) {
    $s = new Gene\Session(['driver' => 'v4Store', 'hash_mode' => $i % 6]);
    $id = $s->getSessionId();
    checkV4(preg_match('/^[a-f0-9]{64}$/D', $id) && !isset($seen[$id]), 'SID');
    $seen[$id] = true;
}
$s->load();
checkV4($s->getSessionId() === $id, 'fresh SID stable');
$s->setSessionId('previousId');
$s->getSessionId();
$s->load();
checkV4($s->getSessionId() !== 'previousId', 'missing record rotated');
@Gene\Exception::doError(E_WARNING, 'suppressed');
Gene\Exception::doError(E_DEPRECATED, 'v4 deprecation');
Gene\Application::setEnvironment(2);
ob_start();
Gene\Exception::doException(new RuntimeException('private detail'));
checkV4(ob_get_clean() === 'Internal Server Error', 'production response');
ob_end_clean();
echo "OK\n";
