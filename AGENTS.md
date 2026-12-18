# Gene 扩展协作指南

本文记录仓库导航、常用构建/验证命令，以及修改代码时必须保持的行为约定。各子系统的详细用法以对应目录的 `README.md` 为准。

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
| `gene-ai-helper/` | AI 协作规则与 skill |
| `gene-ide-helper/` | IDE stub |

## 构建

### macOS（phpize）

#### 前置依赖

- Xcode Command Line Tools：`xcode-select --install`
- PHP 8.0+，且 `php`、`phpize`、`php-config` 必须来自同一安装
- `autoconf` 和 `pkg-config`

Homebrew 示例（Apple Silicon / Intel 通用）：

```bash
brew install php@8.1 autoconf pkg-config
export PATH="$(brew --prefix php@8.1)/bin:$PATH"
```

#### 一键构建

在仓库根目录执行：

```bash
chmod +x tools/mac_build.sh
tools/mac_build.sh
```

脚本依次执行 `phpize`、`./configure --enable-gene=shared --with-php-config=...` 和 `make`，不运行 Swoole 验收。可用选项：

- `--install`：执行 `sudo make install`
- `--test`：额外运行 TestRunner
- `--clean`：清理后构建
- `--php /path/to/php`：指定 PHP

成功标准：生成 `src/modules/gene.so`，且 `php --ri gene` 可加载扩展。

#### 手动构建

```bash
cd src
phpize
./configure --enable-gene=shared --with-php-config="$(command -v php-config)"
make -j"$(sysctl -n hw.ncpu)"
```

#### 免安装验证

```bash
GENE_SO="$(pwd)/src/modules/gene.so"
PHP="$(brew --prefix php@8.1)/bin/php"
"$PHP" -n -d "extension=$GENE_SO" --ri gene
```

#### 常见问题

| 现象 | 处理 |
|------|------|
| `phpize: command not found` | 将 `$(brew --prefix php@8.1)/bin` 加入 `PATH` |
| `Cannot find autoconf` | 执行 `brew install autoconf` |
| 扩展加载架构不匹配 | 确认 `file "$(command -v php)"` 与 `file src/modules/gene.so` 同为 `arm64` 或 `x86_64` |

### Windows（本机环境）

以下环境已于 2026-09-23 验证：

| 项目 | 路径/配置 |
|------|-----------|
| PHP SDK | `F:\php-sdk-2.8.4`（2.4.0 起改用 `Get-CimInstance` 探测架构，不依赖 `wmic`）；旧版已移至 `F:\php-sdk-2.3.0.bak` 停用 |
| PHP 源码树 | `F:\php_src\php-8.1.30-src`（PHP 8.1 NTS x64，VS2019/vs16） |
| Gene 源码 | `F:\php_src\php-8.1.30-src\ext\gene` 是指向本仓库 `src/` 的 Junction |
| 构建产物 | `F:\php_src\php-8.1.30-src\x64\Release\php_gene.dll` |
| 部署目录 | `D:\wampServer-php8.1_x64_nts\php_ext\php_gene.dll` |

若 `F:\php-sdk-2.8.4` 不存在，先用 `Get-ChildItem F:\ -Directory -Filter "php-sdk*"` 确认实际 SDK 版本。各版本的 `phpsdk-vs16-x64.bat` 用法相同。

`config.nice.bat` 已包含 `--enable-gene=shared`。创建任务文件，例如 `task.bat`：

```bat
cd /d F:\php_src\php-8.1.30-src
call config.nice.bat
nmake php_gene.dll
```

再通过 x64 SDK 环境执行：

```bat
F:\php-sdk-2.8.4\phpsdk-vs16-x64.bat -t task.bat
```

#### Windows 构建注意事项

- 遇到 `Unsupported OS arch` 或 `'wmic' 不是内部或外部命令`：仅 php-sdk ≤2.3.0 用 `wmic` 探测架构，Windows 11 25H2 起已移除 `wmic`。≥2.4.0（本机为 2.8.4）无此问题；若使用旧版，调用 SDK 前设置 `PHP_SDK_OS_ARCH_NUM=9`（9 表示 x64）。
- Makefile 必须在 x64 环境生成：`BUILD_DIR=x64\Release`，且不得包含 `_USE_32BIT_TIME_T`。若曾在 x86 环境重新 configure，须在 `phpsdk-vs16-x64` 环境重跑 `config.nice.bat`。
- Windows SDK 10.0.26100.0 的 `corecrt.h` 会对 x64 构建中出现的 `_USE_32BIT_TIME_T` 报 `#error`。
- nmake 的 .dep 不跟踪 `ext/gene` 内部头文件依赖：`src/gene.h`（`zend_gene_globals` 布局）等头文件变更后，旧 .obj 不会自动重编，新旧对象混链会导致全局结构体字段错位（典型症状：路由派发报 `Gene Unknown Router Cache`，`cache_layer_memory_write_depth` 读出垃圾值）。`task_build_x64/x86.bat` 已在 nmake 前删除 `ext\gene\*.obj`，手动增量编译时若改了公共头文件，须先删 `x64\Release\ext\gene\*.obj`（x86 为 `Release\ext\gene\*.obj`）。
- Windwos下需要保持src/*.c,*.h 为 UTF-8 with BOM编码，不然会出现warnings。
- 部署前确认 WampServer 的 httpd/php-cgi 未锁定旧 DLL，再执行覆盖。

#### PHP 8.6 构建环境（2026-12-03 验证）

| 项目 | 路径/配置 |
|------|-----------|
| PHP 源码树 | `F:\php_src\php-8.6.0-src`（NTS x64），`ext\gene` 同样是指向 `src/` 的 Junction |
| 构建产物 | `x64\Release\` 下 `php.exe`/`php-cgi.exe`/`php_gene.dll`/`php_pdo_sqlite.dll` |
| configure | `--disable-all --enable-cli --enable-cgi --disable-zts --enable-ctype --enable-pdo --with-pdo-sqlite=shared --enable-gene=shared` |
| sqlite 依赖 | `F:\php_src\deps\`（configure 探测 `..\deps`）：`lib\libsqlite3_a.lib` 为 sqlite amalgamation 3.54.1 本机 vs17 静态编译（`/MD /DSQLITE_ENABLE_COLUMN_METADATA`），头文件在 `include\` |

- **工具链警示**：php.net 官方 8.6 二进制全部为 **vs18**（Visual Studio 2026）。PHP 模块构建 ID 含编译器标识且严格匹配——本机 vs17（VS2022）产物**不能**加载进官方 vs18 二进制，反之亦然。本机验证用自举 vs17 全套（php.exe + pdo_sqlite + gene 同工具链）完成；面向官方二进制的 Windows 发布构建必须安装 VS2026 并用 `phpsdk-vs18-x64.bat`（本机 `C:\Program Files\Microsoft Visual Studio\18` 目前只是空目录，VS2026 未安装）。
- 8.6 回归命令（全部使用树内产物，无需外部 PHP）：

```bat
set GENE_TEST_PHP_ARGS=-n -d extension=F:\php_src\php-8.6.0-src\x64\Release\php_pdo_sqlite.dll -d extension=F:\php_src\php-8.6.0-src\x64\Release\php_gene.dll
F:\php_src\php-8.6.0-src\x64\Release\php.exe %GENE_TEST_PHP_ARGS% test\TestRunner.php
```

#### 全版本批量构建环境（2026-12-07 验证）

| 项目 | 路径/配置 |
|------|-----------|
| PHP 源码树 | `F:\php_src\php-8.1.30-src` / `php-8.2.36-src` / `php-8.3.37-src` / `php-8.4.28-src` / `php-8.5.13-src` / `php-8.6.0-src`；各树 `ext\gene` 均是指向本仓库 `src/` 的 Junction（8.2-8.5 的 Junction 于 2026-12-07 重建，此前被清理） |
| configure | 各树一致：`--disable-all --enable-cli --disable-zts --enable-pdo --enable-gene=shared`；x86 构建用同参在 x86 环境重 configure（对象落 `Release\`，与 `x64\Release\` 互不覆盖，但同一树两架构必须串行——顶层 Makefile 共享） |
| 产物 | 各树 `x64\Release\`（x86 为 `Release\`）下 `php_gene.dll`（x64 ~950-990KB / x86 ~730-760KB）+ `php.exe`/`php8.dll`（冒烟自测用） |
| 构建编排 | `F:\php_src\build_x64_<ver>.bat` / `build_x86_<ver>.bat`（vcvarsall→phpsdk_setvars→buildconf→configure→清 gene obj→nmake 全流程）；日志 `F:\php_src\build-<ver>-<arch>.log`；六树可并行（i9-13900H 20T/32G，单树全量约 4-5 分钟） |
| 冒烟脚本 | `F:\php_src\gene_smoke.php`（类注册 + Memory 往返） |

- **本机工具链现状（2026-12-15）**：`phpsdk-vs16-x64/x86.bat`、`phpsdk-vs17-x64/x86.bat` 启动器实测可用——VS2019 在 `D:\vs2019\ide`（MSVC 14.29，vs16），VS2022 在 `D:\vs2022\BuildTools`（MSVC 14.44.35207，vs17；2026-12-15 经 `vs_BuildTools.exe --installPath D:\vs2022\BuildTools --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended` 重装，安装前须先停 `VSStandardCollectorService150` 服务）。Windows SDK 10.0.26100.0 在 `D:\Windows Kits\10`。VS2026 仍未安装。`php-8.1.30-src` 源码树当前不存在，批量矩阵实际覆盖 8.2-8.6。
- **工具链路径修正（2026-12-18）**：vs16/vs17 实际可用安装位于 `C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools`（MSVC 14.29.30133）与 `C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools`（MSVC 14.44.35207），即 `build_x64/x86_<ver>.bat` 硬编码的 vcvarsall 路径，`D:\vs2019`/`D:\vs2022` 已不存在。`php-8.1.30-src` 源码树已恢复，批量矩阵覆盖 8.1-8.6 全六树，当日 12 个产物（6 版本 × x64/x86）全部构建并冒烟通过。`build_x86_8.6.0.bat` 于当日补齐（此前缺失，x86 8.6 只能手工构建）；`build_chain.bat <ver>` 串联同树 x64→x86 串行构建，六树可并行执行该脚本。
- **当前部署目标（2026-12-18）**：`F:\wamp\wampServer-php8.1_x64_nts\php_ext\php_gene.dll`（PHP 8.1.34 vs16）、`F:\wamp\wampServer-php8.2_x64_nts\php_ext\php_gene.dll`（PHP 8.2.35 vs16）、`D:\wampServer-php8.2_x64_nts\php_ext\php_gene.dll`（PATH 环境，PHP 8.2.35）；早期文档中的 `D:\wampServer-php8.1_x64_nts` 已不存在。`F:\wamp\wampServer-php7.4_x64_nts` 无对应构建树，php_gene.dll 仍为 5.x 时代旧产物，不在批量矩阵覆盖范围。
- **按版本选工具链（2026-12-07 起）**：8.1/8.2/8.3 → vs16（匹配官方 vs16 二进制，已用 wampServer PHP 8.1.34/8.2.35 验证可加载）；8.4/8.5/8.6 → vs17——8.4/8.5 与官方 vs17 二进制 ABI 匹配；8.6 官方为 vs18 仍不可用，vs17 产物仅供同工具链自举。注意 2026-12-06 那轮发布的 8.4-8.6 dll 全是 vs16 编译、与官方二进制均不匹配，本轮已修正为 vs17。
- **ABI 影响**：模块 build ID 含编译器标识且 `strcmp` 严格匹配（`ext/standard/dl.c`）。vs16 产物可直接加载进官方 vs16 二进制；对更高工具链的官方二进制则拒载，需搭配同工具链自举 php.exe（树内已带）或安装对应 VS 重编。
- **config.nice.bat 自重写陷阱**：configure.js 每次运行都会就地重写 config.nice.bat；若手写内容的版本作为入口被 `call`，cmd 按旧字节偏移续读会执行乱码命令（典型报错 `'e-pdo" "--enable-gene' is not recognized`）。只有内容已是规范化复现脚本时自调用才无害——fresh 树首次 configure 必须直调 `configure.bat`，`build_x64_<ver>.bat` 已按此处理。
- **最小化构建的回归注意**：`--disable-all` 关闭了 ctype，而 `RouterTest::testRequestIdPolicy` 用 `ctype_xdigit()`——树内 php.exe 直跑 TestRunner 会在该处 fatal 截断（非 gene 缺陷）。完整回归请用 wampServer PHP（ctype/pdo_sqlite/openssl 齐全）+ `-d extension=<新dll>`；OrmTest/DemoLoadTest 的 sqlite 用例在无 pdo_sqlite 时报 `could not find driver`，属环境缺失。

## 验证与测试

| 范围 | 入口 |
|------|------|
| 回归测试、单文件测试、免部署参数 | `test/README.md` |
| FPM/Swoole 验收及发布准入 | `tools/acceptance/README.md` |
| 审计结论一键复现 | `audit/repro/`，索引约定见 `audit/README.md` |

旧 DLL 被占用时，可直接加载新产物进行免部署验证：

```bat
D:\wampServer-php8.1_x64_nts\bin\php.exe -n -d extension_dir=D:\wampServer-php8.1_x64_nts\php_ext -d extension=pdo_sqlite -d extension=F:\php_src\php-8.1.30-src\x64\Release\php_gene.dll <script.php>
```

## 行为约定

修改相关模块时，必须保持以下语义，并补充对应回归测试。

### Cache / Worker

- `gene.cache_reserve <= gene.cache_max_items` 是矛盾配置。`workerReady()` 会将有效 reserve 向上修正为 `max_items + max(64, max_items/4)`；该修正只增加内存占用，不改变淘汰语义，并仅记录一次 warning，提示修正 `php.ini`。
- Swoole 模式下，上述诊断通过 `gene_log_diag()` 仅写入 `error_log`，不得触发用户错误处理器，以免 workerStart 中的异常导致 worker 无限重启。
- `workerReady()` 是幂等的一次性引导钩子。`worker_ready` 标记命中后直接返回：不得重复写日志，也不得在 freeze 后扩容 bucket 数组；扩容会移动 `arData`，导致读者持有的裸指针悬垂。

### Database

- Mysql、Sqlite、Pgsql、Mssql 驱动的 `insert()` 等写方法采用惰性执行：下一次读取 `lastId()`、`affectedRows()`、`row()`、`all()` 等结果时才真正执行；重复读取会重复执行。
- `history()` 返回快照。返回后引擎可以继续记录新语句，但不得修改调用方已取得的数组。
- `orderBy($col, $dir, $allow)`（四驱动与 `Orm\Query`）是用户排序字段的唯一入口：列须命中 `$allow`（列表或别名=>列映射），无 `$allow` 时须为纯标识符/点路径，方向仅 ASC/DESC，否则抛 `ValueError`；构造由 `gene_db_order_by_build()` 共用。
- `sql()` 在 `gene.run_environment=0` 时，若片段含单引号字面量且无绑定值，经 `gene_log_diag()` 仅写日志提示（不触发用户错误处理器、不改语句）。
- 直连 `Gene\Db\Mysql` 与 Pool 一致默认 `ATTR_EMULATE_PREPARES=false`（用户 `options[20]` 显式值优先）；DSN 缺 `charset=` 时进程内仅记录一次诊断。

### ORM

- `fill()` 收到非空主键时，将模型视为已持久化（`exists=1`）。自然主键或 UUID 表插入时，应使用 `fill($data, false)`、`setExists(false)` 或 `Model::create()`；也可在类上声明 `protected static $incrementing = false;`，此时 `fill()` 恒按新行处理（`find($id, true)` 水合不受影响，但 `(new M)->fill(M::find($id))->save()` 会走 INSERT，应改用 `find($id, true)`）。
- `find($id, true)` 返回模型实例。hydrate 只调用 public 且无必填参数的构造函数；跳过 private/protected 构造函数。
- hydrate 模型执行 `save()` 命中 0 行时发出 `E_NOTICE`，不得静默丢失。
- `create()` / `save()` 的 payload 自带主键时原样返回该主键；否则返回 `lastId()`，其中数字字符串归一为 int。
- `versionKeys`（版本键 => 行内列名）的失效是行级的：写入前按主键或同一 where 预读受影响行，映射列发生变更时同时失效新旧值；payload 未包含的映射列按其当前行值失效。非主键 `updateBy`/批量删除的预读受 `$versionScanLimit`（默认 1000）限制，超限告警并跳过失效而非部分失效；预读 SELECT 与 UPDATE 在事务外非原子，需要严格失效时应放进 `transaction()` 内执行。事务内 bump 按 PDO 连接分桶，仅在本连接 commit 后冲刷、rollback 丢弃（回归：`OrmTest::testVersionKeysPerConnection`）。模型静态属性（`$table`/`$fields`/`$versionKeys`/`$versionScanLimit` 等）在 C 层父类中无类型声明，子类不得加 PHP 类型，应使用 PHPDoc。
- `Model::page($where, $page, $perPage, $order = null)` 内部派发到被调类的 `paginate($where, $offset, $limit, $order)`，子类覆盖生效；`$order` 可传 `null`。`flip($id, $field, $values = [0, 1])` 单条 UPDATE 翻转，整型值内联为整数字面量、布尔按驱动输出 `TRUE/FALSE` 或 `1/0`，字符串走绑定。
- `where()/in()/having()` 的字符串片段若以 `and`/`or` 连接词开头（老版 Db 契约写法，如 `in(' and x in(?)', $ids)`，`demo` 中 `Group::delAll` 同款），`Query` 回放层会剥掉该连接词，再按 `where_started` 重发 ` AND ` 或 ` OR `（`or` 保留原语义）；仅含连接词的片段连同其 bind 一并丢弃。连接词仅在后随空白或 `(` 时识别，`android_id`/`or_id` 等列名不受影响。直连 `Db::where()/Db::in()` 不做剥离，保持 v1 verbatim 语义。

### DI / View

- `Gene\Di` 注册表存于 `ctx->di_regs`，作用域为请求/协程。Swoole 的 workerStart 回调运行在独立协程，其中的 `Di::set` 对 onRequest 协程不可见。
- worker 级共享服务应通过 `Config` 的 `class` / `params` 定义并惰性实例化（`gene_di_get` 的 config 缓存回落），或在 onRequest 内注册。
- 视图变量与 DI 是两套存储：`assign()` 写入的变量在模板中通过裸 `$name` 访问（extract 到符号表）；`View::__get/__isset` 先经 `gene_di_get_class` 解析 DI 组件，未命中时回落读取当前作用域的 assign 变量（DI 优先）。模板中的 `$this` 绑定控制器，不走该回落。
- 模板转义：`{$v}`、`{$a.b}`、`{$a.b.c}` 编译为 `\Gene\View::e()`（ENT_QUOTES|ENT_SUBSTITUTE，UTF-8，null/false/array 输出空串）；`{!! expr !!}` 原样；`{:expr}` 仅在 `gene.view_autoescape=1` 时转义。替换表依赖 PHP_INI_SYSTEM 配置，进程内恒定。已编译缓存只在模板 mtime 变化时重编，升级后需清空 `Cache/Views` 或执行 `View::compileAll()`。
- `Response::alert()/redirectJs()` 文本与 URL 经 `gene_view_js()` JSON 编码输出（`</script>` 不可逃逸），URL 协议白名单外改为 `/`；`gene.redirect_hosts` 非空时三者与 `redirect()` 共用主机白名单（`gene_response_redirect_target`）。回归：`ViewEscapeTest.php`。

### Router / Validate

- `Router->error()` / `hook()` 的事件名接受整数等标量。`->error(404, ...)` 注册为 `error:404`；非标量回落为空事件名 `error:`。`hook(503, ...)`、`runError('404')` 语义相同。
- `through()` 组钩子在路由注册时即时组合为 `__group_*` 链，所有被引用的 `hook()` 必须先于该 through 组注册——事件表缺失或未注册名会抛 `ValueError: named hook 'x' is not registered`（旧行为是静默丢弃，等于认证旁路）。回归：`RouterTest::testGroupHookOrdering`。
- `Validate::name($f)` 同时写入 KEY 和 FIELD，因此 `name('x')->rule_email()` 等 `rule_*` 直调必须可用并返回真实校验结果。FIELD 在 `valid()` / `groupValid()` 中仍按逗号拆分并逐字段覆盖。
- `rule_int` 仅接受 `IS_LONG`；数字字符串应使用 `digit` 校验。

### Request

- `Request::header()` 的 HEADER bag（`request_attr` 索引 `GENE_REQUEST_ATTR_HEADER=7`）：`init()`/`initSwoole()` 显式注入优先；未注入时惰性从 server bag（或真实 `$_SERVER`）物化——`HTTP_*` 去前缀、`_`→`-`、小写（与 Swoole/PSR 同形），`CONTENT_TYPE`/`CONTENT_LENGTH` 一并映射。物化结果为请求级快照，后续改写 `$_SERVER` 不回灌。CLI 下 userland 写 `$_SERVER` 会触发数组分离、C 层仍见旧数组，回归须用 `init()` 注入 server bag 或预置环境变量（回归：`RequestHeaderTest.php`）。
- `Request::server()` FPM/Swoole 同形（`GENE_REQUEST_ATTR_SERVER_VIEW=9`）：注入式请求按名查 `HTTP_FOO`/`CONTENT_*` miss 时回落 header 袋（`HTTP_X`→`x`，`CONTENT_TYPE`→`content-type`）；无参整袋读返回惰性视图——CGI 键大写 + header 折叠 `HTTP_*`/`CONTENT_*`，re-init 失效重建。FPM 未走 `init()` 的请求依旧直通 `$_SERVER`。**`$_SERVER` 超全局在 Swoole 下不做镜像写回**（worker 内跨请求泄漏风险），跨运行时的统一读法只有 `Request::server()/header()`，不要直读 `$_SERVER['HTTP_*']`。回归：`SwooleEntryTest::testInitSwooleBags/testInitSwooleReinit`。

### Security policy / IP

- `Request::isInternal()`（无参）与 `restGuard(['internal'=>true])` 共用 `gene_request_ip_is_internal()`：直连对端不是 `trustProxies` 可信代理时只看 TCP 对端（XFF 永不采信）；对端是可信代理时改判解析后的客户端 IP——同机反代下对端恒为 127.0.0.1，按对端判断会让公网请求全部通过。
- `requestId(['trust'=>true])`：已配置 `trustProxies` 时仅采信可信对端传入的 ID，直连客户端的值被替换为随机 ID；未配置可信代理表时保持旧行为。
- `Application::webscan()` 第 9 个参数为 `fail_closed`（默认 1），配置数组索引 7；派发路径直接调用 `gene_webscan_scan()`，不再每请求实例化 `Gene\Webscan`。`Webscan::check()` 与派发路径共用同一扫描核心。
- 回归：`SecurityPolicyTest.php`（派发级 restGuard/requestId/webscan），`SecurityTest.php`。

### Memory / Session

- `Gene\Memory` 提供 `delete`，`del` 是其别名。它满足 Session 存储句柄的 `get` / `set` / `delete` 契约，可作为 `session.driver` 的零依赖本地实现。

### Demo / Acceptance

- 设置 `GENE_DEMO_LOCAL=1` 后，`config.ini.php` 将数据库切换为 `demo/database/gene_demo.db`（由 `demo/database/init_sqlite.php` 幂等初始化），并将 session driver 和 cache hook 切换为 `localStore`。
- `Ext\LocalStore` 封装 `Gene\Memory`：数组 key 使用 `mget`，并补充 `delete` 别名；Swoole 入口仅创建 `dbPool`。
- `linux_swoole_verify.sh --demo` 使用该模式验证 `/healthz`、`/metrics` 和 wrk；web 阶段固定运行仓库内 `demo/`，不依赖外部应用。profile 说明见 `tools/acceptance/README.md`。

### Application::load / Pool / Log 资源

- `load_file()` 仅在导入成功后提交 mtime；失败按 mtime 变化或 5s 节流重试，warning 每个失败 mtime 一次。`cache_easy` 节点不得以裸指针带出缓存锁，走 `file_cache_easy_*` 按键重查 API；表上限 4096（回归：`ConfigLoadTest.php`）。
- 连接池巡检（`recycleIdle`/`healthCheck`）使用底部游标遍历，不得改回 pop-check-push 栈顶（会重复探活同一连接）。
- `Pool`/`RedisPool` 的 `maxOverflow`：默认 `-1` 表示等待超时后溢出建连不设上限（旧语义）；设为 `>=0` 时先原子预占，再检查是否超过 `max+maxOverflow`，超出返回 `null` 并发出 `E_WARNING`（判断写成 `reserved - max > maxOverflow`，避免有符号溢出）。显式设置上限后，`gene_pool_get_pdo` / `gene_redis_pool_get` 借用失败会抛异常，不得回退到直连（否则会绕过上限）。
- 有界扫描必须用 `gene_ht_slot()` 原始槽位游标，预算计入已删除槽；不要用 `HashPosition` API，因为它会在单次调用内跳过任意长的连续墓碑。
- Memory TTL 扫描：每轮最多访问 256 个槽、删除 64 项，各分区游标续扫；正 TTL `set`、`rateLimit`/`lock` 新键共用扫描计数；时间驱动回收每秒最多一轮：FPM 在 RSHUTDOWN 回收两区；Swoole 在新协程 ctx 分配时只回收业务区，路由区冻结后无锁读取，不得清扫。回归：`LifecycleTest::testMemoryRateLimitTtlReclaim`。
- `co_contexts` 每次新分配 ctx 时增量探测：最多访问 16 个槽、做 4 次存活探测（packed 表由 `gene_ht_slot` 处理）；`waitWorkerReady` 在协程内用 `Coroutine::sleep` 加单调时钟、指数退避等待，非协程上下文不阻塞。
- `log_keep_open` 句柄表持有请求级 stream，须在 RSHUTDOWN 销毁；上限 64。