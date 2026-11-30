/* test_rebuild.c - canonical rebuild (Friend B, task B2; check V13).
 *
 * Acceptance: after soft-deleting and erasing records, fdb_rebuild_live
 * gives exactly the graph that inserting only the LIVE records, in the same
 * order with the same options, gives (equal fdb_graph_hash, equal search
 * results), and no deleted record keeps an edge. Edge cases: empty,
 * all deleted, a single LIVE record, rebuild twice, out of memory. */
#include "test_util.h"

#include "fdb_internal.h"
#include "fdb_alloc.h"
#include "gen_clusters.h"
#include "graph.h"

#define N 600
#define DIM 8
#define NQ 60

static Fdb *build_all(const float *data, size_t n) {
  FdbOptions o = tu_opts(DIM);
  Fdb *db = NULL;
  size_t i;
  REQUIRE(fdb_create(&o, &db) == FDB_OK);
  for (i = 0; i < n; i++) REQUIRE(fdb_insert(db, (FdbId)(i + 1), data + i * DIM) == FDB_OK);
  return db;
}

/* The independent reference: a fresh database with only the LIVE records. */
static Fdb *build_filtered(const Fdb *src, const float *data) {
  FdbOptions o = tu_opts(DIM);
  Fdb *db = NULL;
  uint32_t u;
  REQUIRE(fdb_create(&o, &db) == FDB_OK);
  for (u = 0; u < src->n_nodes; u++)
    if (src->nodes[u].state == FDB_NODE_LIVE) {
      FdbId id = src->nodes[u].id;
      REQUIRE(fdb_insert(db, id, data + (size_t)(id - 1) * DIM) == FDB_OK);
    }
  return db;
}

static void erase(Fdb *db, FdbId id) { /* test-only ZEROED tombstone, without the coordinator */
  uint32_t node;
  REQUIRE(fdbi_find(db, id, &node) == FDB_OK);
  REQUIRE(fdbi_clear_edges(db, node) == FDB_OK);
  REQUIRE(fdbi_set_state(db, node, FDB_NODE_ZEROED) == FDB_OK);
}

static int no_edges_on_dead(const Fdb *db) {
  uint32_t u;
  for (u = 0; u < db->n_nodes; u++)
    if (db->nodes[u].state != FDB_NODE_LIVE && (db->nodes[u].out.len || db->nodes[u].in.len)) return 0;
  return 1;
}

static void same_results(Fdb *a, Fdb *b, const float *qs) {
  size_t i, j;
  for (i = 0; i < NQ; i++) {
    Hit x[10], y[10];
    size_t nx, ny;
    CHECK_STATUS(fdb_search(a, qs + i * DIM, 10, x, &nx), FDB_OK);
    CHECK_STATUS(fdb_search(b, qs + i * DIM, 10, y, &ny), FDB_OK);
    CHECK(nx == ny);
    for (j = 0; j < nx && j < ny; j++) CHECK(x[j].id == y[j].id && x[j].distance == y[j].distance);
  }
}

static void test_equals_filtered(const float *data, const float *qs) {
  Fdb *h = build_all(data, N), *c;
  FdbStats st;
  size_t i;
  uint64_t h1;
  /* soft-delete every 7th record and the first three (the entry point among them) */
  for (i = 1; i <= N; i++)
    if (i % 7 == 0 || i <= 3) REQUIRE(fdb_delete(h, (FdbId)i, FDB_DEL_SOFT) == FDB_OK);
  /* and erase a few records completely */
  erase(h, 100);
  erase(h, 101);
  erase(h, 599);
  CHECK_STATUS(fdb_rebuild_live(h), FDB_OK);
  CHECK_STATUS(fdb_check_invariants(h, NULL, 0), FDB_OK);
  CHECK(no_edges_on_dead(h));
  c = build_filtered(h, data);
  CHECK(fdb_graph_hash(h) != 0);
  CHECK(fdb_graph_hash(h) == fdb_graph_hash(c));
  CHECK(h->entry == 3 && h->live_count == c->live_count);
  /* searches on the rebuilt index never read a deleted vector (I4, V9) */
  fdb_stats_reset(h);
  same_results(h, c, qs);
  REQUIRE(fdb_stats(h, &st) == FDB_OK);
  CHECK(st.scored_revoked == 0 && st.scored_zeroed == 0);
  /* rebuilding again changes nothing */
  h1 = fdb_graph_hash(h);
  CHECK_STATUS(fdb_rebuild_live(h), FDB_OK);
  CHECK(fdb_graph_hash(h) == h1);
  /* the rebuild itself never reads a deleted vector either */
  fdb_stats_reset(h);
  CHECK_STATUS(fdb_rebuild_live(h), FDB_OK);
  REQUIRE(fdb_stats(h, &st) == FDB_OK);
  CHECK(st.scored_revoked == 0 && st.scored_zeroed == 0);
  fdb_close(h);
  fdb_close(c);
}

static void test_edge_cases(const float *data) {
  Fdb *db;
  Hit hit[5];
  size_t n, i;
  FdbOptions o = tu_opts(DIM);
  /* empty database */
  REQUIRE(fdb_create(&o, &db) == FDB_OK);
  CHECK_STATUS(fdb_rebuild_live(db), FDB_OK);
  CHECK(db->entry == FDB_NO_NODE);
  fdb_close(db);
  /* every record deleted */
  db = build_all(data, 40);
  for (i = 1; i <= 40; i++) REQUIRE(fdb_delete(db, (FdbId)i, FDB_DEL_SOFT) == FDB_OK);
  CHECK_STATUS(fdb_rebuild_live(db), FDB_OK);
  CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
  CHECK(no_edges_on_dead(db) && db->entry == FDB_NO_NODE);
  CHECK_STATUS(fdb_search(db, data, 5, hit, &n), FDB_OK);
  CHECK(n == 0);
  CHECK(fdb_graph_hash(db) != 0); /* defined (not "out of memory") even with no LIVE node */
  fdb_close(db);
  /* exactly one LIVE record, which is not node 0 */
  db = build_all(data, 40);
  for (i = 1; i <= 40; i++)
    if (i != 17) REQUIRE(fdb_delete(db, (FdbId)i, FDB_DEL_SOFT) == FDB_OK);
  CHECK_STATUS(fdb_rebuild_live(db), FDB_OK);
  CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
  CHECK(no_edges_on_dead(db) && db->entry == 16 && db->nodes[16].out.len == 0);
  CHECK_STATUS(fdb_search(db, data, 5, hit, &n), FDB_OK);
  CHECK(n == 1 && hit[0].id == 17);
  fdb_close(db);
  /* two LIVE records: one edge each way, as a fresh build of two gives */
  db = build_all(data, 10);
  for (i = 1; i <= 10; i++)
    if (i != 4 && i != 9) REQUIRE(fdb_delete(db, (FdbId)i, FDB_DEL_SOFT) == FDB_OK);
  CHECK_STATUS(fdb_rebuild_live(db), FDB_OK);
  CHECK(graph_has_edge(db, 3, 8) && graph_has_edge(db, 8, 3));
  {
    Fdb *c = build_filtered(db, data);
    CHECK(fdb_graph_hash(db) == fdb_graph_hash(c));
    fdb_close(c);
  }
  fdb_close(db);
  /* bad argument */
  CHECK_STATUS(fdb_rebuild_live(NULL), FDB_ERR_BAD_ARG);
}

/* Each allocation inside a rebuild is failed in turn: the rebuild must
 * report FDB_ERR_OOM (never FDB_OK), leave a graph that still passes the
 * invariant check, and a later rebuild must give the canonical graph. */
static void test_oom(const float *data) {
  Fdb *ref = build_all(data, 120), *db;
  unsigned long nth;
  int failed_once = 0, ok_once = 0;
  size_t i;
  uint64_t want;
  for (i = 1; i <= 120; i += 5) REQUIRE(fdb_delete(ref, (FdbId)i, FDB_DEL_SOFT) == FDB_OK);
  {
    Fdb *c = build_filtered(ref, data);
    want = fdb_graph_hash(c);
    fdb_close(c);
  }
  for (nth = 1; nth < 4000 && !ok_once; nth++) {
    FdbStatus s;
    db = build_all(data, 120);
    for (i = 1; i <= 120; i += 5) REQUIRE(fdb_delete(db, (FdbId)i, FDB_DEL_SOFT) == FDB_OK);
    fdb_alloc_fail_nth(nth);
    s = fdb_rebuild_live(db);
    fdb_alloc_fail_nth(0);
    if (s == FDB_OK) {
      ok_once = 1;
      CHECK(fdb_graph_hash(db) == want);
    } else {
      failed_once = 1;
      CHECK(s == FDB_ERR_OOM);
      CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
      CHECK_STATUS(fdb_rebuild_live(db), FDB_OK);
      CHECK(fdb_graph_hash(db) == want);
    }
    fdb_close(db);
  }
  CHECK(failed_once && ok_once);
  fdb_close(ref);
}

int main(void) {
  float *data = gen_clusters(20261130, 0, N, DIM, 12, 3.0f);
  float *qs = gen_clusters(20261130, 1, NQ, DIM, 12, 3.0f);
  REQUIRE(data && qs);
  test_equals_filtered(data, qs);
  test_edge_cases(data);
  test_oom(data);
  free(data);
  free(qs);
  return tu_finish("test_rebuild");
}
