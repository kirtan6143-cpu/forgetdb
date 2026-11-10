/* heap.c - binary heaps with (dist, id) tie-break (K). */
#include "heap.h"
#include "fdb_alloc.h"

#include <stdlib.h>
#include <string.h>

int heap_item_less(const FdbHeapItem *x, const FdbHeapItem *y) {
  if (x->dist < y->dist) return 1;
  if (x->dist > y->dist) return 0;
  return x->id < y->id;
}

/* "a should be above b" in this heap */
static int above(const FdbHeap *h, const FdbHeapItem *a, const FdbHeapItem *b) {
  return h->is_max ? heap_item_less(b, a) : heap_item_less(a, b);
}

FdbStatus heap_init(FdbHeap *h, size_t cap, int is_max) {
  if (h == NULL) return FDB_ERR_BAD_ARG;
  memset(h, 0, sizeof *h);
  h->is_max = is_max ? 1 : 0;
  return heap_reserve(h, cap ? cap : 16);
}

void heap_free(FdbHeap *h) {
  if (h == NULL) return;
  free(h->a);
  h->a = NULL;
  h->len = h->cap = 0;
}

void heap_clear(FdbHeap *h) { h->len = 0; }

FdbStatus heap_reserve(FdbHeap *h, size_t cap) {
  FdbHeapItem *na;
  if (cap <= h->cap) return FDB_OK;
  if (cap > SIZE_MAX / sizeof(FdbHeapItem)) return FDB_ERR_OOM;
  na = (FdbHeapItem *)fdb_realloc(h->a, cap * sizeof(FdbHeapItem));
  if (na == NULL) return FDB_ERR_OOM;
  h->a = na;
  h->cap = cap;
  return FDB_OK;
}

static void sift_up(FdbHeap *h, size_t i) {
  FdbHeapItem it = h->a[i];
  while (i > 0) {
    size_t p = (i - 1) / 2;
    if (!above(h, &it, &h->a[p])) break;
    h->a[i] = h->a[p];
    i = p;
  }
  h->a[i] = it;
}

static void sift_down(FdbHeap *h, size_t i) {
  FdbHeapItem it = h->a[i];
  for (;;) {
    size_t l = 2 * i + 1, r = l + 1, c;
    if (l >= h->len) break;
    c = (r < h->len && above(h, &h->a[r], &h->a[l])) ? r : l;
    if (!above(h, &h->a[c], &it)) break;
    h->a[i] = h->a[c];
    i = c;
  }
  h->a[i] = it;
}

FdbStatus heap_push(FdbHeap *h, FdbHeapItem it) {
  if (h->len == h->cap) {
    size_t nc;
    FdbStatus s;
    if (h->cap > SIZE_MAX / 2) return FDB_ERR_OOM;
    nc = h->cap ? h->cap * 2 : 16;
    s = heap_reserve(h, nc);
    if (s != FDB_OK) return s;
  }
  h->a[h->len] = it;
  sift_up(h, h->len);
  h->len++;
  return FDB_OK;
}

int heap_pop(FdbHeap *h, FdbHeapItem *out) {
  if (h->len == 0) return 0;
  if (out != NULL) *out = h->a[0];
  h->len--;
  if (h->len > 0) {
    h->a[0] = h->a[h->len];
    sift_down(h, 0);
  }
  return 1;
}

const FdbHeapItem *heap_top(const FdbHeap *h) {
  return h->len ? &h->a[0] : NULL;
}

FdbStatus heap_push_bounded(FdbHeap *h, FdbHeapItem it, size_t bound, int *accepted) {
  int dummy;
  if (accepted == NULL) accepted = &dummy;
  *accepted = 0;
  if (!h->is_max || bound == 0) return FDB_ERR_BAD_ARG;
  if (h->len < bound) {
    FdbStatus s = heap_push(h, it);
    if (s == FDB_OK) *accepted = 1;
    return s;
  }
  if (heap_item_less(&it, &h->a[0])) {
    h->a[0] = it;
    sift_down(h, 0);
    *accepted = 1;
  }
  return FDB_OK;
}

size_t heap_drain_sorted(FdbHeap *h, FdbHeapItem *out) {
  size_t n = h->len, i;
  if (h->is_max) {
    /* pop largest first, fill from the back */
    for (i = n; i > 0; i--) heap_pop(h, &out[i - 1]);
  } else {
    for (i = 0; i < n; i++) heap_pop(h, &out[i]);
  }
  return n;
}
