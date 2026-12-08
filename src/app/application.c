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
#include "standard/php_filestat.h"
#include "standard/php_string.h"
#include "main/SAPI.h"
#include "main/php_output.h"
#include "Zend/zend_API.h"
#include "zend_exceptions.h"
#include <ctype.h>

#include "../gene.h"
#include "../app/application.h"
#include "../factory/load.h"
#include "../cache/memory.h"
#include "../cache/redis_pool.h"
#include "../config/configs.h"
#include "../db/pool.h"
#include "../router/router.h"
#include "../http/request.h"
#include "../http/response.h"
#include "../http/context.h"
#include "../http/webscan.h"
#include "../http/policy.h"
#include "../http/ip.h"
#include "../common/common.h"
#include "../mvc/view.h"
#include "../tool/crypto.h"
#include "../tool/log.h"
#include "../di/di.h"
#include "../exception/exception.h"

zend_class_entry * gene_application_ce;

#ifndef ZTS
static zend_function *gene_app_run_fn = NULL;
static zend_function *gene_app_log_exception_fn = NULL;
static zend_function *gene_app_randomid_fn = NULL;
static zend_class_entry *gene_app_iswritable_ce = NULL;
static zend_function *gene_app_iswritable_fn = NULL;
#define GENE_APP_METHOD(cache, ce, name) \
	(EXPECTED(cache) ? (cache) : ((cache) = zend_hash_str_find_ptr(&(ce)->function_table, ZEND_STRL(name))))
#define GENE_APP_RESP_METHOD(ce, name) \
	(EXPECTED(gene_app_iswritable_ce == (ce) && gene_app_iswritable_fn) ? gene_app_iswritable_fn : \
		(gene_app_iswritable_ce = (ce), gene_app_iswritable_fn = zend_hash_str_find_ptr(&(ce)->function_table, ZEND_STRL(name))))
#else
#define GENE_APP_METHOD(cache, ce, name) zend_hash_str_find_ptr(&(ce)->function_table, ZEND_STRL(name))
#define GENE_APP_RESP_METHOD(ce, name) zend_hash_str_find_ptr(&(ce)->function_table, ZEND_STRL(name))
#endif

ZEND_BEGIN_ARG_INFO_EX(gene_application_construct, 0, 0, 0)
    ZEND_ARG_INFO(0, safe)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_get_instance, 0, 0, 0)
	ZEND_ARG_INFO(0, safe)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_load, 0, 0, 1)
	ZEND_ARG_INFO(0, file)
	ZEND_ARG_INFO(0, path)
	ZEND_ARG_INFO(0, validity)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_autoload, 0, 0, 0)
	ZEND_ARG_INFO(0, app_root)
	ZEND_ARG_INFO(0, auto_function)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_set_mode, 0, 0, 0)
	ZEND_ARG_INFO(0, error_type)
	ZEND_ARG_INFO(0, exception_type)
	ZEND_ARG_INFO(0, ex_callback)
	ZEND_ARG_INFO(0, error_callback)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_set_view, 0, 0, 0)
	ZEND_ARG_INFO(0, view)
	ZEND_ARG_INFO(0, tpl_ext)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_error, 0, 0, 1)
	ZEND_ARG_INFO(0, type)
	ZEND_ARG_INFO(0, callback)
	ZEND_ARG_INFO(0, error_type)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_exception, 0, 0, 1)
	ZEND_ARG_INFO(0, type)
	ZEND_ARG_INFO(0, callback)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_run, 0, 0, 0)
	ZEND_ARG_INFO(0, method)
	ZEND_ARG_INFO(0, uri)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_handle_swoole, 0, 0, 2)
	ZEND_ARG_TYPE_INFO(0, request, IS_OBJECT, 0)
	ZEND_ARG_TYPE_INFO(0, response, IS_OBJECT, 0)
	ZEND_ARG_ARRAY_INFO(0, options, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_bootstrap, 0, 0, 2)
	ZEND_ARG_TYPE_INFO(0, appRoot, IS_STRING, 0)
	ZEND_ARG_TYPE_INFO(0, confDir, IS_STRING, 0)
	ZEND_ARG_ARRAY_INFO(0, options, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_pools, 0, 0, 1)
	ZEND_ARG_ARRAY_INFO(0, decls, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_start_pools, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_stop_pool_timers, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_close_pools, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_webscan, 0, 0, 0)
	ZEND_ARG_INFO(0, webscan_switch)
	ZEND_ARG_INFO(0, webscan_white_directory)
	ZEND_ARG_INFO(0, callback)
	ZEND_ARG_INFO(0, webscan_white_url)
	ZEND_ARG_INFO(0, webscan_get)
	ZEND_ARG_INFO(0, webscan_post)
	ZEND_ARG_INFO(0, webscan_cookie)
	ZEND_ARG_INFO(0, webscan_referer)
	ZEND_ARG_INFO(0, webscan_fail_closed)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_get_method, 0, 0, 0)
ZEND_END_ARG_INFO()

/* [GENE_SEC:2026-11-01] Shared arginfo for the security-policy config methods
 * (trustProxies/csrf/restGuard/secureHeaders/readonly): all take one optional
 * config array; NULL/no-arg disables the feature. */
ZEND_BEGIN_ARG_INFO_EX(gene_application_cfg_arginfo, 0, 0, 0)
	ZEND_ARG_ARRAY_INFO(0, config, 1)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_wait_worker_ready, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_get_path, 0, 0, 0)
	ZEND_ARG_INFO(0, withoutLang)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_get_uri, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_arg_url, 0, 0, 1)
	ZEND_ARG_INFO(0, path)
	ZEND_ARG_INFO(0, lang)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_get_lang, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_get_module, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_get_controller, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_get_action, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_set_environment, 0, 0, 0)
	ZEND_ARG_INFO(0, type)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_get_environment, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_get_environment_name, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_set_runtime_type, 0, 0, 0)
	ZEND_ARG_INFO(0, type)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_get_runtime_type, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_get_runtime_type_name, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_config, 0, 0, 1)
	ZEND_ARG_INFO(0, key)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_params, 0, 0, 0)
	ZEND_ARG_INFO(0, key)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_set_response, 0, 0, 1)
    ZEND_ARG_INFO(0, response)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_get, 0, 0, 1)
    ZEND_ARG_INFO(0, name)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_set, 0, 0, 2)
    ZEND_ARG_INFO(0, name)
    ZEND_ARG_INFO(0, value)
ZEND_END_ARG_INFO()

/* [GENE_PERF:2026-04-24 #2] Optional bool $gc argument: when true, triggers
 * a zend GC cycle collection after the request context is destroyed. Lets
 * Swoole handlers that create deep object graphs (ORM, DI graphs, etc.)
 * opt into cycle reclaim at the cleanup boundary. Defaults to false so the
 * hot path stays cycle-collector-free. */
ZEND_BEGIN_ARG_INFO_EX(gene_application_cleanup, 0, 0, 0)
    ZEND_ARG_INFO(0, gc)
ZEND_END_ARG_INFO()

/* [GENE_PERF:2026-04-24 #2] prewarmCtxPool($count = -1): populate the
 * gene_request_context struct pool up to $count (bounded by ctx_pool_max).
 * Pass -1 or omit for "fill to max". Returns the number of contexts added. */
ZEND_BEGIN_ARG_INFO_EX(gene_application_prewarm_ctx_pool, 0, 0, 0)
    ZEND_ARG_INFO(0, count)
ZEND_END_ARG_INFO()

/* [GENE_FEATURE:2026-08-07] stop(): signal the router to skip the remaining
 * dispatch (controller action and after-hooks). isStopped(): query the flag.
 * The flag is per-request, reset in RSHUTDOWN. */
ZEND_BEGIN_ARG_INFO_EX(gene_application_stop, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_is_stopped, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_application_request_id, 0, 0, 0)
	ZEND_ARG_INFO(0, config)
ZEND_END_ARG_INFO()

/*
 * {{{ void load_file(char *key, size_t key_len,char *php_script, zend_long validity)
 */
void load_file(char *key, size_t key_len, char *php_script, zend_long validity) {

	/* [GENE_FIX:2026-12-02] Ownership + commit semantics:
	 *  - never hold a filenode pointer outside the cache lock (snapshot/claim/
	 *    commit re-find by key), so TTL/capacity deletes cannot dangle;
	 *  - ftime is the mtime of the last *successful* import and is only
	 *    published after gene_load_import() succeeds (fmtime = -1 marks
	 *    "last attempt succeeded"). A failure records fmtime/ftry instead and
	 *    keeps ftime; the path is retried when its mtime changes or,
	 *    for an unchanged mtime, at most every GENE_FILE_CACHE_EASY_RETRY
	 *    seconds. The warning is emitted once per distinct failure mtime. */
	filenode snap, node;
	zend_long cur, mtime;
	bool cached, ok;
	if (UNEXPECTED(!gene_memory_write_allowed("Application::load"))) {
		return;
	}
	if (!key_len) {
		return;
	}
	cur = time(NULL);
	cached = file_cache_easy_snapshot(key, key_len, &snap);
	if (cached) {
		if (snap.status == 1) {
			return;
		}
		/* [GENE_FEATURE:2026-07-30 F6] gene.cache_easy_ttl backstop
		 * (seconds, 0 = disabled): lazily expire cache_easy entries
		 * older than the TTL on read; counted in cache_easy_expired. */
		if (GENE_G(cache_easy_ttl) > 0 && (cur - snap.stime) > GENE_G(cache_easy_ttl)
				&& file_cache_easy_expire(key, key_len, cur, GENE_G(cache_easy_ttl))) {
			GENE_G(cache_easy_expired)++;
			cached = 0;
		}
	}
	if (cached) {
		if ((cur - snap.stime) <= snap.validity) {
			return;
		}
		if (!file_cache_easy_claim(key, key_len, cur, validity, &snap)) {
			return;
		}
		mtime = gene_file_modified(php_script, 0);
		if (snap.fmtime == -1 && mtime == snap.ftime) {
			file_cache_easy_release(key, key_len);
			return;
		}
		if (snap.fmtime != -1 && snap.fmtime == mtime
				&& (cur - snap.ftry) < GENE_FILE_CACHE_EASY_RETRY) {
			file_cache_easy_release(key, key_len);
			return;
		}
	} else {
		node.stime = cur;
		node.ftime = 0;
		node.validity = validity;
		node.fmtime = -1;
		node.ftry = 0;
		node.status = 1;
		snap = node;
		mtime = gene_file_modified(php_script, 0);
		cached = file_cache_easy_insert(key, key_len, &node);
	}
	ok = gene_load_import(php_script, NULL, NULL, 1) ? 1 : 0;
	if (!ok && snap.fmtime != mtime) {
		php_error_docref(NULL, E_WARNING, "Unable to load config file %s", php_script);
	}
	if (cached) {
		if (ok) {
			file_cache_easy_commit(key, key_len, mtime, -1, 0);
		} else {
			file_cache_easy_commit(key, key_len, snap.ftime, mtime, cur);
		}
	}
}
/* }}} */

/** {{{ gene_file_modified
 */
zend_long gene_file_modified(char *file, zend_long ctime) {
	zend_stat_t sb;
	if (!file || VCWD_STAT(file, &sb) == -1) {
		return 0;
	}
	if (ctime != (zend_long)sb.st_mtime) {
		return (zend_long)sb.st_mtime;
	}
	return 0;
}
/* }}} */

/** {{{ gene_ini_copy_method_lower
 * [GENE_PERF:2026-04-20] Fused copy-and-lowercase for the HTTP method string.
 * Replaces estrndup()+gene_strtolower() two-pass pattern with a single pass so
 * the buffer is written exactly once (half the cache line traffic on a 3-10 byte
 * method string). Returns the emalloc'd buffer (caller owns it).
 */
static zend_always_inline char *gene_ini_copy_method_lower(const char *src, size_t len) {
	char *dst = (char *)emalloc(len + 1);
	size_t i;
	unsigned char c;
	for (i = 0; i < len; i++) {
		c = (unsigned char)src[i];
		dst[i] = (c >= 'A' && c <= 'Z') ? (char)(c | 0x20) : (char)c;
	}
	dst[len] = '\0';
	return dst;
}
/* }}} */

/** {{{ int gene_ini_router()
 * Returns 1 on success (method + path all available), 0 on failure.
 * [GENE_PERF:2026-04-19 #2] Cache gene_request_ctx() once at entry �� the previous
 * code issued ~16 GENE_REQ() expansions per request (each expands to a function call
 * or, in Swoole mode, at least several globals loads + branches). With one local
 * load, the whole routine becomes tight field accesses on ctx->.... Safe because
 * this function never yields (only SAPI globals + strcpy/lowercase).
 * [GENE_PERF:2026-04-20] Fused method copy+lowercase into one pass; populate
 * ctx->method_len and ctx->path_len from leftByChar's return so later dispatch
 * code can skip repeated strlen() on these strings. emalloc instead of ecalloc
 * for ctx->path since leftByChar writes its own null terminator.
 */
int gene_ini_router() {
	zval *server = NULL, *temp = NULL;
	gene_request_context *ctx = gene_request_ctx();
	if (!ctx->method || !ctx->path) {
		if (GENE_G(runtime_type) >= 2) {
			zval *attr_server = getVal(TRACK_VARS_SERVER, NULL, 0);
			if (attr_server && Z_TYPE_P(attr_server) == IS_ARRAY) {
				if (!ctx->method) {
					temp = zend_hash_str_find(Z_ARRVAL_P(attr_server), ZEND_STRL("REQUEST_METHOD"));
					if (!temp) {
						temp = zend_hash_str_find(Z_ARRVAL_P(attr_server), ZEND_STRL("request_method"));
					}
					if (temp && Z_TYPE_P(temp) == IS_STRING) {
						ctx->method = gene_ini_copy_method_lower(Z_STRVAL_P(temp), Z_STRLEN_P(temp));
						ctx->method_len = Z_STRLEN_P(temp);
					}
				}
				if (!ctx->path) {
					temp = zend_hash_str_find(Z_ARRVAL_P(attr_server), ZEND_STRL("REQUEST_URI"));
					if (!temp) {
						temp = zend_hash_str_find(Z_ARRVAL_P(attr_server), ZEND_STRL("request_uri"));
					}
					if (temp && Z_TYPE_P(temp) == IS_STRING) {
						ctx->path = emalloc(Z_STRLEN_P(temp) + 1);
						ctx->path_len = leftByChar(ctx->path, Z_STRVAL_P(temp), '?');
					}
				}
				temp = NULL;
			}
		}
		if (!ctx->method || !ctx->path) {
			server = request_query(TRACK_VARS_SERVER, NULL, 0);
			if (server) {
				if (!ctx->method
					&& (temp = zend_hash_str_find(HASH_OF(server), ZEND_STRL("REQUEST_METHOD"))) != NULL
					&& Z_TYPE_P(temp) == IS_STRING) {
					ctx->method = gene_ini_copy_method_lower(Z_STRVAL_P(temp), Z_STRLEN_P(temp));
					ctx->method_len = Z_STRLEN_P(temp);
				}
				if (!ctx->path
					&& (temp = zend_hash_str_find(HASH_OF(server), ZEND_STRL("REQUEST_URI"))) != NULL
					&& Z_TYPE_P(temp) == IS_STRING) {
					ctx->path = emalloc(Z_STRLEN_P(temp) + 1);
					ctx->path_len = leftByChar(ctx->path, Z_STRVAL_P(temp), '?');
				}
			}
			server = NULL;
			temp = NULL;
		}
	}
	if (!ctx->method || !ctx->path) {
		return 0;
	}
	return 1;
}
/* }}} */

static int gene_application_webscan_check()
{
	zval *enabled = zend_read_static_property(gene_application_ce, ZEND_STRL(GENE_APPLICATION_WEBSCAN_ENABLED), 1);
	zval *config = NULL, *callback = NULL;
	int blocked;

	if (!enabled || !zend_is_true(enabled)) {
		return 0;
	}
	config = zend_read_static_property(gene_application_ce, ZEND_STRL(GENE_APPLICATION_WEBSCAN_CONFIG), 1);
	if (!config || Z_TYPE_P(config) != IS_ARRAY) {
		return 0;
	}
	callback = zend_read_static_property(gene_application_ce, ZEND_STRL(GENE_APPLICATION_WEBSCAN_CALLBACK), 1);

	/* [GENE_PERF:2026-11-02] Call the scanner core directly: the former
	 * per-request Gene\Webscan object + ctor + check() round-trip and its
	 * 8 property reads were pure overhead on every dispatched request. */
	{
		HashTable *ht = Z_ARRVAL_P(config);
		zval *sw = zend_hash_index_find(ht, 0);
#define GENE_WS_FLAG(idx, def) ((zend_hash_index_find(ht, idx)) ? zend_is_true(zend_hash_index_find(ht, idx)) : (def))
		if (sw && !zend_is_true(sw)) {
			return 0;
		}
		blocked = gene_webscan_scan(zend_hash_index_find(ht, 1), zend_hash_index_find(ht, 2),
			GENE_WS_FLAG(3, 1), GENE_WS_FLAG(4, 1), GENE_WS_FLAG(5, 1), GENE_WS_FLAG(6, 1), GENE_WS_FLAG(7, 1));
		if (blocked && GENE_WS_FLAG(8, 0)) {
			/* detect-only rollout: record, never block */
			gene_request_context *c = gene_request_ctx();
			gene_log_diag(E_NOTICE, "Gene webscan(log): suspicious request %.*s",
				(int)(c->path_len > 512 ? 512 : c->path_len), c->path ? c->path : "");
			blocked = 0;
		}
#undef GENE_WS_FLAG
	}

	if (blocked) {
		if (callback && Z_TYPE_P(callback) != IS_NULL) {
			zval cb_ret;
			ZVAL_NULL(&cb_ret);
			if (call_user_function(EG(function_table), NULL, callback, &cb_ret, 0, NULL) == SUCCESS) {
				if (Z_TYPE(cb_ret) != IS_NULL) {
					zend_string *output = zval_get_string(&cb_ret);
					if (ZSTR_LEN(output) > 0) {
						PHPWRITE(ZSTR_VAL(output), ZSTR_LEN(output));
					}
					zend_string_release(output);
				}
				zval_ptr_dtor(&cb_ret);
			}
		} else {
			/* default: JSON for XHR / JSON clients, plain text otherwise */
			zval *xrw = getVal(GENE_REQUEST_ATTR_HEADER, ZEND_STRL("x-requested-with"));
			zval *acc = getVal(GENE_REQUEST_ATTR_HEADER, ZEND_STRL("accept"));
			if ((xrw && Z_TYPE_P(xrw) == IS_STRING && zend_string_equals_literal_ci(Z_STR_P(xrw), "XMLHttpRequest"))
				|| (acc && Z_TYPE_P(acc) == IS_STRING && strstr(Z_STRVAL_P(acc), "application/json"))) {
				gene_response_set_header_ex(ZEND_STRL("Content-Type"), ZEND_STRL("application/json; charset=UTF-8"));
				PHPWRITE("{\"code\":4000,\"msg\":\"Illegal access\"}", sizeof("{\"code\":4000,\"msg\":\"Illegal access\"}") - 1);
			} else {
				PHPWRITE("Illegal access", sizeof("Illegal access") - 1);
			}
		}
	}

	return blocked;
}

/*
 *  {{{ zval *gene_application_instance(zval *this_ptr,zval *safe)
 */
zval *gene_application_instance(zval *this_ptr, zval *safe) {
	zval *instance = zend_read_static_property(gene_application_ce, ZEND_STRL(GENE_APPLICATION_INSTANCE), 1);

	if (Z_TYPE_P(instance) == IS_OBJECT) {
		/* [GENE_FIX:2026-05-21 F5] zend_parse_parameters("|z") accepts any
		 * zval; without an IS_STRING gate, Z_STRVAL_P/Z_STRLEN_P would dereference
		 * the wrong union members for IS_LONG/IS_NULL/IS_ARRAY/etc., copying
		 * garbage memory into GENE_G(app_key) (UB / heap corruption). */
		if (safe && Z_TYPE_P(safe) == IS_STRING && !GENE_G(app_key)) {
			GENE_G(app_key) = estrndup(Z_STRVAL_P(safe), Z_STRLEN_P(safe));
			GENE_G(app_key_len) = Z_STRLEN_P(safe);
		}
		return instance;
	}
	if (this_ptr) {
		zend_update_static_property(gene_application_ce, ZEND_STRL(GENE_APPLICATION_INSTANCE), this_ptr);
		instance = zend_read_static_property(gene_application_ce, ZEND_STRL(GENE_APPLICATION_INSTANCE), 1);
	} else {
		zval new_instance;
		object_init_ex(&new_instance, gene_application_ce);
		zend_update_static_property(gene_application_ce, ZEND_STRL(GENE_APPLICATION_INSTANCE), &new_instance);
		zval_ptr_dtor(&new_instance);
		instance = zend_read_static_property(gene_application_ce, ZEND_STRL(GENE_APPLICATION_INSTANCE), 1);
	}

	/* [GENE_FIX:2026-05-21 F5] Same IS_STRING gate as the early-return branch. */
	if (safe && Z_TYPE_P(safe) == IS_STRING && !GENE_G(app_key)) {
		GENE_G(app_key) = estrndup(Z_STRVAL_P(safe), Z_STRLEN_P(safe));
		GENE_G(app_key_len) = Z_STRLEN_P(safe);
	}
	return instance;
}
/* }}} */


/*
 *  {{{ public gene_application::getInstance(void)
 */
PHP_METHOD(gene_application, getInstance) {
	zval *safe = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|z", &safe) == FAILURE) {
		RETURN_NULL();
	}
	RETURN_ZVAL(gene_application_instance(NULL, safe), 1, 0);
}
/* }}} */

/*
 * {{{ gene_application
 */
PHP_METHOD(gene_application, __construct) {
	zval *safe = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|z", &safe) == FAILURE) {
		RETURN_NULL();
	}
	RETURN_ZVAL(gene_application_instance(NULL, safe), 1, 0);
}
/* }}} */

/*
 * {{{ public gene_application::load($key,$validity)
 */
PHP_METHOD(gene_application, load) {
	zval *self = getThis();
	zend_string *file = NULL, *path = NULL;
	char *cache_key;
	zend_long validity = 10;
	size_t cache_key_len;
	char cache_key_buf[512];
	int cache_key_heap = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "S|Sl", &file, &path, &validity) == FAILURE) {
		return;
	}
	if (path && ZSTR_LEN(path) > 0) {
		cache_key_len = ZSTR_LEN(path) + 1 + ZSTR_LEN(file);
		if (cache_key_len >= sizeof(cache_key_buf)) {
			cache_key = emalloc(cache_key_len + 1);
			cache_key_heap = 1;
		} else {
			cache_key = cache_key_buf;
		}
		snprintf(cache_key, cache_key_len + 1, "%s/%s", ZSTR_VAL(path), ZSTR_VAL(file));
	} else if (GENE_G(app_root) && GENE_G(app_root)[0] != '\0') {
		cache_key_len = GENE_G(app_root_len) + sizeof("/Config/") - 1 + ZSTR_LEN(file);
		if (cache_key_len >= sizeof(cache_key_buf)) {
			cache_key = emalloc(cache_key_len + 1);
			cache_key_heap = 1;
		} else {
			cache_key = cache_key_buf;
		}
		snprintf(cache_key, cache_key_len + 1, "%s/Config/%s", GENE_G(app_root), ZSTR_VAL(file));
	} else {
		php_error_docref(NULL, E_WARNING, "app_root is not set, call autoload() first or pass an explicit path");
		RETURN_ZVAL(self, 1, 0);
	}
	load_file(cache_key, cache_key_len, cache_key, validity);
	if (cache_key_heap) {
		efree(cache_key);
	}
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_application::getMethod()
 * [GENE_PERF:2026-04-20] RETURN_STRINGL with cached length avoids the strlen()
 * call inside RETURN_STRING �� same optimization applies to all context getters below.
 */
PHP_METHOD(gene_application, getMethod) {
	gene_request_context *ctx = gene_request_ctx();
	if (ctx->method) {
		RETURN_STRINGL(ctx->method, ctx->method_len);
	}
	RETURN_NULL();
}
/* }}} */

/*
 * {{{ public gene_application::getPath([bool $withoutLang = false])
 *  ���ص�ǰ����·����$withoutLang=true ʱȥ������ǰ׺��
 */
PHP_METHOD(gene_application, getPath) {
	zend_bool without_lang = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|b", &without_lang) == FAILURE) {
		return;
	}
	gene_get_path(return_value, without_lang);
}
/* }}} */

/*
 * {{{ public gene_application::getModule()
 */
PHP_METHOD(gene_application, getModule) {
	gene_request_context *ctx = gene_request_ctx();
	if (ctx->module) {
		RETURN_STRINGL(ctx->module, ctx->module_len);
	}
	RETURN_NULL();
}
/* }}} */

/*
 * {{{ public gene_application::getController()
 */
PHP_METHOD(gene_application, getController) {
	gene_request_context *ctx = gene_request_ctx();
	if (ctx->controller) {
		RETURN_STRINGL(ctx->controller, ctx->controller_len);
	}
	RETURN_NULL();
}
/* }}} */

/*
 * {{{ public gene_application::getAction()
 */
PHP_METHOD(gene_application, getAction) {
	gene_request_context *ctx = gene_request_ctx();
	if (ctx->action) {
		RETURN_STRINGL(ctx->action, ctx->action_len);
	}
	RETURN_NULL();
}
/* }}} */

/*
 * {{{ public gene_application::getLang()
 */
PHP_METHOD(gene_application, getLang) {
	gene_request_context *ctx = gene_request_ctx();
	if (GENE_CTX_COLD(ctx)->lang) {
		RETURN_STRINGL(GENE_CTX_COLD(ctx)->lang, GENE_CTX_COLD(ctx)->lang_len);
	}
	RETURN_NULL();
}
/* }}} */

/*
 * {{{ public gene_application::getRouterUri()
 *  ���ص�ǰ·�� URI��:m/:c/:a �滻��Сд����
 */
PHP_METHOD(gene_application, getRouterUri) {
	gene_get_router_uri(return_value);
}
/* }}} */

/*
 * {{{ public gene_application::url(string $path [, string $lang])
 *  ���ش�����ǰ׺�� URL��$lang δ��ʱʹ�õ�ǰ�������ԣ����մ��򲻼�����ǰ׺��
 */
PHP_METHOD(gene_application, url) {
	zend_string *path_str = NULL, *lang_str = NULL;
	const char *lang = NULL;
	size_t lang_len = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "S|S", &path_str, &lang_str) == FAILURE) {
		return;
	}
	if (lang_str) {
		lang = ZSTR_VAL(lang_str);
		lang_len = ZSTR_LEN(lang_str);
	}
	gene_build_url(return_value, ZSTR_VAL(path_str), ZSTR_LEN(path_str), lang, lang_len);
}
/* }}} */

/*
 * {{{ public gene_application::getEnvironment()
 */
PHP_METHOD(gene_application, getEnvironment) {
	RETURN_LONG(GENE_G(run_environment));
}
/* }}} */

/*
 * {{{ public gene_application::getEnvironmentName()
 */
PHP_METHOD(gene_application, getEnvironmentName) {
	switch (GENE_G(run_environment)) {
		case 3:
			/* [GENE_FEATURE:2026-09-12] Gray/canary env �� the canonical app
			 * mapping that previously forced every entry to re-implement the
			 * switch locally. */
			RETURN_STRING("gray");
		case 2:
			RETURN_STRING("prod");
		case 1:
			RETURN_STRING("test");
		case 0:
			RETURN_STRING("dev");
		default:
			/* Unknown codes used to silently fall through to "dev". Kept for
			 * BC, but no longer silent: warn once per process. Under Swoole
			 * this runs inside workerStart where a throwing user error
			 * handler would respawn-loop the worker �� log-only there, same
			 * policy as the workerReady() contradiction diagnostic. */
			if (!GENE_G(env_fallback_warned)) {
				GENE_G(env_fallback_warned) = 1;
				if (GENE_G(runtime_type) >= 2) {
					gene_log_diag(E_WARNING,
						"Gene: unknown environment id " ZEND_LONG_FMT ", getEnvironmentName() falls back to 'dev'",
						GENE_G(run_environment));
				} else {
					php_error_docref(NULL, E_WARNING,
						"Gene: unknown environment id " ZEND_LONG_FMT ", getEnvironmentName() falls back to 'dev'",
						GENE_G(run_environment));
				}
			}
			RETURN_STRING("dev");
	}
}
/* }}} */

/*
 * {{{ public gene_application::getRuntimeType()
 */
PHP_METHOD(gene_application, getRuntimeType) {
	RETURN_LONG(GENE_G(runtime_type));
}
/* }}} */

/*
 * {{{ public gene_application::getRuntimeTypeName()
 */
PHP_METHOD(gene_application, getRuntimeTypeName) {
	switch (GENE_G(runtime_type)) {
		case 2:
			RETURN_STRING("swoole");
		case 3:
			RETURN_STRING("coroutine");
		case 1:
		default:
			RETURN_STRING("fpm");
	}
}
/* }}} */


/*
 * {{{ public gene_application::params($key)
 */
PHP_METHOD(gene_application, params) {
	char *name = NULL;
	zend_long name_len = 0;
	zval *params = NULL;
	gene_request_context *ctx;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|s", &name, &name_len) == FAILURE) {
		return;
	}

	ctx = gene_request_ctx();
	params = &ctx->path_params;
	if (name_len == 0) {
		RETURN_ZVAL(&ctx->path_params, 1, 0);
	} else {
		zval *val = zend_symtable_str_find(Z_ARRVAL_P(params), name, name_len);
		if (val) {
			RETURN_ZVAL(val, 1, 0);
		}
		RETURN_NULL();
	}
}
/* }}} */

/*
 * {{{ public gene_application::setEnvironment($type)
 */
PHP_METHOD(gene_application, setEnvironment) {
	zval *self = getThis();
	zend_long type = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|l", &type) == FAILURE) {
		return;
	}
	GENE_G(run_environment) = type;
	if (self) {
		RETURN_ZVAL(self, 1, 0);
	}
	RETURN_TRUE;
}
/* }}} */

/*
 * {{{ public gene_application::setRuntimeType($type)
 */
PHP_METHOD(gene_application, setRuntimeType) {
	zval *self = getThis(), *type = NULL;
	zend_long runtime = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|z", &type) == FAILURE) {
		return;
	}
	if (type == NULL || Z_TYPE_P(type) == IS_NULL) {
		RETURN_FALSE;
	}
	if (Z_TYPE_P(type) == IS_LONG) {
		runtime = Z_LVAL_P(type);
	} else if (Z_TYPE_P(type) == IS_STRING) {
		char *name = Z_STRVAL_P(type);
		size_t len = Z_STRLEN_P(type);
		if ((len == 3 && strncasecmp(name, "fpm", 3) == 0)
		|| (len == 7 && strncasecmp(name, "php-fpm", 7) == 0)) {
			runtime = 1;
		} else if ((len == 6 && strncasecmp(name, "swoole", 6) == 0)
		|| (len == 8 && strncasecmp(name, "resident", 8) == 0)
		|| (len == 6 && strncasecmp(name, "daemon", 6) == 0)) {
			runtime = 2;
		} else if ((len == 9 && strncasecmp(name, "coroutine", 9) == 0)
		|| (len == 2 && strncasecmp(name, "co", 2) == 0)) {
			runtime = 3;
		} else {
			php_error_docref(NULL, E_WARNING, "Unknown runtime type '%s', fallback to fpm.", name);
			runtime = 1;
		}
	} else {
		php_error_docref(NULL, E_WARNING, "setRuntimeType type must be int or string.");
		RETURN_FALSE;
	}

	if (runtime < 1) {
		runtime = 1;
	}
	GENE_G(runtime_type) = runtime;
	if (runtime >= 2) {
		gene_init_co_contexts();
	}
	if (self) {
		RETURN_ZVAL(self, 1, 0);
	}
	RETURN_TRUE;
}
/* }}} */

/*
 * {{{ void gene_clear_request_state()
 * [GENE_PERF:2026-04-19 #2] Fast path: when the current vm_stack still matches
 * the cached snapshot, we're in the same coroutine as current_ctx �� use it
 * directly and skip the expensive Swoole getcid() PHP call plus the hash lookup.
 * This is the common case in a normal Swoole request flow where clearState() is
 * invoked at end of request handler (no yield between dispatch and clear).
 */
static void gene_clear_request_state() {
	if (GENE_G(runtime_type) >= 2 && GENE_G(co_contexts)) {
		zend_long cid;
		gene_request_context *ctx;
		if (EXPECTED(GENE_G(current_ctx) != NULL
				&& GENE_G(current_cid) >= 0
				&& GENE_G(current_vm_stack) == (void *)EG(vm_stack))) {
			gene_request_context_reset(GENE_G(current_ctx));
			return;
		}
		cid = gene_get_coroutine_id();
		if (cid >= 0) {
			ctx = zend_hash_index_find_ptr(GENE_G(co_contexts), (zend_ulong)cid);
			if (ctx) {
				gene_request_context_reset(ctx);
			}
			return;
		}
	}
	gene_request_context_reset(gene_request_ctx());
}
/* }}} */

/*
 * {{{ static void gene_application_wait_worker_ready_once()
 */
static void gene_application_wait_worker_ready_once() {
	if (GENE_G(runtime_type) >= 2 && !GENE_G(worker_ready)) {
		/* [GENE_FIX:2026-12-06] Yield via Swoole\Coroutine::sleep (works without
		 * SWOOLE_HOOK_SLEEP), measure the deadline on the monotonic clock and
		 * back off exponentially (1 ms -> 50 ms) to cut wakeups under startup
		 * bursts. Outside a coroutine nothing else can mark ready on this
		 * thread, so blocking would only stall the worker: warn and return. */
		uint64_t deadline_ns = gene_hrtime() + (uint64_t)GENE_WORKER_READY_WAIT_MAX_US * 1000;
		zend_long interval_us = GENE_WORKER_READY_WAIT_INTERVAL_US;
		zval func_name, retval, param;
		if (gene_get_coroutine_id() >= 0) {
			ZVAL_STRING(&func_name, "Swoole\\Coroutine::sleep");
			while (!GENE_G(worker_ready) && gene_hrtime() < deadline_ns) {
				ZVAL_DOUBLE(&param, (double)interval_us / 1000000.0);
				ZVAL_UNDEF(&retval);
				if (call_user_function(EG(function_table), NULL, &func_name, &retval, 1, &param) != SUCCESS || EG(exception)) {
					zval_ptr_dtor(&retval);
					break;
				}
				zval_ptr_dtor(&retval);
				interval_us = interval_us * 2 > GENE_WORKER_READY_WAIT_INTERVAL_MAX_US ? GENE_WORKER_READY_WAIT_INTERVAL_MAX_US : interval_us * 2;
			}
			zval_ptr_dtor(&func_name);
		}
		if (!GENE_G(worker_ready)) {
			php_error_docref(NULL, E_WARNING, "Gene: worker not ready after %lds timeout",
				(long)(GENE_WORKER_READY_WAIT_MAX_US / 1000000));
		}
	}
}
/* }}} */

/*
 * {{{ public gene_application::clearState()
 */
PHP_METHOD(gene_application, clearState) {
	zval *self = getThis();
	gene_clear_request_state();
	if (self) {
		RETURN_ZVAL(self, 1, 0);
	}
	RETURN_TRUE;
}
/* }}} */

/*
 * {{{ public gene_application::waitWorkerReady()
 */
PHP_METHOD(gene_application, waitWorkerReady) {
	zval *self = getThis();
	gene_application_wait_worker_ready_once();
	if (self) {
		RETURN_ZVAL(self, 1, 0);
	}
	RETURN_TRUE;
}
/* }}} */

/*
 * {{{ public gene_application::destroyContext()
 * [GENE_PERF:2026-04-19 #2] Fast path: when vm_stack still matches the cached
 * snapshot, we know current_cid is valid for the active coroutine �� skip the
 * Swoole getcid() PHP call entirely.
 */
PHP_METHOD(gene_application, destroyContext) {
	if (GENE_G(runtime_type) >= 2 && GENE_G(co_contexts)) {
		zend_long cid;
		if (EXPECTED(GENE_G(current_ctx) != NULL
				&& GENE_G(current_cid) >= 0
				&& GENE_G(current_vm_stack) == (void *)EG(vm_stack))) {
			cid = GENE_G(current_cid);
			GENE_G(current_ctx) = NULL;
			GENE_G(current_cid) = -1;
			GENE_G(current_vm_stack) = NULL;
			zend_hash_index_del(GENE_G(co_contexts), (zend_ulong)cid);
			RETURN_TRUE;
		}
		cid = gene_get_coroutine_id();
		if (cid < 0) {
			GENE_G(current_ctx) = NULL;
			GENE_G(current_cid) = -1;
			GENE_G(current_vm_stack) = NULL;
			if (GENE_G(resident_ctx)) {
				gene_request_context *tmp = GENE_G(resident_ctx);
				GENE_G(resident_ctx) = NULL;
				gene_request_context_destroy(tmp);
				/* [GENE_PERF:2026-04-24] Recycle through the pool. */
				gene_request_context_pool_release(tmp);
			}
			RETURN_TRUE;
		}
		if (GENE_G(current_cid) == cid) {
			GENE_G(current_ctx) = NULL;
			GENE_G(current_cid) = -1;
			GENE_G(current_vm_stack) = NULL;
		}
		zend_hash_index_del(GENE_G(co_contexts), (zend_ulong)cid);
	}
	RETURN_TRUE;
}
/* }}} */

/*
 * {{{ public gene_application::cleanup([bool $gc = false])
 * Combined clearState + destroyContext for Swoole mode.
 * Phase 1: destroy context fields (free user data, triggers object destructors
 *          while context struct is still alive).
 * Phase 2: remove the now-empty context from co_contexts. The dtor
 *          [GENE_PERF:2026-04-24] now recycles the struct through the
 *          bounded struct pool (gene_request_context_pool_release) instead
 *          of efree'ing �� so the next coroutine spawn skips ecalloc entirely.
 * Phase 3 ([GENE_PERF:2026-04-24 #2]): if $gc truthy AND runtime_type >= 2,
 *          trigger gc_collect_cycles() so that cyclic graphs built by the
 *          handler (DI �� Service �� Model �� DI back-refs; ORM lazy loaders)
 *          are reclaimed at the request boundary instead of waiting for the
 *          GC threshold to trip mid-next-request. Defaults to false (caller
 *          opts in): the collector walks all live zvals and costs ��s-ms
 *          depending on live-heap size �� only worth it for handlers that
 *          demonstrably leak RSS without it.
 * In FPM mode: behaves identically to clearState() alone; $gc is ignored
 *              because the SAPI already frees the request arena next RSHUTDOWN.
 */
/* [GENE_FEATURE:2026-09-12] Shared body of cleanup() so handleSwoole() can
 * reclaim the request context without a userland method round-trip. */
static void gene_application_cleanup_ctx(zend_bool gc) {
	if (GENE_G(runtime_type) >= 2 && GENE_G(co_contexts)) {
		zend_long cid;
		/* [GENE_PERF:2026-04-19 #2] Fast path: vm_stack match ? same coroutine
		 * as current_ctx; skip getcid() and hash lookup, invalidate + delete. */
		if (EXPECTED(GENE_G(current_ctx) != NULL
				&& GENE_G(current_cid) >= 0
				&& GENE_G(current_vm_stack) == (void *)EG(vm_stack))) {
			cid = GENE_G(current_cid);
			GENE_G(current_ctx) = NULL;
			GENE_G(current_cid) = -1;
			GENE_G(current_vm_stack) = NULL;
			zend_hash_index_del(GENE_G(co_contexts), (zend_ulong)cid);
			goto maybe_gc;
		}
		cid = gene_get_coroutine_id();
		if (cid >= 0) {
			if (GENE_G(current_cid) == cid) {
				GENE_G(current_ctx) = NULL;
				GENE_G(current_cid) = -1;
				GENE_G(current_vm_stack) = NULL;
			}
			zend_hash_index_del(GENE_G(co_contexts), (zend_ulong)cid);
		} else {
			GENE_G(current_ctx) = NULL;
			GENE_G(current_cid) = -1;
			GENE_G(current_vm_stack) = NULL;
			if (GENE_G(resident_ctx)) {
				gene_request_context *tmp = GENE_G(resident_ctx);
				GENE_G(resident_ctx) = NULL;
				gene_request_context_destroy(tmp);
				/* [GENE_PERF:2026-04-24] Recycle through the pool. */
				gene_request_context_pool_release(tmp);
			}
		}
maybe_gc:
		if (gc) {
			/* [GENE_PERF:2026-04-24 #2] Opt-in cycle collector after all
			 * handler-scoped zvals have been released above. GC is disabled
			 * by default (gc_enabled()==1 by default, but gc_collect_cycles()
			 * is safe to call unconditionally �� it respects gc_disabled()). */
			gc_collect_cycles();
		}
	} else {
		gene_request_context_reset(gene_request_ctx());
	}
}

PHP_METHOD(gene_application, cleanup) {
	zend_bool gc = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|b", &gc) == FAILURE) {
		RETURN_FALSE;
	}
	gene_application_cleanup_ctx(gc);
	RETURN_TRUE;
}
/* }}} */

/*
 * {{{ public gene_application::prewarmCtxPool([int $count = -1])
 * [GENE_PERF:2026-04-24 #2] Populate the internal gene_request_context struct
 * pool so the first N Swoole coroutine spawns find a ready-to-use context
 * without hitting ZMM's ecalloc. Typically invoked from the Swoole server's
 * onWorkerStart callback:
 *
 *     $server->on('WorkerStart', function () {
 *         \Gene\Application::getInstance()->prewarmCtxPool();
 *     });
 *
 * Bounded at ctx_pool_max (INI gene.ctx_pool_max, default 256). Returns the
 * number of contexts actually added (0 if FPM / already warmed / count<=0).
 */
PHP_METHOD(gene_application, prewarmCtxPool) {
	zend_long count = -1;
	zend_long added;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|l", &count) == FAILURE) {
		RETURN_LONG(0);
	}
	added = gene_request_context_pool_prewarm(count);
	RETURN_LONG(added);
}
/* }}} */

/*
 * {{{ public gene_application::setResponse($response)
 */
/* [GENE_FEATURE:2026-09-12] Shared body of setResponse() so handleSwoole()
 * binds the response object without a userland method round-trip. */
static void gene_application_bind_response(zval *resp) {
	zval *entrys = gene_di_regs();
	/* [GENE_FIX:2026-05-24] GENE_INTERNED_STR macro avoids the unsafe
	 * static zend_string* + zend_string_init_interned(...,1) pattern that
	 * dangles across requests under opcache.file_cache_only=1. */
	static zend_string *resp_key_slot = NULL;
	zend_string *resp_key = gene_interned_str_persistent(&resp_key_slot, "response", sizeof("response") - 1);
	Z_TRY_ADDREF_P(resp);
	zend_hash_update(Z_ARRVAL_P(entrys), resp_key, resp);
}

PHP_METHOD(gene_application, setResponse) {
	zval *resp;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z", &resp) == FAILURE) {
		return;
	}
	gene_application_bind_response(resp);
	RETURN_TRUE;
}
/* }}} */

/*
 * {{{ public gene_application::config()
 */
PHP_METHOD(gene_application, config) {
	zval *cache = NULL;
	zend_string *keyString;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "S", &keyString) == FAILURE) {
		return;
	}

	if (GENE_G(config_cache_key)) {
		cache = gene_memory_get_by_config(GENE_G(config_cache_key), GENE_G(config_cache_key_len), ZSTR_VAL(keyString));
	} else {
		const char *prefix = NULL;
		size_t prefix_len = 0;
		if (GENE_G(app_key) && GENE_G(app_key)[0] != '\0') {
			prefix = GENE_G(app_key);
			prefix_len = GENE_G(app_key_len);
		} else if (GENE_G(app_root) && GENE_G(app_root)[0] != '\0') {
			prefix = GENE_G(app_root);
			prefix_len = GENE_G(app_root_len);
		}
		if (prefix) {
			size_t key_len = prefix_len + sizeof(GENE_CONFIG_CACHE) - 1;
			char stack_buf[256];
			char *key_buf;
			int key_heap = 0;
			if (key_len >= sizeof(stack_buf)) {
				key_buf = emalloc(key_len + 1);
				key_heap = 1;
			} else {
				key_buf = stack_buf;
			}
			memcpy(key_buf, prefix, prefix_len);
			memcpy(key_buf + prefix_len, GENE_CONFIG_CACHE, sizeof(GENE_CONFIG_CACHE));
			cache = gene_memory_get_by_config(key_buf, key_len, ZSTR_VAL(keyString));
			if (key_heap) efree(key_buf);
		} else {
			cache = gene_memory_get_by_config(GENE_CONFIG_CACHE, sizeof(GENE_CONFIG_CACHE) - 1, ZSTR_VAL(keyString));
		}
	}
	if (cache) {
		gene_memory_zval_local(return_value, cache);
		return;
	}
	RETURN_NULL();
}
/* }}} */

/*
 * {{{ public gene_application::autoload($key)
 */
PHP_METHOD(gene_application, autoload) {
	zend_string *fileName = NULL, *app_root = NULL;
	zval *self = getThis();
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|SS", &app_root, &fileName) == FAILURE) {
		return;
	}
	if (app_root && ZSTR_LEN(app_root) > 0) {
		if (GENE_G(app_root)) {
			efree(GENE_G(app_root));
		}
		GENE_G(app_root) = estrndup(ZSTR_VAL(app_root), ZSTR_LEN(app_root));
		GENE_G(app_root_len) = ZSTR_LEN(app_root);
	}
	if (fileName && ZSTR_LEN(fileName) > 0) {
		if (GENE_G(auto_load_fun)) {
			efree(GENE_G(auto_load_fun));
		}
		GENE_G(auto_load_fun) = estrndup(ZSTR_VAL(fileName), ZSTR_LEN(fileName));
	}
	/* Pre-compute config cache key to avoid repeated concatenation in hot path */
	{
		const char *prefix = NULL;
		size_t prefix_len = 0;
		if (GENE_G(app_key) && GENE_G(app_key)[0] != '\0') {
			prefix = GENE_G(app_key);
			prefix_len = GENE_G(app_key_len);
		} else if (GENE_G(app_root) && GENE_G(app_root)[0] != '\0') {
			prefix = GENE_G(app_root);
			prefix_len = GENE_G(app_root_len);
		}
		if (GENE_G(config_cache_key)) {
			efree(GENE_G(config_cache_key));
		}
		if (prefix) {
			GENE_G(config_cache_key_len) = prefix_len + sizeof(GENE_CONFIG_CACHE) - 1;
			GENE_G(config_cache_key) = emalloc(GENE_G(config_cache_key_len) + 1);
			memcpy(GENE_G(config_cache_key), prefix, prefix_len);
			memcpy(GENE_G(config_cache_key) + prefix_len, GENE_CONFIG_CACHE, sizeof(GENE_CONFIG_CACHE));
		} else {
			GENE_G(config_cache_key_len) = sizeof(GENE_CONFIG_CACHE) - 1;
			GENE_G(config_cache_key) = emalloc(GENE_G(config_cache_key_len) + 1);
			memcpy(GENE_G(config_cache_key), GENE_CONFIG_CACHE, sizeof(GENE_CONFIG_CACHE));
		}
	}
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_application::error($callback, $type)
 */
PHP_METHOD(gene_application, error) {
	zval *callback = NULL, *error_type = NULL, *self = getThis();
	zend_long type = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "l|zz", &type, &callback, &error_type) == FAILURE) {
		return;
	}
	if (type > 0) {
		gene_exception_error_register(callback, error_type);
	}
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/** {{{ public gene_application::exception(string $callbacak[, int $error_types = E_ALL | E_STRICT ] )
 */
PHP_METHOD(gene_application, exception) {
	zval *callback = NULL, *error_type = NULL, *self = getThis();
	zend_long type = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "l|z", &type, &callback) == FAILURE) {
		return;
	}
	if (type > 0) {
		gene_exception_register(callback);
	}
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_application::setMode($error_type, $exception_type)
 */
PHP_METHOD(gene_application, setMode) {
	zval *self = getThis();
	zend_long error_type = 0, exception_type = 0;
	zval *error_callback = NULL, *ex_callback = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|llzz", &error_type, &exception_type, &ex_callback, &error_callback) == FAILURE) {
		return;
	}
	if (error_type > 0) {
		gene_exception_error_register(error_callback, NULL);
	}
	if (exception_type > 0) {
		gene_exception_register(ex_callback);
	}
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_application::setView($view, $ext)
 */
PHP_METHOD(gene_application, setView) {
	zval *self = getThis();
	zend_string *view = NULL, *tpl = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|SS", &view, &tpl) == FAILURE) {
		return;
	}
	if (GENE_G(app_view)) {
		efree(GENE_G(app_view));
	}
	if (view && ZSTR_LEN(view)) {
		GENE_G(app_view) = estrndup(ZSTR_VAL(view), ZSTR_LEN(view));
		GENE_G(app_view_len) = ZSTR_LEN(view);
	} else {
		GENE_G(app_view) = estrndup(GENE_VIEW_VIEW, GENE_VIEW_VIEW_LEN);
		GENE_G(app_view_len) = GENE_VIEW_VIEW_LEN;
	}
	if (GENE_G(app_ext)) {
		efree(GENE_G(app_ext));
	}
	if (tpl && ZSTR_LEN(tpl)) {
		GENE_G(app_ext) = estrndup(ZSTR_VAL(tpl), ZSTR_LEN(tpl));
		GENE_G(app_ext_len) = ZSTR_LEN(tpl);
	} else {
		GENE_G(app_ext) = estrndup(GENE_VIEW_EXT, GENE_VIEW_EXT_LEN);
		GENE_G(app_ext_len) = GENE_VIEW_EXT_LEN;
	}
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */
/*
 * {{{ public gene_application::webscan()
 */
PHP_METHOD(gene_application, webscan) {
    zval *callback = NULL, *webscan_white_url = NULL, *webscan_white_dir = NULL, *self = getThis();
    zval *first = NULL;
    zend_long webscan_switch = 1, webscan_get = 1, webscan_post = 1, webscan_cookie = 1, webscan_referer = 1, webscan_fail_closed = 1;
    zend_long webscan_log = 0;
    zval config, enabled, null_val;

    if (zend_parse_parameters(ZEND_NUM_ARGS(), "|zzzalllll",
        &first,
        &webscan_white_dir,
        &callback,
        &webscan_white_url,
        &webscan_get,
        &webscan_post,
        &webscan_cookie,
        &webscan_referer,
        &webscan_fail_closed) == FAILURE) {
        return;
    }
    /* array form: webscan(['white_dir'=>[...], 'white_url'=>[...], 'mode'=>'block|log',
     * 'on_fail'=>callable, 'get'/'post'/'cookie'/'referer'/'fail_closed'=>bool, 'enable'=>bool]) */
    if (first && Z_TYPE_P(first) == IS_ARRAY) {
        HashTable *h = Z_ARRVAL_P(first);
        zval *v;
        if (ZEND_NUM_ARGS() > 1) {
            zend_argument_count_error("Gene\\Application::webscan(): array config takes no further arguments");
            RETURN_THROWS();
        }
        webscan_white_dir = zend_hash_str_find(h, ZEND_STRL("white_dir"));
        webscan_white_url = zend_hash_str_find(h, ZEND_STRL("white_url"));
        if (webscan_white_url && Z_TYPE_P(webscan_white_url) != IS_ARRAY) {
            webscan_white_url = NULL;
        }
        callback = zend_hash_str_find(h, ZEND_STRL("on_fail"));
        if ((v = zend_hash_str_find(h, ZEND_STRL("enable")))) webscan_switch = zend_is_true(v);
        if ((v = zend_hash_str_find(h, ZEND_STRL("get")))) webscan_get = zend_is_true(v);
        if ((v = zend_hash_str_find(h, ZEND_STRL("post")))) webscan_post = zend_is_true(v);
        if ((v = zend_hash_str_find(h, ZEND_STRL("cookie")))) webscan_cookie = zend_is_true(v);
        if ((v = zend_hash_str_find(h, ZEND_STRL("referer")))) webscan_referer = zend_is_true(v);
        if ((v = zend_hash_str_find(h, ZEND_STRL("fail_closed")))) webscan_fail_closed = zend_is_true(v);
        if ((v = zend_hash_str_find(h, ZEND_STRL("mode"))) && Z_TYPE_P(v) == IS_STRING) {
            webscan_log = zend_string_equals_literal_ci(Z_STR_P(v), "log");
        }
    } else if (first) {
        webscan_switch = zval_get_long(first);
    }
    if (callback && Z_TYPE_P(callback) != IS_NULL && !zend_is_callable(callback, 0, NULL)) {
        zend_type_error("Gene\\Application::webscan(): on_fail must be callable");
        RETURN_THROWS();
    }
    /* white directory: string for one subtree, array for several */
    if (webscan_white_dir && Z_TYPE_P(webscan_white_dir) != IS_STRING && Z_TYPE_P(webscan_white_dir) != IS_ARRAY) {
        zend_type_error("Gene\\Application::webscan(): Argument #2 ($webscan_white_directory) must be of type array|string, %s given", zend_zval_type_name(webscan_white_dir));
        RETURN_THROWS();
    }

    array_init_size(&config, 8);
    add_index_long(&config, 0, webscan_switch);
    if (webscan_white_dir && Z_TYPE_P(webscan_white_dir) == IS_STRING) {
        add_index_str(&config, 1, zend_string_copy(Z_STR_P(webscan_white_dir)));
    } else if (webscan_white_dir && Z_TYPE_P(webscan_white_dir) == IS_ARRAY) {
        zval tmp;
        ZVAL_COPY(&tmp, webscan_white_dir);
        add_index_zval(&config, 1, &tmp);
    } else {
        add_index_string(&config, 1, "");
    }
    if (webscan_white_url) {
        zval tmp;
        ZVAL_COPY(&tmp, webscan_white_url);
        add_index_zval(&config, 2, &tmp);
    } else {
        zval tmp;
        array_init(&tmp);
        add_index_zval(&config, 2, &tmp);
    }
    add_index_long(&config, 3, webscan_get);
    add_index_long(&config, 4, webscan_post);
    add_index_long(&config, 5, webscan_cookie);
    add_index_long(&config, 6, webscan_referer);
    add_index_long(&config, 7, webscan_fail_closed);
    add_index_long(&config, 8, webscan_log);
    zend_update_static_property(gene_application_ce, ZEND_STRL(GENE_APPLICATION_WEBSCAN_CONFIG), &config);
    zval_ptr_dtor(&config);

    ZVAL_LONG(&enabled, webscan_switch > 0 ? 1 : 0);
    zend_update_static_property(gene_application_ce, ZEND_STRL(GENE_APPLICATION_WEBSCAN_ENABLED), &enabled);

    if (callback) {
        zend_update_static_property(gene_application_ce, ZEND_STRL(GENE_APPLICATION_WEBSCAN_CALLBACK), callback);
    } else {
        ZVAL_NULL(&null_val);
        zend_update_static_property(gene_application_ce, ZEND_STRL(GENE_APPLICATION_WEBSCAN_CALLBACK), &null_val);
    }

    RETURN_ZVAL(self, 1, 0);
}
/* }}} */


/*
 * {{{ public gene_application::workerReady()
 * [GENE_PERF:2026-04-24 v5.5.8] In addition to flipping the read-side lock-
 * skip flag, workerReady() now also auto-populates the context struct pool
 * when running in Swoole / coroutine mode (runtime_type >= 2) and the pool
 * is currently empty. This collapses the canonical "Swoole bootstrap"
 * idiom into a single call:
 *
 *     $server->on('WorkerStart', function () {
 *         \Gene\Application::getInstance()->workerReady();
 *     });
 *
 * Without this, users had to pair workerReady() + prewarmCtxPool() or rely
 * on gene.ctx_pool_prewarm INI. The auto-fill respects ctx_pool_max and is
 * guarded on pool_size == 0 so repeated workerReady() calls stay idempotent.
 * FPM/cgi path: this is a no-op (runtime_type<2 + pool isn't used there).
 */
PHP_METHOD(gene_application, workerReady) {
	zval *self = getThis();
	/* [GENE_FIX:2026-08-23 IDEMPOTENT] workerReady is a once-per-worker
	 * bootstrap hook: the freeze flag, bucket-array reserve and ctx-pool
	 * prewarm are one-shot by nature. Absorb per-request misuse (calling it
	 * from onRequest) with an early return �� otherwise every call re-takes
	 * the write lock and re-runs zend_hash_extend(), which, once the table
	 * has filled past nTableSize-reserve, does a full pemalloc+memcpy+rehash
	 * per request AND moves arData post-freeze, invalidating every borrowed
	 * route/DI/config pointer (reintroducing the UAF that UAF-1 eliminated).
	 * The contradictory-config warning would also hit error_log on every
	 * request instead of once per worker. */
	if (GENE_G(worker_ready)) {
		if (self) {
			RETURN_ZVAL(self, 1, 0);
		}
		RETURN_TRUE;
	}
	/* [GENE_FIX:2026-08-23 P2-3] cache_reserve must exceed cache_max_items:
	 * with reserve <= max_items the frozen table fills up before the LRU cap
	 * is ever reached, so eviction never triggers and new business keys land
	 * in an unbounded table — the Gene\Cache layer degrades to permanent
	 * growth. (The old cache_insert_refused guard was never real; R11.)
	 * [GENE_FIX:2026-08-23 AUTO-RESERVE] The contradiction can never be
	 * intentional (reserve is internal bucket-array headroom, not a business
	 * capacity), so gene_memory_reserve() auto-corrects it upward to
	 * max_items + margin; warn here so operators still fix php.ini.
	 * [GENE_FIX:2026-08-23 SW-LOG] In Swoole mode (runtime_type >= 2) this
	 * runs inside the workerStart callback where an uncaught exception from
	 * the Gene\Exception error handler kills the worker and the master
	 * respawns it �� an endless crash loop. Log-only via gene_log_diag() so
	 * the service keeps running; FPM keeps the loud user-handler path. */
	if (GENE_G(cache_max_items) > 0
			&& GENE_G(cache_reserve) <= GENE_G(cache_max_items)) {
		if (GENE_G(runtime_type) >= 2) {
			gene_log_diag(E_WARNING,
				"Gene: gene.cache_reserve (" ZEND_LONG_FMT ") must be greater than gene.cache_max_items (" ZEND_LONG_FMT "); effective reserve auto-corrected to " ZEND_LONG_FMT " so LRU eviction can trigger before the frozen table fills; please raise gene.cache_reserve in php.ini",
				GENE_G(cache_reserve), GENE_G(cache_max_items),
				gene_cache_effective_reserve());
		} else {
			php_error_docref(NULL, E_WARNING,
				"Gene: gene.cache_reserve (" ZEND_LONG_FMT ") must be greater than gene.cache_max_items (" ZEND_LONG_FMT "); effective reserve auto-corrected to " ZEND_LONG_FMT " so LRU eviction can trigger before the frozen table fills; please raise gene.cache_reserve in php.ini",
				GENE_G(cache_reserve), GENE_G(cache_max_items),
				gene_cache_effective_reserve());
		}
	}
	/* [GENE_FIX:2026-08-23 UAF-1] Reserve bucket-array headroom BEFORE
	 * flipping the freeze flag so no reader can observe the table mid-extend.
	 * After this point the arData address must stay constant. */
	gene_memory_reserve();
	GENE_G(worker_ready) = 1;
	if (GENE_G(runtime_type) >= 2 && GENE_G(ctx_pool_size) == 0) {
		gene_request_context_pool_prewarm(-1);
	}
	/* [GENE_FIX:2026-08-24 NOTICE-1] Removed the one-time "cache_max_items=0
	 * leaves entries unbounded" advisory: 0 (unbounded) is the documented
	 * default and a perfectly ordinary, often intentional choice, not a
	 * misconfiguration �� unlike the reserve<=max_items case above, there is
	 * no contradictory state to warn about here, so logging on every worker
	 * boot was pure noise for the common case. cache_unlimited_noticed stays
	 * a no-op field for now rather than removing the ini/global wholesale. */
	if (self) {
		RETURN_ZVAL(self, 1, 0);
	}
	RETURN_TRUE;
}
/* }}} */

PHP_METHOD(gene_application, requestId) {
	zval *config = NULL;
	zval disabled;
	zval *self = getThis();
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|a!", &config) == FAILURE) {
		return;
	}
	if (config) {
		zval *v = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("header"));
		if (v && (Z_TYPE_P(v) != IS_STRING || Z_STRLEN_P(v) == 0 || Z_STRLEN_P(v) > 250 || memchr(Z_STRVAL_P(v), ':', Z_STRLEN_P(v)) || memchr(Z_STRVAL_P(v), '\r', Z_STRLEN_P(v)) || memchr(Z_STRVAL_P(v), '\n', Z_STRLEN_P(v)))) {
			zend_argument_value_error(1, "header must be a non-empty HTTP header name"); RETURN_THROWS();
		}
		v = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("bytes"));
		if (v && (Z_TYPE_P(v) != IS_LONG || Z_LVAL_P(v) < 1 || Z_LVAL_P(v) > 64)) { zend_argument_value_error(1, "bytes must be between 1 and 64"); RETURN_THROWS(); }
		v = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("max_length"));
		if (v && (Z_TYPE_P(v) != IS_LONG || Z_LVAL_P(v) < 1 || Z_LVAL_P(v) > 4096)) { zend_argument_value_error(1, "max_length must be between 1 and 4096"); RETURN_THROWS(); }
		zend_update_static_property(gene_application_ce, ZEND_STRL(GENE_APPLICATION_REQUEST_ID_CONFIG), config);
	} else {
		ZVAL_FALSE(&disabled);
		zend_update_static_property(gene_application_ce, ZEND_STRL(GENE_APPLICATION_REQUEST_ID_CONFIG), &disabled);
	}
	RETURN_ZVAL(self, 1, 0);
}

/* [GENE_SEC:2026-11-01] Security policy config setters. All store the config
 * array (or false to disable) on a protected static property consumed by
 * policy.c at dispatch start; fluent return for config-chain style. */
static void gene_application_policy_setter(INTERNAL_FUNCTION_PARAMETERS, const char *prop, size_t prop_len) {
	zval *config = NULL;
	zval disabled;
	zval *self = getThis();
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|a!", &config) == FAILURE) {
		return;
	}
	if (config) {
		zend_update_static_property(gene_application_ce, prop, prop_len, config);
	} else if (ZEND_NUM_ARGS() == 0) {
		/* no argument = enable with built-in defaults; explicit null = off */
		zval empty;
		array_init(&empty);
		zend_update_static_property(gene_application_ce, prop, prop_len, &empty);
		zval_ptr_dtor(&empty);
	} else {
		ZVAL_FALSE(&disabled);
		zend_update_static_property(gene_application_ce, prop, prop_len, &disabled);
	}
	RETURN_ZVAL(self, 1, 0);
}

/* {{{ proto public gene_application::trustProxies(array $config)
 * ['proxies'=>['10.0.0.0/8',...], 'headers'=>['x-forwarded-for'], 'proto'=>true] */
PHP_METHOD(gene_application, trustProxies) {
	zval *config = NULL;
	zval *self = getThis();
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|a!", &config) == FAILURE) {
		return;
	}
	{
		zval empty;
		zend_string *sig;
		if (!config) {
			array_init(&empty);
			config = &empty;
		} else {
			ZVAL_UNDEF(&empty);
		}
		sig = gene_trust_signature(config);
		/* identical config (entry chain re-run per request): no-op */
		if (!gene_trust_same(sig)) {
			if (GENE_G(worker_ready)) {
				/* readers borrow bare CIDR pointers on the lock-free path */
				zend_string_release(sig);
				zval_ptr_dtor(&empty);
				zend_throw_exception_ex(NULL, 0,
					"Gene\\Application::trustProxies config cannot change after workerReady()");
				RETURN_THROWS();
			}
			gene_trust_compile(config);
			gene_trust_set_sig(sig);
		}
		zend_string_release(sig);
		zval_ptr_dtor(&empty);
	}
	RETURN_ZVAL(self, 1, 0);
}

/* {{{ proto public gene_application::csrf(?array $config) */
PHP_METHOD(gene_application, csrf) {
	gene_application_policy_setter(INTERNAL_FUNCTION_PARAM_PASSTHRU,
		ZEND_STRL(GENE_APPLICATION_CSRF_CONFIG));
}
/* }}} */

/* {{{ proto public gene_application::restGuard(?array $config) */
PHP_METHOD(gene_application, restGuard) {
	gene_application_policy_setter(INTERNAL_FUNCTION_PARAM_PASSTHRU,
		ZEND_STRL(GENE_APPLICATION_REST_CONFIG));
}
/* }}} */

/* {{{ proto public gene_application::secureHeaders(?array $config) */
PHP_METHOD(gene_application, secureHeaders) {
	gene_application_policy_setter(INTERNAL_FUNCTION_PARAM_PASSTHRU,
		ZEND_STRL(GENE_APPLICATION_HEADERS_CONFIG));
}
/* }}} */

/* {{{ proto public gene_application::readonly(?array $config) */
PHP_METHOD(gene_application, readonly) {
	gene_application_policy_setter(INTERNAL_FUNCTION_PARAM_PASSTHRU,
		ZEND_STRL(GENE_APPLICATION_READONLY_CONFIG));
}
/* }}} */

/* {{{ proto public gene_application::throttle(?array $config) */
PHP_METHOD(gene_application, throttle) {
	gene_application_policy_setter(INTERNAL_FUNCTION_PARAM_PASSTHRU,
		ZEND_STRL(GENE_APPLICATION_THROTTLE_CONFIG));
}
/* }}} */

static void gene_application_apply_request_id(void) {
	zval *config = zend_read_static_property(gene_application_ce, ZEND_STRL(GENE_APPLICATION_REQUEST_ID_CONFIG), 1);
	zval *v;
	const char *header = "X-Request-Id";
	size_t header_len = sizeof("X-Request-Id") - 1;
	zend_long bytes = 8, max_length = 128;
	zend_bool trust = 1;
	zend_string *id = NULL;
	char server_key[256];
	size_t i;
	if (!config || Z_TYPE_P(config) != IS_ARRAY) return;
	v = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("header"));
	if (v && Z_TYPE_P(v) == IS_STRING && Z_STRLEN_P(v) > 0) { header = Z_STRVAL_P(v); header_len = Z_STRLEN_P(v); }
	v = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("bytes"));
	if (v && Z_TYPE_P(v) == IS_LONG && Z_LVAL_P(v) >= 1 && Z_LVAL_P(v) <= 64) bytes = Z_LVAL_P(v);
	v = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("max_length"));
	if (v && Z_TYPE_P(v) == IS_LONG && Z_LVAL_P(v) >= 1) max_length = Z_LVAL_P(v);
	v = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("trust"));
	if (v) trust = zend_is_true(v);
	/* With trustProxies configured, an incoming id is only believed from a
	 * trusted peer — a direct client must not pick its own correlation id. */
	if (trust) {
		gene_trust_compile_ini();
		if (GENE_G(trust_cidr_n) > 0 && !gene_request_direct_trusted()) trust = 0;
	}
	if (trust && header_len + 5 < sizeof(server_key)) {
		zval *incoming = NULL, *headers = getVal(7, NULL, 0);
		if (headers && Z_TYPE_P(headers) == IS_ARRAY) {
			zend_string *key;
			zval *candidate;
			ZEND_HASH_FOREACH_STR_KEY_VAL(Z_ARRVAL_P(headers), key, candidate) {
				if (key && ZSTR_LEN(key) == header_len && strncasecmp(ZSTR_VAL(key), header, header_len) == 0) { incoming = candidate; break; }
			} ZEND_HASH_FOREACH_END();
		}
		memcpy(server_key, "HTTP_", 5);
		for (i = 0; i < header_len; i++) {
			unsigned char c = (unsigned char)header[i];
			server_key[i + 5] = c == '-' ? '_' : (char)toupper(c);
		}
		if (!incoming) incoming = request_query(TRACK_VARS_SERVER, server_key, header_len + 5);
		if (incoming && Z_TYPE_P(incoming) == IS_STRING && Z_STRLEN_P(incoming) <= (size_t)max_length) {
			const unsigned char *p = (const unsigned char *)Z_STRVAL_P(incoming);
			for (i = 0; i < Z_STRLEN_P(incoming) && p[i] >= 0x21 && p[i] <= 0x7e; i++) {}
			if (i == Z_STRLEN_P(incoming) && i > 0) id = zend_string_copy(Z_STR_P(incoming));
		}
	}
	if (!id) {
		zend_function *fn = GENE_APP_METHOD(gene_app_randomid_fn, gene_crypto_ce, "randomid");
		if (fn) {
			zval retval, params[2];
			ZVAL_UNDEF(&retval);
			ZVAL_EMPTY_STRING(&params[0]);
			ZVAL_LONG(&params[1], bytes);
			zend_call_known_function(fn, NULL, gene_crypto_ce, &retval, 2, params, NULL);
			if (Z_TYPE(retval) == IS_STRING) id = zend_string_copy(Z_STR(retval));
			zval_ptr_dtor(&params[0]);
			zval_ptr_dtor(&retval);
		}
	}
	if (id) {
		zval *bag = gene_context_bag();
		zval value;
		ZVAL_STR_COPY(&value, id);
		zend_hash_str_update(Z_ARRVAL_P(bag), ZEND_STRL("request_id"), &value);
		gene_response_set_header((char *)header, ZSTR_VAL(id));
		zend_string_release(id);
	}
}

/*
 * {{{ public gene_application::run($method,$path)
 * $path may include a query string, e.g. /cli/test/run?mode=1 (routed path only;
 * query is merged into $_GET inside the router).
 */
PHP_METHOD(gene_application, run) {
	zend_string *methodin = NULL, *pathin = NULL;
	zval *self = getThis();
	char *min = NULL, *pin = NULL;
	gene_request_context *ctx;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|SS", &methodin, &pathin) == FAILURE) {
		RETURN_NULL();
	}

	gene_ini_router();
	ctx = gene_request_ctx();
	if (methodin && ZSTR_LEN(methodin)) {
		min = ZSTR_VAL(methodin);
	}
	if (pathin && ZSTR_LEN(pathin)) {
		pin = ZSTR_VAL(pathin);
	}
	if (!min && !ctx->method) {
		php_error_docref(NULL, E_WARNING, "Gene: unable to resolve REQUEST_METHOD or REQUEST_URI from server context");
		RETURN_ZVAL(self, 1, 0);
	}
	gene_loader_register();
	gene_application_apply_request_id();
	/* [GENE_SEC:2026-11-01] Security policies run before webscan at the single
	 * dispatch choke point: secure headers are applied first (cheap, only when
	 * configured), then csrf/restGuard/readonly may deny the request. */
	/* [GENE_SEC:2026-11-01 R2] Outermost dispatch only: a nested run()
	 * (Invoke::local / internal re-dispatch) was already admitted by the
	 * outer request. Policies judge the method/path actually dispatched —
	 * run($method, $path) arguments win over the server bag. */
	if (GENE_G(run_depth) == 0) {
		const char *pm = min ? min : ctx->method;
		size_t pml = min ? ZSTR_LEN(methodin) : ctx->method_len;
		const char *pp = pin ? pin : ctx->path;
		size_t ppl = pin ? ZSTR_LEN(pathin) : ctx->path_len;
		if (pin) {
			const char *qm = memchr(pin, '?', ppl);
			if (qm) {
				ppl = (size_t)(qm - pin);
			}
		}
		gene_policy_headers_apply();
		if (gene_policy_check(pm, pml, pp, ppl)) {
			RETURN_ZVAL(self, 1, 0);
		}
	}
	if (gene_application_webscan_check()) {
		RETURN_ZVAL(self, 1, 0);
	}

	{
		/* [GENE_PERF:2026-04-19 #2] safe_str length is resolved from pre-cached
		 * globals (app_key_len / app_root_len) populated in autoload(), avoiding a
		 * strlen() on every request. */
		const char *safe_str = NULL;
		size_t safe_len = 0;
		if (GENE_G(app_key)) {
			safe_str = GENE_G(app_key);
			safe_len = GENE_G(app_key_len);
		} else if (GENE_G(app_root)) {
			safe_str = GENE_G(app_root);
			safe_len = GENE_G(app_root_len);
		}
		/* [GENE_FEATURE:2026-07-30 F2] Cumulative request telemetry for
		 * Gene\Monitor::stats(). A pending exception after dispatch counts
		 * as a request-level error. */
		GENE_G(request_count)++;
		GENE_G(run_depth)++;
		get_router_content_run(min, pin, safe_str, safe_len);
		GENE_G(run_depth)--;
		if (EG(exception)) {
			GENE_G(request_error_count)++;
		}
		/* [GENE_FEATURE:2026-07-30 F1] Degraded auto-cleanup path: when
		 * Swoole\Coroutine::defer is unavailable (old Swoole / non-coroutine
		 * context), reclaim the current coroutine's ctx after dispatch.
		 * Outermost run() only �� a nested run() must not clear state the
		 * outer dispatch still relies on. O(1) no-op when the business
		 * already called cleanup() (the hash delete simply misses). */
		if (GENE_G(swoole_auto_cleanup) && GENE_G(runtime_type) >= 2
				&& GENE_G(run_depth) == 0 && GENE_G(co_contexts)
				&& GENE_G(swoole_defer_resolved) && !GENE_G(swoole_defer_func)
				&& GENE_G(swoole_handle_depth) == 0) {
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
	}
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_application::handleSwoole(object $request, object $response[, array $options])
 * [GENE_FEATURE:2026-09-12] One-call Swoole onRequest lifecycle adapter:
 *
 *   waitWorkerReady �� Request::initSwoole �� setResponse �� ���� ob buffer
 *   �� run() �� Throwable �߽� �� ����������� �� δ������ response->end(output)
 *   �� cleanup(cleanup_gc)
 *
 * Options: ['cleanup_gc' => false, 'catch' => null]. catch Ϊ
 * function (\Throwable $e, object $request, object $response): void��
 * δ����ʱ��ܼ� Gene\Log::exception() ������Ӧ�Կ�д��δ����ʱ��
 * status(500) + end(buffered output)��catch �����쳣��buffer �ָ���
 * cleanup �ճ�ִ�У��쳣���⴫����������Ĭ�� Content-Type��������ҵ��
 * status/header��dispatch ���� end/json/sendFile/redirect �������������
 * end()��run() �Ľ��� auto-cleanup �ڴ˱� swoole_handle_depth ���ƣ�
 * �ɱ�������ռ cleanup ʱ���� */
PHP_METHOD(gene_application, handleSwoole) {
	zval *request = NULL, *response = NULL, *options = NULL, *self;
	zval *catch_cb = NULL, zout;
	zend_bool cleanup_gc = 0, default_500 = 0, have_buffer = 0;
	int entry_level;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "oo|a", &request, &response, &options) == FAILURE) {
		RETURN_FALSE;
	}
	if (options && Z_TYPE_P(options) == IS_ARRAY) {
		zval *v = zend_hash_str_find(Z_ARRVAL_P(options), ZEND_STRL("cleanup_gc"));
		if (v) {
			cleanup_gc = zend_is_true(v);
		}
		catch_cb = zend_hash_str_find(Z_ARRVAL_P(options), ZEND_STRL("catch"));
		if (catch_cb && !zend_is_callable(catch_cb, 0, NULL)) {
			zend_argument_value_error(3, "catch must be a callable");
			RETURN_THROWS();
		}
	}
	self = getThis();
	if (UNEXPECTED(!self)) {
		zend_throw_error(NULL, "Gene\\Application::handleSwoole must be called on an instance");
		RETURN_THROWS();
	}

	gene_application_wait_worker_ready_once();
	if (UNEXPECTED(gene_request_init_swoole(request) == FAILURE)) {
		/* rawContent() ȱʧ���״��������δ�ύ��cleanup ���쳣���⴫���� */
		gene_application_cleanup_ctx(cleanup_gc);
		return;
	}
	gene_application_bind_response(response);

	entry_level = php_output_get_level();
	if (php_output_start_internal(ZEND_STRL("gene\\Application::handleSwoole"), NULL, 0,
			PHP_OUTPUT_HANDLER_STDFLAGS) == SUCCESS) {
		have_buffer = 1;
	}

	{
		zend_function *run_fn = GENE_APP_METHOD(gene_app_run_fn, gene_application_ce, "run");
		GENE_G(swoole_handle_depth)++;
		if (EXPECTED(run_fn)) {
			zval retval;
			ZVAL_UNDEF(&retval);
			zend_call_known_function(run_fn, Z_OBJ_P(self), gene_application_ce, &retval, 0, NULL, NULL);
			zval_ptr_dtor(&retval);
		}
		GENE_G(swoole_handle_depth)--;
	}

	if (UNEXPECTED(EG(exception))) {
		zval ex;
		ZVAL_OBJ_COPY(&ex, EG(exception));
		zend_clear_exception();
		if (catch_cb) {
			zval cret, cparams[3];
			ZVAL_UNDEF(&cret);
			cparams[0] = ex;
			cparams[1] = *request;
			cparams[2] = *response;
			call_user_function(EG(function_table), NULL, catch_cb, &cret, 3, cparams);
			zval_ptr_dtor(&cret);
			/* catch ���ף�EG(exception) ���¹��� �� ���� end���ճ��ָ�+cleanup�� */
		} else {
			zend_function *log_fn;
			default_500 = 1;
			log_fn = GENE_APP_METHOD(gene_app_log_exception_fn, gene_log_ce, "exception");
			if (log_fn) {
				zval lret, lp;
				ZVAL_UNDEF(&lret);
				ZVAL_COPY(&lp, &ex);
				zend_call_known_function(log_fn, NULL, gene_log_ce, &lret, 1, &lp, NULL);
				zval_ptr_dtor(&lp);
				zval_ptr_dtor(&lret);
			}
		}
		zval_ptr_dtor(&ex);
	}

	if (UNEXPECTED(EG(exception))) {
		zval ex;
		zend_function *log_fn;
		ZVAL_OBJ_COPY(&ex, EG(exception));
		zend_clear_exception();
		log_fn = GENE_APP_METHOD(gene_app_log_exception_fn, gene_log_ce, "exception");
		if (log_fn) {
			zval lret, lp;
			ZVAL_UNDEF(&lret);
			ZVAL_COPY(&lp, &ex);
			zend_call_known_function(log_fn, NULL, gene_log_ce, &lret, 1, &lp, NULL);
			zval_ptr_dtor(&lp);
			if (!Z_ISUNDEF(lret)) zval_ptr_dtor(&lret);
			if (EG(exception)) zend_clear_exception();
		}
		zval_ptr_dtor(&ex);
		default_500 = 1;
	}

	/* [GENE_PERF:2026-09-21 V3-3.5] Decide writability BEFORE collecting the
	 * buffer: when Response::end/write/sendFile already reached Swoole the
	 * buffered copy is dead weight �� php_output_get_contents would copy it
	 * only for us to discard it. A FINAL-stage output handler cannot avoid
	 * the copy either (Swoole end() requires a zend_string), so reordering
	 * is the whole available win on the already-sent path. */
	zend_bool sent = 0;
	if (!EG(exception)) {
		/* �տ��ж�ֻ�� Swoole ���д�ԣ����� ctx->response_ended��
		 * Response::end/redirect/sendFile ֱ�� Swoole �� isWritable()=false
		 * ����Ȼ������ end������ Response::json �� php_write �� buffer ����
		 * ended ��ǣ�response �����Կ�д��buffered body ���������﷢��ȥ�� */
		zval *swoole_resp = gene_response_context_obj();
		if (swoole_resp) {
			/* isWritable() ���ݲ����� Response::isSent() һ�£�
			 * �������ɽ���ʱ��"δ����"���������� end() ���ס� */
			zend_function *wf = GENE_APP_RESP_METHOD(Z_OBJCE_P(swoole_resp), "iswritable");
			if (wf) {
				zval wret;
				ZVAL_UNDEF(&wret);
				zend_call_known_function(wf, Z_OBJ_P(swoole_resp), Z_OBJCE_P(swoole_resp), &wret, 0, NULL, NULL);
				if (!Z_ISUNDEF(wret)) {
					sent = !zend_is_true(&wret);
					zval_ptr_dtor(&wret);
				}
			}
		} else {
			sent = SG(headers_sent);
		}
	}

	/* ���ռ����������dispatch �ڼ�ҵ��й©��Ƕ�� buffer �� end ������
	 * ���㣨ob_end_flush ���壩���������ǰ���е���� buffer ��������
	 * ����ȡ�����ݺ� discard����ת������㡣 */
	ZVAL_EMPTY_STRING(&zout);
	if (have_buffer) {
		while (php_output_get_level() > entry_level + 1) {
			if (php_output_end() == FAILURE) {
				break;
			}
		}
		if (php_output_get_level() == entry_level + 1) {
			if (!sent && !EG(exception)) {
				zval tmp;
				if (php_output_get_contents(&tmp) == SUCCESS) {
					zout = tmp;
				}
			}
			php_output_discard();
		}
	}

	if (!sent && !EG(exception)) {
		if (default_500) {
			gene_response_set_status(500);
		}
		gene_response_end(Z_STR(zout));
	}
	zval_ptr_dtor(&zout);
	gene_application_cleanup_ctx(cleanup_gc);
	RETURN_TRUE;
}
/* }}} */

/* [GENE_FEATURE:2026-09-12] Internal call helper: invoke a method of this
 * class on $obj (or statically when obj is NULL). Returns FAILURE with the
 * exception still pending so callers bail out early. */
static zend_always_inline int gene_app_call(const char *name, size_t name_len, zend_object *obj, zval *retval, uint32_t argc, zval *params) {
	zend_function *fn = zend_hash_str_find_ptr(&gene_application_ce->function_table, name, name_len);
	if (UNEXPECTED(!fn)) {
		return FAILURE;
	}
	zend_call_known_function(fn, obj, gene_application_ce, retval, argc, params, NULL);
	return EG(exception) ? FAILURE : SUCCESS;
}

/* [GENE_FEATURE:2026-09-12] Expand the "{env}" placeholder in a bootstrap
 * file name with the current environment name. No placeholder �� copy. */
static zend_always_inline zend_string *gene_app_env_expand(zend_string *name, zend_string *env) {
	if (!env || !strstr(ZSTR_VAL(name), "{env}")) {
		return zend_string_copy(name);
	}
	return php_str_to_str(ZSTR_VAL(name), ZSTR_LEN(name), "{env}", sizeof("{env}") - 1,
		ZSTR_VAL(env), ZSTR_LEN(env));
}

/*
 * {{{ public gene_application::bootstrap(string $appRoot, string $confDir[, array $options])
 * [GENE_FEATURE:2026-09-12] FPM/Swoole ������Ӧ��װ���տڣ��ȼ��ڣ�
 *   autoload($appRoot)
 *   ->load($router, $confDir)            // options['router']���ɺ� {env}
 *   ->load($config, $confDir)            // options['config']��{env} չ��Ϊ
 *                                      //   getEnvironmentName()
 *   ->setMode($mode ?? 1, $debug, $ex_callback, $error_callback)
 *                                      // $debug = options['debug'] ?? (env �� options['debug_envs'])
 *
 * ������ request-id/webscan/ʱ��/����/ҵ���쳣�ŷ� ���� ��Щ��Ӧ����ʽ���á�
 */
PHP_METHOD(gene_application, bootstrap) {
	zend_string *app_root = NULL, *conf_dir = NULL;
	zval *options = NULL, *self = getThis();
	zval *router_v = NULL, *config_v = NULL, *debug_envs = NULL;
	zval *debug_v = NULL, *ex_cb = NULL, *err_cb = NULL;
	zend_long mode = 1, debug = 0;
	int mode_argc = 2, cb_placeholder = 0;
	zval ret, env_ret, params[4];

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "SS|a", &app_root, &conf_dir, &options) == FAILURE) {
		return;
	}
	if (UNEXPECTED(!self)) {
		zend_throw_error(NULL, "Gene\\Application::bootstrap must be called on an instance");
		RETURN_THROWS();
	}
	if (options) {
		router_v = zend_hash_str_find(Z_ARRVAL_P(options), ZEND_STRL("router"));
		if (router_v && Z_TYPE_P(router_v) != IS_STRING && Z_TYPE_P(router_v) != IS_NULL) {
			zend_argument_value_error(3, "'router' must be a string file name");
			RETURN_THROWS();
		}
		config_v = zend_hash_str_find(Z_ARRVAL_P(options), ZEND_STRL("config"));
		if (config_v && Z_TYPE_P(config_v) != IS_STRING && Z_TYPE_P(config_v) != IS_NULL) {
			zend_argument_value_error(3, "'config' must be a string file name");
			RETURN_THROWS();
		}
		zval *mode_v = zend_hash_str_find(Z_ARRVAL_P(options), ZEND_STRL("mode"));
		if (mode_v && Z_TYPE_P(mode_v) != IS_NULL) {
			mode = zval_get_long(mode_v);
		}
		debug_envs = zend_hash_str_find(Z_ARRVAL_P(options), ZEND_STRL("debug_envs"));
		if (debug_envs && Z_TYPE_P(debug_envs) != IS_ARRAY && Z_TYPE_P(debug_envs) != IS_NULL) {
			zend_argument_value_error(3, "'debug_envs' must be an array of environment names");
			RETURN_THROWS();
		}
		debug_v = zend_hash_str_find(Z_ARRVAL_P(options), ZEND_STRL("debug"));
		ex_cb = zend_hash_str_find(Z_ARRVAL_P(options), ZEND_STRL("ex_callback"));
		if (ex_cb && Z_TYPE_P(ex_cb) != IS_NULL && !zend_is_callable(ex_cb, 0, NULL)) {
			zend_argument_value_error(3, "'ex_callback' must be a callable");
			RETURN_THROWS();
		}
		err_cb = zend_hash_str_find(Z_ARRVAL_P(options), ZEND_STRL("error_callback"));
		if (err_cb && Z_TYPE_P(err_cb) != IS_NULL && !zend_is_callable(err_cb, 0, NULL)) {
			zend_argument_value_error(3, "'error_callback' must be a callable");
			RETURN_THROWS();
		}
	}

	/* ���������� {env} չ���� debug_envs �ж�ʱ��Ҫ������ȡһ�Ρ� */
	ZVAL_UNDEF(&env_ret);
	if ((router_v && Z_TYPE_P(router_v) == IS_STRING && strstr(Z_STRVAL_P(router_v), "{env}"))
			|| (config_v && Z_TYPE_P(config_v) == IS_STRING && strstr(Z_STRVAL_P(config_v), "{env}"))
			|| (debug_envs && Z_TYPE_P(debug_envs) == IS_ARRAY
				&& zend_hash_num_elements(Z_ARRVAL_P(debug_envs)) > 0)) {
		if (gene_app_call(ZEND_STRL("getenvironmentname"), Z_OBJ_P(self), &env_ret, 0, NULL) == FAILURE) {
			return;
		}
		if (Z_TYPE(env_ret) != IS_STRING) {
			zval_ptr_dtor(&env_ret);
			ZVAL_UNDEF(&env_ret);
		}
	}
	if (debug_v && Z_TYPE_P(debug_v) != IS_NULL) {
		/* ��ʽ debug ������ debug_envs ����ƥ�䣨�ȼ۾�ʽ setMode(1,1) �㿪�� */
		debug = zend_is_true(debug_v) ? 1 : 0;
	} else if (debug_envs && Z_TYPE_P(debug_envs) == IS_ARRAY && Z_TYPE(env_ret) == IS_STRING) {
		zval *env_name;
		ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(debug_envs), env_name) {
			zend_string *s = zval_get_string(env_name);
			if (zend_string_equals(s, Z_STR(env_ret))) {
				debug = 1;
				zend_string_release(s);
				break;
			}
			zend_string_release(s);
		} ZEND_HASH_FOREACH_END();
	}

	ZVAL_UNDEF(&ret);
	ZVAL_STR(&params[0], app_root);
	if (gene_app_call(ZEND_STRL("autoload"), Z_OBJ_P(self), &ret, 1, params) == FAILURE) {
		goto done;
	}
	zval_ptr_dtor(&ret); ZVAL_UNDEF(&ret);

	if (router_v && Z_TYPE_P(router_v) == IS_STRING && Z_STRLEN_P(router_v)) {
		zend_string *name = gene_app_env_expand(Z_STR_P(router_v),
			Z_TYPE(env_ret) == IS_STRING ? Z_STR(env_ret) : NULL);
		ZVAL_STR(&params[0], name);
		ZVAL_STR(&params[1], conf_dir);
		gene_app_call(ZEND_STRL("load"), Z_OBJ_P(self), &ret, 2, params);
		zend_string_release(name);
		if (UNEXPECTED(EG(exception))) {
			goto done;
		}
		zval_ptr_dtor(&ret); ZVAL_UNDEF(&ret);
	}
	if (config_v && Z_TYPE_P(config_v) == IS_STRING && Z_STRLEN_P(config_v)) {
		zend_string *name = gene_app_env_expand(Z_STR_P(config_v),
			Z_TYPE(env_ret) == IS_STRING ? Z_STR(env_ret) : NULL);
		ZVAL_STR(&params[0], name);
		ZVAL_STR(&params[1], conf_dir);
		gene_app_call(ZEND_STRL("load"), Z_OBJ_P(self), &ret, 2, params);
		zend_string_release(name);
		if (UNEXPECTED(EG(exception))) {
			goto done;
		}
		zval_ptr_dtor(&ret); ZVAL_UNDEF(&ret);
	}

	ZVAL_LONG(&params[0], mode);
	ZVAL_LONG(&params[1], debug);
	if (ex_cb && Z_TYPE_P(ex_cb) != IS_NULL) {
		params[2] = *ex_cb;
		mode_argc = 3;
	}
	if (err_cb && Z_TYPE_P(err_cb) != IS_NULL) {
		if (mode_argc == 2) {
			/* ex_callback ȱʡռλ����ʽ�� Gene �����쳣����������
			 * �ȼ� setMode ������ȱʡʱ gene_exception_register(NULL) �Ļ��ˣ�
			 * ���ܴ� NULL zval��set_exception_handler(NULL) ��ж������������ */
			if (GENE_G(use_namespace)) {
				ZVAL_STRING(&params[2], GENE_EXCEPTION_FUNC_NAME_NS);
			} else {
				ZVAL_STRING(&params[2], GENE_EXCEPTION_FUNC_NAME);
			}
			cb_placeholder = 1;
		}
		params[3] = *err_cb;
		mode_argc = 4;
	}
	gene_app_call(ZEND_STRL("setmode"), Z_OBJ_P(self), &ret, mode_argc, params);
	if (cb_placeholder) {
		zval_ptr_dtor(&params[2]);
	}

done:
	if (!Z_ISUNDEF(ret)) {
		zval_ptr_dtor(&ret);
	}
	if (!Z_ISUNDEF(env_ret)) {
		zval_ptr_dtor(&env_ret);
	}
	if (UNEXPECTED(EG(exception))) {
		return;
	}
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/* [GENE_FEATURE:2026-09-12] Pool �����ǼǱ���worker ��������ȫ�ֱ�����
 * ��ʽ���������� config component������ɨ�����ò²����͡� */
static zend_always_inline HashTable *gene_app_pool_decls(void) {
	if (!GENE_G(pool_decls)) {
		ALLOC_HASHTABLE(GENE_G(pool_decls));
		zend_hash_init(GENE_G(pool_decls), 8, NULL, ZVAL_PTR_DTOR, 0);
	}
	return GENE_G(pool_decls);
}

static zend_always_inline zend_bool gene_app_pool_decl_started(zval *decl) {
	zval *s = zend_hash_str_find(Z_ARRVAL_P(decl), ZEND_STRL("started"));
	return s && zend_is_true(s);
}

/*
 * {{{ public gene_application::pools(array $decls)
 * [GENE_FEATURE:2026-09-12] �Ǽ����ӳ�������
 *   ['dbPool' => ['driver' => 'db',    'component' => 'db',    'params' => [...]],
 *    'redisPool' => ['driver' => 'redis', 'component' => 'redis']]
 * driver ������ 'db'��Gene\Pool���� 'redis'��Gene\Cache\RedisPool����
 * component Ϊ config ������params Ϊ��ѡ�ز�����min/max/idleTimeout/
 * waitTimeout�����������ĳز�����������ValueError����
 */
PHP_METHOD(gene_application, pools) {
	zval *decls = NULL, *self = getThis();
	zend_string *name;
	zval *decl;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "a", &decls) == FAILURE) {
		return;
	}
	ZEND_HASH_FOREACH_STR_KEY_VAL(Z_ARRVAL_P(decls), name, decl) {
		zval *driver, *component, *params;
		if (!name) {
			zend_argument_value_error(1, "pool name must be a string key");
			RETURN_THROWS();
		}
		if (Z_TYPE_P(decl) != IS_ARRAY) {
			zend_argument_value_error(1, "pool '%s' declaration must be an array", ZSTR_VAL(name));
			RETURN_THROWS();
		}
		driver = zend_hash_str_find(Z_ARRVAL_P(decl), ZEND_STRL("driver"));
		if (!driver || Z_TYPE_P(driver) != IS_STRING
				|| (strcmp(Z_STRVAL_P(driver), "db") && strcmp(Z_STRVAL_P(driver), "redis"))) {
			zend_argument_value_error(1, "pool '%s': driver must be 'db' or 'redis'", ZSTR_VAL(name));
			RETURN_THROWS();
		}
		component = zend_hash_str_find(Z_ARRVAL_P(decl), ZEND_STRL("component"));
		if (!component || Z_TYPE_P(component) != IS_STRING || !Z_STRLEN_P(component)) {
			zend_argument_value_error(1, "pool '%s': component must be a non-empty config key", ZSTR_VAL(name));
			RETURN_THROWS();
		}
		params = zend_hash_str_find(Z_ARRVAL_P(decl), ZEND_STRL("params"));
		if (params && Z_TYPE_P(params) != IS_ARRAY && Z_TYPE_P(params) != IS_NULL) {
			zend_argument_value_error(1, "pool '%s': params must be an array", ZSTR_VAL(name));
			RETURN_THROWS();
		}
		{
			zval *existing = zend_hash_find(gene_app_pool_decls(), name);
			if (existing && Z_TYPE_P(existing) == IS_ARRAY && gene_app_pool_decl_started(existing)) {
				zend_argument_value_error(1, "pool '%s' is already started", ZSTR_VAL(name));
				RETURN_THROWS();
			}
		}
		{
			zval entry, v;
			array_init(&entry);
			add_assoc_str(&entry, "driver", zend_string_copy(Z_STR_P(driver)));
			add_assoc_str(&entry, "component", zend_string_copy(Z_STR_P(component)));
			if (params && Z_TYPE_P(params) == IS_ARRAY) {
				ZVAL_COPY(&v, params);
			} else {
				ZVAL_NULL(&v);
			}
			add_assoc_zval(&entry, "params", &v);
			add_assoc_bool(&entry, "started", 0);
			zend_hash_update(gene_app_pool_decls(), name, &entry);
		}
	} ZEND_HASH_FOREACH_END();

	if (self) {
		RETURN_ZVAL(self, 1, 0);
	}
	RETURN_TRUE;
}
/* }}} */

/* [GENE_FEATURE:2026-09-12] Pool ����ǰ������Ԥ�� ���� �� Pool::create /
 * RedisPool::create ��ͬ�� "<app_key|app_root>:config" ���ҡ�����ȱʧʱ
 * ��ʽ���쳣�����û��ش��ſ� params ע�ᣨTimer Ҳ������������ */
static int gene_app_pool_config_exists(zend_string *component) {
	char cache_key_buf[256];
	char *cache_key = cache_key_buf;
	int cache_key_heap = 0;
	const char *prefix = NULL;
	size_t prefix_len = 0, cache_key_len;
	zval *config_data;

	if (GENE_G(app_key) && GENE_G(app_key)[0] != '\0') {
		prefix = GENE_G(app_key);
		prefix_len = GENE_G(app_key_len);
	} else if (GENE_G(app_root) && GENE_G(app_root)[0] != '\0') {
		prefix = GENE_G(app_root);
		prefix_len = GENE_G(app_root_len);
	}
	cache_key_len = prefix_len + sizeof(GENE_CONFIG_CACHE) - 1;
	if (cache_key_len >= sizeof(cache_key_buf)) {
		cache_key = emalloc(cache_key_len + 1);
		cache_key_heap = 1;
	}
	if (prefix_len) {
		memcpy(cache_key, prefix, prefix_len);
	}
	memcpy(cache_key + prefix_len, GENE_CONFIG_CACHE, sizeof(GENE_CONFIG_CACHE));

	config_data = gene_memory_get_by_config(cache_key, cache_key_len, ZSTR_VAL(component));
	if (cache_key_heap) {
		efree(cache_key);
	}
	return config_data && Z_TYPE_P(config_data) == IS_ARRAY;
}

static zend_always_inline void gene_app_pool_call0(zend_class_entry *ce, const char *method, size_t method_len) {
	zend_function *fn = zend_hash_str_find_ptr(&ce->function_table, method, method_len);
	zval ret;
	if (!fn) {
		return;
	}
	ZVAL_UNDEF(&ret);
	zend_call_known_function(fn, NULL, ce, &ret, 0, NULL, NULL);
	zval_ptr_dtor(&ret);
}

/*
 * {{{ public gene_application::startPools()
 * [GENE_FEATURE:2026-09-12] ����������ȫ��δ�����ĳأ�workerStart �е��ã���
 * FPM��runtime_type < 2������ȷ�ܾ����� false���ظ������ݵȣ�ĳ���ش���
 * ʧ��ʱ�쳣���⴫���Ҹ���������δ�����������ԣ��������°��ʼ��ע���
 */
PHP_METHOD(gene_application, startPools) {
	zend_string *name;
	zval *decl;

	if (zend_parse_parameters_none() == FAILURE) {
		return;
	}
	if (GENE_G(runtime_type) < 2) {
		RETURN_FALSE;
	}
	if (!GENE_G(pool_decls)) {
		RETURN_TRUE;
	}
	ZEND_HASH_FOREACH_STR_KEY_VAL(GENE_G(pool_decls), name, decl) {
		zval *driver, *component, *params, ret;
		zend_class_entry *ce;
		zend_function *create_fn;
		zval args[3];
		uint32_t argc = 2;

		if (Z_TYPE_P(decl) != IS_ARRAY || gene_app_pool_decl_started(decl)) {
			continue;
		}
		driver = zend_hash_str_find(Z_ARRVAL_P(decl), ZEND_STRL("driver"));
		component = zend_hash_str_find(Z_ARRVAL_P(decl), ZEND_STRL("component"));
		params = zend_hash_str_find(Z_ARRVAL_P(decl), ZEND_STRL("params"));

		if (!gene_app_pool_config_exists(Z_STR_P(component))) {
			char errbuf[512];
			snprintf(errbuf, sizeof(errbuf),
				"Gene\\Application::startPools: pool '%s' config key '%s' not found",
				ZSTR_VAL(name), Z_STRVAL_P(component));
			zend_throw_exception(zend_ce_exception, errbuf, 0);
			return;
		}

		ce = (strcmp(Z_STRVAL_P(driver), "redis") == 0) ? gene_redis_pool_ce : gene_pool_ce;
		create_fn = zend_hash_str_find_ptr(&ce->function_table, ZEND_STRL("create"));
		if (UNEXPECTED(!create_fn)) {
			continue;
		}
		ZVAL_STR(&args[0], name);
		ZVAL_STR(&args[1], Z_STR_P(component));
		if (params && Z_TYPE_P(params) == IS_ARRAY) {
			ZVAL_COPY(&args[2], params);
			argc = 3;
		}
		ZVAL_UNDEF(&ret);
		zend_call_known_function(create_fn, NULL, ce, &ret, argc, args, NULL);
		if (argc == 3) {
			zval_ptr_dtor(&args[2]);
		}
		if (UNEXPECTED(EG(exception))) {
			if (!Z_ISUNDEF(ret)) {
				zval_ptr_dtor(&ret);
			}
			return;
		}
		if (UNEXPECTED(Z_TYPE(ret) != IS_OBJECT)) {
			char errbuf[512];
			zval_ptr_dtor(&ret);
			snprintf(errbuf, sizeof(errbuf),
				"Gene\\Application::startPools: pool '%s' creation failed", ZSTR_VAL(name));
			zend_throw_exception(zend_ce_exception, errbuf, 0);
			return;
		}
		zval_ptr_dtor(&ret);
		{
			zval started;
			ZVAL_TRUE(&started);
			zend_hash_str_update(Z_ARRVAL_P(decl), ZEND_STRL("started"), &started);
		}
	} ZEND_HASH_FOREACH_END();
	RETURN_TRUE;
}
/* }}} */

/*
 * {{{ public gene_application::stopPoolTimers()
 * [GENE_FEATURE:2026-09-12] workerExit �ã���Ϊ"��ͨ�� startPools ����"��
 * ��������� stopTimers()����Ӱ��δ����/�ֶ������ĳء��ݵȡ�
 */
PHP_METHOD(gene_application, stopPoolTimers) {
	zend_bool has_db = 0, has_redis = 0;
	zval *decl;

	if (zend_parse_parameters_none() == FAILURE) {
		return;
	}
	if (GENE_G(pool_decls)) {
		ZEND_HASH_FOREACH_VAL(GENE_G(pool_decls), decl) {
			zval *driver;
			if (Z_TYPE_P(decl) != IS_ARRAY || !gene_app_pool_decl_started(decl)) {
				continue;
			}
			driver = zend_hash_str_find(Z_ARRVAL_P(decl), ZEND_STRL("driver"));
			if (driver && Z_TYPE_P(driver) == IS_STRING) {
				if (strcmp(Z_STRVAL_P(driver), "redis") == 0) {
					has_redis = 1;
				} else {
					has_db = 1;
				}
			}
		} ZEND_HASH_FOREACH_END();
	}
	if (has_db) {
		gene_app_pool_call0(gene_pool_ce, ZEND_STRL("stoptimers"));
	}
	if (has_redis) {
		gene_app_pool_call0(gene_redis_pool_ce, ZEND_STRL("stoptimers"));
	}
	RETURN_TRUE;
}
/* }}} */

/*
 * {{{ public gene_application::closePools()
 * [GENE_FEATURE:2026-09-12] workerStop �ã�Ϊ�����������������
 * closeAll()�����λ started ���ʹ���̿ɰ�ȫ���루�ݵȣ���
 */
PHP_METHOD(gene_application, closePools) {
	zend_bool has_db = 0, has_redis = 0;
	zend_string *name;
	zval *decl;

	if (zend_parse_parameters_none() == FAILURE) {
		return;
	}
	if (GENE_G(pool_decls)) {
		ZEND_HASH_FOREACH_STR_KEY_VAL(GENE_G(pool_decls), name, decl) {
			zval *driver;
			if (Z_TYPE_P(decl) != IS_ARRAY || !gene_app_pool_decl_started(decl)) {
				continue;
			}
			driver = zend_hash_str_find(Z_ARRVAL_P(decl), ZEND_STRL("driver"));
			if (driver && Z_TYPE_P(driver) == IS_STRING) {
				if (strcmp(Z_STRVAL_P(driver), "redis") == 0) {
					has_redis = 1;
				} else {
					has_db = 1;
				}
			}
		} ZEND_HASH_FOREACH_END();
	}
	if (has_db) {
		gene_app_pool_call0(gene_pool_ce, ZEND_STRL("closeall"));
	}
	if (has_redis) {
		gene_app_pool_call0(gene_redis_pool_ce, ZEND_STRL("closeall"));
	}
	if (GENE_G(pool_decls)) {
		ZEND_HASH_FOREACH_VAL(GENE_G(pool_decls), decl) {
			zval started;
			if (Z_TYPE_P(decl) != IS_ARRAY) {
				continue;
			}
			ZVAL_FALSE(&started);
			zend_hash_str_update(Z_ARRVAL_P(decl), ZEND_STRL("started"), &started);
		} ZEND_HASH_FOREACH_END();
	}
	RETURN_TRUE;
}
/* }}} */

/*
 * {{{ public gene_application::stop()
 * [GENE_FEATURE:2026-08-07] Signal the router to stop dispatching the current
 * request. After a before-hook or controller action calls stop(), the router
 * skips the remaining action and after-hooks for the matched route. The flag
 * is per-request (stored in gene_request_context, reset on ctx reset), so it
 * also isolates concurrent Swoole coroutines from each other. Useful for
 * short-circuiting when a middleware has already produced the full response
 * (e.g. auth redirect, rate-limit 429, cached response). Returns $this.
 */
PHP_METHOD(gene_application, stop)
{
	zval *self = getThis();
	gene_app_stop();
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public static bool gene_application::isStopped()
 * [GENE_FEATURE:2026-08-07] Returns true if stop() has been called during the
 * current request dispatch.
 */
PHP_METHOD(gene_application, isStopped)
{
	RETURN_BOOL(gene_app_stopped());
}
/* }}} */

/*
 * {{{ gene_application
 */
PHP_METHOD(gene_application, __set)
{
	zend_string *name;
	zval *value;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "Sz", &name, &value) == FAILURE) {
		return;
	}
	zend_string *class_name = gene_get_class_name_fast();
	if (!class_name) { RETURN_FALSE; }
	if (gene_di_set_class(class_name, name, value)) {
		RETURN_TRUE;
	}
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ gene_application
 */
PHP_METHOD(gene_application, __get)
{
	zval *pzval = NULL;
	zend_string *name = NULL;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "S", &name) == FAILURE) {
		return;
	}

	if (!name) {
		RETURN_NULL();
	} else {
		zend_string *class_name = gene_get_class_name_fast();
		if (!class_name) { RETURN_NULL(); }
		pzval = gene_di_get_class(class_name, name);
		if (pzval) {
			RETURN_ZVAL(pzval, 1, 0);
		}
		RETURN_NULL();
	}
	RETURN_NULL();
}
/* }}} */

/*
 * {{{ gene_application
 * [GENE_FEATURE:2026-11-03] isset($app->x) support — mirrors __get's
 * class-scoped + DI/config lookup; true only for a non-null result.
 */
PHP_METHOD(gene_application, __isset)
{
	zval *pzval = NULL;
	zend_string *name = NULL;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "S", &name) == FAILURE) {
		return;
	}

	if (!name) {
		RETURN_FALSE;
	} else {
		zend_string *class_name = gene_get_class_name_fast();
		if (!class_name) { RETURN_FALSE; }
		pzval = gene_di_get_class(class_name, name);
		if (pzval) {
			ZVAL_DEREF(pzval);
			RETURN_BOOL(Z_TYPE_P(pzval) != IS_NULL);
		}
		RETURN_FALSE;
	}
}
/* }}} */

/*
 * {{{ gene_application_methods
 */
const zend_function_entry gene_application_methods[] = {
	PHP_ME(gene_application, __construct, gene_application_construct, ZEND_ACC_PUBLIC)
	PHP_ME(gene_application, getInstance, gene_application_get_instance, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, load, gene_application_load, ZEND_ACC_PUBLIC)
	PHP_ME(gene_application, autoload, gene_application_autoload, ZEND_ACC_PUBLIC)
	PHP_ME(gene_application, setMode, gene_application_set_mode, ZEND_ACC_PUBLIC)
	PHP_ME(gene_application, setView, gene_application_set_view, ZEND_ACC_PUBLIC)
	PHP_ME(gene_application, error, gene_application_error, ZEND_ACC_PUBLIC)
	PHP_ME(gene_application, exception, gene_application_exception, ZEND_ACC_PUBLIC)
	PHP_ME(gene_application, webscan, gene_application_webscan, ZEND_ACC_PUBLIC)
	PHP_ME(gene_application, run, gene_application_run, ZEND_ACC_PUBLIC)
	/* [GENE_FEATURE:2026-09-12] Swoole onRequest ���������տ� ���� see impl. */
	PHP_ME(gene_application, handleSwoole, gene_application_handle_swoole, ZEND_ACC_PUBLIC)
	/* [GENE_FEATURE:2026-09-12] FPM/Swoole ����װ���տ� + ��ʽ Pool ���š� */
	PHP_ME(gene_application, bootstrap, gene_application_bootstrap, ZEND_ACC_PUBLIC)
	PHP_ME(gene_application, pools, gene_application_pools, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, startPools, gene_application_start_pools, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, stopPoolTimers, gene_application_stop_pool_timers, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, closePools, gene_application_close_pools, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, requestId, gene_application_request_id, ZEND_ACC_PUBLIC)
	/* [GENE_SEC:2026-11-01] Security policy config methods (http/policy.c). */
	PHP_ME(gene_application, trustProxies, gene_application_cfg_arginfo, ZEND_ACC_PUBLIC)
	PHP_ME(gene_application, csrf, gene_application_cfg_arginfo, ZEND_ACC_PUBLIC)
	PHP_ME(gene_application, restGuard, gene_application_cfg_arginfo, ZEND_ACC_PUBLIC)
	PHP_ME(gene_application, secureHeaders, gene_application_cfg_arginfo, ZEND_ACC_PUBLIC)
	PHP_ME(gene_application, readonly, gene_application_cfg_arginfo, ZEND_ACC_PUBLIC)
	PHP_ME(gene_application, throttle, gene_application_cfg_arginfo, ZEND_ACC_PUBLIC)
	PHP_ME(gene_application, stop, gene_application_stop, ZEND_ACC_PUBLIC)
	PHP_ME(gene_application, isStopped, gene_application_is_stopped, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, workerReady, gene_application_get_method, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, waitWorkerReady, gene_application_wait_worker_ready, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, clearState, gene_application_get_method, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, destroyContext, gene_application_get_method, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, cleanup, gene_application_cleanup, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, prewarmCtxPool, gene_application_prewarm_ctx_pool, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, setResponse, gene_application_set_response, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, getMethod, gene_application_get_method, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, getPath, gene_application_get_path, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, getRouterUri, gene_application_get_uri, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, url, gene_application_arg_url, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, getLang, gene_application_get_lang, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, getModule, gene_application_get_module, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, getController, gene_application_get_controller, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, getAction, gene_application_get_action, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, setEnvironment, gene_application_set_environment, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, getEnvironment, gene_application_get_environment, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, getEnvironmentName, gene_application_get_environment_name, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, setRuntimeType, gene_application_set_runtime_type, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, getRuntimeType, gene_application_get_runtime_type, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, getRuntimeTypeName, gene_application_get_runtime_type_name, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, config, gene_application_config, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, params, gene_application_params, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_application, __get, gene_application_get, ZEND_ACC_PUBLIC)
	PHP_ME(gene_application, __set, gene_application_set, ZEND_ACC_PUBLIC)
	PHP_ME(gene_application, __isset, gene_application_get, ZEND_ACC_PUBLIC)
	{ NULL, NULL, NULL }
};
/* }}} */

/*
 * {{{ GENE_MINIT_FUNCTION
 */
GENE_MINIT_FUNCTION(application) {
	zend_class_entry gene_application;
	GENE_INIT_CLASS_ENTRY(gene_application, "Gene_Application", "Gene\\Application", gene_application_methods);
	gene_application_ce = zend_register_internal_class( &gene_application);
	gene_application_ce->ce_flags |= ZEND_ACC_FINAL;
#if PHP_VERSION_ID >= 80200
	gene_application_ce->ce_flags |= ZEND_ACC_ALLOW_DYNAMIC_PROPERTIES;
#endif

	//static
	zend_declare_property_null(gene_application_ce, ZEND_STRL(GENE_APPLICATION_INSTANCE), ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
	zend_declare_property_long(gene_application_ce, ZEND_STRL(GENE_APPLICATION_WEBSCAN_ENABLED), 0, ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
	zend_declare_property_null(gene_application_ce, ZEND_STRL(GENE_APPLICATION_WEBSCAN_CONFIG), ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
	zend_declare_property_null(gene_application_ce, ZEND_STRL(GENE_APPLICATION_WEBSCAN_CALLBACK), ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
	zend_declare_property_bool(gene_application_ce, ZEND_STRL(GENE_APPLICATION_REQUEST_ID_CONFIG), 0, ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
	/* [GENE_SEC:2026-11-01] Security policy configs (see http/policy.c). */
	zend_declare_property_bool(gene_application_ce, ZEND_STRL(GENE_APPLICATION_CSRF_CONFIG), 0, ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
	zend_declare_property_bool(gene_application_ce, ZEND_STRL(GENE_APPLICATION_REST_CONFIG), 0, ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
	zend_declare_property_bool(gene_application_ce, ZEND_STRL(GENE_APPLICATION_HEADERS_CONFIG), 0, ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
	zend_declare_property_bool(gene_application_ce, ZEND_STRL(GENE_APPLICATION_READONLY_CONFIG), 0, ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
	zend_declare_property_bool(gene_application_ce, ZEND_STRL(GENE_APPLICATION_THROTTLE_CONFIG), 0, ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);

	return SUCCESS; // @suppress("Symbol is not resolved")
}
/* }}} */

/*
 * Local variables:
 * tab-width: 4
 * c-basic-offset: 4
 * End:
 * vim600: noet sw=4 ts=4 fdm=marker
 * vim<600: noet sw=4 ts=4
 */


