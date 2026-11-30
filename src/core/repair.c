/*
 * repair.c - local repair (Friend B, task B3).
 *
 * Contract (docs/ARCHITECTURE.md, task B3):
 *   - input: the slot of a node that is being deleted (state LIVE or
 *     REVOKED; the coordinator decides when it becomes ZEROED);
 *   - copy in[x] and out[x] BEFORE mutating (graph_remove_edge changes them);
 *   - remove every edge touching x (graph_remove_edge only, invariant I2);
 *   - for each former in-neighbour p, reconnect from LIVE candidates,
 *     keeping out-degree <= M (graph_add_edge only);
 *   - check reachability from the entry by BFS over LIVE nodes;
 *   - leave fdb_check_invariants() returning FDB_OK.
 *
 * The algorithm, step by step (each step is a viva question):
 *   0. Allocate every scratch buffer first: an out-of-memory failure here
 *      changes nothing.
 *   1. If x is LIVE, mark it REVOKED (fdbi_set_state moves the entry point
 *      to the next LIVE node if x was the entry). Then remove all of x's
 *      edges. From now on no search can reach x, so x's vector is never
 *      read again (scored_revoked stays 0 for x).
 *   2. Each former in-neighbour p (in index order, for determinism) lost
 *      exactly one out-edge, p->x. It gets ONE replacement edge, chosen from
 *      x's former out-neighbours (the routes that went through x) plus a
 *      beam search around p. The replacement is the closest candidate that
 *      passes the same diversity rule as construction (closer to p than to
 *      every neighbour p already has); if none passes, the closest one.
 *      p's other edges are kept, so repair never removes an edge that
 *      someone else's reachability depends on.
 *   3. If the entry point has no out-edges left but other LIVE nodes exist,
 *      it is reconnected with fdbi_link_node_from (fdbi_link_node would do
 *      nothing for the entry, by design).
 *   4. BFS from the entry (the queue). Any LIVE node not reached gets an
 *      edge from the nearest reachable LIVE node that has room (or, if
 *      none has room, that node drops an edge whose target has another
 *      incoming edge). Then BFS again. If a LIVE node is still unreachable
 *      after a few passes: FDB_ERR_INVARIANT, and the coordinator falls
 *      back to a canonical rebuild (ARCHITECTURE 4.3).
 *   5. fdb_check_invariants must return FDB_OK.
 *
 * Out of memory after step 1 (a search heap or an edge list cannot grow):
 * FDB_ERR_OOM is returned; the graph is consistent (I1 holds) but may be
 * only partly repaired, which is why the coordinator then rebuilds.
 *
 * What repair does NOT promise: the graph is not the one a never-inserted
 * build would have (edges chosen because x existed can stay). That residue
 * is measured by fdb-compare / test_counterfactual, not hidden.
 */
#include "repair.h"

#include <stdlib.h>
#include <string.h>

#include "fdb_alloc.h"
#include "graph.h"
#include "search.h"

#define FIXUP_PASSES 4

static int item_cmp(const void *pa, const void *pb) {
  const FdbHeapItem *a = (const FdbHeapItem *)pa, *b = (const FdbHeapItem *)pb;
  if (heap_item_less(a, b)) return -1;
  if (heap_item_less(b, a)) return 1;
  return 0;
}

static int u32_cmp(const void *pa, const void *pb) {
  uint32_t a = *(const uint32_t *)pa, b = *(const uint32_t *)pb;
  return a < b ? -1 : a > b;
}

/* ---------------- reachability (BFS with an array queue) ---------------- */

static void bfs_from(const Fdb *db, unsigned char *seen, uint32_t *queue, uint32_t start) {
  uint32_t head = 0, tail = 0, i;
  if (start == FDB_NO_NODE || seen[start] || db->nodes[start].state == FDB_NODE_ZEROED) return;
  seen[start] = 1;
  queue[tail++] = start;
  while (head < tail) {
    const FdbNode *n = &db->nodes[queue[head++]];
    for (i = 0; i < n->out.len; i++) {
      uint32_t v = n->out.items[i];
      /* search walks through soft-deleted nodes too, so BFS does */
      if (!seen[v] && db->nodes[v].state != FDB_NODE_ZEROED) {
        seen[v] = 1;
        queue[tail++] = v;
      }
    }
  }
}

static uint32_t count_unreached(const Fdb *db, const unsigned char *seen) {
  uint32_t u, c = 0;
  for (u = 0; u < db->n_nodes; u++)
    if (db->nodes[u].state == FDB_NODE_LIVE && !seen[u]) c++;
  return c;
}

FdbStatus fdb_reachability(Fdb *db, uint32_t *unreachable_live) {
  unsigned char *seen;
  uint32_t *queue;
  if (db == NULL || unreachable_live == NULL) return FDB_ERR_BAD_ARG;
  *unreachable_live = 0;
  if (db->n_nodes == 0) return FDB_OK;
  seen = (unsigned char *)fdb_calloc(db->n_nodes, 1);
  queue = (uint32_t *)fdb_malloc((size_t)db->n_nodes * sizeof *queue);
  if (seen == NULL || queue == NULL) {
    free(seen);
    free(queue);
    return FDB_ERR_OOM;
  }
  bfs_from(db, seen, queue, db->entry);
  *unreachable_live = count_unreached(db, seen);
  free(seen);
  free(queue);
  return FDB_OK;
}

/* ---------------- step 2: one replacement edge for p ---------------- */

static FdbStatus reconnect(Fdb *db, uint32_t p, const uint32_t *br, uint32_t nbr, FdbHeapItem *cand,
                           size_t ef) {
  const float *vp;
  size_t nc = 0, nb = 0, i, w, j;
  uint32_t k, chosen = FDB_NO_NODE;
  FdbStatus s;
  if (db->nodes[p].out.len >= db->opt.M) return FDB_OK; /* no room: nothing was lost that needs a slot */
  vp = vs_read(&db->vs, db->nodes[p].slot, &db->ctr);
  if (vp == NULL) return FDB_ERR_INVARIANT;
  /* x's former out-neighbours: the routes that used to go through x */
  for (k = 0; k < nbr; k++) {
    uint32_t b = br[k];
    double d;
    if (b == p || db->nodes[b].state != FDB_NODE_LIVE || graph_has_edge(db, p, b)) continue;
    if (!fdbi_dist_to_node(db, vp, b, &d)) continue;
    cand[nc].dist = d;
    cand[nc].id = db->nodes[b].id;
    cand[nc].node = b;
    nc++;
  }
  /* plus what a beam search around p finds */
  s = search_beam_from(db, vp, ef, p, cand + nc, &nb);
  if (s != FDB_OK) return s;
  for (i = 0, w = nc; i < nb; i++) {
    uint32_t v = cand[nc + i].node;
    if (v == p || db->nodes[v].state != FDB_NODE_LIVE || graph_has_edge(db, p, v)) continue;
    cand[w++] = cand[nc + i];
  }
  nc = w;
  if (nc == 0) return FDB_OK;
  qsort(cand, nc, sizeof *cand, item_cmp);
  /* drop duplicates (a node found by both sources) */
  for (i = 1, w = 1; i < nc; i++)
    if (cand[i].node != cand[w - 1].node) cand[w++] = cand[i];
  nc = w;
  /* diversity rule against the neighbours p already has */
  for (i = 0; i < nc && chosen == FDB_NO_NODE; i++) {
    const float *vc = vs_read(&db->vs, db->nodes[cand[i].node].slot, &db->ctr);
    int good = 1;
    if (vc == NULL) continue;
    for (j = 0; j < db->nodes[p].out.len; j++) {
      double d;
      if (!fdbi_dist_to_node(db, vc, db->nodes[p].out.items[j], &d)) continue;
      if (d < cand[i].dist) { good = 0; break; }
    }
    if (good) chosen = cand[i].node;
  }
  if (chosen == FDB_NO_NODE) chosen = cand[0].node;
  return graph_add_edge(db, p, chosen);
}

/* ---------------- step 4: make every LIVE node reachable ---------------- */

/* Give u an incoming edge from a reachable LIVE node. 1 if done. */
static FdbStatus attach(Fdb *db, uint32_t u, FdbHeapItem *cand, size_t ef, int *done) {
  const float *vu = vs_read(&db->vs, db->nodes[u].slot, &db->ctr);
  size_t n = 0, i;
  FdbStatus s;
  *done = 0;
  if (vu == NULL) return FDB_ERR_INVARIANT;
  s = search_beam(db, vu, ef, cand, &n); /* only reachable nodes can be found */
  if (s != FDB_OK) return s;
  /* nearest reachable LIVE node with room */
  for (i = 0; i < n; i++) {
    uint32_t r = cand[i].node;
    if (r == u || db->nodes[r].state != FDB_NODE_LIVE || graph_has_edge(db, r, u)) continue;
    if (db->nodes[r].out.len < db->opt.M) {
      if ((s = graph_add_edge(db, r, u)) != FDB_OK) return s;
      *done = 1;
      return FDB_OK;
    }
  }
  /* none has room: the nearest one gives up an edge whose target has
   * another incoming edge (the last such edge in its list) */
  for (i = 0; i < n; i++) {
    uint32_t r = cand[i].node, j;
    const FdbNode *rn = &db->nodes[r];
    if (r == u || rn->state != FDB_NODE_LIVE || graph_has_edge(db, r, u)) continue;
    for (j = rn->out.len; j-- > 0;) {
      uint32_t w = rn->out.items[j];
      if (db->nodes[w].in.len >= 2) {
        if ((s = graph_remove_edge(db, r, w)) != FDB_OK) return FDB_ERR_INVARIANT;
        if ((s = graph_add_edge(db, r, u)) != FDB_OK) return s;
        *done = 1;
        return FDB_OK;
      }
    }
  }
  return FDB_OK;
}

static FdbStatus fix_unreachable(Fdb *db, unsigned char *seen, uint32_t *queue, FdbHeapItem *cand, size_t ef) {
  int pass;
  uint32_t u;
  FdbStatus s;
  if (db->entry == FDB_NO_NODE) return FDB_OK;
  for (pass = 0; pass < FIXUP_PASSES; pass++) {
    memset(seen, 0, db->n_nodes);
    bfs_from(db, seen, queue, db->entry);
    if (count_unreached(db, seen) == 0) return FDB_OK;
    for (u = 0; u < db->n_nodes; u++) {
      int done;
      if (db->nodes[u].state != FDB_NODE_LIVE || seen[u]) continue;
      if ((s = attach(db, u, cand, ef, &done)) != FDB_OK) return s;
      if (done) bfs_from(db, seen, queue, u); /* u's own region is reachable now */
    }
  }
  memset(seen, 0, db->n_nodes);
  bfs_from(db, seen, queue, db->entry);
  return count_unreached(db, seen) == 0 ? FDB_OK : FDB_ERR_INVARIANT;
}

/* ---------------- the hook ---------------- */

FdbStatus fdb_repair_delete(Fdb *db, FdbSlot slot) {
  uint32_t x = slot, naff, nbr, i;
  uint32_t *aff = NULL, *br = NULL, *queue = NULL;
  unsigned char *seen = NULL;
  FdbHeapItem *cand = NULL;
  size_t ef;
  FdbStatus s;

  if (db == NULL || slot >= db->n_nodes) return FDB_ERR_BAD_ARG;
  if (db->nodes[x].state == FDB_NODE_ZEROED) return FDB_ERR_ALREADY_DELETED;

  /* 0. every buffer first, so running out of memory here changes nothing */
  naff = db->nodes[x].in.len;
  nbr = db->nodes[x].out.len;
  ef = db->opt.ef_construction;
  if (ef < db->opt.M) ef = db->opt.M;
  if (ef > db->n_nodes) ef = db->n_nodes;
  aff = (uint32_t *)fdb_malloc(((size_t)naff + 1) * sizeof *aff);
  br = (uint32_t *)fdb_malloc(((size_t)nbr + 1) * sizeof *br);
  cand = (FdbHeapItem *)fdb_malloc((ef + nbr + 1) * sizeof *cand);
  seen = (unsigned char *)fdb_malloc(db->n_nodes);
  queue = (uint32_t *)fdb_malloc((size_t)db->n_nodes * sizeof *queue);
  if (!aff || !br || !cand || !seen || !queue) { s = FDB_ERR_OOM; goto done; }
  /* copy the lists BEFORE mutating: removing edges changes them */
  memcpy(aff, db->nodes[x].in.items, (size_t)naff * sizeof *aff);
  memcpy(br, db->nodes[x].out.items, (size_t)nbr * sizeof *br);
  qsort(aff, naff, sizeof *aff, u32_cmp);

  /* 1. revoke and isolate x */
  if (db->nodes[x].state == FDB_NODE_LIVE && (s = fdbi_set_state(db, x, FDB_NODE_REVOKED)) != FDB_OK) goto done;
  if ((s = fdbi_clear_edges(db, x)) != FDB_OK) goto done;

  /* 2. one replacement edge for each LIVE former in-neighbour */
  for (i = 0; i < naff; i++) {
    uint32_t p = aff[i];
    if (p == x || db->nodes[p].state != FDB_NODE_LIVE) continue;
    if ((s = reconnect(db, p, br, nbr, cand, ef)) != FDB_OK) goto done;
  }

  /* 3. an entry with no way out */
  if (db->entry != FDB_NO_NODE && db->nodes[db->entry].out.len == 0 && db->live_count > 1) {
    uint32_t other = FDB_NO_NODE, u;
    for (u = 0; u < db->n_nodes && other == FDB_NO_NODE; u++)
      if (u != db->entry && db->nodes[u].state == FDB_NODE_LIVE) other = u;
    if (other != FDB_NO_NODE && (s = fdbi_link_node_from(db, db->entry, other)) != FDB_OK) goto done;
  }

  /* 4. every LIVE node reachable from the entry */
  if ((s = fix_unreachable(db, seen, queue, cand, ef)) != FDB_OK) goto done;

  /* 5. structural check */
  s = fdb_check_invariants(db, NULL, 0);

done:
  free(aff);
  free(br);
  free(cand);
  free(seen);
  free(queue);
  return s;
}
