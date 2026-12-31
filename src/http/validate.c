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
#include "ext/pcre/php_pcre.h"


#include "../gene.h"
#include "../mvc/view.h"
#include "../http/validate.h"
#include "../factory/factory.h"

zend_class_entry * gene_validate_ce;

ZEND_BEGIN_ARG_INFO_EX(gene_validate_void_arginfo, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_construct, 0, 0, 0)
	ZEND_ARG_INFO(0, data)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_init, 0, 0, 1)
	ZEND_ARG_INFO(0, data)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_name, 0, 0, 1)
	ZEND_ARG_INFO(0, field)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_filter, 0, 0, 1)
	ZEND_ARG_INFO(0, method)
	ZEND_ARG_INFO(0, args)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_extend, 0, 0, 2)
	ZEND_ARG_INFO(0, rule)
	ZEND_ARG_INFO(0, fn)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_addvalidator, 0, 0, 3)
	ZEND_ARG_INFO(0, name)
	ZEND_ARG_INFO(0, callback)
	ZEND_ARG_INFO(0, msg)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_msg, 0, 0, 1)
	ZEND_ARG_INFO(0, msg)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_get_value, 0, 0, 0)
ZEND_ARG_INFO(0, field)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_get_error, 0, 0, 0)
ZEND_ARG_INFO(0, field)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_rule_match, 0, 0, 1)
ZEND_ARG_INFO(0, regex)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_rule_max, 0, 0, 1)
ZEND_ARG_INFO(0, max)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_rule_min, 0, 0, 1)
ZEND_ARG_INFO(0, min)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_rule_range, 0, 0, 2)
ZEND_ARG_INFO(0, min)
ZEND_ARG_INFO(0, max)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_rule_length, 0, 0, 2)
ZEND_ARG_INFO(0, min)
ZEND_ARG_INFO(0, max)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_rule_size, 0, 0, 2)
ZEND_ARG_INFO(0, min)
ZEND_ARG_INFO(0, max)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_rule_in, 0, 0, 1)
ZEND_ARG_INFO(0, list)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_rule_url, 0, 0, 0)
ZEND_ARG_INFO(0, flags)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_rule_datetime, 0, 0, 0)
ZEND_ARG_INFO(0, format)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_rule_equal, 0, 0, 1)
ZEND_ARG_INFO(0, name)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_rule_equals, 0, 0, 1)
ZEND_ARG_INFO(0, value)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(gene_validate_call_arginfo, 0, 0, 2)
	ZEND_ARG_INFO(0, method)
	ZEND_ARG_INFO(0, params)
ZEND_END_ARG_INFO()

/* [GENE_FEATURE:2026-08-07] bail(): no args, fluent. */
ZEND_BEGIN_ARG_INFO_EX(gene_validate_bail_arginfo, 0, 0, 0)
ZEND_END_ARG_INFO()

/* [GENE_FEATURE:2026-08-07] sometimes($field, callable $callback): fluent. */
ZEND_BEGIN_ARG_INFO_EX(gene_validate_sometimes_arginfo, 0, 0, 2)
	ZEND_ARG_INFO(0, field)
	ZEND_ARG_INFO(0, callback)
ZEND_END_ARG_INFO()

void setRefCount(zval *arr) {
	if (EXPECTED(arr && Z_TYPE_P(arr) == IS_ARRAY)) {
		SEPARATE_ARRAY(arr);
	}
}

void reset_params(zval *self)
{
	zend_update_property_null(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_DATA));
	zend_update_property_null(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_KEY));
	zend_update_property_null(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_FIELD));
	zend_update_property_null(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_METHOD));

	zval config_tmp;
	array_init(&config_tmp);
	zend_update_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_CONFIG), &config_tmp);
	zval_ptr_dtor(&config_tmp);

	zval value_tmp;
	array_init(&value_tmp);
	zend_update_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_VALUE), &value_tmp);
	zval_ptr_dtor(&value_tmp);

	zval error_tmp;
	array_init(&error_tmp);
	zend_update_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_ERROR), &error_tmp);
	zval_ptr_dtor(&error_tmp);

	zval closure_tmp;
	array_init(&closure_tmp);
	zend_update_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_CLOSURE), &closure_tmp);
	zval_ptr_dtor(&closure_tmp);

	/* [GENE_FEATURE:2026-08-07] bail flag resets with the rest of the
	 * validator state on init()/__construct. */
	zend_update_property_bool(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_BAIL), 0);

	/* [GENE_FEATURE:2026-08-07] sometimes() callback registry resets too. */
	zval sometimes_tmp;
	array_init(&sometimes_tmp);
	zend_update_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_SOMETIMES), &sometimes_tmp);
	zval_ptr_dtor(&sometimes_tmp);
}

static void gene_split_comma(const char *str, size_t str_len, zval *retval) /*{{{*/
{
	array_init(retval);
	const char *start = str;
	const char *end = str + str_len;
	const char *p = str;
	while (p < end) {
		if (*p == ',') {
			add_next_index_stringl(retval, start, p - start);
			start = p + 1;
		}
		p++;
	}
	add_next_index_stringl(retval, start, end - start);
}/*}}}*/

void gene_vsprintf(char *msg, zval *args, zval *retval) /*{{{*/
{
	GENE_CG_FN_DECL(fn);
	fn = GENE_CG_FN_LOOKUP(fn, "vsprintf");
	/* [GENE_FIX:2026-04-27] NULL guard: zend_call_known_function dereferences
	 * fn unconditionally; without this, a missing builtin segfaults the worker. */
	if (UNEXPECTED(!fn)) { ZVAL_STRING(retval, msg); return; }
	zval strings;
	ZVAL_STRING(&strings, msg);
	zval params[] = { strings, *args };
	zend_call_known_function(fn, NULL, NULL, retval, 2, params, NULL);
	zval_ptr_dtor(&strings);
}/*}}}*/

/* [GENE_PERF:2026-11-04 V3-3.4] preg_match($regex, $subject) without the
 * userland call frame: same compiled-regex cache, same match routine, same
 * return value (int 0/1, or false + warning on a bad pattern / PCRE error). */
int gene_pcre_match(zend_string *regex, zend_string *subject, zval *retval) /*{{{*/
{
	pcre_cache_entry *pce = pcre_get_compiled_regex_cache(regex);
	if (UNEXPECTED(!pce)) {
		ZVAL_FALSE(retval);
		return 0;
	}
	php_pcre_pce_incref(pce);
#if PHP_VERSION_ID >= 80400
	php_pcre_match_impl(pce, subject, retval, NULL, 0, 0, 0);
#else
	php_pcre_match_impl(pce, subject, retval, NULL, 0, 0, 0, 0);
#endif
	php_pcre_pce_decref(pce);
	return 1;
}/*}}}*/

static zend_always_inline int gene_ascii_digit(unsigned char c) {
	return c >= '0' && c <= '9';
}

/* Effective length for a pattern ending in a non-D "$": one trailing "\n"
 * is allowed. */
static zend_always_inline size_t gene_dollar_len(const char *s, size_t n) {
	return (n > 0 && s[n - 1] == '\n') ? n - 1 : n;
}

static int gene_has_high_byte(const char *s, size_t n) {
	size_t i;
	for (i = 0; i < n; i++) {
		if ((unsigned char)s[i] >= 0x80) return 1;
	}
	return 0;
}

/* GENE_VALIDATE_MOBILE in C. Returns 1/0, or -1 when the subject has a byte
 * >= 0x80: PCRE's \d follows the ctype locale tables for those bytes, so
 * that case is left to PCRE. */
static int gene_match_mobile(const char *s, size_t n) {
	size_t i;
	unsigned char c;
	if (gene_has_high_byte(s, n)) return -1;
	n = gene_dollar_len(s, n);
	if (n != 11 || s[0] != '1') return 0;
	c = (unsigned char)s[2];
	if (!gene_ascii_digit(c)) return 0;
	switch (s[1]) {
		case '3': case '8': break;
		case '4': if (c == '2' || c == '3') return 0; break;
		case '5': case '9': if (c == '4') return 0; break;
		case '6': if (c != '2' && c != '5' && c != '6' && c != '7') return 0; break;
		case '7': if (c == '9') return 0; break;
		default: return 0;
	}
	for (i = 3; i < 11; i++) {
		if (!gene_ascii_digit((unsigned char)s[i])) return 0;
	}
	return 1;
}

/* GENE_VALIDATE_DATE in C: \d{4}[/-]\d{1,2}[/-]\d{1,2}. Same -1 rule. */
static int gene_match_date(const char *s, size_t n) {
	size_t i = 0, k;
	int part;
	if (gene_has_high_byte(s, n)) return -1;
	n = gene_dollar_len(s, n);
	for (k = 0; k < 4; k++, i++) {
		if (i >= n || !gene_ascii_digit((unsigned char)s[i])) return 0;
	}
	for (part = 0; part < 2; part++) {
		if (i >= n || (s[i] != '/' && s[i] != '-')) return 0;
		i++;
		for (k = 0; i < n && gene_ascii_digit((unsigned char)s[i]); i++) k++;
		if (k < 1 || k > 2) return 0;
	}
	return i == n;
}

void gene_preg_match(zval *regex, zval *val, zval *retval) /*{{{*/
{
	GENE_G(validate_regex_calls)++;
	if (Z_TYPE_P(regex) == IS_STRING && Z_TYPE_P(val) == IS_STRING) {
		gene_pcre_match(Z_STR_P(regex), Z_STR_P(val), retval);
		return;
	}
	GENE_CG_FN_DECL(fn);
	fn = GENE_CG_FN_LOOKUP(fn, "preg_match");
	if (UNEXPECTED(!fn)) { ZVAL_LONG(retval, 0); return; }
	zval params[] = { *regex, *val };
	zend_call_known_function(fn, NULL, NULL, retval, 2, params, NULL);
}/*}}}*/

void gene_mb_strlen(zval *val, char *bm, zval *retval) /*{{{*/
{
	GENE_CG_FN_DECL(fn);
	fn = GENE_CG_FN_LOOKUP(fn, "mb_strlen");
	if (UNEXPECTED(!fn)) {
		ZVAL_LONG(retval, 0);
		return;
	}
	zval bm_z;
	ZVAL_STRING(&bm_z, bm);
	zval params[] = { *val, bm_z };
	zend_call_known_function(fn, NULL, NULL, retval, 2, params, NULL);
	zval_ptr_dtor(&bm_z);
}/*}}}*/

void gene_in_array(zval *in, zval *array, zval *retval) /*{{{*/
{
	GENE_CG_FN_DECL(fn);
	fn = GENE_CG_FN_LOOKUP(fn, "in_array");
	if (UNEXPECTED(!fn)) { ZVAL_FALSE(retval); return; }
	zval params[] = { *in, *array };
	zend_call_known_function(fn, NULL, NULL, retval, 2, params, NULL);
}/*}}}*/

void gene_preg_match_str(char *regexStr, zval *val, zval *retval) /*{{{*/
{
	GENE_G(validate_regex_calls)++;
	if (Z_TYPE_P(val) == IS_STRING) {
		zend_string *re = zend_string_init(regexStr, strlen(regexStr), 0);
		gene_pcre_match(re, Z_STR_P(val), retval);
		zend_string_release(re);
		return;
	}
	GENE_CG_FN_DECL(fn);
	fn = GENE_CG_FN_LOOKUP(fn, "preg_match");
	if (UNEXPECTED(!fn)) { ZVAL_LONG(retval, 0); return; }
	zval regex;
	ZVAL_STRING(&regex, regexStr);
	zval params[] = { regex, *val };
	zend_call_known_function(fn, NULL, NULL, retval, 2, params, NULL);
	zval_ptr_dtor(&regex);
}/*}}}*/

void gene_date(zval *format, zval *time, zval *retval) /*{{{*/
{
	GENE_CG_FN_DECL(fn);
	fn = GENE_CG_FN_LOOKUP(fn, "date");
	if (UNEXPECTED(!fn)) { ZVAL_FALSE(retval); return; }
	zval params[] = { *format, *time };
	zend_call_known_function(fn, NULL, NULL, retval, 2, params, NULL);
}/*}}}*/


void gene_filter(zval *value, zend_long filter_l, zend_long options_l, zval *retval) /*{{{*/
{
	GENE_CG_FN_DECL(fn);
	fn = GENE_CG_FN_LOOKUP(fn, "filter_var");
	if (UNEXPECTED(!fn)) { ZVAL_FALSE(retval); return; }
	zval filter;
	ZVAL_LONG(&filter, filter_l);
	if (options_l > 0) {
		zval options;
		ZVAL_LONG(&options, options_l);
		zval params[] = { *value, filter, options };
		zend_call_known_function(fn, NULL, NULL, retval, 3, params, NULL);
	} else {
		zval params[] = { *value, filter };
		zend_call_known_function(fn, NULL, NULL, retval, 2, params, NULL);
	}
}/*}}}*/


/* [GENE_FEATURE:2026-08-07] Read the instance bail flag (see bail()). */
static int gene_validate_bail_enabled(zval *self) {
	zval *bail = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_BAIL), 1, NULL);
	return (bail && Z_TYPE_P(bail) == IS_TRUE) ? 1 : 0;
}

int required (zval *self){
	zval *field = NULL, *data = NULL, *val = NULL;
	field = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_FIELD), 1, NULL);
	if (!field || Z_TYPE_P(field) != IS_STRING) {
		php_error_docref(NULL, E_WARNING, "Please call the name method in the first place!");
		return 0;
	}
	data = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_DATA), 1, NULL);
	if (!data || Z_TYPE_P(data) != IS_ARRAY) {
		return 0;
	}

	if ((val = zend_hash_str_find(Z_ARRVAL_P(data), Z_STRVAL_P(field), Z_STRLEN_P(field))) == NULL) {
		return 0;
	}
	if (val) {
		switch(Z_TYPE_P(val)) {
		case IS_NULL:
			return 0;
			break;
		case IS_STRING:
			if (Z_STRLEN_P(val) == 0) {
				return 0;
			}
			break;
		case IS_ARRAY:
			if (zend_hash_num_elements(Z_ARRVAL_P(val)) == 0) {
				return 0;
			}
			break;
		}
	}
	return 1;
}

int compareSizeMax(zval *val, zend_long max) {
	switch(Z_TYPE_P(val)) {
	case IS_LONG:
		if (Z_LVAL_P(val) <= max) {
			return 1;
		}
		break;
	case IS_TRUE:
		if (1 <= max) {
			return 1;
		}
		break;
	case IS_FALSE:
		if (0 <= max) {
			return 1;
		}
		break;
	case IS_STRING:
		{
			zend_long lval = ZEND_STRTOL(Z_STRVAL_P(val), NULL, 10);
			if (lval <= max) {
				return 1;
			}
		}
		break;
	default:
		if (0 <= max) {
			return 1;
		}
		break;
	}
	return 0;
}

int compareSizeMin(zval *val, zend_long min) {
	switch(Z_TYPE_P(val)) {
	case IS_LONG:
		if (Z_LVAL_P(val) >= min) {
			return 1;
		}
		break;
	case IS_TRUE:
		if (1 >= min) {
			return 1;
		}
		break;
	case IS_FALSE:
		if (0 >= min) {
			return 1;
		}
		break;
	case IS_STRING:
		{
			zend_long lval = ZEND_STRTOL(Z_STRVAL_P(val), NULL, 10);
			if (lval >= min) {
				return 1;
			}
		}
		break;
	default:
		if (0 >= min) {
			return 1;
		}
		break;
	}
	return 0;
}

/*
 * {{{ gene_validate
 */
PHP_METHOD(gene_validate, __construct)
{
	zval *self = getThis(), *data = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|z", &data) == FAILURE) {
		return;
	}
	if (data) {
		reset_params(self);
		zend_update_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_DATA), data);
	}
}
/* }}} */

/*
 * {{{ public gene_validate::init($data)
 */
PHP_METHOD(gene_validate, init)
{
	zval *self = getThis(), *data = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z", &data) == FAILURE) {
		return;
	}

	reset_params(self);
	zend_update_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_DATA), data);
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_validate::name($field)
 */
PHP_METHOD(gene_validate, name)
{
	zval *self = getThis();
	zend_string *name = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "S", &name) == FAILURE) {
		return;
	}

	zend_update_property_null(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_METHOD));
	zend_update_property_str(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_KEY), name);
	/* [GENE_FIX:2026-09-12] Also seed FIELD: direct rule_*() calls
	 * (name('x')->rule_email()) read FIELD via getFieldVal()/required(),
	 * which was only populated inside valid()/groupValid() — so the
	 * documented "call name() first" flow always warned. valid() still
	 * overwrites FIELD per comma-split field during its own iteration. */
	zend_update_property_str(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_FIELD), name);
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_validate::skipOnEmpty()
 */
PHP_METHOD(gene_validate, skipOnEmpty)
{
	zval *self = getThis(), *key = NULL, *config = NULL, *keyArr = NULL, *skip = NULL;

	key = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_KEY), 1, NULL);
	if (!key || Z_TYPE_P(key) != IS_STRING) {
		php_error_docref(NULL, E_WARNING, "Please call the name method in the first place.");
		RETURN_ZVAL(self, 1, 0);
	}

	config = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_CONFIG), 1, NULL);

	if ((keyArr = zend_hash_str_find(Z_ARRVAL_P(config), Z_STRVAL_P(key), Z_STRLEN_P(key))) == NULL) {
		zval keyArr_tmp;
		array_init(&keyArr_tmp);
		Z_TRY_ADDREF(keyArr_tmp);
		setRefCount(config);
		zend_hash_str_update(Z_ARRVAL_P(config), Z_STRVAL_P(key), Z_STRLEN_P(key), &keyArr_tmp);
		zval_ptr_dtor(&keyArr_tmp);
		keyArr = zend_hash_str_find(Z_ARRVAL_P(config), Z_STRVAL_P(key), Z_STRLEN_P(key));
	}

	if ((skip = zend_hash_str_find(Z_ARRVAL_P(keyArr), "skip", 4)) == NULL) {
		zval val;
		ZVAL_BOOL(&val , 1);
		Z_TRY_ADDREF(val);
		setRefCount(keyArr);
		zend_hash_str_update(Z_ARRVAL_P(keyArr), "skip", 4, &val);
		zval_ptr_dtor(&val);
	}

	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_validate::bail()
 * [GENE_FEATURE:2026-08-07] Stop validation at the first failing rule for
 * every field. Fluent: returns $this. The flag is read by validCheck() in
 * both single (valid()) and group (groupValid()) modes.
 */
PHP_METHOD(gene_validate, bail)
{
	zval *self = getThis();
	zend_update_property_bool(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_BAIL), 1);
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_validate::sometimes($field, callable $callback)
 * [GENE_FEATURE:2026-08-07] Register a conditional guard for $field. The
 * callback receives the full data array and must return bool; when it
 * returns false, validCheck() skips all rules for that field. Useful for
 * "validate billing_address only when use_billing is on" style rules.
 * Fluent: returns $this. The registry lives on the instance and is reset
 * by init()/__construct.
 */
PHP_METHOD(gene_validate, sometimes)
{
	zend_string *field = NULL;
	zend_fcall_info callback;
	zend_fcall_info_cache fci_cache = empty_fcall_info_cache;
	zval *self = getThis(), *registry = NULL, fn_zv;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "Sf", &field, &callback, &fci_cache) == FAILURE) {
		return;
	}
	if (!field || ZSTR_LEN(field) == 0) {
		php_error_docref(NULL, E_WARNING, "Validate::sometimes field name must not be empty.");
		RETURN_FALSE;
	}

	registry = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_SOMETIMES), 1, NULL);
	if (!registry || Z_TYPE_P(registry) != IS_ARRAY) {
		zval reg_tmp;
		array_init(&reg_tmp);
		zend_update_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_SOMETIMES), &reg_tmp);
		zval_ptr_dtor(&reg_tmp);
		registry = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_SOMETIMES), 1, NULL);
	}

	/* Store the callable zval (string/array/closure); the hash table owns
	 * the refcount via ZVAL_COPY. Same pattern as extend(). */
	ZVAL_COPY(&fn_zv, &callback.function_name);
	setRefCount(registry);
	zend_hash_str_update(Z_ARRVAL_P(registry), ZSTR_VAL(field), ZSTR_LEN(field), &fn_zv);

	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_validate::filter($method, $args)
 */
PHP_METHOD(gene_validate, filter)
{
	zval *self = getThis(), *key = NULL, *data = NULL, *args = NULL;
	zend_string *method = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "S|z", &method, &args) == FAILURE) {
		return;
	}

	key = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_KEY), 1, NULL);
	if (!key || Z_TYPE_P(key) != IS_STRING) {
		php_error_docref(NULL, E_WARNING, "Please call the name method in the first place.");
		RETURN_ZVAL(self, 1, 0);
	}

	zval fieldArr;
	gene_split_comma(Z_STRVAL_P(key), Z_STRLEN_P(key), &fieldArr);
	if (Z_TYPE(fieldArr) == IS_ARRAY) {
		zval *val = NULL, *key_one = NULL;
		data = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_DATA), 1, NULL);
		if (data && Z_TYPE_P(data) == IS_ARRAY) {
			/* [GENE_FIX:2026-08-24] Separate the data array before in-place
			 * mutation. init()/__construct() store the caller's array via
			 * zend_update_property (addref only), so the property and the
			 * caller's variable share the same HashTable (refcount >= 2).
			 * Modifying it without SEPARATE_ARRAY trips HT_ASSERT_RC1(ht)
			 * (GC_REFCOUNT(ht) == 1) inside zend_hash_str_update, which
			 * aborts the worker under PHP debug builds / Swoole. Every
			 * other mutating method (skipOnEmpty, sometimes, addValidator,
			 * ...) already calls setRefCount() first; filter() was the
			 * odd one out. */
			setRefCount(data);
			ZEND_HASH_FOREACH_VAL(Z_ARRVAL(fieldArr), key_one) {
				if ((val = zend_hash_str_find(Z_ARRVAL_P(data), Z_STRVAL_P(key_one), Z_STRLEN_P(key_one))) != NULL) {
					zval ret;
					gene_factory_function_call(ZSTR_VAL(method), val, args, &ret);
					Z_TRY_ADDREF(ret);
					zend_hash_str_update(Z_ARRVAL_P(data),  Z_STRVAL_P(key_one), Z_STRLEN_P(key_one), &ret);
					zval_ptr_dtor(&ret);
				}
			}ZEND_HASH_FOREACH_END();
		}
	}
	zval_ptr_dtor(&fieldArr);

	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public static gene_validate::extend($rule, callable $fn)
 * [GENE_FEATURE:2026-07-30 F5] User-land rule registry. Rules are looked up
 * before the built-in rule_* table in validCheck(), opening the closed
 * built-in rule set. The callable receives ($value, ...$args) and must
 * return bool (false = validation failed). Registry lifetime mirrors
 * fn_cache: per-request in FPM, worker-scope in Swoole (register once at
 * bootstrap / onWorkerStart).
 */
PHP_METHOD(gene_validate, extend)
{
	zend_string *rule = NULL;
	zend_fcall_info callback;
	zend_fcall_info_cache fci_cache = empty_fcall_info_cache;
	zval fn_zv;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "Sf", &rule, &callback, &fci_cache) == FAILURE) {
		return;
	}
	if (!rule || ZSTR_LEN(rule) == 0) {
		php_error_docref(NULL, E_WARNING, "Validate::extend rule name must not be empty.");
		RETURN_FALSE;
	}
	if (!GENE_G(validate_ext)) {
		ALLOC_HASHTABLE(GENE_G(validate_ext));
		zend_hash_init(GENE_G(validate_ext), 8, NULL, ZVAL_PTR_DTOR, 0);
	}
	ZVAL_COPY(&fn_zv, &callback.function_name);
	zend_hash_update(GENE_G(validate_ext), rule, &fn_zv);
	RETURN_TRUE;
}
/* }}} */

/*
 * {{{ public gene_validate::addValidator($name, $callback, $msg)
 */
PHP_METHOD(gene_validate, addValidator)
{
	zval *self = getThis(), *closure = NULL, *val = NULL, *msg = NULL;
	zend_string *name = NULL;
	zend_fcall_info callback;
	zend_fcall_info_cache fci_cache = empty_fcall_info_cache;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "Sfz", &name, &callback, &fci_cache, &msg) == FAILURE) {
		return;
	}

	closure = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_CLOSURE), 1, NULL);
	if (closure && Z_TYPE_P(closure) == IS_ARRAY) {
		val = zend_hash_find(Z_ARRVAL_P(closure), name);
		if (val == NULL) {
			zval val_tmp;
			array_init(&val_tmp);
			Z_TRY_ADDREF(callback.function_name);
			add_assoc_zval_ex(&val_tmp, "func", 4, &callback.function_name);
			Z_TRY_ADDREF_P(msg);
			add_assoc_zval_ex(&val_tmp, "msg", 3, msg);
			Z_TRY_ADDREF(val_tmp);
			setRefCount(closure);
			zend_hash_update(Z_ARRVAL_P(closure), name, &val_tmp);
			zval_ptr_dtor(&val_tmp);
		}
	}
	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_validate::__call($methord, $args)
 */
PHP_METHOD(gene_validate, __call) {
	zval *self = getThis(), *val = NULL, *key = NULL, *config = NULL, *keyArr = NULL, *listArr = NULL, *methodArr = NULL;
	zend_string *method = NULL;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "Sz", &method, &val) == FAILURE) {
		return;
	}

	zend_update_property_str(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_METHOD), method);
	key = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_KEY), 1, NULL);
	if (!key || Z_TYPE_P(key) != IS_STRING) {
		php_error_docref(NULL, E_WARNING, "Please call the name method in the first place.");
		RETURN_ZVAL(self, 1, 0);
	}

	config = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_CONFIG), 1, NULL);

	if ((keyArr = zend_hash_str_find(Z_ARRVAL_P(config), Z_STRVAL_P(key), Z_STRLEN_P(key))) == NULL) {
		zval keyArr_tmp;
		array_init(&keyArr_tmp);
		Z_TRY_ADDREF(keyArr_tmp);
		setRefCount(config);
		zend_hash_str_update(Z_ARRVAL_P(config), Z_STRVAL_P(key), Z_STRLEN_P(key), &keyArr_tmp);
		zval_ptr_dtor(&keyArr_tmp);
		keyArr = zend_hash_str_find(Z_ARRVAL_P(config), Z_STRVAL_P(key), Z_STRLEN_P(key));
	}

	if ((listArr = zend_hash_str_find(Z_ARRVAL_P(keyArr), "list", 4)) == NULL) {
		zval listArr_tmp;
		array_init(&listArr_tmp);
		Z_TRY_ADDREF(listArr_tmp);
		setRefCount(keyArr);
		zend_hash_str_update(Z_ARRVAL_P(keyArr), "list", 4, &listArr_tmp);
		zval_ptr_dtor(&listArr_tmp);
		listArr = zend_hash_str_find(Z_ARRVAL_P(keyArr), "list", 4);
	}

	if ((methodArr = zend_hash_find(Z_ARRVAL_P(listArr), method)) == NULL) {
		zval methodArr_tmp;
		array_init(&methodArr_tmp);
		Z_TRY_ADDREF_P(val);
		add_assoc_zval_ex(&methodArr_tmp, "args", 4, val);
		Z_TRY_ADDREF(methodArr_tmp);
		setRefCount(listArr);
		zend_hash_update(Z_ARRVAL_P(listArr),  method, &methodArr_tmp);
		zval_ptr_dtor(&methodArr_tmp);
	}

	RETURN_ZVAL(self, 1, 0);
}
/* }}} */


/*
 * {{{ public gene_validate::msg($msg)
 */
PHP_METHOD(gene_validate, msg)
{
	zval *self = getThis(), *key = NULL, *config = NULL, *method = NULL, *keyArr = NULL, *listArr = NULL, *methodArr = NULL, *msg = NULL;

	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z", &msg) == FAILURE) {
		return;
	}

	key = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_KEY), 1, NULL);
	if (!key || Z_TYPE_P(key) != IS_STRING) {
		php_error_docref(NULL, E_WARNING, "Please call the name method in the first place");
		RETURN_ZVAL(self, 1, 0);
	}

	config = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_CONFIG), 1, NULL);

	if ((keyArr = zend_hash_str_find(Z_ARRVAL_P(config), Z_STRVAL_P(key), Z_STRLEN_P(key))) == NULL) {
		zval keyArr_tmp;
		array_init(&keyArr_tmp);
		Z_TRY_ADDREF(keyArr_tmp);
		setRefCount(config);
		zend_hash_str_update(Z_ARRVAL_P(config), Z_STRVAL_P(key), Z_STRLEN_P(key), &keyArr_tmp);
		zval_ptr_dtor(&keyArr_tmp);
		keyArr = zend_hash_str_find(Z_ARRVAL_P(config), Z_STRVAL_P(key), Z_STRLEN_P(key));
	}

	method = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_METHOD), 1, NULL);
	if (method && Z_TYPE_P(method) == IS_NULL) {
		if (zend_hash_str_exists(Z_ARRVAL_P(keyArr), "msg", 3) == 0) {
			Z_TRY_ADDREF_P(msg);
			setRefCount(keyArr);
			zend_hash_str_update(Z_ARRVAL_P(keyArr), "msg", 3, msg);
		}
	} else {
		if ((listArr = zend_hash_str_find(Z_ARRVAL_P(keyArr), "list", 4)) == NULL) {
			zval listArr_tmp;
			array_init(&listArr_tmp);
			Z_TRY_ADDREF(listArr_tmp);
			setRefCount(keyArr);
			zend_hash_str_update(Z_ARRVAL_P(keyArr), "list", 4, &listArr_tmp);
			zval_ptr_dtor(&listArr_tmp);
			listArr = zend_hash_str_find(Z_ARRVAL_P(keyArr), "list", 4);
		}

		if ((methodArr = zend_hash_str_find(Z_ARRVAL_P(listArr), Z_STRVAL_P(method), Z_STRLEN_P(method))) == NULL) {
			zval methodArr_tmp;
			array_init(&methodArr_tmp);
			Z_TRY_ADDREF_P(msg);
			add_assoc_zval_ex(&methodArr_tmp, "msg", 3, msg);
			Z_TRY_ADDREF(methodArr_tmp);
			setRefCount(listArr);
			zend_hash_str_update(Z_ARRVAL_P(listArr), Z_STRVAL_P(method), Z_STRLEN_P(method), &methodArr_tmp);
			zval_ptr_dtor(&methodArr_tmp);
		} else {
			if (zend_hash_str_exists(Z_ARRVAL_P(methodArr), "msg", 3) == 0) {
				Z_TRY_ADDREF_P(msg);
				zend_hash_str_update(Z_ARRVAL_P(methodArr), "msg", 3, msg);
			}
		}
	}

	RETURN_ZVAL(self, 1, 0);
}
/* }}} */

typedef struct { const char *name; const char *desc; } gene_validate_msg_entry;
static const gene_validate_msg_entry gene_validate_msgs[] = {
	{"date",     "Please input the correct date"},
	{"datetime", "Please input the correct time"},
	{"digit",    "Please enter a string Numbers"},
	{"email",    "Please enter the correct email address"},
	{"equal",    "Please enter the same value as %s"},
	{"equals",   "Please enter a same value"},
	{"in",       "The field value is not allowed within the input range"},
	{"int",      "Please enter an integer"},
	{"ip",       "Please input the correct IP address"},
	{"length",   "The length of the string of mistakes"},
	{"match",    "Value is not in conformity with the regular expression"},
	{"max",      "Please enter a value less than %s"},
	{"min",      "Please enter a value greater than %s"},
	{"mobile",   "Please enter the correct phone number"},
	{"number",   "Please enter the Numbers"},
	{"range",    "Please input greater than %s, less than the value of %s"},
	{"required", "This field is required"},
	{"size",     "The array size error"},
	{"string",   "Please enter a string"},
	{"url",      "Please input the correct url"},
};
#define GENE_VALIDATE_MSG_COUNT (sizeof(gene_validate_msgs) / sizeof(gene_validate_msgs[0]))

char *getErrorMsg(char *method) {
	int lo = 0, hi = GENE_VALIDATE_MSG_COUNT - 1;
	while (lo <= hi) {
		int mid = (lo + hi) >> 1;
		int cmp = strcmp(method, gene_validate_msgs[mid].name);
		if (cmp == 0) return (char *)gene_validate_msgs[mid].desc;
		if (cmp < 0) hi = mid - 1;
		else lo = mid + 1;
	}
	return "Validation error";
}

int validCheck(zval *self, zval *date_field, zval *rules, int is_group) {
	int isValid = 1;
	zval *list = NULL;
	list = zend_hash_str_find(Z_ARRVAL_P(rules), "list", 4);
	if (list && Z_TYPE_P(list) == IS_ARRAY) {
		zval *value = NULL, *closure = NULL, *closure_arr = NULL, *data = NULL, *date_field_val = NULL, *values = NULL, *errors = NULL, *args = NULL;
		zend_string *method = NULL;
		closure = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_CLOSURE), 1, NULL);
		data = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_DATA), 1, NULL);
		if (data && Z_TYPE_P(data) == IS_ARRAY) {
			date_field_val = zend_hash_str_find(Z_ARRVAL_P(data), Z_STRVAL_P(date_field), Z_STRLEN_P(date_field));

			/* [GENE_FEATURE:2026-08-07] sometimes(): if a conditional guard
			 * is registered for this field, invoke it with the data array;
			 * a false return means skip all rules for this field. */
			zval *sometimes_reg = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_SOMETIMES), 1, NULL);
			if (sometimes_reg && Z_TYPE_P(sometimes_reg) == IS_ARRAY) {
				zval *guard_fn = zend_hash_str_find(Z_ARRVAL_P(sometimes_reg), Z_STRVAL_P(date_field), Z_STRLEN_P(date_field));
				if (guard_fn) {
					zval guard_ret;
					ZVAL_UNDEF(&guard_ret);
					gene_factory_function_call_1(guard_fn, data, NULL, &guard_ret);
					int proceed = (Z_TYPE(guard_ret) == IS_FALSE) ? 0 : 1;
					zval_ptr_dtor(&guard_ret);
					if (!proceed) {
						return isValid;
					}
				}
			}

			values = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_VALUE), 1, NULL);
			errors = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_ERROR), 1, NULL);

			ZEND_HASH_FOREACH_STR_KEY_VAL_IND(Z_ARRVAL_P(list), method, value) {
				if (!method) {
					/* Skip integer-keyed entries; rule names must be string. */
					continue;
				}
				if (!value || Z_TYPE_P(value) != IS_ARRAY) {
					continue;
				}
				args = zend_hash_str_find(Z_ARRVAL_P(value), "args", 4);

				if (closure && Z_TYPE_P(closure) == IS_ARRAY) {
					closure_arr = zend_hash_str_find(Z_ARRVAL_P(closure), ZSTR_VAL(method), ZSTR_LEN(method));
				}

				if (closure_arr && Z_TYPE_P(closure_arr) == IS_ARRAY) {
					zval *func = NULL, *msg = NULL;
					func = zend_hash_str_find(Z_ARRVAL_P(closure_arr), "func", 4);
					if (func) {
						zval ret;
						if (date_field_val) {
							gene_factory_function_call_1(func, date_field_val, NULL, &ret);
						} else {
							gene_factory_function_call_1(func, NULL, NULL, &ret);
						}
						if (Z_TYPE(ret) == IS_FALSE) {
							setRefCount(values);
							zend_hash_str_del(Z_ARRVAL_P(values), Z_STRVAL_P(date_field), Z_STRLEN_P(date_field));
							msg = zend_hash_str_find(Z_ARRVAL_P(value), "msg", 3);
							if (msg == NULL) {
								msg = zend_hash_str_find(Z_ARRVAL_P(rules), "msg", 3);
							}
							if (msg == NULL) {
								msg = zend_hash_str_find(Z_ARRVAL_P(closure_arr), "msg", 3);
							}
							if (msg) {
								Z_TRY_ADDREF_P(msg);
								setRefCount(errors);
								zend_hash_str_update(Z_ARRVAL_P(errors), Z_STRVAL_P(date_field), Z_STRLEN_P(date_field), msg);
							}
							isValid = 0;
							/* [GENE_FEATURE:2026-08-07] bail(): in group mode
							 * also stop at the first failing rule. */
							if (is_group == 0 || gene_validate_bail_enabled(self)) {
								zval_ptr_dtor(&ret);
								return isValid;
							}
						} else {
							if (date_field_val && zend_hash_str_exists(Z_ARRVAL_P(errors), Z_STRVAL_P(date_field), Z_STRLEN_P(date_field)) == 0) {
								Z_TRY_ADDREF_P(date_field_val);
								setRefCount(values);
								zend_hash_str_update(Z_ARRVAL_P(values), Z_STRVAL_P(date_field), Z_STRLEN_P(date_field), date_field_val);
							}
						}
						zval_ptr_dtor(&ret);
					}
				} else {
					char name_buf[64];
					size_t name_len = 0;
					int name_n = snprintf(name_buf, sizeof(name_buf), "rule_%s", ZSTR_VAL(method));
					/* [GENE_FEATURE:2026-07-30 F5] User-registered rules
					 * (Validate::extend) take precedence over the built-in
					 * rule_* table. */
					zval *ext_fn = GENE_G(validate_ext)
						? zend_hash_find(GENE_G(validate_ext), method) : NULL;
					if (name_n < 0 || (size_t)name_n >= sizeof(name_buf)) {
						php_error_docref(NULL, E_WARNING, "Validate rule name too long: %s", ZSTR_VAL(method));
						continue;
					}
					name_len = (size_t)name_n;
					if (ext_fn || zend_hash_str_exists(&(Z_OBJCE_P(self)->function_table), name_buf, name_len)) {
						zval ret, *msg = NULL;
						if (ext_fn) {
							/* fn($value, ...$args) -> bool */
							gene_factory_function_call_1(ext_fn, date_field_val, args, &ret);
						} else {
							gene_factory_call(self, name_buf, name_len, args, &ret);
						}
						if (Z_TYPE(ret) == IS_FALSE) {
							setRefCount(values);
							zend_hash_str_del(Z_ARRVAL_P(values), Z_STRVAL_P(date_field), Z_STRLEN_P(date_field));
							msg = zend_hash_str_find(Z_ARRVAL_P(value), "msg", 3);
							if (msg == NULL) {
								msg = zend_hash_str_find(Z_ARRVAL_P(rules), "msg", 3);
							}
							if (msg == NULL) {
								zval tmp_msg;
								gene_vsprintf(getErrorMsg(ZSTR_VAL(method)), args, &tmp_msg);
								Z_TRY_ADDREF(tmp_msg);
								setRefCount(errors);
								zend_hash_str_update(Z_ARRVAL_P(errors), Z_STRVAL_P(date_field), Z_STRLEN_P(date_field), &tmp_msg);
								zval_ptr_dtor(&tmp_msg);
							} else {
								Z_TRY_ADDREF_P(msg);
								setRefCount(errors);
								zend_hash_str_update(Z_ARRVAL_P(errors), Z_STRVAL_P(date_field), Z_STRLEN_P(date_field), msg);
							}
							isValid = 0;
							/* [GENE_FEATURE:2026-08-07] bail(): in group mode
							 * also stop at the first failing rule. */
							if (is_group == 0 || gene_validate_bail_enabled(self)) {
								zval_ptr_dtor(&ret);
								return isValid;
							}
						} else {
							if (date_field_val && zend_hash_str_exists(Z_ARRVAL_P(errors), Z_STRVAL_P(date_field), Z_STRLEN_P(date_field)) == 0) {
								Z_TRY_ADDREF_P(date_field_val);
								setRefCount(values);
								zend_hash_str_update(Z_ARRVAL_P(values), Z_STRVAL_P(date_field), Z_STRLEN_P(date_field), date_field_val);
							}
						}
						zval_ptr_dtor(&ret);
					} else {
						php_error_docref(NULL, E_WARNING, "Executed method:%s does not exist.", ZSTR_VAL(method));
					}
				}
			}ZEND_HASH_FOREACH_END();
		}
	}
	return isValid;
}
/*
 * {{{ public gene_validate::valid()
 */
PHP_METHOD(gene_validate, valid)
{
	zval *self = getThis(), *config = NULL, *field = NULL, *field_value = NULL;

	config = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_CONFIG), 1, NULL);
	if (config && Z_TYPE_P(config) == IS_ARRAY) {
		zval *rules = NULL, *skip = NULL;
		zend_string *key = NULL;

		ZEND_HASH_FOREACH_STR_KEY_VAL_IND(Z_ARRVAL_P(config), key, rules) {
			zval fieldArr;
				gene_split_comma(ZSTR_VAL(key), ZSTR_LEN(key), &fieldArr);
			if (Z_TYPE(fieldArr) == IS_ARRAY) {
				zval *v = NULL;
				ZEND_HASH_FOREACH_VAL(Z_ARRVAL(fieldArr), v) {
					zend_update_property_string(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_FIELD), Z_STRVAL_P(v));
					skip = zend_hash_str_find(Z_ARRVAL_P(rules), "skip", 4);
					if (skip && Z_TYPE_P(skip) == IS_TRUE && required (self) == 0) {
						continue;
					}
					if (validCheck(self, v, rules, 0) == 0) {
						zval_ptr_dtor(&fieldArr);
						RETURN_FALSE;
					}
				}ZEND_HASH_FOREACH_END();
			}
			zval_ptr_dtor(&fieldArr);

		}ZEND_HASH_FOREACH_END();
	}

	RETURN_TRUE;
}
/* }}} */


/*
 * {{{ public gene_validate::groupValid()
 */
PHP_METHOD(gene_validate, groupValid)
{
	zval *self = getThis(), *config = NULL, *field = NULL, *field_value = NULL;
	int isValid = 1;
	config = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_CONFIG), 1, NULL);
	if (config && Z_TYPE_P(config) == IS_ARRAY) {
		zval *rules = NULL, *skip = NULL;
		zend_string *key = NULL;

		ZEND_HASH_FOREACH_STR_KEY_VAL_IND(Z_ARRVAL_P(config), key, rules) {
			zval fieldArr;
				gene_split_comma(ZSTR_VAL(key), ZSTR_LEN(key), &fieldArr);
			if (Z_TYPE(fieldArr) == IS_ARRAY) {
				zval *v = NULL;
				ZEND_HASH_FOREACH_VAL(Z_ARRVAL(fieldArr), v) {
					zend_update_property_string(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_FIELD), Z_STRVAL_P(v));
					skip = zend_hash_str_find(Z_ARRVAL_P(rules), "skip", 4);
					if (skip && Z_TYPE_P(skip) == IS_TRUE && required (self) == 0) {
						continue;
					}
					if (validCheck(self, v, rules, 1) == 0) {
						isValid = 0;
					}
				}ZEND_HASH_FOREACH_END();
			}
			zval_ptr_dtor(&fieldArr);

		}ZEND_HASH_FOREACH_END();
	}

	if (isValid) {
		RETURN_TRUE;
	}
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ public gene_validate::getValue($field)
 */
PHP_METHOD(gene_validate, getValue)
{
	zval *self = getThis(), *value = NULL, *field = NULL, *field_value = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|z", &field) == FAILURE) {
		return;
	}

	value = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_VALUE), 1, NULL);
	if (value && Z_TYPE_P(value) == IS_NULL) {
		RETURN_NULL();
	}

	if (field && Z_TYPE_P(field) == IS_STRING) {
		if ((field_value = zend_hash_str_find(Z_ARRVAL_P(value), Z_STRVAL_P(field), Z_STRLEN_P(field))) != NULL) {
			RETURN_ZVAL(field_value, 1, 0);
		}
	}
	RETURN_ZVAL(value, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_validate::error()
 */
PHP_METHOD(gene_validate, error)
{
	zval *self = getThis(), *error = NULL;

	error = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_ERROR), 1, NULL);
	if (error && Z_TYPE_P(error) != IS_ARRAY) {
		RETURN_NULL();
	}

	zval *v = NULL;
	ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(error), v) {
		RETURN_ZVAL(v, 1, 0);
		break;
	}ZEND_HASH_FOREACH_END();

	RETURN_NULL();
}
/* }}} */

/*
 * {{{ public gene_validate::getError($field)
 */
PHP_METHOD(gene_validate, getError)
{
	zval *self = getThis(), *error = NULL, *field = NULL, *field_value = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|z", &field) == FAILURE) {
		return;
	}

	error = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_ERROR), 1, NULL);
	if (error && Z_TYPE_P(error) == IS_NULL) {
		RETURN_NULL();
	}

	if (field && Z_TYPE_P(field) == IS_STRING) {
		if ((field_value = zend_hash_str_find(Z_ARRVAL_P(error), Z_STRVAL_P(field), Z_STRLEN_P(field))) != NULL) {
			RETURN_ZVAL(field_value, 1, 0);
		}
	}
	RETURN_ZVAL(error, 1, 0);
}
/* }}} */

/*
 * {{{ public gene_validate::rule_required()
 */
PHP_METHOD(gene_validate, rule_required)
{
	zval *self = getThis();
	if (required (self)) {
		RETURN_TRUE;
	}
	RETURN_FALSE;
}
/* }}} */

zval *getFieldVal(zval *self) {
	zval * field = NULL, *data = NULL;
	field = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_FIELD), 1, NULL);

	if (!field || Z_TYPE_P(field) != IS_STRING) {
		php_error_docref(NULL, E_WARNING, "Please call the name method in the first place.");
		return NULL;
	}
	data = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_DATA), 1, NULL);
	if (data && Z_TYPE_P(data) != IS_ARRAY) {
		return NULL;
	}
	return zend_hash_str_find(Z_ARRVAL_P(data), Z_STRVAL_P(field), Z_STRLEN_P(field));
}

zval *getFieldVal_1(zval *self, zval *field) {
	zval *data = NULL;
	data = zend_read_property(gene_validate_ce, gene_strip_obj(self), ZEND_STRL(GENE_VALIDATE_DATA), 1, NULL);

	if (data && Z_TYPE_P(data) != IS_ARRAY) {
		return NULL;
	}
	return zend_hash_str_find(Z_ARRVAL_P(data), Z_STRVAL_P(field), Z_STRLEN_P(field));
}

/*
 * {{{ public gene_validate::rule_match($regex)
 */
PHP_METHOD(gene_validate, rule_match)
{
	zval *self = getThis(), *regex = NULL, *val = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z", &regex) == FAILURE) {
		return;
	}

	if ((val = getFieldVal(self)) == NULL) {
		RETURN_FALSE;
	}
	zval retval;
	gene_preg_match(regex, val, &retval);
	if (Z_TYPE(retval) == IS_LONG && Z_LVAL(retval) > 0) {
		RETURN_TRUE;
	}
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ public gene_validate::rule_max($max)
 */
PHP_METHOD(gene_validate, rule_max)
{
	zval *self = getThis(), *val = NULL;
	zend_long max = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "l", &max) == FAILURE) {
		return;
	}

	if ((val = getFieldVal(self)) == NULL) {
		RETURN_FALSE;
	}

	if (compareSizeMax(val, max)) {
		RETURN_TRUE;
	}
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ public gene_validate::rule_min($min)
 */
PHP_METHOD(gene_validate, rule_min)
{
	zval *self = getThis(), *val = NULL;
	zend_long min = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "l", &min) == FAILURE) {
		return;
	}

	if ((val = getFieldVal(self)) == NULL) {
		RETURN_FALSE;
	}

	if (compareSizeMin(val, min)) {
		RETURN_TRUE;
	}
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ public gene_validate::rule_range($min, $max)
 */
PHP_METHOD(gene_validate, rule_range)
{
	zval *self = getThis(), *val = NULL;
	zend_long min = 0, max = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "ll", &min, &max) == FAILURE) {
		return;
	}

	if ((val = getFieldVal(self)) == NULL) {
		RETURN_FALSE;
	}

	if (compareSizeMin(val, min) && compareSizeMax(val, max)) {
		RETURN_TRUE;
	}
	RETURN_FALSE;
}
/* }}} */


/*
 * {{{ public gene_validate::rule_length($min, $max)
 */
PHP_METHOD(gene_validate, rule_length)
{
	zval *self = getThis(), *val = NULL;
	zend_long min = 0, max = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "ll", &min, &max) == FAILURE) {
		return;
	}

	if ((val = getFieldVal(self)) == NULL) {
		RETURN_FALSE;
	}

	if (Z_TYPE_P(val) != IS_STRING) {
		RETURN_FALSE;
	}

	zval ret;
	gene_mb_strlen(val, "UTF8", &ret);
	if (Z_TYPE(ret) == IS_LONG && Z_LVAL(ret) >= min && Z_LVAL(ret) <= max) {
		zval_ptr_dtor(&ret);
		RETURN_TRUE;
	}
	zval_ptr_dtor(&ret);
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ public gene_validate::rule_size($min, $max)
 */
PHP_METHOD(gene_validate, rule_size)
{
	zval *self = getThis(), *val = NULL;
	zend_long min = 0, max = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "ll", &min, &max) == FAILURE) {
		return;
	}

	if ((val = getFieldVal(self)) == NULL) {
		RETURN_FALSE;
	}

	if (Z_TYPE_P(val) != IS_ARRAY) {
		RETURN_FALSE;
	}

	uint32_t num = zend_hash_num_elements(Z_ARRVAL_P(val));
	if (num >= min && num <= max) {
		RETURN_TRUE;
	}
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ public gene_validate::rule_in()
 */
PHP_METHOD(gene_validate, rule_in)
{
	zval *self = getThis(), *list = NULL, *val = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z", &list) == FAILURE) {
		return;
	}

	if ((val = getFieldVal(self)) == NULL) {
		RETURN_FALSE;
	}

	if (Z_TYPE_P(list) != IS_ARRAY) {
		RETURN_FALSE;
	}

	zval ret;
	gene_in_array(val, list, &ret);
	if (Z_TYPE(ret) == IS_TRUE) {
		zval_ptr_dtor(&ret);
		RETURN_TRUE;
	}
	zval_ptr_dtor(&ret);
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ public gene_validate::rule_url($flags)
 */
PHP_METHOD(gene_validate, rule_url)
{
	zval *self = getThis(), *val = NULL;
	zend_long flags_l = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|l", &flags_l) == FAILURE) {
		return;
	}

	if ((val = getFieldVal(self)) == NULL) {
		RETURN_FALSE;
	}

	if (Z_TYPE_P(val) != IS_STRING || !gene_view_url_allowed(Z_STRVAL_P(val), Z_STRLEN_P(val)) ||
		(strncasecmp(Z_STRVAL_P(val), "http://", 7) && strncasecmp(Z_STRVAL_P(val), "https://", 8))) {
		RETURN_FALSE;
	}
	zval retval;
	if (flags_l > 0) {
		gene_filter(val, 273, flags_l, &retval);
	} else {
		gene_filter(val, 273, 131072, &retval);
	}
	if (Z_TYPE(retval) == IS_FALSE) {
		zval_ptr_dtor(&retval);
		RETURN_FALSE;
	}
	zval_ptr_dtor(&retval);
	RETURN_TRUE;
}
/* }}} */

/*
 * {{{ public gene_validate::rule_email()
 */
PHP_METHOD(gene_validate, rule_email)
{
	zval *self = getThis(), *val = NULL;

	if ((val = getFieldVal(self)) == NULL) {
		RETURN_FALSE;
	}

	zval retval;
	gene_filter(val, 274, 0, &retval);
	if (Z_TYPE(retval) == IS_FALSE) {
		zval_ptr_dtor(&retval);
		RETURN_FALSE;
	}
	zval_ptr_dtor(&retval);
	RETURN_TRUE;
}
/* }}} */

/*
 * {{{ public gene_validate::rule_ip()
 */
PHP_METHOD(gene_validate, rule_ip)
{
	zval *self = getThis(), *val = NULL;

	if ((val = getFieldVal(self)) == NULL) {
		RETURN_FALSE;
	}

	if (Z_TYPE_P(val) != IS_STRING) {
		RETURN_FALSE;
	}

	zval ipint;
	gene_factory_call_2("ip2long", val, &ipint);
	if (Z_TYPE(ipint) != IS_LONG) {
		zval_ptr_dtor(&ipint);
		RETURN_FALSE;
	}

	zval ipstr;
	gene_factory_call_2("long2ip", &ipint, &ipstr);
	if (Z_TYPE(ipstr) != IS_STRING) {
		zval_ptr_dtor(&ipstr);
		zval_ptr_dtor(&ipint);
		RETURN_FALSE;
	}

	if (strcmp(Z_STRVAL_P(val), Z_STRVAL(ipstr)) == 0) {;
		zval_ptr_dtor(&ipstr);
		zval_ptr_dtor(&ipint);
		RETURN_TRUE;
	}
	zval_ptr_dtor(&ipstr);
	zval_ptr_dtor(&ipint);
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ public gene_validate::rule_mobile()
 */
PHP_METHOD(gene_validate, rule_mobile)
{
	zval *self = getThis(), *val = NULL;

	if ((val = getFieldVal(self)) == NULL) {
		RETURN_FALSE;
	}

	if (Z_TYPE_P(val) == IS_STRING) {
		int m = gene_match_mobile(Z_STRVAL_P(val), Z_STRLEN_P(val));
		if (m >= 0) RETURN_BOOL(m);
	}
	zval retval;
	gene_preg_match_str(GENE_VALIDATE_MOBILE, val, &retval);
	if (Z_TYPE(retval) == IS_LONG && Z_LVAL(retval) > 0) {
		zval_ptr_dtor(&retval);
		RETURN_TRUE;
	}
	zval_ptr_dtor(&retval);
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ public gene_validate::rule_date()
 */
PHP_METHOD(gene_validate, rule_date)
{
	zval *self = getThis(), *val = NULL;

	if ((val = getFieldVal(self)) == NULL) {
		RETURN_FALSE;
	}

	if (Z_TYPE_P(val) == IS_STRING) {
		int m = gene_match_date(Z_STRVAL_P(val), Z_STRLEN_P(val));
		if (m >= 0) RETURN_BOOL(m);
	}
	zval retval;
	gene_preg_match_str(GENE_VALIDATE_DATE, val, &retval);
	if (Z_TYPE(retval) == IS_LONG && Z_LVAL(retval) > 0) {
		zval_ptr_dtor(&retval);
		RETURN_TRUE;
	}
	zval_ptr_dtor(&retval);
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ public gene_validate::rule_datetime()
 */
PHP_METHOD(gene_validate, rule_datetime)
{
	zval *self = getThis(), *val = NULL;
	char *format_str = NULL;
	size_t format_str_len = 0;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "|s", &format_str, &format_str_len) == FAILURE) {
		return;
	}

	if ((val = getFieldVal(self)) == NULL) {
		RETURN_FALSE;
	}

	if (Z_TYPE_P(val) != IS_STRING) {
		RETURN_FALSE;
	}

	zval time;
	gene_factory_call_2("strtotime", val, &time);
	if (Z_TYPE(time) != IS_LONG) {
		zval_ptr_dtor(&time);
		RETURN_FALSE;
	}

	zval format;
	if (format_str_len > 0) {
		ZVAL_STRING(&format, format_str);
	} else {
		ZVAL_STRING(&format, "Y-m-d H:i:s");
	}
	zval datetime;
	gene_date(&format, &time, &datetime);
	if (strcmp(Z_STRVAL_P(val), Z_STRVAL(datetime)) == 0) {
		zval_ptr_dtor(&datetime);
		zval_ptr_dtor(&format);
		zval_ptr_dtor(&time);
		RETURN_TRUE;
	}
	zval_ptr_dtor(&datetime);
	zval_ptr_dtor(&format);
	zval_ptr_dtor(&time);
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ public gene_validate::rule_number()
 */
PHP_METHOD(gene_validate, rule_number)
{
	zval *self = getThis(), *val = NULL;

	if ((val = getFieldVal(self)) == NULL) {
		RETURN_FALSE;
	}

	if (Z_TYPE_P(val) == IS_LONG || Z_TYPE_P(val) == IS_DOUBLE) {
		RETURN_TRUE;
	}
	if (Z_TYPE_P(val) == IS_STRING) {
		zend_long lval;
		double dval;
		if (is_numeric_string(Z_STRVAL_P(val), Z_STRLEN_P(val), &lval, &dval, 0) != 0) {
			RETURN_TRUE;
		}
	}
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ public gene_validate::rule_int()
 */
PHP_METHOD(gene_validate, rule_int)
{
	zval *self = getThis(), *val = NULL;

	if ((val = getFieldVal(self)) == NULL) {
		RETURN_FALSE;
	}

	if (Z_TYPE_P(val) == IS_LONG) {
		RETURN_TRUE;
	}
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ public gene_validate::rule_digit()
 */
PHP_METHOD(gene_validate, rule_digit)
{
	zval *self = getThis(), *val = NULL;

	if ((val = getFieldVal(self)) == NULL) {
		RETURN_FALSE;
	}

	if (Z_TYPE_P(val) == IS_LONG) {
		RETURN_TRUE;
	}
	if (Z_TYPE_P(val) == IS_STRING && Z_STRLEN_P(val) > 0) {
		const char *s = Z_STRVAL_P(val);
		size_t i;
		for (i = 0; i < Z_STRLEN_P(val); i++) {
			if (s[i] < '0' || s[i] > '9') {
				RETURN_FALSE;
			}
		}
		RETURN_TRUE;
	}
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ public gene_validate::rule_string()
 */
PHP_METHOD(gene_validate, rule_string)
{
	zval *self = getThis(), *val = NULL;

	if ((val = getFieldVal(self)) == NULL) {
		RETURN_FALSE;
	}

	if (Z_TYPE_P(val) == IS_STRING) {
		RETURN_TRUE;
	}
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ public gene_validate::rule_equal()
 */
PHP_METHOD(gene_validate, rule_equal)
{
	zval *self = getThis(), *val = NULL, *name = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z", &name) == FAILURE) {
		return;
	}

	if ((val = getFieldVal(self)) == NULL) {
		RETURN_FALSE;
	}

	zval *nameVal = NULL;
	if ((nameVal = getFieldVal_1(self, name)) == NULL) {
		RETURN_FALSE;
	}

	if (Z_TYPE_P(val) != Z_TYPE_P(nameVal)) {
		RETURN_FALSE;
	}

	switch(Z_TYPE_P(val)) {
	case IS_NULL:
		RETURN_TRUE;
		break;
	case IS_TRUE:
		RETURN_TRUE;
		break;
	case IS_FALSE:
		RETURN_TRUE;
		break;
	case IS_LONG:
		if (Z_LVAL_P(val) == Z_LVAL_P(nameVal)) {
			RETURN_TRUE;
		}
		break;
	case IS_DOUBLE:
		if (Z_DVAL_P(val) == Z_DVAL_P(nameVal)) {
			RETURN_TRUE;
		}
		break;
	case IS_STRING:
		if (strcmp(Z_STRVAL_P(val), Z_STRVAL_P(nameVal)) == 0) {
			RETURN_TRUE;
		}
		break;
	}
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ public gene_validate::rule_equals()
 */
PHP_METHOD(gene_validate, rule_equals)
{
	zval *self = getThis(), *val = NULL, *value = NULL;
	if (zend_parse_parameters(ZEND_NUM_ARGS(), "z", &value) == FAILURE) {
		return;
	}

	if ((val = getFieldVal(self)) == NULL) {
		RETURN_FALSE;
	}

	if (Z_TYPE_P(val) != Z_TYPE_P(value)) {
		RETURN_FALSE;
	}

	switch(Z_TYPE_P(val)) {
	case IS_NULL:
		RETURN_TRUE;
		break;
	case IS_TRUE:
		RETURN_TRUE;
		break;
	case IS_FALSE:
		RETURN_TRUE;
		break;
	case IS_LONG:
		if (Z_LVAL_P(val) == Z_LVAL_P(value)) {
			RETURN_TRUE;
		}
		break;
	case IS_DOUBLE:
		if (Z_DVAL_P(val) == Z_DVAL_P(value)) {
			RETURN_TRUE;
		}
		break;
	case IS_STRING:
		if (strcmp(Z_STRVAL_P(val), Z_STRVAL_P(value)) == 0) {
			RETURN_TRUE;
		}
		break;
	}
	RETURN_FALSE;
}
/* }}} */

/*
 * {{{ gene_validate_methods
 */
const zend_function_entry gene_validate_methods[] = {
		PHP_ME(gene_validate, init, gene_validate_init, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, name, gene_validate_name, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, skipOnEmpty, gene_validate_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, bail, gene_validate_bail_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, sometimes, gene_validate_sometimes_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, filter, gene_validate_filter, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, extend, gene_validate_extend, ZEND_ACC_PUBLIC|ZEND_ACC_STATIC)
		PHP_ME(gene_validate, addValidator, gene_validate_addvalidator, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, msg, gene_validate_msg, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, valid, gene_validate_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, groupValid, gene_validate_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, error, gene_validate_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, getValue, gene_validate_get_value, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, getError, gene_validate_get_error, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_required, gene_validate_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_match, gene_validate_rule_match, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_max, gene_validate_rule_max, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_min, gene_validate_rule_min, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_range, gene_validate_rule_range, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_length, gene_validate_rule_length, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_size, gene_validate_rule_size, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_in, gene_validate_rule_in, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_url, gene_validate_rule_url, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_email, gene_validate_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_ip, gene_validate_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_mobile, gene_validate_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_date, gene_validate_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_datetime, gene_validate_rule_datetime, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_number, gene_validate_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_int, gene_validate_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_digit, gene_validate_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_string, gene_validate_void_arginfo, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_equal, gene_validate_rule_equal, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, rule_equals, gene_validate_rule_equals, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, __construct, gene_validate_construct, ZEND_ACC_PUBLIC)
		PHP_ME(gene_validate, __call, gene_validate_call_arginfo, ZEND_ACC_PUBLIC)
		{NULL, NULL, NULL}
};
/* }}} */


/*
 * {{{ GENE_MINIT_FUNCTION
 */
GENE_MINIT_FUNCTION(validate)
{
    zend_class_entry gene_validate;
    GENE_INIT_CLASS_ENTRY(gene_validate, "Gene_Validate", "Gene\\Validate", gene_validate_methods);
    gene_validate_ce = zend_register_internal_class(&gene_validate);
#if PHP_VERSION_ID >= 80200
    gene_validate_ce->ce_flags |= ZEND_ACC_ALLOW_DYNAMIC_PROPERTIES;
#endif


    zend_declare_property_null(gene_validate_ce, ZEND_STRL(GENE_VALIDATE_DATA), ZEND_ACC_PUBLIC);
    zend_declare_property_null(gene_validate_ce, ZEND_STRL(GENE_VALIDATE_KEY), ZEND_ACC_PUBLIC);
    zend_declare_property_null(gene_validate_ce, ZEND_STRL(GENE_VALIDATE_FIELD), ZEND_ACC_PUBLIC);
    zend_declare_property_null(gene_validate_ce, ZEND_STRL(GENE_VALIDATE_METHOD), ZEND_ACC_PUBLIC);
    zend_declare_property_null(gene_validate_ce, ZEND_STRL(GENE_VALIDATE_CONFIG), ZEND_ACC_PUBLIC);
    zend_declare_property_null(gene_validate_ce, ZEND_STRL(GENE_VALIDATE_VALUE), ZEND_ACC_PUBLIC);
    zend_declare_property_null(gene_validate_ce, ZEND_STRL(GENE_VALIDATE_ERROR), ZEND_ACC_PUBLIC);
    zend_declare_property_null(gene_validate_ce, ZEND_STRL(GENE_VALIDATE_CLOSURE), ZEND_ACC_PUBLIC);
    /* [GENE_FIX:2026-08-07] Declare the bail/sometimes properties added by
     * the 08-07 feature batch; without declarations they become dynamic
     * properties and a subclass __set() would intercept the writes. */
    zend_declare_property_bool(gene_validate_ce, ZEND_STRL(GENE_VALIDATE_BAIL), 0, ZEND_ACC_PUBLIC);
    zend_declare_property_null(gene_validate_ce, ZEND_STRL(GENE_VALIDATE_SOMETIMES), ZEND_ACC_PUBLIC);
	return SUCCESS;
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
