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
#include "php_globals.h"
#include "main/SAPI.h"
#include "main/php_variables.h"
#include "Zend/zend_API.h"
#include "zend_exceptions.h"
#include <time.h>

#include "../gene.h"
#include "../http/request.h"
#include "../http/json.h"
#include "../http/ip.h"
#include "../common/common.h"
#include "../cache/memory.h"

zend_string *gene_crypto_unseal_str(zend_string *cipher, zend_string *ctx);

zend_class_entry * gene_request_ce;

static zval *gene_request_materialize_request(zval *attr);

static zval *gene_request_attr(void) {
	gene_request_context *ctx = gene_request_ctx();
	if (UNEXPECTED(Z_TYPE(ctx->request_attr) == IS_UNDEF || Z_TYPE(ctx->request_attr) == IS_NULL)) {
		/* [GENE_FIX:2026-04-27] IS_NULL is non-refcounted; the previous
		 * zval_ptr_dtor on it was a no-op and immediately overwritten by
		 * array_init_size below. Removed the dead branch. */
		/* [GENE_PERF:2026-04-24 v5.5.8] request_attr stores at most 8 track
		 * vars (POST/GET/COOKIE/SERVER/ENV/FILES/REQUEST/HEADER, indices 0-7).
		 * Pre-size the HashTable to 8 so the first burst of getVal()/setVal()
		 * calls don't trigger rehashes (prior default init grew 0��8��... on
		 * first insert). One-time cost: a handful of extra bucket slots. */
		array_init_size(&ctx->request_attr, 9);
	}
	return &ctx->request_attr;
}

/* [GENE_PERF:2026-04-23] In the previous implementation we rebuilt a brand-
 * new HashTable by iterating $server and adding every item refcounted into
 * a fresh array. With the move away from case-normalization that's become
 * a pure shallow clone �� setVal() already bumps the outer array refcount,
 * so we can simply share Swoole's original server HashTable. This removes
 * O(N) hash inserts + array allocation from every Swoole request. Behavior
 * is preserved because no write path mutates the stored array after init(). */
static void gene_request_set_server_val(zval *server) {
	setVal(3, server);

	/* Populate ctx->method and ctx->path directly from the server array so
	 * gene_ini_router() finds them preset.  This avoids the indirect
	 * getVal(TRACK_VARS_SERVER) lookup which can occasionally miss in
	 * high-concurrency Swoole scenarios.
	 * [GENE_PERF:2026-04-20] Fused copy+lowercase via single-pass loop for
	 * method. Only retain the path prefix of the URI. */
	if (GENE_G(runtime_type) >= 2) {
		gene_request_context *ctx = gene_request_ctx();
		zval *rm = zend_hash_str_find(Z_ARRVAL_P(server), ZEND_STRL("REQUEST_METHOD"));
		if (!rm) {
			rm = zend_hash_str_find(Z_ARRVAL_P(server), ZEND_STRL("request_method"));
		}
		if (rm && Z_TYPE_P(rm) == IS_STRING) {
			size_t mlen = Z_STRLEN_P(rm);
			const char *msrc = Z_STRVAL_P(rm);
			char *mdst = emalloc(mlen + 1);
			size_t mi;
			unsigned char mc;
			for (mi = 0; mi < mlen; mi++) {
				mc = (unsigned char)msrc[mi];
				mdst[mi] = (mc >= 'A' && mc <= 'Z') ? (char)(mc | 0x20) : (char)mc;
			}
			mdst[mlen] = '\0';
			if (ctx->method) {
				efree(ctx->method);
			}
			ctx->method = mdst;
			ctx->method_len = mlen;
		}
		zval *ru = zend_hash_str_find(Z_ARRVAL_P(server), ZEND_STRL("REQUEST_URI"));
		if (!ru) {
			ru = zend_hash_str_find(Z_ARRVAL_P(server), ZEND_STRL("request_uri"));
		}
		if (ru && Z_TYPE_P(ru) == IS_STRING) {
			if (ctx->path) {
				efree(ctx->path);
			}
			ctx->path_len = strcspn(Z_STRVAL_P(ru), "?");
			ctx->path = estrndup(Z_STRVAL_P(ru), ctx->path_len);
		}
	}
}

/* [GENE_PERF:2026-04-23] Same shallow-share rationale as set_server_val. */
static void gene_request_set_header_val(zval *header) {
	setVal(GENE_REQUEST_ATTR_HEADER, header);
}

void gene_request_input_invalidate(gene_request_context *ctx) {
	if (!ctx || !ctx->cold) return;
	if (Z_TYPE(GENE_CTX_COLD(ctx)->request_json) != IS_UNDEF) {
		zval_ptr_dtor(&GENE_CTX_COLD(ctx)->request_json);
		ZVAL_UNDEF(&GENE_CTX_COLD(ctx)->request_json);
	}
	if (GENE_CTX_COLD(ctx)->request_json_error) {
		zend_string_release(GENE_CTX_COLD(ctx)->request_json_error);
		GENE_CTX_COLD(ctx)->request_json_error = NULL;
	}
	GENE_CTX_COLD(ctx)->request_json_state = 0;
}

/** {{{ ARG_INFO
 */
ZEND_BEGIN_ARG_INFO_EX(geme_request_void_arginfo, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(geme_request_construct_arginfo, 0, 0, 0)
	ZEND_ARG_INFO(0, debug)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(geme_request_get_param_arginfo, 0, 0, 0)
	ZEND_ARG_INFO(0, key)
	ZEND_ARG_INFO(0, value)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(geme_request_url_param, 0, 0, 0)
    ZEND_ARG_INFO(0, key)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_request_init_arginfo, 0, 0, 0)
	ZEND_ARG_INFO(0, get)
	ZEND_ARG_INFO(0, post)
	ZEND_ARG_INFO(0, cookie)
	ZEND_ARG_INFO(0, server)
	ZEND_ARG_INFO(0, env)
	ZEND_ARG_INFO(0, files)
	ZEND_ARG_INFO(0, request)
	ZEND_ARG_INFO(0, header)
	ZEND_ARG_INFO(0, rawContent)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_request_init_swoole_arginfo, 0, 0, 1)
	ZEND_ARG_TYPE_INFO(0, request, IS_OBJECT, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_request_get_arginfo, 0, 0, 1)
	ZEND_ARG_INFO(0, name)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_request_input_arginfo, 0, 0, 0)
	ZEND_ARG_INFO(0, key)
	ZEND_ARG_INFO(0, default_value)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_request_set_arginfo, 0, 0, 2)
	ZEND_ARG_INFO(0, name)
	ZEND_ARG_INFO(0, value)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_request_scope_arginfo, 0, 0, 2)
	ZEND_ARG_ARRAY_INFO(0, get, 0)
	ZEND_ARG_ARRAY_INFO(0, post, 0)
	ZEND_ARG_ARRAY_INFO(0, files, 1)
	ZEND_ARG_ARRAY_INFO(0, request, 1)
ZEND_END_ARG_INFO()
/* }}} */

/* {{{ arginfo */
ZEND_BEGIN_ARG_INFO_EX(gene_request_is_internal_arginfo, 0, 0, 0)
	ZEND_ARG_INFO(0, ip)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_request_sealed_cookie_arginfo, 0, 0, 1)
	ZEND_ARG_INFO(0, name)
ZEND_END_ARG_INFO()
/* }}} */

static const zend_ulong gene_request_stack_idxs[] = {
	TRACK_VARS_POST, TRACK_VARS_GET, TRACK_VARS_FILES, TRACK_VARS_REQUEST, GENE_REQUEST_ATTR_HEADER, GENE_REQUEST_ATTR_RAW
};

static void gene_request_dup_zval(zval *dst, zval *src) {
	if (Z_TYPE_P(src) == IS_ARRAY) {
		ZVAL_ARR(dst, zend_array_dup(Z_ARR_P(src)));
	} else {
		ZVAL_COPY(dst, src);
	}
}

static void gene_request_snap_copy_index(HashTable *attr, HashTable *snap, zend_ulong idx) {
	zval *src = zend_hash_index_find(attr, idx);
	zval dst;
	if (!src) {
		ZVAL_NULL(&dst);
		zend_hash_index_update(snap, idx, &dst);
		return;
	}
	gene_request_dup_zval(&dst, src);
	zend_hash_index_update(snap, idx, &dst);
}

static void gene_request_restore_index(HashTable *attr, HashTable *snap, zend_ulong idx) {
	zval *src = zend_hash_index_find(snap, idx);
	if (!src || Z_TYPE_P(src) == IS_NULL || Z_TYPE_P(src) == IS_UNDEF) {
		zend_hash_index_del(attr, idx);
		return;
	}
	{
		zval copy;
		gene_request_dup_zval(&copy, src);
		zend_hash_index_update(attr, idx, &copy);
	}
}

int gene_request_snapshot_ctx(gene_request_context *ctx, zend_long *depth_out) {
	zval *attr;
	zval snap;
	zend_long n;
	size_t i;

	if (depth_out) {
		*depth_out = 0;
	}
	if (Z_TYPE(GENE_CTX_COLD(ctx)->request_stack) != IS_ARRAY) {
		array_init(&GENE_CTX_COLD(ctx)->request_stack);
	}
	n = zend_hash_num_elements(Z_ARRVAL(GENE_CTX_COLD(ctx)->request_stack));
	if (n >= GENE_REQUEST_STACK_MAX) {
		zend_throw_exception_ex(NULL, 0, "Gene\\Request snapshot stack overflow (max %d)", GENE_REQUEST_STACK_MAX);
		return FAILURE;
	}
	if (Z_TYPE(ctx->request_attr) != IS_ARRAY) {
		array_init_size(&ctx->request_attr, 10);
	}
	attr = &ctx->request_attr;
	/* [GENE_PERF:2026-09-21 V3-2.3] Snapshot index list contains
	 * TRACK_VARS_REQUEST: materialize the lazy merged bag first so the
	 * snapshot/restore pair keeps the exact pre-scope bag contents. */
	if (ctx->request_bags_inited
			&& !zend_hash_index_exists(Z_ARRVAL_P(attr), TRACK_VARS_REQUEST)) {
		gene_request_materialize_request(attr);
	}
	array_init_size(&snap, 6);
	for (i = 0; i < sizeof(gene_request_stack_idxs) / sizeof(gene_request_stack_idxs[0]); i++) {
		gene_request_snap_copy_index(Z_ARRVAL_P(attr), Z_ARRVAL(snap), gene_request_stack_idxs[i]);
	}
	add_next_index_zval(&GENE_CTX_COLD(ctx)->request_stack, &snap);
	if (depth_out) {
		*depth_out = n + 1;
	}
	return SUCCESS;
}

int gene_request_snapshot(zend_long *depth_out) {
	return gene_request_snapshot_ctx(gene_request_ctx(), depth_out);
}

int gene_request_restore_ctx(gene_request_context *ctx) {
	zval *last = NULL;
	zend_ulong last_idx = 0;
	zend_string *str_key = NULL;
	int found = 0;
	size_t i;

	if (!ctx || !ctx->cold || Z_TYPE(ctx->cold->request_stack) != IS_ARRAY) {
		return 0;
	}
	if (zend_hash_num_elements(Z_ARRVAL(GENE_CTX_COLD(ctx)->request_stack)) <= 0) {
		return 0;
	}
	ZEND_HASH_REVERSE_FOREACH_KEY_VAL(Z_ARRVAL(GENE_CTX_COLD(ctx)->request_stack), last_idx, str_key, last) {
		(void)str_key;
		found = 1;
		break;
	} ZEND_HASH_FOREACH_END();
	if (!found || !last || Z_TYPE_P(last) != IS_ARRAY) {
		if (found && !str_key) {
			zend_hash_index_del(Z_ARRVAL(GENE_CTX_COLD(ctx)->request_stack), last_idx);
		}
		return 0;
	}
	if (Z_TYPE(ctx->request_attr) != IS_ARRAY) {
		array_init_size(&ctx->request_attr, 10);
	}
	for (i = 0; i < sizeof(gene_request_stack_idxs) / sizeof(gene_request_stack_idxs[0]); i++) {
		gene_request_restore_index(Z_ARRVAL(ctx->request_attr), Z_ARRVAL_P(last), gene_request_stack_idxs[i]);
	}
	/* The cached CGI view may still contain headers from the inner scope. */
	zend_hash_index_del(Z_ARRVAL(ctx->request_attr), GENE_REQUEST_ATTR_SERVER_VIEW);
	gene_request_input_invalidate(ctx);
	zend_hash_index_del(Z_ARRVAL(GENE_CTX_COLD(ctx)->request_stack), last_idx);
	if (zend_hash_num_elements(Z_ARRVAL(GENE_CTX_COLD(ctx)->request_stack)) == 0) {
		zend_hash_clean(Z_ARRVAL(GENE_CTX_COLD(ctx)->request_stack));
	}
	return 1;
}

int gene_request_restore(void) {
	return gene_request_restore_ctx(gene_request_ctx());
}

void gene_request_stack_drain(gene_request_context *ctx) {
	if (!ctx || !ctx->cold) {
		return;
	}
	if (Z_TYPE(GENE_CTX_COLD(ctx)->request_stack) == IS_ARRAY) {
		while (gene_request_restore_ctx(ctx)) {
		}
		zval_ptr_dtor(&GENE_CTX_COLD(ctx)->request_stack);
	} else if (Z_TYPE(GENE_CTX_COLD(ctx)->request_stack) != IS_UNDEF) {
		zval_ptr_dtor(&GENE_CTX_COLD(ctx)->request_stack);
	}
	ZVAL_UNDEF(&GENE_CTX_COLD(ctx)->request_stack);
}

static void gene_request_set_dup(zend_ulong type, zval *value) {
	zval copy;
	gene_request_dup_zval(&copy, value);
	setVal(type, &copy);
	zval_ptr_dtor(&copy);
}

/* [GENE_PERF:2026-09-21 V3-2.3] Materialize the merged $_REQUEST bag (GET
 * first, POST overrides �� the historical order) on first touch instead of at
 * init() time. Only used once request_bags_inited marks the bags as
 * gene-managed; returns the stored zval or NULL. */
static zval *gene_request_materialize_request(zval *attr) {
	zval merged;
	zval *get = zend_hash_index_find(Z_ARRVAL_P(attr), TRACK_VARS_GET);
	zval *post = zend_hash_index_find(Z_ARRVAL_P(attr), TRACK_VARS_POST);
	zend_long get_count = (get && Z_TYPE_P(get) == IS_ARRAY) ? zend_hash_num_elements(Z_ARRVAL_P(get)) : 0;
	zend_long post_count = (post && Z_TYPE_P(post) == IS_ARRAY) ? zend_hash_num_elements(Z_ARRVAL_P(post)) : 0;

	array_init_size(&merged, get_count + post_count);
	if (get && Z_TYPE_P(get) == IS_ARRAY) {
		zend_hash_copy(Z_ARRVAL(merged), Z_ARRVAL_P(get), (copy_ctor_func_t) zval_add_ref);
	}
	if (post && Z_TYPE_P(post) == IS_ARRAY) {
		zend_hash_copy(Z_ARRVAL(merged), Z_ARRVAL_P(post), (copy_ctor_func_t) zval_add_ref);
	}
	/* zend_hash_index_update takes ownership of merged �� no dtor here. */
	return zend_hash_index_update(Z_ARRVAL_P(attr), TRACK_VARS_REQUEST, &merged);
}

static void gene_request_bags_commit(zval *request) {
	gene_request_context *ctx = gene_request_ctx();
	if (request && Z_TYPE_P(request) == IS_ARRAY) {
		gene_request_set_dup(TRACK_VARS_REQUEST, request);
	} else if (Z_TYPE(ctx->request_attr) == IS_ARRAY) {
		zend_hash_index_del(Z_ARRVAL(ctx->request_attr), TRACK_VARS_REQUEST);
	}
	ctx->request_bags_inited = 1;
}

void gene_request_scope(zval *get, zval *post, zval *files, zval *request) {
	if (get && Z_TYPE_P(get) == IS_ARRAY) {
		gene_request_set_dup(TRACK_VARS_GET, get);
	}
	if (post && Z_TYPE_P(post) == IS_ARRAY) {
		gene_request_set_dup(TRACK_VARS_POST, post);
	}
	if (files && Z_TYPE_P(files) == IS_ARRAY) {
		gene_request_set_dup(TRACK_VARS_FILES, files);
	}
	gene_request_bags_commit(request);
}

zval * request_query(zend_ulong type, char * name, size_t len) {
	zval *carrier = NULL, *ret;
	/* [GENE_PERF:2026-05-04] In Swoole/coroutine mode (runtime_type >= 2),
	 * superglobals are already pre-populated by the runtime on each request,
	 * so the JIT auto-globals check is pure overhead. Force-skip it there. */
	bool jit_initialization = (GENE_G(runtime_type) >= 2) ? 0 : PG(auto_globals_jit);

	switch (type) {
	case TRACK_VARS_POST:
	case TRACK_VARS_GET:
	case TRACK_VARS_FILES:
		carrier = &PG(http_globals)[type];
		break;
	case TRACK_VARS_COOKIE:
		/* PHP 8+ auto_globals_jit: $_COOKIE is populated on first use. Reading
		 * PG(http_globals)[TRACK_VARS_COOKIE] from C without activating the
		 * autoglobal left the array empty (e.g. Gene_Session ctor before any
		 * userland $_COOKIE access), breaking session id under php-cgi.
		 * [GENE_FIX:2026-05-24] Use zend_is_auto_global_str (char* / size_t
		 * variant) instead of caching a static zend_string * keyed by
		 * zend_string_init_interned(...,1). Under opcache.file_cache_only=1
		 * the latter degrades to a request-scope string and the static
		 * pointer dangles after RSHUTDOWN, observed as fatal
		 * Allowed memory size exhausted (tried to allocate 171798691872
		 * bytes reads of garbage ZSTR_LEN on the next request. */
		if (jit_initialization) {
			zend_is_auto_global_str(ZEND_STRL("_COOKIE"));
		}
		carrier = &PG(http_globals)[type];
		break;
	case TRACK_VARS_ENV:
		if (jit_initialization) {
			zend_is_auto_global_str(ZEND_STRL("_ENV"));
		}
		carrier = &PG(http_globals)[type];
		break;
	case TRACK_VARS_SERVER:
		if (jit_initialization) {
			zend_is_auto_global_str(ZEND_STRL("_SERVER"));
		}
		carrier = &PG(http_globals)[type];
		break;
	case TRACK_VARS_REQUEST:
		if (jit_initialization) {
			zend_is_auto_global_str(ZEND_STRL("_REQUEST"));
		}
		carrier = zend_hash_str_find(&EG(symbol_table), ZEND_STRL("_REQUEST"));
		break;
	default:
		break;
	}

	/* [GENE_FIX:2026-05-21 F4] $_REQUEST in EG(symbol_table) can be wrapped in
	 * IS_REFERENCE after user code does `$x = &$_REQUEST` (or any reference
	 * binding via output array, foreach &$v on a global, etc.). Without
	 * deref'ing here, the strict IS_ARRAY gate added in F1 would incorrectly
	 * reject a perfectly valid reference-to-array carrier and request_query()
	 * would return NULL �� breaking $_REQUEST reads.  Cheap (UNEXPECTED branch),
	 * applied to all carriers because PG(http_globals) slots are never
	 * IS_REFERENCE in practice and the macro is a no-op in that case. */
	if (carrier) {
		ZVAL_DEREF(carrier);
	}
	if (!carrier || Z_TYPE_P(carrier) != IS_ARRAY) {
		return NULL;
	}
	if (len == 0 || name == NULL) {
		return carrier;
	}
	if ((ret = zend_hash_str_find(Z_ARRVAL_P(carrier), (char *) name, len)) == NULL) {
		return NULL;
	}
	return ret;
}

/** {{{ void gene_merge_query_into_get(const char *qs, size_t qs_len)
 * Merge a raw query string into PHP's $_GET (same path as parse_str(): treat_data).
 * Direct treat_data avoids call_user_function / EG(function_table) lookup per request.
 */
void gene_merge_query_into_get(const char *qs, size_t qs_len)
{
	char *buf;
	zval *get_carrier;
	void (*treat_data)(int arg, char *str, zval *dest_array);

	if (!qs || qs_len == 0) {
		return;
	}

	get_carrier = request_query(TRACK_VARS_GET, NULL, 0);
	if (!get_carrier || Z_TYPE_P(get_carrier) != IS_ARRAY) {
		return;
	}

	buf = estrndup(qs, qs_len);
	if (UNEXPECTED(!buf)) {
		return;
	}

	treat_data = sapi_module.treat_data;
	if (UNEXPECTED(!treat_data)) {
		treat_data = php_default_treat_data;
	}
	treat_data(PARSE_STRING, buf, get_carrier);
}
/* }}} */

void setVal(zend_ulong type, zval *value) {
	zval *attr = gene_request_attr();

	if (Z_TYPE_P(attr) ==  IS_ARRAY) {
		Z_TRY_ADDREF_P(value);
		zend_hash_index_update(Z_ARRVAL_P(attr), type, value);
	}
}

/* [GENE_FIX:2026-11-02] FPM header bag: the HEADER carrier (index 7) is only
 * populated by Request::init()/initSwoole(); under php-cgi/FPM no caller ever
 * fills it, so Request::header() silently returned NULL for every header
 * (breaking e.g. Sec-Fetch-Site CSRF checks). Build the bag lazily from
 * $_SERVER on first access: HTTP_* keys lose their prefix, underscores become
 * dashes, names are lowercased — the same shape Swoole/PSR callers populate,
 * which the lowercase fallback below already expects. CONTENT_TYPE and
 * CONTENT_LENGTH carry no HTTP_ prefix in $_SERVER and are mapped too. */
static zval *gene_request_materialize_headers(zval *attr) {
	zval headers;
	/* Prefer an injected server bag (Request::init/initSwoole set it via
	 * set_server_val); only fall back to the real $_SERVER when absent —
	 * under FPM the two are the same array. */
	zval *server = zend_hash_index_find(Z_ARRVAL_P(attr), TRACK_VARS_SERVER);
	if (!server || Z_TYPE_P(server) != IS_ARRAY) {
		server = request_query(TRACK_VARS_SERVER, NULL, 0);
	}
	array_init(&headers);
	if (server && Z_TYPE_P(server) == IS_ARRAY) {
		zend_string *key;
		zval *entry;
		ZEND_HASH_FOREACH_STR_KEY_VAL(Z_ARRVAL_P(server), key, entry) {
			const char *name;
			size_t nl;
			char lower[256];
			size_t i;
			if (!key) {
				continue;
			}
			if (ZSTR_LEN(key) > 5 && memcmp(ZSTR_VAL(key), "HTTP_", 5) == 0) {
				name = ZSTR_VAL(key) + 5;
				nl = ZSTR_LEN(key) - 5;
			} else if (zend_string_equals_literal(key, "CONTENT_TYPE")
					|| zend_string_equals_literal(key, "CONTENT_LENGTH")) {
				name = ZSTR_VAL(key);
				nl = ZSTR_LEN(key);
			} else {
				continue;
			}
			if (nl == 0 || nl >= sizeof(lower)) {
				continue;
			}
			for (i = 0; i < nl; i++) {
				unsigned char c = (unsigned char) name[i];
				lower[i] = (c == '_') ? '-' : ((c >= 'A' && c <= 'Z') ? (char)(c | 0x20) : (char)c);
			}
			Z_TRY_ADDREF_P(entry);
			zend_hash_str_update(Z_ARRVAL(headers), lower, nl, entry);
		} ZEND_HASH_FOREACH_END();
	}
	/* zend_hash_index_update takes ownership of headers — no dtor here. */
	return zend_hash_index_update(Z_ARRVAL_P(attr), GENE_REQUEST_ATTR_HEADER, &headers);
}

/* [GENE_FEATURE:2026-11-04] FPM-style server name → header-bag name:
 * "HTTP_X_FORWARDED_FOR" → "x-forwarded-for"; the prefixed pair
 * CONTENT_TYPE/CONTENT_LENGTH (which carry no HTTP_ in $_SERVER) map back
 * to "content-type"/"content-length". Lets injected Swoole-shaped requests
 * answer the same by-name lookups FPM resolves out of $_SERVER — pure stack
 * conversion plus one header probe, only on the miss path. */
static zval *gene_request_server_header_fallback(const char *name, size_t len) {
	char hname[256];
	const char *src;
	size_t i, nl;

	if (len > 5 && memcmp(name, "HTTP_", 5) == 0) {
		src = name + 5;
		nl = len - 5;
	} else if ((len == sizeof("CONTENT_TYPE") - 1 && memcmp(name, "CONTENT_TYPE", sizeof("CONTENT_TYPE") - 1) == 0)
			|| (len == sizeof("CONTENT_LENGTH") - 1 && memcmp(name, "CONTENT_LENGTH", sizeof("CONTENT_LENGTH") - 1) == 0)) {
		src = name;
		nl = len;
	} else {
		return NULL;
	}
	if (nl == 0 || nl >= sizeof(hname)) {
		return NULL;
	}
	for (i = 0; i < nl; i++) {
		unsigned char c = (unsigned char) src[i];
		hname[i] = (c == '_') ? '-' : ((c >= 'A' && c <= 'Z') ? (char) (c | 0x20) : (char) c);
	}
	return getVal(GENE_REQUEST_ATTR_HEADER, hname, nl);
}

/* [GENE_FEATURE:2026-11-04] Lazily materialize an FPM-shaped view of the
 * injected server bag for whole-bag server() reads: CGI keys are uppercased
 * and every header becomes HTTP_* (content-type/content-length map to
 * CONTENT_TYPE/CONTENT_LENGTH — the $_SERVER convention). Built once per
 * request and cached at GENE_REQUEST_ATTR_SERVER_VIEW; init() drops the
 * slot so a re-init rebuilds from fresh bags. Whole-bag consumers (webscan
 * header probes, server() iteration) see the same shape FPM's $_SERVER
 * exposes; by-name lookups never touch this array. */
static zval *gene_request_materialize_server_view(zval *attr, zval *server) {
	zval view, *entry, *hdrs;
	zend_string *key;
	zend_ulong numkey;

	array_init_size(&view,
		(server && Z_TYPE_P(server) == IS_ARRAY ? zend_hash_num_elements(Z_ARRVAL_P(server)) : 0) + 16);
	if (server && Z_TYPE_P(server) == IS_ARRAY) {
		ZEND_HASH_FOREACH_KEY_VAL(Z_ARRVAL_P(server), numkey, key, entry) {
			Z_TRY_ADDREF_P(entry);
			if (!key) {
				zend_hash_index_update(Z_ARRVAL(view), numkey, entry);
				continue;
			}
			{
				zend_string *ukey = zend_string_init(ZSTR_VAL(key), ZSTR_LEN(key), 0);
				char *up = ZSTR_VAL(ukey);
				size_t i;
				for (i = 0; i < ZSTR_LEN(ukey); i++) {
					unsigned char c = (unsigned char) up[i];
					up[i] = (c >= 'a' && c <= 'z') ? (char) (c & 0xdf) : (char) c;
				}
				zend_hash_update(Z_ARRVAL(view), ukey, entry);
				zend_string_release(ukey);
			}
		} ZEND_HASH_FOREACH_END();
	}
	hdrs = zend_hash_index_find(Z_ARRVAL_P(attr), GENE_REQUEST_ATTR_HEADER);
	if (!hdrs || Z_TYPE_P(hdrs) != IS_ARRAY) {
		hdrs = gene_request_materialize_headers(attr);
	}
	if (hdrs && Z_TYPE_P(hdrs) == IS_ARRAY) {
		ZEND_HASH_FOREACH_STR_KEY_VAL(Z_ARRVAL_P(hdrs), key, entry) {
			char hbuf[256];
			const char *hn;
			size_t i, nl;
			if (!key) {
				continue;
			}
			hn = ZSTR_VAL(key);
			nl = ZSTR_LEN(key);
			if (zend_string_equals_literal(key, "content-type")) {
				hn = "CONTENT_TYPE";
				nl = sizeof("CONTENT_TYPE") - 1;
			} else if (zend_string_equals_literal(key, "content-length")) {
				hn = "CONTENT_LENGTH";
				nl = sizeof("CONTENT_LENGTH") - 1;
			} else {
				/* Underscored names would collide with their dashed twin
				 * (x_forwarded_for vs x-forwarded-for → HTTP_X_FORWARDED_FOR);
				 * drop them like nginx's underscores_in_headers off. */
				if (nl == 0 || nl + 5 >= sizeof(hbuf) || memchr(hn, '_', nl)) {
					continue;
				}
				memcpy(hbuf, "HTTP_", 5);
				for (i = 0; i < nl; i++) {
					unsigned char c = (unsigned char) hn[i];
					hbuf[5 + i] = (c == '-') ? '_' : ((c >= 'a' && c <= 'z') ? (char) (c & 0xdf) : (char) c);
				}
				hn = hbuf;
				nl += 5;
			}
			Z_TRY_ADDREF_P(entry);
			zend_hash_str_update(Z_ARRVAL(view), hn, nl, entry);
		} ZEND_HASH_FOREACH_END();
	}
	/* zend_hash_index_update takes ownership of view — no dtor here. */
	return zend_hash_index_update(Z_ARRVAL_P(attr), GENE_REQUEST_ATTR_SERVER_VIEW, &view);
}

/* By-name header lookup with no header bag: probe the server bag directly
 * ("x-foo" → "HTTP_X_FOO") instead of materializing the whole bag. */
static zval *gene_request_header_probe_server(zval *attr, const char *name, size_t len) {
	char sname[256];
	const char *prefix = "HTTP_";
	size_t plen = 5, i;
	zval *server, *result;

	server = zend_hash_index_find(Z_ARRVAL_P(attr), TRACK_VARS_SERVER);
	if (!server || Z_TYPE_P(server) != IS_ARRAY) {
		server = request_query(TRACK_VARS_SERVER, NULL, 0);
	}
	if (!server || Z_TYPE_P(server) != IS_ARRAY || len == 0) {
		return NULL;
	}
	if ((len == sizeof("content-type") - 1 && strncasecmp(name, "content-type", len) == 0)
			|| (len == sizeof("content-length") - 1 && strncasecmp(name, "content-length", len) == 0)) {
		plen = 0;
	}
	if (len + plen >= sizeof(sname)) {
		return NULL;
	}
	memcpy(sname, prefix, plen);
	for (i = 0; i < len; i++) {
		unsigned char c = (unsigned char) name[i];
		sname[plen + i] = (c == '-') ? '_' : ((c >= 'a' && c <= 'z') ? (char) (c & 0xdf) : (char) c);
	}
	result = zend_hash_str_find(Z_ARRVAL_P(server), sname, plen + len);
	if (result || !gene_request_ctx()->request_bags_inited) {
		return result;
	}
	/* Injected Swoole-shaped server bags carry lowercase keys. */
	for (i = 0; i < plen + len; i++) {
		unsigned char c = (unsigned char) sname[i];
		sname[i] = (c >= 'A' && c <= 'Z') ? (char) (c | 0x20) : (char) c;
	}
	return zend_hash_str_find(Z_ARRVAL_P(server), sname, plen + len);
}

zval *getVal(zend_ulong type, char *name, size_t len) {
	zval *attr = gene_request_attr();
	zval *val = NULL;

	if (EXPECTED(Z_TYPE_P(attr) == IS_ARRAY)) {
		val = zend_hash_index_find(Z_ARRVAL_P(attr), type);
		if (UNEXPECTED(val == NULL)) {
			/* [GENE_PERF:2026-09-21 V3-2.3] The merged $_REQUEST bag is built
			 * lazily here instead of eagerly in init_bags()/scope(); the
			 * request_bags_inited flag keeps an FPM request that never ran
			 * init() on the real $_REQUEST superglobal path below. */
			if (type == TRACK_VARS_REQUEST && gene_request_ctx()->request_bags_inited) {
				val = gene_request_materialize_request(attr);
			} else if (type == GENE_REQUEST_ATTR_HEADER) {
				if (name != NULL && len > 0) {
					return gene_request_header_probe_server(attr, name, len);
				}
				val = gene_request_materialize_headers(attr);
			} else {
				/* [GENE_PERF:2026-04-24 v5.5.8] Slow path (first touch of this
				 * track-var per request). Use the zend_hash_index_update return
				 * value directly instead of re-querying, shaving one hash probe
				 * off every initial GET/POST/... access. */
				zval *source = request_query(type, NULL, 0);
				if (source) {
					Z_TRY_ADDREF_P(source);
					val = zend_hash_index_update(Z_ARRVAL_P(attr), type, source);
				}
			}
		}
		if (len == 0 || name == NULL) {
			/* [GENE_FEATURE:2026-11-04] Whole-bag server() on an injected
			 * request returns the cached FPM-shaped view instead of the raw
			 * Swoole-shaped bag; skipped for real FPM requests (bags never
			 * inited → $_SERVER passes through untouched). */
			if (type == TRACK_VARS_SERVER
					&& gene_request_ctx()->request_bags_inited) {
				zval *view = zend_hash_index_find(Z_ARRVAL_P(attr), GENE_REQUEST_ATTR_SERVER_VIEW);
				return view ? view : gene_request_materialize_server_view(attr, val);
			}
			return val;
		}
		if (val && Z_TYPE_P(val) == IS_ARRAY) {
			zval *result = zend_hash_str_find(Z_ARRVAL_P(val), name, len);
			if (result) {
				return result;
			}
			/* [GENE_PERF:2026-05-21 F6] Lowercase fallback for SERVER (3) and
			 * HEADER (7) carriers �� Swoole/PSR populate these with lowercase
			 * keys, while userland often queries with the canonical uppercase
			 * form (e.g. "HTTP_X_REQUESTED_WITH"). Single fused copy+lowercase
			 * pass into a 256-byte stack buffer; merged from two identical
			 * blocks. The `len > 0` guard from the prior version is dropped
			 * because the early `len == 0 || name == NULL` check above already
			 * returned for that case. */
			if ((type == TRACK_VARS_SERVER || type == GENE_REQUEST_ATTR_HEADER) && len < 256) {
				char lower_name[256];
				size_t i;
				unsigned char c;
				for (i = 0; i < len; i++) {
					c = (unsigned char)name[i];
					lower_name[i] = (c >= 'A' && c <= 'Z') ? (char)(c | 0x20) : (char)c;
				}
				lower_name[len] = '\0';
				result = zend_hash_str_find(Z_ARRVAL_P(val), lower_name, len);
				if (result || type == GENE_REQUEST_ATTR_HEADER
						|| !gene_request_ctx()->request_bags_inited) {
					return result;
				}
				/* [GENE_FEATURE:2026-11-04] SERVER by-name miss on an injected
				 * bag: HTTP_* / CONTENT_* names fall through to the header bag
				 * so Swoole requests resolve the same names FPM finds in
				 * $_SERVER. */
				return gene_request_server_header_fallback(name, len);
			}
			return NULL;
		}
		return NULL;
	}
	/* Injected bags with no usable server array at all still honour the
	 * HTTP_* / CONTENT_* → header fallthrough (e.g. init() without a server
	 * arg on a SAPI lacking $_SERVER). */
	if (type == TRACK_VARS_SERVER && name != NULL && len > 0
			&& gene_request_ctx()->request_bags_inited) {
		return gene_request_server_header_fallback(name, len);
	}
	return NULL;
}

/*
 * {{{ gene_request
 */
PHP_METHOD(gene_request, __construct) {
	zend_long debug = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|l", &debug) == FAILURE) {
		RETURN_NULL();
	}
	RETURN_NULL();
}
/* }}} */

/** {{{ public gene_request::get(mixed $name, mixed $default = NULL)
 */
GENE_REQUEST_METHOD(gene_request, get, TRACK_VARS_GET);
/* }}} */

/** {{{ public gene_request::post(mixed $name, mixed $default = NULL)
 */
GENE_REQUEST_METHOD(gene_request, post, TRACK_VARS_POST);
/* }}} */

/** {{{ public gene_request::request(mixed $name, mixed $default = NULL)
 */
GENE_REQUEST_METHOD(gene_request, request, TRACK_VARS_REQUEST);
/* }}} */

/** {{{ public gene_request::files(mixed $name, mixed $default = NULL)
 */
GENE_REQUEST_METHOD(gene_request, files, TRACK_VARS_FILES);
/* }}} */

/** {{{ public gene_request::cookie(mixed $name, mixed $default = NULL)
 */
GENE_REQUEST_METHOD(gene_request, cookie, TRACK_VARS_COOKIE);
/* }}} */

/** {{{ public gene_request::server(mixed $name, mixed $default = NULL)
 */
GENE_REQUEST_METHOD(gene_request, server, TRACK_VARS_SERVER);
/* }}} */

/** {{{ public gene_request::env(mixed $name, mixed $default = NULL)
 */
GENE_REQUEST_METHOD(gene_request, env, TRACK_VARS_ENV);
/* }}} */

/** {{{ public gene_request::isGet(void)
 */
GENE_REQUEST_IS_METHOD(gene_request, Get);
/* }}} */

/** {{{ public gene_request::isPost(void)
 */
GENE_REQUEST_IS_METHOD(gene_request, Post);
/* }}} */

/** {{{ public gene_request::isPut(void)
 */
GENE_REQUEST_IS_METHOD(gene_request, Put);
/* }}} */

/** {{{ public gene_request::isHead(void)
 */
GENE_REQUEST_IS_METHOD(gene_request, Head);
/* }}} */

/** {{{ public gene_request::isOptions(void)
 */
GENE_REQUEST_IS_METHOD(gene_request, Options);
/* }}} */

/** {{{ public gene_request::isOptions(void)
 */
GENE_REQUEST_IS_METHOD(gene_request, Delete);
/* }}} */

/** {{{ public gene_request::isCli(void)
 */
GENE_REQUEST_IS_METHOD(gene_request, Cli);
/* }}} */

/** {{{ public gene_request::isSecure(void)
 * [GENE_FEATURE:2026-08-07] HTTPS detection. Checks, in order:
 *  1. $_SERVER['HTTPS'] �� non-empty and not "off" (the de-facto standard);
 *  2. X-Forwarded-Proto: https (reverse-proxy deployments);
 *  3. SERVER_PORT == 443 (fallback for SAPIs that omit HTTPS).
 * Under Swoole these keys come from Request::init()'s server array.
 */
PHP_METHOD(gene_request, isSecure) {
	/* [GENE_SEC:2026-11-01 S1] Delegates to gene_request_is_secure() so the
	 * X-Forwarded-Proto hop is gated by the trusted-proxy table when one is
	 * configured (spoofed XFP from an untrusted client no longer flips HTTPS
	 * detection). Legacy behavior is kept while no proxies are configured. */
	RETURN_BOOL(gene_request_is_secure());
}
/* }}} */

/** {{{ proto public static gene_request::directIp(): ?string
 * TCP-layer peer address (REMOTE_ADDR only, never client-supplied headers). */
PHP_METHOD(gene_request, directIp) {
	zend_string *ip = gene_request_direct_ip();
	if (!ip) {
		RETURN_EMPTY_STRING();
	}
	RETURN_STR(ip);
}
/* }}} */

/** {{{ proto public static gene_request::ip(): ?string
 * Client IP resolved through the trusted-proxy table (right-most untrusted
 * XFF entry); equals directIp() while no proxies are configured. */
PHP_METHOD(gene_request, ip) {
	zend_string *ip = gene_request_client_ip();
	if (!ip) {
		RETURN_EMPTY_STRING();
	}
	RETURN_STR(ip);
}
/* }}} */

/** {{{ proto public static gene_request::ips(): array
 * Forwarding chain [client, ..., direct] for audit; empty list when the
 * direct peer is untrusted or no header is present. */
PHP_METHOD(gene_request, ips) {
	zend_string *direct;
	array_init(return_value);
	gene_trust_compile_ini();
	direct = gene_request_direct_ip();
	if (!direct) {
		return;
	}
	if (GENE_G(trust_cidr_n) > 0) {
		unsigned char bin[16];
		if (gene_ip_parse(ZSTR_VAL(direct), ZSTR_LEN(direct), bin)
				&& gene_cidr_match(bin, GENE_G(trust_cidrs), GENE_G(trust_cidr_n))) {
			uint32_t h;
			for (h = 0; h < GENE_G(trust_hdr_n); h++) {
				zend_string *hn = GENE_G(trust_hdrs)[h];
				zval *xff = getVal(GENE_REQUEST_ATTR_HEADER, ZSTR_VAL(hn), ZSTR_LEN(hn));
				if (xff && Z_TYPE_P(xff) == IS_STRING) {
					const char *s = Z_STRVAL_P(xff), *e = s + Z_STRLEN_P(xff), *p = s;
					while (p < e) {
						const char *c = memchr(p, ',', (size_t)(e - p));
						const char *a = p, *b = c ? c : e;
						while (a < b && (*a == ' ' || *a == '\t')) a++;
						while (b > a && (b[-1] == ' ' || b[-1] == '\t')) b--;
						if (b > a) {
							add_next_index_stringl(return_value, a, (size_t)(b - a));
						}
						p = c ? c + 1 : e;
					}
					break;
				}
			}
		}
	}
	add_next_index_str(return_value, direct);
}
/* }}} */

/** {{{ proto public static gene_request::isInternal([string $ip]): bool
 * Internal-network check. With no arg, judges the direct TCP peer — safe
 * for auth gates (client cannot fake REMOTE_ADDR). */
PHP_METHOD(gene_request, isInternal) {
	zend_string *ip = NULL;
	unsigned char bin[16];
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|S!", &ip) == FAILURE) {
		return;
	}
	if (!ip) {
		RETURN_BOOL(gene_request_ip_is_internal());
	}
	RETURN_BOOL(gene_ip_parse(ZSTR_VAL(ip), ZSTR_LEN(ip), bin) && gene_ip_is_internal(bin));
}
/* }}} */

/** {{{ proto public static gene_request::sealedCookie(string $name): ?string
 * Reads a cookie written by Response::sealedCookie(); tampered or foreign-
 * context values decode to NULL. */
PHP_METHOD(gene_request, sealedCookie) {
	zend_string *name = NULL;
	zval *v;
	zend_string *ctx, *plain;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "S", &name) == FAILURE) {
		return;
	}
	v = getVal(TRACK_VARS_COOKIE, ZSTR_VAL(name), ZSTR_LEN(name));
	if (!v || Z_TYPE_P(v) != IS_STRING || Z_STRLEN_P(v) == 0) {
		RETURN_NULL();
	}
	ctx = zend_string_init(ZEND_STRL("cookie."), 0);
	ctx = zend_string_extend(ctx, ZSTR_LEN(ctx) + ZSTR_LEN(name), 0);
	memcpy(ZSTR_VAL(ctx) + 7, ZSTR_VAL(name), ZSTR_LEN(name) + 1);
	plain = gene_crypto_unseal_str(Z_STR_P(v), ctx);
	zend_string_release(ctx);
	if (!plain) {
		RETURN_NULL();
	}
	/* plaintext = "<exp>\n<value>": embedded expiry (sealedCookie writes it
	 * into the blob, so a stale cookie can't be replayed past its lifetime) */
	{
		const char *nl = memchr(ZSTR_VAL(plain), '\n', ZSTR_LEN(plain));
		if (!nl) {
			zend_string_release(plain);
			RETURN_NULL();
		}
		{
			zend_long exp = ZEND_STRTOL(ZSTR_VAL(plain), NULL, 10);
			size_t vlen = ZSTR_LEN(plain) - (size_t)(nl - ZSTR_VAL(plain)) - 1;
			if (exp > 0 && (zend_long)time(NULL) > exp) {
				zend_string_release(plain);
				RETURN_NULL();
			}
			memmove(ZSTR_VAL(plain), nl + 1, vlen);
			ZSTR_LEN(plain) = vlen;
			ZSTR_VAL(plain)[vlen] = '\0';
		}
	}
	RETURN_STR(plain);
}
/* }}} */

/** {{{ public gene_request::header(mixed $name, mixed $default = NULL)
 */
GENE_REQUEST_METHOD(gene_request, header, GENE_REQUEST_ATTR_HEADER);
/* }}} */

/** {{{ public gene_request::isAjax()
 */
PHP_METHOD(gene_request, isAjax) {
	zval *header = getVal(TRACK_VARS_SERVER, ZEND_STRL("HTTP_X_REQUESTED_WITH"));
	/* [GENE_FIX:2026-04-27] strncasecmp("XMLHttpRequest", hdr, hdr_len) returns 0
	 * for any prefix of "XMLHttpRequest" (e.g. hdr="XML"), giving false positives.
	 * Require exact length match. */
	if (header && Z_TYPE_P(header) == IS_STRING
		&& Z_STRLEN_P(header) == sizeof("XMLHttpRequest") - 1
		&& strncasecmp("XMLHttpRequest", Z_STRVAL_P(header), sizeof("XMLHttpRequest") - 1) == 0) {
		RETURN_TRUE;
	}
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ public gene_request::getMethod()
 */
PHP_METHOD(gene_request, getMethod) {
	gene_request_context *ctx = gene_request_ctx();
	if (ctx->method) {
		/* [GENE_PERF:2026-04-20] RETURN_STRINGL with cached length avoids strlen(). */
		RETURN_STRINGL(ctx->method, ctx->method_len);
	}
	RETURN_NULL();
}
/* }}} */

/*
 * {{{ public gene_request::params($name)
 */
PHP_METHOD(gene_request, params) {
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

/* [GENE_FEATURE:2026-09-12] Shared request-bag population used by init()
 * and initSwoole(). Runs the JSON/raw invalidation prologue, then stores
 * only arguments carrying the expected type (array bags / string raw body).
 * init() semantics: absent args leave that bag untouched; initSwoole()
 * passes explicit empty arrays to honour its "missing property �� []" rule. */
static void gene_request_init_bags(zval *get, zval *post, zval *cookie, zval *server, zval *env, zval *files, zval *request, zval *header, zval *raw_content) {
	{
		gene_request_context *ctx = gene_request_ctx();
		gene_request_input_invalidate(ctx);
		if (Z_TYPE(ctx->request_attr) == IS_ARRAY) {
			zend_hash_index_del(Z_ARRVAL(ctx->request_attr), GENE_REQUEST_ATTR_RAW);
			/* The lazily materialized header bag is a snapshot of the OLD
			 * server bag — drop it on every init so a re-init without an
			 * explicit header arg rematerializes from the new server bag
			 * (stale headers leaked across init() calls otherwise). */
			zend_hash_index_del(Z_ARRVAL(ctx->request_attr), GENE_REQUEST_ATTR_HEADER);
			/* The FPM-shaped server view derives from (server, header) —
			 * drop it alongside so whole-bag reads rebuild from new bags. */
			zend_hash_index_del(Z_ARRVAL(ctx->request_attr), GENE_REQUEST_ATTR_SERVER_VIEW);
		}
	}
	if (raw_content && Z_TYPE_P(raw_content) == IS_STRING) {
		setVal(8, raw_content);
	}
	if (post && Z_TYPE_P(post) == IS_ARRAY) {
		setVal(0, post);
	}
	if (get && Z_TYPE_P(get) == IS_ARRAY) {
		setVal(1, get);
	}
	if (cookie && Z_TYPE_P(cookie) == IS_ARRAY) {
		setVal(2, cookie);
	}
	if (server && Z_TYPE_P(server) == IS_ARRAY) {
		gene_request_set_server_val(server);
	}
	if (env && Z_TYPE_P(env) == IS_ARRAY) {
		setVal(4, env);
	}
	if (files && Z_TYPE_P(files) == IS_ARRAY) {
		setVal(5, files);
	}
	/* [GENE_PERF:2026-09-21 V3-2.3] $_REQUEST is no longer merged eagerly: most
	 * requests never read it, so the two zend_hash_copy runs were pure cost.
	 * getVal(TRACK_VARS_REQUEST) materializes it on first miss. */
	gene_request_bags_commit(request);
	if (header && Z_TYPE_P(header) == IS_ARRAY) {
		gene_request_set_header_val(header);
	}
}

/*
 * {{{ public gene_request::init($get, $post, $cookie, $server, $env, $files, $request)
 */
PHP_METHOD(gene_request, init) {
	zval *get = NULL, *post = NULL, *cookie = NULL, *server = NULL, *env = NULL, *files = NULL, *request = NULL, *header = NULL, *raw_content = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|zzzzzzzzz", &get, &post, &cookie, &server, &env, &files, &request, &header, &raw_content) == FAILURE) {
		return;
	}
	gene_request_init_bags(get, post, cookie, server, env, files, request, header, raw_content);
	RETURN_TRUE;
}
/* }}} */

/* [GENE_FEATURE:2026-09-12] Silent property read for the duck-typed Swoole
 * request object. Returns the array zval or NULL when the property is
 * absent, UNDEF/NULL, a non-array value, or an IS_REFERENCE wrapper. A
 * throwing __get leaves EG(exception) pending for the caller to bail on. */
static zval *gene_request_swoole_prop(zval *obj, const char *name, size_t name_len, zval *rv) {
	zval *prop = zend_read_property(Z_OBJCE_P(obj), Z_OBJ_P(obj), name, name_len, 1, rv);
	if (prop && Z_TYPE_P(prop) == IS_REFERENCE) {
		prop = Z_REFVAL_P(prop);
	}
	if (!prop || Z_TYPE_P(prop) != IS_ARRAY) {
		return NULL;
	}
	return prop;
}

/* {{{ int gene_request_init_swoole(zval *request_obj)
 * [GENE_FEATURE:2026-09-12] Populate the request bags from a duck-typed
 * Swoole\Http\Request-like object. Bag sources: $request->get/post/cookie/
 * server/files/header (missing or non-array �� explicit empty array); ENV is
 * never injected; REQUEST follows init() semantics (auto GET+POST merge).
 * RAW comes from a single $request->rawContent() call; a missing method or
 * a throwing __get/rawContent surfaces a catchable Error, and a
 * non-string return (Swoole false on oversized bodies) maps to "empty body"
 * by leaving the raw bag unset. Bags are committed only after rawContent()
 * has run, so a failure never leaves a half-adapted request. Returns
 * FAILURE with a pending exception, SUCCESS otherwise. */
int gene_request_init_swoole(zval *request_obj) {
	zval rv[6], vals[6], raw_ret;
	zval *prop;
	zend_function *raw_fn;
	int i;
	static const char *prop_names[] = { "get", "post", "cookie", "server", "files", "header" };
	static const uint8_t prop_lens[] = { 3, 4, 6, 6, 5, 6 };

	for (i = 0; i < 6; i++) {
		prop = gene_request_swoole_prop(request_obj, prop_names[i], prop_lens[i], &rv[i]);
		if (prop) {
			/* Materialize into a request-owned zval: rawContent() may legally
			 * mutate the object and invalidate property-slot pointers. */
			ZVAL_COPY(&vals[i], prop);
		} else {
			/* [GENE_PERF:2026-09-21 V3-2.3] Shared immutable empty array: no
			 * HashTable allocation for absent bags; COW separates on any
			 * userland write, so behavior is identical to array_init. */
			ZVAL_EMPTY_ARRAY(&vals[i]);
		}
	}
	if (UNEXPECTED(EG(exception))) {
		for (i = 0; i < 6; i++) {
			zval_ptr_dtor(&vals[i]);
		}
		return FAILURE;
	}
	/* Explicit lookup instead of zend_call_method: a missing method there is
	 * an uncatchable E_ERROR that would kill the worker mid-request. */
	raw_fn = zend_hash_str_find_ptr(&Z_OBJCE_P(request_obj)->function_table, ZEND_STRL("rawcontent"));
	if (UNEXPECTED(!raw_fn)) {
		zend_throw_error(NULL, "Gene\\Request::initSwoole: %s::rawContent() is not implemented",
			ZSTR_VAL(Z_OBJCE_P(request_obj)->name));
		for (i = 0; i < 6; i++) {
			zval_ptr_dtor(&vals[i]);
		}
		return FAILURE;
	}
	ZVAL_UNDEF(&raw_ret);
	zend_call_known_function(raw_fn, Z_OBJ_P(request_obj), Z_OBJCE_P(request_obj), &raw_ret, 0, NULL, NULL);
	if (UNEXPECTED(EG(exception))) {
		for (i = 0; i < 6; i++) {
			zval_ptr_dtor(&vals[i]);
		}
		if (!Z_ISUNDEF(raw_ret)) {
			zval_ptr_dtor(&raw_ret);
		}
		return FAILURE;
	}
	gene_request_init_bags(&vals[0], &vals[1], &vals[2], &vals[3], NULL, &vals[4], NULL, &vals[5],
		(Z_TYPE(raw_ret) == IS_STRING) ? &raw_ret : NULL);
	for (i = 0; i < 6; i++) {
		zval_ptr_dtor(&vals[i]);
	}
	zval_ptr_dtor(&raw_ret);
	return SUCCESS;
}
/* }}} */

/*
 * {{{ public static gene_request::initSwoole(object $request)
 * Swoole request adapter: \Gene\Request::initSwoole($request) replaces the
 * nine-argument init() call in the Swoole onRequest hot path.
 */
PHP_METHOD(gene_request, initSwoole) {
	zval *request_obj = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "o", &request_obj) == FAILURE) {
		RETURN_FALSE;
	}
	if (gene_request_init_swoole(request_obj) == FAILURE) {
		/* Exception still pending �� propagate to the caller. */
		return;
	}
	RETURN_TRUE;
}
/* }}} */

/*
 *  {{{ public static gene_request::get($name)
 */
PHP_METHOD(gene_request, _get) {
	char *name = NULL;
	zend_long name_len = 0;
	zval *ret = NULL;
	int i = 0;
	const char *valType[8] = { "post", "get", "cookie", "server", "env", "files",
			"request", "header"};

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "s", &name, &name_len) == FAILURE) {
		RETURN_NULL();
	}

	for (i = 0; i < 8; i++) {
		if (strcmp(valType[i], name) == 0) {
			ret = getVal(i, NULL, 0);
			break;
		}
	}
	if (ret) {
		RETURN_ZVAL(ret, 1, 0);
	}
	RETURN_NULL();
}
/* }}} */

/*
 *  {{{ public static gene_request::set($name, $value)
 */
PHP_METHOD(gene_request, _set) {
	char *name = NULL;
	zend_long name_len = 0;
	zval *value = NULL;
	int i = 0;
	const char *valType[8] = { "post", "get", "cookie", "server", "env", "files",
			"request", "header"};
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "sz", &name, &name_len, &value) == FAILURE) {
		RETURN_NULL();
	}

	for (i = 0; i < 8; i++) {
		if (strcmp(valType[i], name) == 0) {
			setVal(i, value);
			break;
		}
	}
	RETURN_TRUE;
}
/* }}} */


/*
 * {{{ public gene_request::rawContent()
 * Return the raw HTTP request body.
 *  - Swoole: returned from index 8 set via Request::init($..., $rawContent).
 *  - FPM/CLI/CGI: read on-demand from php://input and cached at index 8.
 */
void gene_request_raw_value(zval *return_value) {
	zval *cached = getVal(GENE_REQUEST_ATTR_RAW, NULL, 0);
	php_stream *stream;
	zend_string *contents;
	if (cached && Z_TYPE_P(cached) == IS_STRING) {
		ZVAL_COPY(return_value, cached);
		return;
	}
	stream = php_stream_open_wrapper("php://input", "rb", 0, NULL);
	if (!stream) {
		ZVAL_EMPTY_STRING(return_value);
		return;
	}
	contents = php_stream_copy_to_mem(stream, PHP_STREAM_COPY_ALL, 0);
	php_stream_close(stream);
	if (!contents) {
		ZVAL_EMPTY_STRING(return_value);
		return;
	}
	ZVAL_STR(return_value, contents);
	setVal(GENE_REQUEST_ATTR_RAW, return_value);
}

static int gene_request_json_value(gene_request_context *ctx, zval *return_value) {
	zval raw, decoded;
	if (GENE_CTX_COLD(ctx)->request_json_state == 2) {
		zend_throw_exception_ex(NULL, 0, "%s", GENE_CTX_COLD(ctx)->request_json_error ? ZSTR_VAL(GENE_CTX_COLD(ctx)->request_json_error) : "Gene\\Request JSON decode failed");
		return FAILURE;
	}
	if (GENE_CTX_COLD(ctx)->request_json_state == 1 || GENE_CTX_COLD(ctx)->request_json_state == 3) {
		ZVAL_COPY(return_value, &GENE_CTX_COLD(ctx)->request_json);
		return SUCCESS;
	}
	gene_request_raw_value(&raw);
	if (Z_TYPE(raw) != IS_STRING || Z_STRLEN(raw) == 0) {
		zval_ptr_dtor(&raw);
		ZVAL_NULL(&GENE_CTX_COLD(ctx)->request_json);
		GENE_CTX_COLD(ctx)->request_json_state = 3;
		ZVAL_NULL(return_value);
		return SUCCESS;
	}
	ZVAL_UNDEF(&decoded);
	if (gene_json_decode_throw(Z_STR(raw), &decoded) != SUCCESS) {
		zval *message = EG(exception) ? zend_read_property(EG(exception)->ce, EG(exception), ZEND_STRL("message"), 1, NULL) : NULL;
		zval_ptr_dtor(&raw);
		GENE_CTX_COLD(ctx)->request_json_error = message && Z_TYPE_P(message) == IS_STRING
			? zend_string_copy(Z_STR_P(message))
			: zend_string_init("Gene\\Request JSON decode failed", sizeof("Gene\\Request JSON decode failed") - 1, 0);
		GENE_CTX_COLD(ctx)->request_json_state = 2;
		return FAILURE;
	}
	zval_ptr_dtor(&raw);
	ZVAL_COPY_VALUE(&GENE_CTX_COLD(ctx)->request_json, &decoded);
	GENE_CTX_COLD(ctx)->request_json_state = 1;
	ZVAL_COPY(return_value, &GENE_CTX_COLD(ctx)->request_json);
	return SUCCESS;
}

/* Non-throwing JSON body read for internal scanners: shares the decode cache
 * with Request::json(); a decode failure clears the exception and returns
 * FAILURE (the cached error still surfaces on a later Request::json()). */
int gene_request_json_peek(zval *return_value) {
	ZVAL_UNDEF(return_value);
	if (gene_request_json_value(gene_request_ctx(), return_value) != SUCCESS) {
		if (EG(exception)) {
			zend_clear_exception();
		}
		ZVAL_UNDEF(return_value);
		return FAILURE;
	}
	return SUCCESS;
}

zend_bool gene_request_json_content_type(void) {
	zval *type = getVal(GENE_REQUEST_ATTR_HEADER, ZEND_STRL("Content-Type"));
	const char *p;
	size_t len, i;
	if (!type || Z_TYPE_P(type) != IS_STRING) {
		type = getVal(TRACK_VARS_SERVER, ZEND_STRL("CONTENT_TYPE"));
	}
	if (!type || Z_TYPE_P(type) != IS_STRING) return 0;
	p = Z_STRVAL_P(type);
	len = Z_STRLEN_P(type);
	for (i = 0; i < len && p[i] != ';'; i++) {}
	len = i;
	while (len && (p[len - 1] == ' ' || p[len - 1] == '\t')) len--;
	while (len && (*p == ' ' || *p == '\t')) { p++; len--; }
	if (len == sizeof("application/json") - 1 && !strncasecmp(p, "application/json", len)) return 1;
	return len > sizeof("application/+json") - 1
		&& !strncasecmp(p, "application/", sizeof("application/") - 1)
		&& !strncasecmp(p + len - (sizeof("+json") - 1), "+json", sizeof("+json") - 1);
}

void gene_request_input_value(zval *return_value, zend_string *key, zval *def) {
	gene_request_context *ctx = gene_request_ctx();
	zval *request = getVal(TRACK_VARS_REQUEST, NULL, 0), json;
	zend_bool use_json = gene_request_json_content_type();
	ZVAL_UNDEF(&json);
	if (use_json) {
		zval raw;
		const char *p, *end;
		zend_bool invalid_top;
		gene_request_raw_value(&raw);
		p = Z_TYPE(raw) == IS_STRING ? Z_STRVAL(raw) : "";
		end = p + (Z_TYPE(raw) == IS_STRING ? Z_STRLEN(raw) : 0);
		while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
		invalid_top = p < end && *p != '{';
		zval_ptr_dtor(&raw);
		if (invalid_top) {
			zend_throw_exception_ex(NULL, 0, "Gene\\Request::input() expects a top-level JSON object");
			return;
		}
		if (gene_request_json_value(ctx, &json) != SUCCESS) return;
		if (Z_TYPE(json) != IS_NULL && Z_TYPE(json) != IS_ARRAY) {
			zval_ptr_dtor(&json);
			zend_throw_exception_ex(NULL, 0, "Gene\\Request::input() expects a top-level JSON object");
			return;
		}
	}
	if (key) {
		zval *found = NULL;
		if (Z_TYPE(json) == IS_ARRAY) found = zend_symtable_find(Z_ARRVAL(json), key);
		if (!found && request && Z_TYPE_P(request) == IS_ARRAY) found = zend_symtable_find(Z_ARRVAL_P(request), key);
		if (found) ZVAL_COPY(return_value, found);
		else if (def) ZVAL_COPY(return_value, def);
		else ZVAL_NULL(return_value);
		if (!Z_ISUNDEF(json)) zval_ptr_dtor(&json);
		return;
	}
	array_init(return_value);
	if (request && Z_TYPE_P(request) == IS_ARRAY) {
		zend_hash_copy(Z_ARRVAL_P(return_value), Z_ARRVAL_P(request), (copy_ctor_func_t) zval_add_ref);
	}
	if (Z_TYPE(json) == IS_ARRAY) {
		zend_string *str_key;
		zend_ulong idx;
		zval *value;
		ZEND_HASH_FOREACH_KEY_VAL(Z_ARRVAL(json), idx, str_key, value) {
			zval copy;
			ZVAL_COPY(&copy, value);
			if (str_key) zend_hash_update(Z_ARRVAL_P(return_value), str_key, &copy);
			else zend_hash_index_update(Z_ARRVAL_P(return_value), idx, &copy);
		} ZEND_HASH_FOREACH_END();
	}
	if (!Z_ISUNDEF(json)) zval_ptr_dtor(&json);
}

PHP_METHOD(gene_request, rawContent) {
	gene_request_raw_value(return_value);
}
/* }}} */

/*
 * {{{ public gene_request::json(): ?array
 * Decode rawContent as JSON object/array. Empty body �� null.
 * Invalid JSON, JSON null, or non-object/array scalars throw.
 */
PHP_METHOD(gene_request, json) {
	gene_request_context *ctx = gene_request_ctx();
	if (gene_request_json_value(ctx, return_value) != SUCCESS) RETURN_THROWS();
	if (GENE_CTX_COLD(ctx)->request_json_state != 3 && Z_TYPE_P(return_value) != IS_ARRAY) {
		zval_ptr_dtor(return_value);
		ZVAL_UNDEF(return_value);
		zend_throw_exception_ex(NULL, 0, "Gene\\Request::json() expects a JSON object or array");
		RETURN_THROWS();
	}
}
/* }}} */

GENE_REQUEST_INPUT_METHOD(gene_request)

/*
 * {{{ public gene_request::clear()
 */
PHP_METHOD(gene_request, clear) {
	gene_request_context *ctx = gene_request_ctx();
	if (Z_TYPE(ctx->request_attr) != IS_UNDEF) {
		zval_ptr_dtor(&ctx->request_attr);
	}
	ZVAL_UNDEF(&ctx->request_attr);
	gene_request_input_invalidate(ctx);
	RETURN_TRUE;
}
/* }}} */

PHP_METHOD(gene_request, snapshot) {
	zend_long depth = 0;
	if (gene_request_snapshot(&depth) != SUCCESS) {
		RETURN_THROWS();
	}
	RETURN_LONG(depth);
}

PHP_METHOD(gene_request, restore) {
	RETURN_BOOL(gene_request_restore());
}

PHP_METHOD(gene_request, scope) {
	zval *get = NULL, *post = NULL, *files = NULL, *request = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "aa|a!a!", &get, &post, &files, &request) == FAILURE) {
		return;
	}
	gene_request_scope(get, post, files, request);
}
/* }}} */

static zend_string *gene_request_find_auth_header(void) {
	zval *hdrs, *auth, *attr;
	zend_string *key;

	auth = getVal(GENE_REQUEST_ATTR_HEADER, ZEND_STRL("authorization"));
	if (auth && Z_TYPE_P(auth) == IS_STRING && Z_STRLEN_P(auth) > 0) {
		return Z_STR_P(auth);
	}
	/* Mixed-case keys only exist in a caller-supplied bag; never materialize. */
	attr = gene_request_attr();
	hdrs = Z_TYPE_P(attr) == IS_ARRAY
		? zend_hash_index_find(Z_ARRVAL_P(attr), GENE_REQUEST_ATTR_HEADER) : NULL;
	if (hdrs && Z_TYPE_P(hdrs) == IS_ARRAY) {
		ZEND_HASH_FOREACH_STR_KEY_VAL(Z_ARRVAL_P(hdrs), key, auth) {
			if (key && ZSTR_LEN(key) == sizeof("Authorization") - 1
				&& strncasecmp(ZSTR_VAL(key), "Authorization", sizeof("Authorization") - 1) == 0
				&& Z_TYPE_P(auth) == IS_STRING && Z_STRLEN_P(auth) > 0) {
				return Z_STR_P(auth);
			}
		} ZEND_HASH_FOREACH_END();
	}
	auth = getVal(TRACK_VARS_SERVER, ZEND_STRL("HTTP_AUTHORIZATION"));
	if (auth && Z_TYPE_P(auth) == IS_STRING && Z_STRLEN_P(auth) > 0) {
		return Z_STR_P(auth);
	}
	auth = getVal(TRACK_VARS_SERVER, ZEND_STRL("REDIRECT_HTTP_AUTHORIZATION"));
	if (auth && Z_TYPE_P(auth) == IS_STRING && Z_STRLEN_P(auth) > 0) {
		return Z_STR_P(auth);
	}
	return NULL;
}

/*
 * {{{ public gene_request::bearer(): ?string
 */
PHP_METHOD(gene_request, bearer) {
	zend_string *auth;
	size_t len;
	const char *p;

	auth = gene_request_find_auth_header();
	if (!auth) {
		RETURN_NULL();
	}
	len = ZSTR_LEN(auth);
	p = ZSTR_VAL(auth);
	if (len < 7 || strncasecmp(p, "Bearer", 6) != 0 || (p[6] != ' ' && p[6] != '\t')) {
		RETURN_NULL();
	}
	p += 6;
	len -= 6;
	while (len > 0 && (*p == ' ' || *p == '\t')) {
		p++;
		len--;
	}
	while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t')) {
		len--;
	}
	if (len == 0) {
		RETURN_NULL();
	}
	RETURN_STRINGL(p, len);
}
/* }}} */

/*
 * {{{ gene_request_methods
 */
const zend_function_entry gene_request_methods[] = {
	PHP_ME(gene_request, __construct, geme_request_construct_arginfo, ZEND_ACC_PUBLIC)
	PHP_ME(gene_request, get, geme_request_get_param_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, request, geme_request_get_param_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, input, gene_request_input_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, post, geme_request_get_param_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, cookie, geme_request_get_param_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, files, geme_request_get_param_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, server, geme_request_get_param_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, env, geme_request_get_param_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, header, geme_request_get_param_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, isAjax, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, params, geme_request_url_param, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, getMethod, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, isGet, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, isPost, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, isPut, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, isHead, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, isOptions, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	/* [GENE_FEATURE:2026-08-06 F1-1] Mirror Gene\Controller/Gene\Hook �� the
	 * isDelete implementation already exists via GENE_REQUEST_IS_METHOD above;
	 * it was simply missing from the method table. */
	PHP_ME(gene_request, isDelete, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, isCli, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	/* [GENE_FEATURE:2026-08-07] HTTPS detection (see isSecure impl). */
	PHP_ME(gene_request, isSecure, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	/* [GENE_SEC:2026-11-01] S1 trusted-proxy IP APIs + S9 sealed cookie read. */
	PHP_ME(gene_request, directIp, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, ip, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, ips, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, isInternal, gene_request_is_internal_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, sealedCookie, gene_request_sealed_cookie_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, init, gene_request_init_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	/* [GENE_FEATURE:2026-09-12] Swoole request adapter �� see initSwoole. */
	PHP_ME(gene_request, initSwoole, gene_request_init_swoole_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, clear, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, rawContent, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_MALIAS(gene_request, getContent, rawContent, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, json, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, bearer, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, snapshot, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, restore, geme_request_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_request, scope, gene_request_scope_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_MALIAS(gene_request, __set, _set, gene_request_set_arginfo, ZEND_ACC_PUBLIC)
	PHP_MALIAS(gene_request, __get, _get, gene_request_get_arginfo, ZEND_ACC_PUBLIC)
	{ NULL, NULL, NULL }
};
/* }}} */

/*
 * {{{ GENE_MINIT_FUNCTION
 */
GENE_MINIT_FUNCTION(request) {
	zend_class_entry gene_request;
	GENE_INIT_CLASS_ENTRY(gene_request, "Gene_Request", "Gene\\Request", gene_request_methods);
	gene_request_ce = zend_register_internal_class(&gene_request);
#if PHP_VERSION_ID >= 80200
	gene_request_ce->ce_flags |= ZEND_ACC_ALLOW_DYNAMIC_PROPERTIES;
#endif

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
