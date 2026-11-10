/* search.c - beam search with two heaps and generation-stamped visited (K). */
#include "search.h"

#include <stdlib.h>
#include <string.h>

#include "exact.h"
#include "fdb_alloc.h"

/* Make sure the visited array covers every node, then start a new
 * generation. A node is "visited in this query" iff visited[u] == gen. */
static FdbStatus visited_begin(Fdb *db) {
  if (db->cap_visited < db->n_nodes) {
    uint32_t nc = db->cap_visited ? db->cap_visited : 64;
    uint32_t *nv;
    while (nc < db->n_nodes) {
      if (nc > UINT32_MAX / 2) { nc = db->n_nodes; break; }
      nc *= 2;
    }
    nv = (uint32_t *)fdb_realloc(db->visited, (size_t)nc * sizeof(uint32_t));
    if (nv == NULL) return FDB_ERR_OOM;
    memset(nv + db->cap_visited, 0, (size_t)(nc - db->cap_visited) * sizeof(uint32_t));
    db->visited = nv;
    db->cap_visited = nc;
  }
  db->visit_gen++;
  if (db->visit_gen == 0) { /* wrapped after 4 billion queries: clear once */
    memset(db->visited, 0, (size_t)db->cap_visited * sizeof(uint32_t));
    db->visit_gen = 1;
  }
  return FDB_OK;
}

FdbStatus search_beam(Fdb *db, const float *q, size_t ef, FdbHeapItem *out, size_t *n) {
  *n = 0;
  if (db->entry == FDB_NO_NODE) return ef == 0 ? FDB_ERR_BAD_ARG : FDB_OK;
  return search_beam_from(db, q, ef, db->entry, out, n);
}

FdbStatus search_beam_from(Fdb *db, const float *q, size_t ef, uint32_t start,
                           FdbHeapItem *out, size_t *n) {
  FdbHeap *fr = &db->frontier, *best = &db->best;
  FdbHeapItem it, c;
  FdbStatus s;
  int acc;
  *n = 0;
  if (ef == 0) return FDB_ERR_BAD_ARG;
  if (start >= db->n_nodes || db->nodes[start].state == FDB_NODE_ZEROED) return FDB_ERR_BAD_ARG;
  s = visited_begin(db);
  if (s != FDB_OK) return s;
  heap_clear(fr);
  heap_clear(best);
  s = heap_reserve(best, ef + 1);
  if (s != FDB_OK) return s;

  if (!fdbi_dist_to_node(db, q, start, &it.dist)) return FDB_ERR_INVARIANT;
  it.id = db->nodes[start].id;
  it.node = start;
  db->visited[start] = db->visit_gen;
  if ((s = heap_push(fr, it)) != FDB_OK) return s;
  if ((s = heap_push_bounded(best, it, ef, &acc)) != FDB_OK) return s;

  while (heap_pop(fr, &c)) {
    const FdbIdxList *out_list;
    uint32_t i;
    /* stop when the closest unexpanded candidate is worse than the worst
     * of a full best set: nothing closer can be reached through it */
    if (best->len >= ef && heap_item_less(heap_top(best), &c)) break;
    out_list = &db->nodes[c.node].out;
    for (i = 0; i < out_list->len; i++) {
      uint32_t v = out_list->items[i];
      if (db->visited[v] == db->visit_gen) continue;
      db->visited[v] = db->visit_gen;
      if (db->nodes[v].state == FDB_NODE_ZEROED) continue; /* never read (I4) */
      if (!fdbi_dist_to_node(db, q, v, &it.dist)) continue;
      it.id = db->nodes[v].id;
      it.node = v;
      if (best->len < ef || heap_item_less(&it, heap_top(best))) {
        if ((s = heap_push(fr, it)) != FDB_OK) return s;
        if ((s = heap_push_bounded(best, it, ef, &acc)) != FDB_OK) return s;
      }
    }
  }
  *n = heap_drain_sorted(best, out);
  return FDB_OK;
}

FdbStatus search_topk(Fdb *db, const float *q, size_t k, Hit *hits, size_t *count) {
  size_t want, ef, got, i, n;
  FdbHeapItem *buf;
  FdbStatus s;
  *count = 0;
  want = k < db->live_count ? k : (size_t)db->live_count;
  if (want == 0) return FDB_OK;
  ef = db->opt.ef_search;
  if (ef < k) ef = k;
  if (ef > db->n_nodes) ef = db->n_nodes;
  for (;;) {
    buf = (FdbHeapItem *)fdb_malloc(ef * sizeof(FdbHeapItem));
    if (buf == NULL) return FDB_ERR_OOM;
    s = search_beam(db, q, ef, buf, &n);
    if (s != FDB_OK) { free(buf); return s; }
    got = 0;
    for (i = 0; i < n && got < want; i++) {
      if (db->nodes[buf[i].node].state != FDB_NODE_LIVE) continue; /* hide REVOKED (I5) */
      hits[got].id = buf[i].id;
      hits[got].distance = buf[i].dist;
      got++;
    }
    free(buf);
    if (got >= want) { *count = got; return FDB_OK; }
    if (ef >= db->n_nodes) break;   /* whole reachable graph seen: not enough */
    ef = (ef > db->n_nodes / 2) ? db->n_nodes : ef * 2;
  }
  /* Some LIVE nodes are unreachable from the entry. Answer exactly and
   * count it, so the fallback is always reported (never hidden). */
  db->ctr.exact_fallback_queries++;
  return exact_topk(db, q, k, hits, count);
}
