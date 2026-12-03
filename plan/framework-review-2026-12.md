# Gene 6.2.9 源码审查：正确性、热路径、内存与 PHP 适配

审查基线：`df1e828`，2026-12-02。范围为 Gene C 扩展，重点追踪 `Application::load`、连接池、日志、请求取参及出站 HTTP。未修改源码。证据分为「本机观察」「源码已确认」和「待测收益／兼容性未验证」，不把静态推导当作线上故障或压测结果。

## 1. 正确性缺陷

### P1 · PDO / Redis 空闲巡检重复检查栈顶，跳过其余连接（Swoole）

- **证据：源码已确认。** PDO 空闲容器是 LIFO：`pool_idle_pop()` 取最后一格（[`src/db/pool.c:153–172`](../src/db/pool.c#L153-L172)）。`pool_recycle_idle()` 取初始长度 `size`，每次检查存活后立刻原位 push（[`src/db/pool.c:721–771`](../src/db/pool.c#L721-L771)）。没有其他协程改变栈时，只要栈顶未过期且存活，`size` 次循环都在检查同一连接。Redis 回收器同样 pop 后立即 push（[`src/cache/redis_pool.c:665–708`](../src/cache/redis_pool.c#L665-L708)）；PDO `healthCheck()` 也如此（[`src/db/pool.c:1168–1194`](../src/db/pool.c#L1168-L1194)）。
- **影响：** 新归还的活动连接可以长期挡住下面已过期或失效的连接；PDO `healthCheck()` 可能把同一个健康连接计数多次，无法代表实际覆盖率。池虽有容量限制，这些连接仍会不必要地占用客户端 FD 与数据库／Redis 服务端槽位。此外，巡检开销可以达到每 tick `size` 次 I/O，却没有增加覆盖。该问题不归到 FPM 连接池热路径；PDO `healthCheck()` 在无协程 channel 时直接返回 `false`。
- **建议：** 让巡检从较老端取候选、将存活者送回另一端，保留借用侧偏好近期连接的策略；使用候选预算或代次，避免重访同一个连接。不要为解决遍历而在可能挂起的 I/O 前一次摘光所有空闲连接。验收使用数个可区分的连接，验证命中集合、过期回收与实际 ping 次数，而非只断言 `alive + dead`。

### P2 · 配置加载失败也提交 mtime，随后把失败当成命中（FPM / Swoole 启动阶段）

- **证据：源码已确认，本机观察到重复调用被抑制。** `load_file()` 在首次和重载时都先写入 `ftime`，再调用 `gene_load_import()`；失败只发 warning，随后与成功一样取消 `status=1`（[`src/app/application.c:294–336`](../src/app/application.c#L294-L336)）。`gene_file_modified()` 在 `stat` 失败时返回 `0`，导入函数在探测失败时返回失败（[`src/app/application.c:344–352`](../src/app/application.c#L344-L352)、[`src/factory/load.c:78–91`](../src/factory/load.c#L78-L91)）。仅等待 `validity` 到期不能重试 mtime 不变的一次失败；默认 `cache_easy_ttl=0` 也没有兜底失效。文件之后出现且 mtime 从 `0` 改变时，重新探测仍可恢复。
- **本机观察：** Windows PHP 8.2.35 NTS CLI，已安装 Gene 6.2.9；对同一个不存在的临时目录下文件调用两次 `Application::load($file, $dir, -1)`，用错误处理器统计 `Unable to load`，结果为 `warnings=1`。这验证的是失败被过滤，不是 Linux FPM 或 Swoole 运行结果；DLL 未由本次基线重编。
- **建议：** 区分「上次成功 mtime」与「最近一次尝试／失败」；只有导入成功才发布成功状态。失败采用有界重试和告警节流，保留上一次成功状态供重载策略决定是否回退。测试首次缺失、同 mtime 的暂时性失败、恢复成功，不只测文件内容变更。

## 2. 内存与资源归属

### P1 · `cache_easy` 删除丢失 `filenode` 和键的所有者（FPM / Swoole freeze 前）

- **证据：源码已确认。** `cache_easy` 是持久 HashTable，value destructor 为 `NULL`（[`src/cache/memory.c:278–290`](../src/cache/memory.c#L278-L290)）。`file_cache_set_val()` 用 `zend_hash_update_mem()` 写入（[`src/cache/memory.c:1178–1196`](../src/cache/memory.c#L1178-L1196)）；核对本机 PHP 8.5.10 `Zend/zend_hash.h:782–788`，它 `pemalloc` 一份节点并作为指针存放，不是把结构体内联到 bucket。TTL 路径只是 `zend_hash_str_del()`（[`src/app/application.c:279–291`](../src/app/application.c#L279-L291)），没有释放节点。键来自 `gene_str_persistent()`，被标为 `INTERNED | PERMANENT`（[`src/cache/memory.c:99–106`](../src/cache/memory.c#L99-L106)），普通 hash 删除也不会释放它；`gene_hash_destroy()` 仅枚举并手工释放销毁时仍在表中的这类键，不会回收早已删除的键或无析构的指针值（[`src/cache/memory.c:241–273`](../src/cache/memory.c#L241-L273)、[`src/gene.c:1703–1705`](../src/gene.c#L1703-L1705)）。
- **增长模型：** 开启 `gene.cache_easy_ttl` 后，哪怕始终只有一个反复过期的路径，也会随过期次数产生失去引用的持久分配；表项数稳定不能排除泄漏。另一个独立问题是**仍可达的无界保留**：TTL 只处理被再次访问的键，不是主动清理或条目上限；不同路径（包括不存在的路径）会先插入再尝试导入。本机在上述缺失路径之后追加 128 个不同的缺失路径，`(new Gene\Memory())->stats()['cache_easy_items']` 为 `129`；这验证表项保留，不是泄漏字节测量。
- **模式边界：** FPM 的 RSHUTDOWN 不销毁这张表，同一 worker 反复访问会累积；Swoole 的 `workerReady()` 后持久写被拦截（[`src/cache/memory.c:355–367`](../src/cache/memory.c#L355-L367)），不应描述成标准 freeze 后每请求都会泄漏。启动阶段或尚未执行 `workerReady()` 的常驻循环仍可走该路径。
- **建议：** 给此表单独使用普通引用计数的持久键、释放 `filenode` 的 value destructor、标准销毁；不要改全局 `gene_str_persistent()`。给动态路径设置容量和清理预算。引入节点释放前，先消除 `file_cache_get_easy()` 解锁后返回裸指针的所有权缺口（[`src/cache/memory.c:1167–1172`](../src/cache/memory.c#L1167-L1172)）：采用锁内快照和按键重查／代次提交，禁止把锁跨到 PHP 导入执行。否则可能把当前泄漏变成释放后使用。

### P2 · `log_keep_open` 无界保留句柄，且持久表持有请求分配的 stream（Swoole）

- **证据：源码已确认。** 开关只在 `runtime_type >= 2` 使用（[`src/tool/log.c:311–318`](../src/tool/log.c#L311-L318)）。每个新路径先分配持久条目再尝试打开；打开失败直接返回，成功条目无容量或空闲淘汰（[`src/tool/log.c:221–304`](../src/tool/log.c#L221-L304)）。按租户、日期等动态路径写入时，成功项保留 FD 及内存，失败项也保留元数据。固定路径时不应把此项误报成每条日志都泄漏。
- **生命周期不匹配：** 持久表保存的是未指定 `STREAM_OPEN_PERSISTENT` 的 `php_stream_open_wrapper_ex()` 结果，条目批量关闭却挂在模块关闭（[`src/tool/log.c:189–207,278–284`](../src/tool/log.c#L189-L207)、[`src/gene.c:1658–1659`](../src/gene.c#L1658-L1659)）。PHP 8.5.10 `main/streams/plain_wrapper.c:1157–1203`、`main/streams/streams.c:301–337` 证实普通文件流在无 persistent ID 时使用请求分配并注册普通 resource。故不能假定它在 PHP 请求资源清理后还可供模块关闭使用；具体退出时是否崩溃，本次未实测。常驻 HTTP 逻辑请求清理与 PHP RSHUTDOWN 是不同边界。普通 FPM 模式不经过此分支。
- **建议：** 若保留 PHP stream，确保在 PHP 请求资源清理之前关闭并摘除，限制文件缓存条目且打开成功后才插表。或仅对本地文件使用明确由 Gene 持有的进程级 FD，其他 wrapper 保持原回退；避免把开启 persistent flag 当成唯一修复。验收应包含路径轮换、打开失败、worker 正常退出及日志轮转，分别测常驻内存与 FD。

## 3. 极致高并发：能从源码定位的成本

| 优先级 / 模式 | 当前实际成本 | 建议及验收 |
| --- | --- | --- |
| 高 / Swoole · 两池巡检 | §1 的 LIFO 缺陷把巡检预算消耗在重复的 SQL/Redis 探活上；有网络 I/O，可能与正在借用连接的协程竞争 | 与正确性修复一起做，加入单 tick 数量预算和多 worker 定时错峰。固定池大小、空闲比例及真实 RTT，对照记录每 tick 各连接探活次数、pool borrow p99 和上游 QPS。不要将减少 ping 次数与提高业务吞吐画等号。 |
| 高 / FPM + Swoole · `input($key)` | [`src/http/request.c:1394–1428`](../src/http/request.c#L1394-L1428) 在判断是否按键、是否凭 JSON 已命中之前先读整袋 `TRACK_VARS_REQUEST`；注入模式首次读取会走 GET、POST 两次 hash copy（[同文件 345–359、707–720](../src/http/request.c#L345-L359)）。存在 `application/json` 时，每次调用还会重新判 Content-Type 和检查 body 首个非空白字节，虽然解码值复用。FPM 未注入时读真实 `$_REQUEST`，不能把双 copy 的收益算到该分支。 | 注入模式的单键读先判 JSON，再按已定义的覆盖顺序查 POST、GET；无注入仍尊重原 `$_REQUEST` 行为（包括 PHP 配置和既有键语义）。复用同一袋代次上的媒体类型／顶层形状判断；`init`、re-init、scope push/pop 必须使相关缓存正确失效或恢复。验收含 null 覆盖、数字键、顶层非法 JSON，并对照单键与整袋路径的分配次数和 CPU/request。 |
| 中 / FPM · `Application::load` 缓存刷新 | 每个到期的稳定配置路径仍做 `VCWD_STAT`，导入还会再次 probe（[`src/app/application.c:294–329`](../src/app/application.c#L294-L329)、[`src/factory/load.c:78–91`](../src/factory/load.c#L78-L91)）；冷路径的首次 mtime 检查放在写锁内。这里不是所有 FPM 路由每次都 stat，Swoole 正常 freeze 后不是逐请求成本。 | 在同一次加载流程内复用探测结果作为决策依据（仍处理后续打开失败），并缩短锁内持有时间；生产环境有明确部署重启协议时，可考虑显式关闭热重载。对照测 `stat` 次数、validity 刷新边界的 p99，确认部署更新语义没有变。 |
| 中 / 双模式的 ext-curl 路径 · keep-alive | [`src/http/http.c:709–739,742–765`](../src/http/http.c#L709-L739) 每次应用 share 都建 opts 数组、查三项常量、执行 PHP 函数桥接和 `curl_setopt`，reset 后重做。PHP 8.5 的 share 底层可以复用，并不等于 Gene 没有重复构造和桥接成本。此项不外推至 Swoole 原生客户端分支。 | 先计数 share 实际 attach 成功率、TLS/连接复用率，再考虑复用常量解析与 options，或按 PHP 请求边界缓存可安全持有的对象；不要把请求分配的对象直接放入 FPM 持久全局。不改变 reset 之后必须重挂 share 的语义。 |

验收口径：性能测 Linux FPM 固定 worker 数及 Swoole 固定 worker/协程并发，启动与稳态分开；报告吞吐、p50/p99、CPU/request、错误率，并补上每条优化对应的计数器。内存测同一个 FPM worker PID（关闭轮换或排除轮换样本）与至少一个真正的 Swoole worker；同时采样 RSS/PSS、FD、表项数及 debug/分配器栈。泄漏用固定路径反复过期验证，无界保留用高基数路径验证。单看 RSS 上涨或回落不能判断是否丢失所有权。

## 4. PHP 8.0–8.6 适配结论

| 版本 | 核对结果与待验证边界 |
| --- | --- |
| 8.0 | [`src/config.m4:8–29`](../src/config.m4#L8-L29) 允许 8.0，README 也将其纳入支持区间，但列出的矩阵从 8.1 起（[`README.md:241`](../README.md#L241)）。没有本机 8.0 头文件或产物，不能判定通过或不兼容。应单独 phpize 编译 NTS，并跑 `Execute::getOpcodes()`、模板 PCRE、PDO/请求清理；不能以 8.1 结果替代。 |
| 8.1 | 本机头文件确认 `zend_compile_string` 为两参，`Execute::getOpcodes()` 的 `< 80200` 分支与之对应（[`src/tool/execute.c:99–108`](../src/tool/execute.c#L99-L108)）。本次未重编或跑 8.1。 |
| 8.2–8.3 | 本机头文件确认 `zend_compile_string` 变为三参；Gene 已分支处理。`ZEND_ACC_ALLOW_DYNAMIC_PROPERTIES` 也已有 8.2 守卫，例如 [`src/app/application.c:2648–2655`](../src/app/application.c#L2648-L2655)。本次仅在 8.2.35 Windows CLI 加载已安装 DLL 并做上述两个窄探针，不等价于 8.2/8.3 全量回归。 |
| 8.4 | `php_pcre_match_impl` 已有 8.4 参数分支（[`src/http/validate.c:219–230`](../src/http/validate.c#L219-L230)），Redis 随机数头文件也已按版本切换（[`src/cache/redis.c:24–28`](../src/cache/redis.c#L24-L28)、[`src/cache/redis_pool.c:24–28`](../src/cache/redis_pool.c#L24-L28)）。本机 8.4.25 ext-curl 源码无 `curl_share_init_persistent`，所以 Gene 的 `gene.http_keepalive=1` 在这条路径不会提供 8.5 式跨请求 share；这是能力差异，不是编译缺陷。 |
| 8.5 | `src/http/http.c` 运行时检测 `curl_share_init_persistent`，本机 8.5.10 源码确认存在并支持 `CURL_LOCK_DATA_CONNECT`。源码有 8.5 条件分支的异常与 ORM 元数据路径（[`src/exception/exception.c:319–337`](../src/exception/exception.c#L319-L337)、[`src/orm/meta.c:128–146`](../src/orm/meta.c#L128-L146)），仅见分支不代表行为已实测。扩展或函数缺失时不要把 keep-alive 标作已启用。 |
| 8.6 | README 当前未声称支持，本机无 8.6 源码／构建，本次没有证据认定具体 ABI 破坏，也不能宣称兼容。先对确定的上游 tag/commit 编译，重点核查 `zend_compile_string`、PCRE C API、PDO/对象处理器及请求清理；Swoole 要使用与该 PHP ABI 匹配且实际能运行的构建。 |

版本发布门槛：分别验证扩展编译、模块加载和行为，不复用跨 PHP 小版本或跨 NTS/ZTS 的 DLL/so。Linux FPM 与 Linux Swoole 单列；Swoole 至少覆盖 worker 重启、协程池借还及启用/禁用 `gene.swoole_getcid_capi` 两条分支（[`src/gene.c:117–146,195–225`](../src/gene.c#L117-L146)）。Windows CLI 冒烟、既有验收记录和本次静态比对都不能替代这套矩阵。

**8.6 落地补记（2026-12-03）：** 已按本节路径完成适配。改动：`XtOffsetOf`→`offsetof`（4 处）、`INI_BOOL`→`GENE_INI_BOOL` 兼容宏（`zend_ini_bool_literal`，2 处）、`zend_ini_string_ex` const 化（monitor.c 4 处告警）；UPGRADING.INTERNALS 全量核对，其余移除项（下划线流函数、`zval_dtor`、`ZVAL_IS_NULL`、`%p` 格式化收紧、session PS 签名、`arg_info` 布局、`EG(in_autoload)` 等）gene 均未命中；`zend_compile_string`/`php_pcre_match_impl` 签名与 8.5 一致，`curl_share_init_persistent` 仍在。验证：本机 vs17 自举 PHP 8.6.0 x64 NTS 全套（含 ctype、pdo_sqlite、php-cgi）`TestRunner` **1241/1241 通过**；8.1（vs16）/8.5（vs17）回退编译零告警、加载冒烟正常。待办边界：Windows 官方二进制为 vs18 工具链，发布构建须 VS2026（构建 ID 严格匹配，详见根 `AGENTS.md`）；Linux FPM/Swoole 8.6 矩阵未验；x86 未构建。

**实施顺序：** 先修复 `cache_easy` 所有权与加载状态提交，再修两池巡检和日志生命周期；最后以隔离基准决定请求与 HTTP 热路径优化是否值得合入。

## 5. 落地结果（2026-12-02）

真实性核验：§1、§2 四项缺陷逐条对照源码复核，结论均成立（证据与原文一致）；§4 按要求跳过。构建：PHP 8.1.30 / 8.2.33 x64 NTS（vs16）零 warning；回归：PHP 8.2.35 CLI 加载新产物，`TestRunner` 全量通过（新增 `test/ConfigLoadTest.php` 8 项）。

| 项 | 处理 | 位置 |
| --- | --- | --- |
| P1 两池巡检重访栈顶 | 已修。`recycleIdle`（PDO/Redis）与 PDO `healthCheck()` 改为「底部游标」：从最老端 `take_at(cursor)` 取候选，存活者 `insert_at(cursor)` 原位放回后游标上移；淘汰者不移动游标。每 tick 每连接至多探活一次，借用侧 LIFO 栈顶偏好不变，不在 I/O 前摘光空闲连接；探活让出期间借用方弹栈导致深度低于游标时自动收敛。`healthCheck()` 的 alive/dead 现为真实覆盖计数。 | `src/db/pool.c`（`pool_idle_take_at/insert_at`）、`src/cache/redis_pool.c`（`rpool_*`） |
| P2 加载失败提交 mtime | 已修。`ftime` 只在 `gene_load_import()` 成功后提交（`fmtime=-1` 表示上次成功）；失败记录 `fmtime/ftry`、保留上次成功 `ftime`。mtime 变化立即重试；同 mtime 至多每 `GENE_FILE_CACHE_EASY_RETRY`(5s) 重试一次；warning 每个失败 mtime 只发一次。 | `src/app/application.c` `load_file()` |
| P1 `cache_easy` 所有权 | 已修。表改用 value dtor 释放 `filenode`，键由 `zend_hash_str_update_mem` 生成普通引用计数持久串（未改全局 `gene_str_persistent()`），TTL 删除与销毁均完整回收。`file_cache_get_easy()` 裸指针接口删除，改为锁内 `snapshot/claim/insert/commit/release/expire`，每次状态迁移按键重查，导入执行不持锁；TTL 删除仅在节点空闲且仍过期时进行。容量上限 `GENE_FILE_CACHE_EASY_MAX`=4096，满时按插入序淘汰至多 64 个空闲项（计数 `Monitor::stats()['memory']['cache_easy_evicted']`），仍满则本次不缓存直接导入。 | `src/cache/memory.c/.h`、`src/gene.h`、`src/tool/monitor.c` |
| P2 `log_keep_open` 生命周期 | 已修。句柄表加 value dtor；仅在打开成功后插表，重开失败摘除条目；上限 `GENE_LOG_STREAMS_MAX`=64（最老先关）；表在 RSHUTDOWN 销毁（早于请求资源表释放），MSHUTDOWN 仅见空表。本机 `setRuntimeType(2)` + `gene.log_keep_open=1` 200 路径×3 轮轮换、不可打开路径回退、进程退出均正常。 | `src/tool/log.c`、`src/gene.c` |
| §3 `input($key)`、`load` stat 复用、ext-curl share | 未改。文档自身要求以 Linux FPM/Swoole 隔离基准决定是否合入，本机无该基准环境，不做无数据的热路径改动。`load` 的锁内 stat 已随 P2 重写移到锁外（claim 后 stat）。 | — |

未验证边界：两池游标逻辑无本机 Swoole，仅经源码推演与编译验证，发布前需在 Linux Swoole 用数个可区分连接验证命中集合、过期回收与每 tick ping 次数；`cache_easy` 并发路径（ZTS 多线程）未压测。