# Gene 框架 — AI 协作说明

Gene 是 **PHP 扩展**（`extension=gene`），版本线 **6.2.x**，要求 **PHP 8.0–8.6**。完整协作约定见 `gene-ai-helper/steering/gene-framework-app.md`；处理 Controller、Service、Model、路由、配置或 Swoole 业务代码前必须读取。

## 硬性原则

- API 最终权威来源是 `src/` 中的类注册、方法表与 arginfo；`gene-ide-helper/Gene/**/*.php` 用于 IDE 签名，`demo/` 用于推荐用法。
- **禁止**编造类名、方法名或配置键；不确定时先查 `gene-ide-helper` / reference，维护 helper 时必须回查 `src/`。
- Controller 负责取参、校验、调 Service、响应；不写 SQL 或复杂业务。JSON 与混合输入用 `$this->request->input()`，禁止直接读 `php://input`。
- 所有外部输入走 Validate；用户排序字段只用 `orderBy($col, $dir, $allow)` 白名单，SQL 值一律绑定。
- 视图用户数据用 `{$x}` 或 `\Gene\View::e()`；链接用 `View::safeUrl()`，脚本内数据用 `View::js()`。
- 改动保持最小范围，匹配现有代码风格；不提交密钥，不改 `git config`，不 force push，无把握时不做额外重构。

## 按需文档

| 文件 | 用途 |
|------|------|
| `steering/gene-framework-app.md` | 完整分层、控制器、路由、配置、缓存、环境分流与质量约定 |
| `gene-ai-helper/skills/gene-framework/SKILL.md` | Gene framework skill |
| `gene-ai-helper/skills/gene-framework/reference.md` | API 参考 |
| `gene-ai-helper/skills/gene-framework/swoole.md` | Swoole / 连接池细则；涉及 Swoole 时必读 |
| `gene-ai-helper/rules/gene-project.mdc` | PHP 文件的精简规则 |
