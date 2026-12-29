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
#include "zend_smart_str.h"

#include "../gene.h"
#include "../common/common.h"
#include "../cache/memory.h"
#include "../db/pdo.h"
#include "../db/mysql.h"
#include "../db/pool.h"
#include "../factory/factory.h"
#include "../tool/benchmark.h"
#include "../exception/exception.h"

zend_class_entry * gene_db_mysql_ce;

/* [GENE_PERF:2026-09-21 V3-3.2] Declared-property slot offsets, resolved once in
 * MINIT and indexed by gene_db_prop_id. */
static uint32_t gene_db_mysql_prop[GENE_DB_PROP_N];

/* [GENE_PERF:2026-04-26] Build a property’s SQL fragment via strpprintf (which
 * returns a zend_string* directly) and write it to the property with
 * zend_update_property_str (which only addrefs). Saves the extra strdup that
 * the previous spprintf + zend_update_property_string + efree pattern incurred
 * on every SQL builder call. */
#define GENE_DB_MYSQL_SET_PROP(KEY, ...) do { \
    zend_string *_gene_db_s_ = strpprintf(0, __VA_ARGS__); \
    gene_db_prop_set_str(gene_strip_obj(self), gene_db_mysql_prop[KEY], _gene_db_s_); \
    zend_string_release(_gene_db_s_); \
} while (0)

/* Benchmark variables removed from file scope to avoid coroutine data races.
 * They are now local to gene_mysql_pdo_execute and passed to mysqlSaveHistory. */

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_void_arginfo, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_construct, 0, 0, 1)
	ZEND_ARG_INFO(0, config)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_select, 0, 0, 1)
	ZEND_ARG_INFO(0, table)
    ZEND_ARG_INFO(0, fields)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_count, 0, 0, 1)
	ZEND_ARG_INFO(0, table)
    ZEND_ARG_INFO(0, fields)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_insert, 0, 0, 1)
	ZEND_ARG_INFO(0, table)
    ZEND_ARG_INFO(0, fields)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_upsert, 0, 0, 1)
	ZEND_ARG_INFO(0, table)
    ZEND_ARG_INFO(0, fields)
    ZEND_ARG_ARRAY_INFO(0, updateCols, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_batch_insert, 0, 0, 1)
	ZEND_ARG_INFO(0, table)
    ZEND_ARG_INFO(0, fields)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_update, 0, 0, 1)
	ZEND_ARG_INFO(0, table)
    ZEND_ARG_INFO(0, fields)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_delete, 0, 0, 1)
	ZEND_ARG_INFO(0, table)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_where, 0, 0, 1)
	ZEND_ARG_INFO(0, where)
	ZEND_ARG_INFO(0, fields)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_in, 0, 0, 1)
	ZEND_ARG_INFO(0, in)
	ZEND_ARG_INFO(0, fields)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_sql, 0, 0, 1)
	ZEND_ARG_INFO(0, sql)
	ZEND_ARG_INFO(0, fields)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_group, 0, 0, 1)
	ZEND_ARG_INFO(0, group)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_having, 0, 0, 1)
	ZEND_ARG_INFO(0, having)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_order_by, 0, 0, 1)
	ZEND_ARG_INFO(0, column)
	ZEND_ARG_INFO(0, direction)
	ZEND_ARG_INFO(0, allow)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_order, 0, 0, 1)
	ZEND_ARG_INFO(0, order)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_limit, 0, 0, 1)
	ZEND_ARG_INFO(0, limit)
	ZEND_ARG_INFO(0, offset)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_join, 0, 0, 2)
	ZEND_ARG_INFO(0, table)
	ZEND_ARG_INFO(0, on)
	ZEND_ARG_INFO(0, type)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_arithmetic_arginfo, 0, 0, 2)
	ZEND_ARG_INFO(0, table)
	ZEND_ARG_INFO(0, column)
	ZEND_ARG_INFO(0, amount)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_side_join, 0, 0, 2)
	ZEND_ARG_INFO(0, table)
	ZEND_ARG_INFO(0, on)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_union, 0, 0, 1)
	ZEND_ARG_INFO(0, query)
	ZEND_ARG_INFO(0, all)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_quote, 0, 0, 1)
	ZEND_ARG_INFO(0, str)
	ZEND_ARG_INFO(0, paramType)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_db_mysql_transaction, 0, 0, 1)
	ZEND_ARG_CALLABLE_INFO(0, fn, 0)
ZEND_END_ARG_INFO()

void mysql_reset_sql_params(zval *self)
{
	gene_db_prop_set_null(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_SQL]);
	gene_db_prop_set_null(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_JOIN]);
	gene_db_prop_set_null(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_WHERE]);
	gene_db_prop_set_null(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_GROUP]);
	gene_db_prop_set_null(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_HAVING]);
	gene_db_prop_set_null(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_UNION]);
	gene_db_prop_set_null(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_ORDER]);
	gene_db_prop_set_null(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_LIMIT]);
	/* [GENE_FEATURE:2026-08-18 3.4] M8: the LOCK fragment must be cleared with
	 * every other SQL part, or it leaks into the next statement built on this
	 * handle (same-request residue). */
	gene_db_prop_set_null(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_LOCK]);
    gene_db_prop_set_null(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_DATA]);
}

void mysqlSaveHistory(smart_str *sql, zval *param, uint64_t *start, uint64_t *end, zend_long *mem_start, zend_long *mem_end) {
	zval *history = gene_db_history_slot(gene_request_ctx(), ZEND_STRL("mysql"));
	zval params, z_row, z_sql, z_data, z_time, z_memory;
	char *char_t,*char_m;

	ZVAL_STRING(&z_sql, ZSTR_VAL(sql->s));

	jsonEncode(&z_data, param);

	getBenchTime(start, end, &char_t, 1);
	ZVAL_STRING(&z_time, char_t);
	efree(char_t);

    getBenchMemory(mem_start, mem_end, &char_m, 1);
	ZVAL_STRING(&z_memory, char_m);
	efree(char_m);

	array_init(&z_row);
	add_assoc_zval_ex(&z_row, ZEND_STRL("sql"), &z_sql);
	add_assoc_zval_ex(&z_row, ZEND_STRL("param"), &z_data);
	add_assoc_zval_ex(&z_row, ZEND_STRL("time"), &z_time);
	add_assoc_zval_ex(&z_row, ZEND_STRL("memory"), &z_memory);

	if (history && Z_TYPE_P(history) == IS_ARRAY) {
		/* [GENE_FIX:2026-09-12] history() exposes this array to userland via
		 * RETURN_ZVAL (refcount > 1 from then on). In-place del/add on the
		 * shared HashTable is a COW violation: it silently mutates the
		 * caller's snapshot on release builds and trips
		 * _zend_hash_index_add_or_update_i's refcount assertion on debug
		 * builds. Separate before mutating. */
		SEPARATE_ARRAY(history);
		if (zend_hash_num_elements(Z_ARRVAL_P(history)) >= GENE_DB_HISTORY_MAX) {
			zend_ulong _hk; zend_string *_sk;
			ZEND_HASH_FOREACH_KEY(Z_ARRVAL_P(history), _hk, _sk) {
				zend_hash_index_del(Z_ARRVAL_P(history), _hk);
				break;
			} ZEND_HASH_FOREACH_END();
		}
		add_next_index_zval(history, &z_row);
	} else {
    	array_init(&params);
    	add_next_index_zval(&params, &z_row);
    	ZVAL_COPY_VALUE(history, &params);
	}
}


bool mysqlInitPdo (zval * self, zval *config) {
	zval  *dsn = NULL, *user = NULL, *pass = NULL, *options = NULL;
	zval pdo_object, option;

	if (config == NULL) {
		config =  gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_CONFIG]);
	}

	/* Pool mode: in Swoole coroutine mode, if config has 'pool' key,
	 * borrow a PDO connection from the named pool instead of creating one. */
	if (gene_pool_get_pdo(gene_db_mysql_ce, self, config, ZEND_STRL(GENE_DB_MYSQL_POOL), ZEND_STRL(GENE_DB_MYSQL_PDO))) {
		return 0;
	}

	/* [GENE_FIX:2026-05-24] gene_lookup_class_str avoids the unsafe
	 * static zend_string* + zend_string_init_interned(...,1) pattern that
	 * dangles across requests under opcache.file_cache_only=1. PDO is an
	 * internal class registered at MINIT, so the EG(class_table) fast
	 * path inside gene_lookup_class_str is a single hash hit. */
	zend_class_entry *pdo_ptr = gene_lookup_class_str(ZEND_STRL("PDO"));

	if (!pdo_ptr) {
		php_error_docref(NULL, E_ERROR, "PDO extension is not loaded.");
		return -1;
	}
	object_init_ex(&pdo_object, pdo_ptr);

	/* [GENE_AUDIT:2026-07-13 M2] E_ERROR normally bailouts, but if intercepted
	 * (zend_try / custom error handler) execution would continue and deref NULL.
	 * Return explicitly. */
	if ((dsn = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("dsn"))) == NULL) {
		 php_error_docref(NULL, E_ERROR, "PDO need a valid dsn.");
		 zval_ptr_dtor(&pdo_object);
		 return -1;
	}
	if ((user = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("username"))) == NULL) {
		 php_error_docref(NULL, E_ERROR, "PDO need a valid username.");
		 zval_ptr_dtor(&pdo_object);
		 return -1;
	}
	if ((pass = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("password"))) == NULL) {
		 php_error_docref(NULL, E_ERROR, "PDO need a valid password.");
		 zval_ptr_dtor(&pdo_object);
		 return -1;
	}
	options = zend_hash_str_find(Z_ARRVAL_P(config), ZEND_STRL("options"));
    if (options == NULL || Z_TYPE_P(options) == IS_NULL) {
		array_init(&option);
    } else {
		ZVAL_DUP(&option, options);
    }
	
	add_index_long(&option, 3, 2);
	add_index_long(&option, 19, 2);
	/* Native prepares, same as Gene\Db\Pool; an explicit user option wins.
	 * PDO::ATTR_EMULATE_PREPARES index is 20. */
	if (!zend_hash_index_exists(Z_ARRVAL(option), 20)) {
		add_index_bool(&option, 20, 0);
	}
	if (Z_TYPE_P(dsn) == IS_STRING) {
		static zend_bool charset_warned = 0;
		zend_string *ldsn = zend_string_tolower(Z_STR_P(dsn));
		if (!charset_warned && !zend_memnstr(ZSTR_VAL(ldsn), "charset=", sizeof("charset=") - 1, ZSTR_VAL(ldsn) + ZSTR_LEN(ldsn))) {
			charset_warned = 1;
			gene_log_diag(E_WARNING, "Gene\\Db\\Mysql: dsn has no charset=, add charset=utf8mb4 to the dsn");
		}
		zend_string_release(ldsn);
	}
	/* In Swoole/coroutine mode, do NOT use PDO::ATTR_PERSISTENT.
	 * PHP persistent connections live in the process-global EG(persistent_list);
	 * when two coroutines create PDO with the same DSN + ATTR_PERSISTENT, PHP
	 * returns the SAME underlying TCP socket — Swoole then throws
	 * "Socket has already been bound to another coroutine".
	 * Each coroutine already gets its own Gene\Db\Mysql via per-coroutine di_regs,
	 * so each creates a private non-persistent connection that is fully isolated.
	 * NOTE: PDO::ATTR_PERSISTENT index is 12. */
	if (GENE_G(runtime_type) >= 2) {
		add_index_bool(&option, 12, 0);
	}
	gene_pdo_construct(&pdo_object, dsn, user, pass, &option);
	zval_ptr_dtor(&option);

	if (EG(exception)) {
		zval_ptr_dtor(&pdo_object);
		return -1;
	}
    gene_db_prop_set(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_PDO], &pdo_object);
    zval_ptr_dtor(&pdo_object);
	return 0;
}

static gene_db_link mysqlLink(zval *self)
{
	gene_db_link link = { gene_db_mysql_ce, self, ZEND_STRL(GENE_DB_MYSQL_POOL), ZEND_STRL(GENE_DB_MYSQL_PDO), mysqlInitPdo };
	return link;
}

static bool mysqlRecover(zval *self, bool in_tx)
{
	gene_db_link link = mysqlLink(self);
	return gene_db_recover(&link, in_tx, 0);
}

bool gene_mysql_pdo_execute (zval *self, zval *statement)
{
	gene_db_link link = mysqlLink(self);
	if (!gene_db_revive(&link)) { ZVAL_NULL(statement); return 0; }
	zval *pdo_object = NULL, *params = NULL, *pdo_sql = NULL, *pdo_join = NULL, *pdo_where = NULL, *pdo_group = NULL,*pdo_having = NULL, *pdo_union = NULL,*pdo_order = NULL, *pdo_limit = NULL, *pdo_lock = NULL;
	zval retval;
	smart_str sql = {0};
	uint64_t db_start = 0, db_end = 0;
	zend_long db_mysql_memory_start = 0, db_mysql_memory_end = 0;

	pdo_object = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_PDO]);
	pdo_sql = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_SQL]);
	pdo_join = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_JOIN]);
	pdo_where = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_WHERE]);
	pdo_group = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_GROUP]);
	pdo_having = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_HAVING]);
	pdo_union = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_UNION]);
	pdo_order = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_ORDER]);
	pdo_limit = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_LIMIT]);
	pdo_lock = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_LOCK]);

	/* [GENE_FEATURE:2026-08-06 F0-2] Assembly order: base SQL + JOIN + WHERE
	 * + GROUP + HAVING + UNION + ORDER + LIMIT. JOIN binds to the leading
	 * SELECT's FROM clause; UNION sits before ORDER/LIMIT so ordering and
	 * pagination apply to the union result. */
	if (Z_TYPE_P(pdo_sql) == IS_STRING) {
		smart_str_appends(&sql, Z_STRVAL_P(pdo_sql));
	}
	if (Z_TYPE_P(pdo_join) == IS_STRING) {
		smart_str_appends(&sql, Z_STRVAL_P(pdo_join));
	}
	if (Z_TYPE_P(pdo_where) == IS_STRING) {
		smart_str_appends(&sql, Z_STRVAL_P(pdo_where));
	}
	if (Z_TYPE_P(pdo_group) == IS_STRING) {
		smart_str_appends(&sql, Z_STRVAL_P(pdo_group));
	}
	if (Z_TYPE_P(pdo_having) == IS_STRING) {
		smart_str_appends(&sql, Z_STRVAL_P(pdo_having));
	}
	if (Z_TYPE_P(pdo_union) == IS_STRING) {
		smart_str_appends(&sql, Z_STRVAL_P(pdo_union));
	}
	if (Z_TYPE_P(pdo_order) == IS_STRING) {
		smart_str_appends(&sql, Z_STRVAL_P(pdo_order));
	}
	if (Z_TYPE_P(pdo_limit) == IS_STRING) {
		smart_str_appends(&sql, Z_STRVAL_P(pdo_limit));
	}
	/* [GENE_FEATURE:2026-08-18 3.4] LOCK fragment goes last (FOR UPDATE etc.
	 * are statement suffixes in mysql/pgsql). */
	if (Z_TYPE_P(pdo_lock) == IS_STRING) {
		smart_str_appends(&sql, Z_STRVAL_P(pdo_lock));
	}
	smart_str_0(&sql);
	if (!GENE_G(run_environment)) {
		markStart(&db_start, &db_mysql_memory_start);
	}

	if (!sql.s) { ZVAL_NULL(statement); zend_value_error("Expected a SQL statement"); return 0; }
	/* Taken before the statement runs: a dead link may report any state. */
	bool in_tx = gene_db_in_tx(pdo_object);
	if (EG(exception)) { ZVAL_NULL(statement); smart_str_free(&sql); return 0; }
	params = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_DATA]);
	ZVAL_NULL(&retval);
	gene_pdo_prepare(pdo_object, ZSTR_VAL(sql.s), statement);
	if (!EG(exception) && Z_TYPE_P(statement) == IS_OBJECT) {
		gene_pdo_statement_execute(statement, params, &retval);
	}
	/* Native prepares surface an idle disconnect in prepare(), so both steps
	 * share this path. Writes keep the original exception and are never
	 * replayed; the handle is reconnected for the next statement. */
	if (EG(exception) && mysqlRecover(self, in_tx) && gene_db_retry_read(ZSTR_VAL(sql.s))) {
		gene_discard_current_exception();
		zval_ptr_dtor(statement);
		zval_ptr_dtor(&retval);
		ZVAL_NULL(&retval);
		pdo_object = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_PDO]);
		gene_pdo_prepare(pdo_object, ZSTR_VAL(sql.s), statement);
		if (!EG(exception) && Z_TYPE_P(statement) == IS_OBJECT) {
			gene_pdo_statement_execute(statement, params, &retval);
		}
		if (EG(exception)) mysqlRecover(self, 0);
	}
	if (Z_TYPE_P(statement) == IS_OBJECT && !GENE_G(run_environment)) {
			markEnd(&db_end, &db_mysql_memory_end);
			mysqlSaveHistory(&sql, params, &db_start, &db_end, &db_mysql_memory_start, &db_mysql_memory_end);
	}
	smart_str_free(&sql);
	if (EG(exception) || Z_TYPE_P(statement) == IS_UNDEF) {
		/* Callers only release the statement on success. */
		zval_ptr_dtor(statement);
		ZVAL_NULL(statement);
	}
	bool success = Z_TYPE(retval) == IS_TRUE;
	zval_ptr_dtor(&retval);
	return success;
}


void mysql_init_where(zval *self, smart_str *where_str) {
	zval *pdo_where = NULL;
	pdo_where = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_WHERE]);
	if (pdo_where) {
		if (Z_TYPE_P(pdo_where) == IS_STRING) {
			smart_str_appends(where_str, Z_STRVAL_P(pdo_where));
		} else {
			smart_str_appends(where_str, "");
		}
	}
}

/*
 * {{{ gene_db
 */
PHP_METHOD(gene_db_mysql, __construct)
{
	zval *config = NULL, *self = getThis();
    if (zend_parse_parameters(ZEND_NUM_ARGS(),"z", &config) == FAILURE)
    {
        return;
    }

    {
    	gene_request_context *ctx = gene_request_ctx();
    	gene_db_history_reset(ctx, ZEND_STRL("mysql"));
    }

    if (config) {
    	gene_db_prop_set(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_CONFIG], config);
    	mysqlInitPdo (self, config);
    }
    RETURN_ZVAL(self, 1, 0);
}
/* }}} */


/*
 * {{{ public gene_db::getPdo()
 */
PHP_METHOD(gene_db_mysql, getPdo)
{
	zval *self = getThis();
	zval *pdo_object = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_PDO]);
	RETURN_ZVAL(pdo_object, 1, 0);
}
/* }}} */


/*
 * {{{ public gene_model::select($key)
 */
PHP_METHOD(gene_db_mysql, select)
{
	zval *self = getThis(),*fields = NULL;
	char *table = NULL, *select = NULL;
	size_t table_len; // @suppress("Type cannot be resolved")
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "s|z", &table, &table_len, &fields) == FAILURE) {
		return;
	}
	mysql_reset_sql_params (self);
    if (fields) {
    	switch(Z_TYPE_P(fields)) {
    	case IS_ARRAY:
    		array_to_string(fields, &select, '`', '`');
    		{
    			char *qt = gene_quote_table(table, '`', '`');
    			GENE_DB_MYSQL_SET_PROP(GENE_DB_PROP_SQL, "SELECT %s FROM %s", select, qt);
    			efree(qt);
    		}
            efree(select);
    		break;
    	case IS_STRING:
    		{
    			char *qt = gene_quote_table(table, '`', '`');
    			char *qf = gene_quote_columns(Z_STRVAL_P(fields), '`', '`');
    			GENE_DB_MYSQL_SET_PROP(GENE_DB_PROP_SQL, "SELECT %s FROM %s", qf, qt);
    			efree(qf);
    			efree(qt);
    		}
    		break;
    	default:
    		php_error_docref(NULL, E_ERROR, "Parameter can only be array or string.");
    		break;
    	}

    } else {
    	char *qt = gene_quote_table(table, '`', '`');
    	GENE_DB_MYSQL_SET_PROP(GENE_DB_PROP_SQL, "SELECT * FROM %s", qt);
    	efree(qt);
    }
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_model::count($key)
 */
PHP_METHOD(gene_db_mysql, count)
{
	zval *self = getThis();
	zend_string *table = NULL,*fields = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "S|S", &table, &fields) == FAILURE) {
		return;
	}
	mysql_reset_sql_params(self);
    {
    	char *qt = gene_quote_table(ZSTR_VAL(table), '`', '`');
    	if (fields) {
    		char *qf = gene_quote_columns(ZSTR_VAL(fields), '`', '`');
    		GENE_DB_MYSQL_SET_PROP(GENE_DB_PROP_SQL, "SELECT count(%s) AS count FROM %s", qf, qt);
    		efree(qf);
    	} else {
    		GENE_DB_MYSQL_SET_PROP(GENE_DB_PROP_SQL, "SELECT count(1) AS count FROM %s", qt);
    	}
    	efree(qt);
    }
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/* Shared INSERT builder. verb selects plain INSERT / INSERT IGNORE. */
static void gene_db_mysql_do_insert(zval *self, char *table, zval *fields, zend_bool ignore)
{
	smart_str field_str = {0} , value_str = {0};
	zval field_value;
	mysql_reset_sql_params(self);
	ZVAL_NULL(&field_value);
	smart_str_appends(&field_str, "");
	smart_str_appends(&value_str, "");
    if (fields && Z_TYPE_P(fields) == IS_ARRAY) {
    	gene_insert_field_value (fields, &field_str, &value_str, &field_value, '`', '`');
    	gene_db_prop_set(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_DATA], &field_value);
    	zval_ptr_dtor(&field_value);
    } else {
    	php_error_docref(NULL, E_ERROR, "Data Parameter can only be array.");
    }
	smart_str_0(&field_str);
	smart_str_0(&value_str);
    {
    	char *qt = gene_quote_table(table, '`', '`');
    	if (ignore) {
    		GENE_DB_MYSQL_SET_PROP(GENE_DB_PROP_SQL, "INSERT IGNORE INTO %s(%s) VALUES(%s)", qt, field_str.s->val, value_str.s->val);
    	} else {
    		GENE_DB_MYSQL_SET_PROP(GENE_DB_PROP_SQL, "INSERT INTO %s(%s) VALUES(%s)", qt, field_str.s->val, value_str.s->val);
    	}
    	efree(qt);
    }
    smart_str_free(&field_str);
    smart_str_free(&value_str);
}

/*
 * {{{ public gene_db::insert($key)
 */
PHP_METHOD(gene_db_mysql, insert)
{
	zval *self = getThis(),*fields = NULL;
	char *table = NULL;
	size_t table_len;// @suppress("Type cannot be resolved")
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "s|z", &table, &table_len, &fields) == FAILURE) {
		return;
	}
	gene_db_mysql_do_insert(self, table, fields, 0);
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_db_mysql::insertIgnore($table, $fields)
 * [GENE_FEATURE:2026-08-18 3.3] Idempotent write (INSERT IGNORE) for
 * task-log / idempotency-key style tables. Lazy like insert(): execute via
 * lastId()/affectedRows(). */
PHP_METHOD(gene_db_mysql, insertIgnore)
{
	zval *self = getThis(),*fields = NULL;
	char *table = NULL;
	size_t table_len;// @suppress("Type cannot be resolved")
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "s|z", &table, &table_len, &fields) == FAILURE) {
		return;
	}
	gene_db_mysql_do_insert(self, table, fields, 1);
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_db_mysql::upsert($table, $fields, array $updateCols)
 * [GENE_FEATURE:2026-08-18 3.3] INSERT ... ON DUPLICATE KEY UPDATE
 * `c`=VALUES(`c`). MySQL-only; other drivers throw. Lazy like insert(). */
PHP_METHOD(gene_db_mysql, upsert)
{
	zval *self = getThis(),*fields = NULL, *update_cols = NULL, *col = NULL;
	char *table = NULL;
	size_t table_len;// @suppress("Type cannot be resolved")
	smart_str field_str = {0} , value_str = {0}, upd_str = {0};
	zval field_value;
	bool pre = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "s|za", &table, &table_len, &fields, &update_cols) == FAILURE) {
		return;
	}
	if (!update_cols || zend_hash_num_elements(Z_ARRVAL_P(update_cols)) == 0) {
		zend_throw_exception_ex(NULL, 0,
			"Gene\\Db\\Mysql::upsert() requires a non-empty updateCols array");
		return;
	}
	mysql_reset_sql_params(self);
	ZVAL_NULL(&field_value);
	smart_str_appends(&field_str, "");
	smart_str_appends(&value_str, "");
    if (fields && Z_TYPE_P(fields) == IS_ARRAY) {
    	gene_insert_field_value (fields, &field_str, &value_str, &field_value, '`', '`');
    	gene_db_prop_set(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_DATA], &field_value);
    	zval_ptr_dtor(&field_value);
    } else {
    	php_error_docref(NULL, E_ERROR, "Data Parameter can only be array.");
    }
    ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(update_cols), col) {
    	if (Z_TYPE_P(col) != IS_STRING || Z_STRLEN_P(col) == 0) {
    		smart_str_free(&field_str);
    		smart_str_free(&value_str);
    		smart_str_free(&upd_str);
    		zend_throw_exception_ex(NULL, 0,
    			"Gene\\Db\\Mysql::upsert() updateCols entries must be column names");
    		return;
    	}
    	if (pre) {
    		smart_str_appends(&upd_str, ",");
    	} else {
    		pre = 1;
    	}
    	gene_quote_identifier(&upd_str, Z_STRVAL_P(col), Z_STRLEN_P(col), '`', '`');
    	smart_str_appends(&upd_str, "=VALUES(");
    	gene_quote_identifier(&upd_str, Z_STRVAL_P(col), Z_STRLEN_P(col), '`', '`');
    	smart_str_appends(&upd_str, ")");
    } ZEND_HASH_FOREACH_END();
	smart_str_0(&field_str);
	smart_str_0(&value_str);
	smart_str_0(&upd_str);
    {
    	char *qt = gene_quote_table(table, '`', '`');
    	GENE_DB_MYSQL_SET_PROP(GENE_DB_PROP_SQL, "INSERT INTO %s(%s) VALUES(%s) ON DUPLICATE KEY UPDATE %s",
    		qt, field_str.s->val, value_str.s->val, upd_str.s->val);
    	efree(qt);
    }
    smart_str_free(&field_str);
    smart_str_free(&value_str);
    smart_str_free(&upd_str);
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_db::batchInsert($key)
 */
PHP_METHOD(gene_db_mysql, batchInsert)
{
	zval *first = NULL;
	zval *self = getThis(),*fields = NULL, *row = NULL;
	char *table = NULL;
	size_t table_len;// @suppress("Type cannot be resolved")
	smart_str field_str = {0} , value_str = {0};
	zval field_value;
	bool pre = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "s|z", &table, &table_len, &fields) == FAILURE) {
		return;
	}
	if (!gene_db_batch_valid(fields, &first)) {
        zend_value_error("batchInsert requires nonempty rows with matching keys");
        return;
    }
    mysql_reset_sql_params(self);
	ZVAL_NULL(&field_value);
	smart_str_appends(&field_str, "");
	smart_str_appends(&value_str, "");
    if (fields && Z_TYPE_P(fields) == IS_ARRAY) {
    	ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(fields), row) {
        	if (pre) {
        		smart_str_appends(&value_str, ",");
                gene_insert_field_value_batch_other (first, row, &value_str, &field_value);
        	} else {
        		gene_insert_field_value_batch (row, &field_str, &value_str, &field_value, '`', '`');
        		pre = 1;
        	}
        } ZEND_HASH_FOREACH_END();
    	gene_db_prop_set(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_DATA], &field_value);
    	zval_ptr_dtor(&field_value);
    } else {
    	php_error_docref(NULL, E_ERROR, "Data Parameter can only be array.");
    }
	smart_str_0(&field_str);
	smart_str_0(&value_str);
    {
    	char *qt = gene_quote_table(table, '`', '`');
    	GENE_DB_MYSQL_SET_PROP(GENE_DB_PROP_SQL, "INSERT INTO %s(%s) VALUES %s", qt, field_str.s->val, value_str.s->val);
    	efree(qt);
    }
    smart_str_free(&field_str);
    smart_str_free(&value_str);
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_db::update($key)
 */
PHP_METHOD(gene_db_mysql, update)
{
	zval *self = getThis(),*fields = NULL;
	char *table = NULL;
	size_t table_len; // @suppress("Type cannot be resolved")
	smart_str field_str = {0};
	zval field_value;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "s|z", &table, &table_len, &fields) == FAILURE) {
		return;
	}
	mysql_reset_sql_params(self);
	ZVAL_NULL(&field_value);
	smart_str_appends(&field_str, "");
    if (fields && Z_TYPE_P(fields) == IS_ARRAY) {
    	gene_update_field_value (fields, &field_str, &field_value, '`', '`');
    	gene_db_prop_set(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_DATA], &field_value);
    	zval_ptr_dtor(&field_value);
    } else {
    	php_error_docref(NULL, E_ERROR, "Data Parameter can only be array.");
    }
	smart_str_0(&field_str);
    {
    	char *qt = gene_quote_table(table, '`', '`');
    	GENE_DB_MYSQL_SET_PROP(GENE_DB_PROP_SQL, "UPDATE %s SET %s", qt, field_str.s->val);
    	efree(qt);
    }
    smart_str_free(&field_str);
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */


/*
 * {{{ public gene_db::delete($key)
 */
PHP_METHOD(gene_db_mysql, delete)
{
	zval *self = getThis();
	char *table = NULL;
	size_t table_len; // @suppress("Type cannot be resolved")
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "s", &table, &table_len) == FAILURE) {
		return;
	}
	mysql_reset_sql_params(self);
    {
    	char *qt = gene_quote_table(table, '`', '`');
    	GENE_DB_MYSQL_SET_PROP(GENE_DB_PROP_SQL, "DELETE FROM %s", qt);
    	efree(qt);
    }
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_db::where($key)
 */
PHP_METHOD(gene_db_mysql, where)
{
	zval *self = getThis(), *where = NULL, *fields = NULL, *data = NULL, *value = NULL;
	zval params;
	smart_str where_str = {0};

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z|z", &where, &fields) == FAILURE) {
		return;
	}

	mysql_init_where(self, &where_str);

	switch(Z_TYPE_P(where)) {
	case IS_ARRAY:
        data = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_DATA]);
        if (Z_TYPE_P(data) == IS_ARRAY) {
            makeWhere('`', '`', &where_str, where, data);
        } else {
            array_init_size(&params, Z_TYPE_P(where) == IS_ARRAY ? zend_hash_num_elements(Z_ARRVAL_P(where)) : 0);
            makeWhere('`', '`', &where_str, where, &params);
            gene_db_prop_set(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_DATA], &params);
            zval_ptr_dtor(&params);
        }
		break;
	case IS_STRING:
		if (Z_STRLEN_P(where)) {
			if (ZSTR_LEN(where_str.s) == 0) {
				smart_str_appends(&where_str, " WHERE ");
			}
			smart_str_appends(&where_str, Z_STRVAL_P(where));
		}
	    if (fields) {
	    	data = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_DATA]);
	    	switch(Z_TYPE_P(fields)) {
	    	case IS_ARRAY:
	    		if (Z_TYPE_P(data) == IS_ARRAY) {
	    			ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(fields), value) {
	    				add_next_index_zval(data, value);
	    				Z_TRY_ADDREF_P(value);
	    			} ZEND_HASH_FOREACH_END();
	    		} else {
	    			gene_memory_zval_local(&params, fields);
	    			gene_db_prop_set(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_DATA], &params);
	    			zval_ptr_dtor(&params);
	    		}
	    		break;
	    	case IS_STRING:
	    	case IS_LONG:
	    	case IS_DOUBLE:
	    	case IS_FALSE:
	    	case IS_TRUE:
	    	case IS_NULL:
	    		if (Z_TYPE_P(data) == IS_ARRAY) {
	    			add_next_index_zval(data, fields);
	    			Z_TRY_ADDREF_P(fields);
	    		} else {
	            	array_init(&params);
	            	add_next_index_zval(&params, fields);
	            	Z_TRY_ADDREF_P(fields);
	            	gene_db_prop_set(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_DATA], &params);
	            	zval_ptr_dtor(&params);
	    		}
	    		break;
	    	default:
	    		php_error_docref(NULL, E_ERROR, "Parameter error.");
	    		break;
	    	}
	    }
		break;
	default:
		php_error_docref(NULL, E_ERROR, "Parameter error.");
		break;
	}

    smart_str_0(&where_str);
    /* [GENE_PERF:2026-04-26] Pass smart_str's underlying zend_string directly
     * to zend_update_property_str (addref only). Avoids the strdup that
     * zend_update_property_string would do on ZSTR_VAL(where_str.s). */
    gene_db_prop_set_str(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_WHERE], where_str.s);
    smart_str_free(&where_str);
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_db::in($key)
 */
PHP_METHOD(gene_db_mysql, in)
{
    zval *self = getThis(), *fields = NULL, *data, params;
    char *in;
    size_t in_len;
    smart_str where_str = {0};
    if (zend_parse_parameters(ZEND_NUM_ARGS(), "s|z", &in, &in_len, &fields) == FAILURE) return;
    mysql_init_where(self, &where_str);
    data = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_DATA]);
    if (Z_TYPE_P(data) == IS_ARRAY) { ZVAL_COPY(&params, data); SEPARATE_ARRAY(&params); }
    else { array_init(&params); }
    if (!gene_db_in_fragment(&where_str, in, in_len, fields, &params)) {
        smart_str_free(&where_str);
        zval_ptr_dtor(&params);
        return;
    }
    gene_db_prop_set(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_DATA], &params);
    zval_ptr_dtor(&params);
    smart_str_0(&where_str);
    gene_db_prop_set_str(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_WHERE], where_str.s);
    smart_str_free(&where_str);
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_db::sql($key)
 */
PHP_METHOD(gene_db_mysql, sql)
{
	zval *self = getThis(), *fields = NULL, *data = NULL, *value = NULL;
	char *sql = NULL;
	size_t sql_len;// @suppress("Type cannot be resolved")
	zval params;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "s|z", &sql, &sql_len, &fields) == FAILURE) {
		return;
	}
	gene_db_sql_literal_check(sql, sql_len, fields);
	mysql_reset_sql_params(self);
    if (sql_len) {
        gene_db_prop_set_stringl(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_SQL], sql, sql_len);
    }
    if (fields) {
    	data = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_DATA]);
    	switch(Z_TYPE_P(fields)) {
    	case IS_ARRAY:
    		if (Z_TYPE_P(data) == IS_ARRAY) {
    			ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(fields), value) {
    				add_next_index_zval(data, value);
    				Z_TRY_ADDREF_P(value);
    			} ZEND_HASH_FOREACH_END();
    		} else {
    			gene_memory_zval_local(&params, fields);
    			gene_db_prop_set(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_DATA], &params);
    			zval_ptr_dtor(&params);
    		}
    		break;
    	case IS_STRING:
    	case IS_LONG:
    	case IS_DOUBLE:
    	case IS_FALSE:
    	case IS_TRUE:
    	case IS_NULL:
    		if (Z_TYPE_P(data) == IS_ARRAY) {
    			add_next_index_zval(data, fields);
    			Z_TRY_ADDREF_P(fields);
    		} else {
            	array_init(&params);
            	add_next_index_zval(&params, fields);
            	Z_TRY_ADDREF_P(fields);
            	gene_db_prop_set(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_DATA], &params);
            	zval_ptr_dtor(&params);
    		}
    		break;
    	default:
    		php_error_docref(NULL, E_ERROR, "Parameter error.");
    		break;
    	}
    }
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */


/*
 * {{{ public gene_db::execute()
 */
PHP_METHOD(gene_db_mysql, execute)
{
	zval *self = getThis();
	zval statement;
	gene_mysql_pdo_execute(self, &statement);
	RETURN_ZVAL(&statement, 1, 1);
}
/* }}} */

/* [GENE_FEATURE:2026-08-06 F0-2] JOIN type whitelist — anything outside this
 * set is rejected instead of interpolated into the SQL. */
static zend_bool gene_db_mysql_join_type(const char *type, size_t type_len, char *out, size_t out_size) {
	static const char *allowed[] = {
		"INNER", "LEFT", "RIGHT", "CROSS", "FULL",
		"LEFT OUTER", "RIGHT OUTER", "FULL OUTER"
	};
	size_t i, j;
	if (type_len == 0 || type_len >= out_size) {
		return 0;
	}
	for (i = 0; i < type_len; i++) {
		unsigned char c = (unsigned char)type[i];
		out[i] = (c >= 'a' && c <= 'z') ? (char)(c & ~0x20) : (char)c;
	}
	out[type_len] = '\0';
	for (j = 0; j < sizeof(allowed) / sizeof(allowed[0]); j++) {
		if (strcmp(out, allowed[j]) == 0) {
			return 1;
		}
	}
	return 0;
}

/* [GENE_FEATURE:2026-08-06 F0-2] Build the ON clause from a structured
 * assoc array (leftColumn => rightColumn); both sides go through the
 * identifier quoting path. Raw strings are deliberately NOT accepted — a
 * free-form ON string would open a new injection surface around the
 * "?" placeholder binding used for data values. */
static zend_bool gene_db_mysql_build_on(zval *on, smart_str *out) {
	zend_string *k;
	zval *v;
	int first = 1;
	if (!on || Z_TYPE_P(on) != IS_ARRAY || zend_hash_num_elements(Z_ARRVAL_P(on)) == 0) {
		return 0;
	}
	ZEND_HASH_FOREACH_STR_KEY_VAL(Z_ARRVAL_P(on), k, v) {
		char *lk, *rv;
		if (!k || Z_TYPE_P(v) != IS_STRING || Z_STRLEN_P(v) == 0) {
			return 0;
		}
		lk = gene_quote_columns(ZSTR_VAL(k), '`', '`');
		rv = gene_quote_columns(Z_STRVAL_P(v), '`', '`');
		if (!first) {
			smart_str_appends(out, " AND ");
		}
		smart_str_appends(out, lk);
		smart_str_appends(out, " = ");
		smart_str_appends(out, rv);
		efree(lk);
		efree(rv);
		first = 0;
	} ZEND_HASH_FOREACH_END();
	return !first;
}

/* Append a fragment to an accumulating SQL-part property. */
static void gene_db_mysql_append_prop(zval *self, const char *prop, size_t prop_len, smart_str *frag) {
	zval *cur = zend_read_property(gene_db_mysql_ce, gene_strip_obj(self), prop, prop_len, 1, NULL);
	smart_str out = {0};
	if (cur && Z_TYPE_P(cur) == IS_STRING && Z_STRLEN_P(cur)) {
		smart_str_appends(&out, Z_STRVAL_P(cur));
	}
	if (frag->s) {
		smart_str_appendl(&out, ZSTR_VAL(frag->s), ZSTR_LEN(frag->s));
	}
	smart_str_0(&out);
	zend_update_property_str(gene_db_mysql_ce, gene_strip_obj(self), prop, prop_len, out.s);
	zend_string_release(out.s);
}

static void gene_db_mysql_do_join(zval *self, zend_string *table, zval *on, const char *type) {
	smart_str frag = {0}, on_str = {0};
	char tbuf[16];
	const char *ttype = "INNER";
	size_t tlen = 5;
	if (type && type[0]) {
		if (!gene_db_mysql_join_type(type, strlen(type), tbuf, sizeof(tbuf))) {
			php_error_docref(NULL, E_WARNING, "Invalid JOIN type: %s", type);
			smart_str_free(&on_str);
			smart_str_free(&frag);
			return;
		}
		ttype = tbuf;
		tlen = strlen(tbuf);
	}
	if (!gene_db_mysql_build_on(on, &on_str)) {
		php_error_docref(NULL, E_WARNING,
			"JOIN ON must be a non-empty assoc array of leftColumn => rightColumn");
		smart_str_free(&on_str);
		smart_str_free(&frag);
		return;
	}
	{
		char *qt = gene_quote_table(ZSTR_VAL(table), '`', '`');
		smart_str_appendc(&frag, ' ');
		smart_str_appendl(&frag, ttype, tlen);
		smart_str_appends(&frag, " JOIN ");
		smart_str_appends(&frag, qt);
		smart_str_appends(&frag, " ON ");
		smart_str_appendl(&frag, ZSTR_VAL(on_str.s), ZSTR_LEN(on_str.s));
		smart_str_0(&frag);
		gene_db_mysql_append_prop(self, ZEND_STRL(GENE_DB_MYSQL_JOIN), &frag);
		efree(qt);
	}
	smart_str_free(&on_str);
	smart_str_free(&frag);
}

/*
 * {{{ public gene_db_mysql::reset()
 * [GENE_FEATURE:2026-08-06] Public entry to mysql_reset_sql_params() so one
 * instance can be reused to build multiple statements. */
PHP_METHOD(gene_db_mysql, reset)
{
	zval *self = getThis();
	mysql_reset_sql_params(self);
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_db_mysql::join(string $table, array $on, string $type = 'INNER')
 */
PHP_METHOD(gene_db_mysql, join)
{
	zval *self = getThis(), *on = NULL;
	zend_string *table = NULL, *type = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "Sz|S", &table, &on, &type) == FAILURE) {
		return;
	}
	gene_db_mysql_do_join(self, table, on, (type && ZSTR_LEN(type)) ? ZSTR_VAL(type) : NULL);
	RETURN_ZVAL(self, 1, 0);
}

PHP_METHOD(gene_db_mysql, joinOn)
{
	zval *self = getThis(), *predicates = NULL;
	zend_string *table = NULL, *type = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "Sa|S", &table, &predicates, &type) == FAILURE) return;
	if (gene_db_build_join_on(self, gene_db_mysql_ce, ZEND_STRL(GENE_DB_MYSQL_JOIN), ZEND_STRL(GENE_DB_MYSQL_DATA), table, predicates, type, '`', '`') != SUCCESS) RETURN_NULL();
	RETURN_ZVAL(self, 1, 0);
}

static void gene_db_mysql_arithmetic(INTERNAL_FUNCTION_PARAMETERS, zend_bool increment)
{
	zval *self = getThis(), *amount = NULL;
	zend_string *table = NULL, *column = NULL;
	double value;
	zend_bool is_long;
	zend_long long_value = 1;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "SS|z", &table, &column, &amount) == FAILURE) return;
	if (amount && Z_TYPE_P(amount) != IS_LONG && Z_TYPE_P(amount) != IS_DOUBLE) { zend_throw_exception_ex(NULL, 0, "increment()/decrement() amount must be int or float"); RETURN_NULL(); }
	is_long = !amount || Z_TYPE_P(amount) == IS_LONG;
	if (amount && is_long) long_value = Z_LVAL_P(amount);
	value = is_long ? (double) long_value : Z_DVAL_P(amount);
	mysql_reset_sql_params(self);
	if (gene_db_build_arithmetic(self, gene_db_mysql_ce, ZEND_STRL(GENE_DB_MYSQL_SQL), ZEND_STRL(GENE_DB_MYSQL_DATA), table, column, value, is_long, long_value, increment, '`', '`') != SUCCESS) RETURN_NULL();
	RETURN_ZVAL(self, 1, 0);
}

PHP_METHOD(gene_db_mysql, increment) { gene_db_mysql_arithmetic(INTERNAL_FUNCTION_PARAM_PASSTHRU, 1); }
PHP_METHOD(gene_db_mysql, decrement) { gene_db_mysql_arithmetic(INTERNAL_FUNCTION_PARAM_PASSTHRU, 0); }
/* }}} */

/*
 * {{{ public gene_db_mysql::leftJoin(string $table, array $on)
 */
PHP_METHOD(gene_db_mysql, leftJoin)
{
	zval *self = getThis(), *on = NULL;
	zend_string *table = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "Sz", &table, &on) == FAILURE) {
		return;
	}
	gene_db_mysql_do_join(self, table, on, "LEFT");
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_db_mysql::rightJoin(string $table, array $on)
 */
PHP_METHOD(gene_db_mysql, rightJoin)
{
	zval *self = getThis(), *on = NULL;
	zend_string *table = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "Sz", &table, &on) == FAILURE) {
		return;
	}
	gene_db_mysql_do_join(self, table, on, "RIGHT");
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_db_mysql::union(string|object $query, bool $all = false)
 * [GENE_FEATURE:2026-08-06 F0-2] A string is treated as developer-written
 * SQL (same trust level as sql()); a Gene\Db\Mysql object is assembled from
 * its parts, wrapped in parentheses, and its bound params are merged into
 * this query's data array so "?" placeholders stay aligned. */
PHP_METHOD(gene_db_mysql, union)
{
	zval *self = getThis(), *query = NULL;
	zend_bool all = 0;
	smart_str frag = {0};
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z|b", &query, &all) == FAILURE) {
		return;
	}
	smart_str_appends(&frag, all ? " UNION ALL " : " UNION ");
	switch (Z_TYPE_P(query)) {
	case IS_STRING:
		if (Z_STRLEN_P(query)) {
			smart_str_appendl(&frag, Z_STRVAL_P(query), Z_STRLEN_P(query));
		}
		break;
	case IS_OBJECT:
		if (!instanceof_function(Z_OBJCE_P(query), gene_db_mysql_ce)) {
			php_error_docref(NULL, E_WARNING, "union() expects a SQL string or a Gene\\Db\\Mysql builder");
			smart_str_free(&frag);
			return;
		}
		{
			zval *sub_sql = gene_db_prop_get(gene_strip_obj(query), gene_db_mysql_prop[GENE_DB_PROP_SQL]);
			zval *sub_join = gene_db_prop_get(gene_strip_obj(query), gene_db_mysql_prop[GENE_DB_PROP_JOIN]);
			zval *sub_where = gene_db_prop_get(gene_strip_obj(query), gene_db_mysql_prop[GENE_DB_PROP_WHERE]);
			zval *sub_group = gene_db_prop_get(gene_strip_obj(query), gene_db_mysql_prop[GENE_DB_PROP_GROUP]);
			zval *sub_having = gene_db_prop_get(gene_strip_obj(query), gene_db_mysql_prop[GENE_DB_PROP_HAVING]);
			zval *sub_order = gene_db_prop_get(gene_strip_obj(query), gene_db_mysql_prop[GENE_DB_PROP_ORDER]);
			zval *sub_limit = gene_db_prop_get(gene_strip_obj(query), gene_db_mysql_prop[GENE_DB_PROP_LIMIT]);
			zval *sub_data = gene_db_prop_get(gene_strip_obj(query), gene_db_mysql_prop[GENE_DB_PROP_DATA]);
			smart_str_appendc(&frag, '(');
			if (sub_sql && Z_TYPE_P(sub_sql) == IS_STRING) smart_str_appends(&frag, Z_STRVAL_P(sub_sql));
			if (sub_join && Z_TYPE_P(sub_join) == IS_STRING) smart_str_appends(&frag, Z_STRVAL_P(sub_join));
			if (sub_where && Z_TYPE_P(sub_where) == IS_STRING) smart_str_appends(&frag, Z_STRVAL_P(sub_where));
			if (sub_group && Z_TYPE_P(sub_group) == IS_STRING) smart_str_appends(&frag, Z_STRVAL_P(sub_group));
			if (sub_having && Z_TYPE_P(sub_having) == IS_STRING) smart_str_appends(&frag, Z_STRVAL_P(sub_having));
			if (sub_order && Z_TYPE_P(sub_order) == IS_STRING) smart_str_appends(&frag, Z_STRVAL_P(sub_order));
			if (sub_limit && Z_TYPE_P(sub_limit) == IS_STRING) smart_str_appends(&frag, Z_STRVAL_P(sub_limit));
			smart_str_appendc(&frag, ')');
			if (sub_data && Z_TYPE_P(sub_data) == IS_ARRAY && zend_hash_num_elements(Z_ARRVAL_P(sub_data)) > 0) {
				zval *data = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_DATA]);
				zval *value;
				if (Z_TYPE_P(data) == IS_ARRAY) {
					/* [GENE_FIX:2026-08-07] Separate before mutating: the data
					 * array may be shared (refcount>1) with userland, and
					 * add_next_index_zval takes ownership before we addref —
					 * addref first so a failed insert cannot leave a dangling ref. */
					SEPARATE_ARRAY(data);
					ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(sub_data), value) {
						Z_TRY_ADDREF_P(value);
						add_next_index_zval(data, value);
					} ZEND_HASH_FOREACH_END();
				} else {
					zval params;
					gene_memory_zval_local(&params, sub_data);
					gene_db_prop_set(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_DATA], &params);
					zval_ptr_dtor(&params);
				}
			}
		}
		break;
	default:
		php_error_docref(NULL, E_WARNING, "union() expects a SQL string or a Gene\\Db\\Mysql builder");
		smart_str_free(&frag);
		return;
	}
	smart_str_0(&frag);
	gene_db_mysql_append_prop(self, ZEND_STRL(GENE_DB_MYSQL_UNION), &frag);
	smart_str_free(&frag);
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_db::group()
 */
PHP_METHOD(gene_db_mysql, group)
{
	zval *self = getThis();
	char *group = NULL;
	size_t group_len = 0;// @suppress("Type cannot be resolved")
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "s", &group, &group_len) == FAILURE) {
		return;
	}
	if (group_len) {
		GENE_DB_MYSQL_SET_PROP(GENE_DB_PROP_GROUP, " GROUP BY %s", group);
	}
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */


/*
 * {{{ public gene_db::having()
 */
PHP_METHOD(gene_db_mysql, having)
{
	zval *self = getThis();
	char *having = NULL;
	size_t having_len = 0;// @suppress("Type cannot be resolved")
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "s", &having, &having_len) == FAILURE) {
		return;
	}
	if (having_len) {
		GENE_DB_MYSQL_SET_PROP(GENE_DB_PROP_HAVING, " HAVING %s", having);
	}
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */


/*
 * {{{ public gene_db::orderBy(string $column, string $direction = 'ASC', ?array $allow = null)
 */
PHP_METHOD(gene_db_mysql, orderBy)
{
	zval *self = getThis();
	zend_string *column = NULL, *direction = NULL, *built;
	HashTable *allow = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "S|Sh!", &column, &direction, &allow) == FAILURE) {
		return;
	}
	built = gene_db_order_by_build(column, direction, allow);
	if (!built) {
		RETURN_THROWS();
	}
	{
		char *qo = gene_quote_order(ZSTR_VAL(built), '`', '`');
		GENE_DB_MYSQL_SET_PROP(GENE_DB_PROP_ORDER, " ORDER BY %s", qo);
		efree(qo);
	}
	zend_string_release(built);
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_db::order()
 */
PHP_METHOD(gene_db_mysql, order)
{
	zval *self = getThis();
	char *order = NULL;
	size_t order_len = 0;// @suppress("Type cannot be resolved")
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "s", &order, &order_len) == FAILURE) {
		return;
	}
	if (order_len) {
		char *qo = gene_quote_order(order, '`', '`');
		GENE_DB_MYSQL_SET_PROP(GENE_DB_PROP_ORDER, " ORDER BY %s", qo);
		efree(qo);
	}
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */


/*
 * {{{ public gene_db::limit()
 */
PHP_METHOD(gene_db_mysql, limit)
{
	zval *self = getThis();
	zend_long num, offset = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "l|l", &num, &offset) == FAILURE) {
		return;
	}
	if (ZEND_NUM_ARGS() > 1) {
		GENE_DB_MYSQL_SET_PROP(GENE_DB_PROP_LIMIT, " LIMIT " ZEND_LONG_FMT "," ZEND_LONG_FMT, num, offset);
	} else {
		GENE_DB_MYSQL_SET_PROP(GENE_DB_PROP_LIMIT, " LIMIT " ZEND_LONG_FMT, num);
	}
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/* [GENE_FEATURE:2026-08-18 3.4] Row locks are statement suffixes appended
 * after LIMIT. They only hold until the surrounding transaction ends, so
 * calling outside a transaction is almost always a mistake — warn cheaply
 * via inTransaction() (plan: E_NOTICE, not an exception). */
static void gene_db_mysql_set_lock(zval *self, const char *frag)
{
	zval *pdo_object = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_PDO]);
	if (pdo_object && Z_TYPE_P(pdo_object) == IS_OBJECT) {
		zval r;
		gene_pdo_in_transaction(pdo_object, &r);
		if (!zend_is_true(&r)) {
			php_error_docref(NULL, E_NOTICE,
				"%s outside a transaction — the lock is released when the statement ends",
				strstr(frag, "SHARE") ? "sharedLock()" : "lockForUpdate()");
		}
		if (!Z_ISUNDEF(r)) {
			zval_ptr_dtor(&r);
		}
	}
	gene_db_prop_set_string(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_LOCK], frag);
}

/*
 * {{{ public gene_db_mysql::lockForUpdate()
 */
PHP_METHOD(gene_db_mysql, lockForUpdate)
{
	zval *self = getThis();
	gene_db_mysql_set_lock(self, " FOR UPDATE");
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_db_mysql::sharedLock()
 */
PHP_METHOD(gene_db_mysql, sharedLock)
{
	zval *self = getThis();
	gene_db_mysql_set_lock(self, " LOCK IN SHARE MODE");
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */


/*
 * {{{ public gene_db::all()
 */
PHP_METHOD(gene_db_mysql, all)
{
	zval *self = getThis();
	zval statement;
	if (gene_mysql_pdo_execute(self, &statement)) {
		gene_pdo_statement_fetch_all(&statement, return_value);
		zval_ptr_dtor(&statement);
		return;
	}
	RETURN_NULL();
}
/* }}} */


/*
 * {{{ public gene_db::row()
 */
PHP_METHOD(gene_db_mysql, row)
{
	zval *self = getThis();
	zval statement;
	if (gene_mysql_pdo_execute(self, &statement)) {
		gene_pdo_statement_fetch(&statement, return_value);
		zval_ptr_dtor(&statement);
		return;
	}
	RETURN_NULL();
}
/* }}} */


/*
 * {{{ public gene_db::cell()
 */
PHP_METHOD(gene_db_mysql, cell)
{
	zval *self = getThis();
	zval statement;
	if (gene_mysql_pdo_execute(self, &statement)) {
		gene_pdo_statement_fetch_column(&statement, return_value);
		zval_ptr_dtor(&statement);
		return;
	}
	RETURN_NULL();
}
/* }}} */


/*
 * {{{ public gene_db::lastId()
 */
PHP_METHOD(gene_db_mysql, lastId)
{
	zval *self = getThis(), *pdo_object = NULL;
	zval statement;
	pdo_object = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_PDO]);
	if (gene_mysql_pdo_execute(self, &statement)) {
		gene_pdo_last_insert_id(pdo_object, NULL, return_value);
		zval_ptr_dtor(&statement);
		return;
	}
	RETURN_NULL();
}
/* }}} */

/*
 * {{{ public gene_db::affectedRows($key)
 */
PHP_METHOD(gene_db_mysql, affectedRows)
{
	zval *self = getThis();
	zval statement;
	if (gene_mysql_pdo_execute(self, &statement)) {
		gene_pdo_statement_row_count(&statement, return_value);
		zval_ptr_dtor(&statement);
		return;
	}
	RETURN_NULL();
}
/* }}} */


/*
 * {{{ public gene_db::quote($str, $paramType)
 * [GENE_FEATURE:2026-08-07 F1-8] PDO::quote pass-through for string literal
 * escaping. $paramType defaults to PDO::PARAM_STR (2).
 */
PHP_METHOD(gene_db_mysql, quote)
{
	zval *self = getThis(), *pdo_object = NULL;
	zend_string *str = NULL;
	zend_long param_type = 2; /* PDO::PARAM_STR */
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "S|l", &str, &param_type) == FAILURE) {
		return;
	}
	pdo_object = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_PDO]);
	if (!pdo_object || Z_TYPE_P(pdo_object) != IS_OBJECT) {
		RETURN_FALSE;
	}
	gene_pdo_quote(pdo_object, str, param_type, return_value);
}
/* }}} */

/*
 * {{{ public gene_db::print($key)
 */
PHP_METHOD(gene_db_mysql, print)
{
	zval *self = getThis(),*pdo_object = NULL, *pdo_sql = NULL, *pdo_join = NULL, *pdo_where = NULL, *pdo_order = NULL,*pdo_group = NULL,*pdo_having = NULL, *pdo_union = NULL, *pdo_limit = NULL, *pdo_lock = NULL, *params = NULL;
	smart_str sql = {0};
	pdo_object = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_PDO]);
	pdo_sql = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_SQL]);
	pdo_join = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_JOIN]);
	pdo_where = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_WHERE]);
	pdo_group = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_GROUP]);
	pdo_having = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_HAVING]);
	pdo_union = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_UNION]);
	pdo_order = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_ORDER]);
	pdo_limit = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_LIMIT]);
	pdo_lock = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_LOCK]);
	params = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_DATA]);

	if (Z_TYPE_P(pdo_sql) == IS_STRING) {
		smart_str_appends(&sql, Z_STRVAL_P(pdo_sql));
	}
	if (Z_TYPE_P(pdo_join) == IS_STRING) {
		smart_str_appends(&sql, Z_STRVAL_P(pdo_join));
	}
	if (Z_TYPE_P(pdo_where) == IS_STRING) {
		smart_str_appends(&sql, Z_STRVAL_P(pdo_where));
	}
	if (Z_TYPE_P(pdo_group) == IS_STRING) {
		smart_str_appends(&sql, Z_STRVAL_P(pdo_group));
	}
	if (Z_TYPE_P(pdo_having) == IS_STRING) {
		smart_str_appends(&sql, Z_STRVAL_P(pdo_having));
	}
	if (Z_TYPE_P(pdo_union) == IS_STRING) {
		smart_str_appends(&sql, Z_STRVAL_P(pdo_union));
	}
	if (Z_TYPE_P(pdo_order) == IS_STRING) {
		smart_str_appends(&sql, Z_STRVAL_P(pdo_order));
	}
	if (Z_TYPE_P(pdo_limit) == IS_STRING) {
		smart_str_appends(&sql, Z_STRVAL_P(pdo_limit));
	}
	if (Z_TYPE_P(pdo_lock) == IS_STRING) {
		smart_str_appends(&sql, Z_STRVAL_P(pdo_lock));
	}
	smart_str_0(&sql);
	zval z_row, z_sql;
	/* [GENE_FIX:2026-08-19] sql.s stays NULL when no statement was built
	 * (fresh handle / right after reset) — ZSTR_VAL(NULL) segfaults. */
	ZVAL_STRING(&z_sql, sql.s ? ZSTR_VAL(sql.s) : "");
	smart_str_free(&sql);

	array_init(&z_row);
	add_assoc_zval_ex(&z_row, ZEND_STRL("sql"), &z_sql);
	Z_TRY_ADDREF_P(params);
	add_assoc_zval_ex(&z_row, ZEND_STRL("param"), params);
	RETURN_ZVAL(&z_row, 1, 1);
}
/* }}} */

/*
 * {{{ public gene_db::beginTransaction()
 */
PHP_METHOD(gene_db_mysql, beginTransaction)
{
	zval *self = getThis(), *pdo_object = NULL;
	gene_db_link link = mysqlLink(self);
	if (!gene_db_revive(&link)) return;
	pdo_object = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_PDO]);
	gene_pdo_begin_transaction(pdo_object, return_value);
	if (EG(exception)) gene_db_recover(&link, 0, 0);
}
/* }}} */

/*
 * {{{ public gene_db::inTransaction()
 */
PHP_METHOD(gene_db_mysql, inTransaction)
{
	zval *self = getThis(), *pdo_object = NULL;
	pdo_object = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_PDO]);
	gene_pdo_in_transaction(pdo_object, return_value);
}
/* }}} */

/*
 * {{{ public gene_db::rollBack()
 */
PHP_METHOD(gene_db_mysql, rollBack)
{
	zval *self = getThis(), *pdo_object = NULL;
	pdo_object = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_PDO]);
	gene_pdo_rollback(pdo_object, return_value);
	/* The transaction is over either way; do not keep a dead link. */
	if (EG(exception)) mysqlRecover(self, 0);
}
/* }}} */


/*
 * {{{ public gene_db::commit()
 */
PHP_METHOD(gene_db_mysql, commit)
{
	zval *self = getThis(), *pdo_object = NULL;
	pdo_object = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_PDO]);
	gene_pdo_commit(pdo_object, return_value);
	/* The transaction is over either way; do not keep a dead link. */
	if (EG(exception)) mysqlRecover(self, 0);
}
/* }}} */

/*
 * {{{ public gene_db::transaction(callable $fn)
 */
PHP_METHOD(gene_db_mysql, transaction)
{
	zend_fcall_info fci;
	zend_fcall_info_cache fcc = empty_fcall_info_cache;
	zval *self = getThis(), *pdo_object = NULL;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "f", &fci, &fcc) == FAILURE) {
		return;
	}
	gene_db_link link = mysqlLink(self);
	if (!gene_db_revive(&link)) return;
	pdo_object = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_PDO]);
	bool nested = gene_db_in_tx(pdo_object);
	if (EG(exception)) return;
	gene_pdo_run_transaction(pdo_object, &fci, &fcc, return_value);
	/* Only the outermost level may swap the connection. Still being in a
	 * transaction here means its rollback failed, so the link is unusable. */
	if (EG(exception) && !nested) gene_db_recover(&link, 0, 1);
}
/* }}} */

/*
 * {{{ public gene_db::release()
 */
PHP_METHOD(gene_db_mysql, release)
{
	zval *self = getThis();
	gene_pool_return_pdo(gene_db_mysql_ce, self, ZEND_STRL(GENE_DB_MYSQL_POOL), ZEND_STRL(GENE_DB_MYSQL_PDO));
	RETURN_NULL();
}
/* }}} */

/*
 * {{{ public gene_db::free()
 */
PHP_METHOD(gene_db_mysql, free)
{
	zval *self = getThis();
	zval *pool = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_POOL]);
	if (pool && Z_TYPE_P(pool) == IS_OBJECT) {
		gene_pool_return_pdo(gene_db_mysql_ce, self, ZEND_STRL(GENE_DB_MYSQL_POOL), ZEND_STRL(GENE_DB_MYSQL_PDO));
	} else {
		/* [GENE_FIX:2026-08-19 N3] No-pool handles (e.g. a direct
		 * new \Gene\Db\Mysql with ATTR_PERSISTENT) are covered by neither
		 * the DI scan nor the pool chokepoint — check the transaction here. */
		zval *pdo = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_PDO]);
		gene_db_tx_hygiene(pdo, "Db\\Mysql handle freed");
		gene_db_prop_set_null(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_PDO]);
	}
	RETURN_NULL();
}
/* }}} */

/*
 * {{{ public gene_db::__destruct()
 */
PHP_METHOD(gene_db_mysql, __destruct)
{
	zval *self = getThis();
	zval *pool = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_POOL]);
	if (pool && Z_TYPE_P(pool) == IS_OBJECT) {
		gene_pool_return_pdo(gene_db_mysql_ce, self, ZEND_STRL(GENE_DB_MYSQL_POOL), ZEND_STRL(GENE_DB_MYSQL_PDO));
	} else {
		zval *pdo = gene_db_prop_get(gene_strip_obj(self), gene_db_mysql_prop[GENE_DB_PROP_PDO]);
		gene_db_tx_hygiene(pdo, "Db\\Mysql handle destructed");
	}
}
/* }}} */

/*
 * {{{ public gene_db::history()
 */
PHP_METHOD(gene_db_mysql, history)
{
	gene_request_context *ctx = gene_request_ctx();
	zval *hist = gene_db_history_find(ctx, ZEND_STRL("mysql"));
	if (!hist) {
		RETURN_NULL();
	}
	RETURN_ZVAL(hist, 1, 0);
}
/* }}} */

/*
 * {{{ gene_db_mysql_methods
 */
const zend_function_entry gene_db_mysql_methods[] = {
		PHP_ME(gene_db_mysql, __construct, gene_db_mysql_construct, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, getPdo, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, select, gene_db_mysql_select, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, count, gene_db_mysql_count, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, insert, gene_db_mysql_insert, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, insertIgnore, gene_db_mysql_insert, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, upsert, gene_db_mysql_upsert, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, batchInsert, gene_db_mysql_batch_insert, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, update, gene_db_mysql_update, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, delete, gene_db_mysql_delete, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, where, gene_db_mysql_where, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, in, gene_db_mysql_in, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, join, gene_db_mysql_join, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, joinOn, gene_db_mysql_join, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, increment, gene_db_mysql_arithmetic_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, decrement, gene_db_mysql_arithmetic_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, leftJoin, gene_db_mysql_side_join, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, rightJoin, gene_db_mysql_side_join, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, union, gene_db_mysql_union, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, reset, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, sql, gene_db_mysql_sql, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, limit, gene_db_mysql_limit, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, lockForUpdate, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, sharedLock, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, order, gene_db_mysql_order, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, orderBy, gene_db_mysql_order_by, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, group, gene_db_mysql_group, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, having, gene_db_mysql_having, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, execute, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, all, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, row, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, cell, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, lastId, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_MALIAS(gene_db_mysql, lastInsertId, lastId, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, affectedRows, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_MALIAS(gene_db_mysql, rowCount, affectedRows, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, quote, gene_db_mysql_quote, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, print, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, beginTransaction, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, inTransaction, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, rollBack, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, commit, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, transaction, gene_db_mysql_transaction, ZEND_ACC_PUBLIC)
		PHP_MALIAS(gene_db_mysql, transact, transaction, gene_db_mysql_transaction, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, release, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, free, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, __destruct, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_db_mysql, history, gene_db_mysql_void_arginfo, ZEND_ACC_PUBLIC)
		{NULL, NULL, NULL}
};
/* }}} */


/*
 * {{{ GENE_MINIT_FUNCTION
 */
PHP_INI_BEGIN()
    PHP_INI_ENTRY("gene.db_strict_identifiers", "0", PHP_INI_ALL, NULL)
PHP_INI_END()

GENE_MINIT_FUNCTION(db_mysql)
{
    REGISTER_INI_ENTRIES();
    zend_class_entry gene_db_mysql;
	GENE_INIT_CLASS_ENTRY(gene_db_mysql, "Gene_Db_Mysql", "Gene\\Db\\Mysql", gene_db_mysql_methods);
	gene_db_mysql_ce = zend_register_internal_class_ex(&gene_db_mysql, NULL);
	gene_db_mysql_ce->ce_flags |= ZEND_ACC_FINAL;
#if PHP_VERSION_ID >= 80200
	gene_db_mysql_ce->ce_flags |= ZEND_ACC_ALLOW_DYNAMIC_PROPERTIES;
#endif

	//pdo
    zend_declare_property_null(gene_db_mysql_ce, ZEND_STRL(GENE_DB_MYSQL_CONFIG), ZEND_ACC_PUBLIC);
	zend_declare_property_null(gene_db_mysql_ce, ZEND_STRL(GENE_DB_MYSQL_PDO), ZEND_ACC_PUBLIC);
    zend_declare_property_null(gene_db_mysql_ce, ZEND_STRL(GENE_DB_MYSQL_SQL), ZEND_ACC_PUBLIC);
    zend_declare_property_null(gene_db_mysql_ce, ZEND_STRL(GENE_DB_MYSQL_JOIN), ZEND_ACC_PUBLIC);
    zend_declare_property_null(gene_db_mysql_ce, ZEND_STRL(GENE_DB_MYSQL_WHERE), ZEND_ACC_PUBLIC);
    zend_declare_property_null(gene_db_mysql_ce, ZEND_STRL(GENE_DB_MYSQL_GROUP), ZEND_ACC_PUBLIC);
    zend_declare_property_null(gene_db_mysql_ce, ZEND_STRL(GENE_DB_MYSQL_HAVING), ZEND_ACC_PUBLIC);
    zend_declare_property_null(gene_db_mysql_ce, ZEND_STRL(GENE_DB_MYSQL_UNION), ZEND_ACC_PUBLIC);
    zend_declare_property_null(gene_db_mysql_ce, ZEND_STRL(GENE_DB_MYSQL_ORDER), ZEND_ACC_PUBLIC);
    zend_declare_property_null(gene_db_mysql_ce, ZEND_STRL(GENE_DB_MYSQL_LIMIT), ZEND_ACC_PUBLIC);
    zend_declare_property_null(gene_db_mysql_ce, ZEND_STRL(GENE_DB_MYSQL_LOCK), ZEND_ACC_PUBLIC);
    zend_declare_property_null(gene_db_mysql_ce, ZEND_STRL(GENE_DB_MYSQL_DATA), ZEND_ACC_PUBLIC);
    zend_declare_property_null(gene_db_mysql_ce, ZEND_STRL(GENE_DB_MYSQL_POOL), ZEND_ACC_PROTECTED);
    zend_declare_property_null(gene_db_mysql_ce, ZEND_STRL(GENE_DB_MYSQL_HISTORY), ZEND_ACC_PROTECTED | ZEND_ACC_STATIC);

	gene_db_prop_offsets_init(gene_db_mysql_ce, gene_db_mysql_prop);

	return SUCCESS;// @suppress("Symbol is not resolved")
}
/* }}} */


/*
 * Local variables:
 * tab-width: 4
 * c-basic-offset: 4
 * End:
 * vim600: sw=4 ts=4 fdm=marker
 * vim<600: sw=4 ts=4
 */
