# Gene 验收工具

常规 acceptance 脚本只消费人工准备好的 PHP、Gene、FPM/Swoole、数据库与 Redis 环境；`linux_swoole_verify.sh` 默认会编译 Gene，但不会安装依赖或修改服务配置。

```bash
php tools/acceptance/run_acceptance.php \
  --profile=fpm \
  --config=tools/acceptance/config/fpm.example.json \
  --output=audit/results/fpm-<run-id>
```

Swoole profile 会执行 `gene.swoole_getcid_capi` 与
`gene.route_precompile` 的四组开关矩阵，并要求 `RESULT-DIGEST` 一致。
配置内不应保存密码；连接凭据由已准备的服务环境注入。

路由预编译灰度流程：

1. 先在目标 Linux 环境执行 Swoole profile，并保存四组结果。
2. 仅将 `gene.route_precompile=1` 配置到约 5% worker 的独立实例组。
3. 连续观察 24 小时的错误率、p99、RSS、`Memory::stats()` 中的
   `route_pc_items` 与 `co_contexts_watermark`。
4. 出现 crash、digest 不一致、UAF/OOB，或 p99/CPU 每请求退化超过 3%
   时，关闭该 INI 开关并保留输出目录作为回归证据。

## 版本回归验证脚本

- `verify_5_6_6.php`（FPM/CLI，Windows 可跑）：5.6.6 内存与高并发审计落地项——`swoole_getcid_capi` / `cache_max_items` / `route_precompile` / `closure_src_cache_max` INI 注册、`Memory::stats()` 字段、业务缓存上限 + 近似 LRU 淘汰、`processCached` 多轮稳定性。
  `php tools/acceptance/verify_5_6_6.php`；`php -d gene.cache_max_items=10 tools/acceptance/verify_5_6_6.php` 复验淘汰行为。
- `verify_5_6_6_swoole.php`（仅 Linux + Swoole）：脚本自起 Swoole HTTP Server，注册闭包/MCA 直派/动态/带钩子/404 五类路由，`workerReady()` 后协程高并发自打流量逐条校验。四组 `capi × precompile` 开关矩阵要求输出 `ALL-PASS` 且 `RESULT-DIGEST` 完全一致。
  其中 404 用例注册 `->error(404, ...)`（整数事件名，注册为 `error:404`），期望响应体恰为 `R:404`；若返回 "Unknown Url" 警告即整数事件名未生效。
- `fcgi_v3_verify.php`（Windows/Linux，无需 Web 服务器）：Performance V3 的 FPM 等价验收。自起 `php-cgi -b` FastCGI worker（与 FPM 子进程同一请求生命周期），`route_eval_compile × memory_business_zero_copy` 四格矩阵（opcache 开）跑 `test/fixtures/perfv3` 与 demo，要求 `ALL-PASS` 且 `RESULT-DIGEST` 一致，并输出服务端 `run()` 中位数与 eval/compiled 计数。
  `php tools/acceptance/fcgi_v3_verify.php --args="<同 GENE_TEST_PHP_ARGS>" --requests=1500`
- `swoole_v3_singleflight.php`（仅 Linux + Swoole）：`gene.cache_fill_wait_ms` 回源合并。`=0` 时 50 协程同 key 各自回源且并发峰值 50；`>0` 时只回源 1 次、合并 49 次，并校验抛异常/含对象结果不共享、`cachedVersion` 不合并、无残留 in-flight。
  `php -d gene.runtime_type=2 -d gene.cache_fill_wait_ms=0 tools/acceptance/swoole_v3_singleflight.php`，再以 `=2000` 运行一次。
- 两者已被 `config/*.example.json` 的 `functional_commands` / `swoole_verify_script` 引用，随 `run_acceptance.php` 一起执行；`linux_swoole_verify.sh` 的 `swoole-matrix` 阶段也直接驱动后者。

## 请求内存与隔离

同一 PHP、相同 INI 下分别加载基线和新扩展，每次使用新 CLI 进程，关闭 `gene.ctx_pool_prewarm`。例如：

```bash
php -n -d extension="$GENE_SO" -d gene.runtime_type=1 tools/acceptance/request_hotpath.php 150000
php -n -d extension="$GENE_SO" -d gene.runtime_type=2 tools/acceptance/request_hotpath.php 150000
```

`median_ns` 是预热后 7 轮读取与 `cleanup()` 的单次耗时中位数。模式 1 读取 CLI 超全局；模式 2 还包含 `initSwoole()` 请求替身注入，未启动真实协程。`first_read_zend_bytes` 是首次读取前后的 `memory_get_usage()` 差值，模式 2 包含首次常驻上下文分配，模式 1 不含模块全局区。仅在同一模式内对比，不能推算 HTTP 吞吐或进程 RSS。

请求槽位内联后，每个空闲池条目比之前多 9 个 zval，活跃请求省去外层哈希表。Linux 验收仍需跑 `linux_swoole_verify.sh`：`context-manual` / `context-auto` 在协程切换前保留内层请求、快照和 CGI 视图，唤醒后校验请求体、请求头和内外层参数隔离；吞吐、p99 和 RSS 以真实 HTTP 入口压测为准。

## ORM（Gene\Orm）

`test/OrmTest.php` 已纳入 `TestRunner.php`（functional 默认命令会跑到）。
在 Linux 编译安装含 `src/orm/` 的扩展后，验收应看到 ORM class surface + SQLite CRUD 用例通过。

Swoole 长跑 / 池压测仍用既有 `swoole_context_soak.php`、`pool_concurrency.php`：
ORM 不额外持有连接，仅要求 `db.instance=true` + Pool，并在请求 `cleanup()`。

## MySQL / Redis 专项验证

`mysql_redis_verify.sh` — 面向任意 MySQL/Redis 服务的 DB/Redis 快速验收，
头部「部署配置」段集中填写 DSN/账号/Redis 地址（同名环境变量可覆盖，密码留空则交互询问）：

```bash
# 前置：MySQL 密码必填（GENE_MYSQL_PASS），Redis 有密码时给 GENE_REDIS_PASS。
export GENE_MYSQL_PASS='***'
export GENE_REDIS_PASS='***'        # 无密码可省
bash tools/acceptance/mysql_redis_verify.sh          # preflight + 直连/Gene层探测 + 池并发 + tx-hygiene
bash tools/acceptance/mysql_redis_verify.sh --full   # 追加 exec linux_swoole_verify.sh --all
```

阶段：`mysql-raw`（PDO）→ `mysql-gene`（`Gene\Db\Mysql`）→ `redis-raw`（ext-redis）→
`redis-gene`（`Gene\Cache\Redis` 往返）→ `mysql-pool` / `redis-pool`（`pool_concurrency.php`
200 协程 × 1000 迭代，**每次借用执行一条真实命令**：redis `PING` / db `SELECT 1`，
失败计入 `commandFailures` 并走 `remove()` 弃连接而非放回池）→ `tx-hygiene`
（`audit/repro/tx_leak_pool.php`）。各阶段输出落 `$OUT/status.tsv` 与 `summary.txt`。

## V3 生命周期与日志探针

`linux_swoole_verify.sh --all` 还会执行以下线上门禁：

- `pool_lifecycle_verify.php`：分别对 DB/Redis 池构造满池排队、`recycleIdle()` 与借还交错、`close()` 与借还交错；输出 `*-pool-lifecycle.json`，三场景必须全部 `passed=true`。
- `log_rotation_verify.php`：以 `gene.log_keep_open=1` 验证 rename、copytruncate、`SIGKILL` 异常退出；输出 `log-rotation.json` 与 `log-rotation-artifacts/`，异常退出前写入的行数必须完整。
- `environment.txt`：记录 `git_head`、工作树状态、Gene 模块 SHA-256 与 `GENE_TEST_PHP_ARGS`，用于回填二进制和源码指纹。

单独执行：

```bash
php -d gene.runtime_type=2 tools/acceptance/pool_lifecycle_verify.php \
  --pool=db --pool-max=4 --workers=32 --iterations=100
php -d gene.runtime_type=2 tools/acceptance/pool_lifecycle_verify.php \
  --pool=redis --pool-max=4 --workers=32 --iterations=100
php -d gene.runtime_type=2 -d gene.log_keep_open=1 -d gene.log_reopen_interval=1 \
  tools/acceptance/log_rotation_verify.php --output=/tmp/gene-log-rotation
```

池探针沿用 `GENE_MYSQL_*` / `GENE_REDIS_*` 环境变量。`RUN_LOG_ROTATION=0` 可跳过日志探针；关闭 V3 计划时不得跳过。

## 2026-12-06 Swoole 运行时修复专项

`linux_swoole_verify.sh` 现在固定追加以下运行时修复验收阶段（通用 soak 不会压到这些路径）：

- `memory-ttl-runtime`（`swoole_memory_ttl_verify.php`）：写入 2s TTL 的唯一 `Memory::set` / `rateLimit` / `lock` 业务键后停写停读，先确认过期后未触发回收时数量仍未下降，再只通过后续新协程 ctx 分配触发时间驱动回收；再用约 900 个已删除 TTL 键制造墓碑密集哈希表，验证过期键最终清零且单波 ctx 分配耗时低于预算（默认 500ms，可用 `--max-wave-ms` 调整）。判据关注 `business_cache_items` 回到基线；波次耗时是防止无界扫描的工程预算，不是性能基准。
- `dead-ctx-probe` / `dead-ctx-sweep`（`swoole_dead_ctx_verify.php`）：均以 `gene.swoole_auto_cleanup=0` 运行。probe 模式在高 `co_contexts_max` 下制造不 cleanup 的死协程，再用会 cleanup 的新协程触发增量探测，要求 `co_contexts_probe_reclaimed>0`、最终 `co_contexts_items=0` 且不触发全量 sweep；sweep 模式在低 `co_contexts_max=32` 下触发容量 sweep，要求 `co_contexts_sweep_count>0`、活动长协程数据不丢、最终驻留归零。
- `readiness-runtime`（`swoole_readiness_verify.php`）：非协程上下文调用 `waitWorkerReady()` 必须快速返回并发出 not-ready warning；协程内延迟约 20ms 调用 `workerReady()`，等待方应按 1ms→50ms 指数退避在后续唤醒点返回，同时 heartbeat 协程继续运行，最后 ready 后再次等待必须接近零耗时。
- `mysql-pool-overflow` / `redis-pool-overflow`（`swoole_pool_overflow_verify.php`，随 `--mysql` / `--redis` 启用）：以 `max=2`、`waitTimeout=0.2s` 占满连接池，分别验证显式 `maxOverflow=0` 全拒绝、`maxOverflow=1` 只允许 1 个溢出连接、默认缺省 `-1` 保持旧版无限溢出兼容；另用 `max=1,maxOverflow=0` 占住唯一连接后构造 `Gene\Db\Mysql` / `Gene\Cache\Redis` 驱动对象，必须抛出 `direct-connect fallback refused`，不得绕过上限直连。每个借用连接都执行 `SELECT 1` / `PING` 活性命令。

单独运行示例（`GENE_TEST_PHP_ARGS` 可取 `environment.txt` 中同一次验收的扩展加载参数）：

```bash
php $GENE_TEST_PHP_ARGS -d gene.runtime_type=2 -d gene.swoole_auto_cleanup=0 \
  tools/acceptance/swoole_memory_ttl_verify.php
php $GENE_TEST_PHP_ARGS -d gene.runtime_type=2 -d gene.swoole_auto_cleanup=0 \
  -d gene.co_contexts_max=4096 tools/acceptance/swoole_dead_ctx_verify.php --mode=probe
php $GENE_TEST_PHP_ARGS -d gene.runtime_type=2 -d gene.swoole_auto_cleanup=0 \
  -d gene.co_contexts_max=32 tools/acceptance/swoole_dead_ctx_verify.php --mode=sweep
php $GENE_TEST_PHP_ARGS -d gene.runtime_type=2 \
  tools/acceptance/swoole_readiness_verify.php
php $GENE_TEST_PHP_ARGS -d gene.runtime_type=2 \
  tools/acceptance/swoole_pool_overflow_verify.php --pool=db
php $GENE_TEST_PHP_ARGS -d gene.runtime_type=2 \
  tools/acceptance/swoole_pool_overflow_verify.php --pool=redis
```

`POOL_OVERFLOW_BORROWERS`、`POOL_OVERFLOW_WAIT_TIMEOUT` 与 `RUNTIME_FIX_TIMEOUT` 可在一键脚本中调整；输出文件分别为 `memory-ttl-runtime.json`、`dead-ctx-{probe,sweep}.json`、`readiness-runtime.json` 与 `*-pool-overflow.json`。

## Linux Swoole 一键验证

在 **Linux** 上构建并跑隔离全测、四组 Swoole 开关矩阵、手动/自动 Context cleanup soak、入口适配验证。发布验收以 Linux 为准。

`linux_swoole_verify.sh` 的入口验证阶段（`tools/acceptance/swoole_entry_verify.php`）：

- `entry-matrix`：`handleSwoole` 入口跑 `swoole_getcid_capi × route_precompile` 四格，digest 一致 + ALL-PASS×4；
- `entry-soak`：`--soak=100000` 次真实 HTTP 请求后经 `handleSwoole` 收口，断言 `co_contexts_items=0`、`ctx_pool` 不超限；
- `entry-bench-{manual,init,handle}`：九参手写 / `initSwoole`+手动 / `handleSwoole` 三入口各打空控制器、echo、JSON、DI 四类路径，输出吞吐/p50/p99/RSS；`entry-bench-equiv` 要求三入口 `RESULT-DIGEST` 完全一致（语义等价证明）。`RUN_ENTRY_BENCH=0` 可跳过。

单独运行：

```bash
php tools/acceptance/swoole_entry_verify.php --entry=handle
php tools/acceptance/swoole_entry_verify.php --entry=handle --soak=100000
for e in manual init handle; do php tools/acceptance/swoole_entry_verify.php --entry=$e --bench; done
```

`GENE_MYSQL_DSN`/`GENE_REDIS_HOST` 存在时脚本会经 `pools()+startPools()` 真实建池，`workerExit`/`workerStop` 对应 `stopPoolTimers()`/`closePools()`，顺带覆盖编排 API 的真实生命周期路径。

macOS 只需编出扩展：`tools/mac_build.sh`（见仓库根 `AGENTS.md`）。

```bash
bash tools/acceptance/linux_swoole_verify.sh
# `sh tools/acceptance/linux_swoole_verify.sh` 亦可：脚本顶部含 sh→bash 重引导
# （CentOS7 的 sh 是 bash4.2 POSIX 模式，禁用 <(...) 进程替换，会在 mapfile 行报语法错误）。
```

仓库内 demo 闭环验证（**无外部服务依赖**：db→sqlite 文件、session/cache→进程级 Memory、只建 dbPool）：

```bash
bash tools/acceptance/linux_swoole_verify.sh --demo
# 等价于 GENE_DEMO_LOCAL=1 + 以 <repo>/demo 为 web 根；启动前自动执行
# demo/database/init_sqlite.php 幂等建表+种子数据，然后跑 /healthz + /metrics + wrk。
# GENE_DEMO_LOCAL=0 --demo 可退回 MySQL/Redis 配置（需 demo/database/gene_demo.sql 导入的 gene_demo 库）。
```

带 Redis、MySQL 和 demo HTTP 压测：

```bash
export GENE_REDIS_HOST=127.0.0.1 GENE_REDIS_PORT=6379
export GENE_MYSQL_DSN='mysql:dbname=gene_test;host=127.0.0.1;port=3306;charset=utf8mb4'
export GENE_MYSQL_USER=gene_test
read -rsp 'MySQL password: ' GENE_MYSQL_PASS; echo; export GENE_MYSQL_PASS

WRK_DURATION=10m bash tools/acceptance/linux_swoole_verify.sh \
  --all \
  --output /tmp/gene-swoole-result
```

使用已有模块时传入 `GENE_SO`：

```bash
GENE_SO=/path/to/gene.so bash tools/acceptance/linux_swoole_verify.sh --no-build
```

完整门禁示例（demo web + MySQL/Redis 服务，CentOS 7 + PHP 8.1 + Swoole 6 已验证）：

```bash
cd /path/to/gene
export GENE_REDIS_HOST=127.0.0.1 GENE_REDIS_PORT=6379 GENE_REDIS_PASS='***'
export GENE_MYSQL_DSN='mysql:dbname=gene_demo;host=127.0.0.1;port=3306;charset=utf8mb4'
export GENE_MYSQL_USER='gene_demo' GENE_MYSQL_PASS='***'
GENE_RUN_ENVIRONMENT=0 WRK_DURATION=2m \
  bash tools/acceptance/linux_swoole_verify.sh \
      --all --output /tmp/gene-swoole-result-$(date +%Y%m%d)
# 前置：curl + wrk 在 PATH；demo 已内置 /healthz 与 /metrics 路由，
# 否则 wait_for_demo_web 阻塞 WEB_START_TIMEOUT(默认120s) 后判 FAIL。
```

结果判读：`status.tsv` 全 PASS；`RESULT-DIGEST` 在 swoole-matrix 四格、entry-matrix 四格、
entry-bench 三入口内各自一致即"优化开关不改语义"。`entry-bench` 各路径 req/s 是客户端短连接
微基准，偶发 10s 级超时是 ephemeral 端口/TIME_WAIT 耗尽噪声（soak 阶段为此用 keep-alive），
非判据。`process-rss.txt` 中 worker PID 高频轮换是应用 `max_request` 正常回收，看 RSS 是否
单调增长判断泄漏；`gene_requests_total` 为 per-worker 计数，随回收清零，与 wrk 总量不可直接比对。

脚本返回非零即表示至少一个启用阶段失败；输出目录同时生成 `status.tsv`、`summary.txt` 与同名 `.tar.gz` 归档。

`tx-hygiene` 之后若使用 `--all` / `--demo`，会进入 **demo-web** 阶段（wrk 压测默认约 2.5 分钟；脚本会打 `START demo-web` 与 wrk 进度日志）。若 `GENE_DEMO_LOCAL=0` 退回外部 MySQL/Redis 配置且服务不可达，`/healthz` 会在 `waitWorkerReady()` 上阻塞；请查看输出目录中的 `demo-web-swoole.log`，并视环境设置 `GENE_RUN_ENVIRONMENT=0|1`（默认 `1` 即 test 配置）。

## Linux Swoole 单 worker profiling

`linux_swoole_profile.sh`（仅 Linux）：不自起服务，要求目标 Swoole worker **已在跑**且为生产配置
（`run_environment>=2`、`view_compile=1`、`view_compile_check_mtime=1`、OPcache CLI + realpath cache，
见 `plan/Performance-tuning-V1.closed.md` §7.2），对单个 worker 做 `perf record` 采样并打包结果。

前置：`perf` `wrk` `curl` 在 PATH；perf 采样权限（root 或
`echo -1 | sudo tee /proc/sys/kernel/perf_event_paranoid`）。

仓库内 demo 闭环（无外部服务依赖，`GENE_DEMO_LOCAL=1`：db→sqlite、session/cache→Memory）：

```bash
# 1) 一次性：初始化 demo 本地 sqlite（幂等）
php demo/database/init_sqlite.php

# 2) 以生产配置启动 demo Swoole 服务（在仓库根执行，无需 cd demo）
#    注意必须关闭 max_request 回收（GENE_SWOOLE_MAX_REQUEST=0）：demo 默认 10000，
#    wrk 下 worker 每 ~2s 就被换新 PID，单 worker 采样必然落空
#    （perf record -p <死 PID> 直接失败）。
GENE_DEMO_LOCAL=1 \
GENE_SWOOLE_HOST=127.0.0.1 GENE_SWOOLE_PORT=9501 GENE_SWOOLE_WORKERS=4 \
GENE_SWOOLE_PID_FILE=/tmp/gene-demo-swoole.pid GENE_SWOOLE_MAX_REQUEST=0 \
php -d gene.runtime_type=2 -d gene.run_environment=2 \
    -d gene.view_compile=1 -d gene.view_compile_check_mtime=1 \
    -d gene.swoole_auto_cleanup=1 \
    -d opcache.enable_cli=1 -d opcache.validate_timestamps=0 \
    -d realpath_cache_size=4096k -d realpath_cache_ttl=600 \
    demo/public/swoole.php &

# 3) 取一个 worker PID（非 master/manager）：master(最老) → manager → workers
#    关闭回收后 PID 在采样期间保持稳定；若服务在跑 max_request>0，
#    取到的 PID 会在压测开始后几秒内失效。
MASTER=$(pgrep -fo 'public/swoole.php')
MANAGER=$(pgrep -P "$MASTER" | head -1)
pgrep -P "$MANAGER"                       # 列出的全部是 worker，任取一个
WORKER_PID=$(pgrep -P "$MANAGER" | head -1)

# 4) 完整命令（--worker-pid / --route-url / --db-url 必填，route 与 db 必须不同）
bash tools/acceptance/linux_swoole_profile.sh \
  --worker-pid "$WORKER_PID" \
  --route-url "http://127.0.0.1:9501/test.html" \
  --db-url    "http://127.0.0.1:9501/doc/1.html" \
  --duration 60 \
  --threads 4 \
  --connections 64 \
  --flamegraph /opt/FlameGraph \
  --output /tmp/gene-swoole-profile-$(date +%Y%m%d-%H%M%S)
```

- `--route-url`：纯路由+视图、无 DB 的代表请求；`--db-url`：DB+ORM+视图的代表请求。
  demo 应用可用 `/test.html`（Benchmark+Memory+视图，无 DB）与
  `/doc/1.html`（`Mark::row()` 走 `app_mark` 表 ORM + 视图；本地模式下为 sqlite）。
  其他可用探针：`/`（视图）、`/healthz`（存活）、`/metrics`（`Gene\Monitor::stats()`）、`/monitor`。
- `--flamegraph` 指向含 `stackcollapse-perf.pl` / `flamegraph.pl` 的 FlameGraph checkout；
  参数解析后即校验（不合法直接退出，不会白跑一个采样周期）；可省略，仅产出 `perf.script`。
- 可用环境变量覆盖：`PHP_BIN`、`GENE_REPO`、`PERF_FREQUENCY`（默认 999Hz）、
  `WARMUP_DURATION`（默认 15s）、`PROFILE_DURATION`、`WRK_THREADS`、`WRK_CONNECTIONS`、`OUT`。
- 运行期间脚本按阶段打印 `== [name] ...` 进度日志（总耗时约 `2×(WARMUP_DURATION+PROFILE_DURATION)`
  加 report 时间）。中途 `^C` 或任一步骤失败会留下无 `summary.txt`/`$OUT.tar.gz` 的半成品目录；
  ERR trap 会报出失败行号与命令，wrk/perf 自身输出见 `$dir/*.txt`。

输出：`$OUT/{route-view,db-orm-view}/` 各含 `perf.data`、`perf-symbols.txt`、`top-20.tsv`、
`gene-so-self-percent.txt`（gene.so 自身占比）、可选 `flamegraph.svg`；外加
`environment.txt`（php/INI/worker 指纹）、`summary.txt` 与 `$OUT.tar.gz` 归档。

结果判读：`worker_cmdline` 无 `-d` 覆盖时 `environment.txt` 中的 php.ini 值即 worker 实际配置——
若 `run_environment`/`view_compile` 非生产值，采样会多出 per-request 模板 stat/校验开销，占比偏保守；
`db-orm-view` 若出现 `[k] e1000_xmit_frame` 等内核网卡符号居首，说明依赖打到了远端主机
（loopback 不经过物理网卡），应改用 `GENE_DEMO_LOCAL=1` 本地依赖重测。

## 验收记录

| 日期 | 环境 | 结果 | 证据 |
|------|------|------|------|
| 2026-08-25 | Linux 192.168.x.x，PHP 8.1.34，MySQL + Redis + 业务C | **12/12 PASS** | `gene-swoole-verify-20260825-195941`；`RESULT-DIGEST=b887e533c417447e`；`tx-hygiene` → `POOL TX HYGIENE OK`；业务C wrk 5816 req/s、0 错误。计划文档回写见 `plan/orm-v2.closed.md` §十六。 |
| 2026-09-13 | 同上，PHP 8.1.34 NTS DEBUG，gene 6.2.3 + swoole 6.1.9，MariaDB 10.5.9 | **17/17 PASS** | `gene-swoole-result-20260913`；`swoole-matrix` digest `856ba31839fa8675`（9/12 起 404 修复改响应，与旧值不同属预期）；entry 三入口 digest `fd1425a4658c643a` 一致；entry-soak 10 万请求 24895 req/s、`co_contexts_items=0`；业务C wrk **19849 req/s**（238 万请求，0 错误，p50 23ms/p99 121ms），RSS 平稳无泄漏。 |
| 2026-09-21 | 同上，PHP 8.1.34 NTS DEBUG，gene 6.2.4 + swoole 6.1.9，MySQL + Redis + demo | **17/17 PASS** | `gene-v3-20260921-212542`；TestRunner **939/939** 且无 `UNCOVERED`（pool lifecycle 真实覆盖）；swoole-matrix digest `856ba31839fa8675`、entry digest `fd1425a4658c643a` 各自组内一致；DB/Redis 池 200×1000 `failures=0`、tx-hygiene `POOL TX HYGIENE OK`；entry-soak 10 万请求 25501 req/s、`co_contexts_items=0`；demo wrk 2m **20120 req/s**（241.7 万请求，0 错误，p50 23.5ms/p99 100ms），worker RSS 平稳。V3 回填见 `plan/Performance-tuning-V2.closed.md` §13.5（原名 `Performance-tuning-V3.md`）。 |
| 2026-09-21 | 同上，PHP 8.1.34 NTS DEBUG，gene 6.2.5 + swoole 6.1.9，MySQL + Redis + demo | **20/20 PASS** | `gene-v3-20260921-224917`；TestRunner **939/939** 无 `UNCOVERED`；矩阵/entry digest 与上轮逐位一致；两池 `fullQueue`/`recycleInterleave`/`closeInterleave` 生命周期探针全过（满池 waiter ~0.2s 唤醒、close 交错 waiter 收 null、`total=0`）；`log_keep_open=1` rename/copytruncate/SIGKILL 三探针全过（异常退出 100/100 行落盘零丢失）；entry-soak 25546 req/s、`co_contexts_items=0`；demo wrk 1m **19456 req/s**（116.9 万请求，0 错误，p50 24.3ms/p99 99.9ms），RSS ~15.3MB 平稳。两轮 `git_head=unavailable`（线上目录非 git checkout），gene.so SHA-256 `c08aa8c4…`。 |
| 2026-09-24 | 同上，PHP 8.1.34 NTS DEBUG，gene 6.2.6 + swoole 6.1.9，MySQL + Redis + demo | **20/20 PASS** | `gene-swoole-result-20260924`；TestRunner **989/989**（`failed=0`，SKIP=7 均为环境缺服务：MySQL socket / PG / Redis AUTH，沿用「SKIP 视为通过」约定）；swoole-matrix digest `856ba31839fa8675`、entry digest `fd1425a4658c643a` 各自组内一致且与 6.2.5 逐位相同；entry-soak 10 万请求 19386 req/s、`co_contexts_items=0`、`ctx_pool` 未超限；两池 200×1000 `failures=0`/`commandFailures=0`、生命周期三场景全过（满池 waiter ~0.20s、close 交错 waiter 收 null、`total=0`）、`tx-hygiene` `POOL TX HYGIENE OK`；log-rotation 三探针全过（异常退出 100/100 行落盘）；demo wrk 2m **18708 req/s**（224.7 万请求，0 错误，p50 25.7ms/p99 54.8ms），worker RSS ~13.5MB 平稳（max_request 正常轮换）。`git_head=unavailable`，gene.so SHA-256 `4bb5825a…`。审计 T5 残项本轮仍未覆盖：PG `flip()` 继续 SKIP、协程桶隔离探针未实现 → R4 维持「待验证」，回填见 `audit/AUDIT_REPORT_2026_09_23.md` §十二。 |
| 2026-11-09 | 同上，PHP 8.1.34 NTS DEBUG，gene 6.2.9 + swoole 6.1.9，MySQL + Redis + demo | **20/20 PASS** | `gene-swoole-result`（/tmp）；TestRunner **1234/1234**（`failed=0`，SKIP=7 均为环境缺服务：MySQL socket / PG / Redis AUTH / php-cgi，沿用「SKIP 视为通过」约定）；swoole-matrix digest `856ba31839fa8675`、entry digest `fd1425a4658c643a` 各自组内一致且与 6.2.4–6.2.6 逐位相同；entry-soak 10 万请求 **23368 req/s**、`co_contexts_items=0`、`ctx_pool` 未超限；两池 200×1000 `failures=0`/`commandFailures=0`、生命周期三场景全过、`tx-hygiene` `POOL TX HYGIENE OK`；log-rotation 三探针全过（异常退出 100/100 行落盘）；context manual/auto 各 10 万请求 `isolationFailures=0`（auto defer=reclaim=100000）；demo wrk 2m **16942 req/s**（203.5 万请求，0 错误，p50 28.6ms/p99 53.7ms），worker RSS ~15.8MB 平稳（max_request 正常轮换）；entry-bench `/json`、`/echo` 单点 rps 抖动为 TIME_WAIT 噪声（非判据）。`git_head=unavailable`，gene.so SHA-256 `aaa29596…`。 |
