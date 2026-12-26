---
inclusion: fileMatch
fileMatchPattern: ["src/di/**/*", "src/http/**/*", "src/mvc/**/*", "src/router/**/*", "test/DiTest.php", "test/HttpTest.php", "test/MvcTest.php", "test/RequestHeaderTest.php", "test/RouterTest.php", "test/SecurityPolicyTest.php", "test/SecurityTest.php", "test/SwooleEntryTest.php", "test/ViewEscapeTest.php", "test/WebscanTest.php"]
---

# DI / View / Router / Request / Security 行为约定

修改相关模块时必须保持以下语义，并补充对应回归测试。

## DI / View

- `Gene\Di` 注册表存于 `ctx->di_regs`，作用域为请求/协程。Swoole 的 workerStart 回调运行在独立协程，其中的 `Di::set` 对 onRequest 协程不可见。
- worker 级共享服务应通过 `Config` 的 `class` / `params` 定义并惰性实例化（`gene_di_get` 的 config 缓存回落），或在 onRequest 内注册。
- 视图变量与 DI 是两套存储：`assign()` 写入的变量在模板中通过裸 `$name` 访问（extract 到符号表）；`View::__get/__isset` 先经 `gene_di_get_class` 解析 DI 组件，未命中时回落读取当前作用域的 assign 变量（DI 优先）。模板中的 `$this` 绑定控制器，不走该回落。
- 模板转义：`{$v}`、`{$a.b}`、`{$a.b.c}` 编译为 `\Gene\View::e()`（ENT_QUOTES|ENT_SUBSTITUTE，UTF-8，null/false/array 输出空串）；`{!! expr !!}` 原样；`{:expr}` 仅在 `gene.view_autoescape=1` 时转义。替换表依赖 PHP_INI_SYSTEM 配置，进程内恒定。已编译缓存只在模板 mtime 变化时重编，升级后需清空 `Cache/Views` 或执行 `View::compileAll()`。
- `Response::alert()/redirectJs()` 文本与 URL 经 `gene_view_js()` JSON 编码输出（`</script>` 不可逃逸），URL 协议白名单外改为 `/`；`gene.redirect_hosts` 非空时三者与 `redirect()` 共用主机白名单（`gene_response_redirect_target`）。回归：`ViewEscapeTest.php`。

## Router / Validate

- `Router->error()` / `hook()` 的事件名接受整数等标量。`->error(404, ...)` 注册为 `error:404`；非标量回落为空事件名 `error:`。`hook(503, ...)`、`runError('404')` 语义相同。
- `through()` 组钩子在路由注册时即时组合为 `__group_*` 链，所有被引用的 `hook()` 必须先于该 through 组注册——事件表缺失或未注册名会抛 `ValueError: named hook 'x' is not registered`（旧行为是静默丢弃，等于认证旁路）。回归：`RouterTest::testGroupHookOrdering`。
- `Validate::name($f)` 同时写入 KEY 和 FIELD，因此 `name('x')->rule_email()` 等 `rule_*` 直调必须可用并返回真实校验结果。FIELD 在 `valid()` / `groupValid()` 中仍按逗号拆分并逐字段覆盖。
- `rule_int` 仅接受 `IS_LONG`；数字字符串应使用 `digit` 校验。

## Request

- `Request::header()` 的 HEADER bag（`request_attr` 索引 `GENE_REQUEST_ATTR_HEADER=7`）：`init()`/`initSwoole()` 显式注入优先；未注入时惰性从 server bag（或真实 `$_SERVER`）物化——`HTTP_*` 去前缀、`_`→`-`、小写（与 Swoole/PSR 同形），`CONTENT_TYPE`/`CONTENT_LENGTH` 一并映射。物化结果为请求级快照，后续改写 `$_SERVER` 不回灌。CLI 下 userland 写 `$_SERVER` 会触发数组分离、C 层仍见旧数组，回归须用 `init()` 注入 server bag 或预置环境变量（回归：`RequestHeaderTest.php`）。
- `Request::server()` FPM/Swoole 同形（`GENE_REQUEST_ATTR_SERVER_VIEW=9`）：注入式请求按名查 `HTTP_FOO`/`CONTENT_*` miss 时回落 header 袋（`HTTP_X`→`x`，`CONTENT_TYPE`→`content-type`）；无参整袋读返回惰性视图——CGI 键大写 + header 折叠 `HTTP_*`/`CONTENT_*`，re-init 失效重建。FPM 未走 `init()` 的请求依旧直通 `$_SERVER`。**`$_SERVER` 超全局在 Swoole 下不做镜像写回**（worker 内跨请求泄漏风险），跨运行时的统一读法只有 `Request::server()/header()`，不要直读 `$_SERVER['HTTP_*']`。回归：`SwooleEntryTest::testInitSwooleBags/testInitSwooleReinit`。

## Security policy / IP

- `Request::isInternal()`（无参）与 `restGuard(['internal'=>true])` 共用 `gene_request_ip_is_internal()`：直连对端不是 `trustProxies` 可信代理时只看 TCP 对端（XFF 永不采信）；对端是可信代理时改判解析后的客户端 IP——同机反代下对端恒为 127.0.0.1，按对端判断会让公网请求全部通过。
- `requestId(['trust'=>true])`：已配置 `trustProxies` 时仅采信可信对端传入的 ID，直连客户端的值被替换为随机 ID；未配置可信代理表时保持旧行为。
- `Application::webscan()` 第 9 个参数为 `fail_closed`（默认 1），配置数组索引 7；派发路径直接调用 `gene_webscan_scan()`，不再每请求实例化 `Gene\Webscan`。`Webscan::check()` 与派发路径共用同一扫描核心。
- 回归：`SecurityPolicyTest.php`（派发级 restGuard/requestId/webscan），`SecurityTest.php`。
