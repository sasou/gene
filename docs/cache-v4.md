# V4 缓存升级说明

- 升级时切换 `sign`、`versionSign`，或等待旧数据过期。普通缓存键按回调、参数类型、参数边界和规范化 TTL 构造；引用按实际值处理。对象参数请改传显式标识，回调仍可使用 `[对象, 方法名]`。`cached` 和 `localCached` 将结果包装后写入，`false`、`null` 均可命中。
- `cached()` 收到非数组回调时返回 `null`，回调数组缺项仍抛 `ValueError`。`cachedVersion`、`localCachedVersion`、`processCachedVersion` 及三个 `*VersionBatch` 在支持 `incr` 的后端自动初始化缺失版本，本次强制重算，下次可命中；后端不支持 `incr` 时每次回源。版本字段为空时仅按 TTL 失效，`$mode = true` 时不命中。版本增量随机化，版本号不再表示更新次数。`processCached` 及版本、批量接口按正数 TTL（秒）过期。
- `gene.cache_max_items` 只限制进程缓存写入。直接写入 `Gene\Memory` 的数据、锁和计数器不参与 LRU，需设置 TTL 或主动删除，并为冻结后的业务区预留容量。`clean()` 冻结后仍可用，会清空整个业务区（包括锁和会话），不清路由和配置。
- Redis、Memcached 的序列化模式 0 不推测字符串格式。启用序列化后仅解析匹配 `GENE4:` 和模式的封装，旧的未封装值按原样返回。原生 PHP 解码禁用类实例化。前缀不提供认证，缓存后端仍须限制写权限。
- Redis 写入发生连接异常时结果未知，不自动重放；只读命令（如 `hGetAll`、`mGet`、`lRange`、`sMembers`、`zRange`）重连后重试一次。池只接受本池借出的对象；归还时检查事务模式、数据库 0 和 PING 响应，检查失败丢弃。多个连接同时借出时，丢弃请传 `remove($redis)`，不要使用无参形式。

加载新版扩展后独立执行 `php -d gene.cache_max_items=2 test/cache_v4_regression.php`。驱动测试使用替身，不需要外部服务。真实 RedisPool 的协程交接、断线与订阅状态需另做集成验收。
