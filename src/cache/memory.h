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

#ifndef GENE_MEMORY_H
#define GENE_MEMORY_H
#define GENE_MEMORY_SAFE	"safe"
#define PHP_GENE_URL_PARAMS ":gene_url"
/* Skip read locks when worker_ready is set AND no business-layer write has
 * happened since the freeze: only then is the persistent cache truly
 * read-only. The first Gene\Cache request-time write sets
 * cache_business_dirty, after which readers take the rwlock again so a
 * concurrent set/del/evict cannot move or free memory under them.
 * In FPM mode worker_ready is always 0, so locks are always taken (correct). */
#define GENE_MEMORY_IS_BUSINESS() (GENE_G(cache_layer_memory_write_depth) > 0)
#define GENE_MEMORY_TABLE() (GENE_MEMORY_IS_BUSINESS() ? GENE_G(business_cache) : GENE_G(cache))
#define GENE_MEMORY_EXPIRY_TABLE() (GENE_MEMORY_IS_BUSINESS() ? GENE_G(business_cache_expiry) : GENE_G(cache_expiry))
#ifdef ZTS
#define GENE_CACHE_RDLOCK() do { if (GENE_MEMORY_IS_BUSINESS()) gene_rwlock_rdlock(&GENE_G(business_cache_lock)); else if (!GENE_G(worker_ready)) gene_rwlock_rdlock(&GENE_G(cache_lock)); } while (0)
#define GENE_CACHE_RDUNLOCK() do { if (GENE_MEMORY_IS_BUSINESS()) gene_rwlock_rdunlock(&GENE_G(business_cache_lock)); else if (!GENE_G(worker_ready)) gene_rwlock_rdunlock(&GENE_G(cache_lock)); } while (0)
#define GENE_CACHE_WRLOCK() do { if (GENE_MEMORY_IS_BUSINESS()) gene_rwlock_wrlock(&GENE_G(business_cache_lock)); else gene_rwlock_wrlock(&GENE_G(cache_lock)); } while (0)
#define GENE_CACHE_WRUNLOCK() do { if (GENE_MEMORY_IS_BUSINESS()) gene_rwlock_wrunlock(&GENE_G(business_cache_lock)); else gene_rwlock_wrunlock(&GENE_G(cache_lock)); } while (0)
#else
#define GENE_CACHE_RDLOCK() do {} while (0)
#define GENE_CACHE_RDUNLOCK() do {} while (0)
#define GENE_CACHE_WRLOCK() do {} while (0)
#define GENE_CACHE_WRUNLOCK() do {} while (0)
#endif

/* Bracket each direct gene_memory_set()/gene_memory_del()/gene_memory_adjust()
 * call from Gene\Cache's own methods (cache.c) AND from Gene\Memory's own
 * PHP-facing set/del/rateLimit/lock/unlock/incr/decr/mset (memory.c) —
 * [GENE_FIX:2026-08-24 MEM-RW]. Do not span gene_cache_call() or other
 * userland callbacks; keep the bracket tight around the leaf write call
 * itself. See gene_memory_write_allowed(). */
#define GENE_CACHE_LAYER_MEMORY_WRITE_ENTER() do { \
	GENE_G(cache_layer_memory_write_depth)++; \
	GENE_G(cache_business_dirty) = 1; \
} while (0)
#define GENE_CACHE_LAYER_MEMORY_WRITE_LEAVE() do { \
	if (GENE_G(cache_layer_memory_write_depth) > 0) { \
		GENE_G(cache_layer_memory_write_depth)--; \
	} \
} while (0)

#define PALLOC_HASHTABLE(ht)   do {                                                       \
	(ht) = (HashTable*) pemalloc(sizeof(HashTable), 1);                                    \
	if ((ht) == NULL) {                                                                   \
		zend_error(E_ERROR, "Cannot allocate persistent HashTable, out enough memory?");  \
	}                                                                                     \
} while(0)

struct _filenode {
	zend_long stime;
	zend_long ftime;
	zend_long validity;
	zend_long fmtime;   /* mtime of the last failed import, -1 = none */
	zend_long ftry;     /* time of the last failed import attempt */
	int status;
};

/* cache_easy (Application::load) bounds: max entries and eviction budget per insert. */
#define GENE_FILE_CACHE_EASY_MAX    4096
#define GENE_FILE_CACHE_EASY_SWEEP  64
/* minimum seconds between re-import attempts of a path whose mtime is unchanged since a failure */
#define GENE_FILE_CACHE_EASY_RETRY  5

typedef struct _filenode filenode;

extern zend_class_entry *gene_memory_ce;

void gene_memory_init();
int gene_memory_write_allowed(const char *op);
void gene_memory_expiry_reclaim(void);
void gene_hash_destroy(HashTable *ht);
/* [GENE_MEM:2026-06-19 M1] Free the Gene\Cache business-partition LRU tracking
 * set (and its persistent key copies). Safe no-op when tracking is inactive. */
void gene_cache_lru_destroy(void);
void gene_memory_set(char *keyString, size_t keyString_len, zval *zvalue, zend_long validity);
void gene_memory_cache_set(char *key, size_t len, zval *value, zend_long ttl);
zval * gene_memory_get(char *keyString, size_t keyString_len);
int gene_business_memory_get_copy(char *keyString, size_t keyString_len, zval *dst);
/* [GENE_PERF:2026-04-19] gene_memory_get_quick collapsed to macro — it was an alias
 * of gene_memory_get. Macro expansion eliminates one function call per lookup on
 * the hottest router dispatch path (router_tree/router_event/router_conf lookups
 * per request). Signature preserved for source-level compatibility. */
#define gene_memory_get_quick(k, l) gene_memory_get((k), (l))
/* [GENE_PERF:2026-04-24 v5.5.8] Batched single-lock lookup for the 3 consecutive
 * persistent-cache reads that happen on every router dispatch (tree/event/conf).
 * Reduces 3× RDLOCK/RDUNLOCK atomics to 1× under ZTS and under non-ZTS prior to
 * workerReady(). Any out1/out2/out3 may be NULL if not needed. */
void gene_memory_get_triple(
	const char *k1, size_t k1_len, zval **out1,
	const char *k2, size_t k2_len, zval **out2,
	const char *k3, size_t k3_len, zval **out3);
zval * gene_memory_get_by_config(char *keyString, size_t keyString_len,char *path);
void gene_memory_set_by_router(char *keyString, size_t keyString_len, char *path, zval *zvalue, zend_long validity);
zend_long gene_memory_getTime(char *keyString, size_t keyString_len);
int gene_memory_exists(char *keyString, size_t keyString_len);
int gene_memory_del(char *keyString, size_t keyString_len);
/* [GENE_SEC:2026-11-01 R2] Memory::incr core: ttl applies on creation
 * (fresh/expired key); used by Gene\Throttle's allocation-free fast path. */
zend_long gene_memory_incr_ttl(zval *self, zend_string *keyString, zend_long step, zend_long ttl, zend_bool *ok);
void gene_file_cache_easy_dtor(zval *zv);
bool file_cache_easy_snapshot(const char *key, size_t len, filenode *out);
bool file_cache_easy_claim(const char *key, size_t len, zend_long now, zend_long validity, filenode *out);
bool file_cache_easy_insert(const char *key, size_t len, const filenode *n);
void file_cache_easy_commit(const char *key, size_t len, zend_long ftime, zend_long fmtime, zend_long ftry);
void file_cache_easy_release(const char *key, size_t len);
bool file_cache_easy_expire(const char *key, size_t len, zend_long now, zend_long ttl);

void gene_memory_hash_copy_local(HashTable *target, HashTable *source);
zval * gene_memory_zval_local(zval *dst, zval *source);
/* [GENE_FIX:2026-08-23 UAF-2] Request-scope deep copy (no borrowed persistent
 * pointers) for Gene\Cache business reads; see memory.c. */
zval * gene_memory_zval_local_copy(zval *dst, zval *source);
/* [GENE_PERF:2026-11-04 V3-3.3] Free business values retired while borrowed
 * (gene.memory_business_zero_copy). Clear memory_business_borrowed first. */
void gene_memory_business_retired_drain(void);
/* [GENE_FIX:2026-08-23 UAF-1] Reserve headroom in GENE_G(cache) at the
 * workerReady() freeze boundary so post-freeze business inserts never trigger
 * a perealloc of the bucket array (which would invalidate every borrowed
 * route/DI/config pointer). */
void gene_memory_reserve(void);
/* [GENE_FIX:2026-08-23 AUTO-RESERVE] Effective reserve used by
 * gene_memory_reserve(): auto-corrects the contradictory
 * cache_reserve <= cache_max_items combination upward; see memory.c. */
zend_long gene_cache_effective_reserve(void);

GENE_MINIT_FUNCTION (memory);

#endif
