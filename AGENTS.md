# Gene 扩展协作指南

本文提供仓库入口。构建细节和修改代码时必须保持的行为约定已拆到 `gene-ai-helper/steering/`，按任务或涉及文件按需读取；未自动注入上下文时，动手前必须主动打开对应文件。

## 仓库导航

| 目录 | 职责 |
|------|------|
| `src/` | 扩展 C 源码，按模块分目录 |
| `test/` | `TestRunner.php` 驱动的回归测试；用法及免部署参数见 `test/README.md` |
| `tools/` | 构建脚本索引见 `tools/README.md`；FPM/Swoole 验收工具位于 `tools/acceptance/` |
| `audit/` | 时点审计报告及 `repro/` 复现脚本；索引见 `audit/README.md` |
| `plan/` | 演进计划；`.closed.md` 表示已关闭、只读，索引见 `plan/README.md` |
| `docs/` | 用户文档，包括 INI 配置参考 |
| `demo/` | FPM、CLI、Swoole 示例应用 |
| `gene-ai-helper/` | AI 协作规则、skill 与 `steering/` 专题约定 |
| `gene-ide-helper/` | IDE stub |

## 按需规则

| 任务 | 开始前读取 |
|------|------------|
| macOS 构建、安装、加载验证 | `gene-ai-helper/steering/build-macos.md` |
| Windows 构建、工具链、DLL 部署、批量构建 | `gene-ai-helper/steering/build-windows.md` |
| Cache、Worker、Memory、Session | `gene-ai-helper/steering/cache-worker.md` |
| Mysql、Sqlite、Pgsql、Mssql、Pool、ORM | `gene-ai-helper/steering/database-orm.md` |
| DI、View、Router、Validate、Request、安全策略 | `gene-ai-helper/steering/http-mvc.md` |
| `Application::load`、连接池、日志、运行时资源 | `gene-ai-helper/steering/runtime-resources.md` |
| Demo、FPM/Swoole 验收 | `gene-ai-helper/steering/demo-acceptance.md` |
| Gene PHP 业务代码、Controller、Service、Model、路由 | `gene-ai-helper/steering/gene-framework-app.md` |

修改相关模块时，必须保持对应文件中的语义，并补充或更新回归测试。各子系统的详细用法仍以对应目录的 `README.md` 为准。

## 验证入口

| 范围 | 入口 |
|------|------|
| 回归测试、单文件测试、免部署参数 | `test/README.md` |
| FPM/Swoole 验收及发布准入 | `tools/acceptance/README.md` |
| 审计结论一键复现 | `audit/repro/`，索引约定见 `audit/README.md` |