# HTTP 与工具升级说明

- `gene.json_secure=1` 默认开启，`Response::json` 输出 JSON 类型和 nosniff，默认转义尖括号与 `&`。显式 flags 优先；设为 0 恢复旧默认。JSONP 保留专用响应头。
- 跳转目标含控制字符时回落到 `/`，`sendFile` 拒绝含 NUL 的路径。SSE 事件名禁止 CR/LF，空数据也会生成数据行。
- Http 单请求和 multi 的 cURL 路径仅允许 HTTP(S)。GET/HEAD 默认跟随，其他方法默认不跟随；`follow` 可覆盖，`max_redirects` 默认 5，非正数禁用。显式跟随时注意自定义方法可能保留。协议限制不等于内网访问控制。
- `rule_url` 仅允许 HTTP(S)。Webscan `white_urls` 按路径起始段匹配，值须完整匹配一个以 `&` 分隔的原始参数，空值要求空查询串。
- Language 加载前检查目录和语言名称，仅允许 ASCII 字母、数字、下划线、短横线。缺文件警告并回落。
- `hmacToken` 使用独立 MAC 前缀，旧令牌需重新签发。`exp` 必须是数字；建议显式给出正 TTL，0 不自动添加到期时间。
- 文件日志按记录补换行，消息中 CR、LF、NUL 写为可见转义。
- 并发限流优先使用原子 `Throttle::attempt($store, $key, $max, $ttl, true)`，避免分开调用 `tooMany` 和 `hit`。第五参 `fail_closed` 和 restGuard 同名配置默认 false，设为 true 时存储故障拒绝。restGuard 应配置共享 `nonce` 组件，未配置仅每线程提示一次，不提供一次性保证。

加载新版扩展后运行 `php test/HttpToolV4Test.php`，配合 `WebscanTest.php`、`LanguageTest.php`、`SecurityPolicyTest.php`。HTTP 联调使用本地 302 到 200 的测试路由，分别验证单请求与 multi 在关闭跟随时返回 302，开启且上限为 1 时返回 200。
