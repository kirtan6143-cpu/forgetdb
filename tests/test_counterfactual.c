/* test_counterfactual.c - paired worlds, same IDs, same tie-breaks
 * (Friend B, task B6 for B4; run by `make verify-b`).
 *
 * World H: insert everything, then delete a set with the mode under test.
 * World C: insert only the survivors, same order, same options.
 * World E: exact search on the live set.
 * Checks: REBUILD makes H equal to C (graph hash, ordered IDs and scores);
 * every mode returns only live IDs; release modes never read a deleted
 * vector; an empty deletion set gives H == C; identical vectors under
 * different IDs tie-break the same way in both worlds; and the reason the
 * comparison is H vs C, not before vs after: exact search changes its
 * answer after a deletion although exact search keeps no history. */
#include "test_util.h"

#include "fdb_internal.h"
#include "gen_clusters.h"
#include "worlds.c" /* the shared world-building code of fdb-compare / fdb-bench */

#define N 1200
#define DIM 16
#define NQ 150

static float *g_data, *g_qs;

static WorldsConfig cfg(const uint32_t *del, size_t n_del, FdbDeleteMode mode) {
  WorldsConfig c;
  memset(&c, 0, sizeof c);
  c.data = g_data;
  c.n = N;
  c.dim = DIM;
  c.opt = tu_opts(DIM);
  c.del = del;
  c.n_del = n_del;
  c.mode = mode;
  c.queries = g_qs;
  c.nq = NQ;
  c.k = 10;
  return c;
}

static void test_modes(void) {
  uint32_t del[N];
  size_t n_del;
  WorldsResult r;
  WorldsConfig c;
  CHECK_STATUS(worlds_pick(WP_RANDOM, 0.10, 99, g_data, N, DIM, NULL, del, &n_del), FDB_OK);
  CHECK(n_del == N / 10);
  /* REBUILD: H is C, by construction */
  c = cfg(del, n_del, FDB_DEL_REBUILD);
  CHECK_STATUS(worlds_run(&c, &r), FDB_OK);
  CHECK(r.graph_equal == 1 && r.disagree_frac == 0.0 && r.score_diff_queries == 0);
  CHECK(r.returned_deleted == 0 && r.scored_revoked == 0 && r.scored_zeroed == 0);
  CHECK(r.recall_h == r.recall_c);
  /* the batched shortcut reaches the same canonical graph */
  c.rebuild_sample = 3;
  {
    WorldsResult rb;
    CHECK_STATUS(worlds_run(&c, &rb), FDB_OK);
    CHECK(rb.rebuild_batched == 1 && rb.graph_equal == 1 && rb.disagree_frac == 0.0 && rb.scored_zeroed == 0);
  }
  c.rebuild_sample = 0;
  printf("CF mode=rebuild  graph_equal=%d disagree=%.4f recall_h=%.4f recall_c=%.4f\n", r.graph_equal, r.disagree_frac,
         r.recall_h, r.recall_c);
  /* REPAIR: safe, but not promised to equal C; the difference is measured */
  c = cfg(del, n_del, FDB_DEL_REPAIR);
  CHECK_STATUS(worlds_run(&c, &r), FDB_OK);
  CHECK(r.returned_deleted == 0 && r.scored_revoked == 0 && r.scored_zeroed == 0 && r.unreachable_h == 0);
  CHECK(r.live == N - n_del);
  printf("CF mode=repair   graph_equal=%d disagree=%.4f recall_h=%.4f recall_c=%.4f\n", r.graph_equal, r.disagree_frac,
         r.recall_h, r.recall_c);
  /* SOFT: hides the records but still reads them (the baseline's leak) */
  c = cfg(del, n_del, FDB_DEL_SOFT);
  CHECK_STATUS(worlds_run(&c, &r), FDB_OK);
  CHECK(r.returned_deleted == 0 && r.scored_zeroed == 0);
  CHECK(r.scored_revoked > 0);
  CHECK(r.graph_equal == 0);
  printf("CF mode=soft     graph_equal=%d disagree=%.4f recall_h=%.4f recall_c=%.4f scored_revoked=%llu\n", r.graph_equal,
         r.disagree_frac, r.recall_h, r.recall_c, (unsigned long long)r.scored_revoked);
}

/* The disagreement counter must also count: a soft delete of 30% of the
 * records around one anchor leaves H's routes going through hidden
 * records, so some ordered results differ from C on this data set (a
 * regression check on fixed data, not a general law). */
static void test_disagreement_counts(void) {
  uint32_t del[N];
  size_t n_del;
  WorldsResult r;
  WorldsConfig c;
  CHECK_STATUS(worlds_pick(WP_CLUSTERED, 0.30, 1, g_data, N, DIM, NULL, del, &n_del), FDB_OK);
  c = cfg(del, n_del, FDB_DEL_SOFT);
  c.opt.ef_search = 16; /* a narrow beam, so routing differences show */
  CHECK_STATUS(worlds_run(&c, &r), FDB_OK);
  printf("CF mode=soft clustered 30%% efS=16: disagree=%.4f score_diff_queries=%zu\n", r.disagree_frac, r.score_diff_queries);
  CHECK(r.disagree_frac > 0.0);
  CHECK(r.disagree_frac <= 1.0 && r.score_diff_queries <= NQ);
}

static void test_null_control(void) {
  WorldsResult r;
  WorldsConfig c = cfg(NULL, 0, FDB_DEL_REPAIR);
  CHECK_STATUS(worlds_run(&c, &r), FDB_OK);
  CHECK(r.graph_equal == 1 && r.disagree_frac == 0.0 && r.live == N);
}

static void test_patterns(void) {
  uint32_t a[N], b[N];
  size_t na, nb, i;
  FdbOptions o = tu_opts(DIM);
  /* same seed, same set; different seed, different set */
  CHECK_STATUS(worlds_pick(WP_RANDOM, 0.3, 5, g_data, N, DIM, NULL, a, &na), FDB_OK);
  CHECK_STATUS(worlds_pick(WP_RANDOM, 0.3, 5, g_data, N, DIM, NULL, b, &nb), FDB_OK);
  CHECK(na == nb && memcmp(a, b, na * sizeof a[0]) == 0);
  CHECK_STATUS(worlds_pick(WP_RANDOM, 0.3, 6, g_data, N, DIM, NULL, b, &nb), FDB_OK);
  CHECK(memcmp(a, b, na * sizeof a[0]) != 0);
  /* clustered: the anchor (picked by the seed) first, then its nearest
   * records by exact distance; another seed, another anchor */
  CHECK_STATUS(worlds_pick(WP_CLUSTERED, 0.05, 3, g_data, N, DIM, NULL, a, &na), FDB_OK);
  CHECK_STATUS(worlds_pick(WP_CLUSTERED, 0.05, 4, g_data, N, DIM, NULL, b, &nb), FDB_OK);
  CHECK(na == N / 20 && a[0] != b[0]);
  {
    Fdb *db = NULL;
    Hit h[N / 20];
    size_t nh;
    REQUIRE(fdb_create(&o, &db) == FDB_OK);
    for (i = 0; i < N; i++) REQUIRE(fdb_insert(db, i, g_data + i * DIM) == FDB_OK);
    REQUIRE(fdb_search_exact(db, g_data + (size_t)a[0] * DIM, N / 20, h, &nh) == FDB_OK);
    for (i = 0; i < nh; i++) CHECK(h[i].id == a[i]);
    fdb_close(db);
  }
  /* in-degree: needs the options to build the graph; highest first */
  CHECK_STATUS(worlds_pick(WP_INDEGREE, 0.05, 0, g_data, N, DIM, &o, a, &na), FDB_OK);
  CHECK(na == N / 20);
  CHECK_STATUS(worlds_pick(WP_INDEGREE, 0.05, 0, g_data, N, DIM, NULL, a, &na), FDB_ERR_BAD_ARG);
  CHECK_STATUS(worlds_pick(WP_RANDOM, 1.5, 0, g_data, N, DIM, NULL, a, &na), FDB_ERR_BAD_ARG);
}

/* identical vectors under different IDs: both worlds break ties by ID */
static void test_ties(void) {
  float *d = (float *)malloc(sizeof(float) * 60 * DIM);
  uint32_t del[3] = {0, 1, 2};
  WorldsConfig c;
  WorldsResult r;
  size_t i;
  REQUIRE(d != NULL);
  for (i = 0; i < 60; i++) memcpy(d + i * DIM, g_data + (i % 10) * DIM, DIM * sizeof(float)); /* 6 copies each */
  c = cfg(del, 3, FDB_DEL_REBUILD);
  c.data = d;
  c.n = 60;
  c.queries = d;
  c.nq = 10;
  CHECK_STATUS(worlds_run(&c, &r), FDB_OK);
  CHECK(r.graph_equal == 1 && r.disagree_frac == 0.0);
  free(d);
}

/* Why not compare before vs after: exact search has no history, yet its
 * answer changes when a returned record is deleted. Only H vs C isolates
 * leftover history. */
static void test_before_after_is_wrong(void) {
  FdbOptions o = tu_opts(DIM);
  Fdb *db = NULL;
  Hit before[3], after[3];
  size_t nb, na, i;
  REQUIRE(fdb_create(&o, &db) == FDB_OK);
  for (i = 0; i < 200; i++) REQUIRE(fdb_insert(db, i, g_data + i * DIM) == FDB_OK);
  REQUIRE(fdb_search_exact(db, g_qs, 3, before, &nb) == FDB_OK);
  REQUIRE(fdb_delete(db, before[0].id, FDB_DEL_REBUILD) == FDB_OK);
  REQUIRE(fdb_search_exact(db, g_qs, 3, after, &na) == FDB_OK);
  CHECK(nb == 3 && na == 3 && after[0].id == before[1].id && after[2].id != before[2].id);
  fdb_close(db);
}

int main(void) {
  g_data = gen_clusters(1312, 0, N, DIM, 12, 6.0f);
  g_qs = gen_clusters(1312, 2, NQ, DIM, 12, 6.0f);
  REQUIRE(g_data && g_qs);
  test_modes();
  test_null_control();
  test_disagreement_counts();
  test_patterns();
  test_ties();
  test_before_after_is_wrong();
  free(g_data);
  free(g_qs);
  return tu_finish("test_counterfactual");
}
