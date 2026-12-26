---
inclusion: auto
name: gene-build-macos
description: Build, configure, install, load, or troubleshoot the Gene PHP extension on macOS using phpize, Homebrew, autoconf, or pkg-config.
---

# macOS 构建（phpize）

## 前置依赖

- Xcode Command Line Tools：`xcode-select --install`
- PHP 8.0+，且 `php`、`phpize`、`php-config` 必须来自同一安装
- `autoconf` 和 `pkg-config`

Homebrew 示例（Apple Silicon / Intel 通用）：

```bash
brew install php@8.1 autoconf pkg-config
export PATH="$(brew --prefix php@8.1)/bin:$PATH"
```

## 一键构建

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

## 手动构建

```bash
cd src
phpize
./configure --enable-gene=shared --with-php-config="$(command -v php-config)"
make -j"$(sysctl -n hw.ncpu)"
```

## 免安装验证

```bash
GENE_SO="$(pwd)/src/modules/gene.so"
PHP="$(brew --prefix php@8.1)/bin/php"
"$PHP" -n -d "extension=$GENE_SO" --ri gene
```

## 常见问题

| 现象 | 处理 |
|------|------|
| `phpize: command not found` | 将 `$(brew --prefix php@8.1)/bin` 加入 `PATH` |
| `Cannot find autoconf` | 执行 `brew install autoconf` |
| 扩展加载架构不匹配 | 确认 `file "$(command -v php)"` 与 `file src/modules/gene.so` 同为 `arm64` 或 `x86_64` |
