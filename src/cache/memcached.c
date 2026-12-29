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


#include "../gene.h"
#include "../common/common.h"
#include "../cache/memcached.h"
#include "../factory/factory.h"

zend_class_entry * gene_memcached_ce;

ZEND_BEGIN_ARG_INFO_EX(gene_memcached_construct_arginfo, 0, 0, 1)
	ZEND_ARG_INFO(0, config)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_memcached_incr_arginfo, 0, 0, 1)
	ZEND_ARG_INFO(0, key)
	ZEND_ARG_INFO(0, value)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_memcached_decr_arginfo, 0, 0, 1)
	ZEND_ARG_INFO(0, key)
	ZEND_ARG_INFO(0, value)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_memcached_get_arginfo, 0, 0, 1)
	ZEND_ARG_INFO(0, key)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_memcached_set_arginfo, 0, 0, 2)
	ZEND_ARG_INFO(0, key)
	ZEND_ARG_INFO(0, value)
	ZEND_ARG_INFO(0, ttl)
	ZEND_ARG_INFO(0, flag)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_memcached_add_arginfo, 0, 0, 2)
	ZEND_ARG_INFO(0, key)
	ZEND_ARG_INFO(0, value)
	ZEND_ARG_INFO(0, ttl)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_memcached_expire_arginfo, 0, 0, 2)
	ZEND_ARG_INFO(0, key)
	ZEND_ARG_INFO(0, ttl)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_memcached_call_arginfo, 0, 0, 2)
	ZEND_ARG_INFO(0, method)
	ZEND_ARG_INFO(0, params)
ZEND_END_ARG_INFO()

void gene_memcached_construct(zval *object, zval *persistent_id) /*{{{*/
{
    zval retval;
    zend_class_entry *ce = Z_OBJCE_P(object);
    zend_function *fn = ce->constructor;
    ZVAL_UNDEF(&retval);
    if (EXPECTED(fn)) {
        if (persistent_id) {
            zval params[] = { *persistent_id };
            zend_call_known_function(fn, Z_OBJ_P(object), ce, &retval, 1, params, NULL);
        } else {
            zend_call_known_function(fn, Z_OBJ_P(object), ce, &retval, 0, NULL, NULL);
        }
    }
    if (!Z_ISUNDEF(retval)) zval_ptr_dtor(&retval);
}/*}}}*/


void gene_memcached_getServerList(zval *object, zval *retval) /*{{{*/
{
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(object)->function_table, ZEND_STRL("getserverlist"));
    if (EXPECTED(fn)) {
        zend_call_known_function(fn, Z_OBJ_P(object), Z_OBJCE_P(object), retval, 0, NULL, NULL);
    }
}/*}}}*/


void gene_memcached_resetServerList(zval *object) /*{{{*/
{
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(object)->function_table, ZEND_STRL("resetserverlist"));
    if (EXPECTED(fn)) {
        zval retval;
        zend_call_known_function(fn, Z_OBJ_P(object), Z_OBJCE_P(object), &retval, 0, NULL, NULL);
        zval_ptr_dtor(&retval);
    }
}/*}}}*/


void gene_memcached_addServers(zval *object, zval *servers) /*{{{*/
{
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(object)->function_table, ZEND_STRL("addservers"));
	zval params[] = { *servers };
    if (EXPECTED(fn)) {
        zval retval;
        zend_call_known_function(fn, Z_OBJ_P(object), Z_OBJCE_P(object), &retval, 1, params, NULL);
        zval_ptr_dtor(&retval);
    }
}/*}}}*/

/* [GENE_FIX:2026-09-23 R5] Memcached protocol treats an expiration > 30
 * days (2592000 s) as an absolute Unix timestamp. A caller that means
 * "30+ days from now" (e.g. Session cookie_lifetime) would otherwise write
 * an instantly-expired key. Rewrite relative TTLs above the boundary to
 * now+ttl; values already past `now` are absolute timestamps — pass through. */
static zend_long gene_memcached_normalize_ttl(zend_long ttl)
{
	if (ttl > 2592000 && ttl < (zend_long)time(NULL)) {
		return (zend_long)time(NULL) + ttl;
	}
	return ttl;
}

/* [GENE_FIX:2026-09-23 S6] Normalize a ttl zval into `out` (IS_LONG).
 * Component config values can arrive as numeric strings — those still need
 * the >30d rewrite; anything else passes through untouched. */
static zend_bool gene_memcached_ttl_zval(zval *ttl, zval *out)
{
	zend_long v;
	if (Z_TYPE_P(ttl) == IS_LONG) {
		v = Z_LVAL_P(ttl);
	} else if (Z_TYPE_P(ttl) == IS_STRING &&
		is_numeric_string(Z_STRVAL_P(ttl), Z_STRLEN_P(ttl), &v, NULL, 0) == IS_LONG) {
		/* v holds the converted value */
	} else {
		return 0;
	}
	ZVAL_LONG(out, gene_memcached_normalize_ttl(v));
	return 1;
}

void gene_memcached_set(zval *object, zval *key, zval *value, zval *ttl, zval *retval) /*{{{*/
{
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(object)->function_table, ZEND_STRL("set"));
    zval params[3], ttl_norm;
    int num = 2;
    params[0] = *key;
    params[1] = *value;
    if (ttl) {
    	num = 3;
    	if (gene_memcached_ttl_zval(ttl, &ttl_norm)) {
    		params[2] = ttl_norm;
    	} else {
    		params[2] = *ttl;
    	}
    }
    if (EXPECTED(fn)) {
        zend_call_known_function(fn, Z_OBJ_P(object), Z_OBJCE_P(object), retval, num, params, NULL);
    }
}/*}}}*/

void gene_memcached_increment(zval *object, zval *key, zval *value, zval *retval) /*{{{*/
{
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(object)->function_table, ZEND_STRL("increment"));
	zval params[] = { *key, *value };
    if (EXPECTED(fn)) {
        zend_call_known_function(fn, Z_OBJ_P(object), Z_OBJCE_P(object), retval, 2, params, NULL);
    }
}/*}}}*/

void gene_memcached_get(zval *object, zval *key, zval *retval) /*{{{*/
{
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(object)->function_table, ZEND_STRL("get"));
    zval callback;
	ZVAL_NULL(&callback);
	zval params[] = { *key , callback};
    if (EXPECTED(fn)) {
        zend_call_known_function(fn, Z_OBJ_P(object), Z_OBJCE_P(object), retval, 2, params, NULL);
    }
	zval_ptr_dtor(&callback);
}/*}}}*/

void gene_memcached_getMulti(zval *object, zval *key, zval *retval) /*{{{*/
{
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(object)->function_table, ZEND_STRL("getmulti"));
	zval params[] = { *key };
    if (EXPECTED(fn)) {
        zend_call_known_function(fn, Z_OBJ_P(object), Z_OBJCE_P(object), retval, 1, params, NULL);
    }
}/*}}}*/

void gene_memcached_decrement(zval *object, zval *key, zval *value, zval *retval) /*{{{*/
{
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(object)->function_table, ZEND_STRL("decrement"));
	zval params[] = { *key, *value };
    if (EXPECTED(fn)) {
        zend_call_known_function(fn, Z_OBJ_P(object), Z_OBJCE_P(object), retval, 2, params, NULL);
    }
}/*}}}*/

void gene_memcache_get(zval *object, zval *key, zval *retval) /*{{{*/
{
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(object)->function_table, ZEND_STRL("get"));
	zval params[] = { *key };
    if (EXPECTED(fn)) {
        zend_call_known_function(fn, Z_OBJ_P(object), Z_OBJCE_P(object), retval, 1, params, NULL);
    }
}/*}}}*/

void gene_memcache_set(zval *object, zval *key, zval *value, zval *ttl, zval *flag,zval *retval) /*{{{*/
{
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(object)->function_table, ZEND_STRL("set"));
    zval params[4],tmp_flag,ttl_norm;
    int num = 2;
    params[0] = *key;
    params[1] = *value;
	ZVAL_LONG(&tmp_flag, 0);
    if (ttl) {
    	if (flag == NULL) {
    		flag = &tmp_flag;
    	}
    	num = 4;
    	params[2] = *flag;
    	if (gene_memcached_ttl_zval(ttl, &ttl_norm)) {
    		params[3] = ttl_norm;
    	} else {
    		params[3] = *ttl;
    	}
    }
    if (EXPECTED(fn)) {
        zend_call_known_function(fn, Z_OBJ_P(object), Z_OBJCE_P(object), retval, num, params, NULL);
    }
    zval_ptr_dtor(&tmp_flag);
}/*}}}*/

void gene_memcached_setOptions(zval *object, zval *options) /*{{{*/
{
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(object)->function_table, ZEND_STRL("setoptions"));
	zval params[] = { *options };
    if (EXPECTED(fn)) {
        zval retval;
        zend_call_known_function(fn, Z_OBJ_P(object), Z_OBJCE_P(object), &retval, 1, params, NULL);
        zval_ptr_dtor(&retval);
    }
}/*}}}*/



bool initObj (zval * self, zval *config) {
	zval  *servers = NULL, *persistent = NULL, *options = NULL, *serializer = NULL;
	zval serverList, obj_object;

	if (config == NULL) {
		config =  zend_read_property(gene_memcached_ce, gene_strip_obj(self), ZEND_STRL(GENE_MEM_CONFIG), 1, NULL);
	}
	/* [GENE_FIX:2026-05-24] gene_lookup_class_str avoids the unsafe
	 * static zend_string* + zend_string_init_interned(...,1) pattern that
	 * dangles across requests under opcache.file_cache_only=1. Memcached is an
	 * internal class registered at MINIT, so the EG(class_table) fast
	 * path inside gene_lookup_class_str is a single hash hit. */
	zend_class_entry *obj_ptr = gene_lookup_class_str(ZEND_STRL("Memcached"));

	if (!obj_ptr) {
		php_error_docref(NULL, E_ERROR, "Memcached class not found, please install the Memcached extension.");
		return 0;
	}

	object_init_ex(&obj_object, obj_ptr);

	servers = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("servers"));

	if (servers == NULL || Z_TYPE_P(servers) != IS_ARRAY) {
		zval_ptr_dtor(&obj_object);
		php_error_docref(NULL, E_ERROR, "param servers must a array.");
		return 0;
	}

	serializer = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("serializer"));
	if (serializer && Z_TYPE_P(serializer) == IS_LONG) {
		zend_update_property_long(gene_memcached_ce, gene_strip_obj(self), ZEND_STRL(GENE_MEM_SERIALIZE), Z_LVAL_P(serializer));
	}

	persistent = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("persistent"));
	options = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("options"));
    gene_memcached_construct(&obj_object, persistent);
    if (options) {
    	gene_memcached_setOptions(&obj_object, options);
    }
    gene_memcached_getServerList(&obj_object, &serverList);
    if (Z_TYPE(serverList) != IS_ARRAY ||  zend_hash_num_elements(Z_ARRVAL(serverList)) != zend_hash_num_elements(Z_ARRVAL_P(servers))) {
        gene_memcached_resetServerList(&obj_object);
        gene_memcached_addServers(&obj_object, servers);
    }
    zval_ptr_dtor(&serverList);
    zend_update_property(gene_memcached_ce, gene_strip_obj(self), ZEND_STRL(GENE_MEM_OBJ), &obj_object);
    zval_ptr_dtor(&obj_object);
	return 1;
}

bool initObjWin (zval * self, zval *config) {
	zval  *servers = NULL, *element = NULL, *serializer = NULL;
	zval obj_object;

	if (config == NULL) {
		config =  zend_read_property(gene_memcached_ce, gene_strip_obj(self), ZEND_STRL(GENE_MEM_CONFIG), 1, NULL);
	}
	/* [GENE_FIX:2026-05-24] gene_lookup_class_str avoids the unsafe
	 * static zend_string* + zend_string_init_interned(...,1) pattern that
	 * dangles across requests under opcache.file_cache_only=1. Memcache is an
	 * internal class registered at MINIT, so the EG(class_table) fast
	 * path inside gene_lookup_class_str is a single hash hit. */
	zend_class_entry *obj_ptr = gene_lookup_class_str(ZEND_STRL("Memcache"));

	if (!obj_ptr) {
		php_error_docref(NULL, E_ERROR, "Memcache class not found, please install the Memcache extension.");
		return 0;
	}

	object_init_ex(&obj_object, obj_ptr);

	servers = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("servers"));

	if (servers == NULL || Z_TYPE_P(servers) != IS_ARRAY) {
		zval_ptr_dtor(&obj_object);
		php_error_docref(NULL, E_ERROR, "param servers must a array.");
		return 0;
	}

	serializer = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("serializer"));
	if (serializer && Z_TYPE_P(serializer) == IS_LONG) {
		zend_update_property_long(gene_memcached_ce, gene_strip_obj(self), ZEND_STRL(GENE_MEM_SERIALIZE), Z_LVAL_P(serializer));
	}

	ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(servers), element)
	{
		zval ret;
		gene_factory_call(&obj_object, "addServer", sizeof("addServer") - 1, element, &ret);
		zval_ptr_dtor(&ret);
	}ZEND_HASH_FOREACH_END();

    zend_update_property(gene_memcached_ce, gene_strip_obj(self), ZEND_STRL(GENE_MEM_OBJ), &obj_object);
    zval_ptr_dtor(&obj_object);
	return 1;
}

void memcached_get(zval *object, zval *key, zval *ret) {
	if (Z_TYPE_P(key) == IS_ARRAY) {
		gene_memcached_getMulti(object, key, ret);
	} else {
		gene_memcached_get(object, key, ret);
	}
}

/*
 * {{{ gene_memcached
 */
PHP_METHOD(gene_memcached, __construct)
{
	zval *config = NULL, *self = getThis();
    if (zend_parse_parameters(ZEND_NUM_ARGS(),"z", &config) == FAILURE)
    {
        return;
    }

    if (Z_TYPE_P(config) == IS_ARRAY) {
    	zend_update_property(gene_memcached_ce, gene_strip_obj(self), ZEND_STRL(GENE_MEM_CONFIG), config);
		initObj(self, config);
    }
    RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_memcached::get()
 */
PHP_METHOD(gene_memcached, get) {
	zval *self = getThis(), *object = NULL, *key = NULL, *serializer_handler = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z", &key) == FAILURE) {
		RETURN_NULL();
	}
	object = zend_read_property(gene_memcached_ce, gene_strip_obj(self), ZEND_STRL(GENE_MEM_OBJ), 1, NULL);
 if (object && Z_TYPE_P(object) == IS_OBJECT) {
		zval ret;
		memcached_get(object, key, &ret);

		serializer_handler = zend_read_property(gene_memcached_ce, gene_strip_obj(self), ZEND_STRL(GENE_MEM_SERIALIZE), 1, NULL);
		if(serializer_handler && Z_TYPE_P(serializer_handler) == IS_LONG) {
			if (Z_TYPE_P(key) == IS_ARRAY) {
				zval arr;
				zval *element;
    if (Z_TYPE(ret) != IS_ARRAY) { zval_ptr_dtor(&ret); RETURN_FALSE; }
    array_init(&arr);
    zend_string *hash_key;
    zend_ulong index;
    ZEND_HASH_FOREACH_KEY_VAL_IND(Z_ARRVAL(ret), index, hash_key, element) {
     zval tmp;
     if (!unserialize(element, &tmp, serializer_handler)) ZVAL_COPY(&tmp, element);
     if (hash_key) zend_hash_update(Z_ARRVAL(arr), hash_key, &tmp);
     else zend_hash_index_update(Z_ARRVAL(arr), index, &tmp);
    } ZEND_HASH_FOREACH_END();
				zval_ptr_dtor(&ret);
				RETURN_ZVAL(&arr, 1, 1);
			} else {
				zval arr;
				if (unserialize(&ret, &arr, serializer_handler)) {
					zval_ptr_dtor(&ret);
					RETURN_ZVAL(&arr, 1, 1);
				}
				RETURN_ZVAL(&ret, 1, 1);
			}
		}
		RETURN_ZVAL(&ret, 1, 1);
	}
	RETURN_NULL();
}

/*
 * {{{ public gene_memcached::set($key)
 */
PHP_METHOD(gene_memcached, set)
{
	zval *self = getThis(),  *object = NULL, *key = NULL, *value = NULL, *ttl = NULL, *flag = NULL, *config = NULL, *serializer_handler = NULL;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "zz|zz", &key, &value, &ttl, &flag) == FAILURE) {
		return;
	}

	if (ttl == NULL) {
		config =  zend_read_property(gene_memcached_ce, gene_strip_obj(self), ZEND_STRL(GENE_MEM_CONFIG), 1, NULL);
		if (config && Z_TYPE_P(config) == IS_ARRAY) {
			ttl = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("ttl"));
		}
	}

	object = zend_read_property(gene_memcached_ce, gene_strip_obj(self), ZEND_STRL(GENE_MEM_OBJ), 1, NULL);
 if (object && Z_TYPE_P(object) == IS_OBJECT) {
  if (Z_TYPE_P(value) == IS_ARRAY || Z_TYPE_P(value) == IS_OBJECT || (Z_TYPE_P(value) == IS_STRING && Z_STRLEN_P(value) >= 6 && !memcmp(Z_STRVAL_P(value), "GENE4:", 6))) {
			serializer_handler = zend_read_property(gene_memcached_ce, gene_strip_obj(self), ZEND_STRL(GENE_MEM_SERIALIZE), 1, NULL);
   if (serializer_handler && Z_TYPE_P(serializer_handler) == IS_LONG && Z_LVAL_P(serializer_handler) > 0) {
				zval ret_string;
				if (serialize(value, &ret_string, serializer_handler)) {
					gene_memcached_set(object, key, &ret_string, ttl, return_value);
					zval_ptr_dtor(&ret_string);
					return;
				}
			}
		}

		gene_memcached_set(object, key, value, ttl, return_value);
		return;
	}
	RETURN_NULL();
}
/* }}} */


/*
 * {{{ public gene_memcached::__call($codeString)
 */
PHP_METHOD(gene_memcached, __call) {
	zval *self = getThis(), *object = NULL, *params = NULL, ret;
	zend_long methodlen;
	char *method;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "sz", &method, &methodlen, &params) == FAILURE) {
		RETURN_NULL();
	}
	object = zend_read_property(gene_memcached_ce, gene_strip_obj(self), ZEND_STRL(GENE_MEM_OBJ), 1, NULL);
	if (object) {
		gene_factory_call(object, method, methodlen, params, &ret);
		RETURN_ZVAL(&ret, 0, 0);
	}
	RETURN_NULL();
}

/*
 * {{{ public gene_memcached::incr()
 */
PHP_METHOD(gene_memcached, incr) {
	zval *self = getThis(), *object = NULL, *key = NULL, *value = NULL;
	zval tmp_value, ret;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z|z", &key, &value) == FAILURE) {
		RETURN_NULL();
	}
	object = zend_read_property(gene_memcached_ce, gene_strip_obj(self), ZEND_STRL(GENE_MEM_OBJ), 1, NULL);
	if (object) {
		if (value == NULL) {
			ZVAL_LONG(&tmp_value, 1);
			value = &tmp_value;
		}
		gene_memcached_increment(object, key, value, &ret);
		if (Z_TYPE(ret) != IS_FALSE) {
			RETURN_ZVAL(&ret, 1, 1);
		}
	    zval retval;
	    /* [GENE_SEC:2026-11-01] missing key: add() is the atomic create;
	     * the former set() fallback could overwrite a concurrent create. */
	    zend_function *add_fn = zend_hash_str_find_ptr(&Z_OBJCE_P(object)->function_table, ZEND_STRL("add"));
		zval params[] = { *key, *value };
	    ZVAL_UNDEF(&retval);
	    if (EXPECTED(add_fn)) {
	        zend_call_known_function(add_fn, Z_OBJ_P(object), Z_OBJCE_P(object), &retval, 2, params, NULL);
	    }
	    if (Z_TYPE(retval) == IS_TRUE) {
	    	zval_ptr_dtor(&retval);
	    	RETURN_LONG(zval_get_long(value));
	    }
	    zval_ptr_dtor(&retval);
	    /* add lost the create race — key now exists, retry increment */
	    ZVAL_UNDEF(&ret);
	    gene_memcached_increment(object, key, value, &ret);
	    if (Z_TYPE(ret) != IS_FALSE) {
	    	RETURN_ZVAL(&ret, 1, 1);
	    }
	    zval_ptr_dtor(&ret);
	    RETURN_FALSE;
	}
	RETURN_NULL();
}

/*
 * {{{ public gene_memcached::decr()
 */
PHP_METHOD(gene_memcached, decr) {
	zval *self = getThis(), *object = NULL, *key = NULL, *value = NULL;
	zval tmp_value, ret;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z|z", &key, &value) == FAILURE) {
		RETURN_NULL();
	}
	object = zend_read_property(gene_memcached_ce, gene_strip_obj(self), ZEND_STRL(GENE_MEM_OBJ), 1, NULL);
	if (object) {
		if (value == NULL) {
			ZVAL_LONG(&tmp_value, 1);
			value = &tmp_value;
		}
		gene_memcached_decrement(object, key, value, &ret);
		if (Z_TYPE(ret) != IS_FALSE) {
			RETURN_ZVAL(&ret, 1, 1);
		}
		zval_ptr_dtor(&ret);
	    zval retval;
	    /* [GENE_SEC:2026-11-01] same atomic-create fix as incr(); a fresh
	     * counter floors at 0 instead of being set() to the step value. */
	    zend_function *add_fn = zend_hash_str_find_ptr(&Z_OBJCE_P(object)->function_table, ZEND_STRL("add"));
	    ZVAL_UNDEF(&retval);
	    if (EXPECTED(add_fn)) {
	    	zval zero;
	    	ZVAL_LONG(&zero, 0);
	    	zval aparams[] = { *key, zero };
	        zend_call_known_function(add_fn, Z_OBJ_P(object), Z_OBJCE_P(object), &retval, 2, aparams, NULL);
	    }
	    if (Z_TYPE(retval) == IS_TRUE) {
	    	zval_ptr_dtor(&retval);
	    	RETURN_LONG(0);
	    }
	    zval_ptr_dtor(&retval);
	    ZVAL_UNDEF(&ret);
	    gene_memcached_decrement(object, key, value, &ret);
	    if (Z_TYPE(ret) != IS_FALSE) {
	    	RETURN_ZVAL(&ret, 1, 1);
	    }
	    zval_ptr_dtor(&ret);
	    RETURN_FALSE;
	}
	RETURN_NULL();
}

/*
 * {{{ public gene_memcached::add()
 */
PHP_METHOD(gene_memcached, add) {
	zval *self = getThis(), *object = NULL, *key = NULL, *value = NULL, *ttl = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "zz|z", &key, &value, &ttl) == FAILURE) {
		RETURN_NULL();
	}
	object = zend_read_property(gene_memcached_ce, gene_strip_obj(self), ZEND_STRL(GENE_MEM_OBJ), 1, NULL);
	if (object && Z_TYPE_P(object) == IS_OBJECT) {
		zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(object)->function_table, ZEND_STRL("add"));
		if (EXPECTED(fn)) {
			zval params[3], ttl_norm;
			int num = 2;
			params[0] = *key;
			params[1] = *value;
			if (ttl) {
				num = 3;
				if (gene_memcached_ttl_zval(ttl, &ttl_norm)) {
					params[2] = ttl_norm;
				} else {
					params[2] = *ttl;
				}
			}
			zend_call_known_function(fn, Z_OBJ_P(object), Z_OBJCE_P(object), return_value, num, params, NULL);
			return;
		}
	}
	RETURN_NULL();
}
/* }}} */

/*
 * {{{ public gene_memcached::del() / delete()
 */
PHP_METHOD(gene_memcached, del) {
	zval *self = getThis(), *object = NULL, *key = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z", &key) == FAILURE) {
		RETURN_NULL();
	}
	object = zend_read_property(gene_memcached_ce, gene_strip_obj(self), ZEND_STRL(GENE_MEM_OBJ), 1, NULL);
	if (object && Z_TYPE_P(object) == IS_OBJECT) {
		zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(object)->function_table, ZEND_STRL("delete"));
		if (!fn) {
			fn = zend_hash_str_find_ptr(&Z_OBJCE_P(object)->function_table, ZEND_STRL("del"));
		}
		if (EXPECTED(fn)) {
			zval params[] = { *key };
			zend_call_known_function(fn, Z_OBJ_P(object), Z_OBJCE_P(object), return_value, 1, params, NULL);
			return;
		}
	}
	RETURN_NULL();
}
/* }}} */

/*
 * {{{ public gene_memcached::expire() — the throttle-facing name; the
 * memcached protocol calls it touch().
 */
PHP_METHOD(gene_memcached, expire) {
	zval *self = getThis(), *object = NULL, *key = NULL, *ttl = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "zz", &key, &ttl) == FAILURE) {
		RETURN_NULL();
	}
	object = zend_read_property(gene_memcached_ce, gene_strip_obj(self), ZEND_STRL(GENE_MEM_OBJ), 1, NULL);
	if (object && Z_TYPE_P(object) == IS_OBJECT) {
		zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(object)->function_table, ZEND_STRL("touch"));
		if (EXPECTED(fn)) {
			zval ttl_norm;
			zval params[] = { *key, *ttl };
			if (gene_memcached_ttl_zval(ttl, &ttl_norm)) {
				params[1] = ttl_norm;
			}
			zend_call_known_function(fn, Z_OBJ_P(object), Z_OBJCE_P(object), return_value, 2, params, NULL);
			return;
		}
	}
	RETURN_NULL();
}
/* }}} */

/*
 * {{{ gene_memcached_methods
 */
const zend_function_entry gene_memcached_methods[] = {
		PHP_ME(gene_memcached, decr, gene_memcached_decr_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_memcached, incr, gene_memcached_incr_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_memcached, add, gene_memcached_add_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_memcached, del, gene_memcached_get_arginfo, ZEND_ACC_PUBLIC)
		PHP_MALIAS(gene_memcached, delete, del, gene_memcached_get_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_memcached, expire, gene_memcached_expire_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_memcached, get, gene_memcached_get_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_memcached, set, gene_memcached_set_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_memcached, __call, gene_memcached_call_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_memcached, __construct, gene_memcached_construct_arginfo, ZEND_ACC_PUBLIC)
		{NULL, NULL, NULL}
};
/* }}} */


/*
 * {{{ GENE_MINIT_FUNCTION
 */
GENE_MINIT_FUNCTION(memcached)
{
    zend_class_entry gene_memcached;
    GENE_INIT_CLASS_ENTRY(gene_memcached, "Gene_Cache_Memcached", "Gene\\Cache\\Memcached", gene_memcached_methods);
    gene_memcached_ce = zend_register_internal_class(&gene_memcached);
#if PHP_VERSION_ID >= 80200
    gene_memcached_ce->ce_flags |= ZEND_ACC_ALLOW_DYNAMIC_PROPERTIES;
#endif

    zend_declare_property_null(gene_memcached_ce, ZEND_STRL(GENE_MEM_CONFIG), ZEND_ACC_PUBLIC);
	zend_declare_property_null(gene_memcached_ce, ZEND_STRL(GENE_MEM_OBJ), ZEND_ACC_PUBLIC);
	zend_declare_property_long(gene_memcached_ce, ZEND_STRL(GENE_MEM_SERIALIZE), 0, ZEND_ACC_PUBLIC);
    //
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
