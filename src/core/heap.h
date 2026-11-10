/*
 * heap.h - binary min-heap and max-heap of (distance, id, node) items (K).
 *
 * Order is by (dist, id): smaller distance first, ties broken by smaller ID.
 * This total order makes every search deterministic.
 *   min-heap: top is the smallest item (search frontier)
 *   max-heap: top is the largest item (bounded "best so far" set)
 */
#ifndef FDB_HEAP_H
#define FDB_HEAP_H

#include <stddef.h>
#include <stdint.h>
#include "fdb.h"

typedef struct {
  double dist;
  FdbId id;
  uint32_t node;
} FdbHeapItem;

typedef struct {
  FdbHeapItem *a;
  size_t len;
  size_t cap;
  int is_max;   /* 0 = min-heap, 1 = max-heap */
} FdbHeap;

/* 1 if x comes before y in (dist, id) order. */
int heap_item_less(const FdbHeapItem *x, const FdbHeapItem *y);

FdbStatus heap_init(FdbHeap *h, size_t cap, int is_max);
void heap_free(FdbHeap *h);
void heap_clear(FdbHeap *h);
FdbStatus heap_reserve(FdbHeap *h, size_t cap);
FdbStatus heap_push(FdbHeap *h, FdbHeapItem it);       /* grows as needed */
int heap_pop(FdbHeap *h, FdbHeapItem *out);            /* 1 if an item was popped */
const FdbHeapItem *heap_top(const FdbHeap *h);         /* NULL if empty */

/* Max-heap only: keep the `bound` smallest items seen. If the heap is not
 * full the item is pushed; otherwise it replaces the top if it is smaller.
 * *accepted is set to 1 if the item was kept. bound must be >= 1. */
FdbStatus heap_push_bounded(FdbHeap *h, FdbHeapItem it, size_t bound, int *accepted);

/* Drain the heap into out (room for h->len items) in ascending (dist, id)
 * order. Returns the number written. The heap is empty afterwards. */
size_t heap_drain_sorted(FdbHeap *h, FdbHeapItem *out);

#endif
