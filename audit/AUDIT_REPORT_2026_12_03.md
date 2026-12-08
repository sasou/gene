# Gene PHP 8.6 兼容性复审（2026-12-03）

审查基线：`ad7ffd8`（Gene 6.2.10），重点审查适配提交 `6f1b1d3` 及其相关构建和验收路径。

## 发现的问题

### P1：Windows 批量构建不能产出适配官方 VS18 PHP 的 8.6 DLL（已修复，见文末）

`tools/build_all.bat:60-61,78-79,97-98` 将 PHP 8.6 的 x64 和 x86 构建都硬编码为 `vs17`，并据此选择 SDK 启动器。即使安装了 VS2026，现有参数也无法为 8.6 切换到 `vs18`。脚本的成功计数只代表编译成功，不代表 DLL 可加载到目标 PHP。

按仓库记录，官方 Windows PHP 8.6 使用 VS18；本机 `php.exe -n -v` 显示的是 `NTS Visual C++ 2022 x64`。两者的 PHP 模块构建 ID 不同，不能将本机 DLL 作为官方 PHP 对应的发布产物。这不是 C 源码兼容缺陷，而是发布构建缺口。建议区分自举和发布目标，并以目标发行版实际加载扩展作为发布验收；本次未在官方 VS18 环境做加载验证。

### P2：FastCGI 验收仍尝试加载 PHP 8.6 已内建的 OPcache（已修复，见文末）

`tools/acceptance/fcgi_v3_verify.php:136-140` 强制添加 `zend_extension=php_opcache.dll`（Windows）或 `zend_extension=opcache`，没有先检测内建 OPcache。本机 8.6 的 `php.exe -n -m` 已列出 `Zend OPcache`；执行 `php.exe -n -d zend_extension=php_opcache.dll -d opcache.enable=1 --ri "Zend OPcache"` 可同时看到加载失败的启动警告和内建 OPcache 的信息。该警告不等同于内建 OPcache 不可用，也不一定会阻止 FastCGI worker 启动。本次未运行完整 FastCGI 验收。

同一脚本在 `:157-167,180-200` 以正文匹配判定成败，只打印编译计数，不要求 `compile=1` 实际命中编译路径。因此，即使全部回退到 eval，正文一致也仍可通过这部分验收。建议先探测内建 OPcache，只有旧环境确实需要时再动态加载，并对预期走编译路径的用例断言计数。`test/PerfV3Test.php:229-239,273-290` 已先尝试不加载模块，并验证编译和回退计数，可作为参照。

### P2：构建矩阵与回归通过不等于各目标环境均已验证

`README.md:241` 将 8.6.0 列入当前矩阵，但 `tools/build_all.bat` 的矩阵是构建入口，不是运行兼容性矩阵。已复验的平台为 Windows x64 NTS/vs17：`PerfV3Test` 通过 49/49，确实覆盖了 `php-cgi -T` 中的 OPcache 编译路径和关闭后的回退；`HttpClientTest` 则为 0/0，本机运行时未加载 cURL 或 Swoole。`SwooleEntryTest` 的通过也不能替代真实 Swoole worker 和协程的验收。

未独立验证官方 VS18、Windows x86/ZTS、Linux PHP-FPM 和真实 Swoole；也未重编更早的 PHP 版本。建议在发布说明中分别列出「可尝试构建」「本机回归通过」「发布目标验收通过」，不要以自举测试的通过数代替这些环境的证据。

## 适配代码判定

- `src/db/pool.c`、`src/cache/redis_pool.c`：两类对象都同步替换了对象基址回推和 `handlers.offset`，继续使用同一个结构成员偏移。未发现布局或所有权语义变化。
- `src/gene.h:123-132`、`src/router/router.c:803-810`：本机 PHP 8.6 头文件中 `zend_ini_bool_literal()` 要求字符串字面量，两处调用均符合；OPcache 的开关由 PHP 的布尔 INI 解析处理。与旧 `INI_BOOL` 的整数转换并非对任意字符串等价，但用于这两个布尔开关是合理的。`Zend OPcache` 仍以该名字注册，内建化不要求移除扩展名检查。
- `src/tool/monitor.c:111-146`：`zend_ini_string_ex()` 在本机 8.6 头文件中返回 `const char *`。调用方只读或复制，不修改、不释放该指针，const 调整正确。
- Demo 和测试中的显式可空参数、`(int)` 及 `is_float()` 替换保持原意。隐式可空参数和非规范类型转换的弃用并非全部始于 8.6，不影响改动本身的正确性。

## 复验范围

使用 `F:\php_src\php-8.6.0-src\x64\Release` 现有的 `php.exe`、`php_pdo_sqlite.dll` 和 `php_gene.dll`，按根 `AGENTS.md` 的 `-n` 和 `GENE_TEST_PHP_ARGS` 配置运行 `test/TestRunner.php`，报告通过。此次复验没有从源码重新编译，也没有修改扩展、构建或测试代码。

结论：现有证据支持这次 C 层适配在本机 PHP 8.6 NTS/vs17 下正确运行；尚不能据此宣称官方 Windows DLL 已具备发布条件，或其他 SAPI、线程模型和架构已完成兼容验收。

## 修复落地（2026-12-03，审计当日）

按要求仅修复代码层面的两个问题（P1 与 FastCGI 验收的 P2），环境维度的发布验证项忽略。改动尚未提交。

### P1 修复：`tools/build_all.bat` 支持 8.6 工具链切换

- 新增环境变量 `GENE_PHP86_VS`（`build_all.bat:9-13`）：默认 `vs17`（本机自举构建）；设为 `vs18` 时 8.6 的 x64/x86 构建（`:67-68,85-86`）改用 vs18 SDK 启动器，用于产出可加载进官方 php.net 二进制的发布 DLL。
- 非法取值直接报错退出；usage 帮助（`:131`）同步列出该变量。
- `vs18` 构建仍依赖本机安装 VS2026（目前未安装）。本修复只解除脚本层的硬编码，不构成发布验证。

### P2 修复：`fcgi_v3_verify.php` 探测内建 OPcache 并断言编译路径

- OPcache 探测（`:136-150`）：先用不带 `zend_extension` 的探针脚本检测 `opcache_get_status`；内建则直接使用，仅在缺失时回退按模块加载（Windows `php_opcache.dll`，其他平台 `opcache`），8.6 下不再产生重复加载的启动警告。OPcache 完全不可用时跳过 `compile=1` 组合（`:149`）并在输出中注明。
- 编译路径断言（`:175-188`）：计数器按 worker 累计，取每个闭包路由第 2–5 次请求的增量——`compile=1` 要求 `compiled +4 且 eval +0`，`compile=0` 反之，不满足即计失败。此前只做正文比对，即使全部回退 eval 也能通过验收。

### 验证结果

使用 `F:\php_src\php-8.6.0-src\x64\Release` 全套产物运行更新后的 FastCGI 验收（`--requests=50`）：输出 `opcache: built-in`，矩阵全部组合通过（含新增计数断言），结论 `ALL-PASS`。该轮 compile=1 的 run() 中位数比 eval 慢约 44.7%，样本量小，仅作参考，不代表稳态性能结论。`build_all.bat` 的批量构建未实际执行。
