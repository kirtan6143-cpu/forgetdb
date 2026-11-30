/* test_repair.c - local repair (Friend B, task B3; check V13).
 *
 * After fdb_repair_delete(db, x): x has no edges and is no longer LIVE,
 * no edge touches x (I3), every LIVE record is reachable from the entry
 * (BFS), fdb_check_invariants is OK, and once x is erased searches never
 * read or return it (I4, I5). Deletion targets: the entry node, the
 * bridge between two clusters, the highest in-degree nodes, a random batch
 * and a clustered batch. The repair is called directly here (the
 * coordinator, A5, calls it through fdb_delete).
 *
 * Also prints REPAIR_RECALL lines (recall after repair vs after a rebuild
 * of the same live set) so a saved run can report them. */
#include "test_util.h"

#include "fdb_alloc.h"
#include "fdb_internal.h"
#include "gen_clusters.h"
#include "graph.h"
#include "repair.h"

#define DIM 8
#define K 10

static FdbOptions opts(void) { return tu_opts(DIM); }

static Fdb *build(const float *data, size_t n) {
  FdbOptions o = opts();
  Fdb *db = NULL;
  size_t i;
  REQUIRE(fdb_create(&o, &db) == FDB_OK);
  for (i = 0; i < n; i++) REQUIRE(fdb_insert(db, (FdbId)i, data + i * DIM) == FDB_OK);
  return db;
}

/* repair, then erase (what the coordinator does), then check everything.
 * Contract step 2: every LIVE former in-neighbour p lost one out-edge (to
 * x) and gets one replacement, so its out-degree does not drop (counted in
 * g_degree_drops; only small graphs may run out of candidates). */
static unsigned long g_degree_drops = 0;
static void repair_and_check(Fdb *db, uint32_t x, int *bad) {
  FdbStatus s;
  uint32_t u, unreach = 99, i, naff = db->nodes[x].in.len;
  uint32_t aff[64], deg[64];
  char rep[512];
  for (i = 0; i < naff && i < 64; i++) {
    aff[i] = db->nodes[x].in.items[i];
    deg[i] = db->nodes[aff[i]].out.len;
  }
  s = fdb_repair_delete(db, x);
  for (i = 0; i < naff && i < 64; i++)
    if (aff[i] != x && db->nodes[aff[i]].state == FDB_NODE_LIVE && db->nodes[aff[i]].out.len < deg[i]) g_degree_drops++;
  if (s != FDB_OK) {
    fprintf(stderr, "  repair of node %u returned %s\n", x, fdb_status_name(s));
    (*bad)++;
    return;
  }
  if (db->nodes[x].out.len || db->nodes[x].in.len || db->nodes[x].state == FDB_NODE_LIVE) (*bad)++;
  CHECK_STATUS(fdbi_set_state(db, x, FDB_NODE_ZEROED), FDB_OK);
  if (fdb_check_invariants(db, rep, sizeof rep) != FDB_OK) {
    fprintf(stderr, "  invariants after deleting node %u:\n%s", x, rep);
    (*bad)++;
  }
  for (u = 0; u < db->n_nodes; u++) { /* I3 in a release-only database: every endpoint LIVE */
    uint32_t i;
    for (i = 0; i < db->nodes[u].out.len; i++)
      if (db->nodes[u].state != FDB_NODE_LIVE || db->nodes[db->nodes[u].out.items[i]].state != FDB_NODE_LIVE) (*bad)++;
  }
  CHECK_STATUS(fdb_reachability(db, &unreach), FDB_OK);
  if (unreach != 0) {
    fprintf(stderr, "  %u LIVE records unreachable after deleting node %u\n", unreach, x);
    (*bad)++;
  }
}

/* recall@K of fdb_search against exact search on the same live set */
static double recall(Fdb *db, const float *qs, size_t nq) {
  size_t i, j, t, hit = 0, tot = 0;
  for (i = 0; i < nq; i++) {
    Hit a[K], e[K];
    size_t na, ne;
    REQUIRE(fdb_search(db, qs + i * DIM, K, a, &na) == FDB_OK);
    REQUIRE(fdb_search_exact(db, qs + i * DIM, K, e, &ne) == FDB_OK);
    for (j = 0; j < ne; j++)
      for (t = 0; t < na; t++) if (a[t].id == e[j].id) { hit++; break; }
    tot += ne;
  }
  return tot ? (double)hit / (double)tot : 1.0;
}

/* no search returns a deleted ID and no search reads a deleted vector */
static void searches_clean(Fdb *db, const float *qs, size_t nq) {
  FdbStats st;
  size_t i, j;
  fdb_stats_reset(db);
  for (i = 0; i < nq; i++) {
    Hit h[K];
    size_t n;
    REQUIRE(fdb_search(db, qs + i * DIM, K, h, &n) == FDB_OK);
    for (j = 0; j < n; j++) {
      uint32_t node;
      REQUIRE(fdbi_find(db, h[j].id, &node) == FDB_OK);
      CHECK(db->nodes[node].state == FDB_NODE_LIVE);
    }
  }
  REQUIRE(fdb_stats(db, &st) == FDB_OK);
  CHECK(st.scored_revoked == 0 && st.scored_zeroed == 0);
  CHECK(st.exact_fallback_queries == 0); /* the graph alone filled k */
}

/* Rebuild a copy with the same states, to compare recall with. */
static double rebuild_recall(const Fdb *db, const float *data, const float *qs, size_t nq) {
  FdbOptions o = opts();
  Fdb *c = NULL;
  uint32_t u;
  double r;
  REQUIRE(fdb_create(&o, &c) == FDB_OK);
  for (u = 0; u < db->n_nodes; u++)
    if (db->nodes[u].state == FDB_NODE_LIVE) REQUIRE(fdb_insert(c, db->nodes[u].id, data + db->nodes[u].id * DIM) == FDB_OK);
  r = recall(c, qs, nq);
  fdb_close(c);
  return r;
}

static void test_entry(const float *data, const float *qs) {
  Fdb *db = build(data, 800);
  int bad = 0, i;
  g_degree_drops = 0;
  for (i = 0; i < 8; i++) repair_and_check(db, db->entry, &bad); /* the entry, again and again */
  CHECK(bad == 0);
  CHECK(db->entry == 8);
  searches_clean(db, qs, 100);
  fdb_close(db);
}

/* Two tight clusters joined by a thin line of bridge points: deleting the
 * bridge removes the only short routes between the clusters. */
static void test_bridge(const float *qs_unused) {
  enum { PER = 150, BR = 12, NB = 2 * PER + BR };
  float *pts = (float *)calloc(NB * DIM, sizeof(float));
  TuRng r = {42};
  Fdb *db;
  int bad = 0, i, d;
  REQUIRE(pts != NULL);
  (void)qs_unused;
  for (i = 0; i < NB; i++) {
    double cx = i < PER ? -20.0 : i < 2 * PER ? 20.0 : -18.0 + 36.0 * (i - 2 * PER + 1) / (BR + 1);
    pts[i * DIM] = (float)(cx + (tu_uniform(&r) - 0.5));
    for (d = 1; d < DIM; d++) pts[i * DIM + d] = (float)(tu_uniform(&r) - 0.5);
  }
  db = build(pts, NB);
  for (i = 2 * PER; i < NB; i++) repair_and_check(db, (uint32_t)i, &bad);
  CHECK(bad == 0);
  /* both clusters are still found from the entry (which is in the left one) */
  {
    Hit h[K];
    size_t n;
    float q[DIM] = {20.0f};
    CHECK_STATUS(fdb_search(db, q, K, h, &n), FDB_OK);
    CHECK(n == K && h[0].id >= PER && h[0].id < 2 * PER);
  }
  searches_clean(db, pts, 2 * PER);
  fdb_close(db);
  free(pts);
}

static void test_indegree(const float *data, const float *qs) {
  Fdb *db = build(data, 800);
  int bad = 0, round;
  for (round = 0; round < 40; round++) {
    uint32_t u, best = FDB_NO_NODE;
    for (u = 0; u < db->n_nodes; u++)
      if (db->nodes[u].state == FDB_NODE_LIVE && (best == FDB_NO_NODE || db->nodes[u].in.len > db->nodes[best].in.len)) best = u;
    repair_and_check(db, best, &bad);
  }
  CHECK(bad == 0);
  searches_clean(db, qs, 100);
  printf("REPAIR_RECALL pattern=indegree deleted=40/800 repair=%.4f rebuild=%.4f\n", recall(db, qs, 200),
         rebuild_recall(db, data, qs, 200));
  fdb_close(db);
}

static void test_random(const float *data, const float *qs) {
  Fdb *db = build(data, 800);
  TuRng r = {7};
  uint32_t order[800], i;
  int bad = 0;
  for (i = 0; i < 800; i++) order[i] = i;
  for (i = 799; i > 0; i--) { uint32_t j = (uint32_t)tu_below(&r, i + 1), t = order[i]; order[i] = order[j]; order[j] = t; }
  for (i = 0; i < 80; i++) repair_and_check(db, order[i], &bad); /* 10% */
  CHECK(bad == 0);
  CHECK(g_degree_drops == 0); /* entry, bridge, in-degree and random deletes so far: every in-neighbour got its edge back */
  searches_clean(db, qs, 100);
  printf("REPAIR_RECALL pattern=random deleted=80/800 repair=%.4f rebuild=%.4f\n", recall(db, qs, 200),
         rebuild_recall(db, data, qs, 200));
  fdb_close(db);
}

static void test_clustered(const float *data, const float *qs) {
  Fdb *db = build(data, 800);
  Hit near[80];
  size_t n, i;
  int bad = 0;
  REQUIRE(fdb_search_exact(db, data, 80, near, &n) == FDB_OK && n == 80); /* 10% clustered: record 0 and its nearest (guide, stop B3) */
  for (i = 0; i < n; i++) {
    uint32_t node;
    REQUIRE(fdbi_find(db, near[i].id, &node) == FDB_OK);
    repair_and_check(db, node, &bad);
  }
  CHECK(bad == 0);
  searches_clean(db, qs, 100);
  printf("REPAIR_RECALL pattern=clustered deleted=80/800 repair=%.4f rebuild=%.4f\n", recall(db, qs, 200),
         rebuild_recall(db, data, qs, 200));
  fdb_close(db);
}

static void test_edge_cases(const float *data) {
  Fdb *db;
  int bad = 0;
  uint32_t i, unreach;
  Hit h[3];
  size_t n;
  /* down to nothing, one record at a time from the end */
  db = build(data, 6);
  for (i = 6; i-- > 0;) repair_and_check(db, i, &bad);
  CHECK(bad == 0 && db->live_count == 0 && db->entry == FDB_NO_NODE);
  CHECK_STATUS(fdb_search(db, data, 3, h, &n), FDB_OK);
  CHECK(n == 0);
  /* bad arguments, an erased node, a slot out of range */
  CHECK_STATUS(fdb_repair_delete(NULL, 0), FDB_ERR_BAD_ARG);
  CHECK_STATUS(fdb_repair_delete(db, 6), FDB_ERR_BAD_ARG);
  CHECK_STATUS(fdb_repair_delete(db, 0), FDB_ERR_ALREADY_DELETED);
  CHECK_STATUS(fdb_reachability(NULL, &unreach), FDB_ERR_BAD_ARG);
  fdb_close(db);
  /* the entry's only partner goes: the entry is left with no edges, fine */
  db = build(data, 2);
  repair_and_check(db, 1, &bad);
  CHECK(bad == 0 && db->entry == 0 && db->nodes[0].out.len == 0);
  fdb_close(db);
  /* a soft-deleted record can be repaired too (REVOKED -> no edges) */
  db = build(data, 200);
  CHECK_STATUS(fdb_delete(db, 10, FDB_DEL_SOFT), FDB_OK);
  repair_and_check(db, 10, &bad);
  CHECK(bad == 0);
  fdb_close(db);
  /* in a mixed database other soft-deleted records keep routing edges */
  db = build(data, 300);
  for (i = 0; i < 300; i += 9) CHECK_STATUS(fdb_delete(db, i, FDB_DEL_SOFT), FDB_OK);
  CHECK_STATUS(fdb_repair_delete(db, 100), FDB_OK);
  CHECK_STATUS(fdbi_set_state(db, 100, FDB_NODE_ZEROED), FDB_OK);
  CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
  CHECK_STATUS(fdb_reachability(db, &unreach), FDB_OK);
  CHECK(unreach == 0);
  fdb_close(db);
}

static void test_deterministic(const float *data) {
  Fdb *a = build(data, 400), *b = build(data, 400);
  uint32_t i;
  for (i = 0; i < 400; i += 13) {
    REQUIRE(fdb_repair_delete(a, i) == FDB_OK);
    REQUIRE(fdb_repair_delete(b, i) == FDB_OK);
  }
  CHECK(fdb_graph_hash(a) == fdb_graph_hash(b));
  fdb_close(a);
  fdb_close(b);
}

/* Each allocation of a repair fails in turn: FDB_ERR_OOM (never FDB_OK),
 * and the graph is still consistent, so the coordinator can rebuild. */
static void test_oom(const float *data) {
  unsigned long nth;
  int ok = 0, failed = 0;
  for (nth = 1; nth < 2000 && !ok; nth++) {
    Fdb *db = build(data, 300);
    FdbStatus s;
    fdb_alloc_fail_nth(nth);
    s = fdb_repair_delete(db, 0);
    fdb_alloc_fail_nth(0);
    if (s == FDB_OK) ok = 1;
    else {
      failed = 1;
      CHECK(s == FDB_ERR_OOM);
      CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
      /* the coordinator's fallback: erase the target's edges, rebuild */
      CHECK_STATUS(fdbi_clear_edges(db, 0), FDB_OK);
      if (db->nodes[0].state == FDB_NODE_LIVE) CHECK_STATUS(fdbi_set_state(db, 0, FDB_NODE_REVOKED), FDB_OK);
      CHECK_STATUS(fdb_rebuild_live(db), FDB_OK);
      CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
    }
    fdb_close(db);
  }
  CHECK(ok && failed);
}

/* The Part 1 recall fixture (gate G7: 2,000 clustered 32-D vectors, 20
 * clusters, spread 8.0, seed 20261106, 200 held-out queries): 10% random
 * deletions by repair, then recall vs a rebuild of the same live set. */
static void test_g7_recall(void) {
  enum { GN = 2000, GD = 32, GQ = 200 };
  float *gd = gen_clusters(20261106, 0, GN, GD, 20, 8.0f), *gq = gen_clusters(20261106, 1, GQ, GD, 20, 8.0f);
  FdbOptions o = tu_opts(GD);
  Fdb *db = NULL, *c = NULL;
  TuRng r = {20261106};
  uint32_t order[GN], i, unreach = 1;
  size_t q, j, t, hit_r = 0, hit_c = 0, tot = 0;
  REQUIRE(gd && gq && fdb_create(&o, &db) == FDB_OK && fdb_create(&o, &c) == FDB_OK);
  for (i = 0; i < GN; i++) REQUIRE(fdb_insert(db, i, gd + (size_t)i * GD) == FDB_OK);
  for (i = 0; i < GN; i++) order[i] = i;
  for (i = GN - 1; i > 0; i--) { uint32_t k = (uint32_t)tu_below(&r, i + 1), tmp = order[i]; order[i] = order[k]; order[k] = tmp; }
  for (i = 0; i < GN / 10; i++) {
    CHECK_STATUS(fdb_repair_delete(db, order[i]), FDB_OK);
    CHECK_STATUS(fdbi_set_state(db, order[i], FDB_NODE_ZEROED), FDB_OK);
  }
  CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
  CHECK_STATUS(fdb_reachability(db, &unreach), FDB_OK);
  CHECK(unreach == 0);
  for (i = 0; i < GN; i++)
    if (db->nodes[i].state == FDB_NODE_LIVE) REQUIRE(fdb_insert(c, i, gd + (size_t)i * GD) == FDB_OK);
  for (q = 0; q < GQ; q++) {
    Hit a[K], b[K], e[K];
    size_t na, nb, ne;
    REQUIRE(fdb_search(db, gq + q * GD, K, a, &na) == FDB_OK);
    REQUIRE(fdb_search(c, gq + q * GD, K, b, &nb) == FDB_OK);
    REQUIRE(fdb_search_exact(db, gq + q * GD, K, e, &ne) == FDB_OK);
    for (j = 0; j < ne; j++) {
      for (t = 0; t < na; t++) if (a[t].id == e[j].id) { hit_r++; break; }
      for (t = 0; t < nb; t++) if (b[t].id == e[j].id) { hit_c++; break; }
    }
    tot += ne;
  }
  printf("REPAIR_RECALL pattern=random fixture=G7(2000x32,spread8) deleted=200/2000 repair=%.4f rebuild=%.4f\n",
         (double)hit_r / (double)tot, (double)hit_c / (double)tot);
  CHECK((double)hit_r / (double)tot >= 0.90); /* sanity floor (the G7 target), not the 2-point target */
  fdb_close(db);
  fdb_close(c);
  free(gd);
  free(gq);
}

int main(void) {
  float *data = gen_clusters(20261201, 0, 800, DIM, 16, 7.0f);
  float *qs = gen_clusters(20261201, 1, 200, DIM, 16, 7.0f);
  REQUIRE(data && qs);
  test_entry(data, qs);
  test_bridge(qs);
  test_indegree(data, qs);
  test_random(data, qs);
  test_clustered(data, qs);
  test_edge_cases(data);
  test_deterministic(data);
  test_oom(data);
  test_g7_recall();
  free(data);
  free(qs);
  return tu_finish("test_repair");
}
