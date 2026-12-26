---
inclusion: fileMatch
fileMatchPattern: ["src/cache/**/*", "src/session/**/*", "src/app/**/*", "src/common/**/*", "test/CacheTest.php", "test/LifecycleTest.php", "test/SessionTest.php", "test/SwooleEntryTest.php"]
---

# Cache / Worker / Memory / Session 行为约定

修改相关模块时必须保持以下语义，并补充对应回归测试。

## Cache / Worker

- `gene.cache_reserve <= gene.cache_max_items` 是矛盾配置。`workerReady()` 会将有效 reserve 向上修正为 `max_items + max(64, max_items/4)`；该修正只增加内存占用，不改变淘汰语义，并仅记录一次 warning，提示修正 `php.ini`。
- Swoole 模式下，上述诊断通过 `gene_log_diag()` 仅写入 `error_log`，不得触发用户错误处理器，以免 workerStart 中的异常导致 worker 无限重启。
- `workerReady()` 是幂等的一次性引导钩子。`worker_ready` 标记命中后直接返回：不得重复写日志，也不得在 freeze 后扩容 bucket 数组；扩容会移动 `arData`，导致读者持有的裸指针悬垂。

## Memory / Session

- `Gene\Memory` 提供 `delete`，`del` 是其别名。它满足 Session 存储句柄的 `get` / `set` / `delete` 契约，可作为 `session.driver` 的零依赖本地实现。
- Memory TTL 扫描：每轮最多访问 256 个槽、删除 64 项，各分区游标续扫；正 TTL `set`、`rateLimit`/`lock` 新键共用扫描计数；时间驱动回收每秒最多一轮：FPM 在 RSHUTDOWN 回收两区；Swoole 在新协程 ctx 分配时只回收业务区，路由区冻结后无锁读取，不得清扫。回归：`LifecycleTest::testMemoryRateLimitTtlReclaim`。
