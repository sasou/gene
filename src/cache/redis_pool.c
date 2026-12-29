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
#if PHP_VERSION_ID < 80400
#include "ext/standard/php_mt_rand.h"
#else
#include "ext/random/php_random.h"
#endif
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
#include "../cache/redis_pool.h"

zend_class_entry *gene_redis_pool_ce;

/* [GENE_PERF:2026-04-27] C-layer named pool cache.
 * Maps pool name (zend_string) -> zend_object* (borrowed reference).
 * Avoids the RedisPool::getInstance() PHP call (call_user_function + static
 * property read + array hash lookup) on every Redis command. Lifetime is tied
 * to the static instances registry: inserted in create(), cleared in closeAll()
 * and at MSHUTDOWN. Refcount is owned by the static instances array. */
/* [GENE_FIX:2026-08-07] Persistent heap, mirroring db/pool.c: this table
 * is process-lifetime (cleared only by closeAll()/MSHUTDOWN, never at
 * RSHUTDOWN and never reset to NULL), so an emalloc'd request-heap HT would
 * be left dangling across requests on a multi-request SAPI. See the
 * matching fix in db/pool.c.
 * [GENE_FIX:2026-08-08] Only populated under runtime_type >= 2, and the key
 * is copied onto the persistent heap �� a persistent table holding
 * request-lifetime objects/keys would hand out freed pointers on the next
 * request. Same rationale as db/pool.c. */
static HashTable *gene_redis_pool_named_cache = NULL;

static inline zend_object *gene_redis_pool_named_cache_get(zend_string *name) {
    if (!gene_redis_pool_named_cache) return NULL;
    return (zend_object *)zend_hash_find_ptr(gene_redis_pool_named_cache, name);
}

static inline void gene_redis_pool_named_cache_put(zend_string *name, zend_object *obj) {
    zend_string *pkey;
    if (GENE_G(runtime_type) < 2) return;
    if (!gene_redis_pool_named_cache) {
        PALLOC_HASHTABLE(gene_redis_pool_named_cache);
        zend_hash_init(gene_redis_pool_named_cache, 8, NULL, NULL, 1);
    }
    pkey = zend_string_init(ZSTR_VAL(name), ZSTR_LEN(name), 1);
    zend_hash_update_ptr(gene_redis_pool_named_cache, pkey, obj);
    zend_string_release(pkey);
}

static inline void gene_redis_pool_named_cache_clear(void) {
    if (gene_redis_pool_named_cache) {
        zend_hash_destroy(gene_redis_pool_named_cache);
        pefree(gene_redis_pool_named_cache, 1);
        gene_redis_pool_named_cache = NULL;
    }
}

/* [GENE_PERF:2026-04-27] Resolve a method on the dynamic class of obj_zv
 * once per process. Internal classes (Swoole\Coroutine\Channel, Swoole\Atomic,
 * Redis) never reload, so a one-shot lazy cache is safe. */
#define RPOOL_OBJ_METHOD_CACHED(obj_zv, slot, mname) \
    ((UNEXPECTED(!(slot))) \
        ? ((slot) = zend_hash_str_find_ptr(&Z_OBJCE_P(obj_zv)->function_table, ZEND_STRL(mname))) \
        : (slot))

/* Cached zend_function* for Gene\Cache\RedisPool methods, used by the
 * shared helpers (gene_redis_pool_get/return/notify_remove). */
static zend_function *fn_rpool_getinstance = NULL;
static zend_function *fn_rpool_get  = NULL;
static zend_function *fn_rpool_put  = NULL;
static zend_function *fn_rpool_remove = NULL;

static inline zend_function *rpool_method(zend_function **slot, const char *name, size_t len) {
    if (UNEXPECTED(!*slot)) {
        *slot = zend_hash_str_find_ptr(&gene_redis_pool_ce->function_table, name, len);
    }
    return *slot;
}

/* Forward declaration */
/* [GENE_PERF:2026-09-21 V3-3.6] C-layer idle stack, mirroring db/pool.c.
 * The Swoole Channel stays as the wakeup pipe only: get() pops the packed
 * `idle` array with zero PHP calls, and put() pushes onto it unless a
 * coroutine is blocked in Channel::pop() (tracked by `waiters`). Entries are
 * [conn zval] in `idle` with the parallel packed IS_LONG `idle_ts` carrying
 * lastUsed. */
typedef struct _gene_redis_pool_object {
	zval *idle;
	zend_long *idle_ts;
	zend_long idle_n;
	zend_long idle_cap;
	zend_long waiters;
	zend_object std;
} gene_redis_pool_object;

static zend_object_handlers gene_redis_pool_handlers;

static zend_always_inline gene_redis_pool_object *gene_rpool_from_obj(zend_object *obj) {
	return (gene_redis_pool_object *)((char *)obj - offsetof(gene_redis_pool_object, std));
}
#define GENE_RPOOL_OBJ(zv) gene_rpool_from_obj(Z_OBJ_P(zv))

static zend_object *gene_rpool_create_object(zend_class_entry *ce) {
	gene_redis_pool_object *o = (gene_redis_pool_object *)ecalloc(1,
		sizeof(gene_redis_pool_object) + zend_object_properties_size(ce));
	zend_object_std_init(&o->std, ce);
	object_properties_init(&o->std, ce);
	o->std.handlers = &gene_redis_pool_handlers;
	return &o->std;
}

static void rpool_idle_clear(gene_redis_pool_object *o) {
	while (o->idle_n > 0) {
		zval_ptr_dtor(&o->idle[--o->idle_n]);
	}
	o->waiters = 0;
}

static void gene_rpool_free_object(zend_object *object) {
	gene_redis_pool_object *o = gene_rpool_from_obj(object);
	rpool_idle_clear(o);
	if (o->idle) efree(o->idle);
	if (o->idle_ts) efree(o->idle_ts);
	zend_object_std_dtor(object);
}

static HashTable *gene_rpool_get_gc(zend_object *object, zval **table, int *n) {
	gene_redis_pool_object *o = gene_rpool_from_obj(object);
	*table = o->idle;
	*n = (int)o->idle_n;
	return zend_std_get_properties(object);
}

static zend_always_inline zend_long rpool_idle_count(gene_redis_pool_object *o) {
	return o->idle_n;
}

static void rpool_idle_push(gene_redis_pool_object *o, zval *conn, zend_long ts) {
	if (o->idle_n == o->idle_cap) {
		zend_long new_cap = o->idle_cap ? o->idle_cap * 2 : 8;
		o->idle = (zval *)erealloc(o->idle, (size_t)new_cap * sizeof(zval));
		o->idle_ts = (zend_long *)erealloc(o->idle_ts, (size_t)new_cap * sizeof(zend_long));
		o->idle_cap = new_cap;
	}
	ZVAL_COPY(&o->idle[o->idle_n], conn);
	o->idle_ts[o->idle_n++] = ts;
}

static bool rpool_idle_pop(gene_redis_pool_object *o, zval *conn_out, zend_long *ts_out) {
	if (o->idle_n == 0) return 0;
	o->idle_n--;
	ZVAL_COPY_VALUE(conn_out, &o->idle[o->idle_n]);
	ZVAL_UNDEF(&o->idle[o->idle_n]);
	*ts_out = o->idle_ts[o->idle_n];
	return 1;
}

/* Remove the entry at `pos` (0 = oldest/bottom), shifting newer entries down. */
static bool rpool_idle_take_at(gene_redis_pool_object *o, zend_long pos, zval *conn_out, zend_long *ts_out) {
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
static void rpool_idle_insert_at(gene_redis_pool_object *o, zend_long pos, zval *conn, zend_long ts) {
	rpool_idle_push(o, conn, ts);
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
static void rpool_stop_timer(zval *self);

ZEND_BEGIN_ARG_INFO_EX(gene_redis_pool_void_arginfo, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_redis_pool_recycle_idle_arginfo, 0, 0, 0)
    ZEND_ARG_INFO(0, timerId)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_redis_pool_construct_arginfo, 0, 0, 1)
    ZEND_ARG_INFO(0, config)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_redis_pool_create_arginfo, 0, 0, 2)
    ZEND_ARG_INFO(0, name)
    ZEND_ARG_INFO(0, configKey)
    ZEND_ARG_INFO(0, options)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_redis_pool_get_instance_arginfo, 0, 0, 1)
    ZEND_ARG_INFO(0, name)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_redis_pool_put_arginfo, 0, 0, 1)
    ZEND_ARG_INFO(0, redis)
ZEND_END_ARG_INFO()
/* }}} */

/* ====================== Internal helper functions ====================== */

/*
 * Create a new phpredis Redis object and connect using the pool config.
 * Always uses connect() �� pconnect() is incompatible with Swoole coroutines
 * because persistent connections share a single TCP socket across coroutines.
 * On success *retval holds the Redis object (refcount=1).
 * On failure *retval is set to IS_NULL.
 */
static void rpool_create_connection(zval *self, zval *retval)
{
    zval *config = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                       ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CONFIG), 1, NULL);
    ZVAL_NULL(retval);

    if (!config || Z_TYPE_P(config) != IS_ARRAY) {
        return;
    }

    /* Locate the phpredis extension class */
    /* [GENE_FIX:2026-05-24] gene_lookup_class_str avoids the unsafe
     * static zend_string* + zend_string_init_interned(...,1) pattern that
     * dangles across requests under opcache.file_cache_only=1. */
    zend_class_entry *redis_cls = gene_lookup_class_str(ZEND_STRL("Redis"));

    if (!redis_cls) {
        php_error_docref(NULL, E_WARNING,
            "Gene\\Cache\\RedisPool: Redis extension class not found.");
        return;
    }

    /* Resolve host/port �� direct config first, then servers[] (random pick) */
    zval *host    = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("host"));
    zval *port    = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("port"));
    zval *timeout = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("timeout"));

    if (!(host && port)) {
        zval *servers = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("servers"));
        if (servers && Z_TYPE_P(servers) == IS_ARRAY) {
            uint32_t num = zend_hash_num_elements(Z_ARRVAL_P(servers));
            if (num > 0) {
                uint32_t idx = php_mt_rand_range(0, num - 1);
                zval *one = zend_hash_index_find(Z_ARRVAL_P(servers), idx);
                if (one && Z_TYPE_P(one) == IS_ARRAY) {
                    host = zend_hash_str_find(Z_ARRVAL_P(one), ZEND_STRL("host"));
                    port = zend_hash_str_find(Z_ARRVAL_P(one), ZEND_STRL("port"));
                }
            }
        }
    }

    if (!host || !port || !timeout) {
        php_error_docref(NULL, E_WARNING,
            "Gene\\Cache\\RedisPool: config missing host/port/timeout.");
        return;
    }

    /* Instantiate Redis */
    zval redis_obj;
    object_init_ex(&redis_obj, redis_cls);

    /* connect() �� never pconnect() in pool / Swoole mode */
    {
        zval rv;
        zval params[3];
        static zend_function *fn_connect = NULL;
        zend_function *connect_fn = RPOOL_OBJ_METHOD_CACHED(&redis_obj, fn_connect, "connect");
        ZVAL_COPY(&params[0], host);
        ZVAL_COPY(&params[1], port);
        ZVAL_COPY(&params[2], timeout);
        ZVAL_UNDEF(&rv);
        if (EXPECTED(connect_fn)) {
            zend_call_known_function(connect_fn, Z_OBJ(redis_obj), Z_OBJCE(redis_obj), &rv, 3, params, NULL);
        }
        zval_ptr_dtor(&params[0]);
        zval_ptr_dtor(&params[1]);
        zval_ptr_dtor(&params[2]);
        bool connected = (Z_TYPE(rv) == IS_TRUE);
        if (!Z_ISUNDEF(rv)) zval_ptr_dtor(&rv);

        if (EG(exception)) {
            zend_clear_exception();
            zval_ptr_dtor(&redis_obj);
            return;
        }
        if (!connected) {
            zval_ptr_dtor(&redis_obj);
            return;
        }
    }

    /* Auth �� supports string password and array [user, pass] (Redis 6 ACL) */
    zval *password = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("password"));
    if (password && Z_TYPE_P(password) != IS_NULL && Z_TYPE_P(password) != IS_FALSE) {
        zval rv;
        zval param;
        static zend_function *fn_auth = NULL;
        zend_function *auth_fn = RPOOL_OBJ_METHOD_CACHED(&redis_obj, fn_auth, "auth");
        ZVAL_COPY(&param, password);
        ZVAL_UNDEF(&rv);
        if (EXPECTED(auth_fn)) {
            zend_call_known_function(auth_fn, Z_OBJ(redis_obj), Z_OBJCE(redis_obj), &rv, 1, &param, NULL);
        }
        zval_ptr_dtor(&param);
        if (!Z_ISUNDEF(rv)) zval_ptr_dtor(&rv);

        if (EG(exception)) {
            zend_clear_exception();
            zval_ptr_dtor(&redis_obj);
            return;
        }
    }

    /* Set options: numeric-keyed array �� Redis::OPT_* => value */
    zval *options = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("options"));
    if (options && Z_TYPE_P(options) == IS_ARRAY) {
        zend_long    opt_id;
        zend_string *opt_key;
        zval        *opt_val;
        ZEND_HASH_FOREACH_KEY_VAL(Z_ARRVAL_P(options), opt_id, opt_key, opt_val) {
            if (!opt_key) { /* numeric key == option constant */
                zval rv;
                zval params[2];
                static zend_function *fn_setopt = NULL;
                zend_function *setopt_fn = RPOOL_OBJ_METHOD_CACHED(&redis_obj, fn_setopt, "setoption");
                ZVAL_LONG(&params[0], opt_id);
                ZVAL_COPY(&params[1], opt_val);
                ZVAL_UNDEF(&rv);
                if (EXPECTED(setopt_fn)) {
                    zend_call_known_function(setopt_fn, Z_OBJ(redis_obj), Z_OBJCE(redis_obj), &rv, 2, params, NULL);
                }
                /* params[0] is IS_LONG �� no dtor needed */
                zval_ptr_dtor(&params[1]);
                if (!Z_ISUNDEF(rv)) zval_ptr_dtor(&rv);
            }
        } ZEND_HASH_FOREACH_END();
    }

    /* Transfer ownership to caller (refcount stays at 1) */
    ZVAL_COPY_VALUE(retval, &redis_obj);
}

/*
 * Ping the connection. Returns true if alive.
 * phpredis >= 4 returns bool true; older versions return the string "+PONG".
 * Any exception means the connection is dead.
 */
static bool rpool_is_alive(zval *redis_obj)
{
    zval rv;
    static zend_function *fn_ping = NULL;
    zend_function *ping_fn = RPOOL_OBJ_METHOD_CACHED(redis_obj, fn_ping, "ping");
    ZVAL_UNDEF(&rv);
    if (EXPECTED(ping_fn)) {
        zend_call_known_function(ping_fn, Z_OBJ_P(redis_obj), Z_OBJCE_P(redis_obj), &rv, 0, NULL, NULL);
    }

    if (EG(exception)) {
        zend_clear_exception();
        if (!Z_ISUNDEF(rv)) zval_ptr_dtor(&rv);
        return 0;
    }

    bool alive = 0;
    switch (Z_TYPE(rv)) {
        case IS_TRUE:
            alive = 1;
            break;
        case IS_STRING:
            alive = (strcasecmp(Z_STRVAL(rv), "PONG") == 0 ||
                     strcmp(Z_STRVAL(rv), "+PONG") == 0);
            break;
        default:
            alive = 0;
            break;
    }
    if (!Z_ISUNDEF(rv)) zval_ptr_dtor(&rv);
    return alive;
}

/* ---- Swoole\Coroutine\Channel wrappers ---- */

static bool rpool_channel_push(zval *channel, zval *redis_obj)
{
    zval rv, item;
    /* [GENE_PERF:2026-04-27] packed indexed array {0:conn, 1:lastUsed}
     * �� faster than associative "conn"/"lastUsed" lookup on the consumer side. */
    array_init_size(&item, 2);
    Z_TRY_ADDREF_P(redis_obj);
    add_index_zval(&item, 0, redis_obj);
    add_index_long(&item, 1, (zend_long)time(NULL));

    static zend_function *fn_push = NULL;
    zend_function *push_fn = RPOOL_OBJ_METHOD_CACHED(channel, fn_push, "push");
    zval param;
    ZVAL_COPY_VALUE(&param, &item);
    ZVAL_UNDEF(&rv);
    if (EXPECTED(push_fn)) {
        zend_call_known_function(push_fn, Z_OBJ_P(channel), Z_OBJCE_P(channel), &rv, 1, &param, NULL);
    }
    bool ok = (Z_TYPE(rv) == IS_TRUE);
    if (!Z_ISUNDEF(rv)) zval_ptr_dtor(&rv);
    zval_ptr_dtor(&item);
    return ok;
}

static bool rpool_channel_pop(zval *channel, double timeout, zval *result)
{
    zval rv, param;
    static zend_function *fn_pop = NULL;
    zend_function *pop_fn = RPOOL_OBJ_METHOD_CACHED(channel, fn_pop, "pop");
    ZVAL_DOUBLE(&param, timeout);
    ZVAL_UNDEF(&rv);
    if (EXPECTED(pop_fn)) {
        zend_call_known_function(pop_fn, Z_OBJ_P(channel), Z_OBJCE_P(channel), &rv, 1, &param, NULL);
    }
    /* param is IS_DOUBLE �� no dtor needed */

    if (Z_ISUNDEF(rv) || Z_TYPE(rv) == IS_FALSE || Z_TYPE(rv) == IS_NULL) {
        if (!Z_ISUNDEF(rv)) zval_ptr_dtor(&rv);
        ZVAL_NULL(result);
        return 0;
    }
    ZVAL_COPY_VALUE(result, &rv);
    return 1;
}

static bool rpool_channel_is_empty(zval *channel)
{
    static zend_function *fn_isempty = NULL;
    zend_function *fn = RPOOL_OBJ_METHOD_CACHED(channel, fn_isempty, "isempty");
    if (!fn) return 1;
    zval rv;
    ZVAL_UNDEF(&rv);
    zend_call_known_function(fn, Z_OBJ_P(channel), Z_OBJCE_P(channel), &rv, 0, NULL, NULL);
    bool empty = (Z_TYPE(rv) == IS_TRUE);
    if (!Z_ISUNDEF(rv)) zval_ptr_dtor(&rv);
    return empty;
}



/* ---- Swoole\Atomic wrappers ---- */

/* [GENE_PERF:2026-04-27] Caller passes pre-cached zend_function* (one-shot lookup)
 * �� avoids strlen(method) + hash lookup on every atomic op. Internal classes never
 * reload, so a one-shot lazy cache is safe. */
static void rpool_atomic_call_fn(zval *atomic, zend_function *fn, zend_long arg, zval *retval)
{
    zval param, ret_local;
    if (!retval) retval = &ret_local;
    ZVAL_UNDEF(retval);
    if (EXPECTED(fn)) {
        /* Swoole\Atomic::get() is 0-arg (Swoole 6 uses ZEND_PARSE_PARAMETERS_NONE).
         * Passing a dummy long is an arginfo/zpp mismatch �� Fatal in rshutdown. */
        if (fn->common.num_args == 0) {
            zend_call_known_function(fn, Z_OBJ_P(atomic), Z_OBJCE_P(atomic), retval, 0, NULL, NULL);
        } else {
            ZVAL_LONG(&param, arg);
            zend_call_known_function(fn, Z_OBJ_P(atomic), Z_OBJCE_P(atomic), retval, 1, &param, NULL);
        }
    }
    if (retval == &ret_local) {
        if (!Z_ISUNDEF(ret_local)) zval_ptr_dtor(&ret_local);
    }
}

#define RPOOL_ATOMIC_CALL(atomic, MNAME, arg, retval) do { \
    static zend_function *_ra_fn = NULL; \
    if (UNEXPECTED(!_ra_fn)) { \
        _ra_fn = zend_hash_str_find_ptr(&Z_OBJCE_P(atomic)->function_table, ZEND_STRL(MNAME)); \
    } \
    rpool_atomic_call_fn((atomic), _ra_fn, (arg), (retval)); \
} while (0)

static void rpool_decrement_count(zval *self)
{
    zval *atomic = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                       ZEND_STRL(GENE_REDIS_POOL_PROPERTY_COUNT), 1, NULL);
    if (atomic && Z_TYPE_P(atomic) == IS_OBJECT) {
        RPOOL_ATOMIC_CALL(atomic, "sub", 1, NULL);
    }
}
/* }}} */

/* [GENE_PERF:2026-04-27] Unchecked decrement �� caller already knows it just
 * incremented the counter (rollback path), so the floor check + extra atomic
 * get() is redundant. Saves one zend_call_known_function per failed reserve. */
static inline void rpool_decrement_count_unchecked(zval *self) {
    zval *atomic = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                       ZEND_STRL(GENE_REDIS_POOL_PROPERTY_COUNT), 1, NULL);
    if (atomic && Z_TYPE_P(atomic) == IS_OBJECT) {
        RPOOL_ATOMIC_CALL(atomic, "sub", 1, NULL);
    }
}

static zend_long rpool_get_count(zval *self)
{
    zval *atomic = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                       ZEND_STRL(GENE_REDIS_POOL_PROPERTY_COUNT), 1, NULL);
    if (atomic && Z_TYPE_P(atomic) == IS_OBJECT) {
        zval ret;
        ZVAL_UNDEF(&ret);
        RPOOL_ATOMIC_CALL(atomic, "get", 0, &ret);
        zend_long val = (Z_TYPE(ret) == IS_LONG) ? Z_LVAL(ret) : 0;
        if (!Z_ISUNDEF(ret)) zval_ptr_dtor(&ret);
        return val;
    }
    return 0;
}

static zend_long rpool_get_max(zval *self)
{
    zval *v = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                  ZEND_STRL(GENE_REDIS_POOL_PROPERTY_MAX), 1, NULL);
    return (v && Z_TYPE_P(v) == IS_LONG) ? Z_LVAL_P(v) : 10;
}

static zend_long rpool_get_min(zval *self)
{
    zval *v = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                  ZEND_STRL(GENE_REDIS_POOL_PROPERTY_MIN), 1, NULL);
    return (v && Z_TYPE_P(v) == IS_LONG) ? Z_LVAL_P(v) : 1;
}

static bool rpool_is_closed(zval *self)
{
    zval *v = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                  ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CLOSED), 1, NULL);
    return (v && Z_TYPE_P(v) == IS_TRUE);
}

static zend_long rpool_current_pid(void)
{
#ifdef PHP_WIN32
    return (zend_long)_getpid();
#else
    return (zend_long)getpid();
#endif
}

static bool rpool_pid_valid(zval *self)
{
    zval *creator = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
        ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CREATOR_PID), 1, NULL);
    zend_long current = rpool_current_pid();
    if (creator && Z_TYPE_P(creator) == IS_LONG && Z_LVAL_P(creator) == current) return true;
    GENE_G(redis_pool_pid_mismatch)++;
    php_error_docref(NULL, E_WARNING,
        "Gene\\Cache\\RedisPool cannot be used across fork boundaries (creator PID=%ld, current PID=%ld); create pools inside WorkerStart",
        (long)((creator && Z_TYPE_P(creator) == IS_LONG) ? Z_LVAL_P(creator) : 0), (long)current);
    return false;
}

static double rpool_get_wait_timeout(zval *self)
{
    zval *v = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                  ZEND_STRL(GENE_REDIS_POOL_PROPERTY_WAIT_TIME), 1, NULL);
    if (v && Z_TYPE_P(v) == IS_DOUBLE) return Z_DVAL_P(v);
    if (v && Z_TYPE_P(v) == IS_LONG)   return (double)Z_LVAL_P(v);
    return 3.0;
}

/* maxOverflow < 0 keeps the legacy unbounded overflow; >= 0 caps extra
 * connections created after waitTimeout at max + maxOverflow. */
static zend_long rpool_get_max_overflow(zval *self)
{
    zval *v = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                  ZEND_STRL(GENE_REDIS_POOL_PROPERTY_MAX_OVERFLOW), 1, NULL);
    return (v && Z_TYPE_P(v) == IS_LONG) ? Z_LVAL_P(v) : -1;
}

static void rpool_increment_count(zval *self)
{
    zval *atomic = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                       ZEND_STRL(GENE_REDIS_POOL_PROPERTY_COUNT), 1, NULL);
    if (atomic && Z_TYPE_P(atomic) == IS_OBJECT) {
        RPOOL_ATOMIC_CALL(atomic, "add", 1, NULL);
    }
}

/*
 * Atomic increment that returns the new value.
 * Swoole\Atomic::add(1) is atomic and returns the post-increment value,
 * enabling a TOCTOU-safe "reserve-then-check" pattern in get().
 */
static zend_long rpool_increment_count_get(zval *self)
{
    zval *atomic = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                       ZEND_STRL(GENE_REDIS_POOL_PROPERTY_COUNT), 1, NULL);
    if (atomic && Z_TYPE_P(atomic) == IS_OBJECT) {
        zval ret;
        ZVAL_UNDEF(&ret);
        RPOOL_ATOMIC_CALL(atomic, "add", 1, &ret);
        zend_long val = (Z_TYPE(ret) == IS_LONG) ? Z_LVAL(ret) : 0;
        if (!Z_ISUNDEF(ret)) zval_ptr_dtor(&ret);
        return val;
    }
    return 0;
}

static void rpool_set_count(zval *self, zend_long val)
{
    zval *atomic = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                       ZEND_STRL(GENE_REDIS_POOL_PROPERTY_COUNT), 1, NULL);
    if (atomic && Z_TYPE_P(atomic) == IS_OBJECT) {
        RPOOL_ATOMIC_CALL(atomic, "set", val, NULL);
    }
}

/* Pre-fill the channel with min connections */
/* Pre-fill the C-layer idle stack with min connections */
static void rpool_fill(zval *self)
{
    zval *channel = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                        ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CHANNEL), 1, NULL);
    zend_long min = rpool_get_min(self);
    zend_long i;

    /* Swoole classes absent: get() bails on the null channel anyway, so do
     * not eagerly open connections that can never be borrowed. */
    if (!channel || Z_TYPE_P(channel) != IS_OBJECT) return;

    for (i = 0; i < min; i++) {
        zval conn;
        rpool_create_connection(self, &conn);
        if (Z_TYPE(conn) == IS_OBJECT) {
            rpool_idle_push(GENE_RPOOL_OBJ(self), &conn, (zend_long)time(NULL));
            rpool_increment_count(self);
            zval_ptr_dtor(&conn);
        } else {
            break; /* server unavailable - pool fills lazily on first get() */
        }
    }
}
/*
 * Idle recycler �� runs inside a Swoole timer coroutine.
 * Discards connections idle longer than idleTimeout (above min),
 * verifies liveness of kept connections via PING, refills to min.
 */
static void rpool_recycle_idle(zval *self)
{
    if (!rpool_pid_valid(self)) return;
    if (rpool_is_closed(self)) {
        rpool_stop_timer(self);
        return;
    }

    gene_redis_pool_object *po = GENE_RPOOL_OBJ(self);
    zend_long now  = (zend_long)time(NULL);
    zend_long size = rpool_idle_count(po);
    zend_long i;
    /* [GENE_PERF:2026-04-27] Cache min outside loop - cannot change while we iterate. */
    zend_long min_cached = rpool_get_min(self);
    /* [GENE_PERF:2026-05-04 #13] Cache count once, then track local delta -
     * mirrors pool_recycle_idle. Avoids zend_read_property + atomic get() on
     * every iteration. Liveness checks may yield to another coroutine, so count_cached is
     * refreshed from the authoritative Atomic immediately after each check. */
    zend_long count_cached = rpool_get_count(self);

    zval *idle_zv  = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                         ZEND_STRL(GENE_REDIS_POOL_PROPERTY_IDLE_TIME), 1, NULL);
    zend_long idle_timeout = (idle_zv && Z_TYPE_P(idle_zv) == IS_LONG)
                              ? Z_LVAL_P(idle_zv) : 60;

    /* Pop-check-push pattern avoids starving concurrent get() callers */
    /* [GENE_FIX:2026-12-02] Oldest-first bottom cursor, see pool_recycle_idle():
     * each idle connection is visited at most once per tick. */
    zend_long cursor = 0;
    for (i = 0; i < size; i++) {
        zval conn;
        zend_long last_used;
        if (cursor > po->idle_n) cursor = po->idle_n;
        if (!rpool_idle_take_at(po, cursor, &conn, &last_used)) break;
        if (rpool_is_closed(self)) {
            zval_ptr_dtor(&conn);
            return;
        }
        if (last_used == 0) {
            last_used = now;
        }

        if (count_cached > min_cached &&
            (now - last_used) > idle_timeout) {
            /* Idle beyond threshold - discard */
            rpool_decrement_count_unchecked(self);
            count_cached--;
            zval_ptr_dtor(&conn);
            continue;
        }

        /* Keep - verify liveness then push back */
        if (Z_TYPE(conn) == IS_OBJECT) {
            bool alive = rpool_is_alive(&conn);
            count_cached = rpool_get_count(self);
            if (rpool_is_closed(self)) {
                zval_ptr_dtor(&conn);
                return;
            }
            if (alive) {
                if (cursor > po->idle_n) cursor = po->idle_n;
                rpool_idle_insert_at(po, cursor, &conn, last_used);
                cursor++;
            } else {
                rpool_decrement_count_unchecked(self);
                count_cached--;
            }
        }
        zval_ptr_dtor(&conn);
    }

    /* Refill to minimum. The C-layer idle stack has no channel capacity cap,
     * so the refill bound is the configured max. */
    while (!rpool_is_closed(self) && count_cached < min_cached &&
           rpool_idle_count(po) < rpool_get_max(self)) {
        zval conn;
        rpool_create_connection(self, &conn);
        if (rpool_is_closed(self)) {
            if (Z_TYPE(conn) == IS_OBJECT) zval_ptr_dtor(&conn);
            return;
        }
        if (Z_TYPE(conn) == IS_OBJECT) {
            rpool_idle_push(po, &conn, (zend_long)time(NULL));
            rpool_increment_count(self);
            count_cached++;
            zval_ptr_dtor(&conn);
        } else {
            break;
        }
    }
}
/* Register Swoole\Timer::tick to call recycleIdle periodically */
static void rpool_start_idle_recycler(zval *self)
{
    zval *idle_zv = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                        ZEND_STRL(GENE_REDIS_POOL_PROPERTY_IDLE_TIME), 1, NULL);
    zend_long idle_timeout = (idle_zv && Z_TYPE_P(idle_zv) == IS_LONG)
                              ? Z_LVAL_P(idle_zv) : 60;
    if (idle_timeout <= 0) return;

    zend_long interval_ms = idle_timeout * 500; /* fire at half the idle timeout */
    if (interval_ms < 1000) interval_ms = 1000;

    /* [GENE_PERF:2026-05-04] Mirror pool_start_idle_recycler in db/pool.c:
     * cache Swoole\Timer class entry + tick() function pointer once per
     * process and use zend_call_known_function. Eliminates the per-call
     * array_init + add_next_index_string x2 that the old call_user_function
     * path needed to pass the ["Swoole\\Timer","tick"] callable. */
    static zend_function *fn_tick = NULL;
    static zend_class_entry *timer_ce_cached = NULL;
    if (UNEXPECTED(!fn_tick)) {
        /* [GENE_FIX:2026-05-25] gene_lookup_class_str keeps the lookup path
         * free of zend_string_init_interned(...,1), matching the rest of
         * the codebase post 2026-05-24 audit. CE pointer itself is safe
         * to cache (internal class, process-lifetime). */
        timer_ce_cached = gene_lookup_class_str(ZEND_STRL("Swoole\\Timer"));
        if (!timer_ce_cached) return;
        fn_tick = zend_hash_str_find_ptr(&timer_ce_cached->function_table, ZEND_STRL("tick"));
        if (!fn_tick) return;
    }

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
        zend_update_property_long(gene_redis_pool_ce, gene_strip_obj(self),
                                   ZEND_STRL(GENE_REDIS_POOL_PROPERTY_TIMER_ID),
                                   Z_LVAL(timer_ret));
    }
    if (!Z_ISUNDEF(timer_ret)) zval_ptr_dtor(&timer_ret);
}

static bool rpool_in_coroutine(void)
{
    /* If not in Swoole mode, definitely not in a coroutine. */
    if (GENE_G(runtime_type) < 2) return 0;
    return gene_get_coroutine_id() >= 0;
}

static void rpool_stop_timer(zval *self)
{
    zval *timer_id = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                         ZEND_STRL(GENE_REDIS_POOL_PROPERTY_TIMER_ID), 1, NULL);
    if (timer_id && Z_TYPE_P(timer_id) == IS_LONG && Z_LVAL_P(timer_id) > 0) {
        /* [GENE_PERF:2026-05-04] Cache Swoole\Timer::clear once per process. */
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
            zval params[1], rv;
            ZVAL_LONG(&params[0], Z_LVAL_P(timer_id));
            ZVAL_UNDEF(&rv);
            zend_call_known_function(fn_clear, NULL, timer_ce_cached, &rv, 1, params, NULL);
            if (!Z_ISUNDEF(rv)) zval_ptr_dtor(&rv);
        }
        zend_update_property_long(gene_redis_pool_ce, gene_strip_obj(self),
                                   ZEND_STRL(GENE_REDIS_POOL_PROPERTY_TIMER_ID), 0);
    }
}

/* ====================== PHP Methods ====================== */

/*
 * {{{ public Gene\Cache\RedisPool::__construct(array $config)
 *
 * Required keys: host (or servers[]), port, timeout
 * Optional:      password, options[], min, max, idleTimeout, waitTimeout
 */
PHP_METHOD(gene_redis_pool, __construct)
{
    zval *config = NULL, *self = getThis();
    zend_long min_val, max_val, idle_val;
    double    wait_val;

    if (zend_parse_parameters(ZEND_NUM_ARGS(), "a", &config) == FAILURE) {
        return;
    }

    zval *min_zv  = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("min"));
    zval *max_zv  = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("max"));
    zval *idle_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("idleTimeout"));
    zval *wait_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("waitTimeout"));

    min_val  = (min_zv  && Z_TYPE_P(min_zv)  == IS_LONG) ? Z_LVAL_P(min_zv)  : 1;
    max_val  = (max_zv  && Z_TYPE_P(max_zv)  == IS_LONG) ? Z_LVAL_P(max_zv)  : 64;
    idle_val = (idle_zv && Z_TYPE_P(idle_zv) == IS_LONG) ? Z_LVAL_P(idle_zv) : 60;

    if (wait_zv) {
        if      (Z_TYPE_P(wait_zv) == IS_DOUBLE) wait_val = Z_DVAL_P(wait_zv);
        else if (Z_TYPE_P(wait_zv) == IS_LONG)   wait_val = (double)Z_LVAL_P(wait_zv);
        else                                      wait_val = 3.0;
    } else {
        wait_val = 3.0;
    }

    zval *ovf_zv = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("maxOverflow"));
    zend_long overflow_val = (ovf_zv && Z_TYPE_P(ovf_zv) == IS_LONG) ? Z_LVAL_P(ovf_zv) : -1;

    if (min_val < 0)       min_val = 0;
    if (max_val < 1)       max_val = 1;
    if (min_val > max_val) min_val = max_val;
    if (idle_val < 0)      idle_val = 0;

    zend_update_property(gene_redis_pool_ce, gene_strip_obj(self),
                          ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CONFIG), config);
    zend_update_property_long(gene_redis_pool_ce, gene_strip_obj(self),
                               ZEND_STRL(GENE_REDIS_POOL_PROPERTY_MIN), min_val);
    zend_update_property_long(gene_redis_pool_ce, gene_strip_obj(self),
                               ZEND_STRL(GENE_REDIS_POOL_PROPERTY_MAX), max_val);
    zend_update_property_long(gene_redis_pool_ce, gene_strip_obj(self),
                               ZEND_STRL(GENE_REDIS_POOL_PROPERTY_IDLE_TIME), idle_val);
    zend_update_property_double(gene_redis_pool_ce, gene_strip_obj(self),
                                 ZEND_STRL(GENE_REDIS_POOL_PROPERTY_WAIT_TIME), wait_val);
    zend_update_property_long(gene_redis_pool_ce, gene_strip_obj(self),
                               ZEND_STRL(GENE_REDIS_POOL_PROPERTY_MAX_OVERFLOW), overflow_val);

    /* Swoole\Atomic for thread-safe connection counting */
    {
        /* [GENE_FIX:2026-05-24] gene_lookup_class_str avoids the unsafe
         * static zend_string* + zend_string_init_interned(...,1) pattern that
         * dangles across requests under opcache.file_cache_only=1. */
        zend_class_entry *atomic_ce = gene_lookup_class_str(ZEND_STRL("Swoole\\Atomic"));

        if (atomic_ce) {
            zval atomic_obj, atomic_ret, atomic_param;
            object_init_ex(&atomic_obj, atomic_ce);
            ZVAL_LONG(&atomic_param, 0);
            ZVAL_UNDEF(&atomic_ret);
            if (EXPECTED(atomic_ce->constructor)) {
                zend_call_known_function(atomic_ce->constructor, Z_OBJ(atomic_obj), atomic_ce, &atomic_ret, 1, &atomic_param, NULL);
            }
            if (!Z_ISUNDEF(atomic_ret)) zval_ptr_dtor(&atomic_ret);
            zend_update_property(gene_redis_pool_ce, gene_strip_obj(self),
                                  ZEND_STRL(GENE_REDIS_POOL_PROPERTY_COUNT), &atomic_obj);
            zval_ptr_dtor(&atomic_obj);
        } else {
            php_error_docref(NULL, E_WARNING,
                "Gene\\Cache\\RedisPool: Swoole\\Atomic not found. "
                "Connection counting may be unsafe under concurrency.");
            zend_update_property_long(gene_redis_pool_ce, gene_strip_obj(self),
                                       ZEND_STRL(GENE_REDIS_POOL_PROPERTY_COUNT), 0);
        }
    }

    zend_update_property_long(gene_redis_pool_ce, gene_strip_obj(self),
                               ZEND_STRL(GENE_REDIS_POOL_PROPERTY_TIMER_ID), 0);
    zend_update_property_bool(gene_redis_pool_ce, gene_strip_obj(self),
                               ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CLOSED), 0);
    zend_update_property_long(gene_redis_pool_ce, gene_strip_obj(self),
                               ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CREATOR_PID), rpool_current_pid());

    /* Swoole\Coroutine\Channel as the idle connection queue */
    {
        /* [GENE_FIX:2026-05-24] gene_lookup_class_str avoids the unsafe
         * static zend_string* + zend_string_init_interned(...,1) pattern that
         * dangles across requests under opcache.file_cache_only=1. */
        zend_class_entry *ch_ce = gene_lookup_class_str(ZEND_STRL("Swoole\\Coroutine\\Channel"));

        if (!ch_ce) {
            php_error_docref(NULL, E_WARNING,
                "Gene\\Cache\\RedisPool requires Swoole "
                "(Swoole\\Coroutine\\Channel not found).");
            return;
        }

        zval channel, ch_ret, ch_param;
        object_init_ex(&channel, ch_ce);
        ZVAL_LONG(&ch_param, max_val);
        ZVAL_UNDEF(&ch_ret);
        if (EXPECTED(ch_ce->constructor)) {
            zend_call_known_function(ch_ce->constructor, Z_OBJ(channel), ch_ce, &ch_ret, 1, &ch_param, NULL);
        }
        if (!Z_ISUNDEF(ch_ret)) zval_ptr_dtor(&ch_ret);

        zend_update_property(gene_redis_pool_ce, gene_strip_obj(self),
                              ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CHANNEL), &channel);
        zval_ptr_dtor(&channel);
    }

    /* Pre-fill pool with min connections */
    rpool_fill(self);

    /* Start idle recycler timer */
    if (idle_val > 0) {
        rpool_start_idle_recycler(self);
    }
}
/* }}} */

/*
 * {{{ public static Gene\Cache\RedisPool::create(string $name, string $configKey, array $options=[]): self
 *
 * Reads Redis connection params from the Gene persistent config cache under
 * $configKey (Gene\Di format: ['class'=>..., 'params'=>[[host, port, ...]]]).
 * $options overrides pool defaults (min, max, idleTimeout, waitTimeout).
 * Registers the pool in the static instances registry under $name.
 */
PHP_METHOD(gene_redis_pool, create)
{
    zend_string *name;
    char        *config_key;
    size_t       config_key_len;
    zval        *options   = NULL;
    zval        *instances = NULL;

    if (zend_parse_parameters(ZEND_NUM_ARGS(), "Ss|a",
                               &name, &config_key, &config_key_len, &options) == FAILURE) {
        return;
    }

    /* Build the persistent config cache key.
     * [GENE_PERF:2026-05-04 #14] Use cached app_key_len/app_root_len globals
     * (populated at autoload/__construct time) and the compile-time length of
     * the GENE_CONFIG_CACHE literal. Replace snprintf with two memcpy calls;
     * collapse the three branches into a single prefix selection. */
    char  *cache_key     = NULL;
    size_t cache_key_len = 0;
    char cache_key_buf[256];
    int cache_key_heap = 0;
    static const size_t k_cfg_cache_len = sizeof(GENE_CONFIG_CACHE) - 1;

    const char *prefix     = NULL;
    size_t      prefix_len = 0;
    if (GENE_G(app_key) && GENE_G(app_key_len) > 0) {
        prefix     = GENE_G(app_key);
        prefix_len = GENE_G(app_key_len);
    } else if (GENE_G(app_root) && GENE_G(app_root_len) > 0) {
        prefix     = GENE_G(app_root);
        prefix_len = GENE_G(app_root_len);
    }

    cache_key_len = prefix_len + k_cfg_cache_len;
    if (cache_key_len >= sizeof(cache_key_buf)) {
        cache_key = emalloc(cache_key_len + 1);
        cache_key_heap = 1;
    } else {
        cache_key = cache_key_buf;
    }
    if (prefix_len) memcpy(cache_key, prefix, prefix_len);
    memcpy(cache_key + prefix_len, GENE_CONFIG_CACHE, k_cfg_cache_len);
    cache_key[cache_key_len] = '\0';

    zval *di_config = gene_memory_get_by_config(cache_key, cache_key_len, config_key);
    if (cache_key_heap) {
        efree(cache_key);
    }
    cache_key = NULL;

    if (!di_config || Z_TYPE_P(di_config) != IS_ARRAY) {
        php_error_docref(NULL, E_WARNING,
            "Gene\\Cache\\RedisPool::create(): config key '%s' not found in config cache",
            config_key);
        RETURN_NULL();
    }

    /* Expect: ['class'=>..., 'params'=>[[host, port, timeout, ...]]] */
    zval *params_zv = zend_hash_str_find(Z_ARRVAL_P(di_config), ZEND_STRL("params"));
    if (!params_zv || Z_TYPE_P(params_zv) != IS_ARRAY) {
        php_error_docref(NULL, E_WARNING,
            "Gene\\Cache\\RedisPool::create(): config key '%s' has no 'params' array",
            config_key);
        RETURN_NULL();
    }

    zval *redis_params = zend_hash_index_find(Z_ARRVAL_P(params_zv), 0);
    if (!redis_params || Z_TYPE_P(redis_params) != IS_ARRAY) {
        php_error_docref(NULL, E_WARNING,
            "Gene\\Cache\\RedisPool::create(): config key '%s' params[0] is not an array",
            config_key);
        RETURN_NULL();
    }

    /* Build merged config: connection params (local copies) + pool options */
    zval merged_config;
    array_init(&merged_config);

    {
        zval *v;

        v = zend_hash_str_find(Z_ARRVAL_P(redis_params), ZEND_STRL("host"));
        if (v && Z_TYPE_P(v) == IS_STRING) {
            add_assoc_stringl(&merged_config, "host", Z_STRVAL_P(v), Z_STRLEN_P(v));
        }

        v = zend_hash_str_find(Z_ARRVAL_P(redis_params), ZEND_STRL("port"));
        if (v) {
            if (Z_TYPE_P(v) == IS_LONG)        add_assoc_long(&merged_config, "port", Z_LVAL_P(v));
            else if (Z_TYPE_P(v) == IS_STRING)
                add_assoc_stringl(&merged_config, "port", Z_STRVAL_P(v), Z_STRLEN_P(v));
        }

        v = zend_hash_str_find(Z_ARRVAL_P(redis_params), ZEND_STRL("timeout"));
        if (v) {
            if      (Z_TYPE_P(v) == IS_DOUBLE) add_assoc_double(&merged_config, "timeout", Z_DVAL_P(v));
            else if (Z_TYPE_P(v) == IS_LONG)   add_assoc_long(&merged_config, "timeout", Z_LVAL_P(v));
            else if (Z_TYPE_P(v) == IS_STRING)
                add_assoc_stringl(&merged_config, "timeout", Z_STRVAL_P(v), Z_STRLEN_P(v));
        }

        v = zend_hash_str_find(Z_ARRVAL_P(redis_params), ZEND_STRL("password"));
        if (v && Z_TYPE_P(v) == IS_STRING) {
            add_assoc_stringl(&merged_config, "password", Z_STRVAL_P(v), Z_STRLEN_P(v));
        }

        /* options[]: deep-copy from persistent memory */
        v = zend_hash_str_find(Z_ARRVAL_P(redis_params), ZEND_STRL("options"));
        if (v && Z_TYPE_P(v) == IS_ARRAY) {
            zval opts_local;
            gene_memory_zval_local(&opts_local, v);
            add_assoc_zval(&merged_config, "options", &opts_local);
        }

        /* servers[]: deep-copy from persistent memory */
        v = zend_hash_str_find(Z_ARRVAL_P(redis_params), ZEND_STRL("servers"));
        if (v && Z_TYPE_P(v) == IS_ARRAY) {
            zval servers_local;
            gene_memory_zval_local(&servers_local, v);
            add_assoc_zval(&merged_config, "servers", &servers_local);
        }
    }

    /* Pool-specific options (with defaults) */
    {
        zend_long min_val = 1, max_val = 10, idle_val = 60;
        double    wait_val = 3.0;
        zval     *opt;

        if (options) {
            if ((opt = zend_hash_str_find(Z_ARRVAL_P(options), ZEND_STRL("min"))) &&
                Z_TYPE_P(opt) == IS_LONG)   min_val  = Z_LVAL_P(opt);
            if ((opt = zend_hash_str_find(Z_ARRVAL_P(options), ZEND_STRL("max"))) &&
                Z_TYPE_P(opt) == IS_LONG)   max_val  = Z_LVAL_P(opt);
            if ((opt = zend_hash_str_find(Z_ARRVAL_P(options), ZEND_STRL("idleTimeout"))) &&
                Z_TYPE_P(opt) == IS_LONG)   idle_val = Z_LVAL_P(opt);
            if ((opt = zend_hash_str_find(Z_ARRVAL_P(options), ZEND_STRL("waitTimeout")))) {
                if      (Z_TYPE_P(opt) == IS_DOUBLE) wait_val = Z_DVAL_P(opt);
                else if (Z_TYPE_P(opt) == IS_LONG)   wait_val = (double)Z_LVAL_P(opt);
            }
        }

        add_assoc_long(&merged_config,   "min",         min_val);
        add_assoc_long(&merged_config,   "max",         max_val);
        add_assoc_long(&merged_config,   "idleTimeout", idle_val);
        add_assoc_double(&merged_config, "waitTimeout", wait_val);
        if (options && (opt = zend_hash_str_find(Z_ARRVAL_P(options), ZEND_STRL("maxOverflow"))) &&
            Z_TYPE_P(opt) == IS_LONG) {
            add_assoc_long(&merged_config, "maxOverflow", Z_LVAL_P(opt));
        }
    }

    /* Get or initialise the static instances registry */
    instances = zend_read_static_property(gene_redis_pool_ce,
                                           ZEND_STRL(GENE_REDIS_POOL_PROPERTY_INSTANCES), 1);

    if (instances && Z_TYPE_P(instances) == IS_ARRAY) {
        /* Close the existing pool with this name if present */
        zval *existing = zend_hash_find(Z_ARRVAL_P(instances), name);
        if (existing && Z_TYPE_P(existing) == IS_OBJECT) {
            zval close_ret;
            gene_factory_call(existing, "close", sizeof("close") - 1, NULL, &close_ret);
            zval_ptr_dtor(&close_ret);
        }
    } else {
        zval arr;
        array_init(&arr);
        zend_update_static_property(gene_redis_pool_ce,
                                     ZEND_STRL(GENE_REDIS_POOL_PROPERTY_INSTANCES), &arr);
        zval_ptr_dtor(&arr);
        instances = zend_read_static_property(gene_redis_pool_ce,
                                               ZEND_STRL(GENE_REDIS_POOL_PROPERTY_INSTANCES), 1);
    }

    instances = zend_read_static_property(gene_redis_pool_ce,
                                           ZEND_STRL(GENE_REDIS_POOL_PROPERTY_INSTANCES), 1);
    if (!instances || Z_TYPE_P(instances) != IS_ARRAY) {
        zval arr;
        array_init(&arr);
        zend_update_static_property(gene_redis_pool_ce,
                                     ZEND_STRL(GENE_REDIS_POOL_PROPERTY_INSTANCES), &arr);
        zval_ptr_dtor(&arr);
        instances = zend_read_static_property(gene_redis_pool_ce,
                                               ZEND_STRL(GENE_REDIS_POOL_PROPERTY_INSTANCES), 1);
    }

    /* Construct the new pool object */
    zval new_pool, params_arr, construct_ret;
    object_init_ex(&new_pool, gene_redis_pool_ce);

    array_init(&params_arr);
    Z_TRY_ADDREF(merged_config);
    add_next_index_zval(&params_arr, &merged_config);

    gene_factory_call(&new_pool, "__construct", sizeof("__construct") - 1, &params_arr, &construct_ret);
    zval_ptr_dtor(&construct_ret);
    zval_ptr_dtor(&params_arr);
    zval_ptr_dtor(&merged_config);

    instances = zend_read_static_property(gene_redis_pool_ce,
                                           ZEND_STRL(GENE_REDIS_POOL_PROPERTY_INSTANCES), 1);
    if (!instances || Z_TYPE_P(instances) != IS_ARRAY) {
        zval arr;
        array_init(&arr);
        zend_update_static_property(gene_redis_pool_ce,
                                     ZEND_STRL(GENE_REDIS_POOL_PROPERTY_INSTANCES), &arr);
        zval_ptr_dtor(&arr);
        instances = zend_read_static_property(gene_redis_pool_ce,
                                               ZEND_STRL(GENE_REDIS_POOL_PROPERTY_INSTANCES), 1);
    }

    /* Register in the static instances registry */
    if (instances && Z_TYPE_P(instances) == IS_ARRAY) {
        Z_TRY_ADDREF(new_pool);
        zend_hash_update(Z_ARRVAL_P(instances), name, &new_pool);
        /* [GENE_PERF:2026-04-27] mirror into C-layer cache for fast lookups. */
        gene_redis_pool_named_cache_put(name, Z_OBJ(new_pool));
    }

    RETURN_ZVAL(&new_pool, 1, 1);
}
/* }}} */

/*
 * {{{ public static Gene\Cache\RedisPool::getInstance(string $name): ?self
 */
PHP_METHOD(gene_redis_pool, getInstance)
{
    zend_string *name;
    if (zend_parse_parameters(ZEND_NUM_ARGS(), "S", &name) == FAILURE) {
        RETURN_NULL();
    }
    /* [GENE_PERF:2026-04-27] fast path �� C-layer cache hit returns the
     * borrowed object directly (one hash find, no PHP property read). */
    {
        zend_object *cached = gene_redis_pool_named_cache_get(name);
        if (EXPECTED(cached)) {
            GC_ADDREF(cached);
            RETURN_OBJ(cached);
        }
    }
    zval *instances = zend_read_static_property(gene_redis_pool_ce,
                                                  ZEND_STRL(GENE_REDIS_POOL_PROPERTY_INSTANCES), 1);
    if (instances && Z_TYPE_P(instances) == IS_ARRAY) {
        zval *pool = zend_hash_find(Z_ARRVAL_P(instances), name);
        if (pool && Z_TYPE_P(pool) == IS_OBJECT) {
            RETURN_ZVAL(pool, 1, 0);
        }
    }
    RETURN_NULL();
}
/* }}} */

/*
 * {{{ public Gene\Cache\RedisPool::get(): ?Redis
 *
 * Borrow a Redis connection:
 *   1. Non-blocking pop from idle channel �� PING verify.
 *   2. currentCount < max  �� atomically reserve slot, create new connection.
 *   3. At max              �� block up to waitTimeout for a return.
 *   4. Timeout             �� create overflow connection (count > max).
 *      Overflow connections are auto-discarded in put(), shrinking back to max.
 * Returns null only when overflow creation itself fails.
 */
/* Keep strong identities in a private property visible to the GC. */
static HashTable *rpool_loans(zval *self) {
    zval *loans = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self), ZEND_STRL("borrowed"), 1, NULL);
    if (Z_TYPE_P(loans) != IS_ARRAY) array_init(loans);
    SEPARATE_ARRAY(loans);
    return Z_ARRVAL_P(loans);
}

static void rpool_lend(zval *self, zval *redis) {
    Z_ADDREF_P(redis);
    zend_hash_index_update(rpool_loans(self), Z_OBJ_HANDLE_P(redis), redis);
}

static bool rpool_take_back(zval *self, zval *redis) {
    HashTable *loans = rpool_loans(self);
    zval *loan = zend_hash_index_find(loans, Z_OBJ_HANDLE_P(redis));
    if (!loan || Z_TYPE_P(loan) != IS_OBJECT || Z_OBJ_P(loan) != Z_OBJ_P(redis)) return false;
    zend_hash_index_del(loans, Z_OBJ_HANDLE_P(redis));
    return true;
}

/* Only atomic clients on DB 0 with a normal PONG can re-enter the idle list.
 * A queued reply, subscription response or unknown driver fails closed. */
static bool rpool_reusable(zval *redis) {
    static const char *checks[] = {"getmode", "getdbnum", "ping"};
    for (int i = 0; i < 3; i++) {
        zval ret;
        ZVAL_UNDEF(&ret);
        if (!zend_hash_str_exists(&Z_OBJCE_P(redis)->function_table, checks[i], strlen(checks[i]))) return false;
        gene_factory_call(redis, (char *)checks[i], strlen(checks[i]), NULL, &ret);
        bool valid = i < 2 ? Z_TYPE(ret) == IS_LONG && Z_LVAL(ret) == 0 :
            Z_TYPE(ret) == IS_TRUE || (Z_TYPE(ret) == IS_STRING &&
            (zend_string_equals_literal(Z_STR(ret), "+PONG") || zend_string_equals_literal(Z_STR(ret), "PONG")));
        zval_ptr_dtor(&ret);
        if (EG(exception)) { zend_clear_exception(); return false; }
        if (!valid) return false;
    }
    return true;
}

PHP_METHOD(gene_redis_pool, get)
{
    zval *self    = getThis();
    if (!rpool_pid_valid(self)) RETURN_NULL();
    zval *channel = NULL;
    zend_long retries    = 0;
    zend_long max_retries;

    if (rpool_is_closed(self)) {
        RETURN_NULL();
    }

    channel = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                  ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CHANNEL), 1, NULL);
    if (!channel || Z_TYPE_P(channel) != IS_OBJECT) {
        RETURN_NULL();
    }

    max_retries = rpool_get_max(self) + 2;

    while (retries < max_retries) {

        /* 1. Non-blocking pop from idle queue */
        {
            zval conn;
            zend_long last_used;
            if (rpool_idle_pop(GENE_RPOOL_OBJ(self), &conn, &last_used)) {
                if (rpool_is_closed(self)) {
                    zval_ptr_dtor(&conn);
                    RETURN_NULL();
                }
                if (Z_TYPE(conn) == IS_OBJECT) {
                    /* Skip liveness check - dead connections are handled
                     * by the caller (catch - remove - re-get) and by
                     * the periodic recycleIdle() timer. */
                    rpool_lend(self, &conn);
                    RETVAL_ZVAL(&conn, 0, 0);
                    return;
                }
                zval_ptr_dtor(&conn);
                retries++;
                continue;
            }
            GENE_G(redis_pool_idle_miss)++;
        }
        /* 2. Below max: atomically reserve a slot then create */
        {
            zend_long new_count;
            if (rpool_is_closed(self)) {
                RETURN_NULL();
            }
            new_count = rpool_increment_count_get(self);
            if (rpool_is_closed(self)) {
                rpool_decrement_count_unchecked(self);
                RETURN_NULL();
            }
            if (new_count <= rpool_get_max(self)) {
                zval conn;
                rpool_create_connection(self, &conn);
                if (rpool_is_closed(self)) {
                    zval *live_channel = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CHANNEL), 1, NULL);
                    if (Z_TYPE(conn) == IS_OBJECT) zval_ptr_dtor(&conn);
                    if (live_channel && Z_TYPE_P(live_channel) == IS_OBJECT) rpool_decrement_count_unchecked(self);
                    RETURN_NULL();
                }
                if (Z_TYPE(conn) == IS_OBJECT) {
                    rpool_lend(self, &conn);
                    RETURN_ZVAL(&conn, 0, 0);
                }
                rpool_decrement_count_unchecked(self);
                retries++;
                continue;
            }
            /* Over max �� roll back the reservation */
            rpool_decrement_count_unchecked(self);
        }

        /* 3. At max: block until a connection is returned or timeout */
        {
            zval item;
            gene_redis_pool_object *po = GENE_RPOOL_OBJ(self);
            bool got_item = 0;
            po->waiters++;
            zend_try {
                got_item = rpool_channel_pop(channel, rpool_get_wait_timeout(self), &item);
            } zend_catch {
                /* close() resets waiters to 0 while we are parked, so the
                 * paired decrement must not underflow into negatives. */
                if (po->waiters > 0) po->waiters--;
                zend_bailout();
            } zend_end_try();
            if (po->waiters > 0) po->waiters--;
            if (got_item) {
                if (rpool_is_closed(self)) {
                    zval_ptr_dtor(&item);
                    RETURN_NULL();
                }
                if (Z_TYPE(item) == IS_ARRAY) {
                    /* [GENE_PERF:2026-04-27] packed indexed array: idx 0 = conn */
                    zval *conn = zend_hash_index_find(Z_ARRVAL(item), 0);
                    if (conn && Z_TYPE_P(conn) == IS_OBJECT) {
                        rpool_lend(self, conn);
                        RETVAL_ZVAL(conn, 1, 0);
                        zval_ptr_dtor(&item);
                        return;
                    }
                }
                zval_ptr_dtor(&item);
                retries++;
                continue;
            }

            if (rpool_is_closed(self)) {
                RETURN_NULL();
            }
            /* Timeout �� create overflow connection to prevent caller exception */
            GENE_G(redis_pool_get_timeout)++;
            if (rpool_is_closed(self)) {
                RETURN_NULL();
            }
            {
                zend_long overflow_cap = rpool_get_max_overflow(self);
                zend_long reserved = rpool_increment_count_get(self);
                if (rpool_is_closed(self)) {
                    rpool_decrement_count_unchecked(self);
                    RETURN_NULL();
                }
                zend_long cap_max = rpool_get_max(self);
                /* reserved - max avoids signed overflow of max + maxOverflow. */
                if (overflow_cap >= 0 && reserved > cap_max && reserved - cap_max > overflow_cap) {
                    rpool_decrement_count_unchecked(self);
                    php_error_docref(NULL, E_WARNING,
                        "Gene\\Cache\\RedisPool: pool exhausted "
                        "(max=%ld, maxOverflow=%ld), overflow rejected",
                        (long)rpool_get_max(self), (long)overflow_cap);
                    RETURN_NULL();
                }
            }
            {
                zval overflow;
                rpool_create_connection(self, &overflow);
                if (rpool_is_closed(self)) {
                    zval *live_channel = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self), ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CHANNEL), 1, NULL);
                    if (Z_TYPE(overflow) == IS_OBJECT) zval_ptr_dtor(&overflow);
                    if (live_channel && Z_TYPE_P(live_channel) == IS_OBJECT) rpool_decrement_count_unchecked(self);
                    RETURN_NULL();
                }
                if (Z_TYPE(overflow) == IS_OBJECT) {
                    php_error_docref(NULL, E_NOTICE,
                        "Gene\\Cache\\RedisPool: pool exhausted "
                        "(max=%ld, current=%ld), overflow connection created",
                        (long)rpool_get_max(self), (long)rpool_get_count(self));
                    rpool_lend(self, &overflow);
                    RETURN_ZVAL(&overflow, 0, 0);
                }
                rpool_decrement_count(self);
            }
            RETURN_NULL();
        }
    }

    RETURN_NULL();
}
/* }}} */

/*
 * {{{ public Gene\Cache\RedisPool::put(Redis $redis): void
 *
 * Return a borrowed connection to the pool.
 * Handles: pool closed, dead connection, overflow shrink, normal return.
 */
PHP_METHOD(gene_redis_pool, put)
{
    zval *redis = NULL, *self = getThis();
    zval *channel;

    if (zend_parse_parameters(ZEND_NUM_ARGS(), "o", &redis) == FAILURE) {
        return;
    }

    if (!rpool_pid_valid(self)) return;
    if (!rpool_take_back(self, redis)) return;
    if (rpool_is_closed(self)) {
        /* [GENE_FIX:2026-09-21] Mirrors db/pool.c: a connection handed back
         * while close() is still draining must release its slot, otherwise
         * currentCount stays pinned at max, close()'s wait loop burns the
         * whole waitTimeout and stats() keeps reporting it in-use. The
         * live-channel guard prevents a post-close put() (channel nulled,
         * count force-reset to 0) from going negative. */
        zval *live_channel = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                                 ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CHANNEL), 1, NULL);
        if (live_channel && Z_TYPE_P(live_channel) == IS_OBJECT) {
            rpool_decrement_count(self);
        }
        return;
    }

    channel = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                  ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CHANNEL), 1, NULL);
    if (!channel || Z_TYPE_P(channel) != IS_OBJECT) {
        rpool_decrement_count(self);
        return;
    }

    if (!rpool_reusable(redis)) {
        if (!rpool_is_closed(self) || rpool_get_count(self) > 0) rpool_decrement_count(self);
        return;
    }
    if (rpool_is_closed(self)) {
        if (rpool_get_count(self) > 0) rpool_decrement_count(self);
        return;
    }

    /* Auto-shrink overflow with the decrement symmetric to the successful
     * reservation/overflow increment. Pool objects are PID-bound. */
    if (rpool_get_count(self) > rpool_get_max(self)) {
        rpool_decrement_count(self);
        return;
    }
        {
        gene_redis_pool_object *po = GENE_RPOOL_OBJ(self);
        if (po->waiters > 0) {
            /* A coroutine is blocked in Channel::pop() - hand the connection
             * over through the channel so it wakes immediately. */
            bool pushed = rpool_channel_push(channel, redis);
            if (rpool_is_closed(self)) return;
            if (!pushed) {
                po->waiters = 0;
                rpool_idle_push(po, redis, (zend_long)time(NULL));
            }
        } else {
            rpool_idle_push(po, redis, (zend_long)time(NULL));
        }
    }
}
/* }}} */

/*
 * {{{ public Gene\Cache\RedisPool::remove(): void
 * Caller discarded a borrowed connection (e.g. it died mid-use).
 * Decrements the pool count without a PING �� the caller already knows it's dead.
 */
PHP_METHOD(gene_redis_pool, remove)
{
    zval *self = getThis();
    if (!rpool_pid_valid(self)) return;
    zval *redis = NULL;
    if (zend_parse_parameters(ZEND_NUM_ARGS(), "|o", &redis) == FAILURE) return;
    if (!redis) {
        HashTable *loans = rpool_loans(self);
        if (zend_hash_num_elements(loans) != 1) return;
        ZEND_HASH_FOREACH_VAL(loans, redis) { break; } ZEND_HASH_FOREACH_END();
    }
    if (!redis || !rpool_take_back(self, redis)) return;
    if (rpool_is_closed(self)) {
        /* Same accounting rule as put(): release the slot while close() is
         * draining, but stay a no-op once the channel has been nulled. */
        zval *live_channel = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                                 ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CHANNEL), 1, NULL);
        if (live_channel && Z_TYPE_P(live_channel) == IS_OBJECT) {
            rpool_decrement_count(self);
        }
        return;
    }
    rpool_decrement_count(self);
}
/* }}} */

/*
 * {{{ public Gene\Cache\RedisPool::close(): void
 *
 * Two-phase shutdown:
 *   Mark closed + stop timer.
 *   (Coroutine only)
 *     a) drain idle connections;
 *     b) wait briefly for in-flight connections;
 *     c) Channel::close() �� wakes blocked get() coroutines with false;
 *     d) force-reset count.
 */
PHP_METHOD(gene_redis_pool, close)
{
    zval *self = getThis();
    if (!rpool_pid_valid(self)) return;
    GENE_RPOOL_OBJ(self)->waiters = 0;

    if (!rpool_is_closed(self)) {
        zend_update_property_bool(gene_redis_pool_ce, gene_strip_obj(self),
                                   ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CLOSED), 1);
        rpool_stop_timer(self);
    }

    zval *channel = zend_read_property(gene_redis_pool_ce, gene_strip_obj(self),
                                        ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CHANNEL), 1, NULL);
    if (channel && Z_TYPE_P(channel) == IS_OBJECT) {
        if (rpool_in_coroutine()) {
                        /* a1) drain the C-layer idle stack */
            {
                zval conn;
                zend_long ts;
                gene_redis_pool_object *po = GENE_RPOOL_OBJ(self);
                while (rpool_idle_pop(po, &conn, &ts)) {
                    rpool_decrement_count(self);
                    zval_ptr_dtor(&conn);
                }
            }
            /* a2) drain any stragglers pushed to the channel for woken waiters */
            while (!rpool_channel_is_empty(channel)) {
                zval item;
                if (!rpool_channel_pop(channel, 0.001, &item)) break;
                rpool_decrement_count(self);
                zval_ptr_dtor(&item);
            }

            /* b) wait briefly for in-flight connections */
            if (rpool_get_count(self) > 0) {
                double    wait      = rpool_get_wait_timeout(self);
                if (wait > 3.0) wait = 3.0;
                if (wait < 0.1) wait = 0.1;
                zend_long rounds     = 0;
                zend_long max_rounds = (zend_long)(wait / 0.05);
                if (max_rounds < 1) max_rounds = 1;

                while (rpool_get_count(self) > 0 && rounds < max_rounds) {
                    zval item;
                    if (rpool_channel_pop(channel, 0.05, &item)) {
                        rpool_decrement_count(self);
                        zval_ptr_dtor(&item);
                    } else {
                        rounds++;
                    }
                }
            }

            /* c) close channel �� wakes any remaining blocked get() coroutines */
            zval close_rv;
            static zend_function *fn_ch_close = NULL;
            zend_function *close_func = RPOOL_OBJ_METHOD_CACHED(channel, fn_ch_close, "close");
            ZVAL_UNDEF(&close_rv);
            if (EXPECTED(close_func)) {
                zend_call_known_function(close_func, Z_OBJ_P(channel), Z_OBJCE_P(channel), &close_rv, 0, NULL, NULL);
            }
            if (!Z_ISUNDEF(close_rv)) zval_ptr_dtor(&close_rv);
        }
        /* d) force-reset count; in-use connections self-discard via put() */
        zend_hash_clean(rpool_loans(self));
        rpool_set_count(self, 0);

        /* [GENE_FIX:2026-04-27] Null the channel property NOW so its refcount
         * drops to 0 and any remaining Redis objects inside it are released
         * within the worker's lifetime, not at process exit. Critical when
         * close() is called from non-coroutine workerStop where channel drain
         * was skipped. Mirrors the [GENE_FIX:2026-04-26] in db/pool.c. */
        zend_update_property_null(gene_redis_pool_ce, gene_strip_obj(self),
            ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CHANNEL));
    }
}
/* }}} */

/*
 * {{{ public static Gene\Cache\RedisPool::closeAll(): void
 *
 * Two-phase shutdown of every named pool:
 *   Phase 1: mark all pools closed + stop all timers (prevents new borrows).
 *   Phase 2: drain and close each pool's channel.
 * Clears the static instances registry.
 */
PHP_METHOD(gene_redis_pool, closeAll)
{
    zval *instances = zend_read_static_property(gene_redis_pool_ce,
                                                  ZEND_STRL(GENE_REDIS_POOL_PROPERTY_INSTANCES), 1);
    if (instances && Z_TYPE_P(instances) == IS_ARRAY) {
        zval *pool;

        /* Phase 1 */
        ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(instances), pool) {
            if (Z_TYPE_P(pool) == IS_OBJECT && rpool_pid_valid(pool) && !rpool_is_closed(pool)) {
                zend_update_property_bool(gene_redis_pool_ce, gene_strip_obj(pool),
                                           ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CLOSED), 1);
                rpool_stop_timer(pool);
            }
        } ZEND_HASH_FOREACH_END();

        /* Phase 2 */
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

    /* [GENE_PERF:2026-04-27] Clear C-layer cache before dropping the
     * instances array (which owns refcounts on the pool objects). */
    gene_redis_pool_named_cache_clear();

    zval empty;
    array_init(&empty);
    zend_update_static_property(gene_redis_pool_ce,
                                 ZEND_STRL(GENE_REDIS_POOL_PROPERTY_INSTANCES), &empty);
    zval_ptr_dtor(&empty);
}
/* }}} */

/*
 * {{{ public static Gene\Cache\RedisPool::stopTimers(): void
 *
 * Lightweight: only clears idle-recycler timers without draining channels.
 * Designed for Swoole's onWorkerExit so the event loop can exit cleanly.
 * closeAll() should still be called from onWorkerStop for full cleanup.
 */
PHP_METHOD(gene_redis_pool, stopTimers)
{
    zval *instances = zend_read_static_property(gene_redis_pool_ce,
                                                  ZEND_STRL(GENE_REDIS_POOL_PROPERTY_INSTANCES), 1);
    if (instances && Z_TYPE_P(instances) == IS_ARRAY) {
        zval *pool;
        ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(instances), pool) {
            if (Z_TYPE_P(pool) == IS_OBJECT && rpool_pid_valid(pool)) {
                rpool_stop_timer(pool);
            }
        } ZEND_HASH_FOREACH_END();
    }
}
/* }}} */

/*
 * {{{ public Gene\Cache\RedisPool::recycleIdle(): void
 * Timer callback �� runs inside a Swoole coroutine.
 */
PHP_METHOD(gene_redis_pool, recycleIdle)
{
    zend_long timer_id = 0;
    ZEND_PARSE_PARAMETERS_START(0, 1)
        Z_PARAM_OPTIONAL
        Z_PARAM_LONG(timer_id)
    ZEND_PARSE_PARAMETERS_END();
    (void)timer_id;
    rpool_recycle_idle(getThis());
}
/* }}} */

/*
 * {{{ public Gene\Cache\RedisPool::stats(): array
 */
PHP_METHOD(gene_redis_pool, stats)
{
    zval *self    = getThis();
    if (!rpool_pid_valid(self)) RETURN_FALSE;
    zend_long count = rpool_get_count(self);
    zend_long idle  = rpool_idle_count(GENE_RPOOL_OBJ(self));
    zend_long max      = rpool_get_max(self);
    zend_long overflow = (count > max) ? (count - max) : 0;

    array_init(return_value);
    add_assoc_long(return_value,  "total",    count);
    add_assoc_long(return_value,  "idle",     idle);
    add_assoc_long(return_value,  "using",    count - idle);
    add_assoc_long(return_value,  "overflow", overflow);
    add_assoc_long(return_value,  "min",      rpool_get_min(self));
    add_assoc_long(return_value,  "max",      max);
    add_assoc_bool(return_value,  "closed",   rpool_is_closed(self));
}
/* }}} */

/*
 * {{{ public Gene\Cache\RedisPool::__destruct()
 */
PHP_METHOD(gene_redis_pool, __destruct)
{
    zval *self = getThis();
    if (!rpool_is_closed(self)) {
        zval close_ret;
        gene_factory_call(self, "close", sizeof("close") - 1, NULL, &close_ret);
        zval_ptr_dtor(&close_ret);
    }
}
/* }}} */

/*
 * Borrow a Redis connection from a named RedisPool instance and store it on $self.
 *
 * Reads config[$pool_key] as the pool name, calls RedisPool::getInstance($name),
 * then pool->get().  On success stores pool ref in $self->$pool_key and the
 * borrowed Redis object in $self->$obj_key.
 *
 * Returns true  �� pool mode active, connection stored on self.
 * Returns false �� not pool mode (config key absent / not Swoole) or pool not found.
 */
bool gene_redis_pool_get(zend_class_entry *redis_ce, zval *self, zval *config,
    const char *pool_key, size_t pool_key_len,
    const char *obj_key,  size_t obj_key_len)
{
    if (config == NULL || Z_TYPE_P(config) != IS_ARRAY) return 0;

    zval *pool_name = zend_hash_str_find(Z_ARRVAL_P(config), pool_key, pool_key_len);
    if (!pool_name || Z_TYPE_P(pool_name) != IS_STRING || GENE_G(runtime_type) < 2) {
        return 0;
    }

    /* [GENE_PERF:2026-04-27] Fast path �� direct C-layer cache lookup skips
     * RedisPool::getInstance() entirely (no PHP frame, no static-property read,
     * no call_user_function). */
    zval pool_obj;
    ZVAL_UNDEF(&pool_obj);
    {
        zend_object *cached = gene_redis_pool_named_cache_get(Z_STR_P(pool_name));
        if (EXPECTED(cached)) {
            GC_ADDREF(cached);
            ZVAL_OBJ(&pool_obj, cached);
        } else {
            /* Slow path: call RedisPool::getInstance($name) directly. */
            zend_function *fn_gi = rpool_method(&fn_rpool_getinstance, ZEND_STRL("getinstance"));
            if (UNEXPECTED(!fn_gi)) {
                return 0;
            }
            zval gi_args[1];
            ZVAL_COPY(&gi_args[0], pool_name);
            zend_call_known_function(fn_gi, NULL, gene_redis_pool_ce, &pool_obj, 1, gi_args, NULL);
            zval_ptr_dtor(&gi_args[0]);
        }
    }

    if (Z_TYPE(pool_obj) == IS_OBJECT) {
        zval redis_conn;
        ZVAL_UNDEF(&redis_conn);
        zend_function *fn_get = rpool_method(&fn_rpool_get, ZEND_STRL("get"));
        if (EXPECTED(fn_get)) {
            zend_call_known_function(fn_get, Z_OBJ(pool_obj), gene_redis_pool_ce, &redis_conn, 0, NULL, NULL);
        }

        if (Z_TYPE(redis_conn) == IS_OBJECT) {
            /* Store pool ref ONLY after successful get().
             * Storing it before would make __destruct try to return a null
             * connection to the pool, corrupting the connection count. */
            zend_update_property(redis_ce, gene_strip_obj(self),
                                  pool_key, pool_key_len, &pool_obj);
            zend_update_property(redis_ce, gene_strip_obj(self),
                                  obj_key, obj_key_len, &redis_conn);
            zval_ptr_dtor(&redis_conn);
            zval_ptr_dtor(&pool_obj);
            return 1;
        }
        zval_ptr_dtor(&redis_conn);
        /* [GENE_FIX:2026-12-06] Same rule as gene_pool_get_pdo: a refused
         * borrow under an explicit maxOverflow cap (or a pending exception)
         * must not fall back to an unpooled direct connection. */
        if (EG(exception) || (!rpool_is_closed(&pool_obj) && rpool_get_max_overflow(&pool_obj) >= 0)) {
            if (!EG(exception)) {
                zend_throw_exception_ex(NULL, 0,
                    "Gene\\Cache\\RedisPool '%s': no connection available (maxOverflow cap reached), direct-connect fallback refused",
                    Z_STRVAL_P(pool_name));
            }
            zval_ptr_dtor(&pool_obj);
            return 1;
        }
    }
    zval_ptr_dtor(&pool_obj);
    return 0;
}

/*
 * re-use of the connection during the coroutine yield inside channel->push().
 * The pool property ($pool_key) is intentionally kept so that:
 *   - subsequent commands can detect pool mode and re-borrow;
 *   - __destruct double-return is prevented by checking obj_key == null.
 */
void gene_redis_pool_return(zend_class_entry *redis_ce, zval *self,
    const char *pool_key, size_t pool_key_len,
    const char *obj_key,  size_t obj_key_len)
{
    zval *pool = zend_read_property(redis_ce, gene_strip_obj(self),
                                     pool_key, pool_key_len, 1, NULL);
    zend_ulong obj_handle = self ? (zend_ulong)Z_OBJ_HANDLE_P(self) : 0;
    if (pool && Z_TYPE_P(pool) == IS_OBJECT) {
        zval *redis_obj = zend_read_property(redis_ce, gene_strip_obj(self),
                                              obj_key, obj_key_len, 1, NULL);
        if (redis_obj && Z_TYPE_P(redis_obj) == IS_OBJECT) {
            zval obj_copy;
            ZVAL_COPY(&obj_copy, redis_obj);
            /* Null BEFORE put() �� prevents re-use during coroutine yield */
            zend_update_property_null(redis_ce, gene_strip_obj(self),
                                       obj_key, obj_key_len);

            /* [GENE_PERF:2026-04-27] Direct call via cached fn ptr. */
            zend_function *fn_put = rpool_method(&fn_rpool_put, ZEND_STRL("put"));
            zval retval, args[1];
            ZVAL_COPY_VALUE(&args[0], &obj_copy);
            ZVAL_UNDEF(&retval);
            if (EXPECTED(fn_put)) {
                zend_call_known_function(fn_put, Z_OBJ_P(pool), gene_redis_pool_ce, &retval, 1, args, NULL);
            }
            zval_ptr_dtor(&obj_copy);
            if (!Z_ISUNDEF(retval)) zval_ptr_dtor(&retval);
        } else {
            /* Already returned �� just ensure property is null */
            zend_update_property_null(redis_ce, gene_strip_obj(self),
                                       obj_key, obj_key_len);
        }
    }
}

/*
 * Notify the pool that a dead connection is being discarded (no PING check).
 * Decrements the pool count so a new connection slot becomes available.
 * Does NOT clear the pool reference property �� caller clears obj_key separately.
 */
void gene_redis_pool_notify_remove(zend_class_entry *redis_ce, zval *self,
    const char *pool_key, size_t pool_key_len)
{
    zval *pool = zend_read_property(redis_ce, gene_strip_obj(self),
                                     pool_key, pool_key_len, 1, NULL);
    if (pool && Z_TYPE_P(pool) == IS_OBJECT) {
        /* [GENE_PERF:2026-04-27] Direct call via cached fn ptr. */
        zend_function *fn_rm = rpool_method(&fn_rpool_remove, ZEND_STRL("remove"));
        zval retval;
        ZVAL_UNDEF(&retval);
        if (EXPECTED(fn_rm)) {
            zval *conn = zend_read_property(redis_ce, gene_strip_obj(self), ZEND_STRL("obj"), 1, NULL);
            if (conn && Z_TYPE_P(conn) == IS_OBJECT)
                zend_call_known_function(fn_rm, Z_OBJ_P(pool), gene_redis_pool_ce, &retval, 1, conn, NULL);
        }
        if (!Z_ISUNDEF(retval)) zval_ptr_dtor(&retval);
    }
}

/* ====================== Method table ====================== */

ZEND_BEGIN_ARG_INFO_EX(gene_rpool_remove_args, 0, 0, 0)
    ZEND_ARG_INFO(0, redis)
ZEND_END_ARG_INFO()
PHP_METHOD(gene_redis_pool, __clone) {}

const zend_function_entry gene_redis_pool_methods[] = {
    PHP_ME(gene_redis_pool, __construct,  gene_redis_pool_construct_arginfo,     ZEND_ACC_PUBLIC)
    PHP_ME(gene_redis_pool, __clone,      gene_redis_pool_void_arginfo,          ZEND_ACC_PRIVATE)
    PHP_ME(gene_redis_pool, __destruct,   gene_redis_pool_void_arginfo,          ZEND_ACC_PUBLIC)
    PHP_ME(gene_redis_pool, create,       gene_redis_pool_create_arginfo,        ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
    PHP_ME(gene_redis_pool, getInstance,  gene_redis_pool_get_instance_arginfo,  ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
    PHP_ME(gene_redis_pool, get,          gene_redis_pool_void_arginfo,          ZEND_ACC_PUBLIC)
    PHP_ME(gene_redis_pool, put,          gene_redis_pool_put_arginfo,           ZEND_ACC_PUBLIC)
    PHP_ME(gene_redis_pool, remove,       gene_rpool_remove_args,          ZEND_ACC_PUBLIC)
    PHP_ME(gene_redis_pool, close,        gene_redis_pool_void_arginfo,          ZEND_ACC_PUBLIC)
    PHP_ME(gene_redis_pool, closeAll,     gene_redis_pool_void_arginfo,          ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
    PHP_ME(gene_redis_pool, stopTimers,   gene_redis_pool_void_arginfo,          ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
    PHP_ME(gene_redis_pool, recycleIdle,  gene_redis_pool_recycle_idle_arginfo,  ZEND_ACC_PUBLIC)
    PHP_ME(gene_redis_pool, stats,        gene_redis_pool_void_arginfo,          ZEND_ACC_PUBLIC)
    {NULL, NULL, NULL}
};

/* ====================== MINIT ====================== */

GENE_MINIT_FUNCTION(redis_pool)
{
    zend_class_entry redis_pool_ce;
    GENE_INIT_CLASS_ENTRY(redis_pool_ce,
                           "Gene_Cache_RedisPool",
                           "Gene\\Cache\\RedisPool",
                           gene_redis_pool_methods);
    gene_redis_pool_ce = zend_register_internal_class_ex(&redis_pool_ce, NULL);
    gene_redis_pool_ce->create_object = gene_rpool_create_object;
    memcpy(&gene_redis_pool_handlers, zend_get_std_object_handlers(), sizeof(zend_object_handlers));
    gene_redis_pool_handlers.offset = offsetof(gene_redis_pool_object, std);
    gene_redis_pool_handlers.free_obj = gene_rpool_free_object;
    gene_redis_pool_handlers.get_gc = gene_rpool_get_gc;
    gene_redis_pool_handlers.clone_obj = NULL;
    gene_redis_pool_ce->ce_flags |= ZEND_ACC_FINAL | ZEND_ACC_NOT_SERIALIZABLE;
#if PHP_VERSION_ID >= 80200
    gene_redis_pool_ce->ce_flags |= ZEND_ACC_ALLOW_DYNAMIC_PROPERTIES;
#endif

    zend_declare_property_null(gene_redis_pool_ce, ZEND_STRL("borrowed"), ZEND_ACC_PRIVATE);
    zend_declare_property_null(gene_redis_pool_ce,
        ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CHANNEL),   ZEND_ACC_PROTECTED);
    zend_declare_property_null(gene_redis_pool_ce,
        ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CONFIG),    ZEND_ACC_PROTECTED);
    zend_declare_property_long(gene_redis_pool_ce,
        ZEND_STRL(GENE_REDIS_POOL_PROPERTY_MIN),    1,   ZEND_ACC_PROTECTED);
    zend_declare_property_long(gene_redis_pool_ce,
        ZEND_STRL(GENE_REDIS_POOL_PROPERTY_MAX),    64,  ZEND_ACC_PROTECTED);
    zend_declare_property_long(gene_redis_pool_ce,
        ZEND_STRL(GENE_REDIS_POOL_PROPERTY_IDLE_TIME), 60, ZEND_ACC_PROTECTED);
    zend_declare_property_double(gene_redis_pool_ce,
        ZEND_STRL(GENE_REDIS_POOL_PROPERTY_WAIT_TIME), 3.0, ZEND_ACC_PROTECTED);
    zend_declare_property_long(gene_redis_pool_ce,
        ZEND_STRL(GENE_REDIS_POOL_PROPERTY_MAX_OVERFLOW), -1, ZEND_ACC_PROTECTED);
    zend_declare_property_null(gene_redis_pool_ce,
        ZEND_STRL(GENE_REDIS_POOL_PROPERTY_COUNT),     ZEND_ACC_PROTECTED);
    zend_declare_property_long(gene_redis_pool_ce,
        ZEND_STRL(GENE_REDIS_POOL_PROPERTY_TIMER_ID), 0, ZEND_ACC_PROTECTED);
    zend_declare_property_bool(gene_redis_pool_ce,
        ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CLOSED),  0, ZEND_ACC_PROTECTED);
    zend_declare_property_long(gene_redis_pool_ce,
        ZEND_STRL(GENE_REDIS_POOL_PROPERTY_CREATOR_PID), 0, ZEND_ACC_PROTECTED);

    /* Static instances registry */
    zend_declare_property_null(gene_redis_pool_ce,
        ZEND_STRL(GENE_REDIS_POOL_PROPERTY_INSTANCES),
        ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);

    return SUCCESS;
}

/* [GENE_FIX:2026-04-27] Module-shutdown safety net for the C-layer named-pool
 * cache. RedisPool::closeAll() already clears it during normal worker shutdown,
 * but if the user forgets (or process aborts before then), the static HashTable
 * would leak at process exit (visible in valgrind). Internal pointers borrowed
 * from the static instances array �� no per-entry destruction needed. */
GENE_MSHUTDOWN_FUNCTION(redis_pool)
{
    gene_redis_pool_named_cache_clear();
    return SUCCESS;
}

/*
 * Local variables:
 * tab-width: 4
 * c-basic-offset: 4
 * End:
 * vim600: noet sw=4 ts=4 fdm=marker
 * vim<600: noet sw=4 ts=4
 */