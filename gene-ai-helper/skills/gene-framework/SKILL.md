---
name: gene-framework
description: >-
  基于 Gene PHP C 扩展框架（6.2.x）开发 Web、REST、CLI 或 Swoole 常驻应用。
  在用户编写/修改 Gene 项目的控制器、路由、配置、Service、Model、钩子、缓存、
  多语言、Session，或询问 Gene API、Swoole 连接池、版本化缓存、ORM、组级 Hook、request-id 时使用。
---

# Gene 框架开发

Gene 是 **PHP 8.0–8.6 的 C 扩展框架**（非 Composer 包，当前 **6.2.11**）。业务开发以本仓库 `gene-ide-helper/`、本技能 reference 与 `demo/` 为准；若三者不一致，以 `src/` 的类注册、方法表和 arginfo 为最终依据。**不要臆造不存在的 API**。

## 何时使用本技能

- 新增/修改 `application/` 下业务代码或 `config/` 配置
- 设计路由、认证钩子、统一 JSON 响应
- 配置 DI 组件（db、redis、cache、session 等）
- 实现 Service 层版本化缓存
- Swoole 常驻、连接池、`cleanup()` 生命周期

## 项目结构

| 路径 | 命名空间 | 职责 |
|------|----------|------|
| `application/Controllers/` | `Controllers` | HTTP 页面/API，方法宜短 |
| `application/Api/` | `Api` | 内网 REST（常配 `/rest/:c/:a`） |
| `application/Cli/` | `Cli` | CLI（`/cli/:c/:a`） |
| `application/Services/` | `Services` | 业务逻辑、缓存策略 |
| `application/Models/` | `Models` | 数据访问（SQL） |
| `application/Hooks/` | `Hooks` | 继承 `\Gene\Hook` 的类钩子（推荐） |
| `application/Views/` | — | 视图模板 |
| `application/Language/{Dir}/{Lang}.php` | — | 多语言数组 |
| `application/Ext/` | `Ext` | 第三方 SDK、Session 封装等 |
| `config/router.ini.php` | — | 路由与钩子 |
| `config/config.ini.{env}.php` | — | 组件注入 |

## 分层约定（必须遵守）

```
Controller → Service → Model
```

- **Controller**：`$this->request` 取参 → `$this->validate` 校验 → 调 `XxxService::getInstance()` → `return $this->data()/success()/error()` 或 `display()`
- **Service**：继承 `\Gene\Service`，业务与 `cachedVersion` / `updateVersion`
- **Model**：数据模型继承 `\Gene\Orm\Model` 使用 ActiveRecord；需要手写 SQL 时继承 `\Gene\Model` 并使用 `$this->db` 链式调用

继承：`\Gene\Controller`、`\Gene\Service`、`\Gene\Orm\Model`（或手写 SQL 时 `\Gene\Model`）、`\Gene\Hook`。

## 控制器模板

```php
namespace Controllers\Admin;

use Services\Admin\User as UserService;

class User extends \Gene\Controller
{
    public function save()
    {
        $data = $this->request->input(); // GET→POST→JSON；纯表单可用 post()
        $this->validate->init($data)
            ->name('user_name')->required()->msg('用户名不能为空')
            ->valid() || return $this->error($this->validate->error());

        $result = UserService::getInstance()->save($data);
        return $this->data($result['data'] ?? [], $result['count'] ?? -1, $result['msg'] ?? 'ok');
    }
}
```

- 取参优先 **`$this->request->input()`**（GET→POST→JSON 深度合并，与 `json()` 共享解析缓存）；仅表单用 `get/post/request()`。禁止直接读 `php://input`
- 响应：`success()` / `error()` 返回数组；需直接输出时用 `json()` 或路由 `after` 钩子里的 `\Gene\Response::json()`。JSON API **禁止** `echo` + `exit`
- 默认使用 `\Gene\Log`（自动带 `request_id`）、`Validate`、`Monitor`、`Memory`（单 worker）/ `Redis::rateLimit`（多 worker）

出站 HTTP 用 `\Gene\Http::request()` / `\Gene\Http::multi()`（FPM=curl / curl_multi；Swoole 单请求=协程客户端，`multi` 在 Native CURL hook 下走 curl_multi），不要裸 `curl_exec`。同进程互调用 `\Gene\Invoke::local` / `\Gene\Rest::call`，不要 `Request::init` 覆盖入站袋。请求级 KV 用 `\Gene\Context`，不要用静态变量。HMAC/随机 ID/AES-GCM 用 `\Gene\Crypto`。

推荐：入口启用扩展级 request-id；路由用**组级 `through()`** 挂已注册命名 Hook。

```php
$app->requestId(['header' => 'X-Request-Id', 'bytes' => 8, 'trust' => true, 'max_length' => 128]);

$router->hook('cors', 'Hooks\Cors@handle')           // OPTIONS 短路；Origin 白名单，禁止反射
    ->hook('adminAuth', 'Hooks\AdminAuth@handle')
    ->group('/admin')->through(['cors', 'adminAuth']);
```

### 入口安全策略链（推荐收口到一个共用处）

6.2.7+ 起框架内置派发前策略，在 `$app->run()` 前链式配置一次即可（FPM/Swoole 各入口共用同一闭包），**不要再手写 PHP 中间件重造**：

```php
$app->trustProxies(['proxies' => '127.0.0.1/32', 'proto' => true]) // 先声明，Request::ip/isInternal/isSecure 才可信
    ->requestId([...])
    ->webscan(['white_dir' => ['admin']])                          // 数组形式；mode='log' 灰度
    ->secureHeaders()                                              // nosniff/frame/referrer/CSP，缺省去 X-Powered-By
    ->restGuard(['internal' => true])                              // /rest/* 内网门禁（或 secret 签名）
    ->csrf(['session' => 'adminsession', 'scopes' => ['/admin/*' => ['token' => true]]])
    ->readonly(['/admin' => ['user' => ['lists'], '*' => []]])     // 动态路由 GET 只读白名单
    ->throttle(['store' => 'redis', 'rules' => ['/admin/login.action' => ['limit' => 10, 'window' => 60, 'methods' => ['POST']]]]);
```

配套类：`Gene\Csrf`（令牌）、`Gene\Ip`（CIDR）、`Gene\Password`（哈希+旧格式迁移）、`Gene\Throttle`（失败计数）、`Monitor::security()`（INI 自检）、`Response::sealedCookie/cspNonce`；路径规则均按去语言前缀后匹配。详见 reference.md 各节。

中止派发用 `return false`、`Hook::abort()` 或 `Hook::respond($payload)`；`Response::isEnded()` 可查询是否已结束。不要再新增 PHP `Hooks\RequestId`（demo 旧钩子仅兼容）。

## 路由（`config/router.ini.php`）

```php
/** @var \Gene\Router $router */
$router->clear()
    ->lang('zh,en')   // 必须在 group/route 之前
    ->hook('cors', 'Hooks\Cors@handle')
    ->hook('adminAuth', 'Hooks\AdminAuth@handle')
    ->hook('after', 'Hooks\AfterHook@handle')
    ->get('/admin.html', 'Controllers\Admin\Index@run', '@clearAfter')
    ->group('/:c')
        ->through(['cors', 'adminAuth'])
        ->get('/:a.html', 'Controllers\Admin\:c@:a', '@clearAfter')
    ->group()
    ->error(404, function () { echo '404'; });
```

| 后缀/钩子 | 含义 |
|-----------|------|
| `through(['name', ...])` | 组级追加已注册命名 Hook；嵌套组继承，任一中止则停止整条链 |
| `withoutHooks()` | 清除当前组继承的命名 Hook |
| `withoutBefore()` / `withoutAfter()` | 关闭当前组全局 before/after |
| `@clearAfter` | 输出后清缓冲（可与 `through` 并用） |
| `@clearBefore` / `@clearAll` / `@` | 输出前清 / 不输出仅清 / 仅挂钩子 |
| handler | `"Controllers\Xxx@action"` 或 `"Hooks\Xxx@handle"` |

认证钩子返回 **`false`** 或调用 `abort()`/`respond()` 中止请求。旧 route 字符串 `'adminAuth@clearAfter'` 继续兼容。

## 配置注入（`config/config.ini.*.php`）

```php
$config->set('db', [
    'class'    => '\Gene\Db\Mysql',
    'params'   => [[ 'dsn' => '...', 'username' => '...', 'password' => '...' ]],
    'instance' => true,   // 请求内按类名单例；FPM/Swoole 均可
]);
$config->set('redis', [
    'class'    => '\Gene\Cache\Redis',
    'params'   => [[ 'host' => '127.0.0.1', 'port' => 6379 ]],
    'instance' => true,
]);
```

`instance` 语义（两者均为**请求级**，请求结束随 `di_regs` 销毁，不跨请求复用）：

- `false` — 请求内按 name 单例：同 name 复用，同 class 不同 name 各自新建
- `true` — 请求内按类名单例：同 class 不同 name 共享实例

常用组件名：`view`、`request`、`response`、`validate`、`session` / `websession` / `adminsession`、`db`、`memcache`、`redis`、`cache`、`memory`、`language`。

控制器/Service/Hook 内通过 **`$this->组件名`** 访问（由 DI 注入）。

## Session

`\Gene\Session` 为**实例方法**；配置 `driver` 指向已注册的 redis/memcache 组件名。

```php
$user = $this->session->get('admin');       // 支持点号路径 user.id
$this->session->set('admin', $data);
$this->session->destroy();
```

## 版本化缓存（Service 层）

读：`$this->cache->cachedVersion([$callable, $method], $args, $version, $ttl);`  
写：`$this->cache->updateVersion($version);` **在事务提交之后**调用（事务中 bump 版本，rollBack 后缓存已失效）。

多表写入用回调事务（PDO 不支持嵌套 begin；内层只跑回调）：

```php
$id = $this->db->transaction(function () use ($data) {
    $id = User::create($data);
    Role::create(['user_id' => $id]);
    return $id;
});
$this->cache->updateVersion(['db.sys_user' => null, 'db.sys_role' => null]);
```

同一连接上也可 `User::transaction($fn)`（走该模型 `$connection`）。

版本键约定：

- 表级：`'db.表名' => null`
- 字段级：`'db.表名.字段' => $value`
- 批量：`'db.表名.id' => [$id1, $id2]`
- 跨表：同一 `$version` 数组放入多张表相关键

## 入口

**FPM / CLI**

```php
define('APP_ROOT', dirname(__DIR__) . '/application');
define('CONF_DIR', dirname(__DIR__) . '/config');

\Gene\Application::getInstance()
    ->autoload(APP_ROOT)
    ->load('router.ini.php', CONF_DIR)
    ->load('config.ini.php', CONF_DIR)
    ->setMode(1, 1)
    ->requestId(['header' => 'X-Request-Id', 'bytes' => 8, 'trust' => true, 'max_length' => 128])
    ->run();                    // FPM：自动读 $_SERVER
// CLI：->run('get', $argv[1] ?? '/');
```

**Swoole**：见 [swoole.md](swoole.md)（连接池、`waitWorkerReady`、`cleanup`、禁止 `PDO::ATTR_PERSISTENT`）。

## 视图

```php
$this->view->assign('list', $list);
$this->display('admin/user/run', 'admin/parent');  // 子视图 + layout；模板用裸 $list
$this->display('web/page');                       // 无 layout
```

Layout 内嵌子视图：`$this->view->contains()`。

## ORM 复合查询（6.2）

等值列 JOIN 可用 `join()`；**带常量/绑定值的 ON 必须用 `joinOn()`**。JOIN/GROUP/UNION 的分页用 `paginateResult()`；行级原子加减用 `increment()`/`decrement()`（必须有有效 WHERE）。

```php
User::query()
    ->joinOn('flags f', [
        ['left' => 'f.user_id', 'op' => '=', 'column' => 'u.id'],
        ['left' => 'f.enabled', 'op' => '=', 'value' => 1],
    ], 'LEFT')
    ->where(['u.status' => 1])
    ->paginateResult($offset, $limit);
```

出站 HTTP 的 querystring / 表单用 `\Gene\Http::request()` 的 `query` / `form` 选项，不要手拼 URL。键是否存在用 `Context::has()`（区别于值为 `null`）。

## AI 行为准则

1. **先搜现有代码**再写新逻辑，保持命名与目录风格一致
2. **不编造** Gene 类方法；不确定时查 [reference.md](reference.md)
3. 外部输入必须经 **Validate**；权限接口加钩子或 Service 内校验
4. Swoole 场景必读 [swoole.md](swoole.md)。`workerReady()` 冻结的是路由/配置表；`Memory::set/del/incr/rateLimit/lock` 写入业务分区，请求期可用。`ttl=0` 活到进程退出，多 worker 不共享，值不能是对象或资源
5. 改动范围最小化，不重构无关模块

## 延伸阅读

| 文档 | 内容 |
|------|------|
| [reference.md](reference.md) | 全量 API 签名 |
| [swoole.md](swoole.md) | Swoole、Pool、RedisPool、生命周期 |
| [../../AGENTS.md](../../AGENTS.md) | 仓库级 AI 协作约定 |
