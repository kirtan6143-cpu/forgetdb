/* fdb.c - public API glue and shared helpers (K). */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "distance.h"
#include "exact.h"
#include "fdb_internal.h"
#include "fdb_wipe.h"
#include "graph.h"
#include "reverse.h"
#include "search.h"
#include "fdb_alloc.h"

#define MAX_M 1024u

/* ---------- status names ---------- */

const char *fdb_status_name(FdbStatus s) {
  switch (s) {
    case FDB_OK: return "FDB_OK";
    case FDB_ERR_BAD_ARG: return "FDB_ERR_BAD_ARG";
    case FDB_ERR_BAD_DIM: return "FDB_ERR_BAD_DIM";
    case FDB_ERR_NONFINITE: return "FDB_ERR_NONFINITE";
    case FDB_ERR_DUP_ID: return "FDB_ERR_DUP_ID";
    case FDB_ERR_NOT_FOUND: return "FDB_ERR_NOT_FOUND";
    case FDB_ERR_ALREADY_DELETED: return "FDB_ERR_ALREADY_DELETED";
    case FDB_ERR_OOM: return "FDB_ERR_OOM";
    case FDB_ERR_IO: return "FDB_ERR_IO";
    case FDB_ERR_BAD_FORMAT: return "FDB_ERR_BAD_FORMAT";
    case FDB_ERR_DIRTY_STATE: return "FDB_ERR_DIRTY_STATE";
    case FDB_ERR_PATH_REJECTED: return "FDB_ERR_PATH_REJECTED";
    case FDB_ERR_AUDIT_FAIL: return "FDB_ERR_AUDIT_FAIL";
    case FDB_ERR_INVARIANT: return "FDB_ERR_INVARIANT";
    case FDB_ERR_UNIMPLEMENTED: return "FDB_ERR_UNIMPLEMENTED";
  }
  return "FDB_STATUS_UNKNOWN";
}

/* ---------- create / close ---------- */

FdbStatus fdb_create(const FdbOptions *opt, Fdb **out) {
  Fdb *db;
  FdbStatus s;
  if (out == NULL) return FDB_ERR_BAD_ARG;
  *out = NULL;
  if (opt == NULL) return FDB_ERR_BAD_ARG;
  if (opt->dim == 0 || opt->dim > 65536u) return FDB_ERR_BAD_DIM;
  if (opt->M < 2 || opt->M > MAX_M) return FDB_ERR_BAD_ARG;
  if (opt->ef_construction == 0 || opt->ef_search == 0) return FDB_ERR_BAD_ARG;
  db = (Fdb *)fdb_calloc(1, sizeof *db);
  if (db == NULL) return FDB_ERR_OOM;
  db->opt = *opt;
  db->entry = FDB_NO_NODE;
  if ((s = vs_init(&db->vs, opt->dim)) != FDB_OK) goto fail;
  if ((s = hm_init(&db->map, 16)) != FDB_OK) goto fail;
  if ((s = heap_init(&db->frontier, 64, 0)) != FDB_OK) goto fail;
  if ((s = heap_init(&db->best, 64, 1)) != FDB_OK) goto fail;
  *out = db;
  return FDB_OK;
fail:
  fdb_close(db);
  return s;
}

void fdb_close(Fdb *db) {
  uint32_t i;
  if (db == NULL) return;
  for (i = 0; i < db->n_nodes; i++) {
    idxlist_free(&db->nodes[i].out);
    idxlist_free(&db->nodes[i].in);
  }
  free(db->nodes);
  vs_free(&db->vs); /* wipes coordinates before freeing */
  hm_free(&db->map);
  heap_free(&db->frontier);
  heap_free(&db->best);
  free(db->visited);
  free(db);
}

/* ---------- helpers for all modules ---------- */

FdbStatus fdbi_find(const Fdb *db, FdbId id, uint32_t *node_out) {
  uint32_t v;
  if (!hm_get(&db->map, id, &v)) return FDB_ERR_NOT_FOUND;
  if (node_out != NULL) *node_out = v;
  return FDB_OK;
}

void fdbi_update_entry(Fdb *db) {
  uint32_t u;
  db->entry = FDB_NO_NODE;
  for (u = 0; u < db->n_nodes; u++) {
    if (db->nodes[u].state == FDB_NODE_LIVE) {
      db->entry = u;
      return;
    }
  }
}

FdbStatus fdbi_set_state(Fdb *db, uint32_t node, FdbNodeState s) {
  FdbNode *n;
  FdbStatus st;
  if (db == NULL || node >= db->n_nodes) return FDB_ERR_BAD_ARG;
  if (s != FDB_NODE_REVOKED && s != FDB_NODE_ZEROED) return FDB_ERR_BAD_ARG; /* nothing goes back to LIVE in v1 */
  n = &db->nodes[node];
  if (n->state == s) return FDB_ERR_ALREADY_DELETED;
  if (s == FDB_NODE_REVOKED) {
    if (n->state != FDB_NODE_LIVE) return FDB_ERR_ALREADY_DELETED;
    if ((st = vs_revoke(&db->vs, n->slot)) != FDB_OK) return st;
    db->live_count--;
    db->revoked_count++;
  } else if (s == FDB_NODE_ZEROED) {
    if (n->out.len != 0 || n->in.len != 0) return FDB_ERR_INVARIANT; /* clear edges first */
    if ((st = vs_zero(&db->vs, n->slot)) != FDB_OK) return st;
    if (n->state == FDB_NODE_LIVE) db->live_count--;
    else db->revoked_count--;
    db->zeroed_count++;
  }
  n->state = s;
  if (db->entry == node) {
    /* the entry was the lowest LIVE node, so nothing below it is LIVE:
     * continue the scan from the next node (linear overall, not quadratic) */
    uint32_t u;
    db->entry = FDB_NO_NODE;
    for (u = node + 1; u < db->n_nodes; u++)
      if (db->nodes[u].state == FDB_NODE_LIVE) { db->entry = u; break; }
  }
  return FDB_OK;
}

int fdbi_dist_to_node(Fdb *db, const float *q, uint32_t node, double *d) {
  const float *v = vs_read(&db->vs, db->nodes[node].slot, &db->ctr);
  if (v == NULL) return 0;
  db->ctr.distance_calls++;
  *d = fdb_l2sq(q, v, db->opt.dim);
  return 1;
}

void fdbi_report(FdbReport *r, const char *fmt, ...) {
  va_list ap;
  r->problems++;
  if (r->buf == NULL || r->cap == 0 || r->used + 1 >= r->cap) return;
  va_start(ap, fmt);
  {
    int w = vsnprintf(r->buf + r->used, r->cap - r->used, fmt, ap);
    if (w > 0) {
      r->used += (size_t)w;
      if (r->used >= r->cap) r->used = r->cap - 1; /* truncated; still terminated */
    }
  }
  va_end(ap);
}

/* ---------- insert ---------- */

static FdbStatus reserve_node(Fdb *db) {
  FdbNode *nn;
  uint32_t nc;
  if (db->n_nodes < db->cap_nodes) return FDB_OK;
  if (db->cap_nodes >= UINT32_MAX / 2) return FDB_ERR_OOM;
  nc = db->cap_nodes ? db->cap_nodes * 2 : 16;
  nn = (FdbNode *)fdb_realloc(db->nodes, (size_t)nc * sizeof *nn);
  if (nn == NULL) return FDB_ERR_OOM;
  db->nodes = nn;
  db->cap_nodes = nc;
  return FDB_OK;
}

FdbStatus fdb_insert(Fdb *db, FdbId id, const float *vec) {
  FdbNode *n;
  FdbSlot slot;
  uint32_t idx;
  FdbStatus s;
  if (db == NULL || vec == NULL) return FDB_ERR_BAD_ARG;
  if (!fdb_vec_is_finite(vec, db->opt.dim)) return FDB_ERR_NONFINITE;
  if (hm_get(&db->map, id, NULL)) return FDB_ERR_DUP_ID; /* includes tombstones */
  if (db->n_nodes >= UINT32_MAX - 1) return FDB_ERR_OOM;
  /* insertion_seq must keep increasing; refuse rather than wrap to 0
   * (only reachable after restoring a node with a huge saved seq) */
  if (db->next_seq == UINT64_MAX) return FDB_ERR_OOM;
  /* reserve everything that can fail, before changing anything */
  if ((s = reserve_node(db)) != FDB_OK) return s;
  if ((s = vs_reserve(&db->vs, db->vs.count + 1)) != FDB_OK) return s;
  if ((s = hm_reserve(&db->map, 1)) != FDB_OK) return s;

  idx = db->n_nodes;
  if ((s = vs_append(&db->vs, vec, &slot)) != FDB_OK) return s;
  n = &db->nodes[idx];
  memset(n, 0, sizeof *n);
  n->id = id;
  n->insertion_seq = db->next_seq++;
  n->state = FDB_NODE_LIVE;
  n->slot = slot;
  db->n_nodes++;
  (void)hm_put(&db->map, id, idx); /* reserved above: cannot fail */
  db->live_count++;
  if (db->entry == FDB_NO_NODE) db->entry = idx;

  s = fdbi_link_node(db, idx);
  if (s != FDB_OK) {
    /* roll back. OOM happens before any edge is added; clearing edges also
     * covers the "should never happen" FDB_ERR_INVARIANT path. */
    (void)fdbi_clear_edges(db, idx);
    n = &db->nodes[idx];
    (void)hm_remove(&db->map, id);
    idxlist_free(&n->out);
    idxlist_free(&n->in);
    db->n_nodes--;
    db->next_seq--;
    db->live_count--;
    vs_pop_last(&db->vs);
    if (db->entry == idx) db->entry = FDB_NO_NODE;
    return s;
  }
  return FDB_OK;
}

FdbStatus fdbi_restore_node(Fdb *db, FdbId id, uint64_t insertion_seq, FdbNodeState state,
                            const unsigned char *vec_le) {
  FdbNode *n;
  FdbSlot slot;
  uint32_t idx;
  FdbStatus s;
  unsigned char *zeros = NULL;
  if (db == NULL) return FDB_ERR_BAD_ARG;
  if (state != FDB_NODE_LIVE && state != FDB_NODE_REVOKED && state != FDB_NODE_ZEROED)
    return FDB_ERR_BAD_FORMAT;
  if (vec_le == NULL && state != FDB_NODE_ZEROED) return FDB_ERR_BAD_ARG;
  if (db->n_nodes > 0 && insertion_seq <= db->nodes[db->n_nodes - 1].insertion_seq)
    return FDB_ERR_BAD_FORMAT;
  if (hm_get(&db->map, id, NULL)) return FDB_ERR_DUP_ID;
  if (db->n_nodes >= UINT32_MAX - 1 || insertion_seq == UINT64_MAX) return FDB_ERR_OOM;
  if ((s = reserve_node(db)) != FDB_OK) return s;
  if ((s = vs_reserve(&db->vs, db->vs.count + 1)) != FDB_OK) return s;
  if ((s = hm_reserve(&db->map, 1)) != FDB_OK) return s;
  if (vec_le == NULL) {
    zeros = (unsigned char *)fdb_calloc(vs_slot_bytes(&db->vs), 1);
    if (zeros == NULL) return FDB_ERR_OOM;
    vec_le = zeros;
  }
  s = vs_append_le(&db->vs, vec_le, &slot); /* rejects NaN/Inf with FDB_ERR_BAD_FORMAT */
  free(zeros);
  if (s != FDB_OK) return s;
  idx = db->n_nodes;
  n = &db->nodes[idx];
  memset(n, 0, sizeof *n);
  n->id = id;
  n->insertion_seq = insertion_seq;
  n->state = FDB_NODE_LIVE;
  n->slot = slot;
  db->n_nodes++;
  (void)hm_put(&db->map, id, idx); /* reserved above */
  db->live_count++;
  db->next_seq = insertion_seq + 1;
  if (db->entry == FDB_NO_NODE && state == FDB_NODE_LIVE) db->entry = idx;
  if (state != FDB_NODE_LIVE) (void)fdbi_set_state(db, idx, state); /* no edges yet: cannot fail */
  return FDB_OK;
}

/* ---------- search ---------- */

static FdbStatus check_query(Fdb *db, const float *q, size_t k, Hit *hits, size_t *count) {
  if (count != NULL) *count = 0;
  if (db == NULL || q == NULL || count == NULL) return FDB_ERR_BAD_ARG;
  if (k > 0 && hits == NULL) return FDB_ERR_BAD_ARG;
  if (!fdb_vec_is_finite(q, db->opt.dim)) return FDB_ERR_NONFINITE;
  return FDB_OK;
}

FdbStatus fdb_search(Fdb *db, const float *q, size_t k, Hit *hits, size_t *count) {
  FdbStatus s = check_query(db, q, k, hits, count);
  if (s != FDB_OK) return s;
  s = search_topk(db, q, k, hits, count);
  if (s != FDB_OK) *count = 0;
  return s;
}

FdbStatus fdb_search_exact(Fdb *db, const float *q, size_t k, Hit *hits, size_t *count) {
  FdbStatus s = check_query(db, q, k, hits, count);
  if (s != FDB_OK) return s;
  s = exact_topk(db, q, k, hits, count);
  if (s != FDB_OK) *count = 0;
  return s;
}

/* ---------- stats ---------- */

FdbStatus fdb_stats(const Fdb *db, FdbStats *out) {
  if (db == NULL || out == NULL) return FDB_ERR_BAD_ARG;
  *out = db->ctr;
  out->live_count = db->live_count;
  out->revoked_count = db->revoked_count;
  out->zeroed_count = db->zeroed_count;
  return FDB_OK;
}

void fdb_stats_reset(Fdb *db) {
  if (db == NULL) return;
  db->ctr.distance_calls = 0;
  db->ctr.scored_revoked = 0;
  db->ctr.scored_zeroed = 0;
  db->ctr.exact_fallback_queries = 0;
}

/* ---------- invariants ---------- */

FdbStatus fdb_check_invariants(const Fdb *db, char *report, size_t cap) {
  FdbReport r;
  uint32_t u, first_live = FDB_NO_NODE;
  uint64_t live = 0, revoked = 0, zeroed = 0;
  r.buf = report;
  r.cap = report ? cap : 0;
  r.used = 0;
  r.problems = 0;
  if (report != NULL && cap > 0) report[0] = '\0';
  if (db == NULL) return FDB_ERR_BAD_ARG;

  if (db->vs.count != db->n_nodes)
    fdbi_report(&r, "vector store has %zu slots but there are %u nodes\n", db->vs.count, db->n_nodes);
  if (db->map.len != db->n_nodes)
    fdbi_report(&r, "hash map has %zu IDs but there are %u nodes\n", db->map.len, db->n_nodes);

  for (u = 0; u < db->n_nodes; u++) {
    const FdbNode *n = &db->nodes[u];
    uint32_t back;
    if (n->slot != u) fdbi_report(&r, "node %u: slot %u != node index (v1 rule)\n", u, n->slot);
    if (u > 0 && n->insertion_seq <= db->nodes[u - 1].insertion_seq)
      fdbi_report(&r, "node %u: insertion_seq not increasing\n", u);
    if (!hm_get(&db->map, n->id, &back) || back != u)
      fdbi_report(&r, "node %u (id %llu): hash map does not point back\n", u,
                  (unsigned long long)n->id);
    if ((size_t)n->slot < db->vs.count && (FdbNodeState)db->vs.state[n->slot] != n->state)
      fdbi_report(&r, "node %u: state differs between node table and vector store (I7)\n", u);
    switch (n->state) {
      case FDB_NODE_LIVE:
        live++;
        if (first_live == FDB_NO_NODE) first_live = u;
        break;
      case FDB_NODE_REVOKED: revoked++; break;
      case FDB_NODE_ZEROED:
        zeroed++;
        if (!vs_slot_is_zero(&db->vs, n->slot))
          fdbi_report(&r, "node %u: ZEROED but slot bytes are not zero (I6, memory)\n", u);
        break;
      default: fdbi_report(&r, "node %u: unknown state %d\n", u, (int)n->state); break;
    }
  }
  if (db->n_nodes > 0 && db->next_seq <= db->nodes[db->n_nodes - 1].insertion_seq)
    fdbi_report(&r, "next_seq %llu is not above the last insertion_seq %llu\n",
                (unsigned long long)db->next_seq,
                (unsigned long long)db->nodes[db->n_nodes - 1].insertion_seq);
  if (live != db->live_count || revoked != db->revoked_count || zeroed != db->zeroed_count)
    fdbi_report(&r, "counts differ: live %llu/%llu revoked %llu/%llu zeroed %llu/%llu\n",
                (unsigned long long)live, (unsigned long long)db->live_count,
                (unsigned long long)revoked, (unsigned long long)db->revoked_count,
                (unsigned long long)zeroed, (unsigned long long)db->zeroed_count);
  if (db->entry != first_live)
    fdbi_report(&r, "entry point is %u but the lowest LIVE node is %u\n", db->entry, first_live);
  if (db->ctr.scored_zeroed != 0)
    fdbi_report(&r, "I4: scored_zeroed = %llu (must be 0)\n",
                (unsigned long long)db->ctr.scored_zeroed);

  graph_check(db, &r);
  return r.problems == 0 ? FDB_OK : FDB_ERR_INVARIANT;
}
