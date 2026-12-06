# Gene 运行时问题清单：FPM / Swoole

基线：`b20d745`，仅审查 `src/` 扩展代码。本清单区分源码可确认的行为与待实测的影响：没有运行 Linux FPM/Swoole、压测或分配器追踪，不报告吞吐收益或泄漏字节数。上轮[审查](framework-review-2026-12.md)已修的加载状态、`cache_easy` 所有权、空闲巡检重访栈顶和日志句柄生命周期不重复列为缺陷。

## P1 · 池等待超时触发无独立上限的额外建连（Swoole）

- **代码证据：** PDO 在达到 max 后等 channel，超时就增加计数并新建连接，没有第二道容量判断；Redis 同样处理。见 [`db/pool.c:877–916`](../src/db/pool.c#L877-L916)、[945–978](../src/db/pool.c#L945-L978)、[`cache/redis_pool.c:1352–1383`](../src/cache/redis_pool.c#L1352-L1383)。
- **影响：** `max` 是软上限，不是过载隔离线。这是实现中明确选择的行为，但上游变慢、池内连接未归还时，超时协程会各自建连；归还时缩池不能约束同时发起的连接数。多个 worker 会叠加上游压力。不是内存泄漏。
- **验证：** 分别占满 PDO、Redis 池并延迟归还，观察等待超时后的同时建连数、上游连接峰值和请求 p99；区分正常借用、排队、溢出，不把压测客户端提前超时算作池拒绝。

## P1 · `Memory` 的 TTL 不保证回收，配置容量也不覆盖所有写入（主要是 FPM）

- **代码证据：** [`memory.c:695–733`](../src/cache/memory.c#L695-L733) 的扫描由 [`memory.c:950–981`](../src/cache/memory.c#L950-L981) 的正 TTL `set` 每 32 次触发。直接 `Memory::set` 不进入业务容量跟踪。`rateLimit`、`lock` 自己写入过期时间并只在操作对应键时检查过期，写入路径不触发该扫描；业务容量跟踪只在 `cache_max_items > 0` 生效，见 [1903–1936](../src/cache/memory.c#L1903-L1936)、[1978–1999](../src/cache/memory.c#L1978-L1999)。普通写入在 Swoole freeze 后受限，但业务写入不受该门禁限制，见 [357–369](../src/cache/memory.c#L357-L369)。
- **影响：** FPM 单个 worker 内，直接写入大量长 TTL 的不同键不受业务容量约束；停止 TTL 写入后，未重读的过期键不会仅因时间经过而被清掉。如果关闭业务容量跟踪，只使用不断变化的 `rateLimit` 键也能持续保留过期项，FPM 与 Swoole 都适用。这里是**表仍持有对象的内存滞留**，不是已经证实的所有权丢失。
- **验证：** 固定 FPM worker PID，写入一批短 TTL 唯一键后停止 TTL 写且不读旧键，比较 TTL 前后表项数；另用 `cache_max_items=0` 的独立进程只测 `rateLimit`。同时采样活跃项、表总项、RSS/PSS，避免把 allocator 高水位误报为泄漏。

## P2 · 协程缺失清理时，死上下文可长期驻留（Swoole）

- **代码证据：** `gene.swoole_auto_cleanup` 默认关闭（[`gene.c:163–174`](../src/gene.c#L163-L174)）；新建 ctx 时仅到达软阈值才尝试 sweep，并且 sweep 在少于 16 项时直接返回，见 [1046–1081](../src/gene.c#L1046-L1081)、[1218–1277](../src/gene.c#L1218-L1277)。扫描即使执行，也需要可用的协程存活探测。
- **影响：** 没有显式清理且未启用自动清理的短命任务或自建协程，退出不等于其 ctx 被回收；低于软阈值、后续不创建 ctx 时可一直滞留在 worker。这里指表中的上下文及其请求态，不是已清空且有上限的 ctx 结构体池。超过阈值时，冷却降低的是扫描频率，不限制单次遍历长度。
- **验证：** 同一 worker 创建少量进入 Gene、但不调用 `cleanup(true)` 的短协程，待退出后比较 `co_contexts` 项数；对比显式清理及可用 `Coroutine::defer` 的自动清理。另测长协程跨阈值时的扫描耗时及事件循环延迟。

## P2 · worker readiness 依赖 `usleep` 被协程 hook（Swoole 启动）

- **代码证据：** [`application.c:919–936`](../src/app/application.c#L919-L936) 每轮经 PHP 调用 `usleep`，按固定间隔累加而非测量单调时钟；[`application.h:26–27`](../src/app/application.h#L26-L27) 配置为每 1 ms 一次、累计 5 s。超时只告警。
- **影响：** 若 sleep hook 未启用且引导逻辑与等待者在同一事件循环，本来能推进 ready 状态的协程可能被阻塞；即使启用 hook，每个等待者仍独立轮询，启动突发增多时会产生定时器唤醒和 PHP 调用。已 ready 的稳态不受这条等待路径影响；仓库 demo 启用了 `SWOOLE_HOOK_ALL`，不能据此推断所有使用方都启用。
- **验证：** 让引导协程延迟标记 ready，再分别启用、禁用 sleep hook；记录等待者数、实际等待时间和事件循环延迟。

## P2 · TTL 扫描限制删除量，不限制访问量（FPM / Swoole 可写路径）

- **代码证据：** [`memory.c:704–733`](../src/cache/memory.c#L704-L733) 的 64 项上限只统计命中已过期的键；未过期项仍要逐个检查。每 32 次正 TTL `set` 在写临界区同步执行，见 [973–981](../src/cache/memory.c#L973-L981)。[`memory.h:31–38`](../src/cache/memory.h#L31-L38) 表明启用锁的构建会延长写锁持有时间；NTS 宏是空操作，仍承担遍历开销。
- **影响：** 大量长期有效的 TTL 项会让每次扫描访问整表，即使回收数为零；对 Swoole 是当前 worker 的同步 CPU 时间，不应归因为 NTS 锁竞争。
- **验证：** 保持相同写入速率，逐级提升长期有效的 TTL 项数；比较触发/不触发扫描的写延迟，记录扫描访问量和删除量。后续若立项，预算应约束访问量而不只约束删除量。

## 已知热路径，仍待基准决定优先级

上轮 [§3](framework-review-2026-12.md#3-极致高并发能从源码定位的成本) 的三个未实施项仍有效（本轮未处理）：注入请求的 `input($key)` 先合并整袋（不能把双 copy 算到未注入的 FPM）；FPM 配置刷新和实际导入的文件探测重复（不等于每请求 stat，锁内 stat 已移出）；ext-curl share 每次 attach 的配置构建和 PHP 桥接（不适用于 Swoole 原生客户端）。仅将它们列为已定位的重复工作，不声明是生产瓶颈。

## 修复结果（2026-12-06）

五项代码证据均与源码一致，已全部修复。下面说明每项改了什么，以及复盘时确认的边界。

| 项 | 修复 | 位置 |
|----|------|------|
| P1 池溢出建连 | 新增可选项 `maxOverflow`（构造配置、`Pool::create()`、`RedisPool::create()` 的 options 都支持；默认 `-1` 保持旧行为，即不设上限）。设为 `>=0` 时，等待超时后先原子预占计数（`add` 后读取新值），超出 `max + maxOverflow` 就回滚，并发出 `E_WARNING`、返回 `null`。这样并发超时协程无法越过上限，与第 2 步“低于 max”的预占检查同构。 | `db/pool.c`、`cache/redis_pool.c` |
| P1 Memory TTL 回收 | (1) `rateLimit()`/`lock()` 插入新键时也推进扫描计数，与正 TTL `set` 共用同一个计数器，因此“只用 rateLimit、关闭业务容量跟踪”的场景也会被回收；(2) 新增 `gene_memory_expiry_reclaim()`，FPM 的 RSHUTDOWN 每秒最多跑一次，路由区、业务区各扫一轮受限扫描，停写后过期键也会随时间清除。Swoole（`runtime_type>=2`）不走这条路径，因为 freeze 后路由区读者不加锁。 | `cache/memory.c`、`gene.c` |
| P2 死 ctx 驻留 | 新增 `gene_co_contexts_probe()`：未达软阈值时，每次新分配 ctx 都从游标位置用 `Coroutine::exists` 探测最多 4 项，删掉已死的项。不受 16 项下限和冷却限制，每次分配是 O(1)。计数导出为 `Monitor` 的 `co_contexts_probe_reclaimed`。达到阈值时仍走原来的全量 sweep 和冷却。 | `gene.c`、`tool/monitor.c` |
| P2 readiness 等待 | 在协程内改用 `Swoole\Coroutine::sleep`，不依赖 sleep hook；deadline 用 `gene_hrtime()` 单调时钟计算；间隔从 1 ms 指数退避到 50 ms，减少启动突发时的唤醒次数。在非协程上下文中，同线程没有别的执行流能标记 ready，所以不再阻塞，直接告警后返回。 | `app/application.c/h` |
| P2 扫描访问量 | `gene_memory_expiry_sweep_nolock()` 每轮最多访问 256 项（`SWEEP_VISIT`），最多删除 64 项；每个分区各有一个 `HashPosition` 游标，下一轮从上次位置继续，整表轮转覆盖。写锁持有时间因此与表大小无关。 | `cache/memory.c` |

复盘要点：

- 游标统一用 `HashPosition` API（`zend_hash_get_current_key_type_ex` / `move_forward_ex`），不直接读 `arData`。原因是 `co_contexts` 按连续 cid 插入时可能变成 packed 表，PHP 8.2+ 的 packed 表没有 Bucket；游标失效或越界时会自动回到表头。
- 待删项先收集、遍历结束后再删除；删除不会重排表，所以游标不会悬垂。表很小时可能绕回来重复收集同一项，第二次删除是空操作。
- `maxOverflow` 默认值不改变现有语义，因为原来“超时也拿到连接”是有意的设计。生产上需要过载隔离时，应显式设置一个有限值，并处理返回的 `null`。
- `gene.h` 新增了全局字段，增量编译前必须删除旧 `.obj`（`task_build_x64.bat` 已经处理）。

验证：

- Windows PHP 8.1.30 NTS x64 编译 `php_gene.dll`，0 warning。
- TestRunner 除环境原因外全部通过。环境原因有两个：树内 php.exe 没有 pdo_sqlite，影响 OrmTest/DemoLoadTest；没有 ctype，影响 RouterTest 中 1 项。两者与本次改动无关。
- 新增 `LifecycleTest::testMemoryRateLimitTtlReclaim`：64 个 1 s 窗口的 rateLimit 键过期后，再插入 64 个新键，业务区项数保持 68，说明过期项已被回收（修复前会涨到 132）。
- 池溢出上限、ctx 探测和 readiness 退避依赖 Swoole，本机无法运行，仍需按上文各条“验证”在 Linux Swoole 上实测。
## 复审补丁（2026-12-06，二次）

复核首轮修复，发现三处问题，均已修正：

- **驱动层直连绕过 `maxOverflow`**：`gene_pool_get_pdo`（MySQL/PgSQL/MSSQL）和 `gene_redis_pool_get`（Redis）在 `get()` 返回 `null` 后会回退到直连，池上限因此失效。现在：如果借用失败时已有挂起的异常，或者池未关闭且显式设置了 `maxOverflow>=0`，助手会抛异常并返回“已处理”，不再直连。默认 `-1` 时保持原有回退行为。
- **扫描预算不计墓碑**：`HashPosition` 的 `move_forward_ex` 和 `get_current_*_ex` 会在单次调用内跳过连续的已删除槽，所以“256 项 / 4 项”并不限制实际访问量。新增 `gene_ht_slot()`（`gene.h`，兼容 PHP 8.2+ packed 的 `arPacked`），改用原始槽位游标；预算计入每个访问到的槽，并且每轮最多走一圈 `nNumUsed`。Memory 每轮最多访问 256 个槽；ctx 探测每次最多访问 16 个槽、做 4 次 `Coroutine::exists`。
- **`max + maxOverflow` 有符号溢出**：改为 `reserved > max && reserved - max > maxOverflow`。

验证：Windows PHP 8.1 NTS x64 重新编译，0 warning；TestRunner 1058/1068，失败项仍为环境缺少 ctype/pdo_sqlite 导致的 10 项，与基线相同。驱动层拒绝路径和 ctx 探测仍需在 Linux Swoole 上实测。

## 三轮收口（2026-12-06）

- **Swoole 业务区 TTL 回收**：此前时间驱动回收只在 FPM RSHUTDOWN 运行，Swoole 中过期键要等后续 TTL 写入才会被扫到。现在 `gene_memory_expiry_reclaim()` 在 Swoole 新协程 ctx 分配时也会调用，仍按每秒最多一轮节流，并且只扫业务区。所有请求期写入（`Memory::set/rateLimit/lock/incr`、`Cache`）都会提升写深度并落到业务区；业务区读写始终持有自己的锁，路由区冻结后无锁读取，因此不扫路由区。热路径新增的开销只有一次 `time()` 和一次比较。
- **复核澄清**：PHP 侧 `Memory::set` 调用时会提升写深度，因此 `cache_max_items>0` 时也受 LRU 上限约束；原清单中“直接 `Memory::set` 不进入容量跟踪”只在默认 `cache_max_items=0`（不限）时成立，这属于配置选择，不是缺陷。
- **保留的设计边界**：`maxOverflow` 默认 `-1` 不设上限，保持兼容，需要过载隔离时应显式配置；worker 空闲且不再创建新 ctx 时，死 ctx 和过期项会停留在此前的峰值，但不会继续增长；`waitWorkerReady` 超时仍只告警。

验证：重编 0 warning；TestRunner 1058/1068，与基线一致。Swoole 路径仍待 Linux 实测。
