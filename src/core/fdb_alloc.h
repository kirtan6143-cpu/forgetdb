/*
 * fdb_alloc.h - allocation wrappers used by every engine module (K).
 *
 * They behave exactly like malloc/calloc/realloc, except that a test can
 * make a chosen allocation fail, to prove that every FDB_ERR_OOM path leaves
 * the database unchanged (see tests/test_ops_fuzz.c). scripts/check_banned.sh
 * rejects raw malloc/calloc/realloc in src/ so new code stays testable.
 * free() is used directly.
 */
#ifndef FDB_ALLOC_H
#define FDB_ALLOC_H

#include <stddef.h>

void *fdb_malloc(size_t n);
void *fdb_calloc(size_t count, size_t size);
void *fdb_realloc(void *p, size_t n);

/* TEST HOOK. Make the n-th allocation from now return NULL (n >= 1), once.
 * n = 0 turns injected failures off. Never call this outside tests. */
void fdb_alloc_fail_nth(unsigned long n);
/* Number of allocations made through the wrappers since the program started. */
unsigned long fdb_alloc_count(void);

#endif
