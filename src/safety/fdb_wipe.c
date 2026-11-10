/* fdb_wipe.c - explicit wipe (K).
 *
 * memset() before free() may be removed by the optimiser ("dead store
 * elimination"). Writing through a volatile pointer forces every store. */
#include "fdb_wipe.h"

void fdb_wipe(void *p, size_t n) {
  volatile unsigned char *v = (volatile unsigned char *)p;
  if (p == NULL) return;
  while (n > 0) {
    *v = 0;
    v++;
    n--;
  }
}

int fdb_is_zero(const void *p, size_t n) {
  const unsigned char *b = (const unsigned char *)p;
  unsigned char acc = 0;
  size_t i;
  if (p == NULL) return n == 0;
  for (i = 0; i < n; i++) acc |= b[i];
  return acc == 0;
}
