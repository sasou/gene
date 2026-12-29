# 数据库与 ORM：V4 行为说明

- D1、D2、D6：数组条件用 `列 => [值, 运算符, 连接词]`。运算符支持 `= != <> < > <= >= LIKE NOT LIKE IN NOT IN IS NULL IS NOT NULL`，连接词仅 AND、OR；忽略大小写并合并空白。NULL 判断仍需位置 0，但不绑定值。无列名的数组元组、缺值和空列表抛 `ValueError`。原始 SQL 字符串只能来自可信代码。
- D3、D4：执行前检查事务状态，仅简单 SELECT 在事务外遇到已识别断线时可重试一次；含函数、括号、锁或多语句等不重试。写入失败后应由业务核实结果。连接释放后需重新建立连接。
- D5、D12：按驱动类型引用主键、生成分页。四驱动目前均为 final，类型识别兼容继承不代表开放继承。
- D7、D8：`in('id IN ( ? )', $ids)` 按值顺序绑定；`batchInsert()` 允许键序不同，不允许缺列或多列。`createMany()` 仍要求同序。
- D9：`updateOrCreate`、`toggle`、`insertIgnore` 和 `createMany` 接入版本失效。批量及忽略式插入只能按已提供的列值失效，不推算自增主键。Query 写入配置了 versionKeys 的模型会告警，需手动失效或使用 Model 写法。预读和写入需要原子性时使用同一连接的事务。
- D10：保留位置和命名参数。MySQL 双参 `limit(a,b)` 为偏移量、条数，其余为条数、偏移量；单参均为条数。跨库使用 ORM 分页。
- D11：`gene.db_strict_identifiers=1` 限制表名与投影为标识符、点路径，投影支持逗号列表及 `*`。默认 0 兼容表达式、别名和 JOIN。fields 不得直接接收用户输入，排序用 `orderBy` 白名单。
- D13：保留惰性执行和重复执行。每次写只调用一次结果方法；`lastId()` 后再调用 `affectedRows()` 会再次执行。

加载新扩展与 pdo_sqlite 后运行 `php test/v4_db_regression.php`。断线重试需另在真实驱动环境验收。
