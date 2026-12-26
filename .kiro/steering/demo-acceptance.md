---
inclusion: fileMatch
fileMatchPattern: ["demo/**/*", "tools/acceptance/**/*", "test/DemoLoadTest.php"]
---

# Demo / Acceptance 行为约定

- 设置 `GENE_DEMO_LOCAL=1` 后，`config.ini.php` 将数据库切换为 `demo/database/gene_demo.db`（由 `demo/database/init_sqlite.php` 幂等初始化），并将 session driver 和 cache hook 切换为 `localStore`。
- `Ext\LocalStore` 封装 `Gene\Memory`：数组 key 使用 `mget`，并补充 `delete` 别名；Swoole 入口仅创建 `dbPool`。
- `linux_swoole_verify.sh --demo` 使用该模式验证 `/healthz`、`/metrics` 和 wrk；web 阶段固定运行仓库内 `demo/`，不依赖外部应用。profile 说明见 `tools/acceptance/README.md`。
