/*
 +----------------------------------------------------------------------+
 | gene                                                                 |
 +----------------------------------------------------------------------+
 | This source file is subject to version 3.01 of the PHP license,      |
 | that is bundled with this package in the file LICENSE, and is        |
 | available through the world-wide-web at the following url:           |
 | http://www.php.net/license/3_01.txt                                  |
 | If you did not receive a copy of the PHP license and are unable to   |
 | obtain it through the world-wide-web, please send a note to          |
 | license@php.net so we can mail you a copy immediately.               |
 +----------------------------------------------------------------------+
 | Author: Sasou  <zohocodes@outlook.com> web:www.1xm.net             |
 +----------------------------------------------------------------------+
 */

 #ifndef PHP_GENE_H
 #define PHP_GENE_H
 
 extern zend_module_entry gene_module_entry;
 #define phpext_gene_ptr &gene_module_entry
 
 #define PHP_GENE_VERSION "6.2.12"
 
 #ifdef PHP_WIN32
 #	define PHP_GENE_API __declspec(dllexport)
 #elif defined(__GNUC__) && __GNUC__ >= 4
 #	define PHP_GENE_API __attribute__ ((visibility("default")))
 #else
 #	define PHP_GENE_API
 #endif
 
 #ifdef ZTS
 #include "TSRM.h"
 #endif
 
 #ifdef PHP_WIN32
 #include <synchapi.h>
 typedef SRWLOCK gene_rwlock_t;
 #define gene_rwlock_init(lock)    InitializeSRWLock(lock)
 #define gene_rwlock_rdlock(lock)  AcquireSRWLockShared(lock)
 #define gene_rwlock_rdunlock(lock) ReleaseSRWLockShared(lock)
 #define gene_rwlock_wrlock(lock)  AcquireSRWLockExclusive(lock)
 #define gene_rwlock_wrunlock(lock) ReleaseSRWLockExclusive(lock)
 #define gene_rwlock_destroy(lock)
 #else
 #include <pthread.h>
 #include <time.h>
 #include <sys/time.h>
 typedef pthread_rwlock_t gene_rwlock_t;
 #define gene_rwlock_init(lock)    pthread_rwlock_init(lock, NULL)
 #define gene_rwlock_rdlock(lock)  pthread_rwlock_rdlock(lock)
 #define gene_rwlock_rdunlock(lock) pthread_rwlock_unlock(lock)
 #define gene_rwlock_wrlock(lock)  pthread_rwlock_wrlock(lock)
 #define gene_rwlock_wrunlock(lock) pthread_rwlock_unlock(lock)
 #define gene_rwlock_destroy(lock) pthread_rwlock_destroy(lock)
 #endif
 
 #ifdef ZTS
 #define GENE_G(v) TSRMG(gene_globals_id, zend_gene_globals *, v)
 #else
 #define GENE_G(v) (gene_globals.v)
 #endif
 
 /* [GENE_AUDIT:2026-07-03 P3/T1#4] ZTS-safe internal function pointer cache.
  * Non-ZTS: internal function pointers are process-level constants, so a
  * function-local static cache is safe and saves a hash lookup per call.
  * ZTS: CG(function_table) is per-thread, so a process-wide static would
  * cross threads — fall back to a per-call lookup (the hash find on a
  * pre-known interned key is cheap). Usage:
  *   static zend_function *fn = NULL;   // non-ZTS only; under ZTS fn is local
  *   fn = GENE_CG_FN_LOOKUP(fn, "json_encode"); */
 #ifndef ZTS
 static inline zend_function *gene_cg_fn_cache(zend_function **cache, const char *key, size_t keylen) {
     if (EXPECTED(*cache)) return *cache;
     *cache = zend_hash_str_find_ptr(CG(function_table), key, keylen);
     return *cache;
 }
 #define GENE_CG_FN_LOOKUP(cache_var, literal) gene_cg_fn_cache(&(cache_var), ZEND_STRL(literal))
 #else
 #define GENE_CG_FN_LOOKUP(cache_var, literal) zend_hash_str_find_ptr(CG(function_table), ZEND_STRL(literal))
 #endif

 /* [GENE_AUDIT:2026-07-13 H1] Declaration helper for GENE_CG_FN_LOOKUP call
  * sites: static cache under non-ZTS, plain local under ZTS. */
 #ifndef ZTS
 #define GENE_CG_FN_DECL(var) static zend_function *var = NULL
 #else
 #define GENE_CG_FN_DECL(var) zend_function *var = NULL
 #endif
 
 /* Portable high-resolution monotonic timer (nanoseconds). There is no
 * public zend_hrtime() in PHP 8.1 (the userland hrtime() is backed by
 * php_hrtime_current() in ext/standard, which is not a stable extension
 * API). Use QueryPerformanceCounter on PHP_WIN32 and clock_gettime(CLOCK
 * _MONOTONIC) elsewhere — exactly what ext/standard/hrtime.c does on POSIX.
 * Fall back to gettimeofday() (microsecond resolution) if the platform
 * lacks clock_gettime (HAVE_CLOCK_GETTIME unset). */
static inline uint64_t gene_hrtime(void) {
#ifdef PHP_WIN32
	static LARGE_INTEGER freq = {0};
	LARGE_INTEGER count;
	if (freq.QuadPart == 0) {
		QueryPerformanceFrequency(&freq);
	}
	QueryPerformanceCounter(&count);
	return (uint64_t)((count.QuadPart * 1000000000ULL) / (uint64_t)freq.QuadPart);
#elif defined(HAVE_CLOCK_GETTIME)
	struct timespec ts;
	if (EXPECTED(clock_gettime(CLOCK_MONOTONIC, &ts) == 0)) {
		return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
	}
	return 0;
#else
	struct timeval tv;
	if (EXPECTED(gettimeofday(&tv, NULL) == 0)) {
		return (uint64_t)tv.tv_sec * 1000000000ULL + (uint64_t)tv.tv_usec * 1000ULL;
	}
	return 0;
#endif
}

/* PHP 8.6 removed INI_BOOL()/INI_INT()/INI_STR()/INI_FLT(); the sanctioned
 * replacement is zend_ini_*_literal(). INI_BOOL("x") was (bool)zend_ini_long(),
 * zend_ini_bool_literal() additionally accepts true/yes/on — both cover the
 * 0/1 values opcache ships with, and NULL (unknown entry) is false either way. */
#if PHP_VERSION_ID >= 80600
#define GENE_INI_BOOL(name) zend_ini_bool_literal(name)
#else
#define GENE_INI_BOOL(name) INI_BOOL(name)
#endif

#define gene_object zend_object
 #define gene_strip_obj(o) Z_OBJ_P(o)
 
 
 #define GENE_INIT_CLASS_ENTRY(ce, common_name, namespace_name, methods) \
	 if(GENE_G(use_namespace)) { \
		 INIT_CLASS_ENTRY(ce, namespace_name, methods); \
	 } else { \
		 INIT_CLASS_ENTRY(ce, common_name, methods); \
	 }
 #define GENE_MINIT_FUNCTION(module)   	    ZEND_MINIT_FUNCTION(gene_##module)
 #define GENE_MSHUTDOWN_FUNCTION(module)   	ZEND_MSHUTDOWN_FUNCTION(gene_##module)
 #define GENE_RINIT_FUNCTION(module)   	    ZEND_RINIT_FUNCTION(gene_##module)
 #define GENE_RSHUTDOWN_FUNCTION(module)   	ZEND_RSHUTDOWN_FUNCTION(gene_##module)
 #define GENE_MINFO_FUNCTION(module)   	PHP_MINFO_FUNCTION(module)
 #define GENE_STARTUP(module)	 		ZEND_MODULE_STARTUP_N(gene_##module)(INIT_FUNC_ARGS_PASSTHRU)
#define GENE_SHUTDOWN(module)	 		ZEND_MODULE_SHUTDOWN_N(gene_##module)(SHUTDOWN_FUNC_ARGS_PASSTHRU)
 
 PHP_MINIT_FUNCTION (gene);
 PHP_MSHUTDOWN_FUNCTION (gene);
 PHP_RINIT_FUNCTION (gene);
 PHP_RSHUTDOWN_FUNCTION (gene);
 PHP_MINFO_FUNCTION (gene);
 
 #define GENE_DB_HISTORY_MAX 200
 
 /* [GENE_PERF:2026-09-21 V3-4.1] Cold fields split out of the request context.
 * A typical request touches only method/path/mca/path_params/request_attr/
 * di_regs/response_obj; the fields below sit in a lazily ecalloc'd cold block
 * so pooled and active contexts do not pay the cold footprint.
 * The 4 per-driver db_*_history zvals merge into one `db_history` array
 * (driver name => row list) — history() returns the same per-driver array. */
typedef struct _gene_ctx_cold {
	 char *child_views;
	 char *lang;
	 size_t lang_len;
	 size_t child_views_len;
	 zval view_vars;
	 /* Benchmark mark/lap named timestamps (name => last mark ns, IS_LONG). */
	 zval bench_marks;
	 zend_long view_scope_no;
	 /* Merged driver history: {"mysql": [...], "pgsql": [...], ...}. */
	 zval db_history;
	 zval orm_meta;
	 /* Userland request bag (Gene\Context). Lazy array. */
	 zval user_bag;
	 /* Gene\Http request-scoped handle: CurlHandle obj or array of
	  * Coroutine\Http\Client keyed by host:port:ssl. */
	 zval http_curl;
	 /* Stream callback + body/header accumulators valid only during
	  * Gene\Http::request(); the *_buf pointers reference stack smart_str. */
	 zval http_stream_cb;
	 void *http_body_buf;
	 void *http_header_buf;
	 zend_bool http_busy;
	 /* SSE + discard_body state — valid only during request()/multi(). */
	 zval http_sse_cb;
	 zend_bool http_sse_forward;
	 zend_bool http_sse_done;
	 zend_bool http_discard_body;
	 void *http_sse_leftover;
	 /* Request bag snapshot stack (get/post/files/request/header/raw). */
	 zval request_stack;
	 zval request_json;
	 zend_string *request_json_error;
	 zend_uchar request_json_state;
	 zend_long invoke_depth;
	 /* Per-request Di::alias map (alias => target service name). */
	 zval di_alias;
	 zend_ulong di_class_keys;
	 uint64_t bench_start;
	 uint64_t bench_end;
	 zend_long bench_memory_start;
	 zend_long bench_memory_end;
	 zend_string *log_file;
	 zend_long log_level;
	 zend_bool log_level_set;
	 /* ORM versionKeys bumps deferred until the owning DB transaction commits.
	  * [GENE_FIX:2026-09-23 R4] Bucketed per PDO handle:
	  * { Z_OBJ_HANDLE => ['pdo' => obj, 'maps' => [bump map, ...]] }. */
	 zval orm_version_pending;
	 /* [GENE_SEC:2026-11-01 S3] Per-request CSP nonce (base64url), lazily
	  * generated by Response::cspNonce() / secureHeaders {nonce}. */
	 zend_string *csp_nonce;
} gene_ctx_cold;

/* [GENE_SEC:2026-11-01 S1] Parsed CIDR entry for trusted-proxy matching.
 * Declared in gene.h so zend_gene_globals can hold the compiled table. */
typedef struct {
	unsigned char addr[16]; /* v4 mapped as ::ffff:a.b.c.d */
	uint8_t       prefix;   /* matched bits, 0..128 */
} gene_cidr_t;

/* TRACK_VARS_POST .. TRACK_VARS_REQUEST occupy indices 0..6. */
#define GENE_REQUEST_ATTR_HEADER 7
#define GENE_REQUEST_ATTR_RAW 8
#define GENE_REQUEST_ATTR_SERVER_VIEW 9
#define GENE_REQUEST_ATTR_COUNT (GENE_REQUEST_ATTR_SERVER_VIEW + 1)

typedef struct _gene_request_context {
	 char *method;
	 char *path;
	 char *router_path;
	 /* [GENE_PERF:2026-09-21 V3-2.4(3)] 1 = router_path is an estrndup owned by
	  * this context; 0 = it borrows a frozen persistent route-tree key string
	  * (Swoole post-workerReady only) and must not be efree'd. */
	 zend_bool router_path_owned;
	 char *module;
	 char *controller;
	 char *action;
	 /* [GENE_PERF:2026-04-20] Cached string lengths populated at set-time so that
	  * hot-path code (router dispatch, getters, strreplace_fast) can skip the
	  * per-request strlen() calls on short strings like module/controller/action
	  * (typically ~10-20 chars each, ~15-25 cycles per strlen). Saves ~6-10
	  * strlen()s per request across dispatch + view + getter paths. */
	 size_t method_len;
	 size_t path_len;
	 size_t router_path_len;
	 size_t module_len;
	 size_t controller_len;
	 size_t action_len;
	 /* [GENE_PERF:2026-09-20 V3-2.5] Inline storage for short
	  * module/controller/action names written by setMca(). A ctx->module/
	  * controller/action pointer equal to the matching mca_buf slot means the
	  * buffer is context-owned and must NOT be efree'd; longer names still
	  * heap-allocate. Pointer identity doubles as the ownership tag — free
	  * sites compare against mca_buf[slot]. Router::match() probes save and
	  * restore both the pointers and the buffer contents. */
	 char mca_buf[3][32];
	 /* Shared immutable [] until the first captured path parameter. */
	 zval path_params;
	 zval di_regs;
	 zval response_obj;
	 /* [GENE_FEATURE:2026-08-07 Response::getStatusCode] Last status code set
	  * through Gene\Response in Swoole mode (redirect/status); 0 = unset.
	  * FPM reads SG(sapi_headers).http_response_code instead. */
	 zend_long response_status;
	 zend_bool response_ended;
	 /* [GENE_FIX:2026-08-07-5 N2] Application::stop() latch, moved here from
	  * module globals: per-request state (reset by ctx reset), per-coroutine
	  * isolated in Swoole mode. The old module-global latch was reset only in
	  * RSHUTDOWN, which fires once per worker in Swoole mode — a single stop()
	  * would have silenced dispatch for the worker's entire lifetime. */
	 zend_bool app_stopped;
	 /* [GENE_PERF:2026-09-21 V3-2.3] 1 once init()/initSwoole()/scope() has
	  * populated the track-var bags; gates lazy $_REQUEST materialization so
	  * an untouched FPM request still falls through to the real superglobal. */
	 zend_bool request_bags_inited;
	 /* [GENE_PERF:2026-09-21 V3-4.1] Lazily-allocated cold field block.
	  * NULL on a fresh/pooled context; GENE_CTX_COLD() materializes it.
	  * reset() clears the field values but keeps the block; destroy() frees. */
	 gene_ctx_cold *cold;
	 /* Fixed, private slots. IS_UNDEF means absent; explicit NULL is a value.
	  * No outer HashTable or bucket relocation during lazy materialization. */
	 zval request_attr[GENE_REQUEST_ATTR_COUNT];
 } gene_request_context;

/* params() and action arguments may still be held by userland. Never clean
 * a shared array in place, including Zend's immutable empty array. */
static zend_always_inline void gene_request_context_reset_path_params(gene_request_context *ctx) {
	zval *params = &ctx->path_params;
	if (Z_TYPE_P(params) == IS_ARRAY) {
		zend_array *ht = Z_ARR_P(params);
		if (ht == &zend_empty_array) return;
		if (GC_REFCOUNT(ht) == 1 && ht->nTableSize <= 128) {
			zend_hash_clean(ht);
			return;
		}
	}
	zval_ptr_dtor(params);
	ZVAL_EMPTY_ARRAY(params);
}

/* Materialize (once) and return the cold block of a request context. */
static zend_always_inline gene_ctx_cold *gene_ctx_cold_get(gene_request_context *ctx) {
	if (UNEXPECTED(!ctx->cold)) {
		ctx->cold = (gene_ctx_cold *)ecalloc(1, sizeof(gene_ctx_cold));
	}
	return ctx->cold;
}
#define GENE_CTX_COLD(ctx) (gene_ctx_cold_get((ctx)))
 
 ZEND_BEGIN_MODULE_GLOBALS (gene)
 char *app_root;
 char *library_root;
 char *app_view;
 char *app_ext;
 char *app_key;
 size_t app_view_len;
 size_t app_ext_len;
 /* [GENE_PERF:2026-04-19 #2] Cache strlen of app_key/app_root populated at set-time
  * (autoload(), __construct safe arg) so per-request dispatch can look up the
  * persistent cache key prefix length directly instead of calling strlen() each
  * time. Populated by gene_application_instance() and gene_application::autoload(). */
 size_t app_key_len;
 size_t app_root_len;
 char *auto_load_fun;
 char *config_cache_key;
 size_t config_cache_key_len;
 bool use_library;
 zend_long run_environment;
 zend_long runtime_type;
 bool use_namespace;
 bool view_compile;
 bool view_compile_check_mtime;
 bool enable_execute;
 bool view_autoescape;
 char *redirect_hosts;
 /* [GENE_PERF:2026-09-21 V3-3.3] gene.view_stat_ttl (seconds, 0=off). When >0,
  * a compiled view path verified up-to-date is remembered in view_fresh and
  * the mtime stat pair is skipped until the TTL lapses. */
 zend_long view_stat_ttl;
 zend_long view_fresh_max;
 /* path -> last-verified unix ts; request-scoped like fn_cache. */
 HashTable *view_fresh;
 /* [GENE_PERF:2026-09-21 V3-3.4] gene.log_keep_open (0=off, default) keeps a
  * process-persistent append stream per log path; gene.log_reopen_interval
  * (seconds, default 5) is the stat cadence for logrotate-style reopen. */
 bool log_keep_open;
 zend_long log_reopen_interval;
 HashTable *cache;
 HashTable *business_cache;
 HashTable *cache_easy;
 /* [GENE_FIX:2026-08-07] Per-key expiry (unix ts) for userland Memory::set
  * TTL. The main cache stores bare values, so expiry lives in this parallel
  * persistent table; reads check it under the same cache lock and treat
  * expired keys as missing (lazy delete). */
 HashTable *cache_expiry;
 HashTable *business_cache_expiry;
 /* [GENE_MEM:2026-06-19 M1] Approximate-LRU tracking set for the Gene\Cache
  * business partition (writes bracketed by cache_layer_memory_write_depth>0).
  * Insertion-ordered set of persistent key copies (least→most recently set);
  * only allocated when gene.cache_max_items > 0. Framework metadata
  * (routes/config/events) and plain Memory::set entries are never tracked. */
 HashTable *cache_lru;
 /* [GENE_MEM:2026-06-19 M1] Hard cap on the number of tracked Gene\Cache
  * business entries. 0 = unlimited (default, fully backward-compatible);
  * when > 0, business writes evict the oldest tracked entries past the cap. */
zend_long cache_max_items;
/* [GENE_FIX:2026-08-23 UAF-1] Headroom (in slots) pre-extended into
 * GENE_G(cache) at workerReady() so post-freeze business inserts never
 * resize the bucket array. From php.ini gene.cache_reserve — do NOT zero in
 * php_gene_init_globals. */
zend_long cache_reserve;
/* [GENE_FIX:2026-08-23 UAF-5] Set on the first Gene\Cache business-layer
 * write after the workerReady() freeze. Once set, the read path keeps taking
 * the rwlock even when worker_ready is 1 — the lock-free fast path is only
 * sound while the table is truly write-once. */
zend_bool cache_business_dirty;
zend_bool framework_cache_dirty;
gene_rwlock_t cache_lock;
gene_rwlock_t business_cache_lock;
 gene_request_context default_ctx;
 gene_request_context *resident_ctx;
 HashTable *co_contexts;
 gene_request_context *current_ctx;
 zend_long current_cid;
 /* [GENE_PERF:2026-04-17] VM stack pointer snapshot at the time current_ctx/current_cid
  * was cached. Swoole swaps EG(vm_stack) on every coroutine switch, so if the current
  * EG(vm_stack) equals this snapshot we know we're still in the same coroutine and can
  * skip the Swoole getcid() PHP call entirely. Reset to NULL on request/context clear. */
 void *current_vm_stack;
zend_function *swoole_getcid_func;
zend_bool swoole_getcid_resolved;
/* [GENE_PERF:2026-06-19 P1] Kill-switch for the dlsym-based direct C-API
 * resolution of swoole::Coroutine::get_current_cid(). Default on; set
 * gene.swoole_getcid_capi=0 in php.ini to force the PHP-call fallback. */
zend_bool swoole_getcid_capi;
/* [GENE_MEM:2026-04-23] Cached Swoole\Coroutine::exists resolver used by
 * gene_co_contexts_sweep() to reclaim contexts of already-dead coroutines
 * in long-running workers where users may forget to call cleanup(). */
zend_function *swoole_co_exists_func;
zend_bool swoole_co_exists_resolved;
/* [GENE_MEM:2026-04-23] Soft cap on co_contexts size. When exceeded we run
 * a sweep (exists() check + insertion-order fallback) in the slow path of
 * gene_request_ctx(). Configurable via gene.co_contexts_max ini. */
zend_long co_contexts_max;
/* [GENE_PERF:2026-04-24] Free-list of recycled gene_request_context structs.
 * Populated by gene_co_context_dtor() and consumed by gene_request_ctx() slow
 * path when spawning a new coroutine context. Bounds request-cycle allocator
 * traffic to ~zero under steady-state Swoole load: one ecalloc amortized over
 * thousands of request scopes. Pool is capped via gene.ctx_pool_max (default
 * 256) and fully drained in MSHUTDOWN / worker exit. */
void *ctx_pool_head;
zend_long ctx_pool_size;
zend_long ctx_pool_max;
/* [GENE_PERF:2026-04-24 #2] Optional pre-warm count. When > 0 and
 * runtime_type >= 2, RINIT fills the context struct pool up to this
 * number so the first cold-start wave of Swoole coroutines pays zero
 * allocator cost. Capped internally at ctx_pool_max. */
zend_long ctx_pool_prewarm;
zend_bool autoload_registered;
zend_bool worker_ready;
/* [GENE_CACHE:2026-04-25] Incremented around Gene\\Cache (cache.c) internal
 * gene_memory_set/del calls, AND — since [GENE_FIX:2026-08-24 MEM-RW] —
 * around Gene\\Memory's own PHP-facing set/del/rateLimit/lock/unlock/incr/
 * decr/mset calls (memory.c). Lets process-level cache writes proceed after
 * workerReady() for these specific, tightly-scoped call sites; enter/exit
 * must still never wrap arbitrary user callbacks (e.g. gene_cache_call()),
 * only the direct gene_memory_set()/del()/gene_memory_adjust() calls
 * themselves — the callers that must stay refused post-freeze
 * (Router::unbind/Config::delete style internal writers that mutate entries
 * other coroutines hold unlocked borrowed pointers into) call
 * gene_memory_del() directly without this bracket. */
zend_ulong cache_layer_memory_write_depth;
HashTable *fn_cache;
/* [GENE_MEM:2026-04-23] fn_cache_id removed. Keys are now derived from the
 * closure's zend_object->handle so re-registering the same closure doesn't
 * grow the table. See gene_fn_cache_store() in router.c. */
/* [GENE_PERF:2026-06-19 P3] Per-thread lazy memoization cache of precompiled
 * route-dispatch descriptors (gene_route_pc), keyed by the leaf HashTable
 * pointer. Populated on first dispatch of each route, executed thereafter with
 * zero hash lookups. Swoole-only and only after workerReady() (route tree +
 * fn_cache frozen, leaf pointers stable). Per-thread because it borrows
 * pointers from the per-thread GENE_G(cache)/fn_cache. Freed in MSHUTDOWN. */
HashTable *route_pc;
/* [GENE_FIX:2026-09-07 PC-GEN] Generation counter guarding the descriptors
 * above. Router::clear()/delTree()/delEvent() rebuild the route tree
 * and wipe fn_cache, which dangles every borrowed pointer inside a descriptor.
 * They bump this counter; a descriptor whose recorded generation no longer
 * matches is never executed -- it is unlinked and retired (see
 * route_pc_retired) and that dispatch falls back to the slow path. The
 * descriptor memory itself is only released in MSHUTDOWN because a coroutine
 * suspended inside gene_route_pc_execute() may still be borrowing it. */
zend_ulong route_pc_generation;
/* Singly-linked list (via gene_route_pc.retired_next) of descriptors unlinked
 * by a generation bump. Bounded by (number of invalidations x live routes);
 * drained in gene_router_pc_destroy(). */
void *route_pc_retired;
zend_ulong route_pc_retired_count;
/* [GENE_PERF:2026-06-19 P3] Kill-switch for the precompiled dispatch cache
 * above. Default 1 since 2026-11-04 (V3-3.2); gene.route_precompile=0 falls
 * back to the get_router_info_slow() path. */
zend_bool route_precompile;
/* [GENE_MEM:2026-07-12] FPM closure-source cache capacity. Values <= 0
 * disable the cache so a dynamic routing workload cannot retain source
 * indefinitely. */
zend_long closure_src_cache_max;
zend_ulong closure_src_cache_flushes;
/* [GENE_MEM:2026-07-12] Swoole lifecycle and pool observability. */
zend_ulong ctx_pool_hit;
zend_ulong ctx_pool_miss;
zend_ulong co_contexts_watermark;
zend_ulong co_contexts_sweep_count;
zend_ulong co_contexts_sweep_scanned;
zend_ulong co_contexts_sweep_us;
zend_bool co_contexts_cap_warned;
/* [GENE_PERF:2026-07-30 M1] Sweep cooldown state. Previously a new ctx
 * allocation beyond gene.co_contexts_max triggered an O(N) sweep every
 * time; when all entries are alive nothing is reclaimed and the next
 * allocation re-triggers (O(N^2) under coroutine storms). Now a sweep is
 * allowed only after cap/4 new ctx allocations since the last sweep, or
 * when the table has grown by cap/4 past the size recorded at the last
 * sweep. co_contexts_sweep_skipped counts cooldown-blocked triggers so
 * the cooldown's effect is observable via Memory::stats / Monitor. */
zend_ulong co_ctx_allocs_since_sweep;
zend_ulong co_contexts_sweep_mark;
zend_ulong co_contexts_sweep_skipped;
/* [GENE_FIX:2026-12-06] Incremental dead-ctx probe cursor and reclaim count. */
HashPosition co_contexts_probe_pos;
zend_ulong co_contexts_probe_reclaimed;
/* [GENE_FEATURE:2026-07-30 F1] Opt-in Swoole coroutine defer auto-cleanup.
 * When enabled (gene.swoole_auto_cleanup=1, default off), the first ctx
 * allocation inside a coroutine registers a one-shot Swoole\Coroutine::defer
 * callback that returns the ctx when the coroutine ends — binding ctx
 * lifetime to coroutine lifetime even when userland forgets cleanup().
 * swoole_defer_func is the lazily-resolved internal-class method (process
 * lifetime, safe to cache per-thread); when defer is unavailable the
 * Application::run() fallback cleans up post-dispatch (run_depth guards
 * nested run() calls from premature cleanup). */
zend_bool swoole_auto_cleanup;
zend_function *swoole_defer_func;
zend_bool swoole_defer_resolved;
/* [GENE_AUDIT:2026-07-30 D4] once-flag for the defer-unavailable NOTICE
 * (co_contexts_cap_warned-style: fire once, never on the hot path). */
zend_bool swoole_defer_notice_sent;
zend_ulong swoole_auto_cleanup_defers;
zend_ulong swoole_auto_cleanup_reclaimed;
/* [GENE_FEATURE:2026-09-12] >0 while Application::handleSwoole() owns the
 * request boundary — suppresses the degraded in-run() auto-cleanup reclaim
 * (swoole_auto_cleanup + defer-unavailable) so the post-dispatch ctx stays
 * valid for the ended/sent checks. Counter, not flag: nested forward safe. */
zend_long swoole_handle_depth;
/* [GENE_FEATURE:2026-09-12] Once-flag for the getEnvironmentName() unknown
 * value diagnostic (co_contexts_cap_warned-style: fire once per process). */
zend_bool env_fallback_warned;
/* [GENE_FEATURE:2026-09-12] Explicit pool declarations registered via
 * Application::pools(): name => ['driver' => 'db'|'redis', 'component' =>
 * config key, 'params' => array|null, 'started' => bool]. Worker-lifetime
 * table — created lazily, destroyed in RSHUTDOWN beside co_contexts. */
HashTable *pool_decls;
zend_long run_depth;
/* [GENE_FEATURE:2026-08-06 F1-6] Controller::forward() recursion guard.
 * Incremented on entry, decremented on exit; forwarding is refused once the
 * depth reaches GENE_FORWARD_MAX_DEPTH so a forwarding loop cannot blow the
 * C stack. */
zend_long forward_depth;
/* [GENE_AUDIT:2026-07-30 L1] RedisPool CAS decrement abandonment counter.
 * rpool_decrement_count() gives up after 64 CAS rounds; previously silently.
 * Now counted here (exported via Gene\Monitor::stats) and warned once via
 * the co_contexts_cap_warned-style once pattern. */
zend_ulong redis_pool_cas_abandoned;
zend_bool redis_pool_cas_warned;
/* [GENE_AUDIT:2026-08-06 C1] DB Pool CAS decrement abandonment counter.
 * Retained as a compatibility metric; symmetric Atomic::sub() decrements no
 * longer abandon and therefore leave this counter at zero. */
zend_ulong db_pool_cas_abandoned;
zend_bool db_pool_cas_warned;
/* [GENE_FEATURE:2026-08-06 F1-7] Pool acquisition timeouts (blocking pop
 * exhausted waitTimeout and fell through to overflow/NULL) and userland
 * Gene\Memory::get() hit/miss counters. Exported via Gene\Monitor::stats. */
zend_ulong db_pool_get_timeout;
zend_ulong redis_pool_get_timeout;
zend_ulong db_pool_idle_miss;
zend_ulong redis_pool_idle_miss;
zend_ulong db_pool_pid_mismatch;
zend_ulong redis_pool_pid_mismatch;
zend_ulong memory_cache_hit;
zend_ulong memory_cache_miss;
/* [GENE_FIX:2026-08-07-5 N3] Write counter driving the sampling sweep of the
 * TTL expiry table (see gene_memory_expiry_sweep_nolock). */
zend_ulong memory_expiry_sweep_ctr;
/* [GENE_FIX:2026-12-06] Resume cursor per partition (0=route, 1=business)
 * and last FPM request-end reclaim second. */
HashPosition memory_expiry_sweep_pos[2];
zend_long memory_expiry_sweep_last;
/* [GENE_FEATURE:2026-07-30 F2] Cumulative request telemetry for
 * Gene\Monitor::stats(). Incremented in Application::run(). */
zend_ulong request_count;
zend_ulong request_error_count;
/* [GENE_FEATURE:2026-07-30 F5] User-registered Validate rule registry
 * (Gene\Validate::extend). Request-scope in FPM (destroyed at RSHUTDOWN),
 * worker-scope in Swoole — mirrors fn_cache lifetime policy. */
HashTable *validate_ext;
/* [GENE_FEATURE:2026-07-30 F6] Global TTL backstop for the cache_easy file
 * table (gene.cache_easy_ttl, seconds, 0 = disabled). Expiry is lazy: an
 * entry older than the TTL is deleted on read and the file re-imported.
 * Populated from php.ini — do NOT zero in php_gene_init_globals. */
zend_long cache_easy_ttl;
zend_ulong cache_easy_expired;
	zend_ulong cache_easy_evicted;
/* [GENE_FEATURE:2026-08-07 F1-7b] Slow-query telemetry. slow_query_ms comes
 * from php.ini (gene.slow_query_ms, milliseconds, 0 = disabled) — do NOT
 * zero in php_gene_init_globals. When enabled, gene_pdo_exec /
 * gene_pdo_statement_execute time each execution and accumulate
 * db_slow_query_count (cumulative per process, exported via
 * Gene\Monitor::stats). */
zend_long slow_query_ms;
zend_ulong db_slow_query_count;
/* [GENE_SEC:2026-11-01 S1] Trusted-proxy config. INI strings are populated
 * by the PHP_INI loader (do NOT zero in php_gene_init_globals); the compiled
 * table is pemalloc(1) worker-lifetime memory built by trustProxies() or
 * lazily from the INI values. Rebuild is refused after workerReady() —
 * readers borrow bare pointers into it on the lock-free dispatch path. */
char *trusted_proxies;
char *trusted_headers;
zend_bool trust_proto_ini;
zend_bool jsonp_enabled;
zend_bool trust_compiled;
zend_bool trust_proto;
gene_cidr_t *trust_cidrs;
uint32_t trust_cidr_n;
zend_string **trust_hdrs;
uint32_t trust_hdr_n;
/* [GENE_SEC:2026-11-01 R2] Canonical signature of the compiled trust config
 * (persistent) so re-running trustProxies() per request is a no-op; one-shot
 * diag latch for ignored X-Forwarded-Proto; lazily computed dummy bcrypt
 * hash matching the current PASSWORD_DEFAULT cost (Password::dummy). */
zend_string *trust_sig;
zend_bool trust_xfp_warned;
zend_string *password_dummy;
/* [GENE_PERF:2026-11-04 V3-2] Process-level hot-path counters exported by
 * Memory::stats(). Plain increments (approximate under ZTS by design). */
zend_ulong route_eval_calls;
zend_ulong route_eval_bytes;
zend_ulong route_eval_compiled;
zend_ulong route_error_eval_calls;
zend_ulong route_dispatch_direct;
zend_ulong route_dispatch_closure;
zend_ulong memory_business_copy_calls;
zend_ulong memory_business_copy_bytes;
zend_ulong memory_business_borrow_calls;
zend_ulong validate_regex_calls;
zend_ulong http_php_calls;
zend_ulong cache_fill_calls;
zend_ulong cache_fill_concurrent_max;
zend_ulong cache_fill_coalesced;
/* [GENE_PERF:2026-11-04 V3-3.1] gene.route_eval_compile (php.ini): route
 * programs that would go through zend_eval_stringl are written once to
 * {app_root}/Cache/Router/<hash>.php and included, so opcache caches them. */
zend_bool route_eval_compile;
/* [GENE_PERF:2026-11-04 V3-3.3] gene.memory_business_zero_copy (php.ini,
 * NTS FPM/CLI only): business-table reads borrow the immutable persistent
 * value; overwritten/deleted values borrowed this request are retired and
 * freed at the next RINIT. */
zend_bool memory_business_zero_copy;
zend_bool memory_business_borrowed;
void *memory_business_retired;
zend_ulong memory_business_retired_items;
/* [GENE_PERF:2026-11-04 V3-3.5] gene.cache_fill_wait_ms (php.ini, Swoole):
 * >0 coalesces concurrent cache fills of one key in a worker. cache_inflight
 * is the request-allocator key => flight table. */
zend_long cache_fill_wait_ms;
HashTable *cache_inflight;
/* [GENE_PERF:2026-11-04 V3-3.6] Request-scoped single-slot method caches for
 * cache backends (get/set/incr/delete), keyed by class entry. */
zend_class_entry *cache_method_ce[4];
zend_function *cache_method_fn[4];
/* [GENE_PERF:2026-11-04 V3-3.7] gene.http_keepalive (php.ini): share DNS/TLS
 * session/connection cache across requests via curl_share_init_persistent()
 * (PHP >= 8.5; no-op otherwise). */
zend_bool http_keepalive;
ZEND_END_MODULE_GLOBALS (gene)
 
 extern ZEND_DECLARE_MODULE_GLOBALS (gene);
 
/* [GENE_PERF:2026-09-21 V3-5] FPM fast path inlined: under runtime_type<2 the
 * whole call folds into one globals read (gene_globals.default_ctx) with no
 * function-call overhead; the Swoole/coroutine machinery stays in gene.c. */
gene_request_context *gene_request_ctx_slow(void);
static zend_always_inline gene_request_context *gene_request_ctx(void) {
	if (EXPECTED(GENE_G(runtime_type) < 2)) {
		return &GENE_G(default_ctx);
	}
	return gene_request_ctx_slow();
}
/* [GENE_FIX:2026-08-07-5 N2] Per-request/per-coroutine stop latch accessors
 * (the flag lives in gene_request_context, see its declaration above). */
static zend_always_inline zend_bool gene_app_stopped(void) {
	gene_request_context *ctx = gene_request_ctx();
	return ctx ? ctx->app_stopped : 0;
}
static zend_always_inline void gene_app_stop(void) {
	gene_request_context *ctx = gene_request_ctx();
	if (ctx) ctx->app_stopped = 1;
}
void gene_request_context_init(gene_request_context *ctx);
void gene_request_context_reset(gene_request_context *ctx);
void gene_request_context_destroy(gene_request_context *ctx);
zend_long gene_get_coroutine_id(void);
void gene_init_co_contexts(void);
void gene_co_contexts_sweep(void);
/* [GENE_PERF:2026-04-24] Struct pool helpers (Swoole-only hot path). */
gene_request_context *gene_request_context_pool_acquire(void);
void gene_request_context_pool_release(gene_request_context *ctx);
void gene_request_context_pool_drain(void);
/* [GENE_PERF:2026-04-24 #2] Pre-warm N contexts into the pool. Called by
 * RINIT when gene.ctx_pool_prewarm > 0 (Swoole only), and optionally from
 * userland via Application::prewarmCtxPool(). Returns the number of
 * contexts actually added (bounded by ctx_pool_max). */
zend_long gene_request_context_pool_prewarm(zend_long count);
zend_long gene_closure_src_cache_items(void);
zend_long gene_route_prog_cache_items(void);
zend_long gene_closure_src_cache_bytes(void);

/* [GENE_PERF:2026-09-20 V3-2.6] di_class_keys counts '_'-containing keys
 * inserted into the request-scope DI registry. The composed "Class_name"
 * lookup key in gene_di_get_class() always contains '_', so a zero counter
 * proves that lookup must miss and can be skipped. Every di_regs writer —
 * not just gene_di_set_class() — must call this on '_' keys, otherwise a
 * userland Di::set("Foo_bar") entry would be invisible to Foo::$bar.
 * Deletes do not decrement: an over-count only costs the same lookup we
 * would have done anyway. */
static zend_always_inline void gene_di_note_key(zend_string *key) {
	if (UNEXPECTED(memchr(ZSTR_VAL(key), '_', ZSTR_LEN(key)) != NULL)) {
		GENE_CTX_COLD(gene_request_ctx())->di_class_keys++;
	}
}

/* [GENE_PERF:2026-09-21 V3-4.1] Merged per-driver SQL history.
 * ctx->cold->db_history is a lazy array {driver => rows}. history() returns
 * the same per-driver array shape as before; the slot helpers below keep the
 * old UNDEF/IS_ARRAY semantics without exposing the merged container. */
static zend_always_inline zval *gene_db_history_find(gene_request_context *ctx, const char *driver, size_t driver_len) {
	if (!ctx || !ctx->cold || Z_TYPE(ctx->cold->db_history) != IS_ARRAY) {
		return NULL;
	}
	return zend_hash_str_find(Z_ARRVAL(ctx->cold->db_history), driver, driver_len);
}

/* Get-or-create the driver's history slot (always an IS_ARRAY zval). */
static zend_always_inline zval *gene_db_history_slot(gene_request_context *ctx, const char *driver, size_t driver_len) {
	gene_ctx_cold *cold = GENE_CTX_COLD(ctx);
	zval *slot;
	if (Z_TYPE(cold->db_history) != IS_ARRAY) {
		array_init(&cold->db_history);
	}
	slot = zend_hash_str_find(Z_ARRVAL(cold->db_history), driver, driver_len);
	if (!slot) {
		zval tmp;
		array_init(&tmp);
		slot = zend_hash_str_update(Z_ARRVAL(cold->db_history), driver, driver_len, &tmp);
	}
	return slot;
}

/* Drop the driver's history slot (init/reset boundary). */
static zend_always_inline void gene_db_history_reset(gene_request_context *ctx, const char *driver, size_t driver_len) {
	if (ctx && ctx->cold && Z_TYPE(ctx->cold->db_history) == IS_ARRAY) {
		zend_hash_str_del(Z_ARRVAL(ctx->cold->db_history), driver, driver_len);
	}
}

/* [GENE_FIX:2026-05-24] Cross-request-safe interned string helper.
 *
 * Background: zend_string_init_interned(s, l, (permanent)1) returns a
 * truly process-permanent string ONLY when opcache provides a SHM-backed
 * permanent table. Under opcache.file_cache_only=1, with opcache disabled,
 * or in CLI without SHM, the call degrades to a request-scope interned
 * string (allocated in CG(interned_strings), freed at RSHUTDOWN). Caching
 * such a pointer in a function-local static zend_string * leaves a
 * dangling pointer on the very next request, causing garbage ZSTR_LEN reads of
 * 160 GB+ (e.g. 0x2800000020), leading to fatal allocator errors / SIGSEGV.
 *
 * gene_interned_str_persistent() validates IS_STR_PERMANENT before caching
 * and returns NULL via *slot if the runtime cannot grant a permanent
 * string, forcing the next call to re-resolve via zend_string_init_interned
 * (which is a cheap CG(interned_strings) hash hit after the first request).
 * The returned string is always usable for the duration of the current
 * request and must NOT be released by the caller. */
zend_string *gene_interned_str_persistent(zend_string **slot, const char *s, size_t l);

/* Class lookup that never caches a zend_string across requests. Probes
 * EG(class_table) directly with the lowercased name (PHP stores keys
 * lowercased), and falls back to zend_lookup_class with a request-scope
 * zend_string for autoload. Drop-in replacement for the unsafe
 * static zend_string * + zend_lookup_class pattern. */
zend_class_entry *gene_lookup_class_str(const char *name, size_t len);

/* Convenience macro mirroring the prior static zend_string *X pattern.
 * Declares a request-scope variable name that is safe to use across
 * requests because the underlying cache slot is invalidated whenever the
 * runtime cannot provide IS_STR_PERMANENT. Usage:
 *
 *   GENE_INTERNED_STR(my_key, "Foo");
 *   zval *v = zend_hash_find(ht, my_key);
 */
#define GENE_INTERNED_STR(name, str_lit)                                                            \
    static zend_string *name##__slot = NULL;                                                        \
    zend_string *name = gene_interned_str_persistent(&name##__slot, "" str_lit "", sizeof(str_lit) - 1)

 #define GENE_REQ(v) (gene_request_ctx()->v)
 #define GENE_REQ_COLD(v) (GENE_CTX_COLD(gene_request_ctx())->v)

/* [GENE_FEATURE:2026-08-20] Shared URL/path helpers used by Application,
 * Controller, View, Hook, Response to guarantee consistent behaviour.
 * gene_build_url: build "/lang/path" or "/path" from a path string and
 *   optional explicit lang (NULL ⇒ current request lang; "" ⇒ no prefix).
 * gene_get_path: return the request path, optionally stripping the lang prefix.
 * gene_get_router_uri: return the router URI with :m/:c/:a replaced. */
void gene_build_url(zval *return_value, const char *path_str, size_t path_len, const char *lang, size_t lang_len);
void gene_get_path(zval *return_value, zend_bool without_lang);
void gene_get_router_uri(zval *return_value);

/* [GENE_FIX:2026-12-06] Read one raw hash slot (live or deleted). Bounded
 * scanners advance their own cursor slot by slot so the budget counts every
 * slot touched; the HashPosition API skips runs of deleted slots inside a
 * single call and would make "N entries per pass" unbounded on sparse tables.
 * Handles PHP 8.2+ packed tables (zval array, no Bucket). Caller ensures
 * idx < ht->nNumUsed. Returns 1 for a live slot. */
static zend_always_inline int gene_ht_slot(HashTable *ht, uint32_t idx,
		zend_string **key, zend_ulong *h, zval **zv) {
	Bucket *p;
#if PHP_VERSION_ID >= 80200
	if (HT_IS_PACKED(ht)) {
		zval *z = ht->arPacked + idx;
		if (Z_ISUNDEF_P(z)) {
			return 0;
		}
		*key = NULL;
		*h = idx;
		*zv = z;
		return 1;
	}
#endif
	p = ht->arData + idx;
	if (Z_ISUNDEF(p->val)) {
		return 0;
	}
	*key = p->key;
	*h = p->h;
	*zv = &p->val;
	return 1;
}

#endif	/* PHP_GENE_H */
 
/*
 * Local variables:
 * tab-width: 4
 * c-basic-offset: 4
 * End:
 * vim600: noet sw=4 ts=4 fdm=marker
 */