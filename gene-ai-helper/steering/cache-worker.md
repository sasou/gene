---
inclusion: fileMatch
fileMatchPattern: ["src/cache/**/*", "src/session/**/*", "src/app/**/*", "src/common/**/*", "test/CacheTest.php", "test/LifecycleTest.php", "test/SessionTest.php", "test/SwooleEntryTest.php"]
---

# Cache / Worker / Memory / Session 行为约定

修改相关模块时必须保持以下语义，并补充对应回归测试。

## Cache / Worker

- 框架表 `GENE_G(cache)` 在 freeze 后禁止写入，业务键只进 `business_cache`，因此 `workerReady()` 不预扩容；新增写入路径必须经 `gene_memory_write_allowed()` 或业务写入括号，不得让框架表在 freeze 后增长。
- Swoole 模式下，`workerReady()` 内若需输出诊断，应通过 `gene_log_diag()` 仅写入 `error_log`，不得触发用户错误处理器，以免 workerStart 中的异常导致 worker 无限重启。
- `workerReady()` 是幂等的一次性引导钩子。`worker_ready` 标记命中后直接返回：不得重复写日志，也不得在 freeze 后扩容 bucket 数组；扩容会移动 `arData`，导致读者持有的裸指针悬垂。

## Memory / Session

- `Gene\Memory` 提供 `delete`，`del` 是其别名。它满足 Session 存储句柄的 `get` / `set` / `delete` 契约，可作为 `session.driver` 的零依赖本地实现。
- Memory TTL 扫描：每轮最多访问 256 个槽、删除 64 项，各分区游标续扫；正 TTL `set`、`rateLimit`/`lock` 新键共用扫描计数；时间驱动回收每秒最多一轮：FPM 在 RSHUTDOWN 回收两区；Swoole 在新协程 ctx 分配时只回收业务区，路由区冻结后无锁读取，不得清扫。回归：`LifecycleTest::testMemoryRateLimitTtlReclaim`。
