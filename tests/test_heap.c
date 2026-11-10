/* test_heap.c - min-heap and bounded max-heap against a sorted reference (K).
 * Step 3. Random pushes and pops, ties broken by ID, capacity bound. */
#include "test_util.h"

#include "heap.h"

static int cmp_items(const void *pa, const void *pb) {
  const FdbHeapItem *a = (const FdbHeapItem *)pa, *b = (const FdbHeapItem *)pb;
  if (a->dist != b->dist) return a->dist < b->dist ? -1 : 1;
  return (a->id > b->id) - (a->id < b->id);
}

static FdbHeapItem item(double d, FdbId id) {
  FdbHeapItem it;
  it.dist = d;
  it.id = id;
  it.node = (uint32_t)id;
  return it;
}

static void test_order(void) {
  FdbHeapItem a = item(1.0, 5), b = item(1.0, 6), c = item(0.5, 9);
  CHECK(heap_item_less(&a, &b));   /* same distance: smaller id first */
  CHECK(!heap_item_less(&b, &a));
  CHECK(heap_item_less(&c, &a));
  CHECK(!heap_item_less(&a, &a));
}

static void test_min_heap_random(void) {
  TuRng r = {42};
  int round;
  for (round = 0; round < 50; round++) {
    FdbHeap h;
    size_t n = (size_t)tu_below(&r, 300) + 1, i;
    FdbHeapItem *ref = (FdbHeapItem *)malloc(n * sizeof *ref);
    REQUIRE(ref != NULL);
    CHECK_STATUS(heap_init(&h, 4, 0), FDB_OK); /* small start: forces growth */
    for (i = 0; i < n; i++) {
      /* few distinct distances, so ties happen often */
      ref[i] = item((double)tu_below(&r, 10), (FdbId)tu_below(&r, 1000000));
      ref[i].id = ref[i].id * 1000 + i; /* unique IDs */
      CHECK_STATUS(heap_push(&h, ref[i]), FDB_OK);
    }
    qsort(ref, n, sizeof *ref, cmp_items);
    for (i = 0; i < n; i++) {
      FdbHeapItem got;
      CHECK(heap_top(&h) != NULL);
      CHECK(heap_pop(&h, &got) == 1);
      CHECK(got.dist == ref[i].dist && got.id == ref[i].id);
    }
    CHECK(heap_pop(&h, NULL) == 0);
    CHECK(heap_top(&h) == NULL);
    heap_free(&h);
    free(ref);
  }
}

static void test_max_heap_bounded(void) {
  TuRng r = {7};
  int round;
  for (round = 0; round < 50; round++) {
    FdbHeap h;
    size_t n = (size_t)tu_below(&r, 400) + 1, bound = (size_t)tu_below(&r, 40) + 1, i, m;
    FdbHeapItem *ref = (FdbHeapItem *)malloc(n * sizeof *ref);
    FdbHeapItem *out = (FdbHeapItem *)malloc(n * sizeof *out);
    REQUIRE(ref != NULL && out != NULL);
    CHECK_STATUS(heap_init(&h, 1, 1), FDB_OK);
    for (i = 0; i < n; i++) {
      int acc;
      ref[i] = item((double)tu_below(&r, 20) / 4.0, (FdbId)(i * 7919 % 100003));
      CHECK_STATUS(heap_push_bounded(&h, ref[i], bound, &acc), FDB_OK);
      CHECK(h.len <= bound);
    }
    qsort(ref, n, sizeof *ref, cmp_items);
    m = heap_drain_sorted(&h, out);
    CHECK(m == (n < bound ? n : bound));
    for (i = 0; i < m; i++) CHECK(out[i].dist == ref[i].dist && out[i].id == ref[i].id);
    CHECK(h.len == 0);
    heap_free(&h);
    free(ref);
    free(out);
  }
}

static void test_bounded_edges(void) {
  FdbHeap h, mn;
  int acc = -1;
  CHECK_STATUS(heap_init(&h, 2, 1), FDB_OK);
  CHECK_STATUS(heap_init(&mn, 2, 0), FDB_OK);
  CHECK_STATUS(heap_push_bounded(&h, item(1, 1), 0, &acc), FDB_ERR_BAD_ARG);
  CHECK_STATUS(heap_push_bounded(&mn, item(1, 1), 3, &acc), FDB_ERR_BAD_ARG); /* max-heap only */
  CHECK_STATUS(heap_push_bounded(&h, item(5, 1), 2, &acc), FDB_OK);
  CHECK(acc == 1);
  CHECK_STATUS(heap_push_bounded(&h, item(3, 2), 2, &acc), FDB_OK);
  CHECK(acc == 1);
  CHECK_STATUS(heap_push_bounded(&h, item(9, 3), 2, &acc), FDB_OK);
  CHECK(acc == 0); /* worse than both: rejected */
  CHECK_STATUS(heap_push_bounded(&h, item(5, 0), 2, &acc), FDB_OK);
  CHECK(acc == 1); /* same distance as top (5, id 1) but smaller id: replaces it */
  CHECK(heap_top(&h)->id == 0);
  CHECK_STATUS(heap_push_bounded(&h, item(5, 4), 2, &acc), FDB_OK);
  CHECK(acc == 0); /* same distance, larger id: rejected */
  heap_clear(&h);
  CHECK(h.len == 0);
  heap_free(&h);
  heap_free(&mn);
}

static void test_min_drain(void) {
  FdbHeap h;
  FdbHeapItem out[5];
  size_t n;
  CHECK_STATUS(heap_init(&h, 2, 0), FDB_OK);
  CHECK_STATUS(heap_push(&h, item(3, 1)), FDB_OK);
  CHECK_STATUS(heap_push(&h, item(1, 9)), FDB_OK);
  CHECK_STATUS(heap_push(&h, item(2, 2)), FDB_OK);
  CHECK_STATUS(heap_push(&h, item(1, 4)), FDB_OK);
  n = heap_drain_sorted(&h, out);
  CHECK(n == 4 && h.len == 0);
  CHECK(out[0].id == 4 && out[1].id == 9 && out[2].id == 2 && out[3].id == 1);
  heap_free(&h);
}

int main(void) {
  test_order();
  test_min_drain();
  test_min_heap_random();
  test_max_heap_bounded();
  test_bounded_edges();
  return tu_finish("test_heap");
}
