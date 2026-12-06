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
 #include "Zend/zend_API.h"
 #include "zend_exceptions.h"
#ifdef PHP_WIN32
#include <process.h>
#else
#include <unistd.h>
#endif
  
 #include "../gene.h"
 #include "../factory/factory.h"
 #include "../config/configs.h"
 #include "../cache/memory.h"
 #include "../exception/exception.h"
 #include "../db/pool.h"
 #include "../db/pdo.h"
  
 zend_class_entry *gene_pool_ce;

 /* [GENE_PERF:2026-04-26 P4] C-layer named pool cache.
 * Maps pool name (zend_string) -> zend_object* (borrowed reference).
 * Avoids the Pool::getInstance() PHP call (static property + array hash
 * lookup + zend_call_known_function) on every DB query. Lifetime is tied
 * to the static instances registry: inserted in Pool::create, cleared in
 * Pool::closeAll. Refcount is owned by the static `instances` array.
 *
 * [GENE_FIX:2026-08-07] Allocated via pemalloc (persistent) rather than
 * emalloc. The previous request-scope allocation was only cleared by
 * closeAll() and MSHUTDOWN, never at RSHUTDOWN and never reset to NULL ��
 * so on a multi-request SAPI with ext-swoole loaded but not in Server
 * mode (runtime_type < 2 does not gate the pool constructor), a second
 * request would dereference a HashTable already reclaimed by the request
 * heap. A process-lifetime table must live on the persistent heap.
 *
 * [GENE_FIX:2026-08-08] A persistent table alone is not enough: the cached
 * zend_object* and the zend_string key are both request-lifetime. On a
 * multi-request SAPI the table would survive with entries pointing at
 * objects the request shutdown already destroyed, turning a stale read into
 * a use-after-free on the next getInstance(). The cache is therefore only
 * populated under runtime_type >= 2 (Swoole Server), where the worker has no
 * per-request teardown and the pool object genuinely outlives the request.
 * Elsewhere the table is never created and getInstance() falls through to the
 * static `instances` property. The key is copied onto the persistent heap so
 * it cannot outlive its allocator either. */
static HashTable *gene_pool_named_cache = NULL;

 static inline zend_object *gene_pool_named_cache_get(zend_string *name) {
     if (!gene_pool_named_cache) return NULL;
     return (zend_object *)zend_hash_find_ptr(gene_pool_named_cache, name);
 }

 static inline void gene_pool_named_cache_put(zend_string *name, zend_object *obj) {
     zend_string *pkey;
     if (GENE_G(runtime_type) < 2) return;
     if (!gene_pool_named_cache) {
         PALLOC_HASHTABLE(gene_pool_named_cache);
         zend_hash_init(gene_pool_named_cache, 8, NULL, NULL, 1);
     }
     pkey = zend_string_init(ZSTR_VAL(name), ZSTR_LEN(name), 1);
     zend_hash_update_ptr(gene_pool_named_cache, pkey, obj);
     zend_string_release(pkey);
 }

 static inline void gene_pool_named_cache_clear(void) {
     if (gene_pool_named_cache) {
         zend_hash_destroy(gene_pool_named_cache);
         pefree(gene_pool_named_cache, 1);
         gene_pool_named_cache = NULL;
     }
 }

 /* Forward declarations */
 static void pool_stop_timer(zval *self);
 static bool pool_in_coroutine(void);
 static void pool_start_idle_recycler(zval *self);

/* [GENE_PERF:2026-09-21 V3-3.6] C-layer idle stack. The Swoole Channel stays
 * as the wakeup pipe only: get() pops the packed `idle` array with zero PHP
 * calls, and put() pushes onto it unless a coroutine is actually blocked in
 * Channel::pop() (tracked by `waiters`). Entries are [conn zval] in `idle`
 * with the parallel packed IS_LONG `idle_ts` carrying lastUsed. */
typedef struct _gene_pool_object {
	zval *idle;
	zend_long *idle_ts;
	zend_long idle_n;
	zend_long idle_cap;
	zend_long waiters;
	zend_object std;
} gene_pool_object;

static zend_object_handlers gene_pool_handlers;

static zend_always_inline gene_pool_object *gene_pool_from_obj(zend_object *obj) {
	return (gene_pool_object *)((char *)obj - offsetof(gene_pool_object, std));
}
#define GENE_POOL_OBJ(zv) gene_pool_from_obj(Z_OBJ_P(zv))

static zend_object *gene_pool_create_object(zend_class_entry *ce) {
	gene_pool_object *o = (gene_pool_object *)ecalloc(1,
		sizeof(gene_pool_object) + zend_object_properties_size(ce));
	zend_object_std_init(&o->std, ce);
	object_properties_init(&o->std, ce);
	o->std.handlers = &gene_pool_handlers;
	return &o->std;
}

static void pool_idle_clear(gene_pool_object *o) {
	while (o->idle_n > 0) {
		zval_ptr_dtor(&o->idle[--o->idle_n]);
	}
	o->waiters = 0;
}

static void gene_pool_free_object(zend_object *object) {
	gene_pool_object *o = gene_pool_from_obj(object);
	pool_idle_clear(o);
	if (o->idle) efree(o->idle);
	if (o->idle_ts) efree(o->idle_ts);
	zend_object_std_dtor(object);
}

static HashTable *gene_pool_get_gc(zend_object *object, zval **table, int *n) {
	gene_pool_object *o = gene_pool_from_obj(object);
	*table = o->idle;
	*n = (int)o->idle_n;
	return zend_std_get_properties(object);
}

static zend_always_inline zend_long pool_idle_count(gene_pool_object *o) {
	return o->idle_n;
}

static void pool_idle_push(gene_pool_object *o, zval *conn, zend_long ts) {
	if (o->idle_n == o->idle_cap) {
		zend_long new_cap = o->idle_cap ? o->idle_cap * 2 : 8;
		o->idle = (zval *)erealloc(o->idle, (size_t)new_cap * sizeof(zval));
		o->idle_ts = (zend_long *)erealloc(o->idle_ts, (size_t)new_cap * sizeof(zend_long));
		o->idle_cap = new_cap;
	}
	ZVAL_COPY(&o->idle[o->idle_n], conn);
	o->idle_ts[o->idle_n++] = ts;
}

static bool pool_idle_pop(gene_pool_object *o, zval *conn_out, zend_long *ts_out) {
	if (o->idle_n == 0) return 0;
	o->idle_n--;
	ZVAL_COPY_VALUE(conn_out, &o->idle[o->idle_n]);
	ZVAL_UNDEF(&o->idle[o->idle_n]);
	*ts_out = o->idle_ts[o->idle_n];
	return 1;
}

/* Remove the entry at `pos` (0 = oldest/bottom), shifting newer entries down. */
static bool pool_idle_take_at(gene_pool_object *o, zend_long pos, zval *conn_out, zend_long *ts_out) {
	if (pos < 0 || pos >= o->idle_n) return 0;
	ZVAL_COPY_VALUE(conn_out, &o->idle[pos]);
	*ts_out = o->idle_ts[pos];
	o->idle_n--;
	if (pos < o->idle_n) {
		memmove(&o->idle[pos], &o->idle[pos + 1], (size_t)(o->idle_n - pos) * sizeof(zval));
		memmove(&o->idle_ts[pos], &o->idle_ts[pos + 1], (size_t)(o->idle_n - pos) * sizeof(zend_long));
	}
	ZVAL_UNDEF(&o->idle[o->idle_n]);
	return 1;
}

/* Insert at `pos` (clamped to the current depth), keeping borrow-side LIFO order above it. */
static void pool_idle_insert_at(gene_pool_object *o, zend_long pos, zval *conn, zend_long ts) {
	pool_idle_push(o, conn, ts);
	if (pos < 0) pos = 0;
	if (pos < o->idle_n - 1) {
		zval tmp;
		ZVAL_COPY_VALUE(&tmp, &o->idle[o->idle_n - 1]);
		memmove(&o->idle[pos + 1], &o->idle[pos], (size_t)(o->idle_n - 1 - pos) * sizeof(zval));
		memmove(&o->idle_ts[pos + 1], &o->idle_ts[pos], (size_t)(o->idle_n - 1 - pos) * sizeof(zend_long));
		ZVAL_COPY_VALUE(&o->idle[pos], &tmp);
		o->idle_ts[pos] = ts;
	}
}

/* ====================== Timer management ====================== */

static bool pool_in_coroutine(void)
{
    /* If not in Swoole mode, definitely not in a coroutine. */
    if (GENE_G(runtime_type) < 2) return 0;
    /* [GENE_FIX:2026-07-03] Use gene_get_coroutine_id() (dlsym C-API fast path)
     * instead of zend_hash_str_find_ptr(..., "getCid"). PHP class function_table
     * keys are stored lower-case ("getcid"); the previous "getCid" lookup always
     * failed -> pool_in_coroutine() always returned 0 in Swoole mode, breaking
     * coroutine-aware connection borrow/return. Aligns with rpool_in_coroutine()
     * (src/cache/redis_pool.c) and reuses the P1 dlsym fast path (~300ns->~5ns). */
    return gene_get_coroutine_id() >= 0;
}

static void pool_stop_timer(zval *self)
{
    zval *timer_id_zv = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_TIMER_ID), 1, NULL);
    zend_long timer_id = (timer_id_zv && Z_TYPE_P(timer_id_zv) == IS_LONG) ? Z_LVAL_P(timer_id_zv) : 0;

    if (timer_id != 0) {
        /* [GENE_PERF:2026-04-27] Cache Swoole\Timer + ::clear once per process. */
        static zend_function *fn_clear = NULL;
        static zend_class_entry *timer_ce_cached = NULL;
        if (UNEXPECTED(!fn_clear)) {
            /* [GENE_FIX:2026-05-25] gene_lookup_class_str keeps the lookup path
             * free of zend_string_init_interned(...,1). */
            timer_ce_cached = gene_lookup_class_str(ZEND_STRL("Swoole\\Timer"));
            if (timer_ce_cached) {
                fn_clear = zend_hash_str_find_ptr(&timer_ce_cached->function_table, ZEND_STRL("clear"));
            }
        }
        if (fn_clear) {
            zval params[1], ret;
            ZVAL_LONG(&params[0], timer_id);
            ZVAL_UNDEF(&ret);
            zend_call_known_function(fn_clear, NULL, timer_ce_cached, &ret, 1, params, NULL);
            if (!Z_ISUNDEF(ret)) zval_ptr_dtor(&ret);
        }
        zend_update_property_long(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_TIMER_ID), 0);
    }
}

 /* [GENE_FIX:2026-04-27] Register Swoole\Timer::tick to call recycleIdle()
 * periodically. Without this, dead PDO connections accumulate in the channel
 * (put/get skip the liveness check by design), idle connections above min are
 * never reaped, and the min floor is not refilled after overflow auto-shrink.
 * Mirrors rpool_start_idle_recycler in cache/redis_pool.c. */
static void pool_start_idle_recycler(zval *self)
{
    if (GENE_G(runtime_type) < 2) return; /* Swoole-only */

    zval *idle_zv = zend_read_property(gene_pool_ce, gene_strip_obj(self),
        ZEND_STRL(GENE_POOL_PROPERTY_IDLE_TIME), 1, NULL);
    zend_long idle_timeout = (idle_zv && Z_TYPE_P(idle_zv) == IS_LONG) ? Z_LVAL_P(idle_zv) : 60;
    if (idle_timeout <= 0) return;

    zend_long interval_ms = idle_timeout * 500; /* fire at half the idle timeout */
    if (interval_ms < 1000) interval_ms = 1000;

    /* Resolve Swoole\Timer::tick once per process. */
    static zend_function *fn_tick = NULL;
    static zend_class_entry *timer_ce_cached = NULL;
    if (UNEXPECTED(!fn_tick)) {
        /* [GENE_FIX:2026-05-25] gene_lookup_class_str keeps the lookup path
         * free of zend_string_init_interned(...,1). */
        timer_ce_cached = gene_lookup_class_str(ZEND_STRL("Swoole\\Timer"));
        if (!timer_ce_cached) return;
        fn_tick = zend_hash_str_find_ptr(&timer_ce_cached->function_table, ZEND_STRL("tick"));
        if (!fn_tick) return;
    }

    /* Build callback [$self, 'recycleIdle']. */
    zval callback, params[2], timer_ret;
    array_init_size(&callback, 2);
    Z_TRY_ADDREF_P(self);
    add_next_index_zval(&callback, self);
    add_next_index_string(&callback, "recycleIdle");

    ZVAL_LONG(&params[0], interval_ms);
    ZVAL_COPY_VALUE(&params[1], &callback);
    ZVAL_UNDEF(&timer_ret);

    zend_call_known_function(fn_tick, NULL, timer_ce_cached, &timer_ret, 2, params, NULL);

    zval_ptr_dtor(&callback);
    if (Z_TYPE(timer_ret) == IS_LONG) {
        zend_update_property_long(gene_pool_ce, gene_strip_obj(self),
            ZEND_STRL(GENE_POOL_PROPERTY_TIMER_ID), Z_LVAL(timer_ret));
    }
    if (!Z_ISUNDEF(timer_ret)) zval_ptr_dtor(&timer_ret);
}

 /* [GENE_PERF:2026-04-26] Cached zend_function pointers �� avoid per-call hash
  * lookups in the hot DB borrow/return path. Internal classes never reload
  * within a process, so a one-shot lazy cache is safe. */
 static zend_function *fn_pool_getinstance = NULL;
 static zend_function *fn_pool_get = NULL;
 static zend_function *fn_pool_put = NULL;
 static zend_function *fn_pool_remove = NULL;

 static inline zend_function *pool_method(zend_function **slot, const char *name, size_t len) {
     if (UNEXPECTED(!*slot)) {
         *slot = zend_hash_str_find_ptr(&gene_pool_ce->function_table, name, len);
     }
     return *slot;
 }

 #define POOL_OBJ_METHOD_CACHED(obj_zv, slot, mname) \
     ((UNEXPECTED(!(slot))) \
         ? ((slot) = zend_hash_str_find_ptr(&Z_OBJCE_P(obj_zv)->function_table, ZEND_STRL(mname))) \
         : (slot))
  
 /* {{{ ARG_INFO */
 ZEND_BEGIN_ARG_INFO_EX(gene_pool_void_arginfo, 0, 0, 0)
 ZEND_END_ARG_INFO()

 /* Swoole\Timer::tick invokes the callback as recycleIdle($timerId). */
 ZEND_BEGIN_ARG_INFO_EX(gene_pool_recycle_idle_arginfo, 0, 0, 0)
     ZEND_ARG_INFO(0, timerId)
 ZEND_END_ARG_INFO()
  
 ZEND_BEGIN_ARG_INFO_EX(gene_pool_construct_arginfo, 0, 0, 1)
     ZEND_ARG_INFO(0, config)
 ZEND_END_ARG_INFO()
  
 ZEND_BEGIN_ARG_INFO_EX(gene_pool_create_arginfo, 0, 0, 2)
     ZEND_ARG_INFO(0, name)
     ZEND_ARG_INFO(0, configKey)
     ZEND_ARG_INFO(0, options)
 ZEND_END_ARG_INFO()
  
 ZEND_BEGIN_ARG_INFO_EX(gene_pool_get_instance_arginfo, 0, 0, 1)
     ZEND_ARG_INFO(0, name)
 ZEND_END_ARG_INFO()
  
 ZEND_BEGIN_ARG_INFO_EX(gene_pool_put_arginfo, 0, 0, 1)
     ZEND_ARG_INFO(0, pdo)
 ZEND_END_ARG_INFO()
 /* }}} */
  
 /* ====================== Internal helper functions ====================== */
  
 /* [GENE_OPT:2026-04-27] Normalize the user-supplied config array once at
  * __construct time. The hot path (pool_create_connection) is invoked on every
  * burst-traffic connection birth; pre-baking username/password into IS_STRING
  * and folding the forced PDO attributes (ATTR_ERRMODE, ATTR_EMULATE_PREPARES,
  * ATTR_PERSISTENT) into the options array eliminates per-call:
  *   - array_init + ZVAL_DUP (deep copy of options)
  *   - 2~3 add_index_long/bool calls
  *   - ZVAL_STRING("") allocations for missing user/pass
  * The normalized options array is then ref-bumped (ZVAL_COPY) per connection. */
 static void pool_normalize_config(zval *config) {
     if (!config || Z_TYPE_P(config) != IS_ARRAY) {
         return;
     }
     /* COW-separate so we never mutate the caller's PHP-visible array. */
     SEPARATE_ARRAY(config);
     HashTable *ht = Z_ARRVAL_P(config);

     zval *user = zend_hash_str_find(ht, ZEND_STRL("username"));
     if (!user || Z_TYPE_P(user) != IS_STRING) {
         zval z;
         ZVAL_EMPTY_STRING(&z);
         zend_hash_str_update(ht, ZEND_STRL("username"), &z);
     }

     zval *pass = zend_hash_str_find(ht, ZEND_STRL("password"));
     if (!pass || Z_TYPE_P(pass) != IS_STRING) {
         zval z;
         ZVAL_EMPTY_STRING(&z);
         zend_hash_str_update(ht, ZEND_STRL("password"), &z);
     }

     zval *options = zend_hash_str_find(ht, ZEND_STRL("options"));
     if (!options || Z_TYPE_P(options) != IS_ARRAY) {
         zval z;
         array_init(&z);
         add_index_long(&z, 3, 2);   /* ATTR_ERRMODE = ERRMODE_EXCEPTION */
         add_index_long(&z, 20, 0);  /* ATTR_EMULATE_PREPARES = false */
         if (GENE_G(runtime_type) >= 2) {
             add_index_bool(&z, 12, 0); /* ATTR_PERSISTENT = false in Swoole */
         }
         zend_hash_str_update(ht, ZEND_STRL("options"), &z);
     } else {
         SEPARATE_ARRAY(options);
         add_index_long(options, 3, 2);
         add_index_long(options, 20, 0);
         if (GENE_G(runtime_type) >= 2) {
             add_index_bool(options, 12, 0);
         }
     }
 }

 static void pool_create_connection(zval *self, zval *retval) {
     zval *config = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_CONFIG), 1, NULL);

     ZVAL_NULL(retval);

     if (!config || Z_TYPE_P(config) != IS_ARRAY) {
         return;
     }

     HashTable *ht = Z_ARRVAL_P(config);
     zval *dsn     = zend_hash_str_find(ht, ZEND_STRL("dsn"));
     zval *user    = zend_hash_str_find(ht, ZEND_STRL("username"));
     zval *pass    = zend_hash_str_find(ht, ZEND_STRL("password"));
     zval *options = zend_hash_str_find(ht, ZEND_STRL("options"));

     if (!dsn || Z_TYPE_P(dsn) != IS_STRING ||
         !user || Z_TYPE_P(user) != IS_STRING ||
         !pass || Z_TYPE_P(pass) != IS_STRING ||
         !options || Z_TYPE_P(options) != IS_ARRAY) {
         /* Config was not normalized (defensive fallback for direct property writes). */
         return;
     }

    /* [GENE_FIX:2026-05-24] gene_lookup_class_str avoids the unsafe
     * static zend_string* + zend_string_init_interned(...,1) pattern that
     * dangles across requests under opcache.file_cache_only=1. */
    zend_class_entry *pdo_ce = gene_lookup_class_str(ZEND_STRL("PDO"));
     if (!pdo_ce) {
         return;
     }

     zval pdo_object, construct_ret, params[4];
     object_init_ex(&pdo_object, pdo_ce);

     ZVAL_COPY(&params[0], dsn);
     ZVAL_COPY(&params[1], user);
     ZVAL_COPY(&params[2], pass);
     ZVAL_COPY(&params[3], options);
     ZVAL_UNDEF(&construct_ret);
     if (EXPECTED(pdo_ce->constructor)) {
         zend_call_known_function(pdo_ce->constructor, Z_OBJ(pdo_object), pdo_ce, &construct_ret, 4, params, NULL);
     }
     zval_ptr_dtor(&params[0]);
     zval_ptr_dtor(&params[1]);
     zval_ptr_dtor(&params[2]);
     zval_ptr_dtor(&params[3]);
     if (!Z_ISUNDEF(construct_ret)) {
         zval_ptr_dtor(&construct_ret);
     }

     if (EG(exception)) {
         /* [GENE_FIX:2026-08-25] Swallowing the PDOException silently turns
          * every misconfiguration (bad dsn, wrong credentials, a bogus PDO
          * option) into an indistinguishable get() === null. Log the reason
          * before clearing, rate-limited to one line per second so a backend
          * outage under load cannot flood error_log. gene_log_diag keeps the
          * userland error handler detached �� see the SW-LOG note there. */
         static time_t last_diag = 0;
         time_t now = time(NULL);
         zend_string *reason = NULL;
         if (now != last_diag) {
             zend_object *ex = EG(exception);
             zval rv, *msg = zend_read_property(ex->ce, ex, ZEND_STRL("message"), 1, &rv);
             if (msg && Z_TYPE_P(msg) == IS_STRING) {
                 reason = zend_string_copy(Z_STR_P(msg));
             }
             last_diag = now;
         }
         zend_clear_exception();
         if (reason) {
             gene_log_diag(E_WARNING, "Gene\\Pool: connection creation failed: %s", ZSTR_VAL(reason));
             zend_string_release(reason);
         }
         zval_ptr_dtor(&pdo_object);
         return;
     }

     ZVAL_COPY_VALUE(retval, &pdo_object);
 }
  
 static bool pool_is_alive(zval *pdo) {
     zval retval;
     /* [GENE_PERF:2026-05-04 #12] Cache the resolved getattribute zend_function*
      * keyed by class entry. PDO subclasses are stable across worker lifetime,
      * so a tiny single-slot cache eliminates the per-call function_table
      * lookup in the recycler hot path. */
     static zend_class_entry *cached_ce = NULL;
     static zend_function    *cached_fn = NULL;
     zend_class_entry *ce = Z_OBJCE_P(pdo);
     zend_function    *fn;
     if (EXPECTED(ce == cached_ce)) {
         fn = cached_fn;
     } else {
         fn = zend_hash_str_find_ptr(&ce->function_table, ZEND_STRL("getattribute"));
         cached_ce = ce;
         cached_fn = fn;
     }
     zval params[1];
     /* PDO::ATTR_SERVER_INFO = 6 */
     ZVAL_LONG(&params[0], 6);
     ZVAL_UNDEF(&retval);
     if (EXPECTED(fn)) {
         zend_call_known_function(fn, Z_OBJ_P(pdo), Z_OBJCE_P(pdo), &retval, 1, params, NULL);
     }
  
     if (EG(exception)) {
         zend_clear_exception();
         if (!Z_ISUNDEF(retval)) {
             zval_ptr_dtor(&retval);
         }
         return 0;
     }
     if (!Z_ISUNDEF(retval)) {
         zval_ptr_dtor(&retval);
     }
     return 1;
 }
  
 static bool pool_channel_push(zval *channel, zval *pdo) {
     zval retval, item;
     bool success;
     static zend_function *fn_push = NULL;
     zend_function *fn;
 
     array_init_size(&item, 2);
     Z_TRY_ADDREF_P(pdo);
     add_index_zval(&item, 0, pdo);
     add_index_long(&item, 1, (zend_long)time(NULL));
 
     fn = POOL_OBJ_METHOD_CACHED(channel, fn_push, "push");
     ZVAL_FALSE(&retval);
     if (EXPECTED(fn)) {
         zval params[1];
         ZVAL_COPY_VALUE(&params[0], &item);
         zend_call_known_function(fn, Z_OBJ_P(channel), Z_OBJCE_P(channel), &retval, 1, params, NULL);
     }
     success = (Z_TYPE(retval) == IS_TRUE);
     if (!Z_ISUNDEF(retval)) {
         zval_ptr_dtor(&retval);
     }
     zval_ptr_dtor(&item);
     return success;
 }
  
 static bool pool_channel_pop(zval *channel, double timeout, zval *result) {
     static zend_function *fn_pop = NULL;
     zend_function *fn = POOL_OBJ_METHOD_CACHED(channel, fn_pop, "pop");
     if (!fn) {
         ZVAL_NULL(result);
         return 0;
     }
     zval retval, params[1];
     ZVAL_DOUBLE(&params[0], timeout);
     ZVAL_UNDEF(&retval);
     zend_call_known_function(fn, Z_OBJ_P(channel), Z_OBJCE_P(channel), &retval, 1, params, NULL);
  
     if (Z_TYPE(retval) == IS_FALSE || Z_TYPE(retval) == IS_NULL) {
         zval_ptr_dtor(&retval);
         ZVAL_NULL(result);
         return 0;
     }
     ZVAL_COPY_VALUE(result, &retval);
     return 1;
 }
  
 static bool pool_channel_is_empty(zval *channel) {
     static zend_function *fn_isempty = NULL;
     zend_function *fn = POOL_OBJ_METHOD_CACHED(channel, fn_isempty, "isempty");
     if (!fn) return true;
     zval retval;
     ZVAL_UNDEF(&retval);
     zend_call_known_function(fn, Z_OBJ_P(channel), Z_OBJCE_P(channel), &retval, 0, NULL, NULL);
     bool empty = (Z_TYPE(retval) == IS_TRUE);
     zval_ptr_dtor(&retval);
     return empty;
 }
  

  

  
 /* [GENE_PERF:2026-04-26] Caller passes pre-cached zend_function* (one-shot lookup)
  * �� avoids strlen(method) + hash lookup on every atomic op. Internal classes never reload
  * within a process, so a one-shot lazy cache is safe. */
 static void pool_atomic_call_fn(zval *atomic, zend_function *fn, zend_long arg, zval *retval) {
     zval params[1], ret_local;
     if (!retval) retval = &ret_local;
     ZVAL_UNDEF(retval);
     if (EXPECTED(fn)) {
         /* Swoole\Atomic::get() is 0-arg (Swoole 6 uses ZEND_PARSE_PARAMETERS_NONE).
          * Passing a dummy long is an arginfo/zpp mismatch �� Fatal in rshutdown. */
         if (fn->common.num_args == 0) {
             zend_call_known_function(fn, Z_OBJ_P(atomic), Z_OBJCE_P(atomic), retval, 0, NULL, NULL);
         } else {
             ZVAL_LONG(&params[0], arg);
             zend_call_known_function(fn, Z_OBJ_P(atomic), Z_OBJCE_P(atomic), retval, 1, params, NULL);
         }
     }
     if (retval == &ret_local) {
         if (!Z_ISUNDEF(ret_local)) zval_ptr_dtor(&ret_local);
     }
 }

 #define POOL_ATOMIC_CALL(atomic, MNAME, arg, retval) do {                                  \
     static zend_function *_pa_fn = NULL;                                                    \
     if (UNEXPECTED(!_pa_fn)) {                                                              \
         _pa_fn = zend_hash_str_find_ptr(&Z_OBJCE_P(atomic)->function_table, ZEND_STRL(MNAME)); \
     }                                                                                       \
     pool_atomic_call_fn((atomic), _pa_fn, (arg), (retval));                                  \
 } while (0)
 
 static void pool_decrement_count(zval *self) {
     zval *atomic = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_COUNT), 1, NULL);
     if (atomic && Z_TYPE_P(atomic) == IS_OBJECT) {
         POOL_ATOMIC_CALL(atomic, "sub", 1, NULL);
     }
 }

 /* [GENE_PERF:2026-04-26 P2] Unchecked decrement �� caller already knows it
  * just incremented the counter (rollback path), so the floor check + extra
  * atomic get() is redundant. Saves one zend_call_known_function per query. */
 static inline void pool_decrement_count_unchecked(zval *self) {
     zval *atomic = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_COUNT), 1, NULL);
     if (atomic && Z_TYPE_P(atomic) == IS_OBJECT) {
         POOL_ATOMIC_CALL(atomic, "sub", 1, NULL);
     }
 }

 static zend_long pool_get_count(zval *self) {
     zval *atomic = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_COUNT), 1, NULL);
     if (atomic && Z_TYPE_P(atomic) == IS_OBJECT) {
         zval ret;
         ZVAL_UNDEF(&ret);
         POOL_ATOMIC_CALL(atomic, "get", 0, &ret);
         zend_long val = (Z_TYPE(ret) == IS_LONG) ? Z_LVAL(ret) : 0;
         if (!Z_ISUNDEF(ret)) zval_ptr_dtor(&ret);
         return val;
     }
     return 0;
 }
  
 static zend_long pool_get_max(zval *self) {
     zval *max_zv = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_MAX), 1, NULL);
     return (max_zv && Z_TYPE_P(max_zv) == IS_LONG) ? Z_LVAL_P(max_zv) : 10;
 }
  
 static zend_long pool_get_min(zval *self) {
     zval *min_zv = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_MIN), 1, NULL);
     return (min_zv && Z_TYPE_P(min_zv) == IS_LONG) ? Z_LVAL_P(min_zv) : 1;
 }
  
 static zend_long pool_get_idle_time(zval *self) {
     zval *idle_zv = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_IDLE_TIME), 1, NULL);
     return (idle_zv && Z_TYPE_P(idle_zv) == IS_LONG) ? Z_LVAL_P(idle_zv) : 60;
 }

 static bool pool_is_closed(zval *self) {
     zval *closed = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_CLOSED), 1, NULL);
     return (closed && Z_TYPE_P(closed) == IS_TRUE);
 }

 static zend_long pool_current_pid(void) {
#ifdef PHP_WIN32
     return (zend_long)_getpid();
#else
     return (zend_long)getpid();
#endif
 }

 static bool pool_pid_valid(zval *self) {
     zval *creator = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_CREATOR_PID), 1, NULL);
     zend_long current = pool_current_pid();
     if (creator && Z_TYPE_P(creator) == IS_LONG && Z_LVAL_P(creator) == current) return true;
     GENE_G(db_pool_pid_mismatch)++;
     php_error_docref(NULL, E_WARNING,
         "Gene\\Pool cannot be used across fork boundaries (creator PID=%ld, current PID=%ld); create pools inside WorkerStart",
         (long)((creator && Z_TYPE_P(creator) == IS_LONG) ? Z_LVAL_P(creator) : 0), (long)current);
     return false;
 }
  
 static double pool_get_wait_timeout(zval *self) {
     zval *wt = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_WAIT_TIME), 1, NULL);
     if (wt && Z_TYPE_P(wt) == IS_DOUBLE) return Z_DVAL_P(wt);
     if (wt && Z_TYPE_P(wt) == IS_LONG) return (double)Z_LVAL_P(wt);
     return 3.0;
 }

/* maxOverflow < 0 keeps the legacy unbounded overflow; >= 0 caps extra
 * connections created after waitTimeout at max + maxOverflow. */
static zend_long pool_get_max_overflow(zval *self) {
    zval *v = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_MAX_OVERFLOW), 1, NULL);
    return (v && Z_TYPE_P(v) == IS_LONG) ? Z_LVAL_P(v) : -1;
}
  
static void pool_increment_count(zval *self) {
    zval *atomic = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_COUNT), 1, NULL);
    if (atomic && Z_TYPE_P(atomic) == IS_OBJECT) {
        POOL_ATOMIC_CALL(atomic, "add", 1, NULL);
    }
}

/* [GENE_AUDIT:2026-03-25] Atomic increment that returns the new value.
 * Swoole\Atomic::add() is atomic and returns the post-increment value,
 * enabling check-after-reserve pattern to reduce the TOCTOU race window
 * in pool::get(). Two coroutines may both call add(1), but only one will
 * see new_value <= max; the other rolls back with sub(1). */
static zend_long pool_increment_count_get(zval *self) {
    zval *atomic = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_COUNT), 1, NULL);
    if (atomic && Z_TYPE_P(atomic) == IS_OBJECT) {
        zval ret;
        ZVAL_UNDEF(&ret);
        POOL_ATOMIC_CALL(atomic, "add", 1, &ret);
        zend_long val = (Z_TYPE(ret) == IS_LONG) ? Z_LVAL(ret) : 0;
        if (!Z_ISUNDEF(ret)) zval_ptr_dtor(&ret);
        return val;
    }
    return 0;
}
 
 static void pool_set_count(zval *self, zend_long val) {
     zval *atomic = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_COUNT), 1, NULL);
     if (atomic && Z_TYPE_P(atomic) == IS_OBJECT) {
         POOL_ATOMIC_CALL(atomic, "set", val, NULL);
     }
 }
 
  static void pool_fill(zval *self) {
     zend_long min = pool_get_min(self);
     zend_long i;
     zval *channel = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_CHANNEL), 1, NULL);

     /* Swoole classes absent: get() bails on the null channel anyway, so do
      * not eagerly open connections that can never be borrowed. */
     if (!channel || Z_TYPE_P(channel) != IS_OBJECT) return;
 
     for (i = 0; i < min; i++) {
         zval conn;
         pool_create_connection(self, &conn);
         if (Z_TYPE(conn) == IS_OBJECT) {
             pool_idle_push(GENE_POOL_OBJ(self), &conn, (zend_long)time(NULL));
             pool_increment_count(self);
             zval_ptr_dtor(&conn);
         } else {
             break;
         }
     }
 }
 static void pool_recycle_idle(zval *self) {
     if (!pool_pid_valid(self)) return;
     zend_long now, idle_timeout, size, i;
     zend_long last_used;
     zval conn;
     gene_pool_object *po;
  
     if (pool_is_closed(self)) {
         pool_stop_timer(self);
         return;
     }
 
     po = GENE_POOL_OBJ(self);
     now = (zend_long)time(NULL);
     size = pool_idle_count(po);
     /* [GENE_PERF:2026-04-26] Cache min and idle_timeout outside loop - they cannot change while we iterate. */
     zend_long min_cached = pool_get_min(self);
     idle_timeout = pool_get_idle_time(self);
     /* [GENE_PERF:2026-05-04] Cache current count once and track drops locally
      * to avoid re-reading the atomic via zend_read_property + Atomic::get() on
      * every loop iteration. Liveness checks may yield to another coroutine, so count_cached is
      * refreshed from the authoritative Atomic immediately after each check. */
     zend_long count_cached = pool_get_count(self);
 
     /* Pop-check-push one at a time to avoid draining the idle stack.
      * This prevents starving concurrent get() callers. */
     /* [GENE_FIX:2026-12-02] Scan oldest-first with a bottom cursor: survivors are
      * re-inserted at the cursor (below the borrow-side LIFO top) and the cursor
      * advances, so each idle connection is visited at most once per tick instead
      * of re-checking the stack top `size` times. Borrowers popping below the
      * cursor during a yielding liveness check simply clamp it. */
     zend_long cursor = 0;
     for (i = 0; i < size; i++) {
         if (cursor > po->idle_n) cursor = po->idle_n;
         if (!pool_idle_take_at(po, cursor, &conn, &last_used)) {
             break;
         }
         if (pool_is_closed(self)) {
             zval_ptr_dtor(&conn);
             return;
         }
         if (last_used == 0) {
             last_used = now;
         }
 
         if (count_cached > min_cached && (now - last_used) > idle_timeout) {
             /* Discard idle connection */
             pool_decrement_count(self);
             count_cached--;
             zval_ptr_dtor(&conn);
             continue;
         }
 
         /* Connection is still needed - check alive and push back immediately */
         if (Z_TYPE(conn) == IS_OBJECT) {
             bool alive = pool_is_alive(&conn);
             count_cached = pool_get_count(self);
             if (pool_is_closed(self)) {
                 zval_ptr_dtor(&conn);
                 return;
             }
             if (alive) {
                 if (cursor > po->idle_n) cursor = po->idle_n;
                 pool_idle_insert_at(po, cursor, &conn, last_used);
                 cursor++;
             } else {
                 pool_decrement_count(self);
                 count_cached--;
             }
         }
         zval_ptr_dtor(&conn);
     }
 
     /* Refill to minimum. The C-layer idle stack has no channel capacity cap,
      * so the refill bound is the configured max. */
     while (!pool_is_closed(self) && count_cached < min_cached && pool_idle_count(po) < pool_get_max(self)) {
         zval new_conn;
         pool_create_connection(self, &new_conn);
         if (pool_is_closed(self)) {
             if (Z_TYPE(new_conn) == IS_OBJECT) zval_ptr_dtor(&new_conn);
             return;
         }
         if (Z_TYPE(new_conn) == IS_OBJECT) {
             pool_idle_push(po, &new_conn, (zend_long)time(NULL));
             pool_increment_count(self);
             count_cached++;
             zval_ptr_dtor(&new_conn);
         } else {
             break;
         }
     }
 }

PHP_METHOD(gene_pool, get)
{
    zval *self = getThis();
    zval *channel;

    if (!pool_pid_valid(self)) {
        RETURN_NULL();
    }
    zend_long retries = 0;
    zend_long max_retries;

    if (pool_is_closed(self)) {
        RETURN_NULL();
    }

    channel = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_CHANNEL), 1, NULL);
    if (!channel || Z_TYPE_P(channel) != IS_OBJECT) {
        RETURN_NULL();
    }

    max_retries = pool_get_max(self) + 2;

    while (retries < max_retries) {
        /* 1. Try to pop from the idle queue only when it is non-empty. No
         * coroutine yield occurs between isEmpty() and pop(), so another
         * borrower cannot consume the item in that interval. */
        {
            zval conn;
            zend_long last_used;
            if (pool_idle_pop(GENE_POOL_OBJ(self), &conn, &last_used)) {
                if (pool_is_closed(self)) {
                    zval_ptr_dtor(&conn);
                    RETURN_NULL();
                }
                if (Z_TYPE(conn) == IS_OBJECT) {
                    /* Skip liveness check - dead connections are handled
                     * by the caller (catch - remove - re-get) and by
                     * the periodic recycleIdle() timer. */
                    RETVAL_ZVAL(&conn, 0, 0);
                    return;
                }
                zval_ptr_dtor(&conn);
                retries++;
                continue;
            }
            GENE_G(db_pool_idle_miss)++;
        }
        /* 2. Below max: atomically increment THEN check the new value.
         *    Swoole\Atomic::add(1) returns the post-increment value atomically,
         *    so two coroutines cannot both see count<=max for the same slot. */
        {
            zend_long new_count;
            if (pool_is_closed(self)) {
                RETURN_NULL();
            }
            new_count = pool_increment_count_get(self);
            if (pool_is_closed(self)) {
                pool_decrement_count_unchecked(self);
                RETURN_NULL();
            }
            if (new_count <= pool_get_max(self)) {
                zval conn;
                pool_create_connection(self, &conn);
                if (pool_is_closed(self)) {
                    if (Z_TYPE(conn) == IS_OBJECT) zval_ptr_dtor(&conn);
                    zval *live_channel = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_CHANNEL), 1, NULL);
                    if (live_channel && Z_TYPE_P(live_channel) == IS_OBJECT) pool_decrement_count_unchecked(self);
                    RETURN_NULL();
                }
                if (Z_TYPE(conn) == IS_OBJECT) {
                    RETURN_ZVAL(&conn, 0, 0);
                }
                pool_decrement_count_unchecked(self);
                retries++;
                continue;
            }
            pool_decrement_count_unchecked(self);
        }

        /* 3. At max, wait for return */
        {
            zval item;
            gene_pool_object *po = GENE_POOL_OBJ(self);
            bool got_item = 0;
            po->waiters++;
            zend_try {
                got_item = pool_channel_pop(channel, pool_get_wait_timeout(self), &item);
            } zend_catch {
                /* close() resets waiters to 0 while we are parked, so the
                 * paired decrement must not underflow into negatives. */
                if (po->waiters > 0) po->waiters--;
                zend_bailout();
            } zend_end_try();
            if (po->waiters > 0) po->waiters--;
            if (got_item) {
                if (pool_is_closed(self)) {
                    zval_ptr_dtor(&item);
                    RETURN_NULL();
                }
                if (Z_TYPE(item) == IS_ARRAY) {
                    /* [GENE_PERF:2026-04-26] packed indexed array: idx 0 = conn */
                    zval *conn = zend_hash_index_find(Z_ARRVAL(item), 0);
                    if (conn && Z_TYPE_P(conn) == IS_OBJECT) {
                        RETVAL_ZVAL(conn, 1, 0);
                        zval_ptr_dtor(&item);
                        return;
                    }
                }
                zval_ptr_dtor(&item);
                retries++;
                continue;
            }
            if (pool_is_closed(self)) {
                RETURN_NULL();
            }
            /* Timeout �� create an overflow connection to prevent caller exception.
             * The overflow is tracked by currentCount (exceeds max).
             * When returned via put(), excess connections are auto-discarded
             * to shrink the pool back to max.
             * [GENE_FEATURE:2026-08-06 F1-7] Count pool acquisition timeouts
             * (exported as db_pool_get_timeout in Gene\Monitor::stats). */
            GENE_G(db_pool_get_timeout)++;
            if (pool_is_closed(self)) {
                RETURN_NULL();
            }
            {
                zend_long overflow_cap = pool_get_max_overflow(self);
                zend_long reserved = pool_increment_count_get(self);
                if (pool_is_closed(self)) {
                    pool_decrement_count_unchecked(self);
                    RETURN_NULL();
                }
                zend_long cap_max = pool_get_max(self);
                /* reserved - max avoids signed overflow of max + maxOverflow. */
                if (overflow_cap >= 0 && reserved > cap_max && reserved - cap_max > overflow_cap) {
                    pool_decrement_count_unchecked(self);
                    php_error_docref(NULL, E_WARNING,
                        "Gene\\Pool: pool exhausted (max=%ld, maxOverflow=%ld), overflow rejected",
                        (long)pool_get_max(self), (long)overflow_cap);
                    RETURN_NULL();
                }
            }
            {
                zval overflow_conn;
                pool_create_connection(self, &overflow_conn);
                if (pool_is_closed(self)) {
                    zval *live_channel = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_CHANNEL), 1, NULL);
                    if (Z_TYPE(overflow_conn) == IS_OBJECT) zval_ptr_dtor(&overflow_conn);
                    if (live_channel && Z_TYPE_P(live_channel) == IS_OBJECT) pool_decrement_count_unchecked(self);
                    RETURN_NULL();
                }
                if (Z_TYPE(overflow_conn) == IS_OBJECT) {
                    php_error_docref(NULL, E_NOTICE,
                        "Gene\\Pool: pool exhausted (max=%ld, current=%ld), created overflow connection",
                        (long)pool_get_max(self), (long)pool_get_count(self));
                    RETURN_ZVAL(&overflow_conn, 0, 0);
                }
                /* Overflow creation also failed �� roll back */
                pool_decrement_count(self);
            }
            RETURN_NULL();
        }
    }

    RETURN_NULL();
}
/* }}} */

/*
 * {{{ public Gene\Pool::put(PDO $pdo): void
 */
 PHP_METHOD(gene_pool, put)
 {
     zval *pdo = NULL, *self = getThis();
     zval *channel;
  
     if (zend_parse_parameters(ZEND_NUM_ARGS(), "o", &pdo) == FAILURE) {
         return;
     }
  
     if (!pool_pid_valid(self)) {
         return;
     }

     if (pool_is_closed(self)) {
         /* [GENE_FIX:2026-09-21] A connection handed back while close() is
          * still draining must release its slot. Returning without the
          * decrement left currentCount pinned at max, so close()'s phase-2
          * loop burned the whole waitTimeout budget and stats() kept
          * reporting the connection as in-use. The live-channel guard keeps
          * a put() that lands *after* close() finished (channel nulled,
          * count force-reset to 0) from driving the counter negative. */
         zval *live_channel = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_CHANNEL), 1, NULL);
         if (live_channel && Z_TYPE_P(live_channel) == IS_OBJECT) {
             pool_decrement_count(self);
         }
         return;
     }
  
     channel = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_CHANNEL), 1, NULL);
     if (!channel || Z_TYPE_P(channel) != IS_OBJECT) {
         pool_decrement_count(self);
         return;
     }
  
     /* Skip liveness check �� dead connections are caught by recycleIdle().
     * Avoiding PDO::getAttribute() saves one network RT per put(). */

    /* Auto-shrink overflow with the decrement symmetric to the successful
     * reservation/overflow increment. Pool objects are PID-bound, so no
     * inherited worker can mutate this counter. */
    if (pool_get_count(self) > pool_get_max(self)) {
        pool_decrement_count(self);
        return;
    }
        {
        gene_pool_object *po = GENE_POOL_OBJ(self);
        if (po->waiters > 0) {
            /* A coroutine is blocked in Channel::pop() - hand the connection
             * over through the channel so it wakes immediately. */
            bool pushed = pool_channel_push(channel, pdo);
            if (pool_is_closed(self)) return;
            if (!pushed) {
                po->waiters = 0;
                pool_idle_push(po, pdo, (zend_long)time(NULL));
            }
        } else {
            pool_idle_push(po, pdo, (zend_long)time(NULL));
        }
    }
 }
 /* }}} */
 
 /*
  * {{{ public Gene\Pool::remove(): void
  */
 PHP_METHOD(gene_pool, remove)
 {
     zval *self = getThis();
     if (!pool_pid_valid(self)) return;
     if (pool_is_closed(self)) {
         /* Same accounting rule as put(): release the slot while close() is
          * draining, but stay a no-op once the channel has been nulled. */
         zval *live_channel = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_CHANNEL), 1, NULL);
         if (live_channel && Z_TYPE_P(live_channel) == IS_OBJECT) {
             pool_decrement_count(self);
         }
         return;
     }
     pool_decrement_count(self);
 }
 /* }}} */
 /*
  * {{{ public Gene\Pool::close(): void
  */
 PHP_METHOD(gene_pool, close)
 {
     zval *self = getThis();

     if (!pool_pid_valid(self)) return;
     GENE_POOL_OBJ(self)->waiters = 0;
 
     /* Mark as closed and stop timer (idempotent �� safe to call multiple times).
      * closeAll() marks pools closed before calling close(), so we must NOT
      * bail out early when already closed; the channel still needs draining. */
     if (!pool_is_closed(self)) {
         zend_update_property_bool(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_CLOSED), 1);
         pool_stop_timer(self);
     }
 
     /* Channel operations (pop/push/isEmpty/close) require Swoole coroutine
      * context.  When called from workerStop (no coroutine), skip the drain
      * and just force-reset.  The channel and its PDO objects will be freed
      * when the pool object is destroyed at worker shutdown. */
     zval *channel = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_CHANNEL), 1, NULL);
     if (channel && Z_TYPE_P(channel) == IS_OBJECT) {
         if (pool_in_coroutine()) {
             /* Two-phase drain:
              * Phase 1: drain immediately available idle connections.
              * Phase 2: briefly wait for in-flight connections being returned
              *          by concurrent coroutines (up to waitTimeout total).
              * After drain, close the channel and force-reset count. */
 
             /* Phase 1: drain idle connections (non-blocking)
              * [GENE_NOTE:2026-04-27] Channel::pop(<=0) blocks forever; 1ms grace. */
                         /* Phase 1a: drain the C-layer idle stack. */
            {
                zval conn;
                zend_long ts;
                gene_pool_object *po = GENE_POOL_OBJ(self);
                while (pool_idle_pop(po, &conn, &ts)) {
                    pool_decrement_count(self);
                    zval_ptr_dtor(&conn);
                }
            }
            /* Phase 1b: drain any stragglers pushed to the channel for woken waiters. */
            while (!pool_channel_is_empty(channel)) {
                zval item;
                if (!pool_channel_pop(channel, 0.001, &item)) {
                    break;
                }
                pool_decrement_count(self);
                zval_ptr_dtor(&item);
            }
 
             /* Phase 2: if connections are still in-use, wait briefly for returns. */
             if (pool_get_count(self) > 0) {
                 double wait = pool_get_wait_timeout(self);
                 if (wait > 3.0) wait = 3.0;
                 if (wait < 0.1) wait = 0.1;
                 zend_long rounds = 0;
                 zend_long max_rounds = (zend_long)(wait / 0.05);
                 if (max_rounds < 1) max_rounds = 1;
 
                 while (pool_get_count(self) > 0 && rounds < max_rounds) {
                     zval item;
                     if (pool_channel_pop(channel, 0.05, &item)) {
                         pool_decrement_count(self);
                         zval_ptr_dtor(&item);
                     } else {
                         rounds++;
                     }
                 }
             }
 
             /* Close channel �� wakes any remaining blocked coroutines with false */
             static zend_function *fn_ch_close = NULL;
             zend_function *close_fn = POOL_OBJ_METHOD_CACHED(channel, fn_ch_close, "close");
             zval close_ret;
             ZVAL_UNDEF(&close_ret);
             if (EXPECTED(close_fn)) {
                 zend_call_known_function(close_fn, Z_OBJ_P(channel), Z_OBJCE_P(channel), &close_ret, 0, NULL, NULL);
             }
             if (!Z_ISUNDEF(close_ret)) {
                 zval_ptr_dtor(&close_ret);
             }
         }
         /* else: not in coroutine �� channel will be freed with the pool object */
 
         /* Force-reset count: any remaining in-use connections will see
          * closed=true when returned via put() and self-discard. */
         pool_set_count(self, 0);
 
         /* [GENE_FIX:2026-04-26] Null the channel property NOW so its refcount
          * drops to 0 and any remaining PDO objects inside it are released within
          * the worker's lifetime, not at process exit. Critical when close() is
          * called from non-coroutine workerStop where channel drain was skipped. */
         zend_update_property_null(gene_pool_ce, gene_strip_obj(self),
             ZEND_STRL(GENE_POOL_PROPERTY_CHANNEL));
     }
 }
 /* }}} */
  
 /*
  * {{{ public Gene\Pool::recycleIdle(): void (called by timer)
  */
 PHP_METHOD(gene_pool, recycleIdle)
 {
     zend_long timer_id = 0;
     ZEND_PARSE_PARAMETERS_START(0, 1)
         Z_PARAM_OPTIONAL
         Z_PARAM_LONG(timer_id)
     ZEND_PARSE_PARAMETERS_END();
     (void)timer_id;
     pool_recycle_idle(getThis());
 }
 /* }}} */

 /*
  * {{{ public Gene\Pool::healthCheck(): array
  * [GENE_FEATURE:2026-08-06 F1-4] Lightweight liveness probe over idle
  * connections. Reuses the recycleIdle pop-check-push traversal (1ms pop
  * grace, packed [conn, lastUsed] items) but without idle-timeout eviction
  * or min refill: alive connections are pushed straight back, dead ones are
  * dropped and the count decremented. Returns ['alive'=>n, 'dead'=>n].
  * Requires coroutine context in Swoole mode (channel pop/push). */
 PHP_METHOD(gene_pool, healthCheck)
{
    zval *self = getThis();
    zend_long size, i, alive = 0, dead = 0;
    gene_pool_object *po;
    zval *channel;

    if (!pool_pid_valid(self) || pool_is_closed(self)) {
        RETURN_FALSE;
    }

    /* Non-Swoole contract: no channel => degrade to false. */
    channel = zend_read_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_CHANNEL), 1, NULL);
    if (!channel || Z_TYPE_P(channel) != IS_OBJECT) {
        RETURN_FALSE;
    }

    po = GENE_POOL_OBJ(self);
    size = pool_idle_count(po);
    zend_long cursor = 0;
    for (i = 0; i < size; i++) {
        zval conn;
        zend_long ts;
        if (cursor > po->idle_n) cursor = po->idle_n;
        if (!pool_idle_take_at(po, cursor, &conn, &ts)) {
            break;
        }
        if (Z_TYPE(conn) == IS_OBJECT && pool_is_alive(&conn)) {
            alive++;
            if (cursor > po->idle_n) cursor = po->idle_n;
            pool_idle_insert_at(po, cursor, &conn, ts);
            cursor++;
        } else {
            dead++;
            pool_decrement_count(self);
        }
        zval_ptr_dtor(&conn);
    }

    array_init(return_value);
    add_assoc_long_ex(return_value, ZEND_STRL("alive"), alive);
    add_assoc_long_ex(return_value, ZEND_STRL("dead"), dead);
}
/* }}} */
  
 /*
  * {{{ public static Gene\Pool::closeAll(): void
  */
 PHP_METHOD(gene_pool, closeAll)
 {
     zval *instances = zend_read_static_property(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_INSTANCES), 1);
     if (instances && Z_TYPE_P(instances) == IS_ARRAY) {
         zval *pool;
 
         /* Phase 1: mark ALL pools as closed and stop timers first.
          * This prevents new get() borrows during the shutdown sequence,
          * avoiding a race where pool A's close() yields (during channel drain)
          * and a coroutine borrows from pool B before B is closed. */
         ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(instances), pool) {
             if (Z_TYPE_P(pool) == IS_OBJECT && pool_pid_valid(pool) && !pool_is_closed(pool)) {
                 zend_update_property_bool(gene_pool_ce, gene_strip_obj(pool),
                     ZEND_STRL(GENE_POOL_PROPERTY_CLOSED), 1);
                 pool_stop_timer(pool);
             }
         } ZEND_HASH_FOREACH_END();

         /* Phase 2: drain and close all pools (already marked closed).
          *
          * [GENE_PERF:2026-05-04 #15] Snapshot the pool refs into a local zval
          * array before the second pass, then iterate the snapshot. This is
          * immune to HashTable rehash / insertion during the close() yield
          * window (Channel::pop with non-zero timeout) �� concurrent
          * Pool::create() calls cannot invalidate the snapshot. The snapshot
          * holds Z_TRY_ADDREF'd references so the pool objects survive even
          * if they are removed from the static instances registry mid-flight. */
         uint32_t n = zend_hash_num_elements(Z_ARRVAL_P(instances));
         zval *snapshot = NULL;
         uint32_t snapshot_n = 0;
         if (n > 0) {
             snapshot = (zval *)safe_emalloc(n, sizeof(zval), 0);
             ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(instances), pool) {
                 if (Z_TYPE_P(pool) == IS_OBJECT) {
                     ZVAL_COPY(&snapshot[snapshot_n], pool);
                     snapshot_n++;
                 }
             } ZEND_HASH_FOREACH_END();
         }
         uint32_t k;
         for (k = 0; k < snapshot_n; k++) {
             zval close_ret;
             gene_factory_call(&snapshot[k], "close", sizeof("close") - 1, NULL, &close_ret);
             zval_ptr_dtor(&close_ret);
             zval_ptr_dtor(&snapshot[k]);
         }
         if (snapshot) efree(snapshot);
     }

     /* [GENE_PERF:2026-04-26 P4] Clear C-layer cache before dropping the
      * instances array (which owns refcounts on the pool objects). */
     gene_pool_named_cache_clear();

     /* Clear the static instances registry */
     zval empty_arr;
     array_init(&empty_arr);
     zend_update_static_property(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_INSTANCES), &empty_arr);
     zval_ptr_dtor(&empty_arr);
 }
 /* }}} */
 
 /*
  * {{{ public static Gene\Pool::stopTimers(): void
  *
  * Lightweight method that only clears pool idle-recycler timers without
  * draining channels.  Designed to be called from Swoole's onWorkerExit
  * callback so the event loop can exit cleanly.  closeAll() (which also
  * drains channels) should still be called from onWorkerStop afterwards.
  */
 PHP_METHOD(gene_pool, stopTimers)
 {
     zval *instances = zend_read_static_property(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_INSTANCES), 1);
     if (instances && Z_TYPE_P(instances) == IS_ARRAY) {
         zval *pool;
         ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(instances), pool) {
             if (Z_TYPE_P(pool) == IS_OBJECT && pool_pid_valid(pool)) {
                 pool_stop_timer(pool);
             }
         } ZEND_HASH_FOREACH_END();
     }
 }
 /* }}} */
 
 /*
  * {{{ public Gene\Pool::stats(): array
  */
 PHP_METHOD(gene_pool, stats)
 {
     zval *self = getThis();
     if (!pool_pid_valid(self)) RETURN_FALSE;
     zend_long count = pool_get_count(self);
    zend_long idle = pool_idle_count(GENE_POOL_OBJ(self));
  
     zend_long max = pool_get_max(self);
     zend_long overflow = (count > max) ? (count - max) : 0;
 
     array_init(return_value);
     add_assoc_long(return_value, "total", count);
     add_assoc_long(return_value, "idle", idle);
     add_assoc_long(return_value, "using", count - idle);
     add_assoc_long(return_value, "overflow", overflow);
     add_assoc_long(return_value, "min", pool_get_min(self));
     add_assoc_long(return_value, "max", max);
     add_assoc_bool(return_value, "closed", pool_is_closed(self));
 }
 /* }}} */
  
 /*
  * {{{ public Gene\Pool::__construct(array $config)
  */
 PHP_METHOD(gene_pool, __construct)
 {
     zval *config = NULL, *self = getThis();
     zval channel, atomic;

     if (zend_parse_parameters(ZEND_NUM_ARGS(), "a", &config) == FAILURE) {
         return;
     }

     /* Initialize properties from config options */
     zend_long min = 1, max = 64, idle_time = 60;
     double wait_time = 3.0;

     zval *opt_min = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("min"));
     if (opt_min && Z_TYPE_P(opt_min) == IS_LONG) {
         min = Z_LVAL_P(opt_min);
     }

     zval *opt_max = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("max"));
     if (opt_max && Z_TYPE_P(opt_max) == IS_LONG) {
         max = Z_LVAL_P(opt_max);
     }

     zval *opt_idle = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("idleTimeout"));
     if (opt_idle && Z_TYPE_P(opt_idle) == IS_LONG) {
         idle_time = Z_LVAL_P(opt_idle);
     }

     zend_long max_overflow = -1;
     zval *opt_overflow = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("maxOverflow"));
     if (opt_overflow && Z_TYPE_P(opt_overflow) == IS_LONG) {
         max_overflow = Z_LVAL_P(opt_overflow);
     }

     zval *opt_wait = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("waitTimeout"));
     if (opt_wait) {
         if (Z_TYPE_P(opt_wait) == IS_DOUBLE) {
             wait_time = Z_DVAL_P(opt_wait);
         } else if (Z_TYPE_P(opt_wait) == IS_LONG) {
             wait_time = (double)Z_LVAL_P(opt_wait);
         }
     }

     /* [GENE_OPT:2026-04-27] Normalize once so pool_create_connection can avoid
      * per-connection ZVAL_DUP / array_init / add_index calls. Mutates `config`
      * in-place; the caller's PHP-level array is also normalized, but that is
      * harmless (only adds defaults). */
     pool_normalize_config(config);

     /* Store config */
     zend_update_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_CONFIG), config);

    /* Create Swoole\Coroutine\Channel for connection queue */
    /* [GENE_FIX:2026-05-24] gene_lookup_class_str avoids the unsafe
     * static zend_string* + zend_string_init_interned(...,1) pattern that
     * dangles across requests under opcache.file_cache_only=1. */
    zend_class_entry *channel_ce = gene_lookup_class_str(ZEND_STRL("Swoole\\Coroutine\\Channel"));
     if (channel_ce) {
         zval params[1], ctor_ret;
         ZVAL_LONG(&params[0], max);
         ZVAL_UNDEF(&ctor_ret);
         object_init_ex(&channel, channel_ce);
         zend_call_known_function(channel_ce->constructor, Z_OBJ(channel), channel_ce, &ctor_ret, 1, params, NULL);
         if (!Z_ISUNDEF(ctor_ret)) zval_ptr_dtor(&ctor_ret);
         zend_update_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_CHANNEL), &channel);
         zval_ptr_dtor(&channel);
     }

    /* Create Swoole\Atomic for connection count */
    /* [GENE_FIX:2026-05-24] gene_lookup_class_str avoids the unsafe
     * static zend_string* + zend_string_init_interned(...,1) pattern that
     * dangles across requests under opcache.file_cache_only=1. */
    zend_class_entry *atomic_ce = gene_lookup_class_str(ZEND_STRL("Swoole\\Atomic"));
     if (atomic_ce) {
         zval params[1], ctor_ret;
         ZVAL_LONG(&params[0], 0);
         ZVAL_UNDEF(&ctor_ret);
         object_init_ex(&atomic, atomic_ce);
         zend_call_known_function(atomic_ce->constructor, Z_OBJ(atomic), atomic_ce, &ctor_ret, 1, params, NULL);
         if (!Z_ISUNDEF(ctor_ret)) zval_ptr_dtor(&ctor_ret);
         zend_update_property(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_COUNT), &atomic);
         zval_ptr_dtor(&atomic);
     }

     /* Store numeric properties */
     zend_update_property_long(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_MIN), min);
     zend_update_property_long(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_MAX), max);
     zend_update_property_long(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_IDLE_TIME), idle_time);
     zend_update_property_double(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_WAIT_TIME), wait_time);
     zend_update_property_long(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_MAX_OVERFLOW), max_overflow);
     zend_update_property_long(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_TIMER_ID), 0);
     zend_update_property_bool(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_CLOSED), 0);
     zend_update_property_long(gene_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_POOL_PROPERTY_CREATOR_PID), pool_current_pid());

     /* Match RedisPool and the configured min contract for direct construction;
      * create() uses this same constructor and must not fill a second time. */
     pool_fill(self);

     /* [GENE_FIX:2026-04-27] Start the idle-recycler timer in Swoole mode so
      * dead/idle PDO connections are reaped periodically. No-op for FPM/CLI. */
     if (idle_time > 0) {
         pool_start_idle_recycler(self);
     }
 }
 /* }}} */

 /*
  * {{{ public Gene\Pool::__destruct()
  */
 PHP_METHOD(gene_pool, __destruct)
 {
     zval *self = getThis();
     if (!pool_is_closed(self)) {
         zval close_ret;
         gene_factory_call(self, "close", sizeof("close") - 1, NULL, &close_ret);
         zval_ptr_dtor(&close_ret);
     }
 }
 /* }}} */

 /*
  * {{{ public static Gene\Pool::create(string $name, string $configKey, array $options = []): self
  */
 PHP_METHOD(gene_pool, create)
 {
    zend_string *name = NULL, *configKey = NULL;
    zval *options = NULL;
    zval *instances, pool_config, *config_data;

    if (zend_parse_parameters(ZEND_NUM_ARGS(), "SS|a!", &name, &configKey, &options) == FAILURE) {
        return;
    }

    /* Build pool config from options */
    array_init(&pool_config);
    if (options && Z_TYPE_P(options) == IS_ARRAY) {
        zval *opt;
        if ((opt = zend_hash_str_find(Z_ARRVAL_P(options), ZEND_STRL("min"))) != NULL) {
            Z_TRY_ADDREF_P(opt);
            add_assoc_zval(&pool_config, "min", opt);
        }
        if ((opt = zend_hash_str_find(Z_ARRVAL_P(options), ZEND_STRL("max"))) != NULL) {
            Z_TRY_ADDREF_P(opt);
            add_assoc_zval(&pool_config, "max", opt);
        }
        if ((opt = zend_hash_str_find(Z_ARRVAL_P(options), ZEND_STRL("idleTimeout"))) != NULL) {
            Z_TRY_ADDREF_P(opt);
            add_assoc_zval(&pool_config, "idleTimeout", opt);
        }
        if ((opt = zend_hash_str_find(Z_ARRVAL_P(options), ZEND_STRL("waitTimeout"))) != NULL) {
            Z_TRY_ADDREF_P(opt);
            add_assoc_zval(&pool_config, "waitTimeout", opt);
        }
        if ((opt = zend_hash_str_find(Z_ARRVAL_P(options), ZEND_STRL("maxOverflow"))) != NULL) {
            Z_TRY_ADDREF_P(opt);
            add_assoc_zval(&pool_config, "maxOverflow", opt);
        }
    }

    /* Read DB config from persistent cache using configKey.
     * [GENE_FIX:2026-08-25] The config cache is keyed by
     * "<app_key|app_root>:config" with the config name as a nested path (see
     * Gene\Config::set -> gene_memory_set_by_router). The previous key
     * "<configKey>:config" never matched, so dsn/username/password were
     * silently dropped and every pooled connection failed to be created.
     * Mirror the Gene\Di / Gene\Cache\RedisPool lookup instead. */
    {
        char cache_key_buf[256];
        char *cache_key = cache_key_buf;
        int cache_key_heap = 0;
        const char *prefix = NULL;
        size_t prefix_len = 0, cache_key_len;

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
        if (prefix_len) memcpy(cache_key, prefix, prefix_len);
        memcpy(cache_key + prefix_len, GENE_CONFIG_CACHE, sizeof(GENE_CONFIG_CACHE));

        config_data = gene_memory_get_by_config(cache_key, cache_key_len, ZSTR_VAL(configKey));
        if (cache_key_heap) efree(cache_key);

        if (!config_data || Z_TYPE_P(config_data) != IS_ARRAY) {
            php_error_docref(NULL, E_WARNING,
                "config key '%s' not found in config cache",
                ZSTR_VAL(configKey));
        }
        if (config_data && Z_TYPE_P(config_data) == IS_ARRAY) {
            zval *params = zend_hash_str_find(Z_ARRVAL_P(config_data), ZEND_STRL("params"));
            if (params && Z_TYPE_P(params) == IS_ARRAY) {
                zval *first_param = zend_hash_index_find(Z_ARRVAL_P(params), 0);
                if (first_param && Z_TYPE_P(first_param) == IS_ARRAY) {
                    zval *dsn = zend_hash_index_find(Z_ARRVAL_P(first_param), 0);
                    zval *username = zend_hash_index_find(Z_ARRVAL_P(first_param), 1);
                    zval *password = zend_hash_index_find(Z_ARRVAL_P(first_param), 2);
                    zval *db_options = zend_hash_index_find(Z_ARRVAL_P(first_param), 3);

                    /* Values live in the persistent cache: copy them into
                     * request-local zvals instead of sharing refcounts. */
                    if (dsn && Z_TYPE_P(dsn) == IS_STRING) {
                        add_assoc_stringl_ex(&pool_config, ZEND_STRL("dsn"),
                            Z_STRVAL_P(dsn), Z_STRLEN_P(dsn));
                    }
                    if (username && Z_TYPE_P(username) == IS_STRING) {
                        add_assoc_stringl_ex(&pool_config, ZEND_STRL("username"),
                            Z_STRVAL_P(username), Z_STRLEN_P(username));
                    }
                    if (password && Z_TYPE_P(password) == IS_STRING) {
                        add_assoc_stringl_ex(&pool_config, ZEND_STRL("password"),
                            Z_STRVAL_P(password), Z_STRLEN_P(password));
                    }
                    if (db_options && Z_TYPE_P(db_options) == IS_ARRAY) {
                        zval opts_local;
                        gene_memory_zval_local(&opts_local, db_options);
                        add_assoc_zval(&pool_config, "options", &opts_local);
                    }
                }
            }
        }
    }

    instances = zend_read_static_property(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_INSTANCES), 1);
    if (instances && Z_TYPE_P(instances) == IS_ARRAY) {
        zval *existing = zend_hash_find(Z_ARRVAL_P(instances), name);
        if (existing && Z_TYPE_P(existing) == IS_OBJECT && !pool_is_closed(existing)) {
            zval close_ret;
            gene_factory_call(existing, "close", sizeof("close") - 1, NULL, &close_ret);
            zval_ptr_dtor(&close_ret);
        }
    }

    object_init_ex(return_value, gene_pool_ce);
    {
        zval ctor_params[1], ctor_ret;
        ZVAL_COPY_VALUE(&ctor_params[0], &pool_config);
        ZVAL_UNDEF(&ctor_ret);
        zend_call_known_function(gene_pool_ce->constructor,
            Z_OBJ_P(return_value), gene_pool_ce, &ctor_ret,
            1, ctor_params, NULL);
        if (!Z_ISUNDEF(ctor_ret)) {
            zval_ptr_dtor(&ctor_ret);
        }
    }
    zval_ptr_dtor(&pool_config);

    /* Register in instances static property */
    instances = zend_read_static_property(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_INSTANCES), 1);
    if (!instances || Z_TYPE_P(instances) != IS_ARRAY) {
        zval new_instances;
        array_init(&new_instances);
        zend_update_static_property(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_INSTANCES), &new_instances);
        zval_ptr_dtor(&new_instances);
        instances = zend_read_static_property(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_INSTANCES), 1);
    }
    if (instances && Z_TYPE_P(instances) == IS_ARRAY) {
        Z_TRY_ADDREF_P(return_value);
        zend_hash_update(Z_ARRVAL_P(instances), name, return_value);
        /* [GENE_PERF:2026-04-26 P4] mirror into C-layer cache for fast lookups. */
        gene_pool_named_cache_put(name, Z_OBJ_P(return_value));
    }

 }
 /* }}} */

 /*
  * {{{ public static Gene\Pool::getInstance(string $name): ?self
  */
 PHP_METHOD(gene_pool, getInstance)
 {
    zend_string *name = NULL;
    zval *instances;

    if (zend_parse_parameters(ZEND_NUM_ARGS(), "S", &name) == FAILURE) {
        return;
    }

    /* [GENE_PERF:2026-04-26 P4] fast path �� C-layer cache hit returns the
     * borrowed object directly (one hash find, no PHP property read). */
    {
        zend_object *cached = gene_pool_named_cache_get(name);
        if (EXPECTED(cached)) {
            GC_ADDREF(cached);
            RETURN_OBJ(cached);
        }
    }

    instances = zend_read_static_property(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_INSTANCES), 1);
    if (instances && Z_TYPE_P(instances) == IS_ARRAY) {
        zval *pool = zend_hash_find(Z_ARRVAL_P(instances), name);
        if (pool && Z_TYPE_P(pool) == IS_OBJECT) {
            RETURN_ZVAL(pool, 1, 0);
        }
    }

    RETURN_NULL();
 }
 /* }}} */

 /* ====================== Shared DB pool helpers ====================== */
 
 bool gene_pool_get_pdo(zend_class_entry *db_ce, zval *self, zval *config,
     const char *pool_key, size_t pool_key_len,
     const char *pdo_key, size_t pdo_key_len)
 {
     zval *pool_name = NULL;
  
     if (config == NULL || Z_TYPE_P(config) != IS_ARRAY) {
         return 0;
     }
  
     pool_name = zend_hash_str_find(Z_ARRVAL_P(config), pool_key, pool_key_len);
     if (!pool_name || Z_TYPE_P(pool_name) != IS_STRING || GENE_G(runtime_type) < 2) {
         return 0;
     }
 
     zval pool_obj;
     ZVAL_UNDEF(&pool_obj);

     /* [GENE_PERF:2026-04-26 P4] Fast path: direct C-layer cache lookup
      * skips Pool::getInstance() entirely (no PHP frame, no static property
      * read, no zend_call_known_function). */
     {
         zend_object *cached = gene_pool_named_cache_get(Z_STR_P(pool_name));
         if (EXPECTED(cached)) {
             GC_ADDREF(cached);
             ZVAL_OBJ(&pool_obj, cached);
         } else {
             /* Slow path: call Pool::getInstance($name). */
             zend_function *fn_gi = pool_method(&fn_pool_getinstance, ZEND_STRL("getinstance"));
             if (UNEXPECTED(!fn_gi)) {
                 return 0;
             }
             zval gi_args[1];
             ZVAL_COPY(&gi_args[0], pool_name);
             zend_call_known_function(fn_gi, NULL, gene_pool_ce, &pool_obj, 1, gi_args, NULL);
             zval_ptr_dtor(&gi_args[0]);
         }
     }

     if (Z_TYPE(pool_obj) == IS_OBJECT) {
         zend_function *fn_get = pool_method(&fn_pool_get, ZEND_STRL("get"));
         zval pdo_obj;
         ZVAL_UNDEF(&pdo_obj);
         if (EXPECTED(fn_get)) {
             zend_call_known_function(fn_get, Z_OBJ(pool_obj), gene_pool_ce, &pdo_obj, 0, NULL, NULL);
         }
 
         if (Z_TYPE(pdo_obj) == IS_OBJECT) {
             zend_update_property(db_ce, gene_strip_obj(self), pool_key, pool_key_len, &pool_obj);
             zend_update_property(db_ce, gene_strip_obj(self), pdo_key, pdo_key_len, &pdo_obj);
             zval_ptr_dtor(&pdo_obj);
             zval_ptr_dtor(&pool_obj);
             return 1;
         }
         if (!Z_ISUNDEF(pdo_obj)) zval_ptr_dtor(&pdo_obj);
         /* [GENE_FIX:2026-12-06] A pending exception or an explicit
          * maxOverflow cap means the pool refused/failed the borrow: report
          * it as handled (with an exception) instead of letting the driver
          * fall back to an unpooled direct connection, which would bypass
          * the cap exactly when the upstream is overloaded. */
         if (EG(exception) || (!pool_is_closed(&pool_obj) && pool_get_max_overflow(&pool_obj) >= 0)) {
             if (!EG(exception)) {
                 zend_throw_exception_ex(NULL, 0,
                     "Gene\\Pool '%s': no connection available (maxOverflow cap reached), direct-connect fallback refused",
                     Z_STRVAL_P(pool_name));
             }
             zval_ptr_dtor(&pool_obj);
             return 1;
         }
     }
     zval_ptr_dtor(&pool_obj);
     return 0;
 }
  
 void gene_pool_return_pdo(zend_class_entry *db_ce, zval *self,
     const char *pool_key, size_t pool_key_len,
     const char *pdo_key, size_t pdo_key_len)
 {
     zval *pool = zend_read_property(db_ce, gene_strip_obj(self), pool_key, pool_key_len, 1, NULL);
     if (pool && Z_TYPE_P(pool) == IS_OBJECT) {
         zval *pdo = zend_read_property(db_ce, gene_strip_obj(self), pdo_key, pdo_key_len, 1, NULL);
         if (pdo && Z_TYPE_P(pdo) == IS_OBJECT) {
             zval pdo_copy;
             ZVAL_COPY(&pdo_copy, pdo);
             /* Null the property BEFORE put() to prevent re-use during
              * coroutine yield inside channel->push() */
             zend_update_property_null(db_ce, gene_strip_obj(self), pdo_key, pdo_key_len);

             /* [GENE_FIX:2026-08-19 P1-3/N3] Transaction hygiene at the pool
              * boundary �� same rule as gene_di_regs_tx_hygiene (plan 4.3'):
              * a pooled connection outlives the request/coroutine, so
              * returning it with an open transaction would hand the dirty
              * transaction and its row locks to the next borrower. This is
              * the single chokepoint for all 4 drivers x release()/free()/
              * __destruct. Implementation shared via gene_db_tx_hygiene(). */
             gene_db_tx_hygiene(&pdo_copy, "pooled connection returned");

             /* [GENE_PERF:2026-04-26] Direct call via cached fn ptr. */
             zend_function *fn_put = pool_method(&fn_pool_put, ZEND_STRL("put"));
             zval retval, args[1];
             ZVAL_COPY_VALUE(&args[0], &pdo_copy);
             ZVAL_UNDEF(&retval);
             if (EXPECTED(fn_put)) {
                 zend_call_known_function(fn_put, Z_OBJ_P(pool), gene_pool_ce, &retval, 1, args, NULL);
             }
             zval_ptr_dtor(&pdo_copy);
             if (!Z_ISUNDEF(retval)) zval_ptr_dtor(&retval);
         } else {
             zend_update_property_null(db_ce, gene_strip_obj(self), pdo_key, pdo_key_len);
         }
     }
 }
  
 void gene_pool_notify_remove(zend_class_entry *db_ce, zval *self,
     const char *pool_key, size_t pool_key_len)
 {
     zval *pool = zend_read_property(db_ce, gene_strip_obj(self), pool_key, pool_key_len, 1, NULL);
     if (pool && Z_TYPE_P(pool) == IS_OBJECT) {
         /* [GENE_PERF:2026-04-26] Direct call via cached fn ptr. */
         zend_function *fn_rm = pool_method(&fn_pool_remove, ZEND_STRL("remove"));
         zval retval;
         ZVAL_UNDEF(&retval);
         if (EXPECTED(fn_rm)) {
             zend_call_known_function(fn_rm, Z_OBJ_P(pool), gene_pool_ce, &retval, 0, NULL, NULL);
         }
         if (!Z_ISUNDEF(retval)) zval_ptr_dtor(&retval);
     }
 }
  
 /* ====================== Method table ====================== */

 PHP_METHOD(gene_pool, __clone) {}
  
 const zend_function_entry gene_pool_methods[] = {
     PHP_ME(gene_pool, __construct, gene_pool_construct_arginfo, ZEND_ACC_PUBLIC)
     PHP_ME(gene_pool, __clone, gene_pool_void_arginfo, ZEND_ACC_PRIVATE)
     PHP_ME(gene_pool, __destruct, gene_pool_void_arginfo, ZEND_ACC_PUBLIC)
     PHP_ME(gene_pool, create, gene_pool_create_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
     PHP_ME(gene_pool, getInstance, gene_pool_get_instance_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
     PHP_ME(gene_pool, get, gene_pool_void_arginfo, ZEND_ACC_PUBLIC)
     PHP_ME(gene_pool, put, gene_pool_put_arginfo, ZEND_ACC_PUBLIC)
     PHP_ME(gene_pool, remove, gene_pool_void_arginfo, ZEND_ACC_PUBLIC)
     PHP_ME(gene_pool, close, gene_pool_void_arginfo, ZEND_ACC_PUBLIC)
     PHP_ME(gene_pool, closeAll, gene_pool_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
     PHP_ME(gene_pool, stopTimers, gene_pool_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
     PHP_ME(gene_pool, recycleIdle, gene_pool_recycle_idle_arginfo, ZEND_ACC_PUBLIC)
     PHP_ME(gene_pool, healthCheck, gene_pool_void_arginfo, ZEND_ACC_PUBLIC)
     PHP_ME(gene_pool, stats, gene_pool_void_arginfo, ZEND_ACC_PUBLIC)
     {NULL, NULL, NULL}
 };
  
 /* ====================== MINIT ====================== */
  
 GENE_MINIT_FUNCTION(pool)
 {
     zend_class_entry gene_pool;
     GENE_INIT_CLASS_ENTRY(gene_pool, "Gene_Pool", "Gene\\Pool", gene_pool_methods);
     gene_pool_ce = zend_register_internal_class_ex(&gene_pool, NULL);
     gene_pool_ce->create_object = gene_pool_create_object;
    memcpy(&gene_pool_handlers, zend_get_std_object_handlers(), sizeof(zend_object_handlers));
    gene_pool_handlers.offset = offsetof(gene_pool_object, std);
    gene_pool_handlers.free_obj = gene_pool_free_object;
    gene_pool_handlers.get_gc = gene_pool_get_gc;
    gene_pool_handlers.clone_obj = NULL;
    gene_pool_ce->ce_flags |= ZEND_ACC_FINAL | ZEND_ACC_NOT_SERIALIZABLE;
 #if PHP_VERSION_ID >= 80200
     gene_pool_ce->ce_flags |= ZEND_ACC_ALLOW_DYNAMIC_PROPERTIES;
 #endif
  
     zend_declare_property_null(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_CHANNEL), ZEND_ACC_PROTECTED);
     zend_declare_property_null(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_CONFIG), ZEND_ACC_PROTECTED);
     zend_declare_property_long(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_MIN), 1, ZEND_ACC_PROTECTED);
     zend_declare_property_long(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_MAX), 64, ZEND_ACC_PROTECTED);
     zend_declare_property_long(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_IDLE_TIME), 60, ZEND_ACC_PROTECTED);
     zend_declare_property_double(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_WAIT_TIME), 3.0, ZEND_ACC_PROTECTED);
     zend_declare_property_long(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_MAX_OVERFLOW), -1, ZEND_ACC_PROTECTED);
     zend_declare_property_null(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_COUNT), ZEND_ACC_PROTECTED);
     zend_declare_property_long(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_TIMER_ID), 0, ZEND_ACC_PROTECTED);
     zend_declare_property_bool(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_CLOSED), 0, ZEND_ACC_PROTECTED);
     zend_declare_property_long(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_CREATOR_PID), 0, ZEND_ACC_PROTECTED);
  
     /* Static property: instances registry */
     zend_declare_property_null(gene_pool_ce, ZEND_STRL(GENE_POOL_PROPERTY_INSTANCES), ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
  
     return SUCCESS;
 }

/* [GENE_FIX:2026-04-27] Module-shutdown safety net for the C-layer named-pool
 * cache. Pool::closeAll() already clears it during normal worker shutdown, but
 * if the user forgets (or process aborts before then), the static HashTable
 * would leak at process exit (visible in valgrind). Internal pointers borrowed
 * from the static instances array �� no per-entry destruction needed. */
GENE_MSHUTDOWN_FUNCTION(pool)
{
    gene_pool_named_cache_clear();
    return SUCCESS;
}