/* test_search_recall.c - graph search against the exact answer key (K).
 * Step 5, gate G7, check V7, invariant I5.
 *
 * Fixed fixture (docs/ARCHITECTURE.md G7): 2,000 clustered 32-D vectors,
 * M=16, ef_construction=100, ef_search=64, 200 held-out queries from the
 * same clusters (generator stream 1). Prints "RECALL@10 <value>", which
 * scripts/run_verify.sh compares with scripts/recall_recorded.txt.
 *
 * SPREAD is 8.0 so the 20 clusters overlap. With spread 1.0 the clusters
 * are so far apart that recall is 1.000 at every beam width, which tests
 * nothing. The ef sweep printed below shows the graph doing real work:
 * recall rises with the beam width while distance calls stay well below
 * the N calls per query that brute force needs. */
#include "test_util.h"

#include <math.h>

#include "fdb_internal.h"
#include "gen_clusters.h"

#define N 2000
#define DIM 32
#define NQ 200
#define K 10
#define SEED 20261106u
#define CLUSTERS 20
#define SPREAD 8.0f

static void test_recall(void) {
  FdbOptions o = tu_opts(DIM);
  Fdb *db = NULL;
  float *data = gen_clusters(SEED, 0, N, DIM, CLUSTERS, SPREAD);
  float *qs = gen_clusters(SEED, 1, NQ, DIM, CLUSTERS, SPREAD);
  Hit ha[K], he[K];
  size_t na, ne, i, j, t, hits = 0, total = 0;
  double recall;
  FdbStats st;
  REQUIRE(data != NULL && qs != NULL);
  CHECK_STATUS(fdb_create(&o, &db), FDB_OK);
  REQUIRE(db != NULL);
  for (i = 0; i < N; i++) CHECK_STATUS(fdb_insert(db, (FdbId)(1000 + i), data + i * DIM), FDB_OK);
  CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
  fdb_stats_reset(db);
  for (i = 0; i < NQ; i++) {
    const float *q = qs + i * DIM;
    CHECK_STATUS(fdb_search(db, q, K, ha, &na), FDB_OK);
    CHECK_STATUS(fdb_search_exact(db, q, K, he, &ne), FDB_OK);
    CHECK(na == K && ne == K);
    for (j = 0; j < na; j++) {
      /* sorted by (distance, id), and the reported distance is the real one */
      if (j > 0) CHECK(ha[j - 1].distance < ha[j].distance ||
                       (ha[j - 1].distance == ha[j].distance && ha[j - 1].id < ha[j].id));
      CHECK(ha[j].id >= 1000 && ha[j].id < 1000 + N);
    }
    for (j = 0; j < ne; j++)
      for (t = 0; t < na; t++)
        if (ha[t].id == he[j].id) { hits++; break; }
    total += ne;
  }
  recall = (double)hits / (double)total;
  CHECK_STATUS(fdb_stats(db, &st), FDB_OK);
  printf("RECALL@10 %.4f\n", recall);
  printf("fixture: N=%d dim=%d clusters=%d spread=%.1f seed=%u queries=%d; M=%u efC=%u efS=%u\n",
         N, DIM, CLUSTERS, (double)SPREAD, (unsigned)SEED, NQ, o.M, o.ef_construction, o.ef_search);
  printf("exact fallbacks: %llu\n", (unsigned long long)st.exact_fallback_queries);
  CHECK(recall >= 0.90); /* proposed G7 target */
  CHECK(st.exact_fallback_queries == 0);

  /* ef sweep on the same graph (white-box: ef_search changed in place) */
  {
    static const uint32_t efs[4] = {10, 16, 32, 64};
    double r[4], per_q[4];
    int e;
    for (e = 0; e < 4; e++) {
      db->opt.ef_search = efs[e];
      fdb_stats_reset(db);
      hits = 0;
      for (i = 0; i < NQ; i++) {
        CHECK_STATUS(fdb_search(db, qs + i * DIM, K, ha, &na), FDB_OK);
        CHECK_STATUS(fdb_search_exact(db, qs + i * DIM, K, he, &ne), FDB_OK);
        for (j = 0; j < ne; j++)
          for (t = 0; t < na; t++)
            if (ha[t].id == he[j].id) { hits++; break; }
      }
      CHECK_STATUS(fdb_stats(db, &st), FDB_OK);
      r[e] = (double)hits / (double)total;
      /* subtract the N calls per query made by the exact answer key */
      per_q[e] = (double)(st.distance_calls - (uint64_t)NQ * N) / NQ;
      printf("  ef_search=%-3u recall@10=%.4f  graph distance calls per query=%.0f (brute force: %d)\n",
             efs[e], r[e], per_q[e], N);
    }
    CHECK(r[0] < r[3]);          /* a wider beam finds more true neighbours */
    CHECK(per_q[3] < 0.5 * N);   /* the graph is not secretly brute force */
    db->opt.ef_search = o.ef_search;
  }
  fdb_close(db);
  free(data);
  free(qs);
}

static void test_edge_cases(void) {
  FdbOptions o = tu_opts(4);
  Fdb *db = NULL;
  const float q[4] = {0, 0, 0, 0};
  float bad[4] = {0, 0, 0, 0};
  Hit h[64];
  size_t n = 123, i;
  /* empty database */
  CHECK_STATUS(fdb_create(&o, &db), FDB_OK);
  REQUIRE(db != NULL);
  CHECK_STATUS(fdb_search(db, q, 10, h, &n), FDB_OK);
  CHECK(n == 0);
  CHECK_STATUS(fdb_search_exact(db, q, 10, h, &n), FDB_OK);
  CHECK(n == 0);
  /* bad arguments */
  CHECK_STATUS(fdb_search(NULL, q, 10, h, &n), FDB_ERR_BAD_ARG);
  CHECK_STATUS(fdb_search(db, NULL, 10, h, &n), FDB_ERR_BAD_ARG);
  CHECK_STATUS(fdb_search(db, q, 10, NULL, &n), FDB_ERR_BAD_ARG);
  CHECK_STATUS(fdb_search(db, q, 10, h, NULL), FDB_ERR_BAD_ARG);
  bad[2] = (float)NAN;
  CHECK_STATUS(fdb_search(db, bad, 10, h, &n), FDB_ERR_NONFINITE);
  CHECK(n == 0);
  bad[2] = (float)INFINITY;
  CHECK_STATUS(fdb_search_exact(db, bad, 10, h, &n), FDB_ERR_NONFINITE);

  for (i = 0; i < 30; i++) {
    float v[4];
    v[0] = (float)i; v[1] = (float)(i % 3); v[2] = 1.0f; v[3] = -2.0f;
    CHECK_STATUS(fdb_insert(db, (FdbId)i, v), FDB_OK);
  }
  /* k = 0 */
  CHECK_STATUS(fdb_search(db, q, 0, NULL, &n), FDB_OK);
  CHECK(n == 0);
  /* k = 1 */
  CHECK_STATUS(fdb_search(db, q, 1, h, &n), FDB_OK);
  CHECK(n == 1 && h[0].id == 0);
  /* k > N: every live record exactly once */
  CHECK_STATUS(fdb_search(db, q, 64, h, &n), FDB_OK);
  CHECK(n == 30);
  {
    int seen[30] = {0};
    for (i = 0; i < n; i++) if (h[i].id < 30) seen[h[i].id]++;
    for (i = 0; i < 30; i++) CHECK(seen[i] == 1);
  }
  /* all records soft-deleted: nothing returned (I5) */
  for (i = 0; i < 30; i++) CHECK_STATUS(fdb_delete(db, (FdbId)i, FDB_DEL_SOFT), FDB_OK);
  CHECK_STATUS(fdb_search(db, q, 10, h, &n), FDB_OK);
  CHECK(n == 0);
  CHECK_STATUS(fdb_search_exact(db, q, 10, h, &n), FDB_OK);
  CHECK(n == 0);
  CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
  fdb_close(db);
}

/* Most records deleted: search must still fill k with LIVE results (I5)
 * by widening the beam. (The exact fallback itself is tested below.) */
static void test_fill_after_many_deletes(void) {
  FdbOptions o = tu_opts(8);
  Fdb *db = NULL;
  float *data = gen_clusters(77, 0, 600, 8, 6, 1.0f);
  Hit ha[10], he[10];
  size_t na, ne, i;
  REQUIRE(data != NULL);
  CHECK_STATUS(fdb_create(&o, &db), FDB_OK);
  REQUIRE(db != NULL);
  for (i = 0; i < 600; i++) CHECK_STATUS(fdb_insert(db, (FdbId)i, data + i * 8), FDB_OK);
  for (i = 0; i < 600; i++)
    if (i % 25 != 0) CHECK_STATUS(fdb_delete(db, (FdbId)i, FDB_DEL_SOFT), FDB_OK); /* 24 live */
  fdb_stats_reset(db);
  for (i = 0; i < 20; i++) {
    size_t j;
    CHECK_STATUS(fdb_search(db, data + i * 8, 10, ha, &na), FDB_OK);
    CHECK_STATUS(fdb_search_exact(db, data + i * 8, 10, he, &ne), FDB_OK);
    CHECK(na == 10 && ne == 10);
    for (j = 0; j < na; j++) CHECK(ha[j].id % 25 == 0);
  }
  {
    /* the beam of 64 holds only ~3 LIVE records here, so every query had
     * to widen it; all of them were answered by the wider beam, none by the
     * exact fallback (second review: the widening was untested) */
    FdbStats st;
    CHECK_STATUS(fdb_stats(db, &st), FDB_OK);
    CHECK(st.exact_fallback_queries == 0);
  }
  fdb_close(db);
  free(data);
}

/* A LIVE record that no edge reaches can only be found by the exact
 * fallback. Cut every edge of one record, search right next to it, and the
 * answer must still be exact, with exact_fallback_queries counting it. */
static void test_exact_fallback(void) {
  FdbOptions o = tu_opts(8);
  Fdb *db = NULL;
  float *data = gen_clusters(91, 0, 400, 8, 5, 2.0f);
  Hit ha[10], he[10];
  size_t na, ne, i;
  uint32_t node;
  FdbStats st;
  REQUIRE(data != NULL);
  CHECK_STATUS(fdb_create(&o, &db), FDB_OK);
  REQUIRE(db != NULL);
  for (i = 0; i < 400; i++) CHECK_STATUS(fdb_insert(db, (FdbId)i, data + i * 8), FDB_OK);
  CHECK_STATUS(fdbi_find(db, 250, &node), FDB_OK);
  CHECK_STATUS(fdbi_clear_edges(db, node), FDB_OK); /* record 250 is now unreachable */
  fdb_stats_reset(db);
  /* k = 400 needs every LIVE record, so the unreachable one forces the fallback */
  {
    Hit *all = (Hit *)malloc(400 * sizeof *all);
    size_t nall, j;
    int seen = 0;
    REQUIRE(all != NULL);
    CHECK_STATUS(fdb_search(db, data + 250 * 8, 400, all, &nall), FDB_OK);
    CHECK(nall == 400);
    for (j = 0; j < nall; j++) if (all[j].id == 250) seen = 1;
    CHECK(seen);
    free(all);
  }
  CHECK_STATUS(fdb_stats(db, &st), FDB_OK);
  CHECK(st.exact_fallback_queries == 1);
  /* a k=10 query right next to it: the answer key has id 250 first */
  CHECK_STATUS(fdb_search(db, data + 250 * 8, 10, ha, &na), FDB_OK);
  CHECK_STATUS(fdb_search_exact(db, data + 250 * 8, 10, he, &ne), FDB_OK);
  CHECK(he[0].id == 250);
  CHECK(na == ne);
  /* the graph search may legitimately miss 250 at k=10 (it is unreachable
   * and the beam can still fill k from reachable records); what must hold
   * is that every result is a real record with its true distance */
  for (i = 0; i < na; i++) {
    double d = 0.0;
    size_t c;
    CHECK(ha[i].id < 400);
    if (ha[i].id >= 400) continue;
    for (c = 0; c < 8; c++) {
      double x = (double)data[250 * 8 + c] - (double)data[ha[i].id * 8 + c];
      d += x * x;
    }
    CHECK(ha[i].distance == d);
  }
  fdb_close(db);
  free(data);
}

/* A huge ef_construction must not make inserts fail (the beam is capped at
 * the number of nodes) and must build the same graph as ef = N. */
static void test_huge_ef(void) {
  FdbOptions a = tu_opts(4), b = tu_opts(4);
  Fdb *da = NULL, *dbb = NULL;
  float *data = gen_clusters(5, 0, 120, 4, 3, 2.0f);
  size_t i;
  REQUIRE(data != NULL);
  a.ef_construction = UINT32_MAX;
  a.ef_search = UINT32_MAX;
  b.ef_construction = 120;
  b.ef_search = 120;
  CHECK_STATUS(fdb_create(&a, &da), FDB_OK);
  CHECK_STATUS(fdb_create(&b, &dbb), FDB_OK);
  REQUIRE(da != NULL && dbb != NULL);
  for (i = 0; i < 120; i++) {
    CHECK_STATUS(fdb_insert(da, (FdbId)i, data + i * 4), FDB_OK);
    CHECK_STATUS(fdb_insert(dbb, (FdbId)i, data + i * 4), FDB_OK);
  }
  CHECK(fdb_graph_hash(da) == fdb_graph_hash(dbb));
  {
    Hit h[5];
    size_t n;
    CHECK_STATUS(fdb_search(da, data, 5, h, &n), FDB_OK);
    CHECK(n == 5 && h[0].id == 0);
  }
  fdb_close(da);
  fdb_close(dbb);
  free(data);
}

/* The visited array uses a generation counter; after about 4 billion
 * searches it wraps around and the array is cleared once. Force that. */
static void test_visit_wrap(void) {
  FdbOptions o = tu_opts(8);
  Fdb *db = NULL;
  float *data = gen_clusters(13, 0, 300, 8, 4, 2.0f);
  Hit a[10], b[10];
  size_t na, nb, i;
  REQUIRE(data != NULL);
  REQUIRE(fdb_create(&o, &db) == FDB_OK);
  for (i = 0; i < 300; i++) REQUIRE(fdb_insert(db, (FdbId)i, data + i * 8) == FDB_OK);
  CHECK_STATUS(fdb_search(db, data + 40 * 8, 10, a, &na), FDB_OK);
  db->visit_gen = UINT32_MAX; /* the next search wraps to 0 and must clear */
  for (i = 0; i < 300; i++) db->visited[i] = 1; /* stale stamps that must not count */
  CHECK_STATUS(fdb_search(db, data + 40 * 8, 10, b, &nb), FDB_OK);
  CHECK(db->visit_gen == 1);
  CHECK(na == nb);
  for (i = 0; i < na && i < nb; i++) CHECK(a[i].id == b[i].id && a[i].distance == b[i].distance);
  fdb_close(db);
  free(data);
}

int main(void) {
  test_visit_wrap();
  test_recall();
  test_edge_cases();
  test_fill_after_many_deletes();
  test_exact_fallback();
  test_huge_ef();
  return tu_finish("test_search_recall");
}
