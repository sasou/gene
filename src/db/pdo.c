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
#include "ext/pdo/php_pdo_driver.h"
#include <math.h>

#include "../gene.h"
#include "../common/common.h"
#include "../orm/orm.h"
#include "../exception/exception.h"
#include "pdo.h"
#include "pool.h"

/* [GENE_PERF:2026-09-21 V3-3.2] Resolve the driver property slots once per
 * MINIT. The order must match gene_db_prop_id. A missing entry is a build-time
 * mistake (property renamed without updating this table), so assert loudly in
 * debug builds and keep offset 0 out of the picture by failing fast. */
void gene_db_prop_offsets_init(zend_class_entry *ce, uint32_t *offsets)
{
	static const char * const names[GENE_DB_PROP_N] = {
		"config", "pdo", "sql", "join", "where", "group",
		"having", "union", "order", "limit", "lock", "data", "pool"
	};
	int i;
	for (i = 0; i < GENE_DB_PROP_N; i++) {
		zend_property_info *info = zend_hash_str_find_ptr(&ce->properties_info, names[i], strlen(names[i]));
		ZEND_ASSERT(info != NULL && (info->flags & ZEND_ACC_STATIC) == 0);
		if (UNEXPECTED(info == NULL || (info->flags & ZEND_ACC_STATIC))) {
			zend_error_noreturn(E_CORE_ERROR, "Gene: Db property '%s' is not a declared instance property", names[i]);
		}
		offsets[i] = info->offset;
	}
}

zend_bool gene_db_valid_identifier(zend_string *name)
{
    size_t i;
    zend_bool segment = 0;
    if (!name || ZSTR_LEN(name) == 0 || ZSTR_LEN(name) > 128) return 0;
    for (i = 0; i < ZSTR_LEN(name); i++) {
        unsigned char c = (unsigned char) ZSTR_VAL(name)[i];
        if (c == '.') {
            if (!segment) return 0;
            segment = 0;
        } else if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                   (c >= '0' && c <= '9' && segment) || c == '_') {
            segment = 1;
        } else {
            return 0;
        }
    }
    return segment;
}

static zend_bool gene_db_join_type(zend_string *type, char *out, size_t out_size)
{
    static const char *allowed[] = {"INNER", "LEFT", "RIGHT", "CROSS", "FULL", "LEFT OUTER", "RIGHT OUTER", "FULL OUTER"};
    const char *src = type && ZSTR_LEN(type) ? ZSTR_VAL(type) : "INNER";
    size_t len = type && ZSTR_LEN(type) ? ZSTR_LEN(type) : sizeof("INNER") - 1;
    size_t i, j;
    if (len >= out_size) return 0;
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char) src[i];
        out[i] = (c >= 'a' && c <= 'z') ? (char) (c & ~0x20) : (char) c;
    }
    out[len] = '\0';
    for (j = 0; j < sizeof(allowed) / sizeof(allowed[0]); j++) {
        if (strcmp(out, allowed[j]) == 0) return 1;
    }
    return 0;
}

static void gene_db_append_property(zval *self, zend_class_entry *ce, const char *prop, size_t prop_len, smart_str *frag)
{
    zval *cur = zend_read_property(ce, gene_strip_obj(self), prop, prop_len, 1, NULL);
    smart_str out = {0};
    if (cur && Z_TYPE_P(cur) == IS_STRING) smart_str_appendl(&out, Z_STRVAL_P(cur), Z_STRLEN_P(cur));
    if (frag->s) smart_str_appendl(&out, ZSTR_VAL(frag->s), ZSTR_LEN(frag->s));
    smart_str_0(&out);
    zend_update_property_str(ce, gene_strip_obj(self), prop, prop_len, out.s);
    zend_string_release(out.s);
}

static void gene_db_insert_bind(zval *self, zend_class_entry *ce, const char *prop, size_t prop_len, zval *value, uint32_t position)
{
    zval *data = zend_read_property(ce, gene_strip_obj(self), prop, prop_len, 1, NULL);
    zval params, *current;
    uint32_t index = 0;
    array_init(&params);
    if (data && Z_TYPE_P(data) == IS_ARRAY) {
        ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(data), current) {
            zval copy;
            if (index++ == position) {
                ZVAL_COPY(&copy, value);
                add_next_index_zval(&params, &copy);
            }
            ZVAL_COPY(&copy, current);
            add_next_index_zval(&params, &copy);
        } ZEND_HASH_FOREACH_END();
    }
    if (index <= position) {
        zval copy;
        ZVAL_COPY(&copy, value);
        add_next_index_zval(&params, &copy);
    }
    zend_update_property(ce, gene_strip_obj(self), prop, prop_len, &params);
    zval_ptr_dtor(&params);
}

int gene_db_build_join_on(zval *self, zend_class_entry *ce, const char *join_prop, size_t join_prop_len, const char *data_prop, size_t data_prop_len, zend_string *table, zval *predicates, zend_string *type, char oq, char cq)
{
    smart_str frag = {0};
    char tbuf[16];
    zval *predicate;
    zend_bool first = 1;
    char *qt;
    uint32_t join_binds = 0, new_binds = 0;
    zval original_join, original_data;
    zval *current_join = zend_read_property(ce, gene_strip_obj(self), join_prop, join_prop_len, 1, NULL);
    zval *current_data = zend_read_property(ce, gene_strip_obj(self), data_prop, data_prop_len, 1, NULL);
    ZVAL_COPY(&original_join, current_join);
    ZVAL_COPY(&original_data, current_data);
    if (current_join && Z_TYPE_P(current_join) == IS_STRING) {
        size_t i;
        for (i = 0; i < Z_STRLEN_P(current_join); i++) if (Z_STRVAL_P(current_join)[i] == '?') join_binds++;
    }
    if (!predicates || Z_TYPE_P(predicates) != IS_ARRAY || zend_hash_num_elements(Z_ARRVAL_P(predicates)) == 0) {
        zend_throw_exception_ex(NULL, 0, "joinOn() predicates must be a non-empty array");
        zval_ptr_dtor(&original_join); zval_ptr_dtor(&original_data);
        return FAILURE;
    }
    if (!gene_db_join_type(type, tbuf, sizeof(tbuf))) {
        zend_throw_exception_ex(NULL, 0, "joinOn() has an invalid JOIN type");
        zval_ptr_dtor(&original_join); zval_ptr_dtor(&original_data);
        return FAILURE;
    }
    qt = gene_quote_table(ZSTR_VAL(table), oq, cq);
    smart_str_appendc(&frag, ' ');
    smart_str_appends(&frag, tbuf);
    smart_str_appends(&frag, " JOIN ");
    smart_str_appends(&frag, qt);
    smart_str_appends(&frag, " ON ");
    efree(qt);
    ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(predicates), predicate) {
        zval *left, *op, *column, *value;
        char *ql, *qr;
        zend_bool has_column, has_value;
        if (Z_TYPE_P(predicate) != IS_ARRAY || zend_hash_num_elements(Z_ARRVAL_P(predicate)) != 3) goto invalid;
        left = zend_hash_str_find(Z_ARRVAL_P(predicate), ZEND_STRL("left"));
        op = zend_hash_str_find(Z_ARRVAL_P(predicate), ZEND_STRL("op"));
        column = zend_hash_str_find(Z_ARRVAL_P(predicate), ZEND_STRL("column"));
        value = zend_hash_str_find(Z_ARRVAL_P(predicate), ZEND_STRL("value"));
        has_column = column != NULL;
        has_value = value != NULL;
        if (!left || Z_TYPE_P(left) != IS_STRING || !gene_db_valid_identifier(Z_STR_P(left)) ||
            !op || Z_TYPE_P(op) != IS_STRING || has_column == has_value) goto invalid;
        if (strcmp(Z_STRVAL_P(op), "=") && strcmp(Z_STRVAL_P(op), "!=") && strcmp(Z_STRVAL_P(op), ">") &&
            strcmp(Z_STRVAL_P(op), ">=") && strcmp(Z_STRVAL_P(op), "<") && strcmp(Z_STRVAL_P(op), "<=")) goto invalid;
        if (has_column && (Z_TYPE_P(column) != IS_STRING || !gene_db_valid_identifier(Z_STR_P(column)))) goto invalid;
        if (has_value && Z_TYPE_P(value) == IS_NULL && strcmp(Z_STRVAL_P(op), "=") && strcmp(Z_STRVAL_P(op), "!=")) goto invalid;
        if (!first) smart_str_appends(&frag, " AND ");
        ql = gene_quote_columns(Z_STRVAL_P(left), oq, cq);
        smart_str_appends(&frag, ql);
        efree(ql);
        if (has_column) {
            qr = gene_quote_columns(Z_STRVAL_P(column), oq, cq);
            smart_str_appendc(&frag, ' ');
            smart_str_appendl(&frag, Z_STRVAL_P(op), Z_STRLEN_P(op));
            smart_str_appendc(&frag, ' ');
            smart_str_appends(&frag, qr);
            efree(qr);
        } else if (Z_TYPE_P(value) == IS_NULL) {
            smart_str_appends(&frag, zend_string_equals_literal(Z_STR_P(op), "=") ? " IS NULL" : " IS NOT NULL");
        } else {
            smart_str_appendc(&frag, ' ');
            smart_str_appendl(&frag, Z_STRVAL_P(op), Z_STRLEN_P(op));
            smart_str_appends(&frag, " ?");
            gene_db_insert_bind(self, ce, data_prop, data_prop_len, value, join_binds + new_binds++);
        }
        first = 0;
        continue;
invalid:
        smart_str_free(&frag);
        zend_update_property(ce, gene_strip_obj(self), join_prop, join_prop_len, &original_join);
        zend_update_property(ce, gene_strip_obj(self), data_prop, data_prop_len, &original_data);
        zval_ptr_dtor(&original_join); zval_ptr_dtor(&original_data);
        zend_throw_exception_ex(NULL, 0, "joinOn() predicate must contain strict left/op and exactly one column/value");
        return FAILURE;
    } ZEND_HASH_FOREACH_END();
    smart_str_0(&frag);
    gene_db_append_property(self, ce, join_prop, join_prop_len, &frag);
    smart_str_free(&frag);
    zval_ptr_dtor(&original_join); zval_ptr_dtor(&original_data);
    return SUCCESS;
}

int gene_db_build_arithmetic(zval *self, zend_class_entry *ce, const char *sql_prop, size_t sql_prop_len, const char *data_prop, size_t data_prop_len, zend_string *table, zend_string *column, double amount, zend_bool amount_is_long, zend_long amount_long, zend_bool increment, char oq, char cq)
{
    smart_str sql = {0};
    zval params, value;
    char *qt, *qc;
    if (!gene_db_valid_identifier(column) || !isfinite(amount) || amount <= 0) {
        zend_throw_exception_ex(NULL, 0, "increment()/decrement() expects a valid column and a finite positive amount");
        return FAILURE;
    }
    qt = gene_quote_table(ZSTR_VAL(table), oq, cq);
    qc = gene_quote_columns(ZSTR_VAL(column), oq, cq);
    smart_str_appends(&sql, "UPDATE ");
    smart_str_appends(&sql, qt);
    smart_str_appends(&sql, " SET ");
    smart_str_appends(&sql, qc);
    smart_str_appends(&sql, " = ");
    smart_str_appends(&sql, qc);
    smart_str_appends(&sql, increment ? " + ?" : " - ?");
    smart_str_0(&sql);
    zend_update_property_str(ce, gene_strip_obj(self), sql_prop, sql_prop_len, sql.s);
    zend_string_release(sql.s);
    efree(qt);
    efree(qc);
    array_init(&params);
    if (amount_is_long) ZVAL_LONG(&value, amount_long); else ZVAL_DOUBLE(&value, amount);
    add_next_index_zval(&params, &value);
    zend_update_property(ce, gene_strip_obj(self), data_prop, data_prop_len, &params);
    zval_ptr_dtor(&params);
    return SUCCESS;
}

/* [GENE_AUDIT:2026-07-03 P1->security] Identifier quoting.
 * Previously gene_quote_table/columns/order/identifier were empty stubs that
 * emitted the raw name with no quoting/escaping, leaving table/column/order
 * identifiers — which may originate from user input (e.g. a sort field passed
 * from the front-end into order()) — exposed to SQL injection. Data values are
 * bound via "?" placeholders and are safe; identifiers are not.
 *
 * Strategy (per audit plan: whitelist-validate first, then full quote):
 *  - Simple identifiers / dot paths (db.table, t.col): wrap each dot-separated
 *    segment in oq..cq, doubling any cq inside. A lone "*" segment passes
 *    through (SELECT *). A segment already wrapped in oq..cq passes through
 *    unchanged to avoid double-quoting pre-quoted input.
 *  - Compound expressions (contain ' ' or '(' — e.g. "col AS alias",
 *    "COUNT(*)", "RAND()"): validate against an extended whitelist
 *    [A-Za-z0-9_.,() *+-/%:=<>!|`'"]; if clean AND quotes are balanced,
 *    emit unchanged (these cannot be auto-quoted); if dirty or quotes are
 *    unbalanced, emit a warning and fall back to wrapping the whole token in
 *    oq..cq so any breakout is neutralized (the statement will error rather
 *    than inject). The extended whitelist covers arithmetic operators (+-/%),
 *    comparison operators (=< >!) used in IF()/CASE WHEN, logical |, colon :
 *    used in CONCAT(ip,port), backtick ` for pre-quoted identifiers inside
 *    expressions, and balanced string-literal quotes ' ". Statement-level
 *    injection markers (;, --, slash-star star-slash) are always rejected.
 *  - JOIN table fragments: if the table string contains the word JOIN
 *    (case-insensitive, word-bounded — including across newlines for
 *    multi-line string literals) — e.g. "t1 a LEFT JOIN t2 b ON a.id=b.id"
 *    — it is treated as a developer-written SQL fragment and passed through
 *    unchanged after an injection-marker safety check (no ;, --, slash-star star-slash).
 *  - ORDER BY: a trailing ASC/DESC keyword is split off, the column part is
 *    dot-path quoted, the keyword is re-attached.
 * oq/cq are the open/close quote chars per driver (MySQL/SQLite `, PgSQL ",
 * MSSQL [ ]). */
static int gene_ident_is_expr_char(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '.' || c == ',' ||
           c == '(' || c == ')' || c == ' ' || c == '*' ||
           c == '+' || c == '-' || c == '/' || c == '%' || c == ':' ||
           c == '=' || c == '<' || c == '>' || c == '!' || c == '|' ||
           c == '`' || c == '\'' || c == '"' ||
           c == '\n' || c == '\r' || c == '\t';
}

static int gene_ident_already_quoted(const char *s, size_t len, char oq, char cq) {
    return len >= 2 && s[0] == oq && s[len - 1] == cq;
}

static int gene_ident_ieq(const char *a, const char *b, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        char ca = a[i], cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca += 32;
        if (cb >= 'A' && cb <= 'Z') cb += 32;
        if (ca != cb) return 0;
    }
    return 1;
}

static int gene_ident_has_injection_markers(const char *s, size_t len);

/* [GENE_AUDIT:2026-07-31] Detect a pure digit token. In ORDER BY a number
 * is a column-position ordinal ("1 desc" = first select column), not an
 * identifier — quoting it (`1`, "1", [1]) makes the DB look for a column
 * literally named "1" (SQLite: "no such column: 1"). Emit it unquoted. */
static int gene_ident_all_digits(const char *s, size_t len) {
    size_t i;
    if (len == 0) return 0;
    for (i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') return 0;
    }
    return 1;
}

/* Quote one dot-separated segment (no '.', no spaces). */
static void gene_quote_segment(smart_str *dest, const char *s, size_t len, char oq, char cq) {
    size_t i;
    /* [GENE_AUDIT:2026-07-05 P2-N1] The pre-quoted passthrough only checked the
     * first/last character, so a crafted token like "`x`; DROP TABLE t; -- `"
     * (first and last char both backtick) sailed through untouched, bypassing
     * the injection-marker/whitelist checks entirely. Require the token to be
     * free of statement-level injection markers before passing it through;
     * otherwise fall to the wrapping branch below, which doubles any embedded
     * cq and neutralizes the payload (the statement errors instead of
     * injecting). */
    if (gene_ident_already_quoted(s, len, oq, cq) &&
        !gene_ident_has_injection_markers(s, len)) {
        smart_str_appendl(dest, s, len);
        return;
    }
    smart_str_appendc(dest, oq);
    for (i = 0; i < len; i++) {
        if (s[i] == cq) smart_str_appendc(dest, cq);  /* double-quote escape */
        smart_str_appendc(dest, s[i]);
    }
    smart_str_appendc(dest, cq);
}

/* Quote a dot path like "db.table" / "t.col" / "u.*". */
static void gene_quote_dotpath(smart_str *dest, const char *s, size_t len, char oq, char cq) {
    size_t i, start = 0;
    int first = 1;
    for (i = 0; i <= len; i++) {
        if (i == len || s[i] == '.') {
            size_t seglen = i - start;
            if (!first) smart_str_appends(dest, ".");
            first = 0;
            if (seglen == 1 && s[start] == '*') {
                smart_str_appendc(dest, '*');
            } else if (seglen > 0) {
                gene_quote_segment(dest, s + start, seglen, oq, cq);
            }
            start = i + 1;
        }
    }
}

static int gene_ident_expr_clean(const char *s, size_t len) {
    size_t i;
    for (i = 0; i < len; i++) {
        if (!gene_ident_is_expr_char((unsigned char)s[i])) return 0;
    }
    return 1;
}

/* [GENE_AUDIT:2026-07-05 8.2.12/8.2.15] Check for SQL injection markers that
 * could break out of the current statement context: semicolon (;), line
 * comment (--), block comment (/* *\/). These are always rejected regardless
 * of context. Backslash is also rejected since it can escape quote characters
 * inside string literals, undermining the balanced-quote check. */
static int gene_ident_has_injection_markers(const char *s, size_t len) {
    size_t i;
    for (i = 0; i < len; i++) {
        if (s[i] == ';' || s[i] == '\\') return 1;
        if (s[i] == '-' && i + 1 < len && s[i+1] == '-') return 1;
        if (s[i] == '/' && i + 1 < len && s[i+1] == '*') return 1;
        if (s[i] == '*' && i + 1 < len && s[i+1] == '/') return 1;
    }
    return 0;
}

/* [GENE_AUDIT:2026-07-05 8.2.12/8.2.15] Check that single and double quotes
 * are balanced (even count each). Unbalanced quotes could break out of a
 * string literal context. Since backslash is rejected by
 * gene_ident_has_injection_markers(), we don't need to worry about \' or \"
 * escape sequences — any backslash would already cause rejection. */
static int gene_ident_quotes_balanced(const char *s, size_t len) {
    size_t i, sq = 0, dq = 0;
    for (i = 0; i < len; i++) {
        if (s[i] == '\'') sq++;
        else if (s[i] == '"') dq++;
    }
    return (sq % 2 == 0) && (dq % 2 == 0);
}

/* [GENE_AUDIT:2026-07-05 8.2.12/8.2.15] Detect the word "join" (case-
 * insensitive) as a standalone word — preceded by start-of-string or
 * whitespace (space/tab/newline/CR), followed by whitespace or end-of-string.
 * This identifies developer-written multi-table SQL fragments like
 * "t1 a LEFT JOIN t2 b ON a.id=b.id" that should be passed through as raw
 * SQL rather than being dot-path quoted. Newline/CR are included as word
 * boundaries because real Model code uses multi-line string literals for
 * complex JOIN fragments (e.g. legacy-app Order.php, Pexch.php). */
static int gene_ident_has_join_keyword(const char *s, size_t len) {
    size_t i;
    for (i = 0; i < len; i++) {
        if (i + 3 < len) {
            char prev = i > 0 ? s[i-1] : '\0';
            int at_word_start = (i == 0 || prev == ' ' || prev == '\t' ||
                                 prev == '\n' || prev == '\r');
            if (at_word_start &&
                (s[i] == 'j' || s[i] == 'J') &&
                (s[i+1] == 'o' || s[i+1] == 'O') &&
                (s[i+2] == 'i' || s[i+2] == 'I') &&
                (s[i+3] == 'n' || s[i+3] == 'N')) {
                size_t after = i + 4;
                if (after >= len || s[after] == ' ' || s[after] == '\t' ||
                    s[after] == '\n' || s[after] == '\r') {
                    return 1;
                }
            }
        }
    }
    return 0;
}

/* [GENE_AUDIT:2026-07-05 8.2.12/8.2.15] Full expression validation: the
 * token passes the extended character whitelist, has no injection markers,
 * and has balanced quotes. Returns 1 if safe to emit unchanged. */
static int gene_ident_expr_safe(const char *s, size_t len) {
    if (!gene_ident_expr_clean(s, len)) return 0;
    if (gene_ident_has_injection_markers(s, len)) return 0;
    if (!gene_ident_quotes_balanced(s, len)) return 0;
    return 1;
}

/* [GENE_AUDIT:2026-07-05 8.2.12/8.2.15] Detect characters that only appear
 * in expressions, never in a simple identifier or dot path. If present, the
 * token must be treated as an expression (validated + passthrough or
 * fail-safe) rather than dot-path quoted. Note: '-' is NOT included because
 * it can appear in legitimate column names (e.g. "user-name") which should be
 * backtick-quoted, not treated as arithmetic subtraction. Newline/CR are
 * included to handle multi-line expression strings. */
static int gene_ident_has_expr_chars(const char *s, size_t len) {
    size_t i;
    for (i = 0; i < len; i++) {
        char c = s[i];
        if (c == '(' || c == ' ' || c == '+' || c == '/' || c == '%' ||
            c == '=' || c == '<' || c == '>' || c == '!' || c == '|' ||
            c == '`' || c == '\'' || c == '"' || c == '\n' || c == '\r') {
            return 1;
        }
    }
    return 0;
}

/* [GENE_AUDIT:2026-07-05 8.2.12/8.2.15] Same as gene_ident_has_expr_chars
 * but excludes space — used by gene_quote_order where a space may simply
 * separate the column from a trailing ASC/DESC keyword (handled by the
 * split-off logic), not indicate an expression. */
static int gene_ident_has_expr_chars_nospace(const char *s, size_t len) {
    size_t i;
    for (i = 0; i < len; i++) {
        char c = s[i];
        if (c == '(' || c == '+' || c == '/' || c == '%' ||
            c == '=' || c == '<' || c == '>' || c == '!' || c == '|' ||
            c == '`' || c == '\'' || c == '"') {
            return 1;
        }
    }
    return 0;
}

void gene_quote_identifier(smart_str *dest, const char *name, size_t len, char oq, char cq) /*{{{*/
{
    /* Hash-key column names (INSERT/UPDATE field lists) — simple identifier or
     * "t.col" dot path; quote directly. */
    gene_quote_dotpath(dest, name, len, oq, cq);
}/*}}}*/

static bool gene_strict_name(const char *s, size_t n)
{
    zend_string *name = zend_string_init(s, n, 0);
    bool ok = gene_db_valid_identifier(name);
    zend_string_release(name);
    if (!ok && !EG(exception)) zend_value_error("Expected a database identifier or dotted path");
    return ok;
}

char *gene_quote_table(const char *name, char oq, char cq) /*{{{*/
{
    smart_str dst = {0};
    size_t len = strlen(name);
    if (GENE_INI_BOOL("gene.db_strict_identifiers") && !gene_strict_name(name, len)) return str_init("");
    if (len == 0) return str_init("");
    /* [GENE_AUDIT:2026-07-05 P2-N1] Pre-quoted passthrough requires no
     * injection markers — see gene_quote_segment. Dirty input falls through
     * to the JOIN/expression/dotpath branches, all of which reject or
     * neutralize marker-bearing tokens. */
    if (gene_ident_already_quoted(name, len, oq, cq) &&
        !gene_ident_has_injection_markers(name, len)) return str_init(name);
    /* [GENE_AUDIT:2026-07-05 8.2.12] JOIN table fragments — developer-written
     * multi-table SQL like "t1 a LEFT JOIN t2 b ON a.id=b.id". Pass through
     * unchanged after injection-marker safety check; the =, !, (), etc. in
     * ON clauses are legitimate. Without this, 48 legacy-app Model calls
     * (17 files) would fail-safe to illegal backtick-wrapped SQL.
     * Guard: require whitespace in the string so that a table literally
     * named "join" (a SQL reserved word) is NOT treated as a JOIN fragment —
     * it should be backtick-quoted via dotpath instead. */
    if (gene_ident_has_join_keyword(name, len) && strpbrk(name, " \t\n\r")) {
        if (!gene_ident_has_injection_markers(name, len)) {
            return str_init(name);
        }
        php_error_docref(NULL, E_WARNING, "Suspicious JOIN table fragment rejected by injection-marker check: %s", name);
        gene_quote_segment(&dst, name, len, oq, cq);  /* fail-safe: neutralize */
        smart_str_0(&dst);
        char *res = str_init(dst.s ? ZSTR_VAL(dst.s) : "");
        smart_str_free(&dst);
        return res;
    }
    /* "table alias" / "table AS alias" / func(...) — pass through if safe.
     * Newline/CR included for multi-line expressions. */
    if (strpbrk(name, " (\t\n\r")) {
        if (gene_ident_expr_safe(name, len)) {
            return str_init(name);
        }
        php_error_docref(NULL, E_WARNING, "Suspicious table identifier rejected by quote whitelist: %s", name);
        gene_quote_segment(&dst, name, len, oq, cq);  /* fail-safe: neutralize */
    } else {
        gene_quote_dotpath(&dst, name, len, oq, cq);
    }
    smart_str_0(&dst);
    char *res = str_init(dst.s ? ZSTR_VAL(dst.s) : "");
    smart_str_free(&dst);
    return res;
}/*}}}*/

char *gene_quote_columns(const char *name, char oq, char cq) /*{{{*/
{
    smart_str dst = {0};
    size_t len = strlen(name);
    size_t i, start = 0;
    int first = 1;
    int paren_depth = 0;
    /* Comma-separated column list: "id,name", "u.*, p.profile_data",
     * "role, COUNT(*) as count". Commas inside parentheses (function
     * argument separators like IF(cond, 0, 1)) are NOT list separators —
     * they belong to the function call and must stay within one token so
     * that the whole IF(...) expression goes through the expr-safe path
     * rather than having "0" split off and backtick-quoted as a column
     * reference. [GENE_AUDIT:2026-07-05 §10] */
    for (i = 0; i <= len; i++) {
        if (i == len || (name[i] == ',' && paren_depth == 0)) {
            const char *item = name + start;
            size_t ilen = i - start, b = 0, e = ilen;
            while (b < e && (item[b] == ' ' || item[b] == '\t' || item[b] == '\n' || item[b] == '\r')) b++;
            while (e > b && (item[e-1] == ' ' || item[e-1] == '\t' || item[e-1] == '\n' || item[e-1] == '\r')) e--;
            if (GENE_INI_BOOL("gene.db_strict_identifiers") && !(e-b == 1 && item[b] == '*') && !gene_strict_name(item+b, e-b)) {
                smart_str_free(&dst);
                return str_init("");
            }
            if (!first) smart_str_appends(&dst, ",");
            first = 0;
            if (e > b) {
                const char *t = item + b;
                size_t tlen = e - b;
                /* [GENE_AUDIT:2026-07-05 P2-N1] see gene_quote_segment */
                if (gene_ident_already_quoted(t, tlen, oq, cq) &&
                    !gene_ident_has_injection_markers(t, tlen)) {
                    smart_str_appendl(&dst, t, tlen);
                } else if (gene_ident_has_expr_chars(t, tlen)) {
                    /* expression: COUNT(*) ... / "col AS alias" / arithmetic —
                     * passthrough if safe (extended whitelist + balanced quotes) */
                    if (gene_ident_expr_safe(t, tlen)) {
                        smart_str_appendl(&dst, t, tlen);
                    } else {
                        php_error_docref(NULL, E_WARNING, "Suspicious column expression rejected by quote whitelist: %.*s", (int)tlen, t);
                        gene_quote_segment(&dst, t, tlen, oq, cq);
                    }
                } else {
                    gene_quote_dotpath(&dst, t, tlen, oq, cq);
                }
            }
            start = i + 1;
        } else if (name[i] == '(') {
            paren_depth++;
        } else if (name[i] == ')' && paren_depth > 0) {
            paren_depth--;
        }
    }
    smart_str_0(&dst);
    char *res = str_init(dst.s ? ZSTR_VAL(dst.s) : "");
    smart_str_free(&dst);
    return res;
}/*}}}*/

char *gene_quote_order(const char *name, char oq, char cq) /*{{{*/
{
    smart_str dst = {0};
    size_t len = strlen(name);
    size_t i, start = 0;
    int first = 1;
    int paren_depth = 0;
    /* Comma-separated ORDER BY list: "id desc", "sort asc", "id,name", "RAND()".
     * Commas inside parentheses (e.g. IF(cond,0,1) used as an ORDER BY
     * expression) are NOT list separators — same rationale as
     * gene_quote_columns. [GENE_AUDIT:2026-07-05 §10] */
    for (i = 0; i <= len; i++) {
        if (i == len || (name[i] == ',' && paren_depth == 0)) {
            const char *item = name + start;
            size_t ilen = i - start, b = 0, e = ilen;
            while (b < e && (item[b] == ' ' || item[b] == '\t' || item[b] == '\n' || item[b] == '\r')) b++;
            while (e > b && (item[e-1] == ' ' || item[e-1] == '\t' || item[e-1] == '\n' || item[e-1] == '\r')) e--;
            if (!first) smart_str_appends(&dst, ",");
            first = 0;
            if (e > b) {
                const char *t = item + b;
                size_t tlen = e - b;
                /* [GENE_AUDIT:2026-07-05 P2-N1] see gene_quote_segment */
                if (gene_ident_already_quoted(t, tlen, oq, cq) &&
                    !gene_ident_has_injection_markers(t, tlen)) {
                    smart_str_appendl(&dst, t, tlen);
                } else if (gene_ident_has_expr_chars_nospace(t, tlen)) {
                    /* "RAND()" / "LENGTH(name) desc" etc. — passthrough if safe
                     * (extended whitelist + balanced quotes). Space is excluded
                     * so that "id desc" still goes to the ASC/DESC split branch. */
                    if (gene_ident_expr_safe(t, tlen)) {
                        smart_str_appendl(&dst, t, tlen);
                    } else {
                        php_error_docref(NULL, E_WARNING, "Suspicious order expression rejected by quote whitelist: %.*s", (int)tlen, t);
                        gene_quote_segment(&dst, t, tlen, oq, cq);
                    }
                } else {
                    /* split off a trailing ASC/DESC keyword */
                    long lastsp = -1;
                    size_t k;
                    for (k = 0; k < tlen; k++) if (t[k] == ' ') lastsp = (long)k;
                    if (lastsp > 0) {
                        size_t kwlen = tlen - (size_t)lastsp - 1;
                        const char *kw = t + lastsp + 1;
                        if ((kwlen == 3 && gene_ident_ieq(kw, "asc", 3)) ||
                            (kwlen == 4 && gene_ident_ieq(kw, "desc", 4))) {
                            /* [GENE_AUDIT:2026-07-05 P4-3] Trim trailing
                             * whitespace between column and keyword so that
                             * multi-space input like "id  desc" does not
                             * produce a quoted segment with embedded spaces
                             * (e.g. `id `) that would error in SQL. */
                            size_t colend = (size_t)lastsp;
                            while (colend > 0 && (t[colend-1] == ' ' || t[colend-1] == '\t')) colend--;
                            if (gene_ident_all_digits(t, colend)) {
                                smart_str_appendl(&dst, t, colend);
                            } else {
                                gene_quote_dotpath(&dst, t, colend, oq, cq);
                            }
                            smart_str_appends(&dst, " ");
                            smart_str_appendl(&dst, kw, kwlen);
                            start = i + 1;
                            continue;
                        }
                    }
                    if (gene_ident_all_digits(t, tlen)) {
                        smart_str_appendl(&dst, t, tlen);
                    } else {
                        gene_quote_dotpath(&dst, t, tlen, oq, cq);
                    }
                }
            }
            start = i + 1;
        } else if (name[i] == '(') {
            paren_depth++;
        } else if (name[i] == ')' && paren_depth > 0) {
            paren_depth--;
        }
    }
    smart_str_0(&dst);
    char *res = str_init(dst.s ? ZSTR_VAL(dst.s) : "");
    smart_str_free(&dst);
    return res;
}/*}}}*/

void array_to_string(zval *array, char **result, char oq, char cq)
{
    zval *value;
    smart_str field_str = {0};
    bool pre = 0;
    ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(array), value) {
    	if (pre) {
    		smart_str_appends(&field_str, ",");
    	} else {
    		pre = 1;
    	}
        if ( Z_TYPE_P(value) == IS_OBJECT ) convert_to_string(value);
        if (GENE_INI_BOOL("gene.db_strict_identifiers") && Z_TYPE_P(value) != IS_STRING) {
            zend_value_error("Expected an identifier in fields");
            break;
        }
        if (Z_TYPE_P(value) == IS_STRING && (GENE_INI_BOOL("gene.db_strict_identifiers") || isalpha((unsigned char)*Z_STRVAL_P(value)))) {
			char *quoted = gene_quote_columns(Z_STRVAL_P(value), oq, cq);
			smart_str_appends(&field_str, quoted);
			efree(quoted);
        }
    } ZEND_HASH_FOREACH_END();
    smart_str_0(&field_str);
    /* [GENE_FIX:2026-04-27] If no value in the array passed the filter
     * (e.g. all numeric or all leading non-alpha), smart_str_appends was
     * never called and field_str.s is NULL — ZSTR_VAL(NULL) segfaults. */
    *result = str_init(field_str.s ? ZSTR_VAL(field_str.s) : "");
    smart_str_free(&field_str);
}/*}}}*/

void mssql_array_to_string(zval *array, char **result, char oq, char cq)
{
    zval *value;
    smart_str field_str = {0};
    bool pre = 0;
    ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(array), value) {
    	if (pre) {
    		smart_str_appends(&field_str, ",");
    	} else {
    		pre = 1;
    	}
        if ( Z_TYPE_P(value) == IS_OBJECT ) convert_to_string(value);
        if (GENE_INI_BOOL("gene.db_strict_identifiers") && Z_TYPE_P(value) != IS_STRING) {
            zend_value_error("Expected an identifier in fields");
            break;
        }
        if (Z_TYPE_P(value) == IS_STRING && (GENE_INI_BOOL("gene.db_strict_identifiers") || isalpha((unsigned char)*Z_STRVAL_P(value)))) {
			char *quoted = gene_quote_columns(Z_STRVAL_P(value), oq, cq);
			smart_str_appends(&field_str, quoted);
			efree(quoted);
        }
    } ZEND_HASH_FOREACH_END();
    smart_str_0(&field_str);
    /* [GENE_FIX:2026-04-27] See array_to_string — same NULL-deref guard. */
    *result = str_init(field_str.s ? ZSTR_VAL(field_str.s) : "");
    smart_str_free(&field_str);
}/*}}}*/

static bool gene_pdo_ready(zval *object, zval *result)
{
    if (object && Z_TYPE_P(object) == IS_OBJECT) return true;
    if (result) ZVAL_UNDEF(result);
    if (!EG(exception)) zend_throw_exception_ex(NULL, 0, "no PDO connection");
    return false;
}

void gene_pdo_construct(zval *pdo_object, zval *dsn, zval *user, zval *pass, zval *options) /*{{{*/
{
    if (UNEXPECTED(!gene_pdo_ready(pdo_object, NULL))) return;
    zval retval;
    /* [GENE_FIX:2026-08-09 H1] Drivers look up username/password with
     * zend_hash_str_find and pass NULL through unchecked — dereferencing a
     * NULL zval here segfaults (0xC0000005) for dsn-only configs such as
     * sqlite. Mirror pool_normalize_config()'s contract: missing username →
     * empty string, missing password → NULL (PDO accepts both as nullable). */
    zval z_empty_user, z_null_pass;
    ZVAL_UNDEF(&retval);
    if (!user) {
        ZVAL_EMPTY_STRING(&z_empty_user);
        user = &z_empty_user;
    }
    if (!pass) {
        ZVAL_NULL(&z_null_pass);
        pass = &z_null_pass;
    }
    zend_class_entry *ce = Z_OBJCE_P(pdo_object);
    zend_function *fn = ce->constructor;
    if (EXPECTED(fn)) {
        if (options) {
            zval params[4] = { *dsn, *user, *pass, *options };
            zend_call_known_function(fn, Z_OBJ_P(pdo_object), ce, &retval, 4, params, NULL);
        } else {
            zval params[3] = { *dsn, *user, *pass };
            zend_call_known_function(fn, Z_OBJ_P(pdo_object), ce, &retval, 3, params, NULL);
        }
    }
    if (!Z_ISUNDEF(retval)) {
        zval_ptr_dtor(&retval);
    }
}/*}}}*/

void gene_pdo_begin_transaction(zval *pdo_object, zval *retval) /*{{{*/
{
    if (UNEXPECTED(!gene_pdo_ready(pdo_object, retval))) return;
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(pdo_object)->function_table, ZEND_STRL("begintransaction"));
    if (EXPECTED(fn)) {
        zend_call_known_function(fn, Z_OBJ_P(pdo_object), Z_OBJCE_P(pdo_object), retval, 0, NULL, NULL);
    }
}/*}}}*/

void gene_pdo_commit(zval *pdo_object, zval *retval)/*{{{*/
{
    if (UNEXPECTED(!gene_pdo_ready(pdo_object, retval))) return;
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(pdo_object)->function_table, ZEND_STRL("commit"));
    if (EXPECTED(fn)) {
        zend_call_known_function(fn, Z_OBJ_P(pdo_object), Z_OBJCE_P(pdo_object), retval, 0, NULL, NULL);
    }
    /* [GENE_FEATURE:2026-09-23 O3] Bump deferred versionKeys only after the
     * transaction actually commits. A failed commit leaves the list for rollback.
     * [GENE_FIX:2026-09-23 R4] Flush only this connection's bucket. */
    if (!EG(exception) && Z_TYPE_P(retval) != IS_UNDEF && zend_is_true(retval)) {
        gene_orm_version_flush(pdo_object);
    }
}/*}}}*/


void gene_pdo_exec(zval *pdo_object, char *sql, zval *retval) /*{{{*/
{
    if (UNEXPECTED(!gene_pdo_ready(pdo_object, retval))) return;
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(pdo_object)->function_table, ZEND_STRL("exec"));
    if (EXPECTED(fn)) {
        zval pdo_sql;
        /* [GENE_FEATURE:2026-08-07 F1-7b] Slow-query counting: when
         * gene.slow_query_ms=0 the hot path pays one long compare only. */
        zend_bool timed = GENE_G(slow_query_ms) > 0;
        uint64_t t0 = timed ? gene_hrtime() : 0;
        ZVAL_STRING(&pdo_sql, sql);
        zend_call_known_function(fn, Z_OBJ_P(pdo_object), Z_OBJCE_P(pdo_object), retval, 1, &pdo_sql, NULL);
        zval_ptr_dtor(&pdo_sql);
        if (timed && gene_hrtime() - t0 >= (uint64_t)GENE_G(slow_query_ms) * 1000000ULL) {
            GENE_G(db_slow_query_count)++;
        }
    }
}/*}}}*/

void gene_pdo_in_transaction(zval *pdo_object, zval *retval) /*{{{*/
{
    if (UNEXPECTED(!gene_pdo_ready(pdo_object, retval))) return;
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(pdo_object)->function_table, ZEND_STRL("intransaction"));
    if (EXPECTED(fn)) {
        zend_call_known_function(fn, Z_OBJ_P(pdo_object), Z_OBJCE_P(pdo_object), retval, 0, NULL, NULL);
    }
}/*}}}*/

void gene_pdo_last_insert_id(zval *pdo_object, char *name, zval *retval) /*{{{*/
{
    if (UNEXPECTED(!gene_pdo_ready(pdo_object, retval))) return;
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(pdo_object)->function_table, ZEND_STRL("lastinsertid"));
    if (EXPECTED(fn)) {
        if (name) {
            zval id_name;
            ZVAL_STRING(&id_name, name);
            zend_call_known_function(fn, Z_OBJ_P(pdo_object), Z_OBJCE_P(pdo_object), retval, 1, &id_name, NULL);
            zval_ptr_dtor(&id_name);
        } else {
            zend_call_known_function(fn, Z_OBJ_P(pdo_object), Z_OBJCE_P(pdo_object), retval, 0, NULL, NULL);
        }
    }
}/*}}}*/

/* [GENE_FEATURE:2026-08-07 F1-8] Pass-through to PDO::quote so userland can
 * escape string literals without reaching for the raw PDO handle. */
void gene_pdo_quote(zval *pdo_object, zend_string *str, zend_long param_type, zval *retval) /*{{{*/
{
    if (UNEXPECTED(!gene_pdo_ready(pdo_object, retval))) return;
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(pdo_object)->function_table, ZEND_STRL("quote"));
    if (EXPECTED(fn)) {
        zval params[2];
        ZVAL_STR(&params[0], str); /* borrowed: call params are not consumed */
        ZVAL_LONG(&params[1], param_type);
        zend_call_known_function(fn, Z_OBJ_P(pdo_object), Z_OBJCE_P(pdo_object), retval, 2, params, NULL);
    }
}/*}}}*/

void gene_pdo_error_code(zval *pdo_object, zval *retval) /*{{{*/
{
    if (UNEXPECTED(!gene_pdo_ready(pdo_object, retval))) return;
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(pdo_object)->function_table, ZEND_STRL("errorcode"));
    if (EXPECTED(fn)) {
        zend_call_known_function(fn, Z_OBJ_P(pdo_object), Z_OBJCE_P(pdo_object), retval, 0, NULL, NULL);
    }
}/*}}}*/

void gene_pdo_error_info(zval *pdo_object, zval *retval) /*{{{*/
{
    if (UNEXPECTED(!gene_pdo_ready(pdo_object, retval))) return;
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(pdo_object)->function_table, ZEND_STRL("errorinfo"));
    if (EXPECTED(fn)) {
        zend_call_known_function(fn, Z_OBJ_P(pdo_object), Z_OBJCE_P(pdo_object), retval, 0, NULL, NULL);
    }
}/*}}}*/

bool show_sql_errors(zval *pdo_object)
{
    zval retval;
    gene_pdo_error_info(pdo_object, &retval);
    if (Z_TYPE(retval) != IS_ARRAY) {
    	zval_ptr_dtor(&retval);
    	return 0;
    }
    zval *sql_state = zend_hash_index_find(Z_ARRVAL(retval), 0);
    zval *sql_code = zend_hash_index_find(Z_ARRVAL(retval), 1);
    zval *sql_info = zend_hash_index_find(Z_ARRVAL(retval), 2);
    if (!sql_state || Z_TYPE_P(sql_state) != IS_STRING) {
    	zval_ptr_dtor(&retval);
    	return 0;
    }
    if (Z_STRLEN_P(sql_state) != 5 || memcmp(Z_STRVAL_P(sql_state), "00000", 5) != 0) {
    	zend_long code = (sql_code && Z_TYPE_P(sql_code) == IS_LONG) ? Z_LVAL_P(sql_code) : 0;
    	char *info = (sql_info && Z_TYPE_P(sql_info) == IS_STRING) ? Z_STRVAL_P(sql_info) : "Unknown error";
    	zval_ptr_dtor(&retval);
    	php_error_docref(NULL, E_ERROR, "SQL: " ZEND_LONG_FMT " %s", code, info);
        return 1;
    }
    zval_ptr_dtor(&retval);
    return 0;
}/*}}}*/

void gene_pdo_prepare(zval *pdo_object, char *sql, zval *retval) /*{{{ RETURN a PDOStatement */
{
    if (UNEXPECTED(!gene_pdo_ready(pdo_object, retval))) return;
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(pdo_object)->function_table, ZEND_STRL("prepare"));
    if (EXPECTED(fn) && sql) {
        zval param;
        ZVAL_STRING(&param, sql);
        zend_call_known_function(fn, Z_OBJ_P(pdo_object), Z_OBJCE_P(pdo_object), retval, 1, &param, NULL);
        zval_ptr_dtor(&param);
    }
}/*}}}*/

void gene_pdo_rollback(zval *pdo_object, zval *retval) /*{{{*/
{
    if (UNEXPECTED(!gene_pdo_ready(pdo_object, retval))) return;
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(pdo_object)->function_table, ZEND_STRL("rollback"));
    if (EXPECTED(fn)) {
        zend_call_known_function(fn, Z_OBJ_P(pdo_object), Z_OBJCE_P(pdo_object), retval, 0, NULL, NULL);
    }
    /* Rolled-back writes must not invalidate caches.
     * [GENE_FIX:2026-09-23 R4] Discard only this connection's bucket. */
    if (!EG(exception)) {
        gene_orm_version_discard(pdo_object);
    }
}/*}}}*/

static zend_bool gene_pdo_is_in_tx(zval *pdo_object)
{
	zval r;
	zend_bool in;

	if (!pdo_object || Z_TYPE_P(pdo_object) != IS_OBJECT) {
		return 0;
	}
	gene_pdo_in_transaction(pdo_object, &r);
	if (UNEXPECTED(EG(exception))) {
		zval_ptr_dtor(&r);
		return 0;
	}
	in = zend_is_true(&r);
	zval_ptr_dtor(&r);
	return in;
}

/* [GENE_FEATURE:2026-08-20] PDO has no nested begin. Outer caller owns
 * commit/rollBack; inner transaction() only runs the callback. */
void gene_pdo_run_transaction(zval *pdo_object, zend_fcall_info *fci, zend_fcall_info_cache *fcc, zval *retval)
{
	zval tmp, cb_ret;
	zend_bool own;

	ZVAL_UNDEF(retval);
	if (!pdo_object || Z_TYPE_P(pdo_object) != IS_OBJECT) {
		zend_throw_exception_ex(NULL, 0, "Gene\\Db::transaction() has no PDO connection");
		return;
	}

	own = !gene_pdo_is_in_tx(pdo_object);
	if (UNEXPECTED(EG(exception))) {
		return;
	}
	if (own) {
		gene_pdo_begin_transaction(pdo_object, &tmp);
		zval_ptr_dtor(&tmp);
		if (UNEXPECTED(EG(exception))) {
			return;
		}
	}

	ZVAL_UNDEF(&cb_ret);
	fci->retval = &cb_ret;
	fci->param_count = 0;
	fci->params = NULL;
	if (zend_call_function(fci, fcc) == FAILURE && !EG(exception)) {
		zend_throw_exception_ex(NULL, 0, "Gene\\Db::transaction() callback failed");
	}

	if (EG(exception)) {
		if (own) {
			zend_object *saved = EG(exception);
			EG(exception) = NULL;
			if (gene_pdo_is_in_tx(pdo_object)) {
				gene_pdo_rollback(pdo_object, &tmp);
				zval_ptr_dtor(&tmp);
			}
			gene_discard_current_exception();
			EG(exception) = saved;
		}
		zval_ptr_dtor(&cb_ret);
		return;
	}

	if (own) {
		gene_pdo_commit(pdo_object, &tmp);
		zval_ptr_dtor(&tmp);
		if (UNEXPECTED(EG(exception))) {
			zend_object *saved = EG(exception);
			EG(exception) = NULL;
			if (gene_pdo_is_in_tx(pdo_object)) {
				gene_pdo_rollback(pdo_object, &tmp);
				zval_ptr_dtor(&tmp);
			}
			gene_discard_current_exception();
			EG(exception) = saved;
			zval_ptr_dtor(&cb_ret);
			return;
		}
	}

	ZVAL_COPY_VALUE(retval, &cb_ret);
}

void gene_pdo_get_attribute(zval *pdo_object, zend_long attr, zval *retval) /*{{{*/
{
    if (UNEXPECTED(!gene_pdo_ready(pdo_object, retval))) return;
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(pdo_object)->function_table, ZEND_STRL("getattribute"));
    if (EXPECTED(fn)) {
        zval param;
        ZVAL_LONG(&param, attr);
        zend_call_known_function(fn, Z_OBJ_P(pdo_object), Z_OBJCE_P(pdo_object), retval, 1, &param, NULL);
    }
}/*}}}*/

void gene_pdo_set_attribute(zval *pdo_object, zend_long attr, zend_long value) /*{{{*/
{
    if (UNEXPECTED(!gene_pdo_ready(pdo_object, NULL))) return;
    zval retval, params[2];
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(pdo_object)->function_table, ZEND_STRL("setattribute"));
    if (EXPECTED(fn)) {
        ZVAL_LONG(&params[0], attr);
        ZVAL_LONG(&params[1], value);
        ZVAL_UNDEF(&retval);
        zend_call_known_function(fn, Z_OBJ_P(pdo_object), Z_OBJCE_P(pdo_object), &retval, 2, params, NULL);
        if (!Z_ISUNDEF(retval)) {
            zval_ptr_dtor(&retval);
        }
    }
}/*}}}*/

void gene_db_tx_hygiene(zval *pdo_object, const char *who) /*{{{*/
{
    zval r, rr;
    zend_object *saved_exception;
    zend_class_entry *pdo_ce;

    if (!pdo_object || Z_TYPE_P(pdo_object) != IS_OBJECT) {
        return;
    }
    pdo_ce = gene_lookup_class_str(ZEND_STRL("PDO"));
    if (!pdo_ce || !instanceof_function(Z_OBJCE_P(pdo_object), pdo_ce) ||
        !Z_PDO_DBH_P(pdo_object)->driver) {
        return;
    }
    /* [GENE_FIX:2026-08-19 N8a] Save the in-flight exception LOCALLY instead
     * of zend_exception_save()/restore(): the API parks it in
     * EG(prev_exception), a shared slot that is NOT reentrant — a nested
     * hygiene window (e.g. a zval dtor cascading into another Db release)
     * would restore the outer exception too early. A local variable nests
     * cleanly and never touches EG(prev_exception). */
    saved_exception = EG(exception);
    EG(exception) = NULL;
    gene_pdo_in_transaction(pdo_object, &r);
    if (!Z_ISUNDEF(r) && zend_is_true(&r)) {
        zval saved_handler;
        zval errmode;
        /* PDO::ERRMODE_EXCEPTION, forced by Gene at connect time (pool.c) —
         * the safe restore fallback if getAttribute() fails. */
        zend_long errmode_restore = 2;

        /* [GENE_FIX:2026-08-19 N6] Force ERRMODE_SILENT around rollBack() so
         * the cleanup path CANNOT throw: the previous "throw then discard"
         * strategy fails when hygiene runs from RSHUTDOWN with no active
         * userland frame — zend_throw_exception_internal() escalates the
         * PDOException to E_ERROR + bailout before the discard runs, printing
         * a bogus "Uncaught PDOException [no active file]" AND aborting the
         * rest of the request-context cleanup (later dirty DI entries never
         * get rolled back). With ERRMODE_SILENT rollBack() degrades to
         * returning false. PDO::ATTR_ERRMODE = 3, PDO::ERRMODE_SILENT = 0. */
        gene_pdo_get_attribute(pdo_object, 3, &errmode);
        if (!Z_ISUNDEF(errmode)) {
            if (Z_TYPE(errmode) == IS_LONG) {
                errmode_restore = Z_LVAL(errmode);
            }
            zval_ptr_dtor(&errmode);
        }
        gene_pdo_set_attribute(pdo_object, 3, 0);
        gene_discard_current_exception(); /* get/setAttribute must not leak one */
        gene_pdo_rollback(pdo_object, &rr);
        if (!Z_ISUNDEF(rr)) {
            zval_ptr_dtor(&rr);
        }
        gene_pdo_set_attribute(pdo_object, 3, errmode_restore);
        /* Second insurance (N2): discard only an exception raised inside this
         * window; the saved business exception must survive. */
        gene_discard_current_exception();

        /* Bypass the user error handler so a Laravel-style handler cannot
         * hijack shutdown cleanup. [GENE_FIX:2026-08-19 N8b] zend_try
         * guarantees the handler is restored even if php_error_docref were
         * to bail out for any reason. */
        ZVAL_COPY_VALUE(&saved_handler, &EG(user_error_handler));
        ZVAL_UNDEF(&EG(user_error_handler));
        zend_try {
            php_error_docref(NULL, E_WARNING,
                "Gene: %s with an open transaction "
                "- rolled back to protect persistent-connection reuse",
                who ? who : "connection released");
        } zend_end_try();
        if (Z_TYPE(EG(user_error_handler)) == IS_UNDEF) {
            ZVAL_COPY_VALUE(&EG(user_error_handler), &saved_handler);
        } else {
            zval_ptr_dtor(&saved_handler);
        }
    }
    if (!Z_ISUNDEF(r)) {
        zval_ptr_dtor(&r);
    }
    /* Drop anything still raised inside the window, then restore the business
     * exception exactly as it was (local save => fully reentrant). */
    gene_discard_current_exception();
    EG(exception) = saved_exception;
}/*}}}*/

void gene_pdo_statement_execute(zval *pdostatement_obj, zval *bind_parameters, zval *retval)/*{{{*/
{
    if (UNEXPECTED(!gene_pdo_ready(pdostatement_obj, retval))) return;
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(pdostatement_obj)->function_table, ZEND_STRL("execute"));
    if (EXPECTED(fn)) {
        /* [GENE_FEATURE:2026-08-07 F1-7b] Slow-query counting (same zero-cost
         * gate as gene_pdo_exec). Covers all four DB drivers' execute path. */
        zend_bool timed = GENE_G(slow_query_ms) > 0;
        uint64_t t0 = timed ? gene_hrtime() : 0;
        if (bind_parameters) {
            zval params[1];
            ZVAL_COPY(&params[0], bind_parameters);
            zend_call_known_function(fn, Z_OBJ_P(pdostatement_obj), Z_OBJCE_P(pdostatement_obj), retval, 1, params, NULL);
            zval_ptr_dtor(&params[0]);
        } else {
            zend_call_known_function(fn, Z_OBJ_P(pdostatement_obj), Z_OBJCE_P(pdostatement_obj), retval, 0, NULL, NULL);
        }
        if (timed && gene_hrtime() - t0 >= (uint64_t)GENE_G(slow_query_ms) * 1000000ULL) {
            GENE_G(db_slow_query_count)++;
        }
    }
}/*}}}*/

void gene_pdo_statement_fetch(zval *pdostatement_obj, zval *retval)/*{{{*/
{
    if (UNEXPECTED(!gene_pdo_ready(pdostatement_obj, retval))) return;
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(pdostatement_obj)->function_table, ZEND_STRL("fetch"));
    if (EXPECTED(fn)) {
        zend_call_known_function(fn, Z_OBJ_P(pdostatement_obj), Z_OBJCE_P(pdostatement_obj), retval, 0, NULL, NULL);
    }
}/*}}}*/

void gene_pdo_statement_fetch_all(zval *pdostatement_obj, zval *retval)/*{{{*/
{
    if (UNEXPECTED(!gene_pdo_ready(pdostatement_obj, retval))) return;
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(pdostatement_obj)->function_table, ZEND_STRL("fetchall"));
    if (EXPECTED(fn)) {
        zend_call_known_function(fn, Z_OBJ_P(pdostatement_obj), Z_OBJCE_P(pdostatement_obj), retval, 0, NULL, NULL);
    }
}/*}}}*/

void gene_pdo_statement_fetch_column(zval *pdostatement_obj, zval *retval)/*{{{*/
{
    if (UNEXPECTED(!gene_pdo_ready(pdostatement_obj, retval))) return;
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(pdostatement_obj)->function_table, ZEND_STRL("fetchcolumn"));
    if (EXPECTED(fn)) {
        zend_call_known_function(fn, Z_OBJ_P(pdostatement_obj), Z_OBJCE_P(pdostatement_obj), retval, 0, NULL, NULL);
    }
}/*}}}*/

void gene_pdo_statement_fetch_object(zval *pdostatement_obj, zval *retval)/*{{{*/
{
    if (UNEXPECTED(!gene_pdo_ready(pdostatement_obj, retval))) return;
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(pdostatement_obj)->function_table, ZEND_STRL("fetchobject"));
    if (EXPECTED(fn)) {
        zend_call_known_function(fn, Z_OBJ_P(pdostatement_obj), Z_OBJCE_P(pdostatement_obj), retval, 0, NULL, NULL);
    }
}/*}}}*/


void gene_pdo_statement_row_count(zval *pdostatement_obj, zval *retval)/*{{{*/
{
    if (UNEXPECTED(!gene_pdo_ready(pdostatement_obj, retval))) return;
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(pdostatement_obj)->function_table, ZEND_STRL("rowcount"));
    if (EXPECTED(fn)) {
        zend_call_known_function(fn, Z_OBJ_P(pdostatement_obj), Z_OBJCE_P(pdostatement_obj), retval, 0, NULL, NULL);
    }
}/*}}}*/

void gene_pdo_statement_set_fetch_mode(zval *pdostatement_obj, int fetch_style, zval *retval)/*{{{*/
{
    if (UNEXPECTED(!gene_pdo_ready(pdostatement_obj, retval))) return;
    ZVAL_UNDEF(retval);
    zend_function *fn = zend_hash_str_find_ptr(&Z_OBJCE_P(pdostatement_obj)->function_table, ZEND_STRL("setfetchmode"));
    if (EXPECTED(fn)) {
        zval param;
        ZVAL_LONG(&param, fetch_style);
        zend_call_known_function(fn, Z_OBJ_P(pdostatement_obj), Z_OBJCE_P(pdostatement_obj), retval, 1, &param, NULL);
    }
}/*}}}*/

void jsonEncode(zval *data, zval *param) {
	if (Z_TYPE_P(param) == IS_ARRAY) {
		GENE_CG_FN_DECL(fn);
		fn = GENE_CG_FN_LOOKUP(fn, "json_encode");
		zval ret;
		ZVAL_NULL(&ret);
		if (EXPECTED(fn)) {
			zend_call_known_function(fn, NULL, NULL, &ret, 1, param, NULL);
		}
		if (Z_TYPE(ret) == IS_STRING) {
			ZVAL_STRING(data, Z_STRVAL(ret));
		} else {
			ZVAL_NULL(data);
		}
		zval_ptr_dtor(&ret);
	} else {
		ZVAL_NULL(data);
	}
}

void gene_insert_field_value(zval *fields, smart_str *field_str, smart_str *value_str, zval *field_value, char oq, char cq){
	zval *value = NULL;
	bool pre = 0;
	zend_string *key = NULL;
	zend_long id;
	array_init(field_value);
	ZEND_HASH_FOREACH_KEY_VAL(Z_ARRVAL_P(fields), id, key, value) {
    	if (pre) {
    		smart_str_appends(field_str, ",");
    		smart_str_appends(value_str, ",");
    	} else {
    		pre = 1;
    	}
        if (key) {
        	gene_quote_identifier(field_str, ZSTR_VAL(key), ZSTR_LEN(key), oq, cq);
        } else {
        	smart_str_append_long(field_str, id);
        }
        smart_str_appends(value_str, "?");
    	add_next_index_zval(field_value, value);
    	Z_TRY_ADDREF_P(value);
    } ZEND_HASH_FOREACH_END();
    smart_str_0(field_str);
    smart_str_0(value_str);
}

void gene_insert_field_value_batch(zval *fields, smart_str *field_str, smart_str *value_str, zval *field_value, char oq, char cq) {
	zval *value = NULL;
	bool pre = 0;
	zend_string *key = NULL;
	zend_long id;
	array_init(field_value);
	ZEND_HASH_FOREACH_KEY_VAL(Z_ARRVAL_P(fields), id, key, value) {
    	if (pre) {
    		smart_str_appends(field_str, ",");
    		smart_str_appends(value_str, ",");
    	} else {
    		smart_str_appends(value_str, "(");
    		pre = 1;
    	}
        if (key) {
        	gene_quote_identifier(field_str, ZSTR_VAL(key), ZSTR_LEN(key), oq, cq);
        } else {
        	smart_str_append_long(field_str, id);
        }
        smart_str_appends(value_str, "?");
        add_next_index_zval(field_value, value);
        Z_TRY_ADDREF_P(value);
    } ZEND_HASH_FOREACH_END();
    smart_str_appends(value_str, ")");
    smart_str_0(field_str);
    smart_str_0(value_str);
}

void gene_insert_field_value_batch_other(zval *first, zval *fields, smart_str *value_str, zval *field_value) {
	zval *value = NULL;
	bool pre = 0;
	zend_string *key;
    zend_ulong index;
    ZEND_HASH_FOREACH_KEY(Z_ARRVAL_P(first), index, key) {
        value = key ? zend_hash_find(Z_ARRVAL_P(fields), key) : zend_hash_index_find(Z_ARRVAL_P(fields), index);
    	if (pre) {
    		smart_str_appends(value_str, ",");
    	} else {
    		smart_str_appends(value_str, "(");
    		pre = 1;
    	}
        smart_str_appends(value_str, "?");
        add_next_index_zval(field_value, value);
        Z_TRY_ADDREF_P(value);
    } ZEND_HASH_FOREACH_END();
    smart_str_appends(value_str, ")");
    smart_str_0(value_str);
}

void gene_update_field_value(zval *fields, smart_str *field_str, zval *field_value, char oq, char cq) {
	zval *value = NULL;
	bool pre = 0;
	zend_string *key = NULL;
	zend_long id;
	array_init(field_value);
	ZEND_HASH_FOREACH_KEY_VAL(Z_ARRVAL_P(fields), id, key, value) {
    	if (pre) {
    		smart_str_appends(field_str, ",");
    	} else {
    		pre = 1;
    	}
        if (key) {
        	gene_quote_identifier(field_str, ZSTR_VAL(key), ZSTR_LEN(key), oq, cq);
        } else {
        	smart_str_append_long(field_str, id);
        }
        smart_str_appends(field_str, "=?");
    	add_next_index_zval(field_value, value);
    	Z_TRY_ADDREF_P(value);
    } ZEND_HASH_FOREACH_END();
    smart_str_0(field_str);
}

bool gene_db_batch_valid(zval *rows, zval **first)
{
    zval *row;
    if (!rows || Z_TYPE_P(rows) != IS_ARRAY || !zend_hash_num_elements(Z_ARRVAL_P(rows))) return false;
    ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(rows), row) {
        zend_string *key;
        zend_ulong idx;
        if (Z_TYPE_P(row) != IS_ARRAY || !zend_hash_num_elements(Z_ARRVAL_P(row))) return false;
        if (!*first) { *first = row; continue; }
        if (zend_hash_num_elements(Z_ARRVAL_P(row)) != zend_hash_num_elements(Z_ARRVAL_P(*first))) return false;
        ZEND_HASH_FOREACH_KEY(Z_ARRVAL_P(*first), idx, key) {
            if (!(key ? zend_hash_exists(Z_ARRVAL_P(row), key) : zend_hash_index_exists(Z_ARRVAL_P(row), idx))) return false;
        } ZEND_HASH_FOREACH_END();
    } ZEND_HASH_FOREACH_END();
    return true;
}

static bool gene_db_word_in(const char *word, size_t len, const char *const *list)
{
    for (; *list; list++) {
        if (strlen(*list) == len && !strncasecmp(word, *list, len)) return true;
    }
    return false;
}

/* True only for a single SELECT that is certain to have no side effects.
 * Anything not recognized (unknown functions, locks, comments, variables,
 * escapes inside literals) is refused. */
bool gene_db_retry_read(const char *sql)
{
    static const char *const refused[] = {"for", "into", "lock", NULL};
    static const char *const before_paren[] = {
        "select", "distinct", "all", "any", "from", "join", "on", "where", "and", "or", "not", "in", "exists",
        "having", "by", "union", "when", "then", "else", "like", "between", "top", "using",
        "count", "sum", "min", "max", "avg", "coalesce", "ifnull", "nullif", "length", "lower", "upper",
        "abs", "round", NULL
    };
    const char *word = NULL;
    size_t len = 0;
    bool callable = false; /* previous token is a quoted or qualified name */
    bool dot = false;

    while (isspace((unsigned char)*sql)) sql++;
    if (strncasecmp(sql, "select", 6) || !isspace((unsigned char)sql[6])) return false;
    while (*sql) {
        unsigned char c = (unsigned char)*sql;
        if (isspace(c)) { sql++; continue; }
        if (isalnum(c) || c == '_' || c >= 0x80) {
            bool dotted = dot;
            dot = false;
            word = sql;
            while (isalnum((unsigned char)*sql) || *sql == '_' || (unsigned char)*sql >= 0x80) sql++;
            len = (size_t)(sql - word);
            callable = dotted;
            if (!dotted && gene_db_word_in(word, len, refused)) return false;
            continue;
        }
        if (c == '\'' || c == '"' || c == '`' || c == '[') {
            char end = c == '[' ? ']' : (char)c;
            for (sql++; *sql && *sql != end; sql++) {
                if (*sql == '\\') return false;
            }
            if (!*sql++) return false;
            word = NULL;
            callable = true;
            dot = false;
            continue;
        }
        if (c == ';' || c == '@' || c == '#' || c == '$' || c == '\\' ||
            (c == '-' && sql[1] == '-') || (c == '/' && sql[1] == '*')) return false;
        if (c == '(' && (callable || (word && !gene_db_word_in(word, len, before_paren)))) return false;
        callable = dot = c == '.';
        word = NULL;
        sql++;
    }
    return true;
}

bool gene_db_in_tx(zval *pdo)
{
    zval tx;
    bool in;
    gene_pdo_in_transaction(pdo, &tx);
    in = !EG(exception) && zend_is_true(&tx);
    zval_ptr_dtor(&tx);
    return in;
}

bool gene_db_recover(gene_db_link *link, bool in_tx, bool end_tx)
{
    zend_object *saved = EG(exception);
    zend_object *obj = gene_strip_obj(link->self);
    zval *prop, dead, off;
    bool ok = false;

    if (!saved) return false;
    /* Parked first: PHP calls are no-ops while an exception is pending. */
    EG(exception) = NULL;
    if (!checkPdoError(saved) && !(end_tx && gene_db_in_tx(zend_read_property(link->ce, obj, link->pdo_key, link->pdo_len, 1, NULL)))) {
        gene_discard_current_exception();
        EG(exception) = saved;
        return false;
    }
    /* Detach from the pool first, so free()/__destruct cannot hand the dead
     * connection to another borrower. */
    prop = zend_read_property(link->ce, obj, link->pool_key, link->pool_len, 1, NULL);
    if (prop && Z_TYPE_P(prop) == IS_OBJECT) {
        gene_pool_notify_remove(link->ce, link->self, link->pool_key, link->pool_len);
        zend_update_property_null(link->ce, obj, link->pool_key, link->pool_len);
    }
    /* Inside a transaction the dead connection stays: a fresh one would run
     * the remaining statements in autocommit mode. */
    if (!in_tx) {
        prop = zend_read_property(link->ce, obj, link->pdo_key, link->pdo_len, 1, NULL);
        ZVAL_COPY(&dead, prop);
        if (Z_TYPE(dead) == IS_OBJECT) gene_orm_version_discard(&dead);
        ZVAL_FALSE(&off);
        zend_update_property(link->ce, obj, link->pdo_key, link->pdo_len, &off);
        zval_ptr_dtor(&dead);
        ok = link->init(link->self, NULL) == 0 && !EG(exception);
        if (!ok) gene_log_diag(E_WARNING, "Gene\\Db: connection lost and reconnect failed");
    }
    gene_discard_current_exception();
    EG(exception) = saved;
    return ok;
}

bool gene_db_revive(gene_db_link *link)
{
    zval *pdo = zend_read_property(link->ce, gene_strip_obj(link->self), link->pdo_key, link->pdo_len, 1, NULL);
    if (EXPECTED(!pdo || Z_TYPE_P(pdo) != IS_FALSE)) return true;
    if (link->init(link->self, NULL) == 0 && !EG(exception)) return true;
    if (!EG(exception)) zend_throw_exception_ex(NULL, 0, "PDO reconnect failed");
    return false;
}

static void gene_push_bind(zval *params, zval *v)
{
    Z_TRY_ADDREF_P(v);
    add_next_index_zval(params, v);
}

bool gene_db_in_fragment(smart_str *out, const char *s, size_t len, zval *fields, zval *params)
{
    const char *p = s;
    zval *v;
    while (*p && isspace((unsigned char)*p)) p++;
    if (!*p || strlen(s) != len) goto invalid;
    if (!out->s || !ZSTR_LEN(out->s)) smart_str_appends(out, " WHERE ");
    if (!fields || Z_TYPE_P(fields) != IS_ARRAY) {
        smart_str_appends(out, s);
        if (fields) gene_push_bind(params, fields);
        return true;
    }
    if (!zend_hash_num_elements(Z_ARRVAL_P(fields))) goto invalid;
    for (; *p; ++p) {
        const char *q;
        bool comma = false;
        if ((p != s && (isalnum((unsigned char)p[-1]) || p[-1] == '_')) || strncasecmp(p, "in", 2)) continue;
        q = p + 2;
        while (isspace((unsigned char)*q)) q++;
        if (*q++ != '(') continue;
        while (isspace((unsigned char)*q)) q++;
        if (*q++ != '?') continue;
        while (isspace((unsigned char)*q)) q++;
        if (*q != ')') continue;
        smart_str_appendl(out, s, p-s);
        smart_str_appends(out, "in(");
        ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(fields), v) {
            smart_str_appends(out, comma ? ",?" : "?");
            comma = true;
            gene_push_bind(params, v);
        } ZEND_HASH_FOREACH_END();
        smart_str_appends(out, q);
        return true;
    }
    /* Column form: in('id', [1, 2]) => id in(?,?). */
    if (!strpbrk(s, "?()")) {
        bool comma = false;
        smart_str_appends(out, s);
        smart_str_appends(out, " in(");
        ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(fields), v) {
            smart_str_appends(out, comma ? ",?" : "?");
            comma = true;
            gene_push_bind(params, v);
        } ZEND_HASH_FOREACH_END();
        smart_str_appendc(out, ')');
        return true;
    }
invalid:
    zend_value_error("Expected a nonempty IN fragment and a nonempty list for IN(?)");
    return false;
}

static const char *gene_where_token(zval *arg, bool connector)
{
    static const char *allowed[] = {"and", "or", "=", "!=", "<>", "<", ">", "<=", ">=", "like", "not like", "in", "not in", "is null", "is not null"};
    char token[16];
    size_t n = 0;
    bool space = false;
    if (!arg) return connector ? "and" : "=";
    if (Z_TYPE_P(arg) != IS_STRING) return NULL;
    for (size_t i = 0; i < Z_STRLEN_P(arg); i++) {
        unsigned char c = Z_STRVAL_P(arg)[i];
        if (isspace(c)) { space = n != 0; continue; }
        if (!c || n + space >= sizeof(token)-1) return NULL;
        if (space) token[n++] = ' ';
        space = false;
        token[n++] = (char)tolower(c);
    }
    token[n] = 0;
    for (size_t i = connector ? 0 : 2; i < (connector ? 2 : sizeof(allowed)/sizeof(*allowed)); i++) {
        if (!strcmp(token, allowed[i])) return allowed[i];
    }
    return NULL;
}

void makeWhere(char oq, char cq, smart_str *where_str, zval *where, zval *field_value)
{
    zval *obj, binds, *v;
    zend_string *key;
    smart_str part = {0};
    bool pre = false;
    array_init(&binds);
    ZEND_HASH_FOREACH_STR_KEY_VAL(Z_ARRVAL_P(where), key, obj) {
        zval *value = obj, *group = NULL;
        const char *op = "=", *join = "and";
        bool list;
        ZVAL_DEREF(value);
        if (Z_TYPE_P(value) == IS_ARRAY) {
            HashTable *a = Z_ARRVAL_P(value);
            value = zend_hash_index_find(a, 0);
            op = gene_where_token(zend_hash_index_find(a, 1), false);
            join = gene_where_token(zend_hash_index_find(a, 2), true);
            group = zend_hash_index_find(a, 3);
            if (!key || !value || !op || !join || (group && (Z_TYPE_P(group) != IS_STRING ||
                !(zend_string_equals_literal(Z_STR_P(group), "(") || zend_string_equals_literal(Z_STR_P(group), ")"))))) goto invalid;
            ZVAL_DEREF(value);
        }
        if (!key && Z_TYPE_P(obj) == IS_STRING && zend_string_equals_literal(Z_STR_P(obj), ")")) {
            smart_str_appendc(&part, ')');
            continue;
        }
        if (pre) smart_str_append_printf(&part, " %s ", join);
        if (!key) {
            if (Z_TYPE_P(obj) != IS_STRING) goto invalid;
            smart_str_append(&part, Z_STR_P(obj));
            pre = !zend_string_equals_literal(Z_STR_P(obj), "(");
            continue;
        }
        pre = true;
        if (group && *Z_STRVAL_P(group) == '(') smart_str_appendc(&part, '(');
        gene_quote_identifier(&part, ZSTR_VAL(key), ZSTR_LEN(key), oq, cq);
        smart_str_append_printf(&part, " %s", op);
        list = !strcmp(op, "in") || !strcmp(op, "not in");
        if (list && Z_TYPE_P(value) == IS_ARRAY) {
            bool comma = false;
            if (!zend_hash_num_elements(Z_ARRVAL_P(value))) goto invalid;
            smart_str_appendc(&part, '(');
            ZEND_HASH_FOREACH_VAL(Z_ARRVAL_P(value), v) {
                smart_str_appends(&part, comma ? ",?" : "?");
                comma = true;
                gene_push_bind(&binds, v);
            } ZEND_HASH_FOREACH_END();
            smart_str_appendc(&part, ')');
        } else if (strcmp(op, "is null") && strcmp(op, "is not null")) {
            if (Z_TYPE_P(value) == IS_ARRAY) goto invalid;
            smart_str_appends(&part, list ? "(?)" : " ?");
            gene_push_bind(&binds, value);
        }
        if (group && *Z_STRVAL_P(group) == ')') smart_str_appendc(&part, ')');
    } ZEND_HASH_FOREACH_END();
    if (part.s) {
        if (!where_str->s || !ZSTR_LEN(where_str->s)) smart_str_appends(where_str, " WHERE ");
        smart_str_append(where_str, part.s);
        SEPARATE_ARRAY(field_value);
        ZEND_HASH_FOREACH_VAL(Z_ARRVAL(binds), v) { gene_push_bind(field_value, v); } ZEND_HASH_FOREACH_END();
    }
    goto done;
invalid:
    zend_value_error("Invalid array where value, operator or connector");
done:
    smart_str_free(&part);
    zval_ptr_dtor(&binds);
    smart_str_0(where_str);
}

bool checkPdoError(zend_object *ex) {
	zval *msg;
	zend_class_entry *ce;
	zval zv, rv;
	int i;
	const char *pdoErrorStr[9] = { "server has gone away", "no connection to the server", "Lost connection",
			"is dead or not enabled", "Error while sending", "server closed the connection unexpectedly",
			"Error writing data to the connection", "Resource deadlock avoided", "failed with errno" };

	ZVAL_OBJ(&zv, ex);
	ZVAL_UNDEF(&rv);
	ce = Z_OBJCE(zv);

	msg = zend_read_property(ce, gene_strip_obj(&zv), ZEND_STRL("message"), 0, &rv);
	if (msg && Z_TYPE_P(msg) == IS_STRING) {
		for (i = 0; i < 9; i++) {
			if (strstr(Z_STRVAL_P(msg), pdoErrorStr[i]) != NULL) {
				if (!Z_ISUNDEF(rv)) zval_ptr_dtor(&rv);
				return 1;
			}
		}
	}
	if (!Z_ISUNDEF(rv)) zval_ptr_dtor(&rv);
	return 0;
}

/* orderBy(column, direction, allow): the only ORDER BY entry meant for user
 * input. With an allow list the column must be one of its values (list form)
 * or keys (alias => real column form); without one it must be a plain
 * identifier / dot path. Direction is strictly ASC or DESC. Throws
 * ValueError and returns NULL on rejection. */
zend_string *gene_db_order_by_build(zend_string *column, zend_string *direction, HashTable *allow)
{
    zend_string *real = column;
    const char *dir = "ASC";
    if (direction && ZSTR_LEN(direction)) {
        if (zend_string_equals_literal_ci(direction, "desc")) {
            dir = "DESC";
        } else if (!zend_string_equals_literal_ci(direction, "asc")) {
            zend_value_error("orderBy(): direction must be ASC or DESC");
            return NULL;
        }
    }
    if (allow && zend_hash_num_elements(allow)) {
        zval *v;
        zend_string *k;
        real = NULL;
        ZEND_HASH_FOREACH_STR_KEY_VAL(allow, k, v) {
            if (k) {
                if (zend_string_equals(k, column) && Z_TYPE_P(v) == IS_STRING) {
                    real = Z_STR_P(v);
                    break;
                }
            } else if (Z_TYPE_P(v) == IS_STRING && zend_string_equals(Z_STR_P(v), column)) {
                real = Z_STR_P(v);
                break;
            }
        } ZEND_HASH_FOREACH_END();
        if (!real) {
            zend_value_error("orderBy(): column '%s' is not in the allow list", ZSTR_VAL(column));
            return NULL;
        }
    }
    if (!gene_db_valid_identifier(real)) {
        zend_value_error("orderBy(): invalid column identifier");
        return NULL;
    }
    return zend_strpprintf(0, "%s %s", ZSTR_VAL(real), dir);
}

/* Development-only (gene.run_environment=0) hint: a raw sql() call that
 * carries a quoted string literal but no bind values is the classic shape
 * of string interpolation. Notice only; the statement is not altered. */
void gene_db_sql_literal_check(const char *sql, size_t len, zval *binds)
{
    if (GENE_G(run_environment) || !len) return;
    if (binds && ((Z_TYPE_P(binds) == IS_ARRAY && zend_hash_num_elements(Z_ARRVAL_P(binds))) ||
                  (Z_TYPE_P(binds) != IS_ARRAY && Z_TYPE_P(binds) != IS_NULL))) {
        return;
    }
    if (memchr(sql, '\'', len)) {
        gene_log_diag(E_NOTICE, "sql() received a quoted literal without bind values; use ? placeholders for user input: %.120s", sql);
    }
}

/*
 * Local variables:
 * tab-width: 4
 * c-basic-offset: 4
 * End:
 * vim600: sw=4 ts=4 fdm=marker
 * vim<600: sw=4 ts=4
 */
