/* fdb_alloc.c - allocation wrappers with a test failure hook (K).
 * The engine is single-threaded (ARCHITECTURE section 1), so plain
 * static counters are enough. */
#include "fdb_alloc.h"

#include <stdlib.h>

static unsigned long fail_countdown = 0; /* 0 = off */
static unsigned long total = 0;

static int should_fail(void) {
  total++;
  if (fail_countdown == 0) return 0;
  fail_countdown--;
  return fail_countdown == 0;
}

void *fdb_malloc(size_t n) { return should_fail() ? NULL : malloc(n ? n : 1); }

void *fdb_calloc(size_t count, size_t size) {
  if (should_fail()) return NULL;
  return calloc(count ? count : 1, size ? size : 1);
}

void *fdb_realloc(void *p, size_t n) { return should_fail() ? NULL : realloc(p, n ? n : 1); }

void fdb_alloc_fail_nth(unsigned long n) { fail_countdown = n; }

unsigned long fdb_alloc_count(void) { return total; }
