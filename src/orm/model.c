/*
 +----------------------------------------------------------------------+
 | gene                                                                 |
 +----------------------------------------------------------------------+
 | Author: Sasou  <zohocodes@outlook.com> web:www.1xm.net             |
 +----------------------------------------------------------------------+
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "php.h"
#include "php_ini.h"
#include "Zend/zend_API.h"
#include "zend_exceptions.h"
#include "zend_operators.h"
#include "zend_smart_str.h"

#include "../gene.h"
#include "../mvc/model.h"
#include "../di/di.h"
#include "../common/common.h"
#include "../db/pdo.h"
#include "orm.h"

zend_class_entry *gene_orm_model_ce;

ZEND_BEGIN_ARG_INFO_EX(gene_orm_model_void_arginfo, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_orm_model_find_arginfo, 0, 0, 1)
	ZEND_ARG_INFO(0, id)
	ZEND_ARG_INFO(0, asModel)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_orm_model_findall_arginfo, 0, 0, 0)
	ZEND_ARG_INFO(0, where)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_orm_model_paginate_arginfo, 0, 0, 3)
	ZEND_ARG_INFO(0, where)
	ZEND_ARG_INFO(0, offset)
	ZEND_ARG_INFO(0, limit)
	ZEND_ARG_INFO(0, order)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_orm_model_page_arginfo, 0, 0, 3)
	ZEND_ARG_INFO(0, where)
	ZEND_ARG_INFO(0, page)
	ZEND_ARG_INFO(0, perPage)
	ZEND_ARG_INFO(0, order)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_orm_model_where_arginfo, 0, 0, 1)
	ZEND_ARG_INFO(0, where)
	ZEND_ARG_INFO(0, bind)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_orm_model_create_arginfo, 0, 0, 1)
	ZEND_ARG_ARRAY_INFO(0, data, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_orm_model_updateby_arginfo, 0, 0, 2)
	ZEND_ARG_INFO(0, where)
	ZEND_ARG_ARRAY_INFO(0, data, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_orm_model_destroy_arginfo, 0, 0, 1)
	ZEND_ARG_INFO(0, id)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_orm_model_destroyall_arginfo, 0, 0, 1)
	ZEND_ARG_ARRAY_INFO(0, ids, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_orm_model_fill_arginfo, 0, 0, 1)
	ZEND_ARG_ARRAY_INFO(0, data, 0)
	ZEND_ARG_INFO(0, hydrate)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_orm_model_setexists_arginfo, 0, 0, 0)
	ZEND_ARG_INFO(0, exists)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_orm_model_get_arginfo, 0, 0, 0)
	ZEND_ARG_INFO(0, name)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_orm_model_set_arginfo, 0, 0, 2)
	ZEND_ARG_INFO(0, name)
	ZEND_ARG_INFO(0, value)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_orm_model_findmany_arginfo, 0, 0, 1)
	ZEND_ARG_ARRAY_INFO(0, ids, 0)
	ZEND_ARG_INFO(0, preserveOrder)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_orm_model_createmany_arginfo, 0, 0, 1)
	ZEND_ARG_ARRAY_INFO(0, rows, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_orm_model_updateorcreate_arginfo, 0, 0, 2)
	ZEND_ARG_INFO(0, where)
	ZEND_ARG_ARRAY_INFO(0, data, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_orm_model_toggle_arginfo, 0, 0, 2)
	ZEND_ARG_INFO(0, id)
	ZEND_ARG_INFO(0, field)
	ZEND_ARG_INFO(0, values)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_orm_model_transaction_arginfo, 0, 0, 1)
	ZEND_ARG_CALLABLE_INFO(0, fn, 0)
ZEND_END_ARG_INFO()

static zend_class_entry *gene_orm_called_ce(void)
{
	zend_class_entry *ce = zend_get_called_scope(EG(current_execute_data));
	if (!ce) {
		ce = gene_orm_model_ce;
	}
	return ce;
}

static zend_long gene_orm_affected_zv(zval *zv)
{
	if (!zv || Z_TYPE_P(zv) == IS_UNDEF || Z_TYPE_P(zv) == IS_NULL || Z_TYPE_P(zv) == IS_FALSE) {
		return 0;
	}
	if (Z_TYPE_P(zv) == IS_TRUE) {
		return 1;
	}
	if (Z_TYPE_P(zv) == IS_LONG) {
		return Z_LVAL_P(zv);
	}
	return zval_get_long(zv);
}

static zval *gene_orm_pk_from_where(zval *where, gene_orm_meta_t *meta)
{
	if (!where || Z_TYPE_P(where) == IS_UNDEF || Z_TYPE_P(where) == IS_NULL) {
		return NULL;
	}
	if (Z_TYPE_P(where) != IS_ARRAY) {
		return where;
	}
	if (!meta->primary_key) {
		return NULL;
	}
	return zend_hash_find(Z_ARRVAL_P(where), meta->primary_key);
}

static zend_bool gene_orm_field_listed(gene_orm_meta_t *meta, zend_string *field)
{
	zval *one;

	if (!meta || Z_TYPE(meta->fields) != IS_ARRAY) {
		return 1;
	}
	ZEND_HASH_FOREACH_VAL(Z_ARRVAL(meta->fields), one) {
		if (one && Z_TYPE_P(one) == IS_STRING && zend_string_equals(Z_STR_P(one), field)) {
			return 1;
		}
	} ZEND_HASH_FOREACH_END();
	return 0;
}

static void gene_orm_ident_quotes(zval *db, char *oq, char *cq)
{
	int kind = gene_orm_db_kind(db);
	if (kind == GENE_ORM_DB_PGSQL) {
		*oq = *cq = '"';
	} else if (kind == GENE_ORM_DB_MSSQL) {
		*oq = '[';
		*cq = ']';
	} else {
		*oq = *cq = '`';
	}
}

void gene_orm_append_pk(smart_str *buf, zval *db, zend_string *pk)
{
    char oq, cq;
    gene_orm_ident_quotes(db, &oq, &cq);
    gene_quote_identifier(buf, ZSTR_VAL(pk), ZSTR_LEN(pk), oq, cq);
}

/* Non-empty primary key in an attribute/payload array (NULL/UNDEF/''/0 count
 * as empty, matching the fill() hydration rule). */
static zend_always_inline zval *gene_orm_pk_value(zval *attrs, zend_string *pk)
{
	zval *v;

	if (!pk || !attrs || Z_TYPE_P(attrs) != IS_ARRAY) {
		return NULL;
	}
	v = zend_hash_find(Z_ARRVAL_P(attrs), pk);
	if (!v || Z_TYPE_P(v) == IS_NULL || Z_TYPE_P(v) == IS_UNDEF ||
		(Z_TYPE_P(v) == IS_STRING && Z_STRLEN_P(v) == 0) ||
		(Z_TYPE_P(v) == IS_LONG && Z_LVAL_P(v) == 0)) {
		return NULL;
	}
	return v;
}

/* [GENE_FIX:2026-08-19 N1] emitted (out, may be NULL): set to 1 only when a
 * condition was actually handed to db->where(). Write entry points
 * (updateBy/updateOrCreate) use this as a semantic guard — an empty array or
 * null $where must abort the UPDATE, not silently become a full-table write.
 * Read paths pass NULL: an unscoped SELECT is legal.
 * Non-static: meta.c's versionKeys where-prefetch reuses the same
 * condition semantics so the prefetch sees exactly the UPDATE's row set. */
int gene_orm_apply_where(zval *db, zval *where, gene_orm_meta_t *meta, zend_bool *emitted)
{
	zval args[2], retval, cond;
	uint32_t argc = 1;
	smart_str buf = {0};

	if (emitted) {
		*emitted = 0;
	}
	if (!where || Z_TYPE_P(where) == IS_NULL || Z_TYPE_P(where) == IS_UNDEF) {
		return SUCCESS;
	}
	if (Z_TYPE_P(where) == IS_ARRAY) {
		if (zend_hash_num_elements(Z_ARRVAL_P(where)) == 0) {
			return SUCCESS;
		}
		ZVAL_COPY(&args[0], where);
		gene_orm_db_call(db, "where", 1, args, &retval);
		zval_ptr_dtor(&args[0]);
		zval_ptr_dtor(&retval);
		if (emitted) {
			*emitted = 1;
		}
		return SUCCESS;
	}

	/* Scalar → primaryKey=? */
	gene_orm_append_pk(&buf, db, meta->primary_key);
	smart_str_appends(&buf, "=?");
	smart_str_0(&buf);
	ZVAL_STR(&cond, buf.s);
	ZVAL_COPY(&args[0], &cond);
	ZVAL_COPY(&args[1], where);
	gene_orm_db_call(db, "where", 2, args, &retval);
	zval_ptr_dtor(&args[0]);
	zval_ptr_dtor(&args[1]);
	zval_ptr_dtor(&retval);
	zval_ptr_dtor(&cond);
	if (emitted) {
		*emitted = 1;
	}
	return SUCCESS;
}

static int gene_orm_new_query(zval *retval)
{
	gene_orm_meta_t meta;
	zend_class_entry *ce = gene_orm_called_ce();
	zval db_holder, *db = &db_holder;

	if (gene_orm_meta_load(ce, &meta) != SUCCESS) {
		return FAILURE;
	}
	if (gene_orm_get_db(meta.connection, db) != SUCCESS) {
		gene_orm_meta_release(&meta);
		return FAILURE;
	}
	gene_orm_query_init(retval, db, meta.table, &meta.fields, meta.primary_key);
    zval *keys = zend_read_static_property(ce, ZEND_STRL(GENE_ORM_VERSION_KEYS), 1);
    if (keys && Z_TYPE_P(keys) == IS_ARRAY && zend_hash_num_elements(Z_ARRVAL_P(keys))) {
        zend_update_property_bool(gene_orm_query_ce, gene_strip_obj(retval), ZEND_STRL("hasVersionKeys"), 1);
    }
	zval_ptr_dtor(db); /* N1: query_init ZVAL_COPY'd the handle into a property */
	gene_orm_meta_release(&meta);
	return SUCCESS;
}

/*
 * {{{ public static Gene\Orm\Model::query()
 */
PHP_METHOD(gene_orm_model, query)
{
	if (gene_orm_new_query(return_value) != SUCCESS) {
		RETURN_NULL();
	}
}
/* }}} */

/*
 * {{{ public static Gene\Orm\Model::where($where, $bind = null)
 */
PHP_METHOD(gene_orm_model, where)
{
	zval *where = NULL, *bind = NULL;
	zval query, args[2], retval;
	uint32_t argc = 1;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z|z", &where, &bind) == FAILURE) {
		return;
	}
	if (gene_orm_new_query(&query) != SUCCESS) {
		RETURN_NULL();
	}
	ZVAL_COPY(&args[0], where);
	if (bind) {
		ZVAL_COPY(&args[1], bind);
		argc = 2;
	}
	gene_orm_db_call(&query, "where", argc, args, &retval);
	zval_ptr_dtor(&args[0]);
	if (argc == 2) {
		zval_ptr_dtor(&args[1]);
	}
	zval_ptr_dtor(&retval);
	RETURN_ZVAL(&query, 0, 1);
}
/* }}} */

/*
 * {{{ public static Gene\Orm\Model::find($id, $asModel = false)
 */
PHP_METHOD(gene_orm_model, find)
{
	zval *id = NULL;
	gene_orm_meta_t meta;
	zend_class_entry *ce = gene_orm_called_ce();
	zval db_holder, *db = &db_holder, args[2], retval, lim;
	smart_str buf = {0};
	zend_bool as_model = 0;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z|b", &id, &as_model) == FAILURE) {
		return;
	}
	if (Z_TYPE_P(id) == IS_ARRAY || Z_TYPE_P(id) == IS_OBJECT ||
		Z_TYPE_P(id) == IS_RESOURCE) {
		zend_throw_exception_ex(NULL, 0,
			"Gene\\Orm\\Model::find() expects a scalar primary key");
		RETURN_NULL();
	}
	if (gene_orm_meta_load(ce, &meta) != SUCCESS) {
		RETURN_NULL();
	}
	if (gene_orm_get_db(meta.connection, db) != SUCCESS) {
		gene_orm_meta_release(&meta);
		RETURN_NULL();
	}

	gene_orm_db_select(db, meta.table, &meta.fields);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

	gene_orm_append_pk(&buf, db, meta.primary_key);
	smart_str_appends(&buf, "=?");
	smart_str_0(&buf);
	ZVAL_STR(&args[0], buf.s);
	ZVAL_COPY(&args[1], id);
	gene_orm_db_call(db, "where", 2, args, &retval);
	zval_ptr_dtor(&args[0]);
	zval_ptr_dtor(&args[1]);
	zval_ptr_dtor(&retval);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

	ZVAL_LONG(&lim, 1);
	gene_orm_db_call(db, "limit", 1, &lim, &retval);
	zval_ptr_dtor(&retval);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

	if (gene_orm_db_call(db, "row", 0, NULL, return_value) != SUCCESS) {
		ZVAL_NULL(return_value);
	} else if (Z_TYPE_P(return_value) == IS_FALSE || Z_TYPE_P(return_value) == IS_NULL ||
		Z_TYPE_P(return_value) == IS_UNDEF) {
		zval_ptr_dtor(return_value);
		ZVAL_NULL(return_value);
	}

	/* [GENE_FIX:2026-08-09 M1] find($id, true) hydrates a model instance
	 * (exists=1) so the natural (new U)->fill(U::find($id))->save() pattern —
	 * or simply find($id, true)->save() — takes the UPDATE branch instead of
	 * a duplicate INSERT with an explicit primary key. */
	if (as_model && Z_TYPE_P(return_value) == IS_ARRAY) {
		zval model, attrs;
		object_init_ex(&model, ce);
		ZVAL_COPY(&attrs, return_value);
		zend_update_property(gene_orm_model_ce, gene_strip_obj(&model),
			ZEND_STRL(GENE_ORM_ATTRS), &attrs);
		zval_ptr_dtor(&attrs);
		zend_update_property_bool(gene_orm_model_ce, gene_strip_obj(&model),
			ZEND_STRL(GENE_ORM_EXISTS), 1);
		/* [GENE_FIX:2026-08-10 N3] Run the (inherited or subclass) constructor
		 * when it takes no required arguments so a hydrated instance behaves
		 * like `new U()` (default values, injected deps). Constructors with
		 * mandatory parameters are skipped — hydration cannot supply them.
		 * Runs AFTER attributes/exists are set: __set() merges into the
		 * existing attributes, so constructor writes survive (setting the
		 * properties after the constructor would wipe them). A throwing
		 * constructor aborts hydration and surfaces the exception. */
		/* [GENE_FIX:2026-08-10 R1] Only PUBLIC constructors are invoked:
		 * zend_call_known_function() bypasses visibility checks, so without
		 * this guard hydration would call private/protected constructors
		 * (factory/singleton models) from outside the class — something
		 * `new T()` at the same location would reject with a fatal Error.
		 * Non-public constructors are treated as "hydration skips the
		 * constructor" (Laravel semantics). */
		if (ce->constructor && ce->constructor->common.required_num_args == 0 &&
			(ce->constructor->common.fn_flags & ZEND_ACC_PUBLIC)) {
			zval ctor_ret;
			zend_call_known_function(ce->constructor, Z_OBJ(model), ce,
				&ctor_ret, 0, NULL, NULL);
			zval_ptr_dtor(&ctor_ret);
			if (UNEXPECTED(gene_orm_has_exception())) {
				zval_ptr_dtor(&model);
				zval_ptr_dtor(return_value);
				ZVAL_NULL(return_value);
				goto cleanup;
			}
		}
		zval_ptr_dtor(return_value);
		ZVAL_COPY_VALUE(return_value, &model);
	}

cleanup:
	gene_orm_db_reset(db);
	zval_ptr_dtor(db); /* N1: owned copy from gene_orm_get_db() */
	gene_orm_meta_release(&meta);
}
/* }}} */

/*
 * {{{ public static Gene\Orm\Model::findAll($where = [])
 */
PHP_METHOD(gene_orm_model, findAll)
{
	zval *where = NULL;
	gene_orm_meta_t meta;
	zend_class_entry *ce = gene_orm_called_ce();
	zval db_holder, *db = &db_holder;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|z", &where) == FAILURE) {
		return;
	}
	if (gene_orm_meta_load(ce, &meta) != SUCCESS) {
		RETURN_NULL();
	}
	if (gene_orm_get_db(meta.connection, db) != SUCCESS) {
		gene_orm_meta_release(&meta);
		RETURN_NULL();
	}

	gene_orm_db_select(db, meta.table, &meta.fields);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;
	gene_orm_apply_where(db, where, &meta, NULL);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

	if (gene_orm_db_call(db, "all", 0, NULL, return_value) != SUCCESS) {
		array_init(return_value);
	}

cleanup:
	gene_orm_db_reset(db);
	zval_ptr_dtor(db); /* N1: owned copy from gene_orm_get_db() */
	gene_orm_meta_release(&meta);
}
/* }}} */

/*
 * {{{ public static Gene\Orm\Model::paginate($where, $offset, $limit, $order = null)
 * [GENE_FEATURE:2026-08-18 3.1] Optional $order (e.g. "id desc") — applied to
 * the list phase only; the count phase never emits ORDER BY. */
PHP_METHOD(gene_orm_model, paginate)
{
	zval *where = NULL;
	zend_long offset = 0, limit = 10;
	zend_string *order = NULL;
	gene_orm_meta_t meta;
	zend_class_entry *ce = gene_orm_called_ce();
	zval db_holder, *db = &db_holder, args[2], retval, count_zv, list_zv;
	zend_long count_val = 0;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "zll|S!", &where, &offset, &limit, &order) == FAILURE) {
		return;
	}
	if (gene_orm_meta_load(ce, &meta) != SUCCESS) {
		RETURN_NULL();
	}
	if (gene_orm_get_db(meta.connection, db) != SUCCESS) {
		gene_orm_meta_release(&meta);
		RETURN_NULL();
	}

	/* count */
	ZVAL_STR_COPY(&args[0], meta.table);
	gene_orm_db_call(db, "count", 1, args, &retval);
	zval_ptr_dtor(&args[0]);
	zval_ptr_dtor(&retval);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;
	gene_orm_apply_where(db, where, &meta, NULL);
	if (UNEXPECTED(gene_orm_has_exception()) ) goto cleanup;
	if (gene_orm_db_call(db, "cell", 0, NULL, &count_zv) == SUCCESS) {
		if (Z_TYPE(count_zv) == IS_LONG) {
			count_val = Z_LVAL(count_zv);
		} else if (Z_TYPE(count_zv) == IS_STRING) {
			count_val = ZEND_STRTOL(Z_STRVAL(count_zv), NULL, 10);
		} else if (Z_TYPE(count_zv) == IS_DOUBLE) {
			count_val = (zend_long)Z_DVAL(count_zv);
		}
		zval_ptr_dtor(&count_zv);
	}
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;
	gene_orm_db_reset(db);

	/* list */
	gene_orm_db_select(db, meta.table, &meta.fields);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;
	gene_orm_apply_where(db, where, &meta, NULL);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;
	if (order && ZSTR_LEN(order) > 0) {
		ZVAL_STR_COPY(&args[0], order);
		gene_orm_db_call(db, "order", 1, args, &retval);
		zval_ptr_dtor(&args[0]);
		zval_ptr_dtor(&retval);
		if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;
	}
	gene_orm_db_limit(db, offset, limit);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

	if (gene_orm_db_call(db, "all", 0, NULL, &list_zv) != SUCCESS) {
		array_init(&list_zv);
	}

cleanup:
	gene_orm_db_reset(db);
	zval_ptr_dtor(db); /* N1: owned copy from gene_orm_get_db() */
	gene_orm_meta_release(&meta);

	if (UNEXPECTED(gene_orm_has_exception())) {
		return;
	}
	array_init(return_value);
	add_assoc_long_ex(return_value, ZEND_STRL("count"), count_val);
	add_assoc_zval_ex(return_value, ZEND_STRL("list"), &list_zv);
}
/* }}} */

/*
 * {{{ public static Gene\Orm\Model::page($where, $page, $perPage, $order = null)
 * [GENE_FEATURE:2026-09-23 O4] Page number in, same {count, list} as paginate(),
 * plus page/limit keys. No extra SQL. */
PHP_METHOD(gene_orm_model, page)
{
	zval *where = NULL;
	zend_long page = 1, per_page = 10;
	zend_string *order = NULL;
	zend_class_entry *ce;
	zend_function *fn;
	zval args[4], rv;
	uint32_t argc;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "zll|S!", &where, &page, &per_page, &order) == FAILURE) {
		return;
	}
	if (per_page < 1) {
		zend_throw_exception_ex(NULL, 0, "Gene\\Orm\\Model::page() perPage must be >= 1");
		RETURN_NULL();
	}
	if (page < 1) {
		page = 1;
	}
	if (page > ZEND_LONG_MAX / per_page) {
		zend_throw_exception_ex(NULL, 0, "Gene\\Orm\\Model::page() offset overflow");
		RETURN_NULL();
	}
	ce = gene_orm_called_ce();
	/* [GENE_FIX:2026-09-23 R7] Resolve paginate() on the called class so a
	 * subclass override is honored, matching normal static-call dispatch. */
	fn = zend_hash_str_find_ptr(&ce->function_table, ZEND_STRL("paginate"));
	if (!fn) {
		RETURN_NULL();
	}
	ZVAL_COPY(&args[0], where);
	ZVAL_LONG(&args[1], (page - 1) * per_page);
	ZVAL_LONG(&args[2], per_page);
	argc = 3;
	if (order) {
		ZVAL_STR_COPY(&args[3], order);
		argc = 4;
	}
	ZVAL_UNDEF(&rv);
	zend_call_known_function(fn, NULL, ce, &rv, argc, args, NULL);
	zval_ptr_dtor(&args[0]);
	if (order) {
		zval_ptr_dtor(&args[3]);
	}
	if (gene_orm_has_exception() || Z_TYPE(rv) != IS_ARRAY) {
		if (!Z_ISUNDEF(rv)) {
			zval_ptr_dtor(&rv);
		}
		RETURN_NULL();
	}
	SEPARATE_ARRAY(&rv);
	add_assoc_long_ex(&rv, ZEND_STRL("page"), page);
	add_assoc_long_ex(&rv, ZEND_STRL("limit"), per_page);
	RETURN_ZVAL(&rv, 0, 1);
}
/* }}} */

/*
 * {{{ public static Gene\Orm\Model::create(array $data)
 */
PHP_METHOD(gene_orm_model, create)
{
	zval *data = NULL;
	gene_orm_meta_t meta;
	zend_class_entry *ce = gene_orm_called_ce();
	zval db_holder, *db = &db_holder, args[2], retval, data_copy;
	zval ver_keys, ver_old;
	zend_bool ver_on = 0;

	ZVAL_UNDEF(&ver_keys);
	ZVAL_UNDEF(&ver_old);
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "a", &data) == FAILURE) {
		return;
	}
	if (gene_orm_meta_load(ce, &meta) != SUCCESS) {
		RETURN_LONG(0);
	}
	if (gene_orm_get_db(meta.connection, db) != SUCCESS) {
		gene_orm_meta_release(&meta);
		RETURN_LONG(0);
	}
	ver_on = gene_orm_version_keys(ce, &ver_keys);

	ZVAL_COPY(&data_copy, data);
	SEPARATE_ARRAY(&data_copy);
	if (meta.timestamps) {
		gene_orm_apply_timestamps(&data_copy, 1, &meta);
	}

	ZVAL_STR_COPY(&args[0], meta.table);
	ZVAL_COPY(&args[1], &data_copy);
	gene_orm_db_call(db, "insert", 2, args, &retval);
	zval_ptr_dtor(&args[0]);
	zval_ptr_dtor(&args[1]);
	zval_ptr_dtor(&retval);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

	{
		zval *pk_in = gene_orm_pk_value(&data_copy, meta.primary_key);
		if (pk_in) {
			/* [GENE_FIX:2026-08-10 N3] Payload carries the (client-generated)
			 * primary key: lastInsertId() is the driver rowid, not the pk —
			 * return the payload pk verbatim. normalize_id() stays reserved for
			 * the auto-increment scenario (payload without pk) only.
			 * insert() is lazy: still issue a read call (lastId) to execute it,
			 * discarding the rowid. */
			zval lid;
			ZVAL_COPY(return_value, pk_in);
			if (gene_orm_db_call(db, "lastId", 0, NULL, &lid) == SUCCESS) {
				zval_ptr_dtor(&lid);
			}
		} else if (gene_orm_db_call(db, "lastId", 0, NULL, return_value) != SUCCESS) {
			RETVAL_LONG(0);
		} else {
			gene_orm_normalize_id(return_value); /* M2: string id → int (auto-increment only) */
		}
	}

cleanup:
	if (ver_on && !gene_orm_has_exception()) {
		zend_long n = 1;
		if (Z_TYPE_P(return_value) == IS_UNDEF ||
			(Z_TYPE_P(return_value) == IS_LONG && Z_LVAL_P(return_value) == 0)) {
			n = 0;
		}
		gene_orm_version_commit_write(db, &meta, &ver_keys, return_value, &data_copy, &ver_old, 0, n);
	}
	gene_orm_db_reset(db);
	zval_ptr_dtor(db); /* N1: owned copy from gene_orm_get_db() */
	zval_ptr_dtor(&data_copy);
	if (ver_on) {
		zval_ptr_dtor(&ver_keys);
	}
	gene_orm_meta_release(&meta);
}
/* }}} */

/*
 * {{{ public static Gene\Orm\Model::updateBy($where, array $data)
 */
PHP_METHOD(gene_orm_model, updateBy)
{
	zval *where = NULL, *data = NULL;
	gene_orm_meta_t meta;
	zend_class_entry *ce = gene_orm_called_ce();
	zval db_holder, *db = &db_holder, args[2], retval, data_copy;
	zval ver_keys, ver_old;
	zend_bool ver_on = 0, ver_overflow = 0;
	zend_long ver_scan_limit = 0;

	ZVAL_UNDEF(&ver_keys);
	ZVAL_UNDEF(&ver_old);
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "za", &where, &data) == FAILURE) {
		return;
	}
	if (gene_orm_meta_load(ce, &meta) != SUCCESS) {
		RETURN_LONG(0);
	}
	if (gene_orm_get_db(meta.connection, db) != SUCCESS) {
		gene_orm_meta_release(&meta);
		RETURN_LONG(0);
	}
	ver_on = gene_orm_version_keys(ce, &ver_keys);

	ZVAL_COPY(&data_copy, data);
	SEPARATE_ARRAY(&data_copy);
	if (meta.timestamps) {
		gene_orm_apply_timestamps(&data_copy, 0, &meta);
	}
	if (ver_on) {
		zval *pkz = gene_orm_pk_from_where(where, &meta);
		ver_scan_limit = gene_orm_version_scan_limit(ce);
		if (pkz) {
			gene_orm_version_prefetch(db, &meta, &ver_keys, pkz, 0, &ver_old);
		} else {
			/* [GENE_FIX:2026-09-23 R3] Non-pk where: pre-read the affected
			 * rows (bounded) so invalidation covers the real row set. */
			gene_orm_version_prefetch_where(db, &meta, &ver_keys, where,
				ver_scan_limit, &ver_old, &ver_overflow);
		}
		if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;
	}

	ZVAL_STR_COPY(&args[0], meta.table);
	ZVAL_COPY(&args[1], &data_copy);
	gene_orm_db_call(db, "update", 2, args, &retval);
	zval_ptr_dtor(&args[0]);
	zval_ptr_dtor(&args[1]);
	zval_ptr_dtor(&retval);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

	{
		zend_bool emitted = 0;
		gene_orm_apply_where(db, where, &meta, &emitted);
		if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;
		/* [GENE_FIX:2026-08-19 N1] Semantic guard: $where that resolves to
		 * nothing (empty array / null) must abort BEFORE affectedRows() —
		 * Db is lazy, so the UPDATE has only been built, never executed. */
		if (UNEXPECTED(!emitted)) {
			zend_throw_exception_ex(NULL, 0,
				"Gene\\Orm\\Model::updateBy() requires a condition: $where resolved "
				"to nothing (empty array or null). Pass a non-empty assoc array or "
				"a primary-key value; an unscoped full-table update is refused.");
			RETVAL_LONG(0);
			goto cleanup;
		}
	}

	if (gene_orm_db_call(db, "affectedRows", 0, NULL, return_value) != SUCCESS) {
		RETVAL_LONG(0);
	}

cleanup:
	if (ver_on && !gene_orm_has_exception()) {
		if (ver_overflow) {
			/* [GENE_FIX:2026-09-23 R3] Candidate set exceeds the prefetch
			 * bound: the write still ran — warn loudly instead of silently
			 * bumping a partial row set. */
			php_error_docref(NULL, E_WARNING,
				"Gene\\Orm\\Model::updateBy() matched more than " ZEND_LONG_FMT " rows; versionKeys cache not invalidated",
				ver_scan_limit);
		} else {
			zval *pkz = gene_orm_pk_from_where(where, &meta);
			gene_orm_version_commit_write(db, &meta, &ver_keys, pkz, &data_copy, &ver_old, 0, gene_orm_affected_zv(return_value));
		}
	}
	gene_orm_db_reset(db);
	zval_ptr_dtor(db); /* N1: owned copy from gene_orm_get_db() */
	zval_ptr_dtor(&data_copy);
	if (ver_on) {
		zval_ptr_dtor(&ver_keys);
	}
	if (Z_TYPE(ver_old) != IS_UNDEF) {
		zval_ptr_dtor(&ver_old);
	}
	gene_orm_meta_release(&meta);
}
/* }}} */

/*
 * {{{ public static Gene\Orm\Model::destroy($id)
 */
PHP_METHOD(gene_orm_model, destroy)
{
	zval *id = NULL;
	gene_orm_meta_t meta;
	zend_class_entry *ce = gene_orm_called_ce();
	zval db_holder, *db = &db_holder, args[2], retval;
	zval ver_keys, ver_old;
	zend_bool ver_on = 0;
	smart_str buf = {0};

	ZVAL_UNDEF(&ver_keys);
	ZVAL_UNDEF(&ver_old);
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z", &id) == FAILURE) {
		return;
	}
	if (Z_TYPE_P(id) == IS_ARRAY || Z_TYPE_P(id) == IS_OBJECT ||
		Z_TYPE_P(id) == IS_RESOURCE) {
		zend_throw_exception_ex(NULL, 0,
			"Gene\\Orm\\Model::destroy() expects a scalar primary key");
		RETURN_LONG(0);
	}
	if (gene_orm_meta_load(ce, &meta) != SUCCESS) {
		RETURN_LONG(0);
	}
	if (gene_orm_get_db(meta.connection, db) != SUCCESS) {
		gene_orm_meta_release(&meta);
		RETURN_LONG(0);
	}
	ver_on = gene_orm_version_keys(ce, &ver_keys);
	if (ver_on) {
		gene_orm_version_prefetch(db, &meta, &ver_keys, id, 1, &ver_old);
		if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;
	}

	ZVAL_STR_COPY(&args[0], meta.table);
	gene_orm_db_call(db, "delete", 1, args, &retval);
	zval_ptr_dtor(&args[0]);
	zval_ptr_dtor(&retval);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

	gene_orm_append_pk(&buf, db, meta.primary_key);
	smart_str_appends(&buf, "=?");
	smart_str_0(&buf);
	ZVAL_STR(&args[0], buf.s);
	ZVAL_COPY(&args[1], id);
	gene_orm_db_call(db, "where", 2, args, &retval);
	zval_ptr_dtor(&args[0]);
	zval_ptr_dtor(&args[1]);
	zval_ptr_dtor(&retval);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

	if (gene_orm_db_call(db, "affectedRows", 0, NULL, return_value) != SUCCESS) {
		RETVAL_LONG(0);
	}

cleanup:
	if (ver_on && !gene_orm_has_exception()) {
		gene_orm_version_commit_write(db, &meta, &ver_keys, id, NULL, &ver_old, 1, gene_orm_affected_zv(return_value));
	}
	gene_orm_db_reset(db);
	zval_ptr_dtor(db); /* N1: owned copy from gene_orm_get_db() */
	if (ver_on) {
		zval_ptr_dtor(&ver_keys);
	}
	if (Z_TYPE(ver_old) != IS_UNDEF) {
		zval_ptr_dtor(&ver_old);
	}
	gene_orm_meta_release(&meta);
}
/* }}} */

/*
 * {{{ public static Gene\Orm\Model::destroyAll(array $ids)
 */
PHP_METHOD(gene_orm_model, destroyAll)
{
	zval *ids = NULL;
	gene_orm_meta_t meta;
	zend_class_entry *ce = gene_orm_called_ce();
	zval db_holder, *db = &db_holder, args[2], retval;
	zval ver_keys, ver_old;
	zend_bool ver_on = 0;
	smart_str buf = {0};

	ZVAL_UNDEF(&ver_keys);
	ZVAL_UNDEF(&ver_old);
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "a", &ids) == FAILURE) {
		return;
	}
	if (zend_hash_num_elements(Z_ARRVAL_P(ids)) == 0) {
		RETURN_LONG(0);
	}
	if (gene_orm_meta_load(ce, &meta) != SUCCESS) {
		RETURN_LONG(0);
	}
	if (gene_orm_get_db(meta.connection, db) != SUCCESS) {
		gene_orm_meta_release(&meta);
		RETURN_LONG(0);
	}
	ver_on = gene_orm_version_keys(ce, &ver_keys);
	if (ver_on) {
		gene_orm_version_prefetch(db, &meta, &ver_keys, ids, 1, &ver_old);
		if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;
	}

	ZVAL_STR_COPY(&args[0], meta.table);
	gene_orm_db_call(db, "delete", 1, args, &retval);
	zval_ptr_dtor(&args[0]);
	zval_ptr_dtor(&retval);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

	gene_orm_append_pk(&buf, db, meta.primary_key);
	smart_str_appends(&buf, " in(?)");
	smart_str_0(&buf);
	ZVAL_STR(&args[0], buf.s);
	ZVAL_COPY(&args[1], ids);
	gene_orm_db_call(db, "in", 2, args, &retval);
	zval_ptr_dtor(&args[0]);
	zval_ptr_dtor(&args[1]);
	zval_ptr_dtor(&retval);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

	if (gene_orm_db_call(db, "affectedRows", 0, NULL, return_value) != SUCCESS) {
		RETVAL_LONG(0);
	}

cleanup:
	if (ver_on && !gene_orm_has_exception()) {
		gene_orm_version_commit_write(db, &meta, &ver_keys, ids, NULL, &ver_old, 1, gene_orm_affected_zv(return_value));
	}
	gene_orm_db_reset(db);
	zval_ptr_dtor(db); /* N1: owned copy from gene_orm_get_db() */
	if (ver_on) {
		zval_ptr_dtor(&ver_keys);
	}
	if (Z_TYPE(ver_old) != IS_UNDEF) {
		zval_ptr_dtor(&ver_old);
	}
	gene_orm_meta_release(&meta);
}
/* }}} */

/*
 * {{{ public static Gene\Orm\Model::findMany(array $ids, bool $preserveOrder = false)
 * [GENE_FEATURE:2026-08-18 3.5] Batch primary-key fetch (one IN query)
 * replacing N x find() or full-table scans. Empty $ids returns [] WITHOUT
 * SQL. $preserveOrder reorders in PHP (no FIELD() — not portable). */
PHP_METHOD(gene_orm_model, findMany)
{
	zval *ids = NULL;
	zend_bool preserve = 0;
	gene_orm_meta_t meta;
	zend_class_entry *ce = gene_orm_called_ce();
	zval db_holder, *db = &db_holder, args[2], retval;
	smart_str buf = {0};

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "a|b", &ids, &preserve) == FAILURE) {
		return;
	}
	if (zend_hash_num_elements(Z_ARRVAL_P(ids)) == 0) {
		array_init(return_value);
		return;
	}
	if (zend_hash_num_elements(Z_ARRVAL_P(ids)) > 1000) {
		php_error_docref(NULL, E_NOTICE,
			"Gene\\Orm\\Model::findMany() with %u ids; consider chunking "
			"(max_prepared_stmt_count / packet limits)",
			zend_hash_num_elements(Z_ARRVAL_P(ids)));
	}
	if (gene_orm_meta_load(ce, &meta) != SUCCESS) {
		RETURN_NULL();
	}
	if (gene_orm_get_db(meta.connection, db) != SUCCESS) {
		gene_orm_meta_release(&meta);
		RETURN_NULL();
	}

	gene_orm_db_select(db, meta.table, &meta.fields);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

	gene_orm_append_pk(&buf, db, meta.primary_key);
	smart_str_appends(&buf, " in(?)");
	smart_str_0(&buf);
	ZVAL_STR(&args[0], buf.s);
	ZVAL_COPY(&args[1], ids);
	gene_orm_db_call(db, "in", 2, args, &retval);
	zval_ptr_dtor(&args[1]);
	/* args[0] borrows buf.s — freed below, not here */
	zval_ptr_dtor(&retval);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

	if (gene_orm_db_call(db, "all", 0, NULL, return_value) != SUCCESS ||
		Z_TYPE_P(return_value) != IS_ARRAY) {
		zval_ptr_dtor(return_value);
		array_init(return_value);
	}

	if (preserve && Z_TYPE_P(return_value) == IS_ARRAY) {
		/* pk values come back driver-typed (int|string); normalize both sides
		 * to strings so lookup is type-stable. */
		zval map, out, *row, *idv;
		array_init(&map);
		ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(return_value), row) {
			zval *pk;
			if (Z_TYPE_P(row) != IS_ARRAY) {
				continue;
			}
			pk = zend_hash_find(Z_ARRVAL_P(row), meta.primary_key);
			if (!pk) {
				continue;
			}
			{
				zend_string *ks = zval_get_string(pk);
				Z_TRY_ADDREF_P(row);
				zend_hash_update(Z_ARRVAL(map), ks, row);
				zend_string_release(ks);
			}
		} ZEND_HASH_FOREACH_END();
		array_init(&out);
		ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(ids), idv) {
			zend_string *ks = zval_get_string(idv);
			zval *hit = zend_hash_find(Z_ARRVAL(map), ks);
			if (hit) {
				Z_TRY_ADDREF_P(hit);
				add_next_index_zval(&out, hit);
			}
			zend_string_release(ks);
		} ZEND_HASH_FOREACH_END();
		zval_ptr_dtor(&map);
		zval_ptr_dtor(return_value);
		ZVAL_COPY_VALUE(return_value, &out);
	}

cleanup:
	gene_orm_db_reset(db);
	zval_ptr_dtor(db); /* N1: owned copy from gene_orm_get_db() */
	gene_orm_meta_release(&meta);
	smart_str_free(&buf);
}
/* }}} */

/* Compare two rows' key SEQUENCE (count + keys in order). batchInsert takes
 * the column list from the first row but values in each row's own iteration
 * order, so a reordered-but-equal key set would silently misalign values. */
static zend_bool gene_orm_same_key_seq(HashTable *a, HashTable *b)
{
	HashPosition pa = 0, pb = 0;

	if (zend_hash_num_elements(a) != zend_hash_num_elements(b)) {
		return 0;
	}
	for (;;) {
		zend_string *ka = NULL, *kb = NULL;
		zend_ulong ia = 0, ib = 0;
		int ta = zend_hash_get_current_key_ex(a, &ka, &ia, &pa);
		int tb = zend_hash_get_current_key_ex(b, &kb, &ib, &pb);
		if (ta == HASH_KEY_NON_EXISTENT || tb == HASH_KEY_NON_EXISTENT) {
			return ta == tb;
		}
		if (ta != tb) {
			return 0;
		}
		if (ta == HASH_KEY_IS_STRING) {
			if (!zend_string_equals(ka, kb)) {
				return 0;
			}
		} else if (ia != ib) {
			return 0;
		}
		zend_hash_move_forward_ex(a, &pa);
		zend_hash_move_forward_ex(b, &pb);
	}
}

/*
 * {{{ public static Gene\Orm\Model::createMany(array $rows): int
 * [GENE_FEATURE:2026-08-18 3.3] One-round-trip batch insert via
 * Db::batchInsert. ORM layer is "call = execute" (plan §7.2), so this runs
 * affectedRows() itself and returns the row count. Every row must carry the
 * same keys in the same order (see gene_orm_same_key_seq). Timestamps are
 * applied per row. Callers chunk oversized batches (plan: 500/batch); the
 * framework only warns beyond 5000 rows. */
PHP_METHOD(gene_orm_model, createMany)
{
    zval ver_keys, ver_old;
    ZVAL_UNDEF(&ver_keys);
    ZVAL_UNDEF(&ver_old);
	zval *rows = NULL, *row, *first = NULL;
	uint32_t n;
	gene_orm_meta_t meta;
	zend_class_entry *ce = gene_orm_called_ce();
	zval db_holder, *db = &db_holder, args[2], retval, rows_copy;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "a", &rows) == FAILURE) {
		return;
	}
	n = zend_hash_num_elements(Z_ARRVAL_P(rows));
	if (n == 0) {
		RETURN_LONG(0);
	}
	if (n > 5000) {
		php_error_docref(NULL, E_NOTICE,
			"Gene\\Orm\\Model::createMany() with %u rows; chunk large batches "
			"(~500/batch) to stay under max_allowed_packet", n);
	}
	ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(rows), row) {
		if (Z_TYPE_P(row) != IS_ARRAY || zend_hash_num_elements(Z_ARRVAL_P(row)) == 0) {
			zend_throw_exception_ex(NULL, 0,
				"Gene\\Orm\\Model::createMany() rows must be non-empty arrays");
			RETURN_LONG(0);
		}
		if (!first) {
			first = row;
		} else if (!gene_orm_same_key_seq(Z_ARRVAL_P(first), Z_ARRVAL_P(row))) {
			zend_throw_exception_ex(NULL, 0,
				"Gene\\Orm\\Model::createMany() requires identical keys in the "
				"same order for every row");
			RETURN_LONG(0);
		}
	} ZEND_HASH_FOREACH_END();

	if (gene_orm_meta_load(ce, &meta) != SUCCESS) {
		RETURN_LONG(0);
	}
	if (gene_orm_get_db(meta.connection, db) != SUCCESS) {
		gene_orm_meta_release(&meta);
		RETURN_LONG(0);
	}

	array_init_size(&rows_copy, n);
	ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(rows), row) {
		zval rc;
		ZVAL_COPY(&rc, row);
		SEPARATE_ARRAY(&rc);
		if (meta.timestamps) {
			gene_orm_apply_timestamps(&rc, 1, &meta);
		}
		add_next_index_zval(&rows_copy, &rc);
	} ZEND_HASH_FOREACH_END();

	ZVAL_STR_COPY(&args[0], meta.table);
	ZVAL_COPY(&args[1], &rows_copy);
	gene_orm_db_call(db, "batchInsert", 2, args, &retval);
	zval_ptr_dtor(&args[0]);
	zval_ptr_dtor(&args[1]);
	zval_ptr_dtor(&retval);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

	if (gene_orm_db_call(db, "affectedRows", 0, NULL, return_value) != SUCCESS) {
		RETVAL_LONG(0);
	} else if (Z_TYPE_P(return_value) == IS_STRING) {
		zend_long v = ZEND_STRTOL(Z_STRVAL_P(return_value), NULL, 10);
		zval_ptr_dtor(return_value);
		RETVAL_LONG(v);
	}

    if (!EG(exception) && gene_orm_affected_zv(return_value) > 0 && gene_orm_version_keys(ce, &ver_keys)) {
        ZEND_HASH_FOREACH_VAL(Z_ARRVAL(rows_copy), row) {
            gene_orm_version_commit_write(db, &meta, &ver_keys, gene_orm_pk_value(row, meta.primary_key), row, &ver_old, 0, 1);
            if (EG(exception)) break;
        } ZEND_HASH_FOREACH_END();
    }
cleanup:
    zval_ptr_dtor(&ver_keys);
    zval_ptr_dtor(&ver_old);
	gene_orm_db_reset(db);
	zval_ptr_dtor(db); /* N1: owned copy from gene_orm_get_db() */
	zval_ptr_dtor(&rows_copy);
	gene_orm_meta_release(&meta);
}
/* }}} */

/*
 * {{{ public static Gene\Orm\Model::insertIgnore(array $data): int
 * [GENE_FEATURE:2026-08-18 3.3] Idempotent insert (MySQL INSERT IGNORE,
 * SQLite INSERT OR IGNORE; pgsql/mssql throw at the Db layer — see
 * ide-helper). Returns affected rows (0 when ignored). */
PHP_METHOD(gene_orm_model, insertIgnore)
{
    zval ver_keys, ver_old;
    ZVAL_UNDEF(&ver_keys);
    ZVAL_UNDEF(&ver_old);
	zval *data = NULL;
	gene_orm_meta_t meta;
	zend_class_entry *ce = gene_orm_called_ce();
	zval db_holder, *db = &db_holder, args[2], retval, data_copy;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "a", &data) == FAILURE) {
		return;
	}
	if (gene_orm_meta_load(ce, &meta) != SUCCESS) {
		RETURN_LONG(0);
	}
	if (gene_orm_get_db(meta.connection, db) != SUCCESS) {
		gene_orm_meta_release(&meta);
		RETURN_LONG(0);
	}

	ZVAL_COPY(&data_copy, data);
	SEPARATE_ARRAY(&data_copy);
	if (meta.timestamps) {
		gene_orm_apply_timestamps(&data_copy, 1, &meta);
	}

	ZVAL_STR_COPY(&args[0], meta.table);
	ZVAL_COPY(&args[1], &data_copy);
	gene_orm_db_call(db, "insertIgnore", 2, args, &retval);
	zval_ptr_dtor(&args[0]);
	zval_ptr_dtor(&args[1]);
	zval_ptr_dtor(&retval);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

	if (gene_orm_db_call(db, "affectedRows", 0, NULL, return_value) != SUCCESS) {
		RETVAL_LONG(0);
	} else if (Z_TYPE_P(return_value) == IS_STRING) {
		zend_long v = ZEND_STRTOL(Z_STRVAL_P(return_value), NULL, 10);
		zval_ptr_dtor(return_value);
		RETVAL_LONG(v);
	}

    if (!EG(exception) && gene_orm_affected_zv(return_value) > 0 && gene_orm_version_keys(ce, &ver_keys)) {
        gene_orm_version_commit_write(db, &meta, &ver_keys, gene_orm_pk_value(&data_copy, meta.primary_key), &data_copy, &ver_old, 0, 1);
    }
cleanup:
    zval_ptr_dtor(&ver_keys);
    zval_ptr_dtor(&ver_old);
	gene_orm_db_reset(db);
	zval_ptr_dtor(db); /* N1: owned copy from gene_orm_get_db() */
	zval_ptr_dtor(&data_copy);
	gene_orm_meta_release(&meta);
}
/* }}} */

/*
 * {{{ public static Gene\Orm\Model::updateOrCreate($where, array $data)
 * [GENE_FEATURE:2026-08-18 3.3] Lookup-then-write convenience: when $where
 * matches, updateBy() it and return affected rows; otherwise create() with
 * $data plus any assoc-$where attributes not already present, returning the
 * new id. Not atomic — use a UNIQUE key + insertIgnore/upsert when races
 * matter. */
PHP_METHOD(gene_orm_model, updateOrCreate)
{
    zval ver_keys, ver_old;
    ZVAL_UNDEF(&ver_keys);
    ZVAL_UNDEF(&ver_old);
	zval *where = NULL, *data = NULL;
	gene_orm_meta_t meta;
	zend_class_entry *ce = gene_orm_called_ce();
	zval db_holder, *db = &db_holder, args[2], retval, row, data_copy, lim;
	zend_bool exists = 0;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "za", &where, &data) == FAILURE) {
		return;
	}
	if (gene_orm_meta_load(ce, &meta) != SUCCESS) {
		RETURN_LONG(0);
	}
	if (gene_orm_get_db(meta.connection, db) != SUCCESS) {
		gene_orm_meta_release(&meta);
		RETURN_LONG(0);
	}

	/* exists check (read path — an unscoped lookup is legal, no guard) */
	gene_orm_db_select(db, meta.table, &meta.fields);
	if (UNEXPECTED(gene_orm_has_exception())) { ZVAL_UNDEF(&row); goto cleanup; }
	gene_orm_apply_where(db, where, &meta, NULL);
	if (UNEXPECTED(gene_orm_has_exception())) { ZVAL_UNDEF(&row); goto cleanup; }
	ZVAL_LONG(&lim, 1);
	gene_orm_db_call(db, "limit", 1, &lim, &retval);
	zval_ptr_dtor(&retval);
	if (UNEXPECTED(gene_orm_has_exception())) { ZVAL_UNDEF(&row); goto cleanup; }
	if (gene_orm_db_call(db, "row", 0, NULL, &row) != SUCCESS ||
		Z_TYPE(row) != IS_ARRAY) {
		if (!Z_ISUNDEF(row)) {
			zval_ptr_dtor(&row);
		}
		ZVAL_UNDEF(&row);
	} else {
		exists = 1;
	}
	gene_orm_db_reset(db);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

	ZVAL_COPY(&data_copy, data);
	SEPARATE_ARRAY(&data_copy);

	gene_orm_version_keys(ce, &ver_keys);
    if (exists) {
        zend_bool overflow = 0;
        if (!Z_ISUNDEF(ver_keys)) {
            gene_orm_version_prefetch_where(db, &meta, &ver_keys, where, gene_orm_version_scan_limit(ce), &ver_old, &overflow);
            if (EG(exception)) goto cleanup_data;
        }
		if (meta.timestamps) {
			gene_orm_apply_timestamps(&data_copy, 0, &meta);
		}
		ZVAL_STR_COPY(&args[0], meta.table);
		ZVAL_COPY(&args[1], &data_copy);
		gene_orm_db_call(db, "update", 2, args, &retval);
		zval_ptr_dtor(&args[0]);
		zval_ptr_dtor(&args[1]);
		zval_ptr_dtor(&retval);
		if (UNEXPECTED(gene_orm_has_exception())) goto cleanup_data;
		{
			zend_bool emitted = 0;
			gene_orm_apply_where(db, where, &meta, &emitted);
			if (UNEXPECTED(gene_orm_has_exception())) goto cleanup_data;
			/* [GENE_FIX:2026-08-19 N1] Same guard as updateBy(): the UPDATE
			 * built above stays unexecuted (Db is lazy until affectedRows). */
			if (UNEXPECTED(!emitted)) {
				zend_throw_exception_ex(NULL, 0,
					"Gene\\Orm\\Model::updateOrCreate() requires a condition for its "
					"update branch: $where resolved to nothing (empty array or null). "
					"An unscoped full-table update is refused.");
				RETVAL_LONG(0);
				goto cleanup_data;
			}
		}
		if (gene_orm_db_call(db, "affectedRows", 0, NULL, return_value) != SUCCESS) {
			RETVAL_LONG(0);
		}
        if (!EG(exception) && gene_orm_affected_zv(return_value) > 0) {
            if (overflow) php_error_docref(NULL, E_WARNING, "updateOrCreate exceeded versionScanLimit; skipping versionKeys");
            else gene_orm_version_commit_write(db, &meta, &ver_keys, NULL, &data_copy, &ver_old, 0, gene_orm_affected_zv(return_value));
        }
    } else {
        /* carry assoc where attributes into the new row */
		if (Z_TYPE_P(where) == IS_ARRAY) {
			zend_string *k;
			zend_ulong idx;
			zval *v;
			ZEND_HASH_FOREACH_KEY_VAL(Z_ARRVAL_P(where), idx, k, v) {
				if (k && Z_TYPE_P(v) != IS_ARRAY &&
					!zend_hash_exists(Z_ARRVAL(data_copy), k)) {
					zval tmp;
					ZVAL_COPY(&tmp, v);
					zend_hash_update(Z_ARRVAL(data_copy), k, &tmp);
				}
			} ZEND_HASH_FOREACH_END();
		}
		if (meta.timestamps) {
			gene_orm_apply_timestamps(&data_copy, 1, &meta);
		}
		ZVAL_STR_COPY(&args[0], meta.table);
		ZVAL_COPY(&args[1], &data_copy);
		gene_orm_db_call(db, "insert", 2, args, &retval);
		zval_ptr_dtor(&args[0]);
		zval_ptr_dtor(&args[1]);
		zval_ptr_dtor(&retval);
		if (UNEXPECTED(gene_orm_has_exception())) goto cleanup_data;
		{
			zval *pk_in = gene_orm_pk_value(&data_copy, meta.primary_key);
			if (pk_in) {
				zval lid;
				ZVAL_COPY(return_value, pk_in);
				if (gene_orm_db_call(db, "lastId", 0, NULL, &lid) == SUCCESS) {
					zval_ptr_dtor(&lid);
				}
			} else if (gene_orm_db_call(db, "lastId", 0, NULL, return_value) != SUCCESS) {
				RETVAL_LONG(0);
			} else {
				gene_orm_normalize_id(return_value);
			}
		}
        if (!EG(exception)) gene_orm_version_commit_write(db, &meta, &ver_keys, return_value, &data_copy, &ver_old, 0, 1);
    }

cleanup_data:
	zval_ptr_dtor(&data_copy);
cleanup:
    zval_ptr_dtor(&ver_keys);
    zval_ptr_dtor(&ver_old);
	if (!Z_ISUNDEF(row)) {
		zval_ptr_dtor(&row);
	}
	gene_orm_db_reset(db);
	zval_ptr_dtor(db); /* N1: owned copy from gene_orm_get_db() */
	gene_orm_meta_release(&meta);
}
/* }}} */

/*
 * {{{ public static Gene\Orm\Model::toggle($id, string $field, array $values = [0, 1])
 * [GENE_FEATURE:2026-08-18 4.1] Compare-and-swap status flip:
 *   UPDATE t SET field=:new [, updated_at=...] WHERE pk=:id AND field=:cur
 * The CAS guard means a concurrent toggle loses instead of double-flipping.
 * Returns affected rows (0 when the row vanished or lost the race).
 * $updatedAt is synced automatically when $timestamps is on (3.2). */
PHP_METHOD(gene_orm_model, toggle)
{
    zval ver_keys, ver_old;
    ZVAL_UNDEF(&ver_keys);
    ZVAL_UNDEF(&ver_old);
	zval *id = NULL, *values = NULL;
	zend_string *field = NULL;
	gene_orm_meta_t meta;
	zend_class_entry *ce = gene_orm_called_ce();
	zval db_holder, *db = &db_holder, args[2], retval, row, lim, data_arr, where_arr;
	zval defaults;
	smart_str buf = {0};

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "zS|a", &id, &field, &values) == FAILURE) {
		return;
	}
	if (!values) {
		array_init(&defaults);
		{
			zval v0, v1;
			ZVAL_LONG(&v0, 0);
			ZVAL_LONG(&v1, 1);
			add_next_index_zval(&defaults, &v0);
			add_next_index_zval(&defaults, &v1);
		}
		values = &defaults;
	} else {
		ZVAL_UNDEF(&defaults);
	}
	if (zend_hash_num_elements(Z_ARRVAL_P(values)) != 2) {
		if (!Z_ISUNDEF(defaults)) {
			zval_ptr_dtor(&defaults);
		}
		zend_throw_exception_ex(NULL, 0,
			"Gene\\Orm\\Model::toggle() expects exactly 2 values");
		RETURN_LONG(0);
	}
	if (gene_orm_meta_load(ce, &meta) != SUCCESS) {
		if (!Z_ISUNDEF(defaults)) {
			zval_ptr_dtor(&defaults);
		}
		RETURN_LONG(0);
	}
	if (gene_orm_get_db(meta.connection, db) != SUCCESS) {
		gene_orm_meta_release(&meta);
		if (!Z_ISUNDEF(defaults)) {
			zval_ptr_dtor(&defaults);
		}
		RETURN_LONG(0);
	}

	/* read current value */
	gene_orm_db_select(db, meta.table, &meta.fields);
	if (UNEXPECTED(gene_orm_has_exception())) { ZVAL_UNDEF(&row); goto cleanup; }
	gene_orm_append_pk(&buf, db, meta.primary_key);
	smart_str_appends(&buf, "=?");
	smart_str_0(&buf);
	ZVAL_STR(&args[0], buf.s);
	ZVAL_COPY(&args[1], id);
	gene_orm_db_call(db, "where", 2, args, &retval);
	zval_ptr_dtor(&args[1]);
	zval_ptr_dtor(&retval);
	/* args[0] borrows buf.s — freed below */
	if (UNEXPECTED(gene_orm_has_exception())) { ZVAL_UNDEF(&row); goto cleanup; }
	ZVAL_LONG(&lim, 1);
	gene_orm_db_call(db, "limit", 1, &lim, &retval);
	zval_ptr_dtor(&retval);
	if (UNEXPECTED(gene_orm_has_exception())) { ZVAL_UNDEF(&row); goto cleanup; }
	if (gene_orm_db_call(db, "row", 0, NULL, &row) != SUCCESS ||
		Z_TYPE(row) != IS_ARRAY) {
		if (!Z_ISUNDEF(row)) {
			zval_ptr_dtor(&row);
		}
		ZVAL_UNDEF(&row);
		gene_orm_db_reset(db);
		RETVAL_LONG(0);
		goto cleanup;
	}
	gene_orm_db_reset(db);

	{
		zval *cur = zend_hash_find(Z_ARRVAL(row), field);
		zval *v0 = zend_hash_index_find(Z_ARRVAL_P(values), 0);
		zval *v1 = zend_hash_index_find(Z_ARRVAL_P(values), 1);
		zval cmp, new_val;
		if (!v0 || !v1) {
			zval_ptr_dtor(&row);
			zend_throw_exception_ex(NULL, 0,
				"Gene\\Orm\\Model::toggle() values must be a list of 2");
			ZVAL_UNDEF(&row);
			goto cleanup;
		}
		ZVAL_LONG(&cmp, -1);
		if (cur && Z_TYPE_P(cur) != IS_NULL) {
			compare_function(&cmp, cur, v0);
		}
		ZVAL_COPY(&new_val, (Z_TYPE(cmp) == IS_LONG && Z_LVAL(cmp) == 0) ? v1 : v0);

		array_init(&data_arr);
		zend_hash_update(Z_ARRVAL(data_arr), field, &new_val); /* moves new_val */
		if (meta.timestamps) {
			gene_orm_apply_timestamps(&data_arr, 0, &meta);
		}

		array_init(&where_arr);
		{
			zval t;
			ZVAL_COPY(&t, id);
			zend_hash_update(Z_ARRVAL(where_arr), meta.primary_key, &t);
			if (cur && Z_TYPE_P(cur) != IS_NULL) {
				/* CAS guard; a NULL current value can't be matched with "= ?"
				 * (NULL never equals), so it falls back to the pk-only update */
				ZVAL_COPY(&t, cur);
				zend_hash_update(Z_ARRVAL(where_arr), field, &t);
			}
		}

		if (gene_orm_version_keys(ce, &ver_keys)) {
            gene_orm_version_prefetch(db, &meta, &ver_keys, id, 0, &ver_old);
            if (EG(exception)) goto cleanup_arrays;
        }
        ZVAL_STR_COPY(&args[0], meta.table);
		ZVAL_COPY(&args[1], &data_arr);
		gene_orm_db_call(db, "update", 2, args, &retval);
		zval_ptr_dtor(&args[0]);
		zval_ptr_dtor(&args[1]);
		zval_ptr_dtor(&retval);
		if (UNEXPECTED(gene_orm_has_exception())) goto cleanup_arrays;

		ZVAL_COPY(&args[0], &where_arr);
		gene_orm_db_call(db, "where", 1, args, &retval);
		zval_ptr_dtor(&args[0]);
		zval_ptr_dtor(&retval);
		if (UNEXPECTED(gene_orm_has_exception())) goto cleanup_arrays;

		if (gene_orm_db_call(db, "affectedRows", 0, NULL, return_value) != SUCCESS) {
			RETVAL_LONG(0);
		}

        if (!EG(exception)) gene_orm_version_commit_write(db, &meta, &ver_keys, id, &data_arr, &ver_old, 0, gene_orm_affected_zv(return_value));
cleanup_arrays:
		zval_ptr_dtor(&data_arr);
		zval_ptr_dtor(&where_arr);
		zval_ptr_dtor(&row);
		ZVAL_UNDEF(&row);
	}

cleanup:
    zval_ptr_dtor(&ver_keys);
    zval_ptr_dtor(&ver_old);
	if (!Z_ISUNDEF(row)) {
		zval_ptr_dtor(&row);
	}
	gene_orm_db_reset(db);
	zval_ptr_dtor(db); /* N1: owned copy from gene_orm_get_db() */
	gene_orm_meta_release(&meta);
	smart_str_free(&buf);
	if (!Z_ISUNDEF(defaults)) {
		zval_ptr_dtor(&defaults);
	}
}
/* }}} */

/*
 * {{{ public Gene\Orm\Model::fill(array $data, bool $hydrate = true)
 */
PHP_METHOD(gene_orm_model, fill)
{
	zval *self = getThis(), *data = NULL;
	zval attrs, *existing, *val;
	zend_string *key;
	zend_ulong idx;
	gene_orm_meta_t meta;
	zend_bool hydrate = 1;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "a|b", &data, &hydrate) == FAILURE) {
		return;
	}
	if (gene_orm_meta_load(Z_OBJCE_P(self), &meta) != SUCCESS) {
		RETURN_NULL();
	}

	existing = zend_read_property(gene_orm_model_ce, gene_strip_obj(self),
		ZEND_STRL(GENE_ORM_ATTRS), 1, NULL);
	if (existing && Z_TYPE_P(existing) == IS_ARRAY) {
		ZVAL_COPY(&attrs, existing);
		SEPARATE_ARRAY(&attrs);
	} else {
		array_init(&attrs);
	}

	ZEND_HASH_FOREACH_KEY_VAL(Z_ARRVAL_P(data), idx, key, val) {
		zval tmp;
		ZVAL_COPY(&tmp, val);
		if (key) {
			zend_hash_update(Z_ARRVAL(attrs), key, &tmp);
		} else {
			zend_hash_index_update(Z_ARRVAL(attrs), idx, &tmp);
		}
	} ZEND_HASH_FOREACH_END();

	zend_update_property(gene_orm_model_ce, gene_strip_obj(self),
		ZEND_STRL(GENE_ORM_ATTRS), &attrs);

	/* [GENE_FIX:2026-08-09 M1] Hydration: when the merged attributes carry a
	 * non-empty primary key (e.g. fill(Model::find($id))), mark the instance as
	 * existing so save() takes the UPDATE branch instead of issuing a duplicate
	 * INSERT with an explicit primary key (UNIQUE conflict / duplicated rows).
	 * [GENE_FIX:2026-08-10 N2] $hydrate=false opts out of the auto-marking —
	 * the escape hatch for client-generated primary keys (UUID / natural key /
	 * data import), where the payload pk means "new row", not "persisted". */
	if (hydrate) {
		zval *inc = zend_read_static_property(Z_OBJCE_P(self), ZEND_STRL("incrementing"), 1);
		if (inc && !zend_is_true(inc)) hydrate = 0;
	}
	if (hydrate && gene_orm_pk_value(&attrs, meta.primary_key)) {
		zend_update_property_bool(gene_orm_model_ce, gene_strip_obj(self),
			ZEND_STRL(GENE_ORM_EXISTS), 1);
	}

	zval_ptr_dtor(&attrs);
	gene_orm_meta_release(&meta);
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public Gene\Orm\Model::setExists(bool $exists) — explicit exists flag
 */
PHP_METHOD(gene_orm_model, setExists)
{
	zval *self = getThis();
	zend_bool exists = 0;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|b", &exists) == FAILURE) {
		return;
	}
	/* [GENE_FIX:2026-08-10 N2] Escape hatch for the fill() hydration rule:
	 * on client-generated-primary-key tables, fill($data) marks exists=1 and
	 * save() would silently UPDATE 0 rows. setExists(false) (or
	 * fill($data, false)) forces the INSERT branch. */
	zend_update_property_bool(gene_orm_model_ce, gene_strip_obj(self),
		ZEND_STRL(GENE_ORM_EXISTS), exists);
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public Gene\Orm\Model::toArray()
 */
PHP_METHOD(gene_orm_model, toArray)
{
	zval *self = getThis();
	zval *attrs = zend_read_property(gene_orm_model_ce, gene_strip_obj(self),
		ZEND_STRL(GENE_ORM_ATTRS), 1, NULL);
	if (attrs && Z_TYPE_P(attrs) == IS_ARRAY) {
		RETURN_ZVAL(attrs, 1, 0);
	}
	array_init(return_value);
}
/* }}} */

/*
 * {{{ public Gene\Orm\Model::save()
 */
PHP_METHOD(gene_orm_model, save)
{
	zval *self = getThis();
	gene_orm_meta_t meta;
	zend_class_entry *ce = Z_OBJCE_P(self);
	zval db_holder, *db = &db_holder, *attrs, *exists, *pk_val, args[2], retval, data_copy;
	zval ver_keys, ver_old, pk_hold;
	zend_bool ver_on = 0;
	smart_str buf = {0};

	ZVAL_UNDEF(&ver_keys);
	ZVAL_UNDEF(&ver_old);
	ZVAL_UNDEF(&pk_hold);
	if (gene_orm_meta_load(ce, &meta) != SUCCESS) {
		RETURN_LONG(0);
	}
	attrs = zend_read_property(gene_orm_model_ce, gene_strip_obj(self),
		ZEND_STRL(GENE_ORM_ATTRS), 1, NULL);
	if (!attrs || Z_TYPE_P(attrs) != IS_ARRAY) {
		gene_orm_meta_release(&meta);
		RETURN_LONG(0);
	}
	if (gene_orm_get_db(meta.connection, db) != SUCCESS) {
		gene_orm_meta_release(&meta);
		RETURN_LONG(0);
	}
	ver_on = gene_orm_version_keys(ce, &ver_keys);

	exists = zend_read_property(gene_orm_model_ce, gene_strip_obj(self),
		ZEND_STRL(GENE_ORM_EXISTS), 1, NULL);
	pk_val = zend_hash_find(Z_ARRVAL_P(attrs), meta.primary_key);

	ZVAL_COPY(&data_copy, attrs);
	SEPARATE_ARRAY(&data_copy);

	if (exists && zend_is_true(exists) && pk_val &&
		Z_TYPE_P(pk_val) != IS_NULL && Z_TYPE_P(pk_val) != IS_UNDEF) {
		/* update — copy pk first, then drop from payload (avoids UAF on shared HT) */
		zval pk_copy;
		ZVAL_COPY(&pk_copy, pk_val);
		ZVAL_COPY(&pk_hold, &pk_copy);
		zend_hash_del(Z_ARRVAL(data_copy), meta.primary_key);
		if (meta.timestamps) {
			gene_orm_apply_timestamps(&data_copy, 0, &meta);
		}
		if (ver_on) {
			/* [GENE_FIX:2026-09-23 S1] Always prefetch the pre-write row by
			 * pk: `attributes` holds the MODIFIED values (fill()/property
			 * writes), not the stored row — reusing them as `ver_old`
			 * loses the old version key when a mapped column is renamed. */
			gene_orm_version_prefetch(db, &meta, &ver_keys, &pk_copy, 0, &ver_old);
			if (UNEXPECTED(gene_orm_has_exception())) {
				zval_ptr_dtor(&pk_copy);
				goto cleanup;
			}
		}
		ZVAL_STR_COPY(&args[0], meta.table);
		ZVAL_COPY(&args[1], &data_copy);
		gene_orm_db_call(db, "update", 2, args, &retval);
		zval_ptr_dtor(&args[0]);
		zval_ptr_dtor(&args[1]);
		zval_ptr_dtor(&retval);
		if (UNEXPECTED(gene_orm_has_exception())) {
			zval_ptr_dtor(&pk_copy);
			goto cleanup;
		}

		gene_orm_append_pk(&buf, db, meta.primary_key);
		smart_str_appends(&buf, "=?");
		smart_str_0(&buf);
		ZVAL_STR(&args[0], buf.s);
		ZVAL_COPY(&args[1], &pk_copy);
		gene_orm_db_call(db, "where", 2, args, &retval);
		zval_ptr_dtor(&args[0]);
		zval_ptr_dtor(&args[1]);
		zval_ptr_dtor(&retval);
		zval_ptr_dtor(&pk_copy);
		if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

		if (gene_orm_db_call(db, "affectedRows", 0, NULL, return_value) != SUCCESS) {
			RETVAL_LONG(0);
		} else if ((Z_TYPE_P(return_value) == IS_LONG && Z_LVAL_P(return_value) == 0) ||
			(Z_TYPE_P(return_value) == IS_STRING &&
				ZEND_STRTOL(Z_STRVAL_P(return_value), NULL, 10) == 0)) {
			/* [GENE_FIX:2026-08-10 N2] A hydrated model whose row is missing
			 * (typical: client-generated primary key inserted via fill()+save())
			 * used to fail silently — 0 rows affected, return 0, no error. */
			php_error_docref(NULL, E_NOTICE,
				"UPDATE affected 0 rows on \"%s\" -- the row may not exist; "
				"to insert with a client-generated primary key use fill($data, false) + save(), setExists(false), or Model::create()",
				ZSTR_VAL(meta.table));
		}
	} else {
		if (meta.timestamps) {
			gene_orm_apply_timestamps(&data_copy, 1, &meta);
		}
		ZVAL_STR_COPY(&args[0], meta.table);
		ZVAL_COPY(&args[1], &data_copy);
		gene_orm_db_call(db, "insert", 2, args, &retval);
		zval_ptr_dtor(&args[0]);
		zval_ptr_dtor(&args[1]);
		zval_ptr_dtor(&retval);
		if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

		{
			zval *pk_in = gene_orm_pk_value(&data_copy, meta.primary_key);
			if (pk_in) {
				/* [GENE_FIX:2026-08-10 N3] The payload already carries a non-empty
				 * (client-generated) primary key: lastInsertId() would be the driver
				 * rowid, not the pk. Return the payload pk verbatim and skip
				 * normalize_id() — that normalization is for the auto-increment
				 * scenario only (a zero-padded string key like '007' must not be
				 * mangled to int 7). insert() is lazy, so a read call (lastId)
				 * is still needed to actually execute it; its rowid is discarded. */
				zval lid;
				ZVAL_COPY(return_value, pk_in);
				if (gene_orm_db_call(db, "lastId", 0, NULL, &lid) == SUCCESS) {
					zval_ptr_dtor(&lid);
				}
				zend_update_property_bool(gene_orm_model_ce, gene_strip_obj(self),
					ZEND_STRL(GENE_ORM_EXISTS), 1);
			} else if (gene_orm_db_call(db, "lastId", 0, NULL, return_value) == SUCCESS) {
				gene_orm_normalize_id(return_value); /* M2: string id → int (auto-increment only) */
				if (Z_TYPE_P(return_value) != IS_NULL &&
					!(Z_TYPE_P(return_value) == IS_LONG && Z_LVAL_P(return_value) == 0)) {
					zval tmp, *attrs_w;
					ZVAL_COPY(&tmp, return_value);
					attrs_w = zend_read_property(gene_orm_model_ce, gene_strip_obj(self),
						ZEND_STRL(GENE_ORM_ATTRS), 0, NULL);
					if (attrs_w && Z_TYPE_P(attrs_w) == IS_ARRAY) {
						SEPARATE_ARRAY(attrs_w);
						zend_hash_update(Z_ARRVAL_P(attrs_w), meta.primary_key, &tmp);
					} else {
						zval_ptr_dtor(&tmp);
					}
					zend_update_property_bool(gene_orm_model_ce, gene_strip_obj(self),
						ZEND_STRL(GENE_ORM_EXISTS), 1);
				}
			} else {
				RETVAL_LONG(0);
			}
		}
	}

cleanup:
	if (ver_on && !gene_orm_has_exception()) {
		zval *pkz = (Z_TYPE(pk_hold) != IS_UNDEF) ? &pk_hold : return_value;
		zend_long n = gene_orm_affected_zv(return_value);
		if (n <= 0 && Z_TYPE_P(return_value) != IS_UNDEF && Z_TYPE_P(return_value) != IS_LONG) {
			n = 1;
		}
		gene_orm_version_commit_write(db, &meta, &ver_keys, pkz, &data_copy, &ver_old, 0, n);
	}
	gene_orm_db_reset(db);
	zval_ptr_dtor(db); /* N1: owned copy from gene_orm_get_db() */
	zval_ptr_dtor(&data_copy);
	if (ver_on) {
		zval_ptr_dtor(&ver_keys);
	}
	if (Z_TYPE(ver_old) != IS_UNDEF) {
		zval_ptr_dtor(&ver_old);
	}
	if (Z_TYPE(pk_hold) != IS_UNDEF) {
		zval_ptr_dtor(&pk_hold);
	}
	gene_orm_meta_release(&meta);
}
/* }}} */

/*
 * {{{ public Gene\Orm\Model::delete()
 */
PHP_METHOD(gene_orm_model, delete)
{
	zval *self = getThis();
	gene_orm_meta_t meta;
	zend_class_entry *ce = Z_OBJCE_P(self);
	zval *attrs, *pk_val;

	if (gene_orm_meta_load(ce, &meta) != SUCCESS) {
		RETURN_LONG(0);
	}
	attrs = zend_read_property(gene_orm_model_ce, gene_strip_obj(self),
		ZEND_STRL(GENE_ORM_ATTRS), 1, NULL);
	if (!attrs || Z_TYPE_P(attrs) != IS_ARRAY) {
		gene_orm_meta_release(&meta);
		RETURN_LONG(0);
	}
	pk_val = zend_hash_find(Z_ARRVAL_P(attrs), meta.primary_key);
	if (!pk_val) {
		gene_orm_meta_release(&meta);
		RETURN_LONG(0);
	}

	/* Reuse destroy logic via static call pattern */
	{
		zval db_holder, *db = &db_holder, args[2], retval, pk_copy;
		zval ver_keys, ver_old, pk_hold;
		zend_bool ver_on = 0;
		smart_str buf = {0};

		ZVAL_UNDEF(&ver_keys);
		ZVAL_UNDEF(&ver_old);
		ZVAL_COPY(&pk_copy, pk_val);
		ZVAL_COPY(&pk_hold, &pk_copy);

		if (gene_orm_get_db(meta.connection, db) != SUCCESS) {
			zval_ptr_dtor(&pk_copy);
			zval_ptr_dtor(&pk_hold);
			gene_orm_meta_release(&meta);
			RETURN_LONG(0);
		}
		ver_on = gene_orm_version_keys(ce, &ver_keys);
		if (ver_on) {
			gene_orm_version_prefetch(db, &meta, &ver_keys, &pk_copy, 1, &ver_old);
			if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;
		}
		ZVAL_STR_COPY(&args[0], meta.table);
		gene_orm_db_call(db, "delete", 1, args, &retval);
		zval_ptr_dtor(&args[0]);
		zval_ptr_dtor(&retval);
		if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

		gene_orm_append_pk(&buf, db, meta.primary_key);
		smart_str_appends(&buf, "=?");
		smart_str_0(&buf);
		ZVAL_STR(&args[0], buf.s);
		ZVAL_COPY(&args[1], &pk_copy);
		gene_orm_db_call(db, "where", 2, args, &retval);
		zval_ptr_dtor(&args[0]);
		zval_ptr_dtor(&args[1]);
		zval_ptr_dtor(&retval);
		zval_ptr_dtor(&pk_copy);
		ZVAL_UNDEF(&pk_copy);
		if (UNEXPECTED(gene_orm_has_exception())) goto cleanup;

		if (gene_orm_db_call(db, "affectedRows", 0, NULL, return_value) != SUCCESS) {
			RETVAL_LONG(0);
		}
		zend_update_property_bool(gene_orm_model_ce, gene_strip_obj(self),
			ZEND_STRL(GENE_ORM_EXISTS), 0);
		/* Drop pk so a subsequent save() cannot revive the deleted id */
		{
			zval *attrs_w = zend_read_property(gene_orm_model_ce, gene_strip_obj(self),
				ZEND_STRL(GENE_ORM_ATTRS), 0, NULL);
			if (attrs_w && Z_TYPE_P(attrs_w) == IS_ARRAY) {
				SEPARATE_ARRAY(attrs_w);
				zend_hash_del(Z_ARRVAL_P(attrs_w), meta.primary_key);
			}
		}

cleanup:
		if (ver_on && !gene_orm_has_exception()) {
			gene_orm_version_commit_write(db, &meta, &ver_keys, &pk_hold, NULL, &ver_old, 1, gene_orm_affected_zv(return_value));
		}
		if (!Z_ISUNDEF(pk_copy)) {
			zval_ptr_dtor(&pk_copy);
		}
		zval_ptr_dtor(&pk_hold);
		if (ver_on) {
			zval_ptr_dtor(&ver_keys);
		}
		if (Z_TYPE(ver_old) != IS_UNDEF) {
			zval_ptr_dtor(&ver_old);
		}
		gene_orm_db_reset(db);
		zval_ptr_dtor(db); /* N1: owned copy from gene_orm_get_db() */
	}
	gene_orm_meta_release(&meta);
}
/* }}} */

/*
 * {{{ public Gene\Orm\Model::__get($name) — attributes first, then DI (parent)
 */
PHP_METHOD(gene_orm_model, __get)
{
	zval *self = getThis();
	zend_string *name = NULL;
	zval *attrs, *val, *exists;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|S", &name) == FAILURE) {
		return;
	}
	if (!name) {
		RETURN_NULL();
	}

	if (zend_string_equals_literal(name, GENE_ORM_EXISTS)) {
		exists = zend_read_property(gene_orm_model_ce, gene_strip_obj(self),
			ZEND_STRL(GENE_ORM_EXISTS), 1, NULL);
		RETURN_BOOL(exists && zend_is_true(exists));
	}
	if (zend_string_equals_literal(name, GENE_ORM_ATTRS)) {
		attrs = zend_read_property(gene_orm_model_ce, gene_strip_obj(self),
			ZEND_STRL(GENE_ORM_ATTRS), 1, NULL);
		if (attrs && Z_TYPE_P(attrs) == IS_ARRAY) {
			RETURN_ZVAL(attrs, 1, 0);
		}
		array_init(return_value);
		return;
	}

	attrs = zend_read_property(gene_orm_model_ce, gene_strip_obj(self),
		ZEND_STRL(GENE_ORM_ATTRS), 1, NULL);
	if (attrs && Z_TYPE_P(attrs) == IS_ARRAY) {
		val = zend_hash_find(Z_ARRVAL_P(attrs), name);
		if (val) {
			RETURN_ZVAL(val, 1, 0);
		}
	}

	/* Fall through to Gene\Model DI lookup ($this->db, etc.) */
	{
		zend_string *class_name = gene_get_class_name_fast();
		zval *pzval;
		if (!class_name) {
			RETURN_NULL();
		}
		pzval = gene_di_get_class(class_name, name);
		if (pzval) {
			RETURN_ZVAL(pzval, 1, 0);
		}
	}
	RETURN_NULL();
}
/* }}} */

/*
 * {{{ public Gene\Orm\Model::__set($name, $value) — write attributes (not DI)
 */
PHP_METHOD(gene_orm_model, __set)
{
	zval *self = getThis();
	zend_string *name;
	zval *value, *attrs, attrs_copy;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "Sz", &name, &value) == FAILURE) {
		return;
	}
	if (zend_string_equals_literal(name, GENE_ORM_EXISTS) ||
		zend_string_equals_literal(name, GENE_ORM_ATTRS)) {
		RETURN_FALSE;
	}

	attrs = zend_read_property(gene_orm_model_ce, gene_strip_obj(self),
		ZEND_STRL(GENE_ORM_ATTRS), 1, NULL);
	if (attrs && Z_TYPE_P(attrs) == IS_ARRAY) {
		ZVAL_COPY(&attrs_copy, attrs);
		SEPARATE_ARRAY(&attrs_copy);
	} else {
		array_init(&attrs_copy);
	}
	{
		zval tmp;
		ZVAL_COPY(&tmp, value);
		zend_hash_update(Z_ARRVAL(attrs_copy), name, &tmp);
	}
	zend_update_property(gene_orm_model_ce, gene_strip_obj(self),
		ZEND_STRL(GENE_ORM_ATTRS), &attrs_copy);
	zval_ptr_dtor(&attrs_copy);
	RETURN_TRUE;
}
/* }}} */

/*
 * {{{ public Gene\Orm\Model::__isset($name) — attributes-aware isset()
 */
PHP_METHOD(gene_orm_model, __isset)
{
	zval *self = getThis();
	zend_string *name = NULL;
	zval *attrs, *val;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|S", &name) == FAILURE) {
		return;
	}
	if (!name) {
		RETURN_FALSE;
	}
	/* [GENE_FIX:2026-08-09 M7] isset($m->name) / empty() / ?? used to always
	 * report "missing" because __isset was never implemented. */
	if (zend_string_equals_literal(name, GENE_ORM_EXISTS) ||
		zend_string_equals_literal(name, GENE_ORM_ATTRS)) {
		RETURN_TRUE;
	}
	attrs = zend_read_property(gene_orm_model_ce, gene_strip_obj(self),
		ZEND_STRL(GENE_ORM_ATTRS), 1, NULL);
	if (attrs && Z_TYPE_P(attrs) == IS_ARRAY) {
		val = zend_hash_find(Z_ARRVAL_P(attrs), name);
		RETURN_BOOL(val && Z_TYPE_P(val) != IS_NULL);
	}
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ public Gene\Orm\Model::__unset($name) — remove an attribute
 */
PHP_METHOD(gene_orm_model, __unset)
{
	zval *self = getThis();
	zend_string *name = NULL;
	zval *attrs;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|S", &name) == FAILURE) {
		return;
	}
	if (!name) {
		RETURN_FALSE;
	}
	if (zend_string_equals_literal(name, GENE_ORM_EXISTS) ||
		zend_string_equals_literal(name, GENE_ORM_ATTRS)) {
		RETURN_FALSE;
	}
	attrs = zend_read_property(gene_orm_model_ce, gene_strip_obj(self),
		ZEND_STRL(GENE_ORM_ATTRS), 0, NULL);
	if (attrs && Z_TYPE_P(attrs) == IS_ARRAY) {
		SEPARATE_ARRAY(attrs);
		zend_hash_del(Z_ARRVAL_P(attrs), name);
	}
	RETURN_TRUE;
}
/* }}} */

/*
 * {{{ public static Gene\Orm\Model::flip($id, string $field, array $values = [0, 1])
 * [GENE_FEATURE:2026-09-23 O2] One UPDATE, row-lock serialized. Unlike toggle()
 * this does not SELECT and does not drop a concurrent flip: two commits both
 * change the column. toggle() keeps its compare-and-swap semantics. */
PHP_METHOD(gene_orm_model, flip)
{
	zval *id = NULL, *values = NULL;
	zend_string *field = NULL;
	gene_orm_meta_t meta;
	zend_class_entry *ce = gene_orm_called_ce();
	zval db_holder, *db = &db_holder, args[2], retval, defaults, binds, ts;
	zval ver_keys, ver_old;
	zend_bool ver_on = 0;
	zval *v0, *v1;
	smart_str sql = {0};
	char oq, cq;

	ZVAL_UNDEF(&defaults);
	ZVAL_UNDEF(&binds);
	ZVAL_UNDEF(&ts);
	ZVAL_UNDEF(&ver_keys);
	ZVAL_UNDEF(&ver_old);

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "zS|a", &id, &field, &values) == FAILURE) {
		return;
	}
	if (!values) {
		array_init(&defaults);
		{
			zval a, b;
			ZVAL_LONG(&a, 0);
			ZVAL_LONG(&b, 1);
			add_next_index_zval(&defaults, &a);
			add_next_index_zval(&defaults, &b);
		}
		values = &defaults;
	}
	if (zend_hash_num_elements(Z_ARRVAL_P(values)) != 2) {
		zend_throw_exception_ex(NULL, 0, "Gene\\Orm\\Model::flip() expects exactly 2 values");
		RETVAL_LONG(0);
		goto cleanup_local;
	}
	v0 = zend_hash_index_find(Z_ARRVAL_P(values), 0);
	v1 = zend_hash_index_find(Z_ARRVAL_P(values), 1);
	if (!v0 || !v1) {
		zend_throw_exception_ex(NULL, 0, "Gene\\Orm\\Model::flip() values must be a list of 2");
		RETVAL_LONG(0);
		goto cleanup_local;
	}
	if (!gene_orm_valid_ident(field)) {
		zend_throw_exception_ex(NULL, 0, "Gene\\Orm\\Model::flip() expects a plain column name");
		RETVAL_LONG(0);
		goto cleanup_local;
	}
	if (gene_orm_meta_load(ce, &meta) != SUCCESS) {
		RETVAL_LONG(0);
		goto cleanup_local;
	}
	if (!gene_orm_field_listed(&meta, field)) {
		zend_throw_exception_ex(NULL, 0, "Gene\\Orm\\Model::flip() field is not in $fields");
		RETVAL_LONG(0);
		gene_orm_meta_release(&meta);
		goto cleanup_local;
	}
	if (gene_orm_get_db(meta.connection, db) != SUCCESS) {
		gene_orm_meta_release(&meta);
		RETVAL_LONG(0);
		goto cleanup_local;
	}
	ver_on = gene_orm_version_keys(ce, &ver_keys);

	gene_orm_ident_quotes(db, &oq, &cq);
	smart_str_appends(&sql, "UPDATE ");
	gene_quote_identifier(&sql, ZSTR_VAL(meta.table), ZSTR_LEN(meta.table), oq, cq);
	smart_str_appends(&sql, " SET ");
	gene_quote_identifier(&sql, ZSTR_VAL(field), ZSTR_LEN(field), oq, cq);
	smart_str_appends(&sql, " = CASE WHEN ");
	gene_quote_identifier(&sql, ZSTR_VAL(field), ZSTR_LEN(field), oq, cq);
	smart_str_appends(&sql, " = ? THEN ");

	array_init_size(&binds, 5);
	{
		zval c;
		ZVAL_COPY(&c, v0); add_next_index_zval(&binds, &c);
	}
	/* [GENE_FIX:2026-09-23 R6] PostgreSQL native prepares infer THEN/ELSE
	 * parameter types from context — all-unknown branches become `text` and
	 * fail on integer columns. Inline IS_LONG values as integer literals and
	 * booleans as driver-native literals; strings keep binding (PG coerces
	 * text→varchar). The WHEN branch stays bound: the column pins its type. */
	{
		zend_bool pg = (gene_orm_db_kind(db) == GENE_ORM_DB_PGSQL);
		zend_bool i0 = (Z_TYPE_P(v0) == IS_LONG) ||
			(Z_TYPE_P(v0) == IS_TRUE) || (Z_TYPE_P(v0) == IS_FALSE);
		zend_bool i1 = (Z_TYPE_P(v1) == IS_LONG) ||
			(Z_TYPE_P(v1) == IS_TRUE) || (Z_TYPE_P(v1) == IS_FALSE);
		zval c;

		if (i1) {
			if (Z_TYPE_P(v1) == IS_LONG) {
				smart_str_append_long(&sql, Z_LVAL_P(v1));
			} else if (pg) {
				smart_str_appends(&sql, Z_TYPE_P(v1) == IS_TRUE ? "TRUE" : "FALSE");
			} else {
				smart_str_appendc(&sql, Z_TYPE_P(v1) == IS_TRUE ? '1' : '0');
			}
		} else {
			smart_str_appendc(&sql, '?');
			ZVAL_COPY(&c, v1); add_next_index_zval(&binds, &c);
		}
		smart_str_appends(&sql, " ELSE ");
		if (i0) {
			if (Z_TYPE_P(v0) == IS_LONG) {
				smart_str_append_long(&sql, Z_LVAL_P(v0));
			} else if (pg) {
				smart_str_appends(&sql, Z_TYPE_P(v0) == IS_TRUE ? "TRUE" : "FALSE");
			} else {
				smart_str_appendc(&sql, Z_TYPE_P(v0) == IS_TRUE ? '1' : '0');
			}
		} else {
			smart_str_appendc(&sql, '?');
			ZVAL_COPY(&c, v0); add_next_index_zval(&binds, &c);
		}
		smart_str_appends(&sql, " END");
	}
	if (meta.timestamps && meta.updated_at) {
		array_init(&ts);
		gene_orm_apply_timestamps(&ts, 0, &meta);
		{
			zval *uv = zend_hash_find(Z_ARRVAL(ts), meta.updated_at);
			if (uv) {
				zval c;
				smart_str_appends(&sql, ", ");
				gene_quote_identifier(&sql, ZSTR_VAL(meta.updated_at), ZSTR_LEN(meta.updated_at), oq, cq);
				smart_str_appends(&sql, " = ?");
				ZVAL_COPY(&c, uv);
				add_next_index_zval(&binds, &c);
			}
		}
	}
	smart_str_appends(&sql, " WHERE ");
	gene_quote_identifier(&sql, ZSTR_VAL(meta.primary_key), ZSTR_LEN(meta.primary_key), oq, cq);
	smart_str_appends(&sql, " = ?");
	smart_str_0(&sql);
	{
		zval c;
		ZVAL_COPY(&c, id);
		add_next_index_zval(&binds, &c);
	}

	ZVAL_STR(&args[0], sql.s);
	args[1] = binds;
	gene_orm_db_call(db, "sql", 2, args, &retval);
	zval_ptr_dtor(&retval);
	if (UNEXPECTED(gene_orm_has_exception())) goto cleanup_db;

	if (gene_orm_db_call(db, "affectedRows", 0, NULL, return_value) != SUCCESS) {
		RETVAL_LONG(0);
	}
	if (ver_on && !gene_orm_has_exception()) {
		zval flip_data;
		zend_long n = gene_orm_affected_zv(return_value);

		ZVAL_UNDEF(&flip_data);
		/* [GENE_FIX:2026-09-23 R2] Post-update prefetch: flip never changes
		 * the mapped columns' identity except possibly the flipped column
		 * itself, whose post-update row value plus its counterpart covers
		 * both directions. Secondary columns get their current value so a
		 * flip invalidates e.g. the by-login-name cache too.
		 * [GENE_FIX:2026-09-23 S7] Skipped entirely when the UPDATE hit no
		 * row — commit_write() would be a no-op anyway. */
		if (n > 0) {
			gene_orm_version_prefetch(db, &meta, &ver_keys, id, 0, &ver_old);
			if (UNEXPECTED(gene_orm_has_exception())) goto cleanup_db;
			if (gene_orm_version_col_mapped(&ver_keys, &meta, field)) {
				zval *cur, other;
				array_init(&flip_data);
				cur = (Z_TYPE(ver_old) == IS_ARRAY)
					? zend_hash_find(Z_ARRVAL(ver_old), field) : NULL;
				if (cur) {
					int cmp = zend_compare(cur, v0);
					ZVAL_COPY(&other, (cmp == 0) ? v1 : v0);
				} else {
					ZVAL_COPY(&other, v0);
				}
				add_assoc_zval_ex(&flip_data, ZSTR_VAL(field), ZSTR_LEN(field), &other);
			}
			gene_orm_version_commit_write(db, &meta, &ver_keys, id,
				Z_TYPE(flip_data) == IS_ARRAY ? &flip_data : NULL, &ver_old, 0, n);
		}
		if (Z_TYPE(flip_data) != IS_UNDEF) {
			zval_ptr_dtor(&flip_data);
		}
	}

cleanup_db:
	gene_orm_db_reset(db);
	zval_ptr_dtor(db);
	gene_orm_meta_release(&meta);
cleanup_local:
	smart_str_free(&sql);
	if (Z_TYPE(binds) != IS_UNDEF) {
		zval_ptr_dtor(&binds);
	}
	if (Z_TYPE(defaults) != IS_UNDEF) {
		zval_ptr_dtor(&defaults);
	}
	if (Z_TYPE(ts) != IS_UNDEF) {
		zval_ptr_dtor(&ts);
	}
	if (ver_on) {
		zval_ptr_dtor(&ver_keys);
	}
	if (Z_TYPE(ver_old) != IS_UNDEF) {
		zval_ptr_dtor(&ver_old);
	}
}
/* }}} */

/*
 * {{{ public static Gene\Orm\Model::transaction(callable $fn)
 * Uses this model's $connection (default "db"). Nested calls on the same
 * PDO connection do not begin a second transaction.
 */
PHP_METHOD(gene_orm_model, transaction)
{
	zend_fcall_info fci;
	zend_fcall_info_cache fcc = empty_fcall_info_cache;
	gene_orm_meta_t meta;
	zend_class_entry *ce = gene_orm_called_ce();
	zval db, *pdo;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "f", &fci, &fcc) == FAILURE) {
		return;
	}
	if (gene_orm_meta_load(ce, &meta) != SUCCESS) {
		return;
	}
	if (gene_orm_get_db(meta.connection, &db) != SUCCESS) {
		gene_orm_meta_release(&meta);
		return;
	}
	gene_orm_meta_release(&meta);

	pdo = zend_read_property(Z_OBJCE(db), gene_strip_obj(&db), ZEND_STRL("pdo"), 1, NULL);
	gene_pdo_run_transaction(pdo, &fci, &fcc, return_value);
	zval_ptr_dtor(&db);
}
/* }}} */

const zend_function_entry gene_orm_model_methods[] = {
	PHP_ME(gene_orm_model, query, gene_orm_model_void_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_orm_model, where, gene_orm_model_where_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_orm_model, find, gene_orm_model_find_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_orm_model, findAll, gene_orm_model_findall_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_orm_model, paginate, gene_orm_model_paginate_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_orm_model, page, gene_orm_model_page_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_orm_model, create, gene_orm_model_create_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_orm_model, updateBy, gene_orm_model_updateby_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_orm_model, destroy, gene_orm_model_destroy_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_orm_model, destroyAll, gene_orm_model_destroyall_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_orm_model, findMany, gene_orm_model_findmany_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_orm_model, createMany, gene_orm_model_createmany_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_orm_model, insertIgnore, gene_orm_model_create_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_orm_model, updateOrCreate, gene_orm_model_updateorcreate_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_orm_model, toggle, gene_orm_model_toggle_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_orm_model, flip, gene_orm_model_toggle_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_orm_model, transaction, gene_orm_model_transaction_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_MALIAS(gene_orm_model, transact, transaction, gene_orm_model_transaction_arginfo, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
	PHP_ME(gene_orm_model, fill, gene_orm_model_fill_arginfo, ZEND_ACC_PUBLIC)
	PHP_ME(gene_orm_model, setExists, gene_orm_model_setexists_arginfo, ZEND_ACC_PUBLIC)
	PHP_ME(gene_orm_model, save, gene_orm_model_void_arginfo, ZEND_ACC_PUBLIC)
	PHP_ME(gene_orm_model, delete, gene_orm_model_void_arginfo, ZEND_ACC_PUBLIC)
	PHP_ME(gene_orm_model, toArray, gene_orm_model_void_arginfo, ZEND_ACC_PUBLIC)
	PHP_ME(gene_orm_model, __get, gene_orm_model_get_arginfo, ZEND_ACC_PUBLIC)
	PHP_ME(gene_orm_model, __set, gene_orm_model_set_arginfo, ZEND_ACC_PUBLIC)
	PHP_ME(gene_orm_model, __isset, gene_orm_model_get_arginfo, ZEND_ACC_PUBLIC)
	PHP_ME(gene_orm_model, __unset, gene_orm_model_get_arginfo, ZEND_ACC_PUBLIC)
	{NULL, NULL, NULL}
};

/*
 * {{{ GENE_MINIT_FUNCTION(orm)
 */
GENE_MINIT_FUNCTION(orm)
{
	zend_class_entry ce;

	gene_orm_query_register();

	GENE_INIT_CLASS_ENTRY(ce, "Gene_Orm_Model", "Gene\\Orm\\Model", gene_orm_model_methods);
	gene_orm_model_ce = zend_register_internal_class_ex(&ce, gene_model_ce);
#if PHP_VERSION_ID >= 80200
	gene_orm_model_ce->ce_flags |= ZEND_ACC_ALLOW_DYNAMIC_PROPERTIES;
#endif

	/* Static metadata defaults (overridden by PHP subclasses) */
	zend_declare_property_string(gene_orm_model_ce, ZEND_STRL(GENE_ORM_TABLE), "",
		ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
	zend_declare_property_string(gene_orm_model_ce, ZEND_STRL(GENE_ORM_PK), "id",
		ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
	zend_declare_property_null(gene_orm_model_ce, ZEND_STRL(GENE_ORM_FIELDS),
		ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
	zend_declare_property_bool(gene_orm_model_ce, ZEND_STRL(GENE_ORM_TIMESTAMPS), 0,
		ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
	zend_declare_property_string(gene_orm_model_ce, ZEND_STRL(GENE_ORM_CONNECTION), "db",
		ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
	/* [GENE_FEATURE:2026-08-18 3.2] Timestamp column/format config. Defaults
	 * reproduce the pre-3.2 hardcoded behaviour; null/'' disables a column. */
	zend_declare_property_string(gene_orm_model_ce, ZEND_STRL(GENE_ORM_CREATED_AT), "created_at",
		ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
	zend_declare_property_string(gene_orm_model_ce, ZEND_STRL(GENE_ORM_UPDATED_AT), "updated_at",
		ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
	zend_declare_property_string(gene_orm_model_ce, ZEND_STRL(GENE_ORM_TS_FORMAT), "datetime",
		ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
	zend_declare_property_null(gene_orm_model_ce, ZEND_STRL(GENE_ORM_VERSION_KEYS),
		ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
	/* [GENE_FIX:2026-09-23 R3] Upper bound on the non-pk updateBy prefetch
	 * (candidate rows are SELECTed before the UPDATE). Override on the
	 * subclass; exceeding it warns and skips invalidation. */
	zend_declare_property_long(gene_orm_model_ce, ZEND_STRL(GENE_ORM_VERSION_SCAN_LIMIT),
		1000, ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);
	/* false for UUID / natural-key models: fill() with a payload pk then
	 * stays a new row (same as fill($data, false)). */
	zend_declare_property_bool(gene_orm_model_ce, ZEND_STRL("incrementing"),
		1, ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);

	/* Instance state */
	zend_declare_property_null(gene_orm_model_ce, ZEND_STRL(GENE_ORM_ATTRS), ZEND_ACC_PROTECTED);
	zend_declare_property_bool(gene_orm_model_ce, ZEND_STRL(GENE_ORM_EXISTS), 0, ZEND_ACC_PROTECTED);

	return SUCCESS;
}
/* }}} */
