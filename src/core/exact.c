/* exact.c - brute-force answer key (K). */
#include "exact.h"
#include "fdb_alloc.h"

#include <stdlib.h>

FdbStatus exact_topk(Fdb *db, const float *q, size_t k, Hit *hits, size_t *count) {
  FdbHeap h;
  FdbHeapItem *tmp;
  size_t want, i, n;
  uint32_t u;
  FdbStatus s;
  *count = 0;
  want = k < db->live_count ? k : (size_t)db->live_count;
  if (want == 0) return FDB_OK;
  s = heap_init(&h, want, 1);
  if (s != FDB_OK) return s;
  for (u = 0; u < db->n_nodes; u++) {
    FdbHeapItem it;
    int acc;
    if (db->nodes[u].state != FDB_NODE_LIVE) continue;
    if (!fdbi_dist_to_node(db, q, u, &it.dist)) continue;
    it.id = db->nodes[u].id;
    it.node = u;
    s = heap_push_bounded(&h, it, want, &acc); /* cannot grow past want: reserved */
    if (s != FDB_OK) { heap_free(&h); return s; }
  }
  if (h.len == 0) { heap_free(&h); return FDB_OK; }
  tmp = (FdbHeapItem *)fdb_malloc(h.len * sizeof(FdbHeapItem));
  if (tmp == NULL) { heap_free(&h); return FDB_ERR_OOM; }
  n = heap_drain_sorted(&h, tmp);
  for (i = 0; i < n; i++) {
    hits[i].id = tmp[i].id;
    hits[i].distance = tmp[i].dist;
  }
  *count = n;
  free(tmp);
  heap_free(&h);
  return FDB_OK;
}
