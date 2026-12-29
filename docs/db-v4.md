# 数据库与 ORM：V4 行为说明

- D1、D2、D6：数组条件用 `列 => [值, 运算符, 连接词]`。运算符支持 `= != <> < > <= >= LIKE NOT LIKE IN NOT IN IS NULL IS NOT NULL`，连接词仅 AND、OR；忽略大小写并合并空白。NULL 判断仍需位置 0，但不绑定值。无列名的数组元组、缺值和空列表抛 `ValueError`。原始 SQL 字符串只能来自可信代码。
- D3、D4：执行前检查事务状态，`prepare` 与 `execute` 阶段的断线同样处理：
  - 事务外：自动重连。只读 SELECT 重试一次，允许 `IN (...)`、子查询及 `count/sum/min/max/avg/coalesce` 等常用函数；其他函数、`FOR`/`INTO`/`LOCK`、注释、变量或多语句不重试。写入不重放，抛出原异常，由业务核实结果；下一条语句使用新连接。
  - 事务内：不更换连接，避免后续语句以自动提交方式执行。后续语句继续报错，`rollBack()`、`commit()` 或最外层 `transaction()` 结束后重连。
  - 失效连接不再归还连接池。重连失败会写日志，并在下一条语句再次尝试。
  - `free()` 之后句柄仍不可用，需重新建立连接。
- D5、D12：按驱动类型引用主键、生成分页。四驱动目前均为 final，类型识别兼容继承不代表开放继承。
- D7、D8：`in('id IN ( ? )', $ids)` 按值顺序绑定，`in('id', $ids)` 列名形式等价；空列表抛 `ValueError`。`batchInsert()` 允许键序不同，不允许缺列或多列。`createMany()` 仍要求同序。
- D9：`updateOrCreate`、`toggle`、`insertIgnore` 和 `createMany` 接入版本失效。批量及忽略式插入只能按已提供的列值失效，不推算自增主键。Query 写入配置了 versionKeys 的模型会记录警告日志（不触发用户错误处理器，不中断写入），需手动失效或使用 Model 写法。预读和写入需要原子性时使用同一连接的事务。
- D10：保留位置和命名参数。MySQL 双参 `limit(a,b)` 为偏移量、条数，其余为条数、偏移量；单参均为条数。跨库使用 ORM 分页。
- D11：`gene.db_strict_identifiers=1` 限制表名与投影为标识符、点路径，投影支持逗号列表及 `*`。默认 0 兼容表达式、别名和 JOIN。fields 不得直接接收用户输入，排序用 `orderBy` 白名单。
- D13：保留惰性执行和重复执行。每次写只调用一次结果方法；`lastId()` 后再调用 `affectedRows()` 会再次执行。

加载新扩展与 pdo_sqlite 后运行 `php test/v4_db_regression.php` 与 `php test/V4RegressionTest.php`。后者用 PDO 替身模拟断线，真实驱动与连接池仍需另行验收。
