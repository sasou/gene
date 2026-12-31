<?php
/* [AUDIT 2026-08-23 SW-LOG] 线上事故复现：Swoole workerStart 里调用
 * workerReady()，扩展对矛盾配置（cache_reserve <= cache_max_items）发
 * E_WARNING；框架通过 set_error_handler 注册的 Gene\Exception::doError 把
 * warning 转成 Exception 抛出，workerStart 无人捕获 → Swoole 判定 worker
 * 致命（ERRNO 503）→ master 无限重启 worker → 服务始终不可用。
 *
 * 修复后语义：runtime_type >= 2（Swoole/resident/coroutine）时，
 * workerReady() 内的诊断一律走 gene_log_diag() 只写 error_log，不触发用户
 * 错误处理器；FPM 模式行为不变（warning 仍交给用户处理器，可转异常）。
 *
 * 6.2.12 起 cache_reserve 及其警告已删除：本脚本改为验证同样的配置在
 * 两种模式下都静默、不抛异常，且冻结后业务写入不受影响。
 *
 * 运行：php audit\repro\swoole_workerready_logonly.php
 */

error_reporting(E_ALL);

$fail = 0;
function check($label, $cond) {
    global $fail;
    echo ($cond ? "ok" : "FAIL"), "  {$label}\n";
    if (!$cond) {
        $fail++;
    }
}

/* 子进程脚本：注册 Gene 错误处理器后调用 workerReady()。 */
$childScript = sys_get_temp_dir() . '\\sw_workerready_logonly.php';
file_put_contents($childScript, <<<'PHP'
<?php
if (getenv('GENE_SWOOLE_MODE') === '1') {
    \Gene\Application::setRuntimeType('swoole');
}
\Gene\Exception::setErrorHandler('Gene\Exception::doError');
try {
    \Gene\Application::workerReady();
    echo "no-throw\n";
} catch (\Throwable $e) {
    echo "threw: ", $e->getMessage(), "\n";
}
PHP
);

$runChild = function ($swoole, $reserve, $maxItems) use ($childScript) {
    $cmd = sprintf('"%s" -n -d extension_dir=%s -d extension=pdo_sqlite -d extension=%s'
        . ' -d display_errors=stderr -d log_errors=1'
        . ' -d gene.cache_reserve=%d -d gene.cache_max_items=%d %s 2>&1',
        PHP_BINARY, 'D:\\wampServer-php8.1_x64_nts\\php_ext',
        'F:\\php_src\\php-8.1.30-src\\x64\\Release\\php_gene.dll',
        $reserve, $maxItems, escapeshellarg($childScript));
    if ($swoole) {
        putenv('GENE_SWOOLE_MODE=1');
    } else {
        putenv('GENE_SWOOLE_MODE');
    }
    exec($cmd, $o, $c);
    putenv('GENE_SWOOLE_MODE');
    return [implode("\n", $o), $c];
};

echo "== SW-LOG-1: Swoole 模式 + 原矛盾配置：静默、不抛异常 ==\n";
[$out, $code] = $runChild(true, 4096, 10000);
echo "  child exit={$code}\n";
check('workerReady 未抛异常（no-throw）', strpos($out, 'no-throw') !== false);
check('无 cache_reserve 警告', strpos($out, 'cache_reserve') === false);
check('子进程正常退出', $code === 0);

echo "== SW-LOG-2: Swoole 模式 + max_items=0：静默 ==\n";
[$out, $code] = $runChild(true, 4096, 0);
echo "  child exit={$code}\n";
check('workerReady 未抛异常（no-throw）', strpos($out, 'no-throw') !== false);
check('无 unbounded 提示', strpos($out, 'unbounded') === false);
check('子进程正常退出', $code === 0);

echo "== SW-LOG-3: FPM 模式同样静默 ==\n";
[$out, $code] = $runChild(false, 4096, 10000);
echo "  child exit={$code}\n";
check('FPM 下不抛异常', strpos($out, 'no-throw') !== false);

/* 业务键写入独立的表，数量超过 cache_reserve 也不会被拒绝。 */
echo "== SW-LOG-4: 冻结后 5000 个业务写入全部接受 ==\n";
$childScript4 = sys_get_temp_dir() . '\\sw_autoreserve_accept.php';
file_put_contents($childScript4, <<<'PHP'
<?php
class H { public function produce($p) { return ['p' => $p]; } }
\Gene\Application::setRuntimeType('swoole');
\Gene\Application::workerReady();
$cache = new \Gene\Cache\Cache(['sign' => 't:']);
$h = new H();
$ok = 0;
for ($i = 0; $i < 5000; $i++) {
    $r = $cache->processCached([$h, 'produce'], ["arg_$i"], 3600);
    if (is_array($r) && ($r['p'] ?? null) === "arg_$i") { $ok++; }
}
echo "accepted=$ok\n";
PHP
);
putenv('GENE_SWOOLE_MODE=1');
$cmd = sprintf('"%s" -n -d extension_dir=%s -d extension=%s'
    . ' -d display_errors=stderr -d log_errors=1'
    . ' -d gene.cache_reserve=4096 -d gene.cache_max_items=10000 %s 2>&1',
    PHP_BINARY, 'D:\\wampServer-php8.1_x64_nts\\php_ext',
    'F:\\php_src\\php-8.1.30-src\\x64\\Release\\php_gene.dll',
    escapeshellarg($childScript4));
exec($cmd, $o4, $c4);
putenv('GENE_SWOOLE_MODE');
$out4 = implode("\n", $o4);
echo "  child exit={$c4}\n";
check('5000 个业务写入全部接受（accepted=5000）', strpos($out4, 'accepted=5000') !== false);
check('子进程正常退出', $c4 === 0);
@unlink($childScript4);

/* [AUDIT 2026-08-23 IDEMPOTENT] workerReady() 被误放在 onRequest 里每请求
 * 调用时，第二次起必须早返回。 */
echo "== SW-LOG-5: 重复调用 workerReady()：幂等且静默 ==\n";
$childScript5 = sys_get_temp_dir() . '\\sw_workerready_idempotent.php';
file_put_contents($childScript5, <<<'PHP'
<?php
\Gene\Application::setRuntimeType('swoole');
\Gene\Application::workerReady();
\Gene\Application::workerReady();
\Gene\Application::workerReady();
echo "done\n";
PHP
);
putenv('GENE_SWOOLE_MODE=1');
$cmd = sprintf('"%s" -n -d extension_dir=%s -d extension=%s'
    . ' -d display_errors=stderr -d log_errors=1'
    . ' -d gene.cache_reserve=4096 -d gene.cache_max_items=10000 %s 2>&1',
    PHP_BINARY, 'D:\\wampServer-php8.1_x64_nts\\php_ext',
    'F:\\php_src\\php-8.1.30-src\\x64\\Release\\php_gene.dll',
    escapeshellarg($childScript5));
exec($cmd, $o5, $c5);
putenv('GENE_SWOOLE_MODE');
$out5 = implode("\n", $o5);
echo "  child exit={$c5}\n";
check('三次调用正常完成（done）', strpos($out5, 'done') !== false);
check('无 cache_reserve 警告', strpos($out5, 'cache_reserve') === false);
check('子进程正常退出', $c5 === 0);
@unlink($childScript5);

@unlink($childScript);

echo $fail === 0 ? "\nPASS\n" : "\nFAIL ({$fail})\n";
exit($fail === 0 ? 0 : 1);
