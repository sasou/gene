---
inclusion: auto
name: gene-framework-app
description: Develop or review Gene PHP application code, including Controller, Service, Model, ORM, routes, hooks, configuration, dependency injection, caching, validation, views, FPM, CLI, Swoole, or demo code.
---

# Gene 框架 — AI 协作约定

本文件定义 AI 在 Gene **C 扩展** + 业务项目中生成代码时的硬性约定。技能细节见 `gene-ai-helper/skills/gene-framework/SKILL.md`；API 见 `gene-ai-helper/skills/gene-framework/reference.md`。

## 1. 框架认知

- Gene 是 **PHP 扩展**（`extension=gene`），版本线 **6.2.x**（当前 6.2.12），要求 **PHP 8.0–8.6**
- API 最终权威来源：`src/` 中的类注册、方法表与 arginfo；`gene-ide-helper/Gene/**/*.php` 用于 IDE 签名，`demo/` 用于推荐用法
- **禁止**编造类名、方法名或配置键；不确定时先查 `gene-ide-helper` / reference，维护 helper 时必须回查 `src/`

## 2. 架构与目录

| 层 | 基类 | 职责 |
|----|------|------|
| Controller | `\Gene\Controller` | 取参、校验、调 Service、响应/视图 |
| Service | `\Gene\Service` | 业务、版本缓存、`getInstance()` |
| Model | `\Gene\Orm\Model`（数据）/ `\Gene\Model`（纯 DI） | ActiveRecord CRUD 或 `$this->db` 链式 SQL |
| Hook | `\Gene\Hook` | 路由钩子（推荐类：`Hooks\Xxx@handle`） |

命名空间与目录对齐，例如 `application/Controllers/Admin/User.php` → `Controllers\Admin\User`。

## 3. 控制器（标准流程）

```php
public function action()
{
    $data = $this->request->post();
    $this->validate->init($data)
        ->name('field')->required()->msg('错误提示')
        ->valid() || return $this->error($this->validate->error());

    $result = \Services\Xxx::getInstance()->method($data);
    return $this->data($result['data'] ?? [], $result['count'] ?? -1, $result['msg'] ?? 'ok');
}
```

- 取参：**`$this->request`**（已注入）。表单/查询用 `get/post/request()`；JSON 与混合输入用 **`$this->request->input()`**（GET→POST→JSON 覆盖，禁止直接读 `php://input`）
- 响应：`return $this->success/error/data(...)`；钩子内裸 JSON 用 `\Gene\Response::json()` 或 `\Gene\Hook::respond()`
- 方法保持短小，**不写 SQL、不写复杂业务**

## 4. 路由与钩子

```php
$router->clear()
    ->lang('zh,en')
    ->hook('cors', 'Hooks\Cors@handle')
    ->hook('adminAuth', 'Hooks\AdminAuth@handle')
    ->group('/admin')
        ->through(['cors', 'adminAuth'])
        ->get('/path', 'Controllers\Xxx@action', '@clearAfter')
    ->group()
    ->error(404, function () { /* ... */ });
```

- Handler 格式：`"命名空间\\类@方法"`
- **组级 Hook（6.2.1，推荐）**：`through(['已注册名', ...])` 按顺序执行；`withoutHooks()` / `withoutBefore()` / `withoutAfter()` 控制继承。旧写法 `'adminAuth@clearAfter'` 仍可用
- 认证失败：`return false`，或 `\Gene\Hook::abort()`（无响应）/ `respond($payload)`（写响应并中止）
- 输出控制：`@clearAfter` | `@clearBefore` | `@clearAll` | `@`
- 新增路由放入**现有分组**（如 admin、rest），避免无分组散落

## 5. 配置注入

```php
$config->set('db', [
    'class'    => '\Gene\Db\Mysql',
    'params'   => [[ /* dsn, username, password, pool? */ ]],
    'instance' => true,  // FPM/Swoole 均可用 true；详见下方语义说明
]);
```

- `instance: false` — **请求内按 name 单例**：同一 name 复用实例；同 class 不同 name 各自新建。请求结束随 `di_regs` 销毁
- `instance: true` — **请求内按类名单例**：同 class 不同 name 共享同一实例（如 `db` 与 `db_backup` 同为 `\Gene\Db\Mysql` 时复用）。请求结束随 `di_regs` 销毁
- 两者均为**请求级生命周期**（FPM 由 RINIT/RSHUTDOWN 管控，Swoole 由 `cleanup()` 管控），不存在跨请求/跨协程复用
- `instance` 不影响链式状态安全：`Gene\Db\*` 起始方法（`select/insert/update/delete/sql`）自动 reset；ORM `Query` 有终端方法 + 析构双保险 reset
- `PDO::ATTR_PERSISTENT`：Swoole/coroutine 模式下扩展自动改为 `false`（四驱动一致），配置可保留 `true` 以适配 FPM/Swoole 双模式
- 访问：`$this->db`、`$this->cache` 等（Controller / Service / Hook）

## 6. Service / Model / 缓存

**Model 示例（推荐 Orm）**

```php
class User extends \Gene\Orm\Model {
    // C 层父类按无类型 static 声明，子类声明也【不得加类型】（否则继承即 fatal）；
    // 类型意图写进 PHPDoc。
    /** @var string */ protected static $table = 'sys_user';
    /** @var string */ protected static $primaryKey = 'user_id';
    /** @var string[] */ protected static $fields = ['user_id', 'user_name', 'status'];
    /** @var array<string,string> 版本键 => 行内列名 */ protected static $versionKeys = [];
}
return User::query()->where(['status' => 1])->order('user_id DESC')->limit($start, $count)->all();
```

带常量的 JOIN 用 `joinOn()`（值绑定），不要把字面量拼进 ON 字符串；复合结果分页用 `paginateResult()`。

**Model 示例（手写 Db 链）**

```php
return $this->db->select('sys_user', 'user_id, user_name')
    ->where(['status' => 1])
    ->order('user_id DESC')
    ->limit($start, $count)  // 仅 MySQL：偏移量, 行数。Sqlite/Pgsql/Mssql 双参是（行数, 偏移）
    ->all();
```

**版本缓存（写操作后必须 updateVersion；事务提交后再 bump）**

```php
$id = $this->db->transaction(function () use ($data) {
    $id = User::create($data);
    Role::create(['user_id' => $id]);
    return $id;
});
$this->cache->updateVersion(['db.sys_user' => null, 'db.sys_role' => null]);
```

## 7. 运行环境分流

| 环境 | 入口要点 |
|------|----------|
| **FPM** | `->setMode(1,1)->requestId([...])->run()` 无参 |
| **CLI** | `->run('get', $path)` |
| **Swoole** | `setRuntimeType` → worker 内 `bootstrap()` → `pools()`+`startPools()` → `workerReady()` → 请求内 **`handleSwoole($request, $response)`** 一行收口 |

request-id 用 **`Application::requestId()`**（默认关闭；写入 `Context['request_id']` 并回写响应头），不要再新增 PHP `Hooks\RequestId`。

Swoole 细则：**必读** `gene-ai-helper/skills/gene-framework/swoole.md`。

## 8. 安全与质量

- 所有外部输入走 **Validate**
- 用户传入的排序字段只用 `orderBy($col, $dir, $allow)`（白名单），禁止传给 `order()` / `select()` / `sql()`；`sql()` 值一律 `?` 绑定
- 视图输出用户数据用 `{$x}` 或 `\Gene\View::e()`；链接用 `View::safeUrl()`，脚本内数据用 `View::js()`
- 权限：路由钩子 + Service 二次校验
- 不提交密钥；不改 `git config`；不 force push
- 改动**最小范围**，匹配现有代码风格
- 无把握时不重构、不抽象过度

## 9. 调试

```php
\Gene\Benchmark::start();
// ...
\Gene\Benchmark::end();
// Benchmark::time() / memory()
```

环境配置：`config.ini.dev.php` / `test` / `prod`。

## 10. 文档索引

| 文件 | 用途 |
|------|------|
| `gene-ai-helper/skills/gene-framework/SKILL.md` | Skill（按需触发） |
| `gene-ai-helper/skills/gene-framework/reference.md` | API 大全 |
| `gene-ai-helper/skills/gene-framework/swoole.md` | Swoole / 连接池 |
| `gene-ai-helper/rules/gene-project.mdc` | 编辑 `**/*.php` 时的精简规则 |

**原则**：沿用仓库已有写法；业务开发以 ide-helper 提示、reference 语义和 demo 范式为准，三者冲突时以 `src/` 的扩展实现为最终依据，不扩展框架能力边界。
