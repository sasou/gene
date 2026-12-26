---
inclusion: auto
name: gene-build-windows
description: Build, compile, configure, deploy, or troubleshoot Gene on Windows, including PHP SDK, Visual Studio, nmake, PHP 8.1 through 8.6, WampServer, DLL ABI, or batch builds.
---

# Windows 构建环境

## 当前环境

- PHP SDK：`F:\php-sdk-2.8.4`（2.4.0 起改用 `Get-CimInstance` 探测架构，不依赖 `wmic`）；旧版已移至 `F:\php-sdk-2.3.0.bak` 停用。若 SDK 不存在，先用 `Get-ChildItem F:\ -Directory -Filter "php-sdk*"` 确认版本，各版本 `phpsdk-vs16-x64.bat` 用法相同。
- PHP 源码树：`F:\php_src\php-8.1.30-src` / `php-8.2.36-src` / `php-8.3.37-src` / `php-8.4.28-src` / `php-8.5.13-src` / `php-8.6.0-src`；各树 `ext\gene` 均指向本仓库 `src/` 的 Junction。
- 构建产物：各树 `x64\Release\` 下 `php_gene.dll`（x64 约 950-990KB）；x86 使用 `Release\`（约 730-760KB）。
- 当前部署目标：`F:\wamp\wampServer-php8.1_x64_nts\php_ext\php_gene.dll`（PHP 8.1.34 vs16）、`F:\wamp\wampServer-php8.2_x64_nts\php_ext\php_gene.dll`（PHP 8.2.35 vs16）、`D:\wampServer-php8.2_x64_nts\php_ext\php_gene.dll`（PATH 环境，PHP 8.2.35）。早期文档中的 `D:\wampServer-php8.1_x64_nts` 已不存在；`F:\wamp\wampServer-php7.4_x64_nts` 无对应构建树，不在批量矩阵覆盖范围。
- 工具链：8.1/8.2/8.3 使用 vs16；8.4/8.5/8.6 使用 vs17。8.6 官方为 vs18，本机 vs17 产物仅供同工具链自举，不能加载进官方 vs18 二进制。
- VS2019 BuildTools 位于 `C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools`（MSVC 14.29.30133），VS2022 BuildTools 位于 `C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools`（MSVC 14.44.35207）。`build_x64/x86_<ver>.bat` 硬编码这些 vcvarsall 路径；旧的 `D:\vs2019`/`D:\vs2022` 已不存在。
- Windows SDK 10.0.26100.0 位于 `D:\Windows Kits\10`。`phpsdk-vs16-x64/x86.bat`、`phpsdk-vs17-x64/x86.bat` 启动器可用；VS2026 尚未安装。

## 单次构建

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

## 批量构建

- configure：各树一致使用 `--disable-all --enable-cli --disable-zts --enable-pdo --enable-gene=shared`；x86 构建用同参在 x86 环境重 configure。对象落 `Release\`，与 `x64\Release\` 互不覆盖，但同一树两架构必须串行，因为顶层 Makefile 共享。
- 编排：`F:\php_src\build_x64_<ver>.bat` / `build_x86_<ver>.bat` 执行 vcvarsall → phpsdk_setvars → buildconf → configure → 清 gene obj → nmake 全流程；日志为 `F:\php_src\build-<ver>-<arch>.log`。`build_chain.bat <ver>` 串联同树 x64→x86，`build_x86_8.6.0.bat` 已补齐。六树可并行执行 chain。
- 冒烟：`F:\php_src\gene_smoke.php` 验证类注册与 Memory 往返。
- fresh 树首次 configure 必须直调 `configure.bat`，不要把手写内容版本作为入口 `call`：configure.js 每次运行都会就地重写 `config.nice.bat`，cmd 按旧字节偏移续读可能执行乱码命令。只有内容已是规范化复现脚本时自调用才无害。

## 构建注意事项

- `Unsupported OS arch` 或 `'wmic' 不是内部或外部命令`：仅 php-sdk ≤2.3.0 用 `wmic` 探测架构，Windows 11 25H2 起已移除。≥2.4.0（本机为 2.8.4）无此问题；若使用旧版，调用 SDK 前设置 `PHP_SDK_OS_ARCH_NUM=9`（9 表示 x64）。
- Makefile 必须在 x64 环境生成：`BUILD_DIR=x64\Release`，且不得包含 `_USE_32BIT_TIME_T`。若曾在 x86 环境重新 configure，须在 `phpsdk-vs16-x64` 环境重跑 `config.nice.bat`。Windows SDK 10.0.26100.0 的 `corecrt.h` 会对 x64 构建中的 `_USE_32BIT_TIME_T` 报 `#error`。
- nmake 的 .dep 不跟踪 `ext/gene` 内部头文件依赖：`src/gene.h`（`zend_gene_globals` 布局）等头文件变更后，旧 .obj 不会自动重编，新旧对象混链会导致全局结构体字段错位（典型症状：路由派发报 `Gene Unknown Router Cache`，`cache_layer_memory_write_depth` 读出垃圾值）。`task_build_x64/x86.bat` 已在 nmake 前删除 `ext\gene\*.obj`；手动增量编译时若改了公共头文件，须先删 `x64\Release\ext\gene\*.obj`（x86 为 `Release\ext\gene\*.obj`）。
- Windows 下保持 `src/*.c`、`src/*.h` 为 UTF-8 with BOM 编码，避免 warnings。
- 部署前确认 WampServer 的 httpd/php-cgi 未锁定旧 DLL，再执行覆盖。

## ABI 与工具链选择

- 按版本选工具链：8.1/8.2/8.3 → vs16（匹配官方 vs16 二进制，已用 wampServer PHP 8.1.34/8.2.35 验证可加载）；8.4/8.5/8.6 → vs17。8.4/8.5 与官方 vs17 二进制 ABI 匹配；8.6 官方为 vs18，需安装 VS2026 并用 `phpsdk-vs18-x64.bat` 才能面向官方二进制发布。
- 模块 build ID 含编译器标识且 `strcmp` 严格匹配（`ext/standard/dl.c`）。vs16 产物可直接加载进官方 vs16 二进制；对更高工具链的官方二进制则拒载，需搭配同工具链自举 php.exe（树内已带）或安装对应 VS 重编。
- 2026-12-06 那轮发布的 8.4-8.6 dll 全是 vs16 编译、与官方二进制均不匹配；当前矩阵已修正为 vs17。

## PHP 8.6 树内验证

- 8.6 源码树为 `F:\php_src\php-8.6.0-src`（NTS x64），产物为 `x64\Release\` 下 `php.exe`/`php-cgi.exe`/`php_gene.dll`/`php_pdo_sqlite.dll`。
- configure：`--disable-all --enable-cli --enable-cgi --disable-zts --enable-ctype --enable-pdo --with-pdo-sqlite=shared --enable-gene=shared`。
- sqlite 依赖在 `F:\php_src\deps\`（configure 探测 `..\deps`）：`lib\libsqlite3_a.lib` 为 sqlite amalgamation 3.54.1 本机 vs17 静态编译（`/MD /DSQLITE_ENABLE_COLUMN_METADATA`），头文件在 `include\`。

```bat
set GENE_TEST_PHP_ARGS=-n -d extension=F:\php_src\php-8.6.0-src\x64\Release\php_pdo_sqlite.dll -d extension=F:\php_src\php-8.6.0-src\x64\Release\php_gene.dll
F:\php_src\php-8.6.0-src\x64\Release\php.exe %GENE_TEST_PHP_ARGS% test\TestRunner.php
```

## 回归与免部署验证

- `--disable-all` 关闭了 ctype，而 `RouterTest::testRequestIdPolicy` 用 `ctype_xdigit()`；树内 php.exe 直跑 TestRunner 会在该处 fatal 截断（非 gene 缺陷）。完整回归请用 wampServer PHP（ctype/pdo_sqlite/openssl 齐全）+ `-d extension=<新dll>`；OrmTest/DemoLoadTest 的 sqlite 用例在无 pdo_sqlite 时报 `could not find driver`，属环境缺失。
- 旧 DLL 被占用时，可直接加载新产物：

```bat
D:\wampServer-php8.1_x64_nts\bin\php.exe -n -d extension_dir=D:\wampServer-php8.1_x64_nts\php_ext -d extension=pdo_sqlite -d extension=F:\php_src\php-8.1.30-src\x64\Release\php_gene.dll <script.php>
```
