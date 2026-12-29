# Gene 扩展正确性与安全修复 —— V4

> 状态：**A–E 已实施并完成一轮复核修正，待跨环境验收**。下文证据为修订前记录。
> 谱系：承接 [Performance-tuning-V3.closed.md](Performance-tuning-V3.closed.md)、[framework-review-2026-12.md](framework-review-2026-12.md)。后者已修复的项（两池巡检游标、`load_file` mtime 提交、`cache_easy` 所有权、`log_keep_open` 生命周期）本文不重复。
> 依据：对 `src/` 全量 C 源码的静态审查，按模块分四组并行完成。证据级别：「已确认」表示读源码确认代码路径；「疑似」表示依赖调用方用法或运行时条件。**全部条目尚未编译复现**，实施前须先补 `audit/repro/` 或 `test/*Test.php` 用例。
> 排除：根 `AGENTS.md`「行为约定」中有意写明的语义不列为缺陷；仅 V4-D13 作为「设计层面」风险列出。

---

## 0. 实施约束

1. 一项一提交，可独立回退；每项附回归用例（`test/*Test.php`），安全类附 `audit/repro/` 脚本。
2. 改变公开行为的修复（白名单收紧、默认 Content-Type、协议限制、strict session 等）先以 INI 开关落地；默认值是否翻转由维护者单独决定，并在 `docs/` 与 ide-helper 同步。
3. 修改 `src/gene.h` 等公共头文件后，按 `AGENTS.md` 先删 `ext\gene\*.obj` 再构建。
4. 未逐行覆盖的范围见 §6，实施对应模块时需补审。

---

## 1. P0 —— 优先修复

### V4-S1 · Session ID 可预测
- **位置**：`src/session/session.c:475-512`（`gene_session_generate_cookie_id`）
- **证据**：种子为 `"%ld:%ld:%p:%u"`（秒、微秒、`EG(current_execute_data)`、PID），再经 MD5/FNV/xxHash/Murmur3_32/TurboHash32。
- **影响**：已知请求时刻即可离线枚举 SID；`hash_mode=4/5` 仅 32 位输出可在线暴力；Swoole 同 worker 同微秒可能生成相同 SID 导致串会话。`regenerateId()`、超时踢出复用此路径，防固定同样失效。
- **改法**：`php_random_bytes_throw()` 取 ≥16 字节（建议 32），hex 或 base64url 编码；`hash_mode` 保留但不再参与 SID 生成。
- **验证**：连续生成 10^5 个 SID 无重复；长度/字符集与 `gene_init_ssid` 白名单兼容。
- **置信度**：已确认

### V4-D1 · 数组 where 的操作符与连接词原样拼入 SQL
- **位置**：`src/db/pdo.c:1381`（ops）、`:1344` / `:1395`（condition，索引 2）、`:1417`（无键分支）
- **证据**：`smart_str_appends(where_str, Z_STRVAL_P(ops)); smart_str_appends(where_str, " ?");` 无白名单。
- **影响**：`where(['id' => $input])` 中 `$input` 为数组时 `[1]`/`[2]` 可控，例如 `?id[]=1&id[]=IS NOT NULL OR id =`，占位符数不变、语句合法，UPDATE/DELETE 变全表。四驱动与 ORM（`model.c:221` `gene_orm_apply_where`）共用。
- **改法**：ops 白名单（`= != <> < > <= >= like "not like" in "not in" "is null" "is not null"`，大小写不敏感、规范化空白）；condition 仅 `AND`/`OR`；其余抛 `ValueError`。
- **验证**：合法 ops 全覆盖；注入载荷抛 `ValueError`；四驱动 + ORM `findAll/updateBy` 回归。
- **置信度**：已确认

---

## 2. P1

### 2.1 Database / ORM

| 编号 | 问题 | 位置 | 改法 |
|---|---|---|---|
| V4-D2 | 数组 where 元素无 `[0]`（如 `'id'=>[]`）时直接 `return`，后续条件被静默丢弃，`updateBy(['tenant_id'=>5,'id'=>[]])` 更新整个租户；`['id'=>[5,6]]` 退化为 `id=5` | `db/pdo.c:1334-1339` | 空数组 / 缺 `[0]` / 非字符串 ops 一律抛异常 |
| V4-D3 | 断线匹配后自动重连并重放语句：写语句可能重复执行；事务内重放落到新连接 autocommit，造成半事务落库；`mysqlInitPdo` 返回 -1 仍继续 prepare | `db/mysql.c:387-399`，`sqlite.c:382`、`pgsql.c:378`、`mssql.c:364` 同构 | 仅 `!inTransaction()` 且只读语句重试；写/事务内直接抛出；检查重连返回值 |
| V4-D4 | `free()` 后或无连接时查询，`gene_pdo_prepare` 对非对象取 `Z_OBJCE_P`，段错误；其余 `gene_pdo_*` helper 同样缺检查 | `db/pdo.c:885-889`；`mysql.c:381`、`:1620`、`:1705` | helper 入口统一校验 `IS_OBJECT`，失败抛 "no PDO connection" |
| V4-D5 | ORM 以 `ce == gene_db_mysql_ce` 识别驱动，子类误判：分页 offset/limit 颠倒、versionKeys 预读生成 `LIMIT 1001,0` 永远 0 行、Pgsql/Mssql 子类用反引号 | `orm/meta.c:310`、`:376-396`、`:616`；`model.c:171`、`meta.c:440` | 改 `instanceof_function()` |

### 2.2 Router / 工具

| 编号 | 问题 | 位置 | 改法 |
|---|---|---|---|
| V4-R1 | `Router::dispatch()` 对 zpp 取得的 `action` 原地 `gene_strtolower`，改写调用方（常为 interned / opcache SHM）字符串，hash 不更新；`opcache.protect_memory=1` 下崩溃 | `router/router.c:3858`、`:3888` | 复制到栈缓冲或 `zend_str_tolower_dup` 后再转 |
| V4-R2 | `Router::__call` 原地小写化方法名，同上 | `router/router.c:3000-3004` | 同上 |
| V4-T1 | `Gene\Execute::StringRun()` 是无条件注册的 eval 原语，不受 `disable_functions` 约束 | `tool/execute.c:124-137`（`GetOpcodes` `:84-121`） | 新增 PHP_INI_SYSTEM `gene.enable_execute`（默认 0）控制类注册，或移除 |

### 2.3 Session

| 编号 | 问题 | 位置 | 改法 |
|---|---|---|---|
| V4-S2 | 无 strict mode：Cookie 中任意 SID 经字符白名单即被采用，存储未命中仍保留该 SID，可被会话固定 | `session/session.c:830-842`、`:877-889` | 存储未命中时重新生成 SID 并标记新会话；文档要求登录后 `regenerateId()` |

### 2.4 Cache / Memory

| 编号 | 问题 | 位置 | 改法 |
|---|---|---|---|
| V4-C1 | `Memory::set/incr/rateLimit/lock/mset` 均经 `GENE_CACHE_LAYER_MEMORY_WRITE_ENTER()` 进入业务 LRU；默认 `cache_max_items=10000`，超限后锁令牌、限流计数、Session 被淘汰（互斥失效、限流清零、意外登出）。注释（约 `:640`）称 userland 写 "NEVER tracked"，与实现相反 | `cache/memory.c:1010`、`:1552`、`:1819`、`:1987`、`:2051`；`gene.c:167` | LRU 仅跟踪 `Gene\Cache` 写入（独立 evictable 标记），或给锁/计数键 pin 标志；修正注释 |
| V4-C2 | 缓存键拼接无长度前缀/转义：`['a-b']` 与 `['a','b']` 同键；`IS_REFERENCE` 被跳过；对象只取类名；`null/false/""` 同为空串 | `cache/cache.c:188`、`:252`、`:576`、`:626`、`:676` | 每段写「类型标记+长度+内容」；引用先解引用；对象要求显式 key |
| V4-C3 | 回调数组缺下标 0/1 时慢速路径对 NULL 取 `Z_TYPE_P`，段错误 | `cache/cache.c:573-585` | 参照 `gene_cache_call`（`:745`）判空，抛 `ValueError` |
| V4-C4 | `Memcached::get` 批量读：属性为 IS_NULL 时 `Z_OBJCE_P` 崩溃；`getMulti` 返回 false 时 `Z_ARRVAL` 崩溃；数字字符串键 `hash_key==NULL` 崩溃 | `cache/memcached.c:404`、`:416-423` | 校验 `IS_OBJECT` / `IS_ARRAY`；改 `ZEND_HASH_FOREACH_KEY_VAL_IND` 处理整数键 |
| V4-C5 | Memcached 默认序列化类型 0 读取时对「像序列化」的字符串（`ch[1]==':'` 且末尾 `}`）调用原生 `unserialize`，无 `allowed_classes`；写入不序列化，缓存的用户字符串可触发对象注入。Redis `serializer=0` 同理；Redis JSON 模式字符串 `"[1,2]"` 读回变数组 | `cache/memcached.c:409`、`:431`、`:706`；`common/common.c:787`、`:1485`、`:1532-1555`；`redis.c:440`、`:473` | 写入加类型前缀，仅反序列化 Gene 自写的值；原生 unserialize 强制 `allowed_classes=false` |
| V4-C6 | `cached()` 仅以 `IS_FALSE` 判未命中；Redis 连接为空时 `get` 返回 null、`Memory::get` 未命中返回 null，均被当作命中，Redis 断线时业务持续拿到 null。回调返回 false 永不缓存（穿透） | `cache/cache.c:1363`、`:1416`；`redis.c:482`；`memory.c:1608`；demo `Ext/LocalStore.php` 的 null→false 绕过即为证据 | 未命中判断含 `IS_NULL`，或 payload 包装区分「空值」与「未命中」；Redis 空连接返回 false 或重借 |

---

## 3. P2

### 3.1 HTTP / 安全

| 编号 | 问题 | 位置 | 改法 |
|---|---|---|---|
| V4-H1 | `redirect_hosts` 白名单可用 `"/\t/evil.com"` 绕过（浏览器按 WHATWG 删除 Tab/LF 后为 `//evil.com`）；`redirectJs`/`alert` 共用 | `http/response.c:236-246` | 判定前剔除 `\t\r\n`，或拒绝含控制字符目标 |
| V4-H2 | `Response::json()` 非 JSONP 时不设 Content-Type，默认 flags 256 无 `JSON_HEX_TAG`，FPM 下按 text/html 输出可 XSS | `http/response.c:650-697` | 默认 `application/json; charset=UTF-8` + `nosniff`，默认加 `JSON_HEX_TAG|JSON_HEX_AMP`（INI 开关） |
| V4-H3 | HTTP 客户端无协议白名单（`file://`、`gopher://` 可用）；强制 `FOLLOWLOCATION`（MAXREDIRS=5）不可关；跟随时沿用 `CUSTOMREQUEST` | `http/http.c:1453-1468`、`:1802-1817` | 设 `CURLOPT_PROTOCOLS`/`REDIR_PROTOCOLS` 为 HTTP(S)；增加 `follow`/`max_redirects` 选项；可选内网拒绝 |
| V4-H4 | `Language` 的 dir/lang 直接拼入 require 路径，`__call`/构造函数无白名单，可 `../` 加载任意 `.php`；`ZEND_REQUIRE` 缺文件即 fatal，`:415` warning 分支不可达 | `tool/language.c:280-296`、`:386-415` | lang/dir 限 `[A-Za-z0-9_-]`；先 stat 或改 `ZEND_INCLUDE`，失败降级 warning |
| V4-H5 | `Response::sendFile()` zpp 用 `"S"`，未拒绝 NUL，`secret.php\0.jpg` 可过扩展名校验 | `http/response.c:842-903` | 改 `"P"` 或显式 `memchr` 检查 |
| V4-H6 | Webscan `white_urls` 对路径与查询串均子串匹配，拼接白名单 key 即跳过全部扫描 | `http/webscan.c:410-428` | 路径前缀+段边界匹配（同 `white_dir_hit`）；查询串按参数精确匹配 |
| V4-H7 | `hmacToken` 与 `hmacSign` MAC 结构相同无域分离，同 secret 下可用 `hmacSign` 铸造 token；`ttl=0` 永不过期；`exp` 非数字被忽略 | `tool/crypto.c:254`、`:376-383`、`:416` | token MAC 加域前缀（如 `"gene:tok\0"`）；`exp` 非数字拒绝 | 
| V4-H8 | `rule_url` 用 `FILTER_VALIDATE_URL`，接受 `javascript://` | `http/validate.c:1436-1459` | 默认限 http/https，复用 `gene_view_url_allowed()` |

V4-H7 置信度为「疑似」（需应用复用 secret），其余已确认。

### 3.2 Database / ORM

| 编号 | 问题 | 位置 | 改法 |
|---|---|---|---|
| V4-D6 | `makeWhere` 按类名子串（`strstr(cname,"Pgsql")`）选引号，与 ORM 识别不一致 | `db/pdo.c:1313-1321` | 由驱动传入引号参数 |
| V4-D7 | `in()`：`in_len==0` 时 `in_tmp` 为 NULL 仍调 `ReplaceStr`/`smart_str_appends`，空指针崩溃；仅识别小写 `in(?)`；数据数组未重排，有空洞时 HY093 | `db/mysql.c:876-888`、`:913`、`:929`；`sqlite.c:811/852`、`pgsql.c:767/808`、`mssql.c:764/805` | 空片段报错；大小写/空白不敏感匹配；`array_values` 语义复制 |
| V4-D8 | `batchInsert` 列名取第一行，后续行按顺序取值不对键名，键序不同时值写错列 | `db/pdo.c:1261-1277`；`mysql.c:686-692` | 按首行键名取值，缺键/多键抛异常（ORM `createMany` 已有 `gene_orm_same_key_seq`） |
| V4-D9 | 以下写路径不触发 versionKeys 失效：`updateOrCreate`、`toggle`、`insertIgnore`、`createMany`、Query 层 `update/increment/decrement/delete` | `orm/model.c:1066`、`:1150`、`:1205-1330`、`:1337`；`orm/query.c:1802`、`:1863`、`:1866` | 复用 `updateBy`/`destroyAll` 的预读 + `commit_write`；Query 层至少在有 versionKeys 时告警 |
| V4-D10 | `limit($a,$b)` 四驱动语义不一致；mysql arginfo 名 `(limit, offset)` 与生成的 `LIMIT a,b` 实际含义相反 | `db/mysql.c:133-135`、`:1397`；`sqlite.c:1319`、`pgsql.c:1272`、`mssql.c:1268`；ORM 补偿 `meta.c:598-626` | 统一为 `(count, offset)` 生成 `LIMIT count OFFSET offset`，或至少修正参数名与文档（行为变更需 INI/大版本） |

### 3.3 Cache / Exception / Factory

| 编号 | 问题 | 位置 | 改法 |
|---|---|---|---|
| V4-C7 | `processCached`/`processCachedVersion` 调 `gene_memory_set(..., 0)`，ttl 只拼进 key，缓存永不过期 | `cache/cache.c:1861`、`:1966`、`:2000` | 传入规范化后的 ttl |
| V4-C8 | `checkVersion` 只遍历新版本；`curVersion` 跳过缺失键，版本键被淘汰或重置为 1（ABA）时返回旧数据 | `cache/cache.c:1238`、`:1276-1306` | 新旧键集必须一致，缺失即不匹配；版本初值用时间戳/随机数 |
| V4-C9 | Redis `set`/TTL 对 ttl 直接 `Z_LVAL_P`，字符串/null 时类型混淆 | `cache/redis.c:362`、`:494-496` | 参照 `gene_memcached_ttl_zval` 规范化 |
| V4-C10 | Redis 读阶段错误（`read error on connection`）后重连并重发任意命令，INCR/LPUSH/`lock` 可能执行两次，`lock` 返回 false 但锁实际被自己持有 | `cache/redis.c:548-563`、`:690-735`、`:840-850` | 仅幂等读命令白名单重试；写命令重连后抛出 |
| V4-C11 | `RedisPool::put` 不防重复归还、不校验归属、不复位 `SELECT`/`MULTI`/订阅状态（疑似，需手动 put 或有状态命令触发） | `cache/redis_pool.c:1428-1489` | 借出集合记录；脏状态连接丢弃或复位 |
| V4-E1 | `Exception::doError` 不检查 `EG(error_reporting) & code`，`@` 抑制与 E_DEPRECATED 也被抛为异常 | `exception/exception.c:369-378` | 入口检查 error_reporting；E_DEPRECATED 默认仅记录 |
| V4-F1 | Library 回退加载：首次路径 >512 字节 `emalloc` 后，回退分支重新赋值 `filePath` 未释放，单请求内泄漏，Swoole 长请求批量 autoload 累积 | `factory/load.c:150-152`、`:170-177` | 重新赋值前 `if (file_path_heap) efree(filePath);` |

---

## 4. P3

| 编号 | 问题 | 位置 | 改法 |
|---|---|---|---|
| V4-X1 | `replace()` 中 `size_t` 减法在 key 长于原串时下溢越界读；`buf_size==0` 模式无边界检查。当前无调用方 | `common/common.c:302-313` | 删除函数 |
| V4-X2 | `gene_strtolower` 将有符号 `char` 传给 `tolower`，高位字节为 UB（MSVC debug CRT 断言） | `common/common.c:122-126` | `tolower((unsigned char)*str)` 或 `zend_str_tolower` |
| V4-X3 | zpp `"s"` 的长度参数声明为 `zend_long`，应为 `size_t` | `router/router.c:2986`、`:3854` | 改类型 |
| V4-D11 | `gene_quote_table`/`gene_quote_columns` 透传含空格/括号且通过白名单的字符串，表名/列名来自外部输入时有注入面 | `db/pdo.c:488-588` | 提供严格模式（仅标识符/点路径）；文档注明 fields 不得接收用户输入 |
| V4-D12 | ORM 拼主键条件时主键名不加引号，保留字主键（`order`/`key`）SQL 出错 | `orm/model.c:233-235`、`:819-821`、`:890-892` | `gene_quote_identifier` 按驱动加引号 |
| V4-D13 | （设计层面）惰性执行 + 重复读重复执行：`insert()->lastId()` 后再 `affectedRows()` 插入两行，叠加 V4-D3 重放风险更高 | `db/mysql.c:1504-1535` | 写语句执行后标记并缓存结果，需重放时显式 `execute()`（改动 `AGENTS.md` 已约定语义，需单独立项） |
| V4-H9 | `sseEvent()` 事件名不过滤 CR/LF；data 仅按 `\n` 拆行；空 payload 不输出 `data:` 行，浏览器不派发 | `http/response.c:1052-1067` | 拒绝含 CR/LF 的事件名；按 `\r\n`/`\r`/`\n` 拆行；空 payload 输出 `data: ` |
| V4-T2 | `Log` 走 `error_log(msg, 3, file)` 不补换行，记录首尾相连；msg 中 CR/LF 原样落盘可伪造日志；NUL 截断 | `tool/log.c:343-358`、`:405-423` | type 3 补换行；转义 `\r\n`；按长度追加 |
| V4-T3 | 存储故障时 `Throttle::attempt` 返回 true、nonce 检查放行；`tooMany`+`hit` 组合有竞态；restGuard 未配 nonce 时 skew 窗口内可原样重放 | `tool/throttle.c:232-258`；`http/policy.c:847-849`、`:1002-1015` | 增加 `fail_closed` 选项；文档推荐原子 `attempt()`；未配 nonce 打一次诊断 |
| V4-E2 | （疑似）`doException` 源码行未 `htmlspecialchars`，栈参数 `print_r` 全量输出可能含密码/DSN；本体不检查运行环境 | `exception/exception.c:380-410`、`:466-475` | 转义源码行；生产环境仅输出通用错误页；参数只显示类型。实施前先核对 `application.c` 的 debug 门控 |
| V4-C12 | `file_cache_easy_insert` 淘汰循环用 `HashPosition`，违反「有界扫描必须用 `gene_ht_slot()`」约定，墓碑不计预算 | `cache/memory.c:1274-1290` | 改 `gene_ht_slot` 原始槽位游标 |
| V4-C13 | `Memory::clean` 注释称 freeze 后拒绝且清空全部进程缓存；实际 freeze 后可调用且仅清业务分区（行为安全） | `cache/memory.c:2212-2241` | 修正注释与文档 |

---

## 5. 建议实施顺序

1. **里程碑 A（安全 P0/P1，可直接利用）**：V4-S1、V4-D1、V4-D2、V4-S2、V4-C5、V4-T1。
2. **里程碑 B（崩溃类）**：V4-D4、V4-R1、V4-R2、V4-C3、V4-C4、V4-D7。
3. **里程碑 C（数据一致性）**：V4-D3、V4-D5、V4-C1、V4-C2、V4-C6、V4-C10、V4-D8、V4-D9、V4-C7、V4-C8。
4. **里程碑 D（P2 安全加固，INI 开关先行）**：V4-H1～H8、V4-E1。
5. **里程碑 E（P3 与清理）**：其余条目；V4-D10、V4-D13 涉及已约定语义，单独评估。

---

## 6. 未覆盖范围

- 逐行审查仅覆盖 `src/router/`、`src/factory/load.c`、`src/common/common.c`、`src/db/`、`src/orm/`、`src/cache/`、`src/session/` 及 `src/http/` 主要文件。
- `src/app/`、`src/mvc/`、`src/di/`、`src/factory/factory.c`、`src/gene.c` 仅检查定长缓冲区与 `memcpy`。
- `src/http/request.c`、`src/http/rest.c`、`src/tool/monitor.c`、`src/http/http.c` 的 Swoole 客户端分支、`src/db/pool.c` 的 close/healthCheck/定时器、`src/orm/query.c` 回放层、`src/orm/meta.c` version 预读细节仅关键字扫描或粗读。
- sqlite/pgsql/mssql 与 mysql 同构的结论依据行号对应推断，实施时须逐驱动确认。

---

## 7. 实施记录

2026-12-29：Windows PHP 8.2.36 x64 NTS 清理对象后构建，8.2.35 CLI 免部署加载，TestRunner 1273 通过、0 失败。另行通过：

- `test/v4_db_regression.php`：见 `docs/db-v4.md`。D10、D13 保留既有契约；D9 Query 层告警不等于自动失效。
- `test/cache_v4_regression.php`：见 `docs/cache-v4.md`。
- `test/HttpToolV4Test.php`：见 `docs/http-tool-v4.md`，旧令牌需重新签发。
- `test/v4_defense.php`：见 `docs/v4-defense.md`，Execute 默认关闭。

2026-12-29 复核修正（首轮实现中的问题）：

| 条目 | 问题 | 修正 |
|---|---|---|
| V4-C8 | 除 `cachedVersion` 外，五个版本接口在首次 `updateVersion` 前永不命中 | 六个接口共用补种逻辑 |
| V4-D3/D4 | 写入或事务内断线后死连接留在句柄并可能归还连接池；`prepare` 阶段断线不处理；含括号或列名含 `for` 的 SELECT 不重试 | 统一恢复流程，按词法判定只读，见 `docs/db-v4.md` |
| V4-D7 | `Db::in('id', [...])` 列名形式被误拒 | 恢复 |
| V4-D9 | Query 写入告警可被错误处理器转成异常而中断写入 | 改为只写日志 |
| V4-C10 | Redis 只读重试仅覆盖三个命令 | 扩充只读命令表 |
| V4-H 系列 | `Http` 的 `follow`、`max_redirects` 被报为未知选项 | 加入已知选项 |
| 其他 | 新增代码直接使用 `INI_BOOL`，PHP 8.6 无法编译；四个驱动源码中的标点被损坏 | 改用 `GENE_INI_BOOL`；恢复字符 |

回归用例 `test/V4RegressionTest.php` 已接入 TestRunner，并带跑上述独立脚本。

尚未逐项独立复现或分提交；真实外部数据库、缓存服务、FPM/Swoole 和其他 ABI 未完成验收。
