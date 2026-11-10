/* fdb_wipe.h - explicit memory wipe the compiler cannot remove (K). */
#ifndef FDB_WIPE_H
#define FDB_WIPE_H

#include <stddef.h>

/* Set n bytes at p to zero through a volatile pointer, so the stores
 * cannot be optimised away even if the memory is freed right after. */
void fdb_wipe(void *p, size_t n);

/* 1 if all n bytes at p are zero, else 0. */
int fdb_is_zero(const void *p, size_t n);

#endif
