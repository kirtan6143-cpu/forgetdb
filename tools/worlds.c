/* worlds.c - paired-world comparison (Friend B, tasks B4/B5). See worlds.h. */
#include "worlds.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "delete.h"
#include "distance.h"
#include "fdb_internal.h"
#include "repair.h"

double worlds_now_ms(void) {
  struct timespec ts;
  if (timespec_get(&ts, TIME_UTC) != TIME_UTC) return 0.0;
  return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

const char *worlds_mode_name(FdbDeleteMode m) {
  return m == FDB_DEL_SOFT ? "soft" : m == FDB_DEL_REPAIR ? "repair" : m == FDB_DEL_REBUILD ? "rebuild" : "?";
}

const char *worlds_pattern_name(WorldsPattern p) {
  return p == WP_RANDOM ? "random" : p == WP_CLUSTERED ? "clustered" : p == WP_INDEGREE ? "indegree" : "?";
}

typedef struct { double key; uint32_t id; } KeyId;

static int keyid_asc(const void *pa, const void *pb) { /* by key, then smaller ID */
  const KeyId *a = (const KeyId *)pa, *b = (const KeyId *)pb;
  if (a->key < b->key) return -1;
  if (a->key > b->key) return 1;
  return a->id < b->id ? -1 : a->id > b->id;
}

static uint64_t sm_next(uint64_t *s) { /* splitmix64 */
  uint64_t z = (*s += 0x9E3779B97F4A7C15ULL);
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
  return z ^ (z >> 31);
}

FdbStatus worlds_pick(WorldsPattern p, double fraction, uint64_t seed, const float *data, size_t n, uint32_t dim,
                      const FdbOptions *opt, uint32_t *out, size_t *n_out) {
  size_t m, i;
  *n_out = 0;
  if (data == NULL || out == NULL || !(fraction >= 0.0 && fraction <= 1.0) || n > UINT32_MAX) return FDB_ERR_BAD_ARG;
  m = (size_t)(fraction * (double)n);
  if (p == WP_RANDOM) {
    uint32_t *perm = (uint32_t *)malloc(n * sizeof *perm + 1);
    uint64_t s = seed;
    if (perm == NULL) return FDB_ERR_OOM;
    for (i = 0; i < n; i++) perm[i] = (uint32_t)i;
    for (i = n; i-- > 1;) { /* Fisher-Yates */
      size_t j = (size_t)(sm_next(&s) % (i + 1));
      uint32_t t = perm[i];
      perm[i] = perm[j];
      perm[j] = t;
    }
    memcpy(out, perm, m * sizeof *out);
    free(perm);
  } else if (p == WP_CLUSTERED || p == WP_INDEGREE) {
    KeyId *k = (KeyId *)malloc(n * sizeof *k + 1);
    Fdb *db = NULL;
    uint64_t s = seed;
    size_t anchor = n ? (size_t)(sm_next(&s) % n) : 0; /* clustered: a record chosen by the seed */
    if (k == NULL) return FDB_ERR_OOM;
    if (p == WP_INDEGREE) {
      FdbStatus s;
      if (opt == NULL) { free(k); return FDB_ERR_BAD_ARG; }
      if ((s = fdb_create(opt, &db)) != FDB_OK) { free(k); return s; }
      for (i = 0; i < n; i++)
        if ((s = fdb_insert(db, (FdbId)i, data + i * dim)) != FDB_OK) { fdb_close(db); free(k); return s; }
    }
    for (i = 0; i < n; i++) {
      k[i].id = (uint32_t)i;
      /* clustered: nearest to the anchor first; in-degree: highest first */
      k[i].key = p == WP_CLUSTERED ? fdb_l2sq(data + anchor * dim, data + i * dim, dim) : -(double)db->nodes[i].in.len;
    }
    fdb_close(db);
    qsort(k, n, sizeof *k, keyid_asc);
    for (i = 0; i < m; i++) out[i] = k[i].id;
    free(k);
  } else {
    return FDB_ERR_BAD_ARG;
  }
  *n_out = m;
  return FDB_OK;
}

static int dbl_asc(const void *pa, const void *pb) {
  double a = *(const double *)pa, b = *(const double *)pb;
  return a < b ? -1 : a > b;
}

FdbStatus worlds_run(const WorldsConfig *c, WorldsResult *r) {
  Fdb *h = NULL, *cf = NULL;
  unsigned char *dead = NULL;
  Hit *hh = NULL, *hc = NULL, *he = NULL;
  double *qt = NULL, t0;
  size_t i, q, j, t, hit_h = 0, hit_c = 0, denom = 0, differ = 0;
  FdbStats st;
  FdbStatus s;

  memset(r, 0, sizeof *r);
  if (c == NULL || c->data == NULL || c->queries == NULL || c->k == 0 || (c->n_del && c->del == NULL)) return FDB_ERR_BAD_ARG;
  dead = (unsigned char *)calloc(c->n + 1, 1);
  hh = (Hit *)malloc(c->k * sizeof *hh);
  hc = (Hit *)malloc(c->k * sizeof *hc);
  he = (Hit *)malloc(c->k * sizeof *he);
  qt = (double *)malloc((c->nq + 1) * sizeof *qt);
  if (!dead || !hh || !hc || !he || !qt) { s = FDB_ERR_OOM; goto done; }
  for (i = 0; i < c->n_del; i++) {
    if (c->del[i] >= c->n || dead[c->del[i]]) { s = FDB_ERR_BAD_ARG; goto done; }
    dead[c->del[i]] = 1;
  }

  /* H: build, then delete one by one */
  if ((s = fdb_create(&c->opt, &h)) != FDB_OK) goto done;
  t0 = worlds_now_ms();
  for (i = 0; i < c->n; i++)
    if ((s = fdb_insert(h, (FdbId)i, c->data + i * c->dim)) != FDB_OK) goto done;
  r->build_ms = worlds_now_ms() - t0;
  t0 = worlds_now_ms();
  if (c->mode == FDB_DEL_REBUILD && c->rebuild_sample > 0 && c->rebuild_sample < c->n_del) {
    double ts;
    uint32_t node;
    for (i = 0; i < c->rebuild_sample; i++)
      if ((s = fdb_delete(h, c->del[i], c->mode)) != FDB_OK) goto done;
    ts = worlds_now_ms() - t0;
    r->per_delete_ms = ts / (double)c->rebuild_sample;
    r->rebuild_batched = 1;
    for (i = c->rebuild_sample; i < c->n_del; i++) { /* same end state, one rebuild */
      if ((s = fdbi_find(h, c->del[i], &node)) != FDB_OK) goto done;
      if (h->nodes[node].state == FDB_NODE_LIVE && (s = fdbi_set_state(h, node, FDB_NODE_REVOKED)) != FDB_OK) goto done;
    }
    if ((s = fdb_rebuild_live(h)) != FDB_OK) goto done;
    for (i = c->rebuild_sample; i < c->n_del; i++) {
      if ((s = fdbi_find(h, c->del[i], &node)) != FDB_OK || (s = fdb_scrub_slot(h, node)) != FDB_OK) goto done;
    }
  } else {
    for (i = 0; i < c->n_del; i++) {
      if ((s = fdb_delete(h, c->del[i], c->mode)) != FDB_OK) goto done;
      if (c->mode == FDB_DEL_REPAIR && fdb_last_delete(h).used_rebuild_fallback) r->fallback_rebuilds++;
    }
  }
  r->mutate_ms = worlds_now_ms() - t0;
  if (!r->rebuild_batched) r->per_delete_ms = c->n_del ? r->mutate_ms / (double)c->n_del : 0.0;
  if ((s = fdb_reachability(h, &r->unreachable_h)) != FDB_OK) goto done;
  r->live = (size_t)h->live_count;

  /* C: never inserted */
  if ((s = fdb_create(&c->opt, &cf)) != FDB_OK) goto done;
  for (i = 0; i < c->n; i++)
    if (!dead[i] && (s = fdb_insert(cf, (FdbId)i, c->data + i * c->dim)) != FDB_OK) goto done;
  r->graph_equal = fdb_graph_hash(h) == fdb_graph_hash(cf) && fdb_graph_hash(h) != 0;

  /* evaluation on H: warm-up pass, then the timed and counted pass */
  for (q = 0; q < c->nq; q++)
    if ((s = fdb_search(h, c->queries + q * c->dim, c->k, hh, &j)) != FDB_OK) goto done;
  fdb_stats_reset(h);
  for (q = 0; q < c->nq; q++) {
    size_t nh;
    t0 = worlds_now_ms();
    s = fdb_search(h, c->queries + q * c->dim, c->k, hh, &nh);
    qt[q] = (worlds_now_ms() - t0) * 1000.0;
    if (s != FDB_OK) goto done;
    for (j = 0; j < nh; j++)
      if (hh[j].id < c->n && dead[hh[j].id]) r->returned_deleted++;
  }
  (void)fdb_stats(h, &st);
  r->scored_revoked = st.scored_revoked;
  r->scored_zeroed = st.scored_zeroed;
  r->fallback_h = st.exact_fallback_queries;
  r->dist_per_query = c->nq ? (double)st.distance_calls / (double)c->nq : 0.0;
  if (c->nq) {
    qsort(qt, c->nq, sizeof *qt, dbl_asc);
    r->q_med_us = qt[c->nq / 2];
    r->q_p95_us = qt[(size_t)((double)(c->nq - 1) * 0.95)];
  }

  /* quality vs E and agreement with C */
  for (q = 0; q < c->nq; q++) {
    const float *qv = c->queries + q * c->dim;
    size_t nh, nc, ne;
    int ids_differ = 0, scores_differ = 0;
    if ((s = fdb_search(h, qv, c->k, hh, &nh)) != FDB_OK || (s = fdb_search(cf, qv, c->k, hc, &nc)) != FDB_OK ||
        (s = fdb_search_exact(h, qv, c->k, he, &ne)) != FDB_OK)
      goto done;
    for (j = 0; j < ne; j++) {
      for (t = 0; t < nh; t++) if (hh[t].id == he[j].id) { hit_h++; break; }
      for (t = 0; t < nc; t++) if (hc[t].id == he[j].id) { hit_c++; break; }
    }
    denom += ne; /* ne = min(k, live) */
    if (nh != nc) ids_differ = 1;
    for (j = 0; j < nh && j < nc; j++) {
      if (hh[j].id != hc[j].id) ids_differ = 1;
      if (hh[j].distance != hc[j].distance) scores_differ = 1;
    }
    differ += (size_t)ids_differ;
    r->score_diff_queries += (size_t)scores_differ;
  }
  r->recall_h = denom ? (double)hit_h / (double)denom : 1.0;
  r->recall_c = denom ? (double)hit_c / (double)denom : 1.0;
  r->disagree_frac = c->nq ? (double)differ / (double)c->nq : 0.0;
  s = FDB_OK;

done:
  fdb_close(h);
  fdb_close(cf);
  free(dead);
  free(hh);
  free(hc);
  free(he);
  free(qt);
  return s;
}
