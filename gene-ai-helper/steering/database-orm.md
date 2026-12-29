---
inclusion: fileMatch
fileMatchPattern: ["src/db/**/*", "src/orm/**/*", "test/DatabaseTest.php", "test/OrmTest.php", "test/DemoLoadTest.php"]
---

# Database / ORM 行为约定

修改相关模块时必须保持以下语义，并补充对应回归测试。

## Database

- Mysql、Sqlite、Pgsql、Mssql 驱动的 `insert()` 等写方法采用惰性执行：下一次读取 `lastId()`、`affectedRows()`、`row()`、`all()` 等结果时才真正执行；重复读取会重复执行。
- `history()` 返回快照。返回后引擎可以继续记录新语句，但不得修改调用方已取得的数组。
- `orderBy($col, $dir, $allow)`（四驱动与 `Orm\Query`）是用户排序字段的唯一入口：列须命中 `$allow`（列表或别名=>列映射），无 `$allow` 时须为纯标识符/点路径，方向仅 ASC/DESC，否则抛 `ValueError`；构造由 `gene_db_order_by_build()` 共用。
- `sql()` 在 `gene.run_environment=0` 时，若片段含单引号字面量且无绑定值，经 `gene_log_diag()` 仅写日志提示（不触发用户错误处理器、不改语句）。
- 直连 `Gene\Db\Mysql` 与 Pool 一致默认 `ATTR_EMULATE_PREPARES=false`（用户 `options[20]` 显式值优先）；DSN 缺 `charset=` 时进程内仅记录一次诊断。

## ORM

- `fill()` 收到非空主键时，将模型视为已持久化（`exists=1`）。自然主键或 UUID 表插入时，应使用 `fill($data, false)`、`setExists(false)` 或 `Model::create()`；也可在类上声明 `protected static $incrementing = false;`，此时 `fill()` 恒按新行处理（`find($id, true)` 水合不受影响，但 `(new M)->fill(M::find($id))->save()` 会走 INSERT，应改用 `find($id, true)`）。
- `find($id, true)` 返回模型实例。hydrate 只调用 public 且无必填参数的构造函数；跳过 private/protected 构造函数。
- hydrate 模型执行 `save()` 命中 0 行时发出 `E_NOTICE`，不得静默丢失。
- `create()` / `save()` 的 payload 自带主键时原样返回该主键；否则返回 `lastId()`，其中数字字符串归一为 int。
- 断线恢复统一走 `gene_db_recover()`：写语句绝不重放；事务内不得更换连接（否则后续语句变成自动提交），最外层事务结束后才重连；失效连接必须先脱离连接池。只读重试由 `gene_db_retry_read()` 判定，无法确认无副作用的语句一律不重试（回归：`V4RegressionTest`）。
- `versionKeys`（版本键 => 行内列名）的失效是行级的：写入前按主键或同一 where 预读受影响行，映射列发生变更时同时失效新旧值；payload 未包含的映射列按其当前行值失效。非主键 `updateBy`/批量删除的预读受 `$versionScanLimit`（默认 1000）限制，超限告警并跳过失效而非部分失效；预读 SELECT 与 UPDATE 在事务外非原子，需要严格失效时应放进 `transaction()` 内执行。事务内 bump 按 PDO 连接分桶，仅在本连接 commit 后冲刷、rollback 丢弃（回归：`OrmTest::testVersionKeysPerConnection`）。模型静态属性（`$table`/`$fields`/`$versionKeys`/`$versionScanLimit` 等）在 C 层父类中无类型声明，子类不得加 PHP 类型，应使用 PHPDoc。
- `Model::page($where, $page, $perPage, $order = null)` 内部派发到被调类的 `paginate($where, $offset, $limit, $order)`，子类覆盖生效；`$order` 可传 `null`。`flip($id, $field, $values = [0, 1])` 单条 UPDATE 翻转，整型值内联为整数字面量、布尔按驱动输出 `TRUE/FALSE` 或 `1/0`，字符串走绑定。
- `where()/in()/having()` 的字符串片段若以 `and`/`or` 连接词开头（老版 Db 契约写法，如 `in(' and x in(?)', $ids)`，`demo` 中 `Group::delAll` 同款），`Query` 回放层会剥掉该连接词，再按 `where_started` 重发 ` AND ` 或 ` OR `（`or` 保留原语义）；仅含连接词的片段连同其 bind 一并丢弃。连接词仅在后随空白或 `(` 时识别，`android_id`/`or_id` 等列名不受影响。直连 `Db::where()/Db::in()` 不做剥离，保持 v1 verbatim 语义。
