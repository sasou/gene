---
inclusion: fileMatch
fileMatchPattern: ["src/app/**/*", "src/config/**/*", "src/tool/**/*", "src/db/pool.*", "src/cache/redis_pool.*", "test/ApplicationTest.php", "test/ConfigLoadTest.php", "test/LifecycleTest.php", "test/LogTest.php", "test/SwooleEntryTest.php"]
---

# Application / Pool / Log 资源约定

修改相关模块时必须保持以下语义，并补充对应回归测试。

- `load_file()` 仅在导入成功后提交 mtime；失败按 mtime 变化或 5s 节流重试，warning 每个失败 mtime 一次。`cache_easy` 节点不得以裸指针带出缓存锁，走 `file_cache_easy_*` 按键重查 API；表上限 4096（回归：`ConfigLoadTest.php`）。
- 连接池巡检（`recycleIdle`/`healthCheck`）使用底部游标遍历，不得改回 pop-check-push 栈顶（会重复探活同一连接）。
- `Pool`/`RedisPool` 的 `maxOverflow`：默认 `-1` 表示等待超时后溢出建连不设上限（旧语义）；设为 `>=0` 时先原子预占，再检查是否超过 `max+maxOverflow`，超出返回 `null` 并发出 `E_WARNING`（判断写成 `reserved - max > maxOverflow`，避免有符号溢出）。显式设置上限后，`gene_pool_get_pdo` / `gene_redis_pool_get` 借用失败会抛异常，不得回退到直连（否则会绕过上限）。
- 有界扫描必须用 `gene_ht_slot()` 原始槽位游标，预算计入已删除槽；不要用 `HashPosition` API，因为它会在单次调用内跳过任意长的连续墓碑。
- `co_contexts` 每次新分配 ctx 时增量探测：最多访问 16 个槽、做 4 次存活探测（packed 表由 `gene_ht_slot` 处理）；`waitWorkerReady` 在协程内用 `Coroutine::sleep` 加单调时钟、指数退避等待，非协程上下文不阻塞。
- `log_keep_open` 句柄表持有请求级 stream，须在 RSHUTDOWN 销毁；上限 64。
