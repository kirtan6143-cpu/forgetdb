/*
 * graph.c - single-layer proximity graph: edges, construction, checks and
 * the canonical fingerprint (K).
 *
 * graph_add_edge and graph_remove_edge are the ONLY functions that change
 * edge lists (invariant I2). Each keeps the incoming list of the target in
 * sync (invariant I1).
 */
#include "graph.h"

#include <stdlib.h>
#include <string.h>

#include "distance.h"
#include "reverse.h"
#include "search.h"
#include "fdb_alloc.h"

/* ---------- edges ---------- */

FdbStatus graph_add_edge(Fdb *db, uint32_t u, uint32_t v) {
  FdbNode *nu, *nv;
  FdbStatus s;
  if (u >= db->n_nodes || v >= db->n_nodes || u == v) return FDB_ERR_BAD_ARG;
  nu = &db->nodes[u];
  nv = &db->nodes[v];
  if (nu->state == FDB_NODE_ZEROED || nv->state == FDB_NODE_ZEROED) return FDB_ERR_BAD_ARG;
  if (idxlist_find(&nu->out, v) >= 0) return FDB_ERR_BAD_ARG;
  s = idxlist_push(&nu->out, v);
  if (s != FDB_OK) return s;
  s = rev_add(nv, u);
  if (s != FDB_OK) {
    nu->out.len--; /* roll back: keep I1 */
    return s;
  }
  return FDB_OK;
}

FdbStatus graph_remove_edge(Fdb *db, uint32_t u, uint32_t v) {
  FdbNode *nu;
  long i;
  if (u >= db->n_nodes || v >= db->n_nodes) return FDB_ERR_BAD_ARG;
  nu = &db->nodes[u];
  i = idxlist_find(&nu->out, v);
  if (i < 0) return FDB_ERR_NOT_FOUND;
  /* keep outgoing order stable (deterministic, easy to read when tracing) */
  memmove(&nu->out.items[i], &nu->out.items[i + 1],
          (size_t)(nu->out.len - (uint32_t)i - 1) * sizeof(uint32_t));
  nu->out.len--;
  return rev_remove(&db->nodes[v], u);
}

int graph_has_edge(const Fdb *db, uint32_t u, uint32_t v) {
  if (u >= db->n_nodes || v >= db->n_nodes) return 0;
  return idxlist_find(&db->nodes[u].out, v) >= 0;
}

FdbStatus fdbi_clear_edges(Fdb *db, uint32_t node) {
  FdbNode *n = &db->nodes[node];
  FdbStatus s;
  while (n->out.len > 0) {
    s = graph_remove_edge(db, node, n->out.items[n->out.len - 1]);
    if (s != FDB_OK) return FDB_ERR_INVARIANT;
  }
  while (n->in.len > 0) {
    s = graph_remove_edge(db, n->in.items[n->in.len - 1], node);
    if (s != FDB_OK) return FDB_ERR_INVARIANT;
  }
  return FDB_OK;
}

/* ---------- neighbour selection ---------- */

static int dist_between(Fdb *db, uint32_t a, uint32_t b, double *d) {
  const float *va = vs_read(&db->vs, db->nodes[a].slot, &db->ctr);
  if (va == NULL) return 0;
  return fdbi_dist_to_node(db, va, b, d);
}

/* Diversity heuristic (the "select neighbours" rule used by HNSW-style
 * graphs). cand is sorted ascending by distance to the base point.
 * Keep c if it is closer to the base than to every neighbour already kept;
 * this spreads edges in different directions instead of all into one
 * cluster. Then fill remaining room with the closest rejected ones.
 * Writes up to M node indices to sel; uses keep[] as scratch (n entries). */
static uint32_t select_neighbours(Fdb *db, const FdbHeapItem *cand, size_t n,
                                  uint32_t M, uint32_t *sel, unsigned char *keep) {
  uint32_t ns = 0;
  size_t i, j;
  for (i = 0; i < n; i++) keep[i] = 0;
  for (i = 0; i < n && ns < M; i++) {
    int good = 1;
    for (j = 0; j < ns; j++) {
      double d;
      if (!dist_between(db, cand[i].node, sel[j], &d)) { good = 0; break; }
      if (d < cand[i].dist) { good = 0; break; }
    }
    if (good) {
      sel[ns++] = cand[i].node;
      keep[i] = 1;
    }
  }
  for (i = 0; i < n && ns < M; i++)
    if (!keep[i]) sel[ns++] = cand[i].node;
  return ns;
}

static int item_cmp(const void *pa, const void *pb) {
  const FdbHeapItem *a = (const FdbHeapItem *)pa, *b = (const FdbHeapItem *)pb;
  if (heap_item_less(a, b)) return -1;
  if (heap_item_less(b, a)) return 1;
  return 0;
}

/* Node s has more than M outgoing edges: keep the M chosen by the
 * heuristic, drop the rest. The scratch arrays hold `cap` items; a node
 * with more edges than that is refused (FDB_ERR_INVARIANT) instead of
 * overflowing. Removing edges never allocates. */
static FdbStatus prune_node(Fdb *db, uint32_t s, FdbHeapItem *items, uint32_t *sel,
                            unsigned char *keep, size_t cap) {
  FdbNode *ns = &db->nodes[s];
  uint32_t i, j, n = ns->out.len, nsel;
  const float *vs_s = vs_read(&db->vs, ns->slot, &db->ctr);
  if (vs_s == NULL || (size_t)n > cap) return FDB_ERR_INVARIANT;
  for (i = 0; i < n; i++) {
    uint32_t v = ns->out.items[i];
    items[i].node = v;
    items[i].id = db->nodes[v].id;
    if (!fdbi_dist_to_node(db, vs_s, v, &items[i].dist)) return FDB_ERR_INVARIANT;
  }
  qsort(items, n, sizeof *items, item_cmp);
  nsel = select_neighbours(db, items, n, db->opt.M, sel, keep);
  /* Reachability guard: if a dropped edge s->x is x's ONLY incoming edge
   * (and x is LIVE), keep it instead of the least preferred kept edge whose
   * target has other incoming edges. Without this, pruning can leave a node
   * that no search can reach. keep[] is reused to mark swapped-in entries. */
  for (j = 0; j < nsel; j++) keep[j] = 0;
  for (i = 0; i < n; i++) {
    uint32_t x = items[i].node, k;
    int kept = 0;
    for (j = 0; j < nsel; j++)
      if (sel[j] == x) { kept = 1; break; }
    if (kept || db->nodes[x].in.len != 1 || db->nodes[x].state != FDB_NODE_LIVE) continue;
    for (k = nsel; k-- > 0;) {
      if (!keep[k] && db->nodes[sel[k]].in.len > 1) {
        sel[k] = x;
        keep[k] = 1;
        break;
      }
    }
  }
  for (i = 0; i < n; i++) {
    int kept = 0;
    for (j = 0; j < nsel; j++)
      if (sel[j] == items[i].node) { kept = 1; break; }
    if (!kept) {
      FdbStatus st = graph_remove_edge(db, s, items[i].node);
      if (st != FDB_OK) return FDB_ERR_INVARIANT;
    }
  }
  return FDB_OK;
}

/* Shared body of fdbi_link_node and fdbi_link_node_from: candidates come
 * from a beam search that starts at `start`. */
static FdbStatus link_from(Fdb *db, uint32_t node, uint32_t start) {
  FdbNode *nn = &db->nodes[node];
  const float *vec;
  FdbHeapItem *cand = NULL, *items = NULL;
  uint32_t *sel = NULL, *sel2 = NULL;
  unsigned char *keep = NULL, *keep2 = NULL;
  size_t ef = db->opt.ef_construction, nc = 0, i, live_c = 0, scratch;
  uint32_t M = db->opt.M, nsel, k;
  FdbStatus s = FDB_OK;

  vec = vs_read(&db->vs, nn->slot, &db->ctr);
  if (vec == NULL) return FDB_ERR_INVARIANT;
  if (ef < M) ef = M;
  /* a beam wider than the graph finds the same nodes; capping it keeps a
   * huge ef_construction from asking for a huge buffer */
  if (ef > db->n_nodes) ef = db->n_nodes;

  /* 1. candidates (allocations happen before any edge changes) */
  cand = (FdbHeapItem *)fdb_malloc(ef * sizeof *cand);
  sel = (uint32_t *)fdb_malloc((size_t)M * sizeof *sel);
  keep = (unsigned char *)fdb_malloc(ef);
  if (!cand || !sel || !keep) { s = FDB_ERR_OOM; goto done; }
  s = search_beam_from(db, vec, ef, start, cand, &nc);
  if (s != FDB_OK) goto done;
  for (i = 0; i < nc; i++) {
    if (cand[i].node == node || db->nodes[cand[i].node].state != FDB_NODE_LIVE) continue;
    cand[live_c++] = cand[i];
  }
  nsel = select_neighbours(db, cand, live_c, M, sel, keep);

  /* 2. scratch for pruning, sized from the real out-degrees (a neighbour
   * may already be above M if someone added edges directly) */
  scratch = (size_t)M + 1;
  for (k = 0; k < nsel; k++)
    if ((size_t)db->nodes[sel[k]].out.len + 1 > scratch) scratch = (size_t)db->nodes[sel[k]].out.len + 1;
  items = (FdbHeapItem *)fdb_malloc(scratch * sizeof *items);
  sel2 = (uint32_t *)fdb_malloc(scratch * sizeof *sel2);
  keep2 = (unsigned char *)fdb_malloc(scratch);
  if (!items || !sel2 || !keep2) { s = FDB_ERR_OOM; goto done; }

  /* 3. reserve list room so the edge additions below cannot fail */
  if ((s = idxlist_reserve(&nn->out, M + 1)) != FDB_OK) goto done;
  if ((s = idxlist_reserve(&nn->in, nn->in.len + nsel)) != FDB_OK) goto done;
  for (k = 0; k < nsel; k++) {
    FdbNode *ns = &db->nodes[sel[k]];
    if ((s = idxlist_reserve(&ns->out, ns->out.len + 1)) != FDB_OK) goto done;
    if ((s = idxlist_reserve(&ns->in, ns->in.len + 1)) != FDB_OK) goto done;
  }

  /* 4. connect both ways, prune neighbours that went over M */
  for (k = 0; k < nsel; k++) {
    uint32_t v = sel[k];
    if ((s = graph_add_edge(db, node, v)) != FDB_OK) { s = FDB_ERR_INVARIANT; goto done; }
    if (!graph_has_edge(db, v, node)) {
      if ((s = graph_add_edge(db, v, node)) != FDB_OK) { s = FDB_ERR_INVARIANT; goto done; }
    }
    if (db->nodes[v].out.len > M) {
      if ((s = prune_node(db, v, items, sel2, keep2, scratch)) != FDB_OK) goto done;
    }
  }

done:
  free(cand);
  free(items);
  free(sel);
  free(sel2);
  free(keep);
  free(keep2);
  return s;
}

FdbStatus fdbi_link_node(Fdb *db, uint32_t node) {
  FdbNode *nn;
  if (db == NULL || node >= db->n_nodes) return FDB_ERR_BAD_ARG;
  nn = &db->nodes[node];
  if (nn->state != FDB_NODE_LIVE || nn->out.len != 0) return FDB_ERR_BAD_ARG;
  /* The entry point is never linked by this call: searches start there and
   * it gains edges when later nodes connect to it. To reconnect the entry
   * itself (repair), use fdbi_link_node_from with another LIVE start node. */
  if (db->entry == FDB_NO_NODE || db->entry == node) return FDB_OK;
  return link_from(db, node, db->entry);
}

FdbStatus fdbi_link_node_from(Fdb *db, uint32_t node, uint32_t start) {
  FdbNode *nn;
  if (db == NULL || node >= db->n_nodes || start >= db->n_nodes || start == node)
    return FDB_ERR_BAD_ARG;
  nn = &db->nodes[node];
  if (nn->state != FDB_NODE_LIVE || nn->out.len != 0) return FDB_ERR_BAD_ARG;
  if (db->nodes[start].state != FDB_NODE_LIVE) return FDB_ERR_BAD_ARG;
  return link_from(db, node, start);
}

/* ---------- invariant check (I1, endpoints, degree) ---------- */

void graph_check(const Fdb *db, FdbReport *rep) {
  uint32_t u, i, j;
  uint64_t out_total = 0, in_total = 0;
  for (u = 0; u < db->n_nodes; u++) {
    const FdbNode *nu = &db->nodes[u];
    if (nu->out.len > db->opt.M)
      fdbi_report(rep, "node %u (id %llu): out-degree %u > M=%u\n", u,
                  (unsigned long long)nu->id, nu->out.len, db->opt.M);
    if (nu->state == FDB_NODE_ZEROED && (nu->out.len || nu->in.len))
      fdbi_report(rep, "node %u (id %llu): ZEROED but still has edges (I3)\n", u,
                  (unsigned long long)nu->id);
    out_total += nu->out.len;
    in_total += nu->in.len;
    for (i = 0; i < nu->out.len; i++) {
      uint32_t v = nu->out.items[i];
      uint32_t count_back = 0;
      if (v >= db->n_nodes) {
        fdbi_report(rep, "node %u: edge to missing node %u\n", u, v);
        continue;
      }
      if (v == u) fdbi_report(rep, "node %u: self-loop\n", u);
      for (j = i + 1; j < nu->out.len; j++)
        if (nu->out.items[j] == v) fdbi_report(rep, "node %u: duplicate edge to %u\n", u, v);
      if (db->nodes[v].state == FDB_NODE_ZEROED)
        fdbi_report(rep, "edge %u->%u points at a ZEROED node (I3)\n", u, v);
      for (j = 0; j < db->nodes[v].in.len; j++)
        if (db->nodes[v].in.items[j] == u) count_back++;
      if (count_back != 1)
        fdbi_report(rep, "I1: edge %u->%u but %u appears %u times in in[%u]\n", u, v, u,
                    count_back, v);
    }
    for (i = 0; i < nu->in.len; i++) {
      uint32_t w = nu->in.items[i];
      if (w >= db->n_nodes) {
        fdbi_report(rep, "node %u: incoming entry from missing node %u\n", u, w);
        continue;
      }
      if (idxlist_find(&db->nodes[w].out, u) < 0)
        fdbi_report(rep, "I1: %u in in[%u] but no edge %u->%u\n", w, u, w, u);
    }
  }
  if (out_total != in_total)
    fdbi_report(rep, "I1: %llu outgoing entries but %llu incoming entries\n",
                (unsigned long long)out_total, (unsigned long long)in_total);
}

/* ---------- canonical fingerprint ---------- */

#define FNV_OFFSET 0xcbf29ce484222325ULL
#define FNV_PRIME 0x100000001b3ULL

static uint64_t fnv_u64(uint64_t h, uint64_t x) {
  int b;
  for (b = 0; b < 8; b++) {   /* little-endian bytes: same on every machine */
    h ^= (x >> (8 * b)) & 0xFFu;
    h *= FNV_PRIME;
  }
  return h;
}

static int id_cmp(const void *pa, const void *pb) {
  FdbId a = *(const FdbId *)pa, b = *(const FdbId *)pb;
  return (a > b) - (a < b);
}

/* Fingerprint = FNV-1a over, for each LIVE node in ascending ID order:
 * its ID, its number of LIVE out-neighbours, and their IDs sorted.
 * Slots, capacity, list order and non-LIVE nodes do not affect it. */
uint64_t fdb_graph_hash(const Fdb *db) {
  uint64_t h = FNV_OFFSET;
  FdbId *ids, *nb;
  uint32_t u, i, n = 0, maxdeg = 1;
  if (db == NULL) return 0;
  for (u = 0; u < db->n_nodes; u++) {
    if (db->nodes[u].state != FDB_NODE_LIVE) continue;
    n++;
    if (db->nodes[u].out.len > maxdeg) maxdeg = db->nodes[u].out.len;
  }
  h = fnv_u64(h, n);
  if (n == 0) return h;
  ids = (FdbId *)fdb_malloc((size_t)n * sizeof *ids);
  nb = (FdbId *)fdb_malloc((size_t)maxdeg * sizeof *nb);
  if (ids == NULL || nb == NULL) {
    free(ids);
    free(nb);
    return 0; /* documented: 0 means "could not compute" */
  }
  n = 0;
  for (u = 0; u < db->n_nodes; u++)
    if (db->nodes[u].state == FDB_NODE_LIVE) ids[n++] = db->nodes[u].id;
  qsort(ids, n, sizeof *ids, id_cmp);
  for (i = 0; i < n; i++) {
    uint32_t node = 0, j, m = 0;
    const FdbNode *nd;
    (void)fdbi_find(db, ids[i], &node);
    nd = &db->nodes[node];
    for (j = 0; j < nd->out.len; j++) {
      const FdbNode *t = &db->nodes[nd->out.items[j]];
      if (t->state == FDB_NODE_LIVE) nb[m++] = t->id;
    }
    qsort(nb, m, sizeof *nb, id_cmp);
    h = fnv_u64(h, ids[i]);
    h = fnv_u64(h, m);
    for (j = 0; j < m; j++) h = fnv_u64(h, nb[j]);
  }
  free(ids);
  free(nb);
  return h;
}
