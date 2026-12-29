# V4 会话、异常与执行工具

新 SID 使用 32 字节安全随机数，编码为 64 位小写十六进制字符串。`hash_mode` 仍可配置，但不影响 SID。存储命中应返回数组（包括空数组），未命中返回 null 或 false。首次加载未命中的外部 SID 时换发新 ID；登录或权限提升后仍应调用 `$session->regenerateId()`。

`gene.enable_execute` 是系统级开关，默认 0，不注册 `Gene\Execute`。仅可信工具进程按需启用。`doError` 遵循 `error_reporting`，未屏蔽的弃用信息只写日志。仅环境 0 展示调试详情，其他环境返回通用错误文本。

使用加载新扩展的 CLI 运行 `php test/v4_defense.php 100000`，另用 `php -d gene.enable_execute=1 test/v4_defense.php` 检查显式启用。弃用日志属于预期输出。
