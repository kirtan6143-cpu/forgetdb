/* reverse.c - incoming-edge lists kept in sync by graph.c (K). */
#include "reverse.h"
#include "fdb_alloc.h"

#include <stdlib.h>
#include <string.h>

FdbStatus idxlist_reserve(FdbIdxList *l, uint32_t cap) {
  uint32_t *ni;
  if (cap <= l->cap) return FDB_OK;
  if ((uint64_t)cap * sizeof(uint32_t) > (uint64_t)SIZE_MAX) return FDB_ERR_OOM; /* 32-bit hosts */
  ni = (uint32_t *)fdb_realloc(l->items, (size_t)cap * sizeof(uint32_t));
  if (ni == NULL) return FDB_ERR_OOM;
  l->items = ni;
  l->cap = cap;
  return FDB_OK;
}

FdbStatus idxlist_push(FdbIdxList *l, uint32_t v) {
  if (l->len == l->cap) {
    uint32_t nc;
    FdbStatus s;
    if (l->cap >= UINT32_MAX / 2) return FDB_ERR_OOM;
    nc = l->cap ? l->cap * 2 : 4;
    s = idxlist_reserve(l, nc);
    if (s != FDB_OK) return s;
  }
  l->items[l->len++] = v;
  return FDB_OK;
}

long idxlist_find(const FdbIdxList *l, uint32_t v) {
  uint32_t i;
  for (i = 0; i < l->len; i++)
    if (l->items[i] == v) return (long)i;
  return -1;
}

void idxlist_free(FdbIdxList *l) {
  free(l->items);
  l->items = NULL;
  l->len = l->cap = 0;
}

FdbStatus rev_add(FdbNode *v_node, uint32_t u) {
  return idxlist_push(&v_node->in, u);
}

FdbStatus rev_remove(FdbNode *v_node, uint32_t u) {
  long i = idxlist_find(&v_node->in, u);
  if (i < 0) return FDB_ERR_INVARIANT;
  /* order of incoming lists does not matter: swap with the last entry */
  v_node->in.items[i] = v_node->in.items[v_node->in.len - 1];
  v_node->in.len--;
  return FDB_OK;
}
