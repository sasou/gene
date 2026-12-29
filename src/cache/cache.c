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
  | Author: Sasou  <admin@caophp.com>                                    |
  +----------------------------------------------------------------------+
*/

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "php.h"
#include "php_ini.h"
#include "main/SAPI.h"
#include "Zend/zend_API.h"
#include "zend_exceptions.h"
#include "zend_interfaces.h"
#include "zend_smart_str.h" /* for smart_str */

#include "ext/standard/md5.h"
#if PHP_VERSION_ID < 80400
#include "ext/standard/php_mt_rand.h"
#else
#include "ext/random/php_random.h"
#endif
#include "../gene.h"
#include "../cache/cache.h"
#include "../common/common.h"
#include "../di/di.h"
#include "../factory/factory.h"
#include "../cache/memory.h"

 static zend_string *gene_cache_method_get_name(void) /*{{{*/
 {
	GENE_INTERNED_STR(method, "get");
 	return method;
 }/*}}}*/

 static zend_string *gene_cache_method_set_name(void) /*{{{*/
 {
	GENE_INTERNED_STR(method, "set");
 	return method;
 }/*}}}*/

 static zend_string *gene_cache_method_incr_name(void) /*{{{*/
 {
	GENE_INTERNED_STR(method, "incr");
 	return method;
 }/*}}}*/

 static zend_string *gene_cache_method_delete_name(void) /*{{{*/
 {
	GENE_INTERNED_STR(method, "delete");
 	return method;
 }/*}}}*/

 static zend_string *gene_cache_function_apcu_store_name(void) /*{{{*/
 {
	GENE_INTERNED_STR(function_name, "apcu_store");
 	return function_name;
 }/*}}}*/

 static zend_string *gene_cache_function_apcu_fetch_name(void) /*{{{*/
 {
	GENE_INTERNED_STR(function_name, "apcu_fetch");
 	return function_name;
 }/*}}}*/

 static zend_string *gene_cache_function_apcu_delete_name(void) /*{{{*/
 {
	GENE_INTERNED_STR(function_name, "apcu_delete");
 	return function_name;
 }/*}}}*/

 static inline size_t gene_hash_len(int hash_mode, size_t input_len);
 static inline size_t gene_hash_write(int hash_mode, const char *data, size_t len, char *dst);
 static uint32_t gene_cache_version_field_count(zval *versionField, int include_top);
 static zend_always_inline void gene_cache_build_version_payload(zval *payload, zval *data, zval *version);



/* Direct-write hash helpers: write hash output directly into dst buffer,
 * avoiding intermediate zend_string + zval allocation. Return bytes written. */

static size_t gene_md5_write(const char *data, size_t len, char *dst) /*{{{*/
{
	PHP_MD5_CTX ctx;
	unsigned char digest[16];
	PHP_MD5Init(&ctx);
	if (len != 0) {
		PHP_MD5Update(&ctx, data, len);
	}
	PHP_MD5Final(digest, &ctx);
	make_digest_ex(dst, digest, 16);
	return 32;
}/*}}}*/

static size_t gene_hash_fast_write(const char *data, size_t len, char *dst) /*{{{*/
{
	uint64_t hash = gene_fnv1a_64(data, len);
	gene_u64_to_hex(hash, dst);
	return 16;
}/*}}}*/

static size_t gene_xxhash64_write(const char *data, size_t len, char *dst) /*{{{*/
{
	uint64_t hash = gene_xxhash64(data, len);
	gene_u64_to_hex(hash, dst);
	return 16;
}/*}}}*/

static size_t gene_farmhash64_write(const char *data, size_t len, char *dst) /*{{{*/
{
	uint64_t hash = gene_farmhash64(data, len);
	gene_u64_to_hex(hash, dst);
	return 16;
}/*}}}*/

static size_t gene_murmur3_32_write(const char *data, size_t len, char *dst) /*{{{*/
{
	uint32_t hash = gene_murmur3_32(data, len);
	gene_u32_to_hex(hash, dst);
	return 8;
}/*}}}*/

static size_t gene_turbo_hash32_write(const char *data, size_t len, char *dst) /*{{{*/
{
	uint32_t hash = gene_turbo_hash32(data, len);
	gene_u32_to_hex(hash, dst);
	return 8;
}/*}}}*/

/* Compute hash output length for given mode and input length */
static inline size_t gene_hash_len(int hash_mode, size_t input_len) {
	if (hash_mode == 5) return 8; /* TurboHash32 */
	if (hash_mode == 4) return 8; /* MurmurHash3 */
	if (hash_mode == 3) return 16; /* FarmHash64 */
	if (hash_mode == 2) return 16; /* xxHash64 */
	if (hash_mode == 1) return 16; /* FNV-1a */
	return 32; /* MD5 */
}

/* Write hash into dst using given mode. Returns bytes written. */
static inline size_t gene_hash_write(int hash_mode, const char *data, size_t len, char *dst) {
	if (hash_mode == 5) return gene_turbo_hash32_write(data, len, dst);
	if (hash_mode == 4) return gene_murmur3_32_write(data, len, dst);
	if (hash_mode == 3) return gene_farmhash64_write(data, len, dst);
	if (hash_mode == 2) return gene_xxhash64_write(data, len, dst);
	if (hash_mode == 1) return gene_hash_fast_write(data, len, dst);
	return gene_md5_write(data, len, dst);
}

zend_class_entry * gene_cache_ce;
uint32_t gene_cache_offset_config;

ZEND_BEGIN_ARG_INFO_EX(gene_cache_construct_arginfo, 0, 0, 1)
	ZEND_ARG_INFO(0, configs)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_cache_cached_arginfo, 0, 0, 2)
	ZEND_ARG_INFO(0, obj)
	ZEND_ARG_INFO(0, args)
	ZEND_ARG_INFO(0, ttl)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_cache_locaclCached_arginfo, 0, 0, 2)
	ZEND_ARG_INFO(0, obj)
	ZEND_ARG_INFO(0, args)
	ZEND_ARG_INFO(0, ttl)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_cache_unsetcached_arginfo, 0, 0, 2)
	ZEND_ARG_INFO(0, obj)
	ZEND_ARG_INFO(0, args)
	ZEND_ARG_INFO(0, ttl)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_cache_unsetlocalcached_arginfo, 0, 0, 2)
	ZEND_ARG_INFO(0, obj)
	ZEND_ARG_INFO(0, args)
	ZEND_ARG_INFO(0, ttl)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_cache_cachedversion_arginfo, 0, 0, 3)
	ZEND_ARG_INFO(0, obj)
	ZEND_ARG_INFO(0, args)
	ZEND_ARG_INFO(0, version)
	ZEND_ARG_INFO(0, ttl)
	ZEND_ARG_INFO(0, mode)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_cache_localcachedversion_arginfo, 0, 0, 3)
	ZEND_ARG_INFO(0, obj)
	ZEND_ARG_INFO(0, args)
	ZEND_ARG_INFO(0, version)
	ZEND_ARG_INFO(0, ttl)
	ZEND_ARG_INFO(0, mode)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_cache_getversion_arginfo, 0, 0, 1)
	ZEND_ARG_INFO(0, version)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_cache_updateversion_arginfo, 0, 0, 1)
	ZEND_ARG_INFO(0, version)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_cache_processcached_arginfo, 0, 0, 2)
	ZEND_ARG_INFO(0, obj)
	ZEND_ARG_INFO(0, args)
	ZEND_ARG_INFO(0, ttl)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_cache_unsetprocesscached_arginfo, 0, 0, 2)
	ZEND_ARG_INFO(0, obj)
	ZEND_ARG_INFO(0, args)
	ZEND_ARG_INFO(0, ttl)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_cache_processcachedversion_arginfo, 0, 0, 3)
	ZEND_ARG_INFO(0, obj)
	ZEND_ARG_INFO(0, args)
	ZEND_ARG_INFO(0, version)
	ZEND_ARG_INFO(0, ttl)
	ZEND_ARG_INFO(0, mode)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_cache_batch_arginfo, 0, 0, 1)
	ZEND_ARG_INFO(0, items)
	ZEND_ARG_INFO(0, ttl)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_cache_versionbatch_arginfo, 0, 0, 2)
	ZEND_ARG_INFO(0, items)
	ZEND_ARG_INFO(0, version)
	ZEND_ARG_INFO(0, ttl)
	ZEND_ARG_INFO(0, mode)
ZEND_END_ARG_INFO()


/* [GENE_PERF:2026-11-04 V3-3.6] One (ce -> fn) slot per hook method
 * (get/set/incr/delete). Slots are request-scoped: close_request_globals()
 * clears them, so a user function pointer never outlives its class. */
static zend_always_inline zend_function *gene_cache_hook_fn(int slot, zval *object, zend_string *method)
{
	zend_class_entry *ce = Z_OBJCE_P(object);
	zend_function *fn;
	if (EXPECTED(GENE_G(cache_method_ce)[slot] == ce)) {
		return GENE_G(cache_method_fn)[slot];
	}
	fn = zend_hash_find_ptr(&ce->function_table, method);
	if (fn) {
		GENE_G(cache_method_ce)[slot] = ce;
		GENE_G(cache_method_fn)[slot] = fn;
	}
	return fn;
}

void gene_cache_get(zval *object, zval *key, zval *retval) /*{{{*/
{
	zend_string *method = gene_cache_method_get_name();
	zend_function *fn = gene_cache_hook_fn(0, object, method);
	zval params[] = { *key };
	if (EXPECTED(fn)) {
		zend_call_known_function(fn, Z_OBJ_P(object), Z_OBJCE_P(object), retval, 1, params, NULL);
	} else {
		zval function_name;
		ZVAL_STR(&function_name, zend_string_copy(method));
		call_user_function(NULL, object, &function_name, retval, 1, params);
		zval_ptr_dtor(&function_name);
	}
}/*}}}*/

void gene_cache_set(zval *object, zval *key, zval *value, zval *ttl, zval *retval) /*{{{*/
{
	zend_string *method = gene_cache_method_set_name();
	zend_function *fn = gene_cache_hook_fn(1, object, method);
	zval params[] = { *key, *value, *ttl };
	if (EXPECTED(fn)) {
		zend_call_known_function(fn, Z_OBJ_P(object), Z_OBJCE_P(object), retval, 3, params, NULL);
	} else {
		zval function_name;
		ZVAL_STR(&function_name, zend_string_copy(method));
		call_user_function(NULL, object, &function_name, retval, 3, params);
		zval_ptr_dtor(&function_name);
	}
}/*}}}*/

void gene_cache_incr(zval *object, zval *key, zval *val, zval *retval) /*{{{*/
{
	zend_string *method = gene_cache_method_incr_name();
	zend_function *fn = gene_cache_hook_fn(2, object, method);
	zval params[] = { *key, *val };
	if (EXPECTED(fn)) {
		zend_call_known_function(fn, Z_OBJ_P(object), Z_OBJCE_P(object), retval, 2, params, NULL);
	} else {
		zval function_name;
		ZVAL_STR(&function_name, zend_string_copy(method));
		call_user_function(NULL, object, &function_name, retval, 2, params);
		zval_ptr_dtor(&function_name);
	}
}/*}}}*/

void gene_cache_del(zval *object, zval *key, zval *retval) /*{{{*/
{
	zend_string *method = gene_cache_method_delete_name();
	zend_function *fn = gene_cache_hook_fn(3, object, method);
	zval params[] = { *key };
	if (EXPECTED(fn)) {
		zend_call_known_function(fn, Z_OBJ_P(object), Z_OBJCE_P(object), retval, 1, params, NULL);
	} else {
		zval function_name;
		ZVAL_STR(&function_name, zend_string_copy(method));
		call_user_function(NULL, object, &function_name, retval, 1, params);
		zval_ptr_dtor(&function_name);
	}
}/*}}}*/

void gene_apcu_store(zval *key, zval *value, zval *ttl, zval *retval) /*{{{*/
{
	zend_string *name = gene_cache_function_apcu_store_name();
	zend_function *fn = zend_hash_find_ptr(CG(function_table), name);
	zval params[] = { *key, *value, *ttl };
	if (EXPECTED(fn)) {
		zend_call_known_function(fn, NULL, NULL, retval, 3, params, NULL);
	} else {
		ZVAL_FALSE(retval);
	}
}/*}}}*/


void gene_apcu_fetch(zval *key, zval *retval) /*{{{*/
{
	zend_string *name = gene_cache_function_apcu_fetch_name();
	zend_function *fn = zend_hash_find_ptr(CG(function_table), name);
	zval params[] = { *key };
	if (EXPECTED(fn)) {
		zend_call_known_function(fn, NULL, NULL, retval, 1, params, NULL);
	} else {
		ZVAL_FALSE(retval);
	}
}/*}}}*/

void gene_apcu_del(zval *key, zval *retval) /*{{{*/
{
	zend_string *name = gene_cache_function_apcu_delete_name();
	zend_function *fn = zend_hash_find_ptr(CG(function_table), name);
	zval params[] = { *key };
	if (EXPECTED(fn)) {
		zend_call_known_function(fn, NULL, NULL, retval, 1, params, NULL);
	} else {
		ZVAL_FALSE(retval);
	}
}/*}}}*/

static void cache_segment(smart_str *buf, char type, const char *bytes, size_t len) {
 smart_str_appendc(buf, type);
 smart_str_append_long(buf, (zend_long)len);
 smart_str_appendc(buf, ':');
 smart_str_appendl(buf, bytes, len);
}

static void cache_argument(smart_str *buf, zval *value, unsigned depth) {
 ZVAL_DEREF(value);
 if (depth > 64) { zend_value_error("Cache arguments exceed 64 levels"); return; }
 switch (Z_TYPE_P(value)) {
  case IS_ARRAY: {
   zend_ulong i;
   zend_string *name;
   zval *child;
   smart_str_appendc(buf, '[');
   ZEND_HASH_FOREACH_KEY_VAL(Z_ARRVAL_P(value), i, name, child) {
    if (name) cache_segment(buf, 'k', ZSTR_VAL(name), ZSTR_LEN(name));
    else { smart_str_appendc(buf, 'i'); smart_str_append_long(buf, (zend_long)i); smart_str_appendc(buf, ':'); }
    cache_argument(buf, child, depth+1);
    if (EG(exception)) return;
   } ZEND_HASH_FOREACH_END();
   smart_str_appendc(buf, ']');
   break;
  }
  case IS_STRING: cache_segment(buf, 's', Z_STRVAL_P(value), Z_STRLEN_P(value)); break;
  case IS_LONG: smart_str_appendc(buf, 'l'); smart_str_append_long(buf, Z_LVAL_P(value)); smart_str_appendc(buf, ';'); break;
  case IS_DOUBLE: {
   char hex[17];
   const unsigned char *p = (const unsigned char *)&Z_DVAL_P(value);
   for (int j = 0; j < 8; j++) snprintf(hex + 2*j, 3, "%02x", (unsigned)p[j]);
   cache_segment(buf, 'd', hex, 16);
   break;
  }
  case IS_TRUE: smart_str_appendc(buf, 't'); break;
  case IS_FALSE: smart_str_appendc(buf, 'f'); break;
  case IS_NULL: smart_str_appendc(buf, 'n'); break;
  default: zend_value_error("Use an explicit scalar cache key instead of an object or resource");
 }
}

static zend_long cache_seconds(zval *ttl) {
 zend_long n = ttl ? zval_get_long(ttl) : 0;
 return n > 0 ? n : 0;
}
void gene_cache_key(zval *sign, int type, zval *object, zval *args, zval *ttl, zval *retval, int hash_mode) /*{{{*/
{
	smart_str tmp_s = {0};
	zval *class = NULL, *method = NULL;

 ZVAL_NULL(retval);
 if (Z_TYPE_P(object) != IS_ARRAY || !(class = zend_hash_index_find(Z_ARRVAL_P(object), 0)) ||
     !(method = zend_hash_index_find(Z_ARRVAL_P(object), 1)) || Z_TYPE_P(method) != IS_STRING ||
     (Z_TYPE_P(class) != IS_OBJECT && Z_TYPE_P(class) != IS_STRING)) {
  zend_value_error("Cache callback must be [object or class, method]");
  return;
 }
 zend_string *name = Z_TYPE_P(class) == IS_OBJECT ? Z_OBJCE_P(class)->name : Z_STR_P(class);
 cache_segment(&tmp_s, 'C', ZSTR_VAL(name), ZSTR_LEN(name));
 cache_segment(&tmp_s, 'M', Z_STRVAL_P(method), Z_STRLEN_P(method));
 if (args) cache_argument(&tmp_s, args, 0);
 smart_str_appendc(&tmp_s, 'T');
 if (!EG(exception)) smart_str_append_long(&tmp_s, cache_seconds(ttl));
 if (EG(exception)) { smart_str_free(&tmp_s); return; }
	smart_str_0(&tmp_s);
	
	/* Compute final key = sign + [prefix] + hash, writing hash directly into result */
	size_t sign_len = Z_STRLEN_P(sign);
	size_t prefix_len = (type > 0) ? (sizeof(GENE_CACHE_TMP) - 1) : 0;
	size_t input_len = tmp_s.s ? ZSTR_LEN(tmp_s.s) : 0;
	size_t hash_len = gene_hash_len(hash_mode, input_len);
	size_t total_len = sign_len + prefix_len + hash_len;
	
	zend_string *result = zend_string_alloc(total_len, 0);
	char *p = ZSTR_VAL(result);
	memcpy(p, Z_STRVAL_P(sign), sign_len);
	p += sign_len;
	if (type > 0) {
		memcpy(p, GENE_CACHE_TMP, sizeof(GENE_CACHE_TMP) - 1);
		p += sizeof(GENE_CACHE_TMP) - 1;
	}
	gene_hash_write(hash_mode, tmp_s.s ? ZSTR_VAL(tmp_s.s) : "", input_len, p);
	ZSTR_VAL(result)[total_len] = '\0';
	
	smart_str_free(&tmp_s);
	ZVAL_STR(retval, result);
}/*}}}*/



/* [GENE_FIX:2026-09-23 P4/R10] Callback method cache lives at file scope so
 * gene_cache_call_reset() can zero it from RINIT. Only immutable/internal
 * functions are ever stored (see below); the RINIT reset additionally covers
 * opcache restarts (opcache_reset / SHM exhaustion), which rebuild class
 * entries and interned names inside the same RINIT — leaving stale
 * CE/function pointers that could alias freed SHM. ZTS builds never cache:
 * per-thread CEs would cross threads in a process-level table. */
#ifndef ZTS
struct gene_fn_slot { zend_class_entry *ce; zend_string *m; zend_function *fn; };
static struct gene_fn_slot gene_fn_slots[4] = {{0}};
static unsigned int gene_fn_slot_rr = 0;
#endif

void gene_cache_call_reset(void)
{
#ifndef ZTS
	memset(gene_fn_slots, 0, sizeof(gene_fn_slots));
	gene_fn_slot_rr = 0;
#endif
}

/* A user callback that already threw leaves its retval UNDEF/NULL
 * (zend_call_function skips the call while EG(exception) is set).
 * Callers must return before writing that retval into a cache. */
static void gene_cache_dtor_span(zval *items, uint32_t from, uint32_t count)
{
	uint32_t j;
	for (j = from; j < count; j++) {
		zval_ptr_dtor(&items[j]);
	}
}

void gene_cache_call(zval *object, zval *args, zval *retval) /*{{{*/
{
	zval *class = NULL, *method = NULL, *element = NULL;
	zval stack_params[8];
	zval *params = stack_params;
	zval tmp_class;
	uint32_t argc = 0, i = 0;
	int use_heap = 0;
	ZVAL_UNDEF(&tmp_class);
	ZVAL_NULL(retval);

	if (Z_TYPE_P(object) != IS_ARRAY || Z_TYPE_P(args) != IS_ARRAY) {
		return;
	}

	argc = zend_hash_num_elements(Z_ARRVAL_P(args));
	if (argc > 8) {
		params = safe_emalloc(argc, sizeof(zval), 0);
		use_heap = 1;
	}

	ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(args), element)
	{
		params[i++] = *element;
	}ZEND_HASH_FOREACH_END();

	class = zend_hash_index_find(Z_ARRVAL_P(object), 0);
	method = zend_hash_index_find(Z_ARRVAL_P(object), 1);
	if (UNEXPECTED(!class || !method)) {
		if (use_heap) efree(params);
		return;
	}
	if (Z_TYPE_P(class) == IS_STRING) {
		class = gene_class_instance(&tmp_class, class, NULL);
	}

	/* [GENE_PERF:2026-04-17] Fast path: resolve method via the class's function_table and
	 * use zend_call_known_function to skip fci/fcc construction inside call_user_function.
	 * A tiny per-process LRU (4 slots) keyed by (ce, method zend_string*) avoids repeatedly
	 * lowercasing interned method names — typical cache callbacks hit this nearly 100%.
	 * Fallback to call_user_function preserves full semantics (closures, magic methods,
	 * non-array callables, etc.). */
	if (EXPECTED(class && Z_TYPE_P(class) == IS_OBJECT && Z_TYPE_P(method) == IS_STRING)) {
		zend_class_entry *ce = Z_OBJCE_P(class);
		zend_string *mname = Z_STR_P(method);
		zend_function *fn = NULL;

		/* [GENE_FIX:2026-09-23 P4] Only cache immutable/internal functions.
		 * A process-lifetime slot holding a user zend_function* dangles
		 * after RSHUTDOWN when opcache is off (the next request can reuse
		 * the same CE address) and is cross-thread under ZTS. The lookup
		 * is not on the SQL/network path that follows a cache miss.
		 * Slots are file-scope and zeroed every RINIT (R10). */
#ifndef ZTS
		unsigned int s;
		for (s = 0; s < 4; s++) {
			if (gene_fn_slots[s].ce == ce && gene_fn_slots[s].m == mname) { fn = gene_fn_slots[s].fn; break; }
		}
#endif
		if (!fn) {
			char lc_stack[128];
			char *lc = lc_stack;
			size_t mlen = ZSTR_LEN(mname);
			int lc_heap = 0;
			if (mlen >= sizeof(lc_stack)) {
				lc = emalloc(mlen + 1);
				lc_heap = 1;
			}
			zend_str_tolower_copy(lc, ZSTR_VAL(mname), mlen);
			fn = zend_hash_str_find_ptr(&ce->function_table, lc, mlen);
			if (lc_heap) efree(lc);
#ifndef ZTS
			if (fn && ZSTR_IS_INTERNED(mname) &&
				(fn->type == ZEND_INTERNAL_FUNCTION || (fn->common.fn_flags & ZEND_ACC_IMMUTABLE))) {
				unsigned int idx = (gene_fn_slot_rr++) & 3;
				gene_fn_slots[idx].ce = ce;
				gene_fn_slots[idx].m = mname;
				gene_fn_slots[idx].fn = fn;
			}
#endif
		}
		if (fn) {
			zend_call_known_function(fn, Z_OBJ_P(class), ce, retval, argc, params, NULL);
			goto done;
		}
	}
	call_user_function(NULL, class, method, retval, argc, params);

done:
	if (use_heap) {
		efree(params);
	}
	if (Z_TYPE(tmp_class) != IS_UNDEF) {
		zval_ptr_dtor(&tmp_class);
	}
}/*}}}*/

/* {{{ [GENE_PERF:2026-11-04 V3-3.5] Cache-miss fill with per-worker
 * single-flight.
 *
 * Every single-key miss goes through gene_cache_fill(). In a Swoole worker
 * (runtime_type >= 2, inside a coroutine) concurrent fills of one key are
 * tracked in GENE_G(cache_inflight) so cache_fill_concurrent_max reports the
 * stampede width. With gene.cache_fill_wait_ms > 0 a second coroutine missing
 * the same key parks on a Swoole\Coroutine\Channel instead of calling the
 * backend; the leader hands it a copy of the result. A waiter that times out,
 * or whose leader threw or produced objects (they would be shared by
 * reference across coroutines), fills by itself -- the fallback is always
 * the pre-V3 behaviour. Never active in FPM/CLI: one request per process.
 *
 * Version-keyed caches (allow_wait = 0) are only tracked, never coalesced:
 * a waiter may have read a newer version than the leader, and handing it the
 * leader's result would serve data the version bump was meant to invalidate. */
#define GENE_CACHE_FILL_SELF   0
#define GENE_CACHE_FILL_SHARED 1

typedef struct {
	uint32_t refs;
	uint32_t fillers;
	zval waiters;
} gene_cache_flight;

static void gene_cache_flight_release(gene_cache_flight *f)
{
	if (--f->refs == 0) {
		zval_ptr_dtor(&f->waiters);
		efree(f);
	}
}

static void gene_cache_flight_zv_dtor(zval *zv)
{
	gene_cache_flight_release((gene_cache_flight *)Z_PTR_P(zv));
}

static zend_long gene_cache_coroutine_id(void)
{
	zend_class_entry *ce = zend_hash_str_find_ptr(CG(class_table), ZEND_STRL("swoole\\coroutine"));
	zval ret;
	zend_long cid = -1;
	if (!ce) {
		return -1;
	}
	ZVAL_UNDEF(&ret);
	zend_call_method_with_0_params(NULL, ce, NULL, "getcid", &ret);
	if (Z_TYPE(ret) == IS_LONG) {
		cid = Z_LVAL(ret);
	}
	zval_ptr_dtor(&ret);
	if (EG(exception)) {
		zend_clear_exception();
		cid = -1;
	}
	return cid;
}

static int gene_cache_fill_shareable(zval *data)
{
	zval *item;
	if (Z_TYPE_P(data) == IS_OBJECT || Z_TYPE_P(data) == IS_RESOURCE || Z_TYPE_P(data) == IS_REFERENCE) {
		return 0;
	}
	if (Z_TYPE_P(data) != IS_ARRAY) {
		return 1;
	}
	ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(data), item) {
		ZVAL_DEREF(item);
		if (!gene_cache_fill_shareable(item)) {
			return 0;
		}
	} ZEND_HASH_FOREACH_END();
	return 1;
}

/* Parks on a fresh Channel(1). Returns 1 with retval set when the leader
 * delivered a value, 0 on timeout / failure. */
static int gene_cache_flight_wait(gene_cache_flight *f, zval *retval)
{
	zend_class_entry *ce = zend_hash_str_find_ptr(CG(class_table), ZEND_STRL("swoole\\coroutine\\channel"));
	zval chan, cap, timeout, got;
	int ok = 0;
	if (!ce) {
		return 0;
	}
	if (object_init_ex(&chan, ce) != SUCCESS) {
		return 0;
	}
	ZVAL_LONG(&cap, 1);
	zend_call_method_with_1_params(Z_OBJ(chan), ce, NULL, "__construct", NULL, &cap);
	if (EG(exception)) {
		zend_clear_exception();
		zval_ptr_dtor(&chan);
		return 0;
	}
	Z_ADDREF(chan);
	add_next_index_zval(&f->waiters, &chan);
	ZVAL_DOUBLE(&timeout, (double)GENE_G(cache_fill_wait_ms) / 1000.0);
	ZVAL_UNDEF(&got);
	zend_call_method_with_1_params(Z_OBJ(chan), ce, NULL, "pop", &got, &timeout);
	if (EG(exception)) {
		zend_clear_exception();
	} else if (Z_TYPE(got) == IS_ARRAY) {
		zval *v = zend_hash_index_find(Z_ARRVAL(got), 0);
		if (v) {
			ZVAL_COPY(retval, v);
			ok = 1;
		}
	}
	zval_ptr_dtor(&got);
	zval_ptr_dtor(&chan);
	return ok;
}

static void gene_cache_flight_notify(gene_cache_flight *f, zval *data, int ok)
{
	zend_class_entry *ce = zend_hash_str_find_ptr(CG(class_table), ZEND_STRL("swoole\\coroutine\\channel"));
	zend_object *saved_ex = NULL;
	zval payload, *chan, ret;
	if (!ce || Z_TYPE(f->waiters) != IS_ARRAY || zend_hash_num_elements(Z_ARRVAL(f->waiters)) == 0) {
		return;
	}
	if (EG(exception)) {
		saved_ex = EG(exception);
		EG(exception) = NULL;
	}
	if (ok) {
		array_init_size(&payload, 1);
		Z_TRY_ADDREF_P(data);
		add_next_index_zval(&payload, data);
	} else {
		ZVAL_FALSE(&payload);
	}
	ZEND_HASH_FOREACH_VAL(Z_ARRVAL(f->waiters), chan) {
		if (Z_TYPE_P(chan) != IS_OBJECT) continue;
		ZVAL_UNDEF(&ret);
		zend_call_method_with_1_params(Z_OBJ_P(chan), ce, NULL, "push", &ret, &payload);
		zval_ptr_dtor(&ret);
		if (EG(exception)) {
			zend_clear_exception();
		}
	} ZEND_HASH_FOREACH_END();
	zval_ptr_dtor(&payload);
	if (saved_ex) {
		EG(exception) = saved_ex;
	}
}

static zend_always_inline void gene_cache_fill_track(gene_cache_flight *f)
{
	f->fillers++;
	if (f->fillers > GENE_G(cache_fill_concurrent_max)) {
		GENE_G(cache_fill_concurrent_max) = f->fillers;
	}
}

/* Returns GENE_CACHE_FILL_SHARED when retval came from another coroutine's
 * fill (already stored by it), GENE_CACHE_FILL_SELF otherwise. Exceptions
 * propagate exactly as from gene_cache_call(). */
static int gene_cache_fill(zval *key, zval *object, zval *args, zval *retval, int allow_wait) /*{{{*/
{
	gene_cache_flight *f = NULL;
	int leader = 0;

	GENE_G(cache_fill_calls)++;
	if (GENE_G(runtime_type) < 2 || !key || Z_TYPE_P(key) != IS_STRING || gene_cache_coroutine_id() <= 0) {
		if (GENE_G(cache_fill_concurrent_max) == 0) {
			GENE_G(cache_fill_concurrent_max) = 1;
		}
		gene_cache_call(object, args, retval);
		return GENE_CACHE_FILL_SELF;
	}

	if (!GENE_G(cache_inflight)) {
		ALLOC_HASHTABLE(GENE_G(cache_inflight));
		zend_hash_init(GENE_G(cache_inflight), 8, NULL, gene_cache_flight_zv_dtor, 0);
	}
	f = zend_hash_find_ptr(GENE_G(cache_inflight), Z_STR_P(key));
	if (f) {
		f->refs++;
		if (allow_wait && GENE_G(cache_fill_wait_ms) > 0 && gene_cache_flight_wait(f, retval)) {
			GENE_G(cache_fill_coalesced)++;
			gene_cache_flight_release(f);
			return GENE_CACHE_FILL_SHARED;
		}
	} else {
		f = ecalloc(1, sizeof(gene_cache_flight));
		f->refs = 2; /* table + leader */
		array_init(&f->waiters);
		zend_hash_add_new_ptr(GENE_G(cache_inflight), Z_STR_P(key), f);
		leader = 1;
	}

	gene_cache_fill_track(f);
	zend_try {
		gene_cache_call(object, args, retval);
	} zend_catch {
		f->fillers--;
		if (leader) {
			if (GENE_G(cache_inflight) && zend_hash_find_ptr(GENE_G(cache_inflight), Z_STR_P(key)) == f) {
				zend_hash_del(GENE_G(cache_inflight), Z_STR_P(key));
			}
			gene_cache_flight_notify(f, NULL, 0);
		}
		gene_cache_flight_release(f);
		zend_bailout();
	} zend_end_try();
	f->fillers--;

	if (leader) {
		int ok = !EG(exception) && gene_cache_fill_shareable(retval);
		if (GENE_G(cache_inflight) && zend_hash_find_ptr(GENE_G(cache_inflight), Z_STR_P(key)) == f) {
			zend_hash_del(GENE_G(cache_inflight), Z_STR_P(key));
		}
		gene_cache_flight_notify(f, retval, ok);
	}
	gene_cache_flight_release(f);
	return GENE_CACHE_FILL_SELF;
}/*}}}*/
/* }}} */

/* hash_mode: 0=MD5 (default), 1=fast FNV-1a, 2=xxHash64, 3=FarmHash64, 4=MurmurHash3, 5=TurboHash32 */
void makeKey(zval *versionSign, zend_string *id, zval *element, zval *retval, int hash_mode) {
	char stack_buf[256];
	char *buf = stack_buf;
	char *p = buf;
	size_t buf_len = 0;
	size_t sign_len = Z_STRLEN_P(versionSign);
	size_t id_len = id ? ZSTR_LEN(id) : 0;
	size_t elem_len = 0;
	int use_heap = 0;
	zval tmp_conv;
	const char *elem_str = NULL;
	ZVAL_UNDEF(&tmp_conv);

	if (id) {
		buf_len += id_len;
	}

	if (element != NULL && Z_TYPE_P(element) != IS_NULL) {
		buf_len += 1;
		switch (Z_TYPE_P(element)) {
			case IS_STRING:
				elem_str = Z_STRVAL_P(element);
				elem_len = Z_STRLEN_P(element);
				break;
			case IS_LONG:
				elem_len = 32;
				break;
			case IS_DOUBLE:
				elem_len = 64;
				break;
			case IS_TRUE:
				elem_len = 1;
				break;
			case IS_FALSE:
				break;
			default:
				ZVAL_COPY(&tmp_conv, element);
				convert_to_string(&tmp_conv);
				elem_str = Z_STRVAL(tmp_conv);
				elem_len = Z_STRLEN(tmp_conv);
				break;
		}
		buf_len += elem_len;
	}

	if (buf_len >= sizeof(stack_buf)) {
		buf = emalloc(buf_len + 1);
		p = buf;
		use_heap = 1;
	}

	if (id) {
		memcpy(p, ZSTR_VAL(id), id_len);
		p += id_len;
	}

	if (element != NULL && Z_TYPE_P(element) != IS_NULL) {
		*p++ = '.';
		switch (Z_TYPE_P(element)) {
			case IS_STRING:
				memcpy(p, Z_STRVAL_P(element), Z_STRLEN_P(element));
				p += Z_STRLEN_P(element);
				break;
			case IS_LONG:
				p += snprintf(p, 32, ZEND_LONG_FMT, Z_LVAL_P(element));
				break;
			case IS_DOUBLE:
				p += snprintf(p, 64, "%.*G", 14, Z_DVAL_P(element));
				break;
			case IS_TRUE:
				*p++ = '1';
				break;
			case IS_FALSE:
				break;
			default:
				memcpy(p, elem_str, elem_len);
				p += elem_len;
				break;
		}
	}

	*p = '\0';
	buf_len = (size_t)(p - buf);

	if (Z_TYPE(tmp_conv) != IS_UNDEF) {
		zval_ptr_dtor(&tmp_conv);
	}

	{
		size_t hash_len = gene_hash_len(hash_mode, buf_len);
		zend_string *result = zend_string_alloc(sign_len + hash_len, 0);
		memcpy(ZSTR_VAL(result), Z_STRVAL_P(versionSign), sign_len);
		gene_hash_write(hash_mode, buf, buf_len, ZSTR_VAL(result) + sign_len);
		ZSTR_VAL(result)[sign_len + hash_len] = '\0';
		if (use_heap) {
			efree(buf);
		}
		ZVAL_STR(retval, result);
	}
}

void gene_cache_get_version_arr(zval *versionSign, zval *versionField, zval *retval, zval *top, int hash_mode) /*{{{*/
{
	zval *element = NULL;
	zend_string *id = NULL;
	array_init_size(retval, gene_cache_version_field_count(versionField, top != NULL));
	if (top) {
		Z_TRY_ADDREF_P(top);
		add_next_index_zval(retval, top);
	}
	if (versionField != NULL && Z_TYPE_P(versionField) == IS_ARRAY) {
		ZEND_HASH_FOREACH_STR_KEY_VAL(Z_ARRVAL_P(versionField), id, element)
		{
			if (element != NULL && Z_TYPE_P(element) == IS_ARRAY) {
				zval *sub_element = NULL;
				ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(element), sub_element)
				{
					zval tmp_key;
					makeKey(versionSign, id, sub_element, &tmp_key, hash_mode);
					add_next_index_zval(retval, &tmp_key);
				}ZEND_HASH_FOREACH_END();
			} else {
				zval tmp_key;
				makeKey(versionSign, id, element, &tmp_key, hash_mode);
				add_next_index_zval(retval, &tmp_key);
			}
		}ZEND_HASH_FOREACH_END();
	}
}/*}}}*/

void gene_cache_update_version(zval *versionSign, zval *versionField, zval *object, int hash_mode) /*{{{*/
{
	zval *value = NULL;
	zend_string *key = NULL;
	zval incr_val;
 /* Atomic random delta seeds recreated counters without a read/set race. */
 ZVAL_LONG(&incr_val, php_mt_rand_range(1, 1073741823));
	if (versionField != NULL && Z_TYPE_P(versionField) == IS_ARRAY) {
		ZEND_HASH_FOREACH_STR_KEY_VAL(Z_ARRVAL_P(versionField), key, value)
		{
			if (value != NULL && Z_TYPE_P(value) == IS_ARRAY) {
				zval *sub_value = NULL;
				ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(value), sub_value)
				{
					zval tmp_key, ret;
					makeKey(versionSign, key, sub_value, &tmp_key, hash_mode);
					gene_cache_incr(object, &tmp_key, &incr_val, &ret);
					zval_ptr_dtor(&ret);
					zval_ptr_dtor(&tmp_key);
				}ZEND_HASH_FOREACH_END();
			} else {
				zval tmp_key, ret;
				makeKey(versionSign, key, value, &tmp_key, hash_mode);
				gene_cache_incr(object, &tmp_key, &incr_val, &ret);
				zval_ptr_dtor(&ret);
				zval_ptr_dtor(&tmp_key);
			}
		}ZEND_HASH_FOREACH_END();
	}
}/*}}}*/

void hook_cache_set(zval *object, zval *key, zval *value, zval *ttl) {
	zval tmp_ttl, set_ret;
	ZVAL_LONG(&tmp_ttl, 0);
	if (ttl == NULL) {
		ttl = &tmp_ttl;
	}
	gene_cache_set(object, key, value, ttl, &set_ret);
	zval_ptr_dtor(&set_ret);
	zval_ptr_dtor(&tmp_ttl);
}

static uint32_t gene_cache_version_field_count(zval *versionField, int include_top)
{
	uint32_t count = include_top ? 1 : 0;
	zval *element = NULL;

	if (versionField != NULL && Z_TYPE_P(versionField) == IS_ARRAY) {
		ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(versionField), element)
		{
			if (element != NULL && Z_TYPE_P(element) == IS_ARRAY) {
				count += zend_hash_num_elements(Z_ARRVAL_P(element));
			} else {
				count++;
			}
		}ZEND_HASH_FOREACH_END();
	}

	return count;
}

static zend_always_inline void gene_cache_build_version_payload(zval *payload, zval *data, zval *version)
{
	array_init_size(payload, 2);
	Z_TRY_ADDREF_P(data);
	add_assoc_zval_ex(payload, ZEND_STRL("data"), data);
	Z_TRY_ADDREF_P(version);
	add_assoc_zval_ex(payload, ZEND_STRL("version"), version);
}

void curVersion(zval *versionField, zval *cache, zval *retval) {
	uint32_t version_count = 0;
	zval *element;
	zend_ulong i = 0;
	if (versionField != NULL && Z_TYPE_P(versionField) == IS_ARRAY) {
		version_count = zend_hash_num_elements(Z_ARRVAL_P(versionField));
	}
	array_init_size(retval, version_count > 0 ? version_count - 1 : 0);
	if (versionField != NULL && Z_TYPE_P(versionField) == IS_ARRAY) {
		ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(versionField), element)
		{
			if (i > 0) {
				zval *val = zend_hash_find(Z_ARRVAL_P(cache), Z_STR_P(element));
				if (val) {
					Z_TRY_ADDREF_P(val);
					add_assoc_zval_ex(retval, Z_STRVAL_P(element), Z_STRLEN_P(element), val);
    } else add_assoc_null_ex(retval, Z_STRVAL_P(element), Z_STRLEN_P(element));
			}
			i++;
		}ZEND_HASH_FOREACH_END();
	}
}

static zend_always_inline zend_long gene_cache_zval_get_long_fast(zval *value)
{
	switch (Z_TYPE_P(value)) {
		case IS_LONG:
			return Z_LVAL_P(value);
		case IS_TRUE:
			return 1;
		case IS_FALSE:
		case IS_NULL:
			return 0;
		default:
			return zval_get_long(value);
	}
}

int checkVersion(zval *oldVersion, zval *newVersion, zval *mode) {
	zval *element;
	zend_string *id;

	if (oldVersion == NULL || newVersion == NULL || Z_TYPE_P(oldVersion) != IS_ARRAY || Z_TYPE_P(newVersion) != IS_ARRAY) {
		return 0;
	}
 {
		if (zend_hash_num_elements(Z_ARRVAL_P(newVersion)) != zend_hash_num_elements(Z_ARRVAL_P(oldVersion))) {
			return 0;
		}
		/* No version fields: nothing can invalidate the entry but its TTL.
		 * Strict mode still refuses it. */
		if (zend_hash_num_elements(Z_ARRVAL_P(newVersion)) == 0) {
			return mode == NULL || Z_TYPE_P(mode) != IS_TRUE;
		}
	}

	ZEND_HASH_FOREACH_STR_KEY_VAL(Z_ARRVAL_P(newVersion), id, element)
	{
		if (!id || Z_TYPE_P(element) == IS_NULL || Z_TYPE_P(element) == IS_FALSE) return 0;
		zval *val = zend_hash_find(Z_ARRVAL_P(oldVersion), id);
		if (!val || Z_TYPE_P(val) == IS_NULL || Z_TYPE_P(val) == IS_FALSE) {
			return 0;
		}
		if (gene_cache_zval_get_long_fast(val) != gene_cache_zval_get_long_fast(element)) {
			return 0;
		}
	}ZEND_HASH_FOREACH_END();

	return 1;
}

/*
 * {{{ gene_cache
 */
PHP_METHOD(gene_cache, __construct)
{
	zval *config = NULL, *self = getThis();
    if (zend_parse_parameters(ZEND_NUM_ARGS(),"z", &config) == FAILURE)
    {
        return;
    }

    if (Z_TYPE_P(config) == IS_ARRAY) {
        zval *slot = OBJ_PROP(Z_OBJ_P(self), gene_cache_offset_config);
        zval_ptr_dtor(slot);
        ZVAL_COPY(slot, config);
    }
    RETURN_ZVAL(self, 1, 0);
}
/* }}} */

static void cache_box(zval *box, zval *value) {
 array_init_size(box, 1);
 Z_TRY_ADDREF_P(value);
 add_assoc_zval(box, "gene4.value", value);
}
static zval *cache_unbox(zval *box) {
 return box && Z_TYPE_P(box) == IS_ARRAY ? zend_hash_str_find(Z_ARRVAL_P(box), ZEND_STRL("gene4.value")) : NULL;
}
/*
 * {{{ public gene_cache::cached($key)
 */
PHP_METHOD(gene_cache, cached)
{
	zval *self = getThis(), *config = NULL, *hook = NULL, *hookName = NULL,*sign = NULL,*obj = NULL, *args = NULL, *ttl = NULL, *hash_mode_zv = NULL;
	zend_long hash_mode = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "zz|z", &obj, &args, &ttl) == FAILURE) {
		return;
	}
	/* Legacy non-array callbacks are no-ops; incomplete arrays still throw. */
	if (Z_TYPE_P(obj) != IS_ARRAY) RETURN_NULL();
	config = OBJ_PROP(Z_OBJ_P(self), gene_cache_offset_config);
	if (!config || Z_TYPE_P(config) != IS_ARRAY) {
		RETURN_NULL();
	}
	sign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("sign"));
	hookName = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hook"));
	hash_mode_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hash_mode"));
	if (hash_mode_zv && Z_TYPE_P(hash_mode_zv) == IS_LONG) {
		hash_mode = Z_LVAL_P(hash_mode_zv);
	}
	if (!sign || !hookName) {
		RETURN_NULL();
	}
	hook = gene_di_get(Z_STR_P(hookName));
	if (!hook) {
		RETURN_NULL();
	}

	zval key, ret;
	gene_cache_key(sign, 1, obj, args, ttl, &key, (int)hash_mode);
 if (EG(exception)) RETURN_THROWS();
	gene_cache_get(hook, &key, &ret);
	if (EG(exception)) {
		zval_ptr_dtor(&ret);
		zval_ptr_dtor(&key);
		RETURN_NULL();
	}
 zval *hit = cache_unbox(&ret);
 if (!hit) {
		zval data;
		int filled = gene_cache_fill(&key, obj, args, &data, 1);
		if (EG(exception)) {
			zval_ptr_dtor(&data);
			zval_ptr_dtor(&key);
			zval_ptr_dtor(&ret);
			RETURN_NULL();
		}
		hook = filled == GENE_CACHE_FILL_SELF ? gene_di_get(Z_STR_P(hookName)) : NULL;
		if (hook) {
   zval box;
   cache_box(&box, &data);
			hook_cache_set(hook, &key, &box, ttl);
   zval_ptr_dtor(&box);
		}
		zval_ptr_dtor(&key);
		zval_ptr_dtor(&ret);
		RETURN_ZVAL(&data, 1, 1);
	}
	zval_ptr_dtor(&key);
 RETVAL_COPY(hit);
 zval_ptr_dtor(&ret);
}
/* }}} */

/*
 * {{{ public gene_cache::localCached($key)
 */
PHP_METHOD(gene_cache, localCached)
{
	zval *self = getThis(), *config = NULL, *hook = NULL, *hookName = NULL,*sign = NULL,*obj = NULL, *args = NULL, *ttl = NULL, *hash_mode_zv = NULL;
	zend_long hash_mode = 0;
	zval ttl_default;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "zz|z", &obj, &args, &ttl) == FAILURE) {
		return;
	}
	if (!ttl) {
		ZVAL_LONG(&ttl_default, 0);
		ttl = &ttl_default;
	}
	config = OBJ_PROP(Z_OBJ_P(self), gene_cache_offset_config);
	if (!config || Z_TYPE_P(config) != IS_ARRAY) {
		RETURN_NULL();
	}
	sign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("sign"));
	hash_mode_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hash_mode"));
	if (hash_mode_zv && Z_TYPE_P(hash_mode_zv) == IS_LONG) {
		hash_mode = Z_LVAL_P(hash_mode_zv);
	}
	if (!sign) {
		RETURN_NULL();
	}

	zval key, ret;
	gene_cache_key(sign, 1, obj, args, ttl, &key, (int)hash_mode);
 if (EG(exception)) RETURN_THROWS();
	gene_apcu_fetch(&key, &ret);
 zval *hit = cache_unbox(&ret);
 if (!hit) {
		zval data;
		int filled = gene_cache_fill(&key, obj, args, &data, 1);
		if (EG(exception)) {
			zval_ptr_dtor(&data);
			zval_ptr_dtor(&key);
			zval_ptr_dtor(&ret);
			RETURN_NULL();
		}
		zval_ptr_dtor(&ret);
		ZVAL_TRUE(&ret);
		if (filled == GENE_CACHE_FILL_SELF) {
   zval box;
   cache_box(&box, &data);
			gene_apcu_store(&key, &box, ttl, &ret);
   zval_ptr_dtor(&box);
		}
		zval_ptr_dtor(&key);
		zval_ptr_dtor(&ret);
		RETURN_ZVAL(&data, 1, 1);
	}
	zval_ptr_dtor(&key);
 RETVAL_COPY(hit);
 zval_ptr_dtor(&ret);
}
/* }}} */

/*
 * {{{ public gene_cache::unsetCached($key)
 */
PHP_METHOD(gene_cache, unsetCached)
{
	zval *self = getThis(), *config = NULL, *hook = NULL, *hookName = NULL,*sign = NULL,*obj = NULL, *args = NULL, *ttl = NULL, *hash_mode_zv = NULL;
	zend_long hash_mode = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "zz|z", &obj, &args, &ttl) == FAILURE) {
		return;
	}
	config = OBJ_PROP(Z_OBJ_P(self), gene_cache_offset_config);
	if (!config || Z_TYPE_P(config) != IS_ARRAY) {
		RETURN_NULL();
	}
	hookName = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hook"));
	sign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("sign"));
	hash_mode_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hash_mode"));
	if (hash_mode_zv && Z_TYPE_P(hash_mode_zv) == IS_LONG) {
		hash_mode = Z_LVAL_P(hash_mode_zv);
	}
	if (!hookName || !sign) {
		RETURN_NULL();
	}
	hook = gene_di_get(Z_STR_P(hookName));
	if (!hook) {
		RETURN_NULL();
	}

	zval key;
	gene_cache_key(sign, 1, obj, args, ttl, &key, (int)hash_mode);
 if (EG(exception)) RETURN_THROWS();
	gene_cache_del(hook, &key, return_value);
	zval_ptr_dtor(&key);
}
/* }}} */

/*
 * {{{ public gene_cache::unsetLocalCached($key)
 */
PHP_METHOD(gene_cache, unsetLocalCached)
{
	zval *self = getThis(), *config = NULL, *hook = NULL, *hookName = NULL,*sign = NULL,*obj = NULL, *args = NULL, *ttl = NULL, *hash_mode_zv = NULL;
	zend_long hash_mode = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "zz|z", &obj, &args, &ttl) == FAILURE) {
		return;
	}
	config = OBJ_PROP(Z_OBJ_P(self), gene_cache_offset_config);
	if (!config || Z_TYPE_P(config) != IS_ARRAY) {
		RETURN_NULL();
	}
	sign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("sign"));
	hash_mode_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hash_mode"));
	if (hash_mode_zv && Z_TYPE_P(hash_mode_zv) == IS_LONG) {
		hash_mode = Z_LVAL_P(hash_mode_zv);
	}
	if (!sign) {
		RETURN_NULL();
	}

	zval key;
	gene_cache_key(sign, 1, obj, args, ttl, &key, (int)hash_mode);
 if (EG(exception)) RETURN_THROWS();
	gene_apcu_del(&key, return_value);
	zval_ptr_dtor(&key);
}
/* }}} */

/* Reads keys from the hook into retval. keys[skip..] are version counters:
 * missing ones are seeded with an atomic random increment, so the entry
 * written by this request can hit next time. Returns true if any counter was
 * missing; the caller must then recompute instead of trusting an old payload,
 * even if a recreated counter happens to match. */
static bool gene_cache_fetch_versions(zval *hook, zval *keys, uint32_t skip, zval *retval)
{
	zval store, *field;
	uint32_t index = 0;
	bool missing = false;

	ZVAL_COPY(&store, hook);
	gene_cache_get(&store, keys, retval);
	if (EG(exception) || zend_hash_num_elements(Z_ARRVAL_P(keys)) <= skip) goto done;
	if (Z_TYPE_P(retval) == IS_UNDEF || Z_TYPE_P(retval) == IS_FALSE || Z_TYPE_P(retval) == IS_NULL) {
		array_init(retval);
	}
	if (Z_TYPE_P(retval) != IS_ARRAY || Z_TYPE(store) != IS_OBJECT ||
			(!zend_hash_str_exists(&Z_OBJCE(store)->function_table, ZEND_STRL("incr")) && !Z_OBJCE(store)->__call)) {
		goto done;
	}
	SEPARATE_ARRAY(retval);
	ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(keys), field) {
		zval step, seeded, *current;
		if (index++ < skip || Z_TYPE_P(field) != IS_STRING) continue;
		current = zend_hash_find(Z_ARRVAL_P(retval), Z_STR_P(field));
		if (current && Z_TYPE_P(current) != IS_NULL && Z_TYPE_P(current) != IS_FALSE) continue;
		missing = true;
		ZVAL_LONG(&step, php_mt_rand_range(1, 1073741823));
		ZVAL_UNDEF(&seeded);
		gene_cache_incr(&store, field, &step, &seeded);
		if (EG(exception)) {
			zval_ptr_dtor(&seeded);
			break;
		}
		if (Z_TYPE(seeded) == IS_LONG || Z_TYPE(seeded) == IS_STRING) {
			zend_hash_update(Z_ARRVAL_P(retval), Z_STR_P(field), &seeded);
		} else {
			zval_ptr_dtor(&seeded);
		}
	} ZEND_HASH_FOREACH_END();
done:
	zval_ptr_dtor(&store);
	return missing;
}

/*
 * {{{ public gene_cache::cachedVersion($key)
 */
PHP_METHOD(gene_cache, cachedVersion)
{
	zval *self = getThis(), *config = NULL, *hook = NULL, *hookName = NULL,*sign = NULL,*versionSign = NULL, *obj = NULL, *args = NULL,*versionField = NULL, *ttl = NULL, *mode = NULL, *hash_mode_zv = NULL;
	zend_long hash_mode = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "zzz|zz", &obj, &args, &versionField, &ttl, &mode) == FAILURE) {
		return;
	}
	config = OBJ_PROP(Z_OBJ_P(self), gene_cache_offset_config);
	if (!config || Z_TYPE_P(config) != IS_ARRAY) {
		RETURN_NULL();
	}
	hookName = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hook"));
	sign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("sign"));
	versionSign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("versionSign"));
	hash_mode_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hash_mode"));
	if (hash_mode_zv && Z_TYPE_P(hash_mode_zv) == IS_LONG) {
		hash_mode = Z_LVAL_P(hash_mode_zv);
	}
	if (!hookName || !sign || !versionSign) {
		RETURN_NULL();
	}
	hook = gene_di_get(Z_STR_P(hookName));
	if (!hook) {
		RETURN_NULL();
	}

	zval key, cache, cache_key;
	zval *data = NULL,*cacheData = NULL,*cacheVersion = NULL;
	gene_cache_key(sign, 0, obj, args, ttl, &key, (int)hash_mode);
 if (EG(exception)) RETURN_THROWS();
	gene_cache_get_version_arr(versionSign, versionField, &cache_key, &key, (int)hash_mode);
	bool bootstrapped = gene_cache_fetch_versions(hook, &cache_key, 1, &cache);
	if (EG(exception)) {
		zval_ptr_dtor(&cache);
		zval_ptr_dtor(&cache_key);
		zval_ptr_dtor(&key);
		RETURN_NULL();
	}

	if (Z_TYPE(cache) == IS_ARRAY) {
		data = zend_hash_find(Z_ARRVAL(cache), Z_STR(key));
		if (data != NULL && Z_TYPE_P(data) == IS_ARRAY) {
			cacheData = zend_hash_str_find(Z_ARRVAL_P(data), ZEND_STRL("data"));
			cacheVersion = zend_hash_str_find(Z_ARRVAL_P(data), ZEND_STRL("version"));
			zval cur_version;
			curVersion(&cache_key, &cache, &cur_version);
			/* [GENE_FIX:2026-08-23 P2-2] A half-written entry (version present,
			 * data missing) must be treated as a miss — dereferencing a NULL
			 * cacheData below would crash. */
			if (bootstrapped || cacheData == NULL || cacheVersion == NULL || checkVersion(cacheVersion, &cur_version, mode) == 0) {
				zval data_new,cur_data;
				gene_cache_fill(&key, obj, args, &cur_data, 0);
				if (EG(exception)) {
					zval_ptr_dtor(&cur_data);
					zval_ptr_dtor(&cur_version);
					zval_ptr_dtor(&cache_key);
					zval_ptr_dtor(&cache);
					zval_ptr_dtor(&key);
					RETURN_NULL();
				}
				gene_cache_build_version_payload(&data_new, &cur_data, &cur_version);
				hook = gene_di_get(Z_STR_P(hookName));
				if (hook) {
					hook_cache_set(hook, &key, &data_new, ttl);
				}
				zval_ptr_dtor(&data_new);
				zval_ptr_dtor(&cur_version);
				zval_ptr_dtor(&cache_key);
				zval_ptr_dtor(&cache);
				zval_ptr_dtor(&key);
				RETURN_ZVAL(&cur_data, 1, 1);
			}
			zval saved_data;
			ZVAL_COPY(&saved_data, cacheData);
			zval_ptr_dtor(&cache);
			zval_ptr_dtor(&cache_key);
			zval_ptr_dtor(&cur_version);
			zval_ptr_dtor(&key);
			RETURN_ZVAL(&saved_data, 0, 1);
		} else {
			zval data_new,cur_data,cur_version;
			gene_cache_fill(&key, obj, args, &cur_data, 0);
			if (EG(exception)) {
				zval_ptr_dtor(&cur_data);
				zval_ptr_dtor(&cache_key);
				zval_ptr_dtor(&cache);
				zval_ptr_dtor(&key);
				RETURN_NULL();
			}
			curVersion(&cache_key, &cache, &cur_version);
			gene_cache_build_version_payload(&data_new, &cur_data, &cur_version);
			hook = gene_di_get(Z_STR_P(hookName));
			if (hook) {
				hook_cache_set(hook, &key, &data_new, ttl);
			}
			zval_ptr_dtor(&data_new);
			zval_ptr_dtor(&cur_version);
			zval_ptr_dtor(&cache_key);
			zval_ptr_dtor(&cache);
			zval_ptr_dtor(&key);
			RETURN_ZVAL(&cur_data, 1, 1);
		}
	}
	{
		zval data_new, cur_data, cur_version;
		ZVAL_EMPTY_ARRAY(&cur_version);
		gene_cache_fill(&key, obj, args, &cur_data, 0);
		if (EG(exception)) {
			zval_ptr_dtor(&cur_data);
			zval_ptr_dtor(&cur_version);
			zval_ptr_dtor(&cache_key);
			zval_ptr_dtor(&cache);
			zval_ptr_dtor(&key);
			RETURN_NULL();
		}
		gene_cache_build_version_payload(&data_new, &cur_data, &cur_version);
		hook = gene_di_get(Z_STR_P(hookName));
		if (hook) {
			hook_cache_set(hook, &key, &data_new, ttl);
		}
		zval_ptr_dtor(&data_new);
		zval_ptr_dtor(&cur_version);
		zval_ptr_dtor(&cache_key);
		zval_ptr_dtor(&cache);
		zval_ptr_dtor(&key);
		RETURN_ZVAL(&cur_data, 1, 1);
	}
}
/* }}} */

/*
 * {{{ public gene_cache::localCachedVersion($key)
 */
PHP_METHOD(gene_cache, localCachedVersion)
{
	zval *self = getThis(), *config = NULL, *hook = NULL, *hookName = NULL,*sign = NULL,*versionSign = NULL, *obj = NULL, *args = NULL,*versionField = NULL, *ttl = NULL, *mode = NULL, *hash_mode_zv = NULL;
	zend_long hash_mode = 0;
	zval ttl_default;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "zzz|zz", &obj, &args, &versionField, &ttl, &mode) == FAILURE) {
		return;
	}
	if (!ttl) {
		ZVAL_LONG(&ttl_default, 0);
		ttl = &ttl_default;
	}
	config = OBJ_PROP(Z_OBJ_P(self), gene_cache_offset_config);
	if (!config || Z_TYPE_P(config) != IS_ARRAY) {
		RETURN_NULL();
	}
	hookName = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hook"));
	sign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("sign"));
	versionSign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("versionSign"));
	hash_mode_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hash_mode"));
	if (hash_mode_zv && Z_TYPE_P(hash_mode_zv) == IS_LONG) {
		hash_mode = Z_LVAL_P(hash_mode_zv);
	}
	if (!hookName || !sign || !versionSign) {
		RETURN_NULL();
	}

	zval key, cache, cache_key, cur_version;
	gene_cache_key(sign, 0, obj, args, ttl, &key, (int)hash_mode);
 if (EG(exception)) RETURN_THROWS();
	gene_apcu_fetch(&key, &cache);
	gene_cache_get_version_arr(versionSign, versionField, &cache_key, NULL, (int)hash_mode);
	hook = gene_di_get(Z_STR_P(hookName));
	if (!hook) {
		zval_ptr_dtor(&key);
		zval_ptr_dtor(&cache);
		zval_ptr_dtor(&cache_key);
		RETURN_NULL();
	}
	bool bootstrapped = gene_cache_fetch_versions(hook, &cache_key, 0, &cur_version);
 if (Z_TYPE(cur_version) == IS_ARRAY && zend_hash_num_elements(Z_ARRVAL(cur_version)) != zend_hash_num_elements(Z_ARRVAL(cache_key))) {
  zval_ptr_dtor(&cur_version);
  ZVAL_NULL(&cur_version);
 }
	if (EG(exception)) {
		zval_ptr_dtor(&cur_version);
		zval_ptr_dtor(&cache_key);
		zval_ptr_dtor(&cache);
		zval_ptr_dtor(&key);
		RETURN_NULL();
	}

	if (Z_TYPE(cache) == IS_ARRAY) {
		zval *cacheData = NULL,*cacheVersion = NULL;
		cacheData = zend_hash_str_find(Z_ARRVAL(cache), ZEND_STRL("data"));
		cacheVersion = zend_hash_str_find(Z_ARRVAL(cache), ZEND_STRL("version"));
		/* [GENE_FIX:2026-08-23 P2-2] Half-written entry (no data) => miss. */
		if (bootstrapped || cacheData == NULL || cacheVersion == NULL || checkVersion(cacheVersion, &cur_version, mode) == 0) {
			zval data_new,cur_data;
			gene_cache_fill(&key, obj, args, &cur_data, 0);
			if (EG(exception)) {
				zval_ptr_dtor(&cur_data);
				zval_ptr_dtor(&cur_version);
				zval_ptr_dtor(&cache_key);
				zval_ptr_dtor(&cache);
				zval_ptr_dtor(&key);
				RETURN_NULL();
			}
			gene_cache_build_version_payload(&data_new, &cur_data, &cur_version);
			zval ret;
			gene_apcu_store(&key, &data_new, ttl, &ret);
			zval_ptr_dtor(&ret);
			zval_ptr_dtor(&key);
			zval_ptr_dtor(&data_new);
			zval_ptr_dtor(&cur_version);
			zval_ptr_dtor(&cache_key);
			zval_ptr_dtor(&cache);
			RETURN_ZVAL(&cur_data, 1, 1);
		}
		zval saved_data;
		ZVAL_COPY(&saved_data, cacheData);
		zval_ptr_dtor(&key);
		zval_ptr_dtor(&cache);
		zval_ptr_dtor(&cache_key);
		zval_ptr_dtor(&cur_version);
		RETURN_ZVAL(&saved_data, 0, 1);
	} else {
		zval data_new,cur_data;
		gene_cache_fill(&key, obj, args, &cur_data, 0);
		if (EG(exception)) {
			zval_ptr_dtor(&cur_data);
			zval_ptr_dtor(&cur_version);
			zval_ptr_dtor(&cache_key);
			zval_ptr_dtor(&cache);
			zval_ptr_dtor(&key);
			RETURN_NULL();
		}
		gene_cache_build_version_payload(&data_new, &cur_data, &cur_version);
		zval ret;
		gene_apcu_store(&key, &data_new, ttl, &ret);
		zval_ptr_dtor(&ret);
		zval_ptr_dtor(&key);
		zval_ptr_dtor(&data_new);
		zval_ptr_dtor(&cur_version);
		zval_ptr_dtor(&cache_key);
		zval_ptr_dtor(&cache);
		RETURN_ZVAL(&cur_data, 1, 1);
	}
}
/* }}} */

/*
 * {{{ public gene_cache::getVersion($key)
 */
PHP_METHOD(gene_cache, getVersion)
{
	zval *self = getThis(), *versionField = NULL, *config = NULL, *hook = NULL, *hookName = NULL,*versionSign = NULL, *hash_mode_zv = NULL;
	zend_long hash_mode = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z", &versionField) == FAILURE) {
		return;
	}
	config = OBJ_PROP(Z_OBJ_P(self), gene_cache_offset_config);
	if (!config || Z_TYPE_P(config) != IS_ARRAY) {
		RETURN_NULL();
	}
	hookName = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hook"));
	versionSign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("versionSign"));
	hash_mode_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hash_mode"));
	if (hash_mode_zv && Z_TYPE_P(hash_mode_zv) == IS_LONG) {
		hash_mode = Z_LVAL_P(hash_mode_zv);
	}
	if (!hookName || !versionSign) {
		RETURN_NULL();
	}

	zval ret, new_arr;
	hook = gene_di_get(Z_STR_P(hookName));
	if (!hook) {
		RETURN_NULL();
	}
	gene_cache_get_version_arr(versionSign, versionField, &new_arr, NULL, (int)hash_mode);
	gene_cache_get(hook, &new_arr, &ret);
	if (EG(exception)) {
		zval_ptr_dtor(&ret);
		zval_ptr_dtor(&new_arr);
		RETURN_NULL();
	}
	zval_ptr_dtor(&new_arr);
	RETURN_ZVAL(&ret, 1, 1);
}
/* }}} */


/*
 * {{{ public gene_cache::updateVersion($key)
 */
PHP_METHOD(gene_cache, updateVersion)
{
	zval *self = getThis(), *versionField = NULL, *config = NULL, *hook = NULL, *hookName = NULL,*sign = NULL, *hash_mode_zv = NULL;
	zend_long hash_mode = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z", &versionField) == FAILURE) {
		return;
	}
	config = OBJ_PROP(Z_OBJ_P(self), gene_cache_offset_config);
	if (!config || Z_TYPE_P(config) != IS_ARRAY) {
		RETURN_NULL();
	}
	hookName = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hook"));
	sign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("versionSign"));
	hash_mode_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hash_mode"));
	if (hash_mode_zv && Z_TYPE_P(hash_mode_zv) == IS_LONG) {
		hash_mode = Z_LVAL_P(hash_mode_zv);
	}
	if (!hookName || !sign) {
		RETURN_NULL();
	}

	hook = gene_di_get(Z_STR_P(hookName));
	if (!hook) {
		RETURN_NULL();
	}
	gene_cache_update_version(sign, versionField, hook, (int)hash_mode);
	RETURN_TRUE;
}
/* }}} */


/*
 * {{{ public gene_cache::processCached($obj, $args, $ttl)
 */
PHP_METHOD(gene_cache, processCached)
{
	zval *self = getThis(), *config = NULL, *sign = NULL, *obj = NULL, *args = NULL, *ttl = NULL, *hash_mode_zv = NULL;
	zend_long hash_mode = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "zz|z", &obj, &args, &ttl) == FAILURE) {
		return;
	}
	config = OBJ_PROP(Z_OBJ_P(self), gene_cache_offset_config);
	if (!config || Z_TYPE_P(config) != IS_ARRAY) {
		RETURN_NULL();
	}
	sign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("sign"));
	hash_mode_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hash_mode"));
	if (hash_mode_zv && Z_TYPE_P(hash_mode_zv) == IS_LONG) {
		hash_mode = Z_LVAL_P(hash_mode_zv);
	}
	if (!sign) {
		RETURN_NULL();
	}

	zval key;
	gene_cache_key(sign, 1, obj, args, ttl, &key, (int)hash_mode);
 if (EG(exception)) RETURN_THROWS();
	if (gene_business_memory_get_copy(Z_STRVAL(key), Z_STRLEN(key), return_value)) {
		zval_ptr_dtor(&key);
		return;
	}
	zval data;
	if (gene_cache_fill(&key, obj, args, &data, 1) == GENE_CACHE_FILL_SHARED) {
		zval_ptr_dtor(&key);
		RETURN_ZVAL(&data, 1, 1);
	}
	if (EG(exception)) {
		zval_ptr_dtor(&data);
		zval_ptr_dtor(&key);
		RETURN_NULL();
	}
	GENE_CACHE_LAYER_MEMORY_WRITE_ENTER();
	gene_memory_cache_set(Z_STRVAL(key), Z_STRLEN(key), &data, cache_seconds(ttl));
	GENE_CACHE_LAYER_MEMORY_WRITE_LEAVE();
	zval_ptr_dtor(&key);
	RETURN_ZVAL(&data, 1, 1);
}
/* }}} */

/*
 * {{{ public gene_cache::unsetProcessCached($obj, $args, $ttl)
 */
PHP_METHOD(gene_cache, unsetProcessCached)
{
	zval *self = getThis(), *config = NULL, *sign = NULL, *obj = NULL, *args = NULL, *ttl = NULL, *hash_mode_zv = NULL;
	zend_long hash_mode = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "zz|z", &obj, &args, &ttl) == FAILURE) {
		return;
	}
	config = OBJ_PROP(Z_OBJ_P(self), gene_cache_offset_config);
	if (!config || Z_TYPE_P(config) != IS_ARRAY) {
		RETURN_NULL();
	}
	sign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("sign"));
	hash_mode_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hash_mode"));
	if (hash_mode_zv && Z_TYPE_P(hash_mode_zv) == IS_LONG) {
		hash_mode = Z_LVAL_P(hash_mode_zv);
	}
	if (!sign) {
		RETURN_NULL();
	}

	zval key;
	gene_cache_key(sign, 1, obj, args, ttl, &key, (int)hash_mode);
 if (EG(exception)) RETURN_THROWS();
	GENE_CACHE_LAYER_MEMORY_WRITE_ENTER();
	RETVAL_BOOL(gene_memory_del(Z_STRVAL(key), Z_STRLEN(key)));
	GENE_CACHE_LAYER_MEMORY_WRITE_LEAVE();
	zval_ptr_dtor(&key);
}
/* }}} */

/*
 * {{{ public gene_cache::processCachedVersion($obj, $args, $versionField, $ttl, $mode)
 */
PHP_METHOD(gene_cache, processCachedVersion)
{
	zval *self = getThis(), *config = NULL, *hook = NULL, *hookName = NULL, *sign = NULL, *versionSign = NULL;
	zval *obj = NULL, *args = NULL, *versionField = NULL, *ttl = NULL, *mode = NULL, *hash_mode_zv = NULL;
	zend_long hash_mode = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "zzz|zz", &obj, &args, &versionField, &ttl, &mode) == FAILURE) {
		return;
	}
	config = OBJ_PROP(Z_OBJ_P(self), gene_cache_offset_config);
	if (!config || Z_TYPE_P(config) != IS_ARRAY) {
		RETURN_NULL();
	}
	hookName = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hook"));
	sign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("sign"));
	versionSign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("versionSign"));
	hash_mode_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hash_mode"));
	if (hash_mode_zv && Z_TYPE_P(hash_mode_zv) == IS_LONG) {
		hash_mode = Z_LVAL_P(hash_mode_zv);
	}
	if (!hookName || !sign || !versionSign) {
		RETURN_NULL();
	}

	zval key, cache_key, cur_version, cached_local;
	zval *cached_val = NULL;
	gene_cache_key(sign, 0, obj, args, ttl, &key, (int)hash_mode);
 if (EG(exception)) RETURN_THROWS();
	gene_cache_get_version_arr(versionSign, versionField, &cache_key, NULL, (int)hash_mode);
	hook = gene_di_get(Z_STR_P(hookName));
	if (!hook) {
		zval_ptr_dtor(&key);
		zval_ptr_dtor(&cache_key);
		RETURN_NULL();
	}
	bool bootstrapped = gene_cache_fetch_versions(hook, &cache_key, 0, &cur_version);
 if (Z_TYPE(cur_version) == IS_ARRAY && zend_hash_num_elements(Z_ARRVAL(cur_version)) != zend_hash_num_elements(Z_ARRVAL(cache_key))) {
  zval_ptr_dtor(&cur_version);
  ZVAL_NULL(&cur_version);
 }
	if (EG(exception)) {
		zval_ptr_dtor(&cur_version);
		zval_ptr_dtor(&cache_key);
		zval_ptr_dtor(&key);
		RETURN_NULL();
	}

	if (gene_business_memory_get_copy(Z_STRVAL(key), Z_STRLEN(key), &cached_local)) {
		cached_val = &cached_local;
	}
	if (cached_val && Z_TYPE_P(cached_val) == IS_ARRAY) {
		zval *cacheData = zend_hash_str_find(Z_ARRVAL_P(cached_val), ZEND_STRL("data"));
		zval *cacheVersion = zend_hash_str_find(Z_ARRVAL_P(cached_val), ZEND_STRL("version"));
		/* [GENE_FIX:2026-08-23 P2-2] A half-written entry (version present,
		 * data missing — e.g. produced by a write that bailed out mid-copy)
		 * must fall through to the recompute branch. */
		if (bootstrapped || cacheData == NULL || cacheVersion == NULL || checkVersion(cacheVersion, &cur_version, mode) == 0) {
			zval data_new, cur_data;
			gene_cache_fill(&key, obj, args, &cur_data, 0);
			if (EG(exception)) {
				zval_ptr_dtor(&cur_data);
				zval_ptr_dtor(&cached_local);
				zval_ptr_dtor(&cur_version);
				zval_ptr_dtor(&cache_key);
				zval_ptr_dtor(&key);
				RETURN_NULL();
			}
			gene_cache_build_version_payload(&data_new, &cur_data, &cur_version);
			GENE_CACHE_LAYER_MEMORY_WRITE_ENTER();
			gene_memory_cache_set(Z_STRVAL(key), Z_STRLEN(key), &data_new, cache_seconds(ttl));
			GENE_CACHE_LAYER_MEMORY_WRITE_LEAVE();
			zval_ptr_dtor(&data_new);
			zval_ptr_dtor(&cached_local);
			zval_ptr_dtor(&cur_version);
			zval_ptr_dtor(&cache_key);
			zval_ptr_dtor(&key);
			RETURN_ZVAL(&cur_data, 1, 1);
		}
		/* [GENE_FIX:2026-08-23 UAF-2] cached_local is already a request-owned
		 * copy (or a borrowed immutable value, V3-3.3), so the child can be
		 * shared by refcount instead of copied a second time. */
		ZVAL_COPY(return_value, cacheData);
		zval_ptr_dtor(&cached_local);
		zval_ptr_dtor(&key);
		zval_ptr_dtor(&cache_key);
		zval_ptr_dtor(&cur_version);
		return;
	}
	if (cached_val) {
		zval_ptr_dtor(&cached_local);
	}

	zval data_new, cur_data;
	gene_cache_fill(&key, obj, args, &cur_data, 0);
	if (EG(exception)) {
		zval_ptr_dtor(&cur_data);
		zval_ptr_dtor(&cur_version);
		zval_ptr_dtor(&cache_key);
		zval_ptr_dtor(&key);
		RETURN_NULL();
	}
	gene_cache_build_version_payload(&data_new, &cur_data, &cur_version);
	GENE_CACHE_LAYER_MEMORY_WRITE_ENTER();
	gene_memory_cache_set(Z_STRVAL(key), Z_STRLEN(key), &data_new, cache_seconds(ttl));
	GENE_CACHE_LAYER_MEMORY_WRITE_LEAVE();
	zval_ptr_dtor(&data_new);
	zval_ptr_dtor(&cur_version);
	zval_ptr_dtor(&cache_key);
	zval_ptr_dtor(&key);
	RETURN_ZVAL(&cur_data, 1, 1);
}
/* }}} */

/*
 * {{{ public gene_cache::cachedBatch($items, $ttl)
 */
PHP_METHOD(gene_cache, cachedBatch)
{
	zval *self = getThis(), *config = NULL, *hook = NULL, *hookName = NULL, *sign = NULL;
	zval *items = NULL, *ttl = NULL, *hash_mode_zv = NULL;
	zend_long hash_mode = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z|z", &items, &ttl) == FAILURE) {
		return;
	}
	if (!items || Z_TYPE_P(items) != IS_ARRAY || zend_hash_num_elements(Z_ARRVAL_P(items)) == 0) {
		array_init(return_value);
		return;
	}
	config = OBJ_PROP(Z_OBJ_P(self), gene_cache_offset_config);
	if (!config || Z_TYPE_P(config) != IS_ARRAY) {
		RETURN_NULL();
	}
	sign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("sign"));
	hookName = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hook"));
	hash_mode_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hash_mode"));
	if (hash_mode_zv && Z_TYPE_P(hash_mode_zv) == IS_LONG) {
		hash_mode = Z_LVAL_P(hash_mode_zv);
	}
	if (!sign || !hookName) {
		RETURN_NULL();
	}
	hook = gene_di_get(Z_STR_P(hookName));
	if (!hook) {
		RETURN_NULL();
	}

	uint32_t count = zend_hash_num_elements(Z_ARRVAL_P(items));
	zval *keys, *objs, *args_arr;
	zval keys_batch, *item;
	uint32_t i = 0;

	keys = safe_emalloc(count, sizeof(zval), 0);
	objs = safe_emalloc(count, sizeof(zval), 0);
	args_arr = safe_emalloc(count, sizeof(zval), 0);
	array_init_size(&keys_batch, count);

	ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(items), item) {
		zval *obj_val, *args_val;
		if (Z_TYPE_P(item) != IS_ARRAY
			|| !(obj_val = zend_hash_index_find(Z_ARRVAL_P(item), 0))
			|| !(args_val = zend_hash_index_find(Z_ARRVAL_P(item), 1))) {
			ZVAL_NULL(&keys[i]);
			ZVAL_NULL(&objs[i]);
			ZVAL_NULL(&args_arr[i]);
			i++;
			continue;
		}
		ZVAL_COPY_VALUE(&objs[i], obj_val);
		ZVAL_COPY_VALUE(&args_arr[i], args_val);
		gene_cache_key(sign, 1, obj_val, args_val, ttl, &keys[i], (int)hash_mode);
  if (EG(exception)) {
   gene_cache_dtor_span(keys, 0, i);
   zval_ptr_dtor(&keys_batch);
   efree(keys); efree(objs); efree(args_arr);
   RETURN_THROWS();
  }
		Z_TRY_ADDREF(keys[i]);
		add_next_index_zval(&keys_batch, &keys[i]);
		i++;
	} ZEND_HASH_FOREACH_END();

	zval cache_result;
	gene_cache_get(hook, &keys_batch, &cache_result);
	zval_ptr_dtor(&keys_batch);
	if (EG(exception)) {
		zval_ptr_dtor(&cache_result);
		gene_cache_dtor_span(keys, 0, count);
		efree(keys);
		efree(objs);
		efree(args_arr);
		RETURN_NULL();
	}

	array_init_size(return_value, count);
	for (i = 0; i < count; i++) {
		if (Z_TYPE(keys[i]) == IS_NULL) {
			add_next_index_null(return_value);
			continue;
		}
		zval *cached = NULL;
		if (Z_TYPE(cache_result) == IS_ARRAY) {
			cached = zend_hash_find(Z_ARRVAL(cache_result), Z_STR(keys[i]));
   cached = cache_unbox(cached);
		}
		if (cached) {
			Z_TRY_ADDREF_P(cached);
			add_next_index_zval(return_value, cached);
		} else {
			zval data;
			GENE_G(cache_fill_calls)++;
			gene_cache_call(&objs[i], &args_arr[i], &data);
			if (EG(exception)) {
				zval_ptr_dtor(&data);
				gene_cache_dtor_span(keys, i, count);
				zval_ptr_dtor(&cache_result);
				efree(keys);
				efree(objs);
				efree(args_arr);
				RETURN_NULL();
			}
			hook = gene_di_get(Z_STR_P(hookName));
			if (hook) {
   zval box;
   cache_box(&box, &data);
				hook_cache_set(hook, &keys[i], &box, ttl);
   zval_ptr_dtor(&box);
			}
			add_next_index_zval(return_value, &data);
		}
		zval_ptr_dtor(&keys[i]);
	}
	zval_ptr_dtor(&cache_result);
	efree(keys);
	efree(objs);
	efree(args_arr);
}
/* }}} */

/*
 * {{{ public gene_cache::localCachedBatch($items, $ttl)
 */
PHP_METHOD(gene_cache, localCachedBatch)
{
	zval *self = getThis(), *config = NULL, *sign = NULL;
	zval *items = NULL, *ttl = NULL, *hash_mode_zv = NULL;
	zend_long hash_mode = 0;
	zval ttl_default;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z|z", &items, &ttl) == FAILURE) {
		return;
	}
	if (!ttl) {
		ZVAL_LONG(&ttl_default, 0);
		ttl = &ttl_default;
	}
	if (!items || Z_TYPE_P(items) != IS_ARRAY || zend_hash_num_elements(Z_ARRVAL_P(items)) == 0) {
		array_init(return_value);
		return;
	}
	config = OBJ_PROP(Z_OBJ_P(self), gene_cache_offset_config);
	if (!config || Z_TYPE_P(config) != IS_ARRAY) {
		RETURN_NULL();
	}
	sign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("sign"));
	hash_mode_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hash_mode"));
	if (hash_mode_zv && Z_TYPE_P(hash_mode_zv) == IS_LONG) {
		hash_mode = Z_LVAL_P(hash_mode_zv);
	}
	if (!sign) {
		RETURN_NULL();
	}

	uint32_t count = zend_hash_num_elements(Z_ARRVAL_P(items));
	zval *keys, *objs, *args_arr;
	zval keys_batch, *item;
	uint32_t i = 0;

	keys = safe_emalloc(count, sizeof(zval), 0);
	objs = safe_emalloc(count, sizeof(zval), 0);
	args_arr = safe_emalloc(count, sizeof(zval), 0);
	array_init_size(&keys_batch, count);

	ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(items), item) {
		zval *obj_val, *args_val;
		if (Z_TYPE_P(item) != IS_ARRAY
			|| !(obj_val = zend_hash_index_find(Z_ARRVAL_P(item), 0))
			|| !(args_val = zend_hash_index_find(Z_ARRVAL_P(item), 1))) {
			ZVAL_NULL(&keys[i]);
			ZVAL_NULL(&objs[i]);
			ZVAL_NULL(&args_arr[i]);
			i++;
			continue;
		}
		ZVAL_COPY_VALUE(&objs[i], obj_val);
		ZVAL_COPY_VALUE(&args_arr[i], args_val);
		gene_cache_key(sign, 1, obj_val, args_val, ttl, &keys[i], (int)hash_mode);
  if (EG(exception)) {
   gene_cache_dtor_span(keys, 0, i);
   zval_ptr_dtor(&keys_batch);
   efree(keys); efree(objs); efree(args_arr);
   RETURN_THROWS();
  }
		Z_TRY_ADDREF(keys[i]);
		add_next_index_zval(&keys_batch, &keys[i]);
		i++;
	} ZEND_HASH_FOREACH_END();

	zval apcu_result;
	gene_apcu_fetch(&keys_batch, &apcu_result);
	zval_ptr_dtor(&keys_batch);

	array_init_size(return_value, count);
	for (i = 0; i < count; i++) {
		if (Z_TYPE(keys[i]) == IS_NULL) {
			add_next_index_null(return_value);
			continue;
		}
		zval *cached = NULL;
		if (Z_TYPE(apcu_result) == IS_ARRAY) {
			cached = zend_hash_find(Z_ARRVAL(apcu_result), Z_STR(keys[i]));
   cached = cache_unbox(cached);
		}
		if (cached) {
			Z_TRY_ADDREF_P(cached);
			add_next_index_zval(return_value, cached);
		} else {
			zval data, ret;
			GENE_G(cache_fill_calls)++;
			gene_cache_call(&objs[i], &args_arr[i], &data);
			if (EG(exception)) {
				zval_ptr_dtor(&data);
				gene_cache_dtor_span(keys, i, count);
				zval_ptr_dtor(&apcu_result);
				efree(keys);
				efree(objs);
				efree(args_arr);
				RETURN_NULL();
			}
   zval box;
   cache_box(&box, &data);
			gene_apcu_store(&keys[i], &box, ttl, &ret);
   zval_ptr_dtor(&box);
			zval_ptr_dtor(&ret);
			add_next_index_zval(return_value, &data);
		}
		zval_ptr_dtor(&keys[i]);
	}
	zval_ptr_dtor(&apcu_result);
	efree(keys);
	efree(objs);
	efree(args_arr);
}
/* }}} */

/*
 * {{{ public gene_cache::processCachedBatch($items, $ttl)
 */
PHP_METHOD(gene_cache, processCachedBatch)
{
	zval *self = getThis(), *config = NULL, *sign = NULL;
	zval *items = NULL, *ttl = NULL, *hash_mode_zv = NULL;
	zend_long hash_mode = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z|z", &items, &ttl) == FAILURE) {
		return;
	}
	if (!items || Z_TYPE_P(items) != IS_ARRAY || zend_hash_num_elements(Z_ARRVAL_P(items)) == 0) {
		array_init(return_value);
		return;
	}
	config = OBJ_PROP(Z_OBJ_P(self), gene_cache_offset_config);
	if (!config || Z_TYPE_P(config) != IS_ARRAY) {
		RETURN_NULL();
	}
	sign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("sign"));
	hash_mode_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hash_mode"));
	if (hash_mode_zv && Z_TYPE_P(hash_mode_zv) == IS_LONG) {
		hash_mode = Z_LVAL_P(hash_mode_zv);
	}
	if (!sign) {
		RETURN_NULL();
	}

	uint32_t count = zend_hash_num_elements(Z_ARRVAL_P(items));
	zval *keys, *objs, *args_arr;
	zval *item;
	uint32_t i = 0;

	keys = safe_emalloc(count, sizeof(zval), 0);
	objs = safe_emalloc(count, sizeof(zval), 0);
	args_arr = safe_emalloc(count, sizeof(zval), 0);

	ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(items), item) {
		zval *obj_val, *args_val;
		if (Z_TYPE_P(item) != IS_ARRAY
			|| !(obj_val = zend_hash_index_find(Z_ARRVAL_P(item), 0))
			|| !(args_val = zend_hash_index_find(Z_ARRVAL_P(item), 1))) {
			ZVAL_NULL(&keys[i]);
			ZVAL_NULL(&objs[i]);
			ZVAL_NULL(&args_arr[i]);
			i++;
			continue;
		}
		ZVAL_COPY_VALUE(&objs[i], obj_val);
		ZVAL_COPY_VALUE(&args_arr[i], args_val);
		gene_cache_key(sign, 1, obj_val, args_val, ttl, &keys[i], (int)hash_mode);
  if (EG(exception)) {
   gene_cache_dtor_span(keys, 0, i);
   /* No aggregate allocated yet. */
   efree(keys); efree(objs); efree(args_arr);
   RETURN_THROWS();
  }
		i++;
	} ZEND_HASH_FOREACH_END();

	array_init_size(return_value, count);
	for (i = 0; i < count; i++) {
		if (Z_TYPE(keys[i]) == IS_NULL) {
			add_next_index_null(return_value);
			continue;
		}
		zval local_val;
		if (gene_business_memory_get_copy(Z_STRVAL(keys[i]), Z_STRLEN(keys[i]), &local_val)) {
			add_next_index_zval(return_value, &local_val);
		} else {
			zval data;
			GENE_G(cache_fill_calls)++;
			gene_cache_call(&objs[i], &args_arr[i], &data);
			if (EG(exception)) {
				zval_ptr_dtor(&data);
				gene_cache_dtor_span(keys, i, count);
				efree(keys);
				efree(objs);
				efree(args_arr);
				RETURN_NULL();
			}
			GENE_CACHE_LAYER_MEMORY_WRITE_ENTER();
			gene_memory_cache_set(Z_STRVAL(keys[i]), Z_STRLEN(keys[i]), &data, cache_seconds(ttl));
			GENE_CACHE_LAYER_MEMORY_WRITE_LEAVE();
			add_next_index_zval(return_value, &data);
		}
		zval_ptr_dtor(&keys[i]);
	}
	efree(keys);
	efree(objs);
	efree(args_arr);
}
/* }}} */

/*
 * {{{ public gene_cache::cachedVersionBatch($items, $versionField, $ttl, $mode)
 */
PHP_METHOD(gene_cache, cachedVersionBatch)
{
	zval *self = getThis(), *config = NULL, *hook = NULL, *hookName = NULL, *sign = NULL, *versionSign = NULL;
	zval *items = NULL, *versionField = NULL, *ttl = NULL, *mode = NULL, *hash_mode_zv = NULL;
	zend_long hash_mode = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "zz|zz", &items, &versionField, &ttl, &mode) == FAILURE) {
		return;
	}
	if (!items || Z_TYPE_P(items) != IS_ARRAY || zend_hash_num_elements(Z_ARRVAL_P(items)) == 0) {
		array_init(return_value);
		return;
	}
	config = OBJ_PROP(Z_OBJ_P(self), gene_cache_offset_config);
	if (!config || Z_TYPE_P(config) != IS_ARRAY) {
		RETURN_NULL();
	}
	hookName = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hook"));
	sign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("sign"));
	versionSign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("versionSign"));
	hash_mode_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hash_mode"));
	if (hash_mode_zv && Z_TYPE_P(hash_mode_zv) == IS_LONG) {
		hash_mode = Z_LVAL_P(hash_mode_zv);
	}
	if (!hookName || !sign || !versionSign) {
		RETURN_NULL();
	}
	hook = gene_di_get(Z_STR_P(hookName));
	if (!hook) {
		RETURN_NULL();
	}

	uint32_t count = zend_hash_num_elements(Z_ARRVAL_P(items));
	zval *data_keys, *objs, *args_arr;
	zval version_keys, batch_keys, *item;
	uint32_t i = 0;

	data_keys = safe_emalloc(count, sizeof(zval), 0);
	objs = safe_emalloc(count, sizeof(zval), 0);
	args_arr = safe_emalloc(count, sizeof(zval), 0);

	gene_cache_get_version_arr(versionSign, versionField, &version_keys, NULL, (int)hash_mode);
	uint32_t ver_count = zend_hash_num_elements(Z_ARRVAL(version_keys));
	array_init_size(&batch_keys, count + ver_count);

	ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(items), item) {
		zval *obj_val, *args_val;
		if (Z_TYPE_P(item) != IS_ARRAY
			|| !(obj_val = zend_hash_index_find(Z_ARRVAL_P(item), 0))
			|| !(args_val = zend_hash_index_find(Z_ARRVAL_P(item), 1))) {
			ZVAL_NULL(&data_keys[i]);
			ZVAL_NULL(&objs[i]);
			ZVAL_NULL(&args_arr[i]);
			i++;
			continue;
		}
		ZVAL_COPY_VALUE(&objs[i], obj_val);
		ZVAL_COPY_VALUE(&args_arr[i], args_val);
		gene_cache_key(sign, 0, obj_val, args_val, ttl, &data_keys[i], (int)hash_mode);
  if (EG(exception)) {
   gene_cache_dtor_span(data_keys, 0, i);
   zval_ptr_dtor(&batch_keys); zval_ptr_dtor(&version_keys);
   efree(data_keys); efree(objs); efree(args_arr);
   RETURN_THROWS();
  }
		Z_TRY_ADDREF(data_keys[i]);
		add_next_index_zval(&batch_keys, &data_keys[i]);
		i++;
	} ZEND_HASH_FOREACH_END();

	zval *ver_elem;
	ZEND_HASH_FOREACH_VAL(Z_ARRVAL(version_keys), ver_elem) {
		Z_TRY_ADDREF_P(ver_elem);
		add_next_index_zval(&batch_keys, ver_elem);
	} ZEND_HASH_FOREACH_END();

	zval cache_result;
	bool bootstrapped = gene_cache_fetch_versions(hook, &batch_keys, zend_hash_num_elements(Z_ARRVAL(batch_keys)) - ver_count, &cache_result);
	zval_ptr_dtor(&batch_keys);
	if (EG(exception)) {
		zval_ptr_dtor(&cache_result);
		zval_ptr_dtor(&version_keys);
		gene_cache_dtor_span(data_keys, 0, count);
		efree(data_keys);
		efree(objs);
		efree(args_arr);
		RETURN_NULL();
	}

	zval cur_version;
	array_init_size(&cur_version, ver_count);
	ZEND_HASH_FOREACH_VAL(Z_ARRVAL(version_keys), ver_elem) {
		if (Z_TYPE_P(ver_elem) == IS_STRING) {
   zval *val = Z_TYPE(cache_result) == IS_ARRAY ? zend_hash_find(Z_ARRVAL(cache_result), Z_STR_P(ver_elem)) : NULL;
			if (val) {
				Z_TRY_ADDREF_P(val);
				add_assoc_zval_ex(&cur_version, Z_STRVAL_P(ver_elem), Z_STRLEN_P(ver_elem), val);
   } else add_assoc_null_ex(&cur_version, Z_STRVAL_P(ver_elem), Z_STRLEN_P(ver_elem));
		}
	} ZEND_HASH_FOREACH_END();

	array_init_size(return_value, count);
	for (i = 0; i < count; i++) {
		if (Z_TYPE(data_keys[i]) == IS_NULL) {
			add_next_index_null(return_value);
			continue;
		}
		zval *data_entry = NULL;
		if (Z_TYPE(cache_result) == IS_ARRAY) {
			data_entry = zend_hash_find(Z_ARRVAL(cache_result), Z_STR(data_keys[i]));
		}
		if (data_entry && Z_TYPE_P(data_entry) == IS_ARRAY) {
			zval *cacheData = zend_hash_str_find(Z_ARRVAL_P(data_entry), ZEND_STRL("data"));
			zval *cacheVersion = zend_hash_str_find(Z_ARRVAL_P(data_entry), ZEND_STRL("version"));
			/* [GENE_FIX:2026-08-23 P2-2] Half-written entry (no data) => miss;
			 * Z_TRY_ADDREF_P(NULL) would dereference NULL. */
			if (!bootstrapped && cacheData && cacheVersion && checkVersion(cacheVersion, &cur_version, mode)) {
				Z_TRY_ADDREF_P(cacheData);
				add_next_index_zval(return_value, cacheData);
				zval_ptr_dtor(&data_keys[i]);
				continue;
			}
		}
		zval cur_data, data_new;
		GENE_G(cache_fill_calls)++;
		gene_cache_call(&objs[i], &args_arr[i], &cur_data);
		if (EG(exception)) {
			zval_ptr_dtor(&cur_data);
			gene_cache_dtor_span(data_keys, i, count);
			zval_ptr_dtor(&cache_result);
			zval_ptr_dtor(&cur_version);
			zval_ptr_dtor(&version_keys);
			efree(data_keys);
			efree(objs);
			efree(args_arr);
			RETURN_NULL();
		}
		gene_cache_build_version_payload(&data_new, &cur_data, &cur_version);
		hook = gene_di_get(Z_STR_P(hookName));
		if (hook) {
			hook_cache_set(hook, &data_keys[i], &data_new, ttl);
		}
		zval_ptr_dtor(&data_new);
		add_next_index_zval(return_value, &cur_data);
		zval_ptr_dtor(&data_keys[i]);
	}
	zval_ptr_dtor(&cache_result);
	zval_ptr_dtor(&cur_version);
	zval_ptr_dtor(&version_keys);
	efree(data_keys);
	efree(objs);
	efree(args_arr);
}
/* }}} */

/*
 * {{{ public gene_cache::localCachedVersionBatch($items, $versionField, $ttl, $mode)
 */
PHP_METHOD(gene_cache, localCachedVersionBatch)
{
	zval *self = getThis(), *config = NULL, *hook = NULL, *hookName = NULL, *sign = NULL, *versionSign = NULL;
	zval *items = NULL, *versionField = NULL, *ttl = NULL, *mode = NULL, *hash_mode_zv = NULL;
	zend_long hash_mode = 0;
	zval ttl_default;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "zz|zz", &items, &versionField, &ttl, &mode) == FAILURE) {
		return;
	}
	if (!ttl) {
		ZVAL_LONG(&ttl_default, 0);
		ttl = &ttl_default;
	}
	if (!items || Z_TYPE_P(items) != IS_ARRAY || zend_hash_num_elements(Z_ARRVAL_P(items)) == 0) {
		array_init(return_value);
		return;
	}
	config = OBJ_PROP(Z_OBJ_P(self), gene_cache_offset_config);
	if (!config || Z_TYPE_P(config) != IS_ARRAY) {
		RETURN_NULL();
	}
	hookName = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hook"));
	sign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("sign"));
	versionSign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("versionSign"));
	hash_mode_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hash_mode"));
	if (hash_mode_zv && Z_TYPE_P(hash_mode_zv) == IS_LONG) {
		hash_mode = Z_LVAL_P(hash_mode_zv);
	}
	if (!hookName || !sign || !versionSign) {
		RETURN_NULL();
	}
	hook = gene_di_get(Z_STR_P(hookName));
	if (!hook) {
		RETURN_NULL();
	}

	uint32_t count = zend_hash_num_elements(Z_ARRVAL_P(items));
	zval *data_keys, *objs, *args_arr;
	zval apcu_batch, version_keys, *item;
	uint32_t i = 0;

	data_keys = safe_emalloc(count, sizeof(zval), 0);
	objs = safe_emalloc(count, sizeof(zval), 0);
	args_arr = safe_emalloc(count, sizeof(zval), 0);
	array_init_size(&apcu_batch, count);

	ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(items), item) {
		zval *obj_val, *args_val;
		if (Z_TYPE_P(item) != IS_ARRAY
			|| !(obj_val = zend_hash_index_find(Z_ARRVAL_P(item), 0))
			|| !(args_val = zend_hash_index_find(Z_ARRVAL_P(item), 1))) {
			ZVAL_NULL(&data_keys[i]);
			ZVAL_NULL(&objs[i]);
			ZVAL_NULL(&args_arr[i]);
			i++;
			continue;
		}
		ZVAL_COPY_VALUE(&objs[i], obj_val);
		ZVAL_COPY_VALUE(&args_arr[i], args_val);
		gene_cache_key(sign, 0, obj_val, args_val, ttl, &data_keys[i], (int)hash_mode);
  if (EG(exception)) {
   gene_cache_dtor_span(data_keys, 0, i);
   zval_ptr_dtor(&apcu_batch);
   efree(data_keys); efree(objs); efree(args_arr);
   RETURN_THROWS();
  }
		Z_TRY_ADDREF(data_keys[i]);
		add_next_index_zval(&apcu_batch, &data_keys[i]);
		i++;
	} ZEND_HASH_FOREACH_END();

	zval apcu_result;
	gene_apcu_fetch(&apcu_batch, &apcu_result);
	zval_ptr_dtor(&apcu_batch);

	gene_cache_get_version_arr(versionSign, versionField, &version_keys, NULL, (int)hash_mode);
	zval cur_version;
	bool bootstrapped = gene_cache_fetch_versions(hook, &version_keys, 0, &cur_version);
 if (Z_TYPE(cur_version) == IS_ARRAY && zend_hash_num_elements(Z_ARRVAL(cur_version)) != zend_hash_num_elements(Z_ARRVAL(version_keys))) {
  zval_ptr_dtor(&cur_version);
  ZVAL_NULL(&cur_version);
 }
	if (EG(exception)) {
		zval_ptr_dtor(&cur_version);
		zval_ptr_dtor(&version_keys);
		zval_ptr_dtor(&apcu_result);
		gene_cache_dtor_span(data_keys, 0, count);
		efree(data_keys);
		efree(objs);
		efree(args_arr);
		RETURN_NULL();
	}

	array_init_size(return_value, count);
	for (i = 0; i < count; i++) {
		if (Z_TYPE(data_keys[i]) == IS_NULL) {
			add_next_index_null(return_value);
			continue;
		}
		zval *data_entry = NULL;
		if (Z_TYPE(apcu_result) == IS_ARRAY) {
			data_entry = zend_hash_find(Z_ARRVAL(apcu_result), Z_STR(data_keys[i]));
		}
		if (data_entry && Z_TYPE_P(data_entry) == IS_ARRAY) {
			zval *cacheData = zend_hash_str_find(Z_ARRVAL_P(data_entry), ZEND_STRL("data"));
			zval *cacheVersion = zend_hash_str_find(Z_ARRVAL_P(data_entry), ZEND_STRL("version"));
			/* [GENE_FIX:2026-08-23 P2-2] Half-written entry (no data) => miss;
			 * Z_TRY_ADDREF_P(NULL) would dereference NULL. */
			if (!bootstrapped && cacheData && cacheVersion && checkVersion(cacheVersion, &cur_version, mode)) {
				Z_TRY_ADDREF_P(cacheData);
				add_next_index_zval(return_value, cacheData);
				zval_ptr_dtor(&data_keys[i]);
				continue;
			}
		}
		zval cur_data, data_new;
		GENE_G(cache_fill_calls)++;
		gene_cache_call(&objs[i], &args_arr[i], &cur_data);
		if (EG(exception)) {
			zval_ptr_dtor(&cur_data);
			gene_cache_dtor_span(data_keys, i, count);
			zval_ptr_dtor(&apcu_result);
			zval_ptr_dtor(&cur_version);
			zval_ptr_dtor(&version_keys);
			efree(data_keys);
			efree(objs);
			efree(args_arr);
			RETURN_NULL();
		}
		gene_cache_build_version_payload(&data_new, &cur_data, &cur_version);
		zval ret;
		gene_apcu_store(&data_keys[i], &data_new, ttl, &ret);
		zval_ptr_dtor(&ret);
		zval_ptr_dtor(&data_new);
		add_next_index_zval(return_value, &cur_data);
		zval_ptr_dtor(&data_keys[i]);
	}
	zval_ptr_dtor(&apcu_result);
	zval_ptr_dtor(&cur_version);
	zval_ptr_dtor(&version_keys);
	efree(data_keys);
	efree(objs);
	efree(args_arr);
}
/* }}} */

/*
 * {{{ public gene_cache::processCachedVersionBatch($items, $versionField, $ttl, $mode)
 */
PHP_METHOD(gene_cache, processCachedVersionBatch)
{
	zval *self = getThis(), *config = NULL, *hook = NULL, *hookName = NULL, *sign = NULL, *versionSign = NULL;
	zval *items = NULL, *versionField = NULL, *ttl = NULL, *mode = NULL, *hash_mode_zv = NULL;
	zend_long hash_mode = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "zz|zz", &items, &versionField, &ttl, &mode) == FAILURE) {
		return;
	}
	if (!items || Z_TYPE_P(items) != IS_ARRAY || zend_hash_num_elements(Z_ARRVAL_P(items)) == 0) {
		array_init(return_value);
		return;
	}
	config = OBJ_PROP(Z_OBJ_P(self), gene_cache_offset_config);
	if (!config || Z_TYPE_P(config) != IS_ARRAY) {
		RETURN_NULL();
	}
	hookName = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hook"));
	sign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("sign"));
	versionSign = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("versionSign"));
	hash_mode_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("hash_mode"));
	if (hash_mode_zv && Z_TYPE_P(hash_mode_zv) == IS_LONG) {
		hash_mode = Z_LVAL_P(hash_mode_zv);
	}
	if (!hookName || !sign || !versionSign) {
		RETURN_NULL();
	}
	hook = gene_di_get(Z_STR_P(hookName));
	if (!hook) {
		RETURN_NULL();
	}

	uint32_t count = zend_hash_num_elements(Z_ARRVAL_P(items));
	zval *data_keys, *objs, *args_arr;
	zval version_keys, *item;
	uint32_t i = 0;

	data_keys = safe_emalloc(count, sizeof(zval), 0);
	objs = safe_emalloc(count, sizeof(zval), 0);
	args_arr = safe_emalloc(count, sizeof(zval), 0);

	ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(items), item) {
		zval *obj_val, *args_val;
		if (Z_TYPE_P(item) != IS_ARRAY
			|| !(obj_val = zend_hash_index_find(Z_ARRVAL_P(item), 0))
			|| !(args_val = zend_hash_index_find(Z_ARRVAL_P(item), 1))) {
			ZVAL_NULL(&data_keys[i]);
			ZVAL_NULL(&objs[i]);
			ZVAL_NULL(&args_arr[i]);
			i++;
			continue;
		}
		ZVAL_COPY_VALUE(&objs[i], obj_val);
		ZVAL_COPY_VALUE(&args_arr[i], args_val);
		gene_cache_key(sign, 0, obj_val, args_val, ttl, &data_keys[i], (int)hash_mode);
  if (EG(exception)) {
   gene_cache_dtor_span(data_keys, 0, i);
   /* No aggregate allocated yet. */
   efree(data_keys); efree(objs); efree(args_arr);
   RETURN_THROWS();
  }
		i++;
	} ZEND_HASH_FOREACH_END();

	gene_cache_get_version_arr(versionSign, versionField, &version_keys, NULL, (int)hash_mode);
	zval cur_version;
	bool bootstrapped = gene_cache_fetch_versions(hook, &version_keys, 0, &cur_version);
 if (Z_TYPE(cur_version) == IS_ARRAY && zend_hash_num_elements(Z_ARRVAL(cur_version)) != zend_hash_num_elements(Z_ARRVAL(version_keys))) {
  zval_ptr_dtor(&cur_version);
  ZVAL_NULL(&cur_version);
 }
	if (EG(exception)) {
		zval_ptr_dtor(&cur_version);
		zval_ptr_dtor(&version_keys);
		gene_cache_dtor_span(data_keys, 0, count);
		efree(data_keys);
		efree(objs);
		efree(args_arr);
		RETURN_NULL();
	}

	array_init_size(return_value, count);
	for (i = 0; i < count; i++) {
		if (Z_TYPE(data_keys[i]) == IS_NULL) {
			add_next_index_null(return_value);
			continue;
		}
		zval cached_local;
		zval *cached_val = NULL;
		if (gene_business_memory_get_copy(Z_STRVAL(data_keys[i]), Z_STRLEN(data_keys[i]), &cached_local)) {
			cached_val = &cached_local;
		}
		if (cached_val && Z_TYPE_P(cached_val) == IS_ARRAY) {
			zval *cacheData = zend_hash_str_find(Z_ARRVAL_P(cached_val), ZEND_STRL("data"));
			zval *cacheVersion = zend_hash_str_find(Z_ARRVAL_P(cached_val), ZEND_STRL("version"));
			/* [GENE_FIX:2026-08-23 P2-2] Half-written entry (no data) => miss. */
			if (!bootstrapped && cacheData && cacheVersion && checkVersion(cacheVersion, &cur_version, mode)) {
				zval local_val;
				/* [GENE_FIX:2026-08-23 UAF-2] cached_local is request-owned or
				 * borrowed-immutable; see processCachedVersion. */
				ZVAL_COPY(&local_val, cacheData);
				add_next_index_zval(return_value, &local_val);
				zval_ptr_dtor(&cached_local);
				zval_ptr_dtor(&data_keys[i]);
				continue;
			}
		}
		if (cached_val) {
			zval_ptr_dtor(&cached_local);
		}
		zval cur_data, data_new;
		GENE_G(cache_fill_calls)++;
		gene_cache_call(&objs[i], &args_arr[i], &cur_data);
		if (EG(exception)) {
			zval_ptr_dtor(&cur_data);
			gene_cache_dtor_span(data_keys, i, count);
			zval_ptr_dtor(&cur_version);
			zval_ptr_dtor(&version_keys);
			efree(data_keys);
			efree(objs);
			efree(args_arr);
			RETURN_NULL();
		}
		gene_cache_build_version_payload(&data_new, &cur_data, &cur_version);
		GENE_CACHE_LAYER_MEMORY_WRITE_ENTER();
		gene_memory_cache_set(Z_STRVAL(data_keys[i]), Z_STRLEN(data_keys[i]), &data_new, cache_seconds(ttl));
		GENE_CACHE_LAYER_MEMORY_WRITE_LEAVE();
		zval_ptr_dtor(&data_new);
		add_next_index_zval(return_value, &cur_data);
		zval_ptr_dtor(&data_keys[i]);
	}
	zval_ptr_dtor(&cur_version);
	zval_ptr_dtor(&version_keys);
	efree(data_keys);
	efree(objs);
	efree(args_arr);
}
/* }}} */


/*
 * {{{ gene_cache_methods
 */
const zend_function_entry gene_cache_methods[] = {
		PHP_ME(gene_cache, cached, gene_cache_cached_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_cache, localCached, gene_cache_locaclCached_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_cache, unsetCached, gene_cache_unsetcached_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_cache, unsetLocalCached, gene_cache_unsetlocalcached_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_cache, cachedVersion, gene_cache_cachedversion_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_cache, localCachedVersion, gene_cache_localcachedversion_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_cache, getVersion, gene_cache_getversion_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_cache, updateVersion, gene_cache_updateversion_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_cache, processCached, gene_cache_processcached_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_cache, unsetProcessCached, gene_cache_unsetprocesscached_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_cache, processCachedVersion, gene_cache_processcachedversion_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_cache, cachedBatch, gene_cache_batch_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_cache, localCachedBatch, gene_cache_batch_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_cache, processCachedBatch, gene_cache_batch_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_cache, cachedVersionBatch, gene_cache_versionbatch_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_cache, localCachedVersionBatch, gene_cache_versionbatch_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_cache, processCachedVersionBatch, gene_cache_versionbatch_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_cache, __construct, gene_cache_construct_arginfo, ZEND_ACC_PUBLIC)
		{NULL, NULL, NULL}
};
/* }}} */


/*
 * {{{ GENE_MINIT_FUNCTION
 */
GENE_MINIT_FUNCTION(cache)
{
    zend_class_entry gene_cache;
    GENE_INIT_CLASS_ENTRY(gene_cache, "Gene_Cache_Cache", "Gene\\Cache\\Cache", gene_cache_methods);
    gene_cache_ce = zend_register_internal_class(&gene_cache);
#if PHP_VERSION_ID >= 80200
    gene_cache_ce->ce_flags |= ZEND_ACC_ALLOW_DYNAMIC_PROPERTIES;
#endif

    zend_declare_property_null(gene_cache_ce, ZEND_STRL(GENE_CACHE_CONFIG), ZEND_ACC_PUBLIC);

    {
        zend_property_info *pi = zend_hash_str_find_ptr(
            &gene_cache_ce->properties_info,
            GENE_CACHE_CONFIG, sizeof(GENE_CACHE_CONFIG) - 1);
        gene_cache_offset_config = pi->offset;
    }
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
