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

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "php.h"
#include "php_ini.h"
#include "main/SAPI.h"
#include "ext/standard/info.h"
#include "Zend/zend_API.h"
#include "zend_exceptions.h"

#include "gene.h"
#include "app/application.h"
#include "factory/load.h"
#include "config/configs.h"
#include "router/router.h"
#include "tool/execute.h"
#include "tool/language.h"
#include "cache/memory.h"
#include "di/di.h"
#include "mvc/controller.h"
#include "http/request.h"
#include "http/webscan.h"
#include "http/response.h"
#include "http/validate.h"
#include "http/context.h"
#include "http/json.h"
#include "http/http.h"
#include "http/invoke.h"
#include "http/rest.h"
#include "http/ip.h"
#include "http/policy.h"
#include "tool/crypto.h"
#include "tool/password.h"
#include "tool/throttle.h"
#include "tool/text.h"
#include "session/session.h"
#include "mvc/view.h"
#include "exception/exception.h"
#include "db/pdo.h"
#include "db/pool.h"
#include "db/mysql.h"
#include "db/mssql.h"
#include "db/pgsql.h"
#include "db/sqlite.h"
#include "common/common.h"
#include "mvc/model.h"
#include "orm/orm.h"
#include "mvc/hook.h"
#include "service/service.h"
#include "factory/factory.h"
#include "tool/benchmark.h"
#include "tool/log.h"
#include "tool/monitor.h"
#include "cache/memcached.h"
#include "cache/redis_pool.h"
#include "cache/redis.h"
#include "cache/cache.h"

#ifndef PHP_WIN32
#include <dlfcn.h>
#endif

ZEND_DECLARE_MODULE_GLOBALS(gene);

/* [GENE_PERF:2026-06-19 P1] Direct C-API resolution of the current Swoole
 * coroutine id. gene_get_coroutine_id() previously always crossed into PHP
 * via zend_call_known_function() (~hundreds of ns). The vm_stack identity
 * fast path in gene_request_ctx() covers non-yielding call chains, but the
 * first GENE_REQ() access after every coroutine switch (i.e. after every IO)
 * still pays that cost. Swoole exports the static C++ method
 *   swoole::Coroutine::get_current_cid()
 * which simply reads a thread-local pointer and returns its cid (or -1 outside
 * a coroutine) �� a few ns. We resolve it once per worker via dlsym against the
 * already-loaded swoole.so using the Itanium-ABI mangled symbol name (stable
 * across compilers/versions). If the symbol is unavailable (Swoole not loaded,
 * Windows, custom build with hidden visibility, or an incompatible fork) we
 * transparently fall back to the cached zend_function PHP path �� so the
 * optimization is strictly best-effort and never a correctness hazard.
 *
 * The resolver state is process-global (the dlsym result is identical for all
 * threads); the one-time init is idempotent so the benign ZTS race of two
 * threads resolving concurrently writes the same pointer. */
typedef long (*gene_getcid_capi_t)(void);
static gene_getcid_capi_t gene_swoole_getcid_capi = NULL;
static volatile int gene_swoole_getcid_capi_resolved = 0;

/* [GENE_PERF:2026-07-03 T1#2] Direct C-API resolution of Swoole's
 * Coroutine::get_by_cid(long cid) for the co_contexts sweep. The sweep
 * previously called Swoole\Coroutine::exists($cid) via
 * zend_call_known_function for every entry in the co_contexts table ��
 * N PHP method calls per sweep. get_by_cid returns a Coroutine* (nullptr
 * if the cid is dead/unknown), letting the sweep check liveness in a few
 * ns per entry with zero PHP crossings. Reuses the same dlsym(RTLD_DEFAULT)
 * pattern as the P1 get_current_cid resolver. Best-effort: falls back to
 * the PHP exists() path if the symbol is unavailable. */
typedef void *(*gene_co_get_by_cid_capi_t)(long);
static gene_co_get_by_cid_capi_t gene_swoole_co_get_by_cid_capi = NULL;
static volatile int gene_swoole_co_get_by_cid_resolved = 0;

static void gene_resolve_getcid_capi(void) {
	if (gene_swoole_getcid_capi_resolved) {
		return;
	}
	/* [GENE_AUDIT:2026-07-05 P3-2] Honor the gene.swoole_getcid_capi kill-
	 * switch. When disabled (0), mark both symbols resolved but skip dlsym
	 * so the fast path in gene_get_coroutine_id() (line ~152) never
	 * activates and the sweep's gene_swoole_co_exists() falls back to the
	 * PHP exists() path. Previously the sweep path called this resolver
	 * without checking the switch, populating gene_swoole_getcid_capi and
	 * making the kill-switch unreliable �� exactly in the Swoole-
	 * incompatible environments where the escape hatch is needed. */
	if (!GENE_G(swoole_getcid_capi)) {
		gene_swoole_getcid_capi_resolved = 1;
		gene_swoole_co_get_by_cid_resolved = 1;
		return;
	}
#ifndef PHP_WIN32
	/* Search every loaded object (RTLD_DEFAULT) �� swoole.so is fully loaded
	 * by the time any request executes, so the symbol is visible here even
	 * though it may not have been at gene's MINIT. */
	gene_swoole_getcid_capi = (gene_getcid_capi_t)dlsym(
		RTLD_DEFAULT, "_ZN6swoole9Coroutine15get_current_cidEv");
	/* [GENE_PERF:2026-07-03 T1#2] Also resolve get_by_cid for sweep liveness
	 * checks. Mangled name: swoole::Coroutine::get_by_cid(long) ��
	 * _ZN6swoole9Coroutine11get_by_cidEl */
	gene_swoole_co_get_by_cid_capi = (gene_co_get_by_cid_capi_t)dlsym(
		RTLD_DEFAULT, "_ZN6swoole9Coroutine11get_by_cidEl");
#endif
	gene_swoole_getcid_capi_resolved = 1;
	gene_swoole_co_get_by_cid_resolved = 1;
}


/** {{{ PHP_INI
 */
PHP_INI_BEGIN()
STD_PHP_INI_ENTRY("gene.run_environment", "1", PHP_INI_SYSTEM, OnUpdateLong, run_environment, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_ENTRY("gene.runtime_type", "1", PHP_INI_SYSTEM, OnUpdateLong, runtime_type, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_BOOLEAN("gene.use_namespace", "1", PHP_INI_SYSTEM, OnUpdateBool, use_namespace, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_BOOLEAN("gene.view_compile", "0", PHP_INI_SYSTEM, OnUpdateBool, view_compile, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_BOOLEAN("gene.view_compile_check_mtime", "1", PHP_INI_SYSTEM, OnUpdateBool, view_compile_check_mtime, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_ENTRY("gene.view_stat_ttl", "0", PHP_INI_SYSTEM, OnUpdateLong, view_stat_ttl, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_ENTRY("gene.view_fresh_max", "512", PHP_INI_SYSTEM, OnUpdateLong, view_fresh_max, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_BOOLEAN("gene.use_library", "0", PHP_INI_SYSTEM, OnUpdateBool, use_library, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_ENTRY("gene.library_root", "", PHP_INI_SYSTEM, OnUpdateString, library_root, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_ENTRY("gene.co_contexts_max", "1024", PHP_INI_SYSTEM, OnUpdateLong, co_contexts_max, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_ENTRY("gene.ctx_pool_max", "256", PHP_INI_SYSTEM, OnUpdateLong, ctx_pool_max, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_ENTRY("gene.ctx_pool_prewarm", "0", PHP_INI_SYSTEM, OnUpdateLong, ctx_pool_prewarm, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_BOOLEAN("gene.swoole_getcid_capi", "1", PHP_INI_SYSTEM, OnUpdateBool, swoole_getcid_capi, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_ENTRY("gene.cache_max_items", "10000", PHP_INI_SYSTEM, OnUpdateLong, cache_max_items, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_ENTRY("gene.cache_reserve", "12800", PHP_INI_SYSTEM, OnUpdateLong, cache_reserve, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_BOOLEAN("gene.route_precompile", "1", PHP_INI_SYSTEM, OnUpdateBool, route_precompile, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_ENTRY("gene.closure_src_cache_max", "1024", PHP_INI_SYSTEM, OnUpdateLong, closure_src_cache_max, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_BOOLEAN("gene.swoole_auto_cleanup", "0", PHP_INI_SYSTEM, OnUpdateBool, swoole_auto_cleanup, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_ENTRY("gene.cache_easy_ttl", "0", PHP_INI_SYSTEM, OnUpdateLong, cache_easy_ttl, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_ENTRY("gene.slow_query_ms", "0", PHP_INI_SYSTEM, OnUpdateLong, slow_query_ms, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_BOOLEAN("gene.log_keep_open", "0", PHP_INI_SYSTEM, OnUpdateBool, log_keep_open, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_ENTRY("gene.log_reopen_interval", "5", PHP_INI_SYSTEM, OnUpdateLong, log_reopen_interval, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
/* [GENE_SEC:2026-11-01 S1/S4] Security INI: trusted proxies (comma-separated
 * CIDRs), forwarded-header names, X-Forwarded-Proto trust, JSONP switch.
 * Application::trustProxies() overrides these at bootstrap time. */
STD_PHP_INI_ENTRY("gene.trusted_proxies", "", PHP_INI_SYSTEM, OnUpdateString, trusted_proxies, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_ENTRY("gene.trusted_headers", "x-forwarded-for", PHP_INI_SYSTEM, OnUpdateString, trusted_headers, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_BOOLEAN("gene.trusted_proto", "1", PHP_INI_SYSTEM, OnUpdateBool, trust_proto_ini, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_BOOLEAN("gene.jsonp", "1", PHP_INI_SYSTEM, OnUpdateBool, jsonp_enabled, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_BOOLEAN("gene.view_autoescape", "0", PHP_INI_SYSTEM, OnUpdateBool, view_autoescape, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_ENTRY("gene.redirect_hosts", "", PHP_INI_SYSTEM, OnUpdateString, redirect_hosts, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_BOOLEAN("gene.route_eval_compile", "0", PHP_INI_SYSTEM, OnUpdateBool, route_eval_compile, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_BOOLEAN("gene.memory_business_zero_copy", "0", PHP_INI_SYSTEM, OnUpdateBool, memory_business_zero_copy, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_ENTRY("gene.cache_fill_wait_ms", "0", PHP_INI_SYSTEM, OnUpdateLong, cache_fill_wait_ms, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
STD_PHP_INI_BOOLEAN("gene.http_keepalive", "0", PHP_INI_SYSTEM, OnUpdateBool, http_keepalive, zend_gene_globals, gene_globals) // @suppress("Symbol is not resolved")
PHP_INI_END();
/* }}} */

/* {{{ gene_get_coroutine_id
 * Get coroutine ID using cached zend_function pointer to avoid
 * allocating a callable array on every call (hot path in Swoole mode).
 */
zend_long gene_get_coroutine_id(void) {
	zval retval;

	/* [GENE_PERF:2026-06-19 P1] Prefer the resolved C-API direct call. */
	if (EXPECTED(gene_swoole_getcid_capi != NULL)) {
		return (zend_long)gene_swoole_getcid_capi();
	}
	if (UNEXPECTED(!gene_swoole_getcid_capi_resolved) && GENE_G(swoole_getcid_capi)) {
		gene_resolve_getcid_capi();
		if (gene_swoole_getcid_capi != NULL) {
			return (zend_long)gene_swoole_getcid_capi();
		}
	}

	if (!GENE_G(swoole_getcid_resolved)) {
		zend_class_entry *co_ce = gene_lookup_class_str(ZEND_STRL("swoole\\coroutine"));
		if (co_ce) {
			GENE_G(swoole_getcid_func) = zend_hash_str_find_ptr(
				&co_ce->function_table, ZEND_STRL("getcid"));
		}
		GENE_G(swoole_getcid_resolved) = 1;
	}

	if (!GENE_G(swoole_getcid_func)) {
		return -1;
	}

	ZVAL_UNDEF(&retval);
	zend_call_known_function(GENE_G(swoole_getcid_func), NULL,
		GENE_G(swoole_getcid_func)->common.scope, &retval, 0, NULL, NULL);

	if (Z_TYPE(retval) == IS_LONG) {
		return Z_LVAL(retval);
	}
	if (Z_TYPE(retval) != IS_UNDEF) {
		zval_ptr_dtor(&retval);
	}
	return -1;
}
/* }}} */

/* {{{ gene_interned_str_persistent
 * [GENE_FIX:2026-05-24] See gene.h for full rationale. The slot only ever
 * holds a string that lives for the whole process: a permanent interned
 * string (startup), or on NTS a gene-owned persistent string flagged
 * interned (request time). A request-scope interned string is never stored,
 * so the slot cannot dangle under opcache.file_cache_only=1 / no-opcache.
 * NTS: one allocation per site per process. ZTS: one request-scope string
 * per site per call, reclaimed with the request. */
zend_string *gene_interned_str_persistent(zend_string **slot, const char *s, size_t l) {
	zend_string *cached = *slot;
	if (EXPECTED(cached != NULL)) {
		return cached;
	}
	zend_string *resolved;
	if (!PG(modules_activated)) {
		resolved = zend_string_init_interned(s, l, 1);
		if (resolved && (GC_FLAGS(resolved) & IS_STR_PERMANENT)) {
			*slot = resolved;
		}
		return resolved;
	}
#ifndef ZTS
	/* At request time zend_string_init_interned() cannot be trusted to give
	 * back a string callers may drop without releasing: the request table has
	 * no destructor for permanent=1 strings (FPM leaks one per site per
	 * request), and opcache's runtime handler returns a plain refcounted
	 * string on a shm miss (leaks one per call in a long CLI/Swoole request).
	 * Own one process-lifetime string per site instead; it is never freed,
	 * so it can never dangle. */
	resolved = zend_string_init(s, l, 1);
	zend_string_hash_val(resolved);
	GC_SET_REFCOUNT(resolved, 1);
	GC_ADD_FLAGS(resolved, IS_STR_INTERNED | IS_STR_PERMANENT);
	*slot = resolved;
#else
	/* The static slot is shared by all threads: stay request-scoped. */
	resolved = zend_string_init_interned(s, l, 0);
#endif
	return resolved;
}
/* }}} */

/* {{{ gene_lookup_class_str
 * [GENE_FIX:2026-05-24] Drop-in replacement for the unsafe pattern:
 *   static zend_string *cls = NULL;
 *   if (!cls) cls = zend_string_init_interned("Foo", 3, 1);
 *   zend_lookup_class(cls);
 *
 * Fast path: probe EG(class_table) directly with a stack-allocated
 * lowercase copy. PHP stores class keys lowercased, so this hit covers all
 * already-loaded classes (>99% of calls in steady state).
 *
 * Slow path (autoload required): allocate a request-scope zend_string,
 * call zend_lookup_class, release. No persistent cache �� no dangling
 * pointer hazard across requests. */
zend_class_entry *gene_lookup_class_str(const char *name, size_t len) {
	zend_class_entry *ce;
	char lc_buf[256];
	const char *src = name;
	size_t src_len = len;
	size_t i;
	zend_string *tmp;

	if (UNEXPECTED(src_len == 0)) {
		return NULL;
	}
	if (UNEXPECTED(src[0] == '\\')) {
		src++;
		src_len--;
		if (src_len == 0) return NULL;
	}
	if (EXPECTED(src_len < sizeof(lc_buf))) {
		for (i = 0; i < src_len; i++) {
			unsigned char c = (unsigned char)src[i];
			lc_buf[i] = (c >= 'A' && c <= 'Z') ? (char)(c | 0x20) : (char)c;
		}
		ce = zend_hash_str_find_ptr(EG(class_table), lc_buf, src_len);
		if (EXPECTED(ce != NULL)) {
			return ce;
		}
	}
	tmp = zend_string_init(name, len, 0);
	ce = zend_lookup_class(tmp);
	zend_string_release(tmp);
	return ce;
}
/* }}} */

/* [GENE_FEATURE:2026-08-20] Shared URL/path helpers �� used by Application,
 * Controller, View, Hook, Response so they all behave identically.
 *
 * gene_build_url: build "/lang/path" or "/path" from a raw path string and
 *   an explicit lang (NULL ? use current request lang; empty string ? no
 *   lang prefix). Strips leading slashes from the input path. If the path
 *   is empty, returns "/lang/" or "/" depending on lang availability.
 *
 * gene_get_path: return ctx->path. When without_lang=1 and the path starts
 *   with "/lang/", strip that prefix.
 *
 * gene_get_router_uri: return ctx->router_path with :m/:c/:a replaced by
 *   the current module/controller/action, lowercased. NULL if no route. */
void gene_build_url(zval *return_value, const char *path_str, size_t path_len, const char *lang, size_t lang_len) {
	const char *p = path_str;
	size_t plen = path_len;
	gene_request_context *ctx;

	/* strip leading slashes */
	for (; plen > 0 && *p == '/'; p++, plen--) {}

	/* If no explicit lang provided, use current request lang */
	if (!lang) {
		ctx = gene_request_ctx();
		if (ctx && GENE_CTX_COLD(ctx)->lang && GENE_CTX_COLD(ctx)->lang[0] != '\0') {
			lang = GENE_CTX_COLD(ctx)->lang;
			lang_len = GENE_CTX_COLD(ctx)->lang_len;
		} else {
			lang = NULL;
			lang_len = 0;
		}
	}

	if (plen == 0) {
		if (lang && lang_len > 0) {
			size_t out_len = lang_len + 2;
			char out_buf[256];
			char *out_ptr = out_buf;
			int out_heap = 0;
			if (out_len >= sizeof(out_buf)) {
				out_ptr = emalloc(out_len + 1);
				out_heap = 1;
			}
			out_ptr[0] = '/';
			memcpy(out_ptr + 1, lang, lang_len);
			out_ptr[lang_len + 1] = '/';
			out_ptr[lang_len + 2] = '\0';
			RETVAL_STRINGL(out_ptr, out_len);
			if (out_heap) efree(out_ptr);
		} else {
			RETVAL_STRING("/");
		}
		return;
	}

	if (lang && lang_len > 0) {
		size_t out_len = lang_len + plen + 2;
		char out_buf[512];
		char *out_ptr = out_buf;
		int out_heap = 0;
		if (out_len >= sizeof(out_buf)) {
			out_ptr = emalloc(out_len + 1);
			out_heap = 1;
		}
		out_ptr[0] = '/';
		memcpy(out_ptr + 1, lang, lang_len);
		out_ptr[lang_len + 1] = '/';
		memcpy(out_ptr + lang_len + 2, p, plen);
		out_ptr[out_len] = '\0';
		RETVAL_STRINGL(out_ptr, out_len);
		if (out_heap) efree(out_ptr);
	} else {
		size_t out_len = plen + 1;
		char out_buf[512];
		char *out_ptr = out_buf;
		int out_heap = 0;
		if (out_len >= sizeof(out_buf)) {
			out_ptr = emalloc(out_len + 1);
			out_heap = 1;
		}
		out_ptr[0] = '/';
		memcpy(out_ptr + 1, p, plen);
		out_ptr[out_len] = '\0';
		RETVAL_STRINGL(out_ptr, out_len);
		if (out_heap) efree(out_ptr);
	}
}

void gene_get_path(zval *return_value, zend_bool without_lang) {
	gene_request_context *ctx = gene_request_ctx();
	const char *path, *lang;
	size_t path_len, lang_len;

	if (!ctx || !ctx->path) {
		RETURN_NULL();
	}
	path = ctx->path;
	path_len = ctx->path_len;

	if (without_lang && GENE_CTX_COLD(ctx)->lang && GENE_CTX_COLD(ctx)->lang[0] != '\0') {
		lang = GENE_CTX_COLD(ctx)->lang;
		lang_len = GENE_CTX_COLD(ctx)->lang_len;
		/* Check if path starts with "/lang/" */
		if (path_len >= lang_len + 2
			&& path[0] == '/'
			&& memcmp(path + 1, lang, lang_len) == 0
			&& path[lang_len + 1] == '/') {
			path += lang_len + 2;
			path_len -= lang_len + 2;
			/* Ensure we keep at least "/" */
			if (path_len == 0) {
				RETURN_STRING("/");
			}
		}
	}
	RETURN_STRINGL(path, path_len);
}

void gene_get_router_uri(zval *return_value) {
	char *path = NULL, *new_path = NULL;
	size_t path_len;
	gene_request_context *ctx = gene_request_ctx();
	if (!ctx || !ctx->router_path) {
		RETURN_NULL();
	}
	path_len = ctx->router_path_len;
	path = emalloc(path_len + 1);
	memcpy(path, ctx->router_path, path_len + 1);
	if (ctx->module != NULL) {
		new_path = gene_strreplace_fast(path, path_len, ":m", 2, ctx->module, ctx->module_len, &path_len);
		if (new_path) { efree(path); path = new_path; }
	}
	if (ctx->controller != NULL) {
		new_path = gene_strreplace_fast(path, path_len, ":c", 2, ctx->controller, ctx->controller_len, &path_len);
		if (new_path) { efree(path); path = new_path; }
	}
	if (ctx->action != NULL) {
		new_path = gene_strreplace_fast(path, path_len, ":a", 2, ctx->action, ctx->action_len, &path_len);
		if (new_path) { efree(path); path = new_path; }
	}
	gene_strtolower(path);
	RETVAL_STRINGL(path, path_len);
	efree(path);
}

/* {{{ gene_request_context_init
 * [GENE_MEM:2026-04-24] path_params is now an inline zval �� only the backing
 * HashTable is heap-allocated via array_init. This removes one emalloc +
 * one efree from every request's allocator traffic (FPM + Swoole).
 * [GENE_PERF:2026-04-24 v5.5.8] path_params pre-sized to 8 (typical routes
 * have 1-3 bound parameters, worst-case dozens for API-heavy apps). The
 * default-initialized HashTable starts at size 0 and grows 0��8��16��... on
 * each insert; pre-sizing to 8 skips the first grow during setMca(). */
void gene_request_context_init(gene_request_context *ctx) {
	if (!ctx) return;
	memset(ctx, 0, sizeof(gene_request_context));
	array_init_size(&ctx->path_params, 8);
	ZVAL_UNDEF(&ctx->request_attr);
	ZVAL_UNDEF(&ctx->di_regs);
	ZVAL_UNDEF(&ctx->response_obj);
	ctx->request_bags_inited = 0;
	/* [GENE_PERF:2026-09-21 V3-4.1] cold block stays NULL here; it is
	 * materialized lazily by GENE_CTX_COLD() on first cold-field access and
	 * its zvals come up IS_UNDEF thanks to ecalloc. */
}
/* }}} */

/* {{{ gene_request_context_reset_path_params
 * [GENE_MEM:2026-04-24] With path_params inlined, reset is always an in-place
 * HashTable clean �� no emalloc branch, no pointer indirection. */
static zend_always_inline void gene_request_context_reset_path_params(gene_request_context *ctx) {
	zval *pp;
	if (UNEXPECTED(!ctx)) return;
	pp = &ctx->path_params;
	if (EXPECTED(Z_TYPE_P(pp) == IS_ARRAY)) {
		/* Fast path: live array �� just clear entries. If the backing
		 * HashTable has grown huge (e.g. a prior request stuffed 10k+
		 * params into it), drop it entirely so the next array_init
		 * starts at the minimum bucket footprint. Keeps Swoole worker
		 * RSS bounded across pathological requests. */
		if (UNEXPECTED(Z_ARRVAL_P(pp)->nTableSize > 128)) {
			zval_ptr_dtor(pp);
			array_init_size(pp, 8);
			return;
		}
		zend_hash_clean(Z_ARRVAL_P(pp));
		return;
	}
	if (Z_TYPE_P(pp) != IS_UNDEF) {
		zval_ptr_dtor(pp);
	}
	array_init_size(pp, 8);
}
/* }}} */

/* {{{ gene_ctx_reuse_lazy_array
 * [GENE_MEM:2026-06-19 M5] Recycle a lazily-initialized request-scope array
 * across reset() instead of destroying + re-array_init'ing it next request.
 * Mirrors gene_request_context_reset_path_params()'s "reuse small, drop large"
 * policy: an empty cleaned HashTable is observationally identical to a fresh
 * array_init for consumers that key/iterate it, so the only effect is one
 * fewer alloc/free pair per request on the common path. If a pathological
 * request ballooned the table (>128 buckets) we drop it back to IS_UNDEF so
 * the next lazy init starts at the minimum footprint �� keeping Swoole worker
 * RSS bounded exactly as the prior destroy-on-reset did. Unlike path_params,
 * these arrays are re-initialized on demand by their accessor (e.g.
 * gene_request_attr()), so we leave them UNDEF rather than eagerly re-init. */
static zend_always_inline void gene_ctx_reuse_lazy_array(zval *zv) {
	if (EXPECTED(Z_TYPE_P(zv) == IS_ARRAY)) {
		if (UNEXPECTED(Z_ARRVAL_P(zv)->nTableSize > 128)) {
			zval_ptr_dtor(zv);
			ZVAL_UNDEF(zv);
			return;
		}
		zend_hash_clean(Z_ARRVAL_P(zv));
		return;
	}
	if (Z_TYPE_P(zv) != IS_UNDEF) {
		zval_ptr_dtor(zv);
		ZVAL_UNDEF(zv);
	}
}
/* }}} */

/* {{{ gene_di_regs_tx_hygiene
 * [GENE_FIX:2026-08-18 4.3'] Transaction hygiene at the request boundary.
 * With PDO::ATTR_PERSISTENT (apistore's FPM config) the underlying
 * connection outlives the request in EG(persistent_list): if user code
 * opened a transaction and bailed without rollBack(), PHP object teardown
 * does NOT send ROLLBACK �� the next request reusing that connection would
 * inherit the open transaction and its row locks. Before di_regs (and with
 * it the Db handles) is destroyed, roll back any still-open transaction and
 * warn loudly. On non-persistent connections this rollback is a zero-cost
 * no-op safety net. */
static void gene_di_regs_tx_hygiene(zval *di_regs) {
	zend_string *key;
	zval *val;
	if (Z_TYPE_P(di_regs) != IS_ARRAY) {
		return;
	}
	ZEND_HASH_FOREACH_STR_KEY_VAL(Z_ARRVAL_P(di_regs), key, val) {
		zend_class_entry *ce;
		zval *pdo;
		if (Z_TYPE_P(val) != IS_OBJECT) {
			continue;
		}
		ce = Z_OBJCE_P(val);
		if (ce != gene_db_mysql_ce && ce != gene_db_sqlite_ce &&
			ce != gene_db_pgsql_ce && ce != gene_db_mssql_ce) {
			continue;
		}
		pdo = zend_read_property(ce, gene_strip_obj(val), ZEND_STRL("pdo"), 1, NULL);
		if (!pdo || Z_TYPE_P(pdo) != IS_OBJECT) {
			continue;
		}
		/* [GENE_FIX:2026-08-19 P1-4/N3] Shutdown tx hygiene, shared with the
		 * pool-return and driver free()/__destruct paths via
		 * gene_db_tx_hygiene(): save/restore pending exceptions around the
		 * window (requests typically end dirty BECAUSE of an uncaught
		 * exception), roll back BEFORE warning, and bypass the user error
		 * handler so a Laravel-style handler cannot hijack shutdown cleanup
		 * (audit/repro/tx_hygiene_error_handler.php). */
		{
			char who[192];
			snprintf(who, sizeof(who), "request ended on DI service \"%s\"",
				key ? ZSTR_VAL(key) : "?");
			gene_db_tx_hygiene(pdo, who);
		}
	} ZEND_HASH_FOREACH_END();
}
/* }}} */

/* {{{ gene_request_context_free_fields - shared cleanup for reset/destroy
 * preserve_for_reuse: 1 on reset() (request boundary for a recycled ctx) ��
 * path_params and request_attr are recycled in place rather than freed; 0 on
 * destroy() (pool release / worker exit) �� everything is fully freed.
 *
 * [GENE_MEM:2026-06-19 M5] Note on the char* fields (method/path/module/...):
 * buffer pooling for these was evaluated and deliberately NOT done. Readers
 * across the codebase test `if (ctx->module)` (pointer non-NULL) as the
 * "is-set" signal, so preserving a non-NULL buffer with stale content past
 * reset would silently leak the previous request's value into handlers that
 * don't re-set it. A stash-based scheme (move buffer aside on reset, reuse on
 * next set) preserves that contract but adds per-field stash+capacity state and
 * touches every assignment site for a ~100-200ns/req gain �� not worth the
 * surface area until it can be validated under ASAN. The arrays below are safe
 * to recycle because their accessors gate on IS_ARRAY/IS_UNDEF, not a pointer. */
static void gene_request_context_free_fields(gene_request_context *ctx, int preserve_for_reuse) {
	if (ctx->method) { efree(ctx->method); ctx->method = NULL; }
	ctx->method_len = 0;
	if (ctx->path) { efree(ctx->path); ctx->path = NULL; }
	ctx->path_len = 0;
	if (ctx->router_path) { if (ctx->router_path_owned) efree(ctx->router_path); ctx->router_path = NULL; }
	ctx->router_path_owned = 0;
	ctx->router_path_len = 0;
	/* [GENE_PERF:2026-09-20 V3-2.5] module/controller/action may point into
	 * the context-owned mca_buf slots �� pointer identity is the ownership
	 * tag, so only heap pointers are efree'd. */
	if (ctx->module) { if (ctx->module != ctx->mca_buf[0]) efree(ctx->module); ctx->module = NULL; }
	ctx->module_len = 0;
	if (ctx->controller) { if (ctx->controller != ctx->mca_buf[1]) efree(ctx->controller); ctx->controller = NULL; }
	ctx->controller_len = 0;
	if (ctx->action) { if (ctx->action != ctx->mca_buf[2]) efree(ctx->action); ctx->action = NULL; }
	ctx->action_len = 0;
	ctx->request_bags_inited = 0;
	/* [GENE_PERF:2026-09-21 V3-4.1] Cold-field cleanup runs only when the
	 * lazily-allocated block exists; a fresh/pooled ctx skips it entirely. */
	if (ctx->cold) {
		gene_ctx_cold *c = ctx->cold;
		if (c->child_views) { efree(c->child_views); c->child_views = NULL; }
		c->child_views_len = 0;
		if (c->lang) { efree(c->lang); c->lang = NULL; }
		c->lang_len = 0;
		if (c->log_file) { zend_string_release(c->log_file); c->log_file = NULL; }
		/* Unwind Request snapshots before request_attr is recycled/freed. */
		gene_request_stack_drain(ctx);
		if (Z_TYPE(c->request_json) != IS_UNDEF) {
			zval_ptr_dtor(&c->request_json);
			ZVAL_UNDEF(&c->request_json);
		}
		if (c->request_json_error) {
			zend_string_release(c->request_json_error);
			c->request_json_error = NULL;
		}
		c->request_json_state = 0;
		c->invoke_depth = 0;
		c->http_busy = 0;
		if (c->csp_nonce) {
			zend_string_release(c->csp_nonce);
			c->csp_nonce = NULL;
		}
	}
	if (!preserve_for_reuse) {
		/* [GENE_MEM:2026-04-24] Inlined path_params: dtor the HashTable
		 * only; the zval container itself lives with the struct. */
		if (Z_TYPE(ctx->path_params) != IS_UNDEF) {
			zval_ptr_dtor(&ctx->path_params);
			ZVAL_UNDEF(&ctx->path_params);
		}
	}
	/* [GENE_MEM:2026-06-19 M5] request_attr is set on virtually every request
	 * (any getVal/setVal of GET/POST/COOKIE/... routes through it), so on reset
	 * we recycle it in place instead of free+re-init �� saving one alloc/free
	 * pair per request on the hot path. The "drop if >128 buckets" guard inside
	 * gene_ctx_reuse_lazy_array() preserves the old RSS bound for pathological
	 * requests. On destroy (preserve_for_reuse==0) it is fully freed below.
	 * [GENE_MEM:2026-04-24 v5.5.8] The remaining request-scope arrays are fully
	 * destroyed (not just emptied) so backing storage that ballooned on a single
	 * pathological request (huge DI graph, view with thousands of vars) is
	 * returned to ZMM instead of lingering in the struct pool for the worker
	 * lifetime. They are re-array_init'd on first use next request. */
	if (preserve_for_reuse) {
		gene_ctx_reuse_lazy_array(&ctx->request_attr);
	} else if (Z_TYPE(ctx->request_attr) != IS_UNDEF) {
		zval_ptr_dtor(&ctx->request_attr);
		ZVAL_UNDEF(&ctx->request_attr);
	}
	/* [GENE_FIX:2026-08-18 4.3'] Roll back orphaned transactions BEFORE the
	 * DI registry (and its Db handles) is destroyed. */
	gene_di_regs_tx_hygiene(&ctx->di_regs);
	/* [GENE_FIX:2026-09-23 R4] Resolve leftover versionKeys pending buckets
	 * while the DI registry (and its "cache" component) is still reachable:
	 * committed-out-of-band buckets flush, still-open transactions discard. */
	if (ctx->cold) {
		gene_orm_version_pending_shutdown(&ctx->cold->orm_version_pending);
	}
	if (Z_TYPE(ctx->di_regs) != IS_UNDEF) {
		zval_ptr_dtor(&ctx->di_regs);
		ZVAL_UNDEF(&ctx->di_regs);
	}
	/* [GENE_FEATURE:2026-08-07 Di::alias] Alias map is request-scope, same
	 * lifetime policy as di_regs. */
	if (ctx->cold) {
		gene_ctx_cold *c = ctx->cold;
		if (Z_TYPE(c->di_alias) != IS_UNDEF) {
			zval_ptr_dtor(&c->di_alias);
			ZVAL_UNDEF(&c->di_alias);
		}
		c->di_class_keys = 0;
	}
	if (Z_TYPE(ctx->response_obj) != IS_UNDEF) {
		zval_ptr_dtor(&ctx->response_obj);
		ZVAL_UNDEF(&ctx->response_obj);
	}
	ctx->response_status = 0;
	ctx->response_ended = 0;
	/* [GENE_FIX:2026-08-07-5 N2] Stop latch lives in the ctx, so it is
	 * automatically re-armed for every request/coroutine that reuses it. */
	ctx->app_stopped = 0;
	if (ctx->cold) {
		gene_ctx_cold *c = ctx->cold;
		/* [GENE_FEATURE:2026-08-07 Benchmark mark/lap] */
		if (Z_TYPE(c->bench_marks) != IS_UNDEF) {
			zval_ptr_dtor(&c->bench_marks);
			ZVAL_UNDEF(&c->bench_marks);
		}
		if (Z_TYPE(c->view_vars) != IS_UNDEF) {
			zval_ptr_dtor(&c->view_vars);
			ZVAL_UNDEF(&c->view_vars);
		}
		/* [V3-4.1] merged per-driver SQL history {driver => rows}. */
		if (Z_TYPE(c->db_history) != IS_UNDEF) {
			zval_ptr_dtor(&c->db_history);
			ZVAL_UNDEF(&c->db_history);
		}
		/* [GENE_FEATURE:2026-08-08 ORM] Request-scoped model meta cache. */
		if (Z_TYPE(c->orm_meta) != IS_UNDEF) {
			zval_ptr_dtor(&c->orm_meta);
			ZVAL_UNDEF(&c->orm_meta);
		}
		if (Z_TYPE(c->orm_version_pending) != IS_UNDEF) {
			zval_ptr_dtor(&c->orm_version_pending);
			ZVAL_UNDEF(&c->orm_version_pending);
		}
		/* [GENE_FEATURE:2026-08-22] Gene\Context request bag. Recycle small
		 * tables on reset (M5); fully free on destroy. */
		if (preserve_for_reuse) {
			gene_ctx_reuse_lazy_array(&c->user_bag);
		} else if (Z_TYPE(c->user_bag) != IS_UNDEF) {
			zval_ptr_dtor(&c->user_bag);
			ZVAL_UNDEF(&c->user_bag);
		}
		if (Z_TYPE(c->http_curl) != IS_UNDEF) {
			zval_ptr_dtor(&c->http_curl);
			ZVAL_UNDEF(&c->http_curl);
		}
		if (Z_TYPE(c->http_stream_cb) != IS_UNDEF) {
			zval_ptr_dtor(&c->http_stream_cb);
			ZVAL_UNDEF(&c->http_stream_cb);
		}
		if (Z_TYPE(c->http_sse_cb) != IS_UNDEF) {
			zval_ptr_dtor(&c->http_sse_cb);
			ZVAL_UNDEF(&c->http_sse_cb);
		}
		c->http_sse_forward = 0;
		c->http_sse_done = 0;
		c->http_discard_body = 0;
		c->http_sse_leftover = NULL;
		c->http_body_buf = NULL;
		c->http_header_buf = NULL;
		c->log_level = 0;
		c->log_level_set = 0;
		c->view_scope_no = 0;
		/* [GENE_MEM:2026-04-24 #2] Reset Benchmark fields too. */
		c->bench_start = 0;
		c->bench_end = 0;
		c->bench_memory_start = 0;
		c->bench_memory_end = 0;
		if (!preserve_for_reuse) {
			/* [V3-4.1] destroy releases the cold block itself; reset keeps it
			 * so a pooled ctx pays the ecalloc only once. */
			efree(ctx->cold);
			ctx->cold = NULL;
		}
	}
}
/* }}} */
/* {{{ gene_request_context_reset */
void gene_request_context_reset(gene_request_context *ctx) {
	if (!ctx) return;
	gene_request_context_free_fields(ctx, 1);
	gene_request_context_reset_path_params(ctx);
}
/* }}} */

/* {{{ gene_request_context_destroy */
void gene_request_context_destroy(gene_request_context *ctx) {
	if (!ctx) return;
	gene_request_context_free_fields(ctx, 0);
}
/* }}} */

/* {{{ gene_request_context_pool_*
 * [GENE_PERF:2026-04-24] Bounded free-list of cleared gene_request_context
 * structs. Singly-linked via the struct's path_params.value.ptr slot, which
 * is guaranteed UNDEF at release time (free_fields clears it). Only used by
 * the Swoole coroutine hot path; FPM default_ctx is a singleton and never
 * enters the pool.
 *
 * Steady-state cost:
 *   - Acquire: 1 load + 1 branch + 1 store (no syscall, no emalloc).
 *   - Release: 1 load + 1 compare + 2 stores (no efree).
 *
 * Worst-case bound: ctx_pool_max (default 256) * sizeof(gene_request_context)
 * �� 256 * ~320B �� 80KB per worker �� negligible vs. a typical Swoole worker's
 * RSS. Pool overflow falls back to efree so memory never leaks. */
static zend_always_inline void **gene_ctx_pool_next_slot(gene_request_context *ctx) {
	/* Reuse path_params.value.ptr as the free-list link. Safe because a
	 * released context has path_params.u1.v.type == IS_UNDEF (ptr slot is
	 * scratch storage for the dead zval). */
	return (void **)&Z_PTR(ctx->path_params);
}

gene_request_context *gene_request_context_pool_acquire(void) {
	gene_request_context *ctx = (gene_request_context *)GENE_G(ctx_pool_head);
	if (ctx) {
		GENE_G(ctx_pool_hit)++;
		void **slot = gene_ctx_pool_next_slot(ctx);
		GENE_G(ctx_pool_head) = *slot;
		if (GENE_G(ctx_pool_size) > 0) {
			GENE_G(ctx_pool_size)--;
		}
		/* [GENE_PERF:2026-04-24 v5.5.8] path_params' value.ptr slot was
		 * used as the free-list link while on the pool. array_init_size
		 * below completely overwrites the zval (sets type=IS_ARRAY and
		 * stores the HashTable pointer), so the prior "*slot = NULL"
		 * scrub is redundant �� removed to shave one store per acquire.
		 * All remaining fields are guaranteed NULL/UNDEF/zero by the
		 * caller-invoked destroy() that precedes every pool release. */
		array_init_size(&ctx->path_params, 8);
		/* The ZVAL_UNDEF assignments below are identity ops for a
		 * freshly-destroyed ctx �� type is already 0 (IS_UNDEF) thanks
		 * to gene_request_context_destroy() setting each to UNDEF.
		 * Under -O2 the compiler folds them into a single cache-line
		 * store pair; under -O0/-O1 they are redundant writes. Keep
		 * them only in debug builds as executable documentation of
		 * the pool invariant. [GENE_PERF:2026-05-04 #17] */
#ifndef NDEBUG
		ZVAL_UNDEF(&ctx->request_attr);
		ZVAL_UNDEF(&ctx->di_regs);
		ZVAL_UNDEF(&ctx->response_obj);
		if (ctx->cold) {
			ZVAL_UNDEF(&ctx->cold->view_vars);
			ZVAL_UNDEF(&ctx->cold->db_history);
			ZVAL_UNDEF(&ctx->cold->di_alias);
			ZVAL_UNDEF(&ctx->cold->bench_marks);
			ZVAL_UNDEF(&ctx->cold->orm_meta);
			ZVAL_UNDEF(&ctx->cold->orm_version_pending);
			ZVAL_UNDEF(&ctx->cold->request_json);
		}
#endif
		/* [V3-4.1] A pooled ctx reaches here post-destroy() with cold==NULL;
		 * do NOT materialize the block just to zero scalars. If a future path
		 * ever recycles a ctx carrying cold, reset lazily only then. */
		if (ctx->cold) {
			ctx->cold->view_scope_no = 0;
			ctx->cold->log_level = 0;
			ctx->cold->log_level_set = 0;
		}
		return ctx;
	}
	GENE_G(ctx_pool_miss)++;
	ctx = ecalloc(1, sizeof(gene_request_context));
	gene_request_context_init(ctx);
	return ctx;
}

void gene_request_context_pool_release(gene_request_context *ctx) {
	zend_long cap;
	void **slot;
	if (!ctx) return;
	cap = GENE_G(ctx_pool_max) > 0 ? GENE_G(ctx_pool_max) : 256;
	if (GENE_G(ctx_pool_size) >= cap) {
		/* Pool full: free outright. All fields already cleared by the
		 * caller via gene_request_context_destroy(). */
		efree(ctx);
		return;
	}
	slot = gene_ctx_pool_next_slot(ctx);
	*slot = GENE_G(ctx_pool_head);
	GENE_G(ctx_pool_head) = ctx;
	GENE_G(ctx_pool_size)++;
}

void gene_request_context_pool_drain(void) {
	void *head = GENE_G(ctx_pool_head);
	while (head) {
		gene_request_context *ctx = (gene_request_context *)head;
		void **slot = gene_ctx_pool_next_slot(ctx);
		head = *slot;
		efree(ctx);
	}
	GENE_G(ctx_pool_head) = NULL;
	GENE_G(ctx_pool_size) = 0;
}

/* {{{ gene_request_context_pool_prewarm
 * [GENE_PERF:2026-04-24 #2] Populate the context pool up to count entries
 * (bounded by ctx_pool_max). Contexts are built in the "already-destroyed"
 * steady state �� all zvals UNDEF, all string pointers NULL �� so the next
 * acquire skips zero-init and only pays for path_params' array_init.
 *
 * Idempotent: safe to call repeatedly; only tops up the delta.
 * Swoole workflow:
 *   Server::onWorkerStart { \Gene\Application::getInstance()->prewarmCtxPool(); }
 * absorbs the cold-start allocator pressure BEFORE the first request hits.
 *
 * FPM mode is a no-op: default_ctx is a singleton that doesn't use the pool.
 */
zend_long gene_request_context_pool_prewarm(zend_long count) {
	zend_long cap;
	zend_long added = 0;
	gene_request_context *ctx;
	void **slot;

	if (GENE_G(runtime_type) < 2) {
		return 0;
	}
	cap = GENE_G(ctx_pool_max) > 0 ? GENE_G(ctx_pool_max) : 256;
	if (count <= 0 || count > cap) {
		count = cap;
	}
	while (GENE_G(ctx_pool_size) < count) {
		ctx = (gene_request_context *)ecalloc(1, sizeof(gene_request_context));
		/* The struct is zero-memset by ecalloc; all zvals are IS_UNDEF
		 * (type=0), all string pointers NULL, all scalars 0 �� exactly
		 * the post-destroy() invariant the acquire path expects. */
		slot = gene_ctx_pool_next_slot(ctx);
		*slot = GENE_G(ctx_pool_head);
		GENE_G(ctx_pool_head) = ctx;
		GENE_G(ctx_pool_size)++;
		added++;
	}
	return added;
}
/* }}} */

/* {{{ gene_co_context_dtor - destructor for co_contexts HashTable entries */
static void gene_co_context_dtor(zval *zv) {
	gene_request_context *ctx = (gene_request_context *)Z_PTR_P(zv);
	if (ctx) {
		if (GENE_G(current_ctx) == ctx) {
			GENE_G(current_ctx) = NULL;
			GENE_G(current_cid) = -1;
			GENE_G(current_vm_stack) = NULL;
		}
		gene_request_context_destroy(ctx);
		/* [GENE_PERF:2026-04-24] Recycle the struct through the pool to
		 * amortize allocator traffic across the next wave of coroutines.
		 * Overflow naturally falls back to efree inside _release(). */
		gene_request_context_pool_release(ctx);
	}
}
/* }}} */

/* {{{ gene_init_co_contexts */
void gene_init_co_contexts(void) {
	if (!GENE_G(co_contexts)) {
		ALLOC_HASHTABLE(GENE_G(co_contexts));
		/* [GENE_PERF:2026-04-24 #2] 8 �� 32 to skip rehashes on the first
		 * wave of Swoole coroutines. See RINIT for detailed rationale. */
		zend_hash_init(GENE_G(co_contexts), 32, NULL, gene_co_context_dtor, 0);
	}
}
/* }}} */

/* {{{ gene_swoole_co_exists_resolve �� one-shot lazy resolve of exists()
 * Populates GENE_G(swoole_co_exists_func) and/or the dlsym C-API for
 * get_by_cid. Returns non-zero if either liveness-check path is available.
 * [GENE_AUDIT:2026-07-03 T1#2] Also triggers dlsym resolution for the
 * C-API fast path so the sweep can use it even without the PHP exists(). */
static int gene_swoole_co_exists_resolve(void) {
	if (!GENE_G(swoole_co_exists_resolved)) {
		zend_class_entry *co_ce = gene_lookup_class_str(ZEND_STRL("swoole\\coroutine"));
		if (co_ce) {
			GENE_G(swoole_co_exists_func) = zend_hash_str_find_ptr(
				&co_ce->function_table, ZEND_STRL("exists"));
		}
		GENE_G(swoole_co_exists_resolved) = 1;
	}
	/* [GENE_PERF:2026-07-03 T1#2] Also ensure the dlsym C-API is resolved. */
	if (UNEXPECTED(!gene_swoole_co_get_by_cid_resolved)) {
		gene_resolve_getcid_capi();
	}
	return (GENE_G(swoole_co_exists_func) != NULL) || (gene_swoole_co_get_by_cid_capi != NULL);
}
/* }}} */

/* {{{ gene_swoole_co_exists
 * Returns 1 if coroutine cid is still alive, 0 if known-dead, -1 if unknown
 * (Swoole not loaded / no exists() API). Assumes the resolver has been
 * warmed up by gene_swoole_co_exists_resolve() �� cheap inner loop.
 */
static int gene_swoole_co_exists(zend_long cid) {
	/* [GENE_PERF:2026-07-03 T1#2] Prefer the dlsym C-API: get_by_cid returns
	 * a Coroutine* (non-null = alive, null = dead/unknown) in a few ns,
	 * avoiding a zend_call_known_function per entry during sweep. */
	if (UNEXPECTED(!gene_swoole_co_get_by_cid_resolved)) {
		gene_resolve_getcid_capi();
	}
	if (gene_swoole_co_get_by_cid_capi) {
		void *co = gene_swoole_co_get_by_cid_capi((long)cid);
		return co ? 1 : 0;
	}

	/* Fallback: PHP method call via cached zend_function. */
	zval cid_zv, retval;
	int res = -1;

	if (!GENE_G(swoole_co_exists_func)) {
		return -1;
	}
	ZVAL_LONG(&cid_zv, cid);
	ZVAL_UNDEF(&retval);
	zend_call_known_function(GENE_G(swoole_co_exists_func), NULL,
		GENE_G(swoole_co_exists_func)->common.scope, &retval, 1, &cid_zv, NULL);
	if (Z_TYPE(retval) == IS_TRUE) {
		res = 1;
	} else if (Z_TYPE(retval) == IS_FALSE) {
		res = 0;
	}
	if (Z_TYPE(retval) != IS_UNDEF) {
		zval_ptr_dtor(&retval);
	}
	return res;
}
/* }}} */

/* {{{ gene_co_contexts_sweep
 * Reclaim memory from dead-coroutine entries in GENE_G(co_contexts).
 *
 * Called from the slow path of gene_request_ctx() when the table size is
 * at or above the configured cap (gene.co_contexts_max, default 1024).
 *
 * If Swoole\Coroutine::exists() is available, probe each non-current cid and
 * drop only entries the runtime reports as dead. The configured cap is a
 * cleanup trigger, not permission to evict live request state: deleting a
 * live context causes that coroutine to be recreated and loses its state.
 *
 * Never touches GENE_G(current_ctx) / GENE_G(current_cid).
 */
void gene_co_contexts_sweep(void) {
	HashTable *ht = GENE_G(co_contexts);
	zend_ulong idx;
	zend_ulong cur_cid;
	/* [GENE_PERF:2026-07-30 L2] Stack-batched victim collection (256/batch)
	 * instead of emalloc(sizeof(zend_ulong) * total): with a large cap (e.g.
	 * 8192) the old code transiently allocated ~64KB per sweep. Batches are
	 * flushed (deleted) as they fill. Deleting only already-visited buckets
	 * while iterating is safe: ZEND_HASH_FOREACH advances monotonically over
	 * arData and zend_hash_index_del never repacks, so positions behind the
	 * iterator are never revisited. */
	zend_ulong victims[256];
	uint32_t victim_count = 0;
	uint32_t total;
	uint32_t cap;
	uint32_t i;
	int have_exists;
	uint64_t started_us;

	if (!ht) return;
	total = zend_hash_num_elements(ht);
	if (total < 16) return; /* not worth the walk */
	started_us = gene_hrtime();
	GENE_G(co_contexts_sweep_count)++;
	GENE_G(co_contexts_sweep_scanned) += total;

	cap = (uint32_t)(GENE_G(co_contexts_max) > 0 ? GENE_G(co_contexts_max) : 1024);
	cur_cid = (GENE_G(current_cid) >= 0) ? (zend_ulong)GENE_G(current_cid) : ~(zend_ulong)0;

	/* Precise eviction via Swoole\Coroutine::exists (if present). */
	have_exists = gene_swoole_co_exists_resolve();
	if (have_exists) {
		ZEND_HASH_FOREACH_NUM_KEY(ht, idx) {
			if (idx == cur_cid) continue;
			if (gene_swoole_co_exists((zend_long)idx) == 0) {
				victims[victim_count++] = idx;
				if (victim_count == 256) {
					for (i = 0; i < victim_count; i++) {
						zend_hash_index_del(ht, victims[i]);
					}
					victim_count = 0;
				}
			}
		} ZEND_HASH_FOREACH_END();
		for (i = 0; i < victim_count; i++) {
			zend_hash_index_del(ht, victims[i]);
		}
		victim_count = 0;
	}

	total = zend_hash_num_elements(ht);
	if (total > cap && !GENE_G(co_contexts_cap_warned)) {
		php_error_docref(NULL, E_WARNING,
			"Gene: co_contexts remains above gene.co_contexts_max after dead-context sweep; preserving live coroutine state");
		GENE_G(co_contexts_cap_warned) = 1;
	}
	GENE_G(co_contexts_sweep_us) += (gene_hrtime() - started_us) / 1000;
}
/* }}} */

/* {{{ gene_co_contexts_probe
 * [GENE_FIX:2026-12-06] Incremental dead-context reclaim on every new ctx
 * allocation, independent of the soft cap and the 16-entry sweep floor: probe
 * at most GENE_CO_PROBE_BUDGET buckets from a resume cursor with
 * Swoole\Coroutine::exists and drop dead ones. Coroutines that exit without
 * cleanup(true) (and with auto-cleanup off) are thus reclaimed round-robin at
 * O(1) cost per allocation instead of lingering until the cap is reached. */
#define GENE_CO_PROBE_BUDGET 4
#define GENE_CO_PROBE_SLOTS 16
static void gene_co_contexts_probe(void) {
	HashTable *ht = GENE_G(co_contexts);
	zend_ulong victims[GENE_CO_PROBE_BUDGET];
	uint32_t n = 0, probed = 0, visited = 0, used, idx, i;
	zend_ulong cur_cid, h;
	zend_string *skey;
	zval *zv;
	HashPosition pos;
	if (!ht || zend_hash_num_elements(ht) == 0 || !gene_swoole_co_exists_resolve()) {
		return;
	}
	used = ht->nNumUsed;
	cur_cid = (GENE_G(current_cid) >= 0) ? (zend_ulong)GENE_G(current_cid) : ~(zend_ulong)0;
	/* Raw-slot cursor (gene_ht_slot handles packed tables): at most
	 * GENE_CO_PROBE_SLOTS slots touched and GENE_CO_PROBE_BUDGET liveness
	 * probes per allocation, so the cost is O(1) even on sparse tables. */
	pos = GENE_G(co_contexts_probe_pos);
	while (probed < GENE_CO_PROBE_BUDGET && visited < GENE_CO_PROBE_SLOTS && visited < used) {
		if (pos >= used) {
			pos = 0;
		}
		idx = pos++;
		visited++;
		if (gene_ht_slot(ht, idx, &skey, &h, &zv) && !skey && h != cur_cid) {
			probed++;
			if (gene_swoole_co_exists((zend_long)h) == 0) {
				victims[n++] = h;
			}
		}
	}
	GENE_G(co_contexts_probe_pos) = pos;
	for (i = 0; i < n; i++) {
		zend_hash_index_del(ht, victims[i]);
	}
	GENE_G(co_contexts_probe_reclaimed) += n;
}
/* }}} */

/* {{{ gene_swoole_defer_resolve �� one-shot lazy resolve of Swoole\Coroutine::defer
 * [GENE_FEATURE:2026-07-30 F1] Swoole\Coroutine is an internal class with
 * process-lifetime function entries, so caching defer's zend_function* in
 * per-thread globals is safe (same argument as swoole_getcid_func). */
static int gene_swoole_defer_resolve(void) {
	if (!GENE_G(swoole_defer_resolved)) {
		zend_class_entry *co_ce = gene_lookup_class_str(ZEND_STRL("swoole\\coroutine"));
		if (co_ce) {
			GENE_G(swoole_defer_func) = zend_hash_str_find_ptr(
				&co_ce->function_table, ZEND_STRL("defer"));
		}
		GENE_G(swoole_defer_resolved) = 1;
	}
	return GENE_G(swoole_defer_func) != NULL;
}
/* }}} */

/* {{{ gene_swoole_auto_cleanup_register
 * [GENE_FEATURE:2026-07-30 F1] Register a one-shot Swoole\Coroutine::defer
 * that returns this coroutine's ctx when the coroutine ends. Called once
 * per ctx allocation (gene.swoole_auto_cleanup=1 only) �� not per request
 * and not per ctx access. The callable is the name of the internal
 * function gene_auto_cleanup_defer: process-lifetime, no closure
 * allocation, no cross-request pointer hazards. */
static void gene_swoole_auto_cleanup_register(void) {
	zval callable_zv, ret;
	if (!gene_swoole_defer_resolve()) {
		/* [GENE_AUDIT:2026-07-30 D4] Defer unavailable (old Swoole): the
		 * auto-cleanup backstop then only covers the Application::run()
		 * fallback �� coroutines that never pass through run() (Timer tick,
		 * task workers, user-spawned) still require manual cleanup(true).
		 * Surface this once per worker instead of silently degrading. */
		if (!GENE_G(swoole_defer_notice_sent)) {
			php_error_docref(NULL, E_NOTICE,
				"Gene: Swoole\\Coroutine::defer unavailable; gene.swoole_auto_cleanup only covers Application::run(), other coroutines still need manual cleanup(true)");
			GENE_G(swoole_defer_notice_sent) = 1;
		}
		return;
	}
	ZVAL_STRING(&callable_zv, "gene_auto_cleanup_defer");
	ZVAL_UNDEF(&ret);
	zend_call_known_function(GENE_G(swoole_defer_func), NULL,
		GENE_G(swoole_defer_func)->common.scope, &ret, 1, &callable_zv, NULL);
	zval_ptr_dtor(&callable_zv);
	if (!Z_ISUNDEF(ret)) {
		zval_ptr_dtor(&ret);
	}
	GENE_G(swoole_auto_cleanup_defers)++;
}
/* }}} */

/* {{{ gene_request_ctx */
gene_request_context *gene_request_ctx_slow(void) {
	gene_request_context *ctx;
	zend_long cid;
	int have_ctx_lookup = 0; /* v5.5.8: set when second-chance already did the hash probe */

	/* Fast path: FPM mode �� no coroutine overhead */
	if (EXPECTED(GENE_G(runtime_type) < 2)) {
		return &GENE_G(default_ctx);
	}
	/* [GENE_PERF:2026-04-17] Ultra-fast path: same vm_stack pointer ? same coroutine.
	 * Swoole saves/restores EG(vm_stack) on every coroutine switch, so identity holds
	 * as long as we haven't yielded. This skips the Swoole getcid() PHP call entirely
	 * for every GENE_REQ() access inside a non-yielding C call chain (the common case). */
	if (EXPECTED(GENE_G(current_ctx) != NULL && GENE_G(current_vm_stack) == (void *)EG(vm_stack))) {
		/* [GENE_FIX:2026-12-06] A coroutine that exits without cleanup leaves
		 * current_vm_stack pointing at its freed stack; the next new coroutine
		 * commonly receives the same address and would silently inherit the
		 * dead coroutine's ctx (later reclaimed by probe/sweep). Confirm the
		 * cid via the few-ns C-API when available. */
		if (EXPECTED(gene_swoole_getcid_capi == NULL
				|| (zend_long)gene_swoole_getcid_capi() == GENE_G(current_cid)
				|| GENE_G(current_cid) == -2)) {
			return GENE_G(current_ctx);
		}
	}
	/* Slow path: resolve coroutine id via Swoole */
	cid = gene_get_coroutine_id();
	ctx = NULL;
	/* [GENE_FIX:2026-04-24 v5.5.8] Second-chance fast path �� cid matches cached one.
	 * CRITICAL: When a coroutine dies without cleanup() and Swoole reuses its cid,
	 * blindly trusting current_cid would return the previous coroutine's ctx. We
	 * must verify the cached ctx is still the authoritative binding for this cid
	 * by consulting co_contexts. This turns a sub-nanosecond compare-only check
	 * into compare + single O(1) hash probe �� still far cheaper than getcid()
	 * (which already ran above) and absolutely required for correctness.
	 *
	 * When second-chance hits, we reuse the freshly-fetched ctx pointer below
	 * (have_ctx_lookup=1) so the full-resolve path skips one redundant
	 * hash probe even on cid-reuse / evicted-binding paths. */
	if (EXPECTED(GENE_G(current_ctx) != NULL && cid >= 0
			&& cid == GENE_G(current_cid)
			&& GENE_G(co_contexts) != NULL)) {
		ctx = zend_hash_index_find_ptr(GENE_G(co_contexts), (zend_ulong)cid);
		have_ctx_lookup = 1;
		if (EXPECTED(ctx == GENE_G(current_ctx))) {
			GENE_G(current_vm_stack) = (void *)EG(vm_stack);
			return ctx;
		}
		/* Identity mismatch: cid reused, or ctx silently evicted by sweep.
		 * Invalidate the stale cache and fall through �� ctx now holds the
		 * new live binding (or NULL if none exists, in which case we
		 * allocate below). */
		GENE_G(current_ctx) = NULL;
		GENE_G(current_cid) = -1;
		GENE_G(current_vm_stack) = NULL;
	}
	gene_init_co_contexts();
	if (UNEXPECTED(cid < 0)) {
		if (!GENE_G(resident_ctx)) {
			GENE_G(resident_ctx) = gene_request_context_pool_acquire();
		}
		GENE_G(current_cid) = -2;
		GENE_G(current_ctx) = GENE_G(resident_ctx);
		GENE_G(current_vm_stack) = (void *)EG(vm_stack);
		return GENE_G(resident_ctx);
	}
	if (!have_ctx_lookup) {
		ctx = zend_hash_index_find_ptr(GENE_G(co_contexts), (zend_ulong)cid);
	}
	if (!ctx) {
		/* [GENE_MEM:2026-04-23] Soft cap + probabilistic sweep. In Swoole
		 * long-running workers users sometimes forget to defer cleanup();
		 * without a backstop co_contexts would grow unboundedly. We run
		 * the sweep only when the cap is hit, so the steady-state cost
		 * is zero for well-behaved apps.
		 * [GENE_AUDIT:2026-07-03 P3] co_contexts_max=0 previously meant
		 * "unlimited" �� sweep never fired, leading to unbounded growth on
		 * misconfiguration. Now 0 is treated as "use default 1024", matching
		 * gene_co_contexts_sweep()'s own fallback. */
		zend_long eff_cap = (GENE_G(co_contexts_max) > 0) ? GENE_G(co_contexts_max) : 1024;
		if (UNEXPECTED((zend_long)zend_hash_num_elements(GENE_G(co_contexts)) >= eff_cap)) {
			/* [GENE_PERF:2026-07-30 M1] Sweep cooldown. Previously every new
			 * ctx allocation at/above the cap triggered a full O(N) sweep;
			 * when active coroutines persistently outnumber the cap (undersized
			 * co_contexts_max, or leaked cleanup with long-lived coroutines)
			 * nothing is reclaimed and the NEXT allocation re-triggers the
			 * scan �� O(N^2) amplification and p99 spikes under coroutine
			 * storms. Now a sweep runs only when cap/4 new ctx allocations
			 * happened since the last sweep, or the table grew by cap/4 past
			 * the level recorded at the last sweep; blocked triggers are
			 * counted in co_contexts_sweep_skipped for observability. The
			 * total<16 floor stays inside gene_co_contexts_sweep() and is
			 * unchanged. */
			zend_ulong cur_count = zend_hash_num_elements(GENE_G(co_contexts));
			zend_long cooldown = eff_cap >> 2;
			if (cooldown < 1) cooldown = 1;
			if (GENE_G(co_ctx_allocs_since_sweep) >= (zend_ulong)cooldown
					|| cur_count >= GENE_G(co_contexts_sweep_mark) + (zend_ulong)cooldown) {
				GENE_G(co_ctx_allocs_since_sweep) = 0;
				gene_co_contexts_sweep();
				/* [GENE_AUDIT:2026-07-30 D2] Record the POST-sweep table size
				 * as the mark, not the pre-sweep one. Recording cur_count
				 * (pre-sweep) permanently blunted the growth trigger: after a
				 * sweep reclaims dead entries the table sits far below the
				 * mark, so "grew by cap/4 past the mark" would never fire
				 * again and the cooldown degraded to the allocs-only
				 * condition. */
				GENE_G(co_contexts_sweep_mark) = zend_hash_num_elements(GENE_G(co_contexts));
			} else {
				GENE_G(co_contexts_sweep_skipped)++;
			}
		} else {
			gene_co_contexts_probe();
		}
		/* [GENE_FIX:2026-12-06] Swoole has no per-request RSHUTDOWN: drive the
		 * throttled (1/s) business-partition TTL reclaim from here instead. */
		gene_memory_expiry_reclaim();
		/* [GENE_PERF:2026-04-24] Acquire from the struct pool when available;
		 * ecalloc only when the pool is empty. In Swoole steady state this
		 * eliminates the per-coroutine-spawn allocator round trip. */
		ctx = gene_request_context_pool_acquire();
		zend_hash_index_update_ptr(GENE_G(co_contexts), (zend_ulong)cid, ctx);
		GENE_G(co_ctx_allocs_since_sweep)++;
		if ((zend_ulong)zend_hash_num_elements(GENE_G(co_contexts)) > GENE_G(co_contexts_watermark)) {
			GENE_G(co_contexts_watermark) = zend_hash_num_elements(GENE_G(co_contexts));
		}
		/* [GENE_FEATURE:2026-07-30 F1] Bind ctx lifetime to coroutine lifetime:
		 * register a one-shot defer per ctx allocation so the ctx is returned
		 * even when userland forgets cleanup(). Stale defers from earlier ctx
		 * generations of the same coroutine are harmless �� the delete in the
		 * defer callback is idempotent. */
		if (GENE_G(swoole_auto_cleanup)) {
			gene_swoole_auto_cleanup_register();
		}
	}
	GENE_G(current_cid) = cid;
	GENE_G(current_ctx) = ctx;
	GENE_G(current_vm_stack) = (void *)EG(vm_stack);
	return ctx;
}
/* }}} */

/* {{{ php_gene_init_globals
 */
static void php_gene_init_globals() {
	GENE_G(app_root) = NULL;
	GENE_G(app_root_len) = 0;
	GENE_G(app_view) = NULL;
	GENE_G(app_ext) = NULL;
	GENE_G(app_view_len) = 0;
	GENE_G(app_ext_len) = 0;
	GENE_G(app_key) = NULL;
	GENE_G(app_key_len) = 0;
	GENE_G(auto_load_fun) = NULL;
	GENE_G(config_cache_key) = NULL;
	GENE_G(config_cache_key_len) = 0;
	memset(&GENE_G(default_ctx), 0, sizeof(gene_request_context));
	GENE_G(resident_ctx) = NULL;
	GENE_G(co_contexts) = NULL;
	GENE_G(current_ctx) = NULL;
	GENE_G(current_cid) = -1;
	GENE_G(current_vm_stack) = NULL;
	GENE_G(swoole_getcid_func) = NULL;
	GENE_G(swoole_getcid_resolved) = 0;
	GENE_G(swoole_co_exists_func) = NULL;
	GENE_G(swoole_co_exists_resolved) = 0;
	/* [GENE_PERF:2026-04-24] Context struct pool init. */
	GENE_G(ctx_pool_head) = NULL;
	GENE_G(ctx_pool_size) = 0;
	GENE_G(ctx_pool_hit) = 0;
	GENE_G(ctx_pool_miss) = 0;
	GENE_G(co_contexts_watermark) = 0;
	GENE_G(co_contexts_sweep_count) = 0;
	GENE_G(co_contexts_sweep_scanned) = 0;
	GENE_G(co_contexts_sweep_us) = 0;
	GENE_G(co_contexts_cap_warned) = 0;
	/* [GENE_PERF:2026-07-30 M1] Sweep cooldown state. */
	GENE_G(co_ctx_allocs_since_sweep) = 0;
	GENE_G(co_contexts_sweep_mark) = 0;
	GENE_G(co_contexts_sweep_skipped) = 0;
	GENE_G(co_contexts_probe_pos) = 0;
	GENE_G(co_contexts_probe_reclaimed) = 0;
	/* [GENE_FEATURE:2026-07-30 F1] swoole_auto_cleanup itself comes from
	 * php.ini �� do NOT zero it here (same rule as ctx_pool_prewarm). */
	GENE_G(swoole_defer_func) = NULL;
	GENE_G(swoole_defer_resolved) = 0;
	/* [GENE_AUDIT:2026-07-30 D4] */
	GENE_G(swoole_defer_notice_sent) = 0;
	GENE_G(swoole_auto_cleanup_defers) = 0;
	GENE_G(swoole_auto_cleanup_reclaimed) = 0;
	/* [GENE_FEATURE:2026-09-12] handleSwoole ownership + env once-flag. */
	GENE_G(swoole_handle_depth) = 0;
	GENE_G(env_fallback_warned) = 0;
	GENE_G(pool_decls) = NULL;
	GENE_G(run_depth) = 0;
	/* [GENE_FEATURE:2026-08-06 F1-6] */
	GENE_G(forward_depth) = 0;
	/* [GENE_AUDIT:2026-07-30 L1] */
	GENE_G(redis_pool_cas_abandoned) = 0;
	GENE_G(redis_pool_cas_warned) = 0;
	/* [GENE_AUDIT:2026-08-06 C1] */
	GENE_G(db_pool_cas_abandoned) = 0;
	GENE_G(db_pool_cas_warned) = 0;
	/* [GENE_FEATURE:2026-08-06 F1-7] */
	GENE_G(db_pool_get_timeout) = 0;
	GENE_G(redis_pool_get_timeout) = 0;
	GENE_G(db_pool_idle_miss) = 0;
	GENE_G(redis_pool_idle_miss) = 0;
	GENE_G(db_pool_pid_mismatch) = 0;
	GENE_G(redis_pool_pid_mismatch) = 0;
	GENE_G(memory_cache_hit) = 0;
	GENE_G(memory_cache_miss) = 0;
	/* [GENE_FIX:2026-08-07-5 N3] */
	GENE_G(memory_expiry_sweep_ctr) = 0;
	GENE_G(memory_expiry_sweep_pos)[0] = 0;
	GENE_G(memory_expiry_sweep_pos)[1] = 0;
	GENE_G(memory_expiry_sweep_last) = 0;
	/* [GENE_FIX:2026-08-23 UAF-1] cache_reserve comes from php.ini �� do NOT
	 * zero it here (same rule as ctx_pool_prewarm / cache_easy_ttl). */
	GENE_G(cache_business_dirty) = 0;
	GENE_G(framework_cache_dirty) = 0;
	/* [GENE_FEATURE:2026-07-30 F2] */
	GENE_G(request_count) = 0;
	GENE_G(request_error_count) = 0;
	/* [GENE_FEATURE:2026-08-07 Application::stop] app_stopped now lives in
	 * gene_request_context (see gene.h), no module-global state to init. */
	/* [GENE_FEATURE:2026-07-30 F5] */
	GENE_G(validate_ext) = NULL;
	/* [GENE_FEATURE:2026-07-30 F6] cache_easy_ttl comes from php.ini ��
	 * do NOT zero it here (same rule as ctx_pool_prewarm). */
	GENE_G(cache_easy_expired) = 0;
	GENE_G(cache_easy_evicted) = 0;
	/* [GENE_FEATURE:2026-08-07 F1-7b] slow_query_ms comes from php.ini ��
	 * do NOT zero it here (same rule as cache_easy_ttl). */
	GENE_G(db_slow_query_count) = 0;
	/* ctx_pool_prewarm is populated by PHP_INI loader before MINIT, so do
	 * NOT zero it here �� doing so would clobber the user's php.ini value.
	 * (Leaving the field alone is safe: globals are zeroed by GINIT.) */
	GENE_G(autoload_registered) = 0;
	GENE_G(worker_ready) = 0;
	GENE_G(fn_cache) = NULL;
	/* [GENE_PERF:2026-06-19 P3] Precompiled-dispatch cache is lazily allocated
	 * on first dispatch (Swoole, post-workerReady). route_precompile comes from
	 * php.ini, so �� like ctx_pool_prewarm �� it must NOT be zeroed here. */
	GENE_G(route_pc) = NULL;
	GENE_G(route_pc_generation) = 0;
	GENE_G(route_pc_retired) = NULL;
	GENE_G(route_pc_retired_count) = 0;
	GENE_G(cache) = NULL;
	GENE_G(business_cache) = NULL;
	GENE_G(cache_easy) = NULL;
	GENE_G(cache_expiry) = NULL;
	GENE_G(business_cache_expiry) = NULL;
	/* [GENE_MEM:2026-06-19 M1] LRU tracking set is lazily allocated on the
	 * first business write; cache_max_items is loaded from php.ini before
	 * MINIT so we must NOT zero it here (same rule as ctx_pool_prewarm). */
	GENE_G(cache_lru) = NULL;
	gene_rwlock_init(&GENE_G(cache_lock));
	gene_rwlock_init(&GENE_G(business_cache_lock));
	/* [GENE_SEC:2026-11-01 S1] Trusted-proxy compiled table. INI strings
	 * (trusted_proxies/trusted_headers/trust_proto_ini/jsonp_enabled) are
	 * populated by the PHP_INI loader and must NOT be touched here; the
	 * pemalloc'd compiled state is worker-lifetime and starts empty. */
	GENE_G(trust_cidrs) = NULL;
	GENE_G(trust_cidr_n) = 0;
	GENE_G(trust_hdrs) = NULL;
	GENE_G(trust_hdr_n) = 0;
	GENE_G(trust_compiled) = 0;
	GENE_G(trust_proto) = 0;
	GENE_G(trust_sig) = NULL;
	GENE_G(trust_xfp_warned) = 0;
	GENE_G(password_dummy) = NULL;
	/* [GENE_PERF:2026-11-04 V3] Counters and lazily-built V3 state. The INI
	 * switches (route_eval_compile / memory_business_zero_copy /
	 * cache_fill_wait_ms / http_keepalive) come from php.ini — not zeroed. */
	GENE_G(route_eval_calls) = 0;
	GENE_G(route_eval_bytes) = 0;
	GENE_G(route_eval_compiled) = 0;
	GENE_G(route_error_eval_calls) = 0;
	GENE_G(route_dispatch_direct) = 0;
	GENE_G(route_dispatch_closure) = 0;
	GENE_G(memory_business_copy_calls) = 0;
	GENE_G(memory_business_copy_bytes) = 0;
	GENE_G(memory_business_borrow_calls) = 0;
	GENE_G(validate_regex_calls) = 0;
	GENE_G(http_php_calls) = 0;
	GENE_G(cache_fill_calls) = 0;
	GENE_G(cache_fill_concurrent_max) = 0;
	GENE_G(cache_fill_coalesced) = 0;
	GENE_G(memory_business_borrowed) = 0;
	GENE_G(memory_business_retired) = NULL;
	GENE_G(memory_business_retired_items) = 0;
	GENE_G(cache_inflight) = NULL;
	memset(GENE_G(cache_method_ce), 0, sizeof(GENE_G(cache_method_ce)));
	memset(GENE_G(cache_method_fn), 0, sizeof(GENE_G(cache_method_fn)));
	gene_memory_init();
}
/* }}} */

/* {{{ php_gene_close_request_globals
 */
static void php_gene_close_request_globals() {
	/* fn_cache / validate_ext are ALLOC_HASHTABLE (request allocator).
	 * Swoole worker exit still runs PHP RSHUTDOWN *before* the emalloc arena
	 * is torn down �� destroy here even in runtime_type>=2. Leaving them for
	 * MSHUTDOWN UAF's zend_hash_destroy after request memory is gone. */
	if (GENE_G(fn_cache)) {
		zend_hash_destroy(GENE_G(fn_cache));
		FREE_HASHTABLE(GENE_G(fn_cache));
		GENE_G(fn_cache) = NULL;
	}
	if (GENE_G(validate_ext)) {
		zend_hash_destroy(GENE_G(validate_ext));
		FREE_HASHTABLE(GENE_G(validate_ext));
		GENE_G(validate_ext) = NULL;
	}
	if (GENE_G(view_fresh)) {
		zend_hash_destroy(GENE_G(view_fresh));
		FREE_HASHTABLE(GENE_G(view_fresh));
		GENE_G(view_fresh) = NULL;
	}
	if (GENE_G(cache_inflight)) {
		zend_hash_destroy(GENE_G(cache_inflight));
		FREE_HASHTABLE(GENE_G(cache_inflight));
		GENE_G(cache_inflight) = NULL;
	}
	/* Slots may point at user classes freed with this request. */
	memset(GENE_G(cache_method_ce), 0, sizeof(GENE_G(cache_method_ce)));
	memset(GENE_G(cache_method_fn), 0, sizeof(GENE_G(cache_method_fn)));
	gene_request_context_destroy(&GENE_G(default_ctx));
	if (GENE_G(app_root)) {
		efree(GENE_G(app_root));
		GENE_G(app_root) = NULL;
		GENE_G(app_root_len) = 0;
	}
	if (GENE_G(app_view)) {
		efree(GENE_G(app_view));
		GENE_G(app_view) = NULL;
		GENE_G(app_view_len) = 0;
	}
	if (GENE_G(app_ext)) {
		efree(GENE_G(app_ext));
		GENE_G(app_ext) = NULL;
		GENE_G(app_ext_len) = 0;
	}
	if (GENE_G(auto_load_fun)) {
		efree(GENE_G(auto_load_fun));
		GENE_G(auto_load_fun) = NULL;
	}
	if (GENE_G(app_key)) {
		efree(GENE_G(app_key));
		GENE_G(app_key) = NULL;
		GENE_G(app_key_len) = 0;
	}
	if (GENE_G(config_cache_key)) {
		efree(GENE_G(config_cache_key));
		GENE_G(config_cache_key) = NULL;
		GENE_G(config_cache_key_len) = 0;
	}
	GENE_G(current_ctx) = NULL;
	GENE_G(current_cid) = -1;
	GENE_G(current_vm_stack) = NULL;
	/* [GENE_FEATURE:2026-07-30 F1] A bailout during dispatch would skip the
	 * run_depth decrement in run(); reset at the request boundary so the
	 * nested-run guard can never wedge the fallback path. */
	GENE_G(run_depth) = 0;
	/* [GENE_FEATURE:2026-08-06 F1-6] Same bailout argument as run_depth: a
	 * bailout inside a forwarded dispatch would skip the depth decrement. */
	GENE_G(forward_depth) = 0;
	/* [GENE_FIX:2026-08-07-5 N2] app_stopped moved into gene_request_context;
	 * it is reset by gene_request_context_free_fields(), which covers FPM,
	 * Swoole multi-request and pooled-ctx reuse alike (the old RSHUTDOWN-only
	 * reset never fired per-request under Swoole). */
	/* [GENE_AUDIT:2026-07-30 D2] Reset the sweep cooldown bookkeeping at the
	 * request boundary: both are triggers tied to the live co_contexts table
	 * (destroyed above in FPM mode), so letting them carry across requests
	 * would be stale cross-request state. co_contexts_sweep_skipped is
	 * cumulative telemetry and is deliberately NOT reset here. */
	GENE_G(co_ctx_allocs_since_sweep) = 0;
	GENE_G(co_contexts_sweep_mark) = 0;
	if (GENE_G(resident_ctx)) {
		gene_request_context *tmp = GENE_G(resident_ctx);
		GENE_G(resident_ctx) = NULL;
		gene_request_context_destroy(tmp);
		/* [GENE_PERF:2026-04-24] Route through pool too �� resident_ctx may
		 * live across many lightweight calls in Swoole/Coroutine mode. */
		gene_request_context_pool_release(tmp);
	}
	if (GENE_G(co_contexts)) {
		zend_hash_destroy(GENE_G(co_contexts));
		FREE_HASHTABLE(GENE_G(co_contexts));
		GENE_G(co_contexts) = NULL;
	}
	/* [GENE_FEATURE:2026-09-12] Pool declarations live on worker lifetime
	 * like co_contexts �� release them on the same RSHUTDOWN boundary. */
	if (GENE_G(pool_decls)) {
		zend_hash_destroy(GENE_G(pool_decls));
		FREE_HASHTABLE(GENE_G(pool_decls));
		GENE_G(pool_decls) = NULL;
	}
	/* [GENE_PERF:2026-04-24] Drain the struct pool on RSHUTDOWN for FPM so
	 * request-scoped memory is fully reclaimed. In Swoole mode RSHUTDOWN
	 * fires once at worker exit �� same semantic. */
	gene_request_context_pool_drain();
}
/* }}} */

/* {{{ php_gene_close_globals
 * Only cleans up persistent (process-level) resources.
 * Request-scoped resources are cleaned in RSHUTDOWN via php_gene_close_request_globals().
 */
static void php_gene_close_globals() {
	/* Persistent resources (cache, cache_easy, cache_lock) are cleaned in MSHUTDOWN directly.
	 * Do NOT call php_gene_close_request_globals() here to avoid double-free
	 * since RSHUTDOWN already handles request-scoped cleanup. */
}
/* }}} */

/** {{{ PHP_GINIT_FUNCTION
 */
PHP_GINIT_FUNCTION(gene) {
	gene_globals->run_environment = 1;
	gene_globals->runtime_type = 1;
	gene_globals->use_namespace = 1;
	gene_globals->view_compile = 0;
	gene_globals->view_compile_check_mtime = 1;
	gene_globals->view_stat_ttl = 0;
	gene_globals->view_fresh_max = 512;
	gene_globals->view_fresh = NULL;
	gene_globals->use_library = 0;
	gene_globals->slow_query_ms = 0;
	gene_globals->log_keep_open = 0;
	gene_globals->log_reopen_interval = 5;
}
/* }}} */

/*
 * {{{ PHP_MINIT_FUNCTION
 */
PHP_MINIT_FUNCTION(gene) {
	php_gene_init_globals();
	REGISTER_INI_ENTRIES();

	/* startup components */
	GENE_STARTUP(application);
	GENE_STARTUP(load);
	GENE_STARTUP(di);
	GENE_STARTUP(config);
	GENE_STARTUP(router);
	GENE_STARTUP(execute);
	GENE_STARTUP(language);
	GENE_STARTUP(memory);
	GENE_STARTUP(controller);
	GENE_STARTUP(request);
	GENE_STARTUP(webscan);
	GENE_STARTUP(response);
	GENE_STARTUP(context);
	GENE_STARTUP(json);
	GENE_STARTUP(http);
	GENE_STARTUP(invoke);
	GENE_STARTUP(rest);
	GENE_STARTUP(crypto);
	/* [GENE_SEC:2026-11-01] S1-S10 security modules. ip+policy register
	 * Gene\Ip / Gene\Csrf; password+throttle register Gene\Password /
	 * Gene\Throttle. */
	GENE_STARTUP(ip);
	GENE_STARTUP(policy);
	GENE_STARTUP(password);
	GENE_STARTUP(throttle);
	GENE_STARTUP(text);
	GENE_STARTUP(validate);
	GENE_STARTUP(session);
	GENE_STARTUP(view);
	GENE_STARTUP(benchmark);
	GENE_STARTUP(pool);
	GENE_STARTUP(db_mysql);
	GENE_STARTUP(db_mssql);
	GENE_STARTUP(db_pgsql);
	GENE_STARTUP(db_sqlite);
	GENE_STARTUP(model);
	GENE_STARTUP(orm);
	GENE_STARTUP(hook);
	GENE_STARTUP(service);
	GENE_STARTUP(factory);
	GENE_STARTUP(redis_pool);
	GENE_STARTUP(redis);
	GENE_STARTUP(memcached);
	GENE_STARTUP(cache);
	GENE_STARTUP(log);
	GENE_STARTUP(monitor);
	GENE_STARTUP(exception);

	return SUCCESS; // @suppress("Symbol is not resolved")
}
/* }}} */


/** {{{ ARG_INFO
 *  */
ZEND_BEGIN_ARG_INFO_EX(gene_void_arginfo, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_auto_cleanup_defer_arginfo, 0, 0, 0)
	ZEND_ARG_INFO(0, data)
ZEND_END_ARG_INFO()
/* }}} */

/*
 * {{{ PHP_MSHUTDOWN_FUNCTION
 */
PHP_MSHUTDOWN_FUNCTION(gene) {
	UNREGISTER_INI_ENTRIES();
	php_gene_close_globals();

	/* [GENE_FIX:2026-04-27] Clear sub-module process-level resources.
	 * Currently only pool carries a static HashTable that survives the
	 * Pool::closeAll() user contract; this is a safety net for valgrind
	 * cleanliness on abnormal shutdown. */
	GENE_SHUTDOWN(pool);
	GENE_SHUTDOWN(redis_pool);
	/* [GENE_PERF:2026-09-21 V3-3.4] close opt-in persistent log streams. */
	gene_log_shutdown_streams();

	if (GENE_G(cache)) {
		gene_hash_destroy(GENE_G(cache));
		GENE_G(cache) = NULL;
	}
	/* [GENE_FIX:2026-08-07] Expiry table uses plain zend_hash string keys
	 * (duplicated via pemalloc by the table itself), so zend_hash_destroy
	 * frees the keys �� no manual key dance like gene_hash_destroy. */
	if (GENE_G(cache_expiry)) {
		zend_hash_destroy(GENE_G(cache_expiry));
		pefree(GENE_G(cache_expiry), 1);
		GENE_G(cache_expiry) = NULL;
	}
	/* Nothing can borrow after the last request: free retired values and make
	 * the business dtor free directly during the table teardown below. */
	GENE_G(memory_business_borrowed) = 0;
	gene_memory_business_retired_drain();
	if (GENE_G(business_cache)) {
		gene_hash_destroy(GENE_G(business_cache));
		GENE_G(business_cache) = NULL;
	}
	if (GENE_G(business_cache_expiry)) {
		zend_hash_destroy(GENE_G(business_cache_expiry));
		pefree(GENE_G(business_cache_expiry), 1);
		GENE_G(business_cache_expiry) = NULL;
	}
	/* [GENE_MEM:2026-06-19 M1] Tear down the business-cache LRU tracking set
	 * (frees its persistent key copies) before the lock is destroyed. */
	gene_cache_lru_destroy();
	/* [GENE_PERF:2026-06-19 P3] Free precompiled-dispatch descriptors. They only
	 * borrow pointers into the route tree (freed above) so order is irrelevant;
	 * the table dtor frees each descriptor's owned eval_str copy. */
	gene_router_pc_destroy();
	/* [GENE_PERF:2026-06-19 P6] Free the persistent FPM closure-source cache
	 * (NTS-only; never allocated under ZTS). Keeps valgrind/ASAN clean. */
	gene_closure_src_cache_destroy();
	gene_route_prog_cache_destroy();
	/* [GENE_SEC:2026-11-01 S1] Free the pemalloc'd trusted-proxy table. */
	gene_trust_destroy();
	if (GENE_G(password_dummy)) {
		zend_string_release(GENE_G(password_dummy));
		GENE_G(password_dummy) = NULL;
	}
	if (GENE_G(cache_easy)) {
		gene_hash_destroy(GENE_G(cache_easy));
		GENE_G(cache_easy) = NULL;
	}
	/* RSHUTDOWN already destroyed request-allocated tables; these are
	 * leftover-only if RSHUTDOWN never ran (e.g. MINIT-only CLI -m). */
	if (GENE_G(fn_cache)) {
		zend_hash_destroy(GENE_G(fn_cache));
		FREE_HASHTABLE(GENE_G(fn_cache));
		GENE_G(fn_cache) = NULL;
	}
	if (GENE_G(validate_ext)) {
		zend_hash_destroy(GENE_G(validate_ext));
		FREE_HASHTABLE(GENE_G(validate_ext));
		GENE_G(validate_ext) = NULL;
	}
	if (GENE_G(view_fresh)) {
		zend_hash_destroy(GENE_G(view_fresh));
		FREE_HASHTABLE(GENE_G(view_fresh));
		GENE_G(view_fresh) = NULL;
	}
	if (GENE_G(cache_inflight)) {
		zend_hash_destroy(GENE_G(cache_inflight));
		FREE_HASHTABLE(GENE_G(cache_inflight));
		GENE_G(cache_inflight) = NULL;
	}
	gene_rwlock_destroy(&GENE_G(cache_lock));
	gene_rwlock_destroy(&GENE_G(business_cache_lock));
	return SUCCESS; // @suppress("Symbol is not resolved")
}

/* }}} */

/*
 * {{{ PHP_RINIT_FUNCTION
 */
PHP_RINIT_FUNCTION(gene) {
	/* [GENE_MEM:2026-04-24] default_ctx is zero-initialized by
	 * php_gene_init_globals(); its inline path_params is IS_UNDEF until
	 * init() populates it. */
	if (Z_TYPE(GENE_G(default_ctx).path_params) == IS_UNDEF) {
		gene_request_context_init(&GENE_G(default_ctx));
	} else {
		gene_request_context_reset(&GENE_G(default_ctx));
	}
	if (GENE_G(runtime_type) >= 2) {
		if (!GENE_G(co_contexts)) {
			ALLOC_HASHTABLE(GENE_G(co_contexts));
			/* [GENE_PERF:2026-04-24 #2] Increased from 8 �� 32. Early-phase
			 * Swoole workers immediately hit multiple coroutines; pre-sizing
			 * at 32 skips 2 rehashes on the first wave (8��16��32) for typical
			 * HTTP services, at a one-time cost of a few hundred extra bytes
			 * of HT bucket storage per worker. */
			zend_hash_init(GENE_G(co_contexts), 32, NULL, gene_co_context_dtor, 0);
		}
		if (GENE_G(resident_ctx)) {
			gene_request_context_reset(GENE_G(resident_ctx));
		}
		/* [GENE_PERF:2026-04-24 #2] Auto pre-warm the ctx struct pool on the
		 * first RINIT after MINIT. This is a one-shot: subsequent requests
		 * find ctx_pool_size > 0 and skip immediately. The guard is cheap
		 * (one load) so the steady-state cost is zero. */
		if (UNEXPECTED(GENE_G(ctx_pool_prewarm) > 0
				&& GENE_G(ctx_pool_size) == 0)) {
			gene_request_context_pool_prewarm(GENE_G(ctx_pool_prewarm));
		}
	}
	GENE_G(current_ctx) = NULL;
	GENE_G(current_cid) = -1;
	GENE_G(current_vm_stack) = NULL;
	GENE_G(autoload_registered) = 0;
	/* [GENE_FIX:2026-09-23 R10] opcache restarts (opcache_reset / SHM
	 * exhaustion) only ever complete inside RINIT: class entries and interned
	 * names are rebuilt, so the process-level callback function slots could
	 * alias freed SHM. Zero them per request — 4x24 bytes. Swoole workers
	 * skip RINIT but also cannot restart opcache mid-process. */
	gene_cache_call_reset();
	/* [GENE_PERF:2026-11-04 V3-3.3] The previous request's heap is gone, so
	 * nothing can still borrow a retired business value. RINIT rather than
	 * RSHUTDOWN: modules shut down after gene (session write, destructors in
	 * other extensions) may still read borrowed values. */
	GENE_G(memory_business_borrowed) = 0;
	gene_memory_business_retired_drain();
	return SUCCESS; // @suppress("Symbol is not resolved")
}
/* }}} */

/*
 * {{{ PHP_RSHUTDOWN_FUNCTION
 */
PHP_RSHUTDOWN_FUNCTION(gene) {
	php_gene_close_request_globals();
	/* [GENE_FIX:2026-12-02] log_keep_open streams are request-allocated
	 * resources: close them before zend_close_rsrc_list() frees them. */
	gene_log_shutdown_streams();
	/* [GENE_FIX:2026-12-06] Time-driven TTL reclaim for FPM workers. */
	gene_memory_expiry_reclaim();
	return SUCCESS; // @suppress("Symbol is not resolved")
}
/* }}} */

/*
 * {{{ PHP_MINFO_FUNCTION
 */
PHP_MINFO_FUNCTION(gene) {
	php_info_print_table_start();
	php_info_print_table_header(2, "gene support", "enabled");
	php_info_print_table_row(2, "gene author:", " sasou <zaipd@qq.com>");
	php_info_print_table_row(2, "gene site:", " https://www.1xm.net");
	php_info_print_table_row(2, "gene version:", PHP_GENE_VERSION);
	php_info_print_table_end();

	DISPLAY_INI_ENTRIES();
}
/* }}} */

/*
 * {{{ gene_version()
 */
PHP_FUNCTION(gene_version) {
	ZEND_PARSE_PARAMETERS_NONE();
	RETURN_STRING(PHP_GENE_VERSION);
}
/* }}} */

/*
 * {{{ gene_auto_cleanup_defer()
 * [GENE_FEATURE:2026-07-30 F1] Swoole\Coroutine::defer callback invoked when
 * a coroutine ends (gene.swoole_auto_cleanup=1). Returns the coroutine's ctx
 * to the struct pool. Deliberately operates on co_contexts directly instead
 * of gene_request_ctx() �� the latter would allocate and re-register a fresh
 * ctx for the dying coroutine. Idempotent against manual cleanup(): the hash
 * delete is a no-op when the entry is already gone. Internal plumbing, not
 * part of the public API contract.
 *
 * @internal [GENE_AUDIT:2026-07-30 D3] This must stay registered as a global
 * function because Swoole\Coroutine::defer needs a string callable, but it is
 * NOT for userland: calling it directly inside a coroutine would destroy the
 * current ctx mid-request and lose all routing/request state. Guarded by
 * gene.swoole_auto_cleanup so a disabled feature cannot be invoked by
 * accident.
 */
PHP_FUNCTION(gene_auto_cleanup_defer) {
	zval *data = NULL;
	ZEND_PARSE_PARAMETERS_START(0, 1)
		Z_PARAM_OPTIONAL
		Z_PARAM_ZVAL(data)
	ZEND_PARSE_PARAMETERS_END();
	(void)data;
	if (GENE_G(swoole_auto_cleanup) && GENE_G(runtime_type) >= 2 && GENE_G(co_contexts)) {
		zend_long cid = gene_get_coroutine_id();
		if (cid >= 0) {
			if (GENE_G(current_cid) == cid) {
				GENE_G(current_ctx) = NULL;
				GENE_G(current_cid) = -1;
				GENE_G(current_vm_stack) = NULL;
			}
			if (zend_hash_index_del(GENE_G(co_contexts), (zend_ulong)cid) == SUCCESS) {
				GENE_G(swoole_auto_cleanup_reclaimed)++;
			}
		}
	}
	RETURN_TRUE;
}
/* }}} */

/* {{{ gene_functions[]
 *
 * Every user visible function must have an entry in gene_functions[].
 */
const zend_function_entry gene_functions[] = {
	PHP_FE(gene_version, gene_void_arginfo)
	PHP_FE(gene_auto_cleanup_defer, gene_auto_cleanup_defer_arginfo)
	PHP_FE_END
};
/* }}} */

/*
 * {{{ gene_module_entry
 */
#ifdef COMPILE_DL_GENE
ZEND_GET_MODULE(gene)
#endif
/* }}} */

/** {{{ module depends
 */
#if ZEND_MODULE_API_NO >= 20050922
const zend_module_dep gene_deps[] = {
	// Audit [2026-03-25] cannot add comma separation, window compilation fails
	ZEND_MOD_REQUIRED("spl")
	ZEND_MOD_REQUIRED("pcre")
	/* [GENE_FIX:2026-08-19 P1-4] Transaction hygiene (request boundary) and
	 * pool return both call PDO methods during RSHUTDOWN/destructors �� pin
	 * the module shutdown order so pdo is still loaded when gene tears down. */
	ZEND_MOD_REQUIRED("pdo")
	/* [GENE_FEATURE:2026-08-22] Gene\Http uses PHP curl_* in FPM/CLI;
	 * Gene\Crypto uses openssl_*; json is used by Gene\Json. Optional so
	 * the extension still loads when a given SAPIs omits them �� APIs throw
	 * a clear exception at call time instead. */
	ZEND_MOD_OPTIONAL("curl")
	ZEND_MOD_OPTIONAL("openssl")
	ZEND_MOD_OPTIONAL("json")
	{ NULL, NULL, NULL }
};
#endif
/* }}} */

/** {{{ gene_module_entry
 */
zend_module_entry gene_module_entry = {
#if ZEND_MODULE_API_NO >= 20050922
	STANDARD_MODULE_HEADER_EX, NULL, gene_deps, // @suppress("Symbol is not resolved")
#else
	STANDARD_MODULE_HEADER,
#endif
	"gene", gene_functions,
	PHP_MINIT(gene),
	PHP_MSHUTDOWN(gene),
	PHP_RINIT(gene),
	PHP_RSHUTDOWN(gene),
	PHP_MINFO(gene),
	PHP_GENE_VERSION,

	PHP_MODULE_GLOBALS(gene),
	PHP_GINIT(gene),
	NULL,
	NULL,
	STANDARD_MODULE_PROPERTIES_EX
};
/* }}} */

/*
 * Local variables:
 * tab-width: 4
 * c-basic-offset: 4
 * End:
 * vim600: noet sw=4 ts=4 fdm=marker
 * vim<600: noet sw=4 ts=4
 */



