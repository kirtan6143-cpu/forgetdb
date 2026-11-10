/* test_ops_fuzz.c - 10,000 seeded random operations against a simple model
 * (K). Step 6, gate G6, check V6.
 *
 * The model is a plain array: for every possible ID, its state and its own
 * copy of the vector (test data, outside the engine). After each operation
 * the engine must agree with the model:
 *   - status codes (OK, DUP_ID, NOT_FOUND, ALREADY_DELETED, NONFINITE)
 *   - I5: search returns only LIVE IDs, exactly min(k, live) of them
 *   - exact search equals the model's brute force, distance for distance
 *   - I7: live/revoked counts agree, scored_zeroed stays 0
 * fdb_check_invariants (I1 and the rest) runs every 250 operations.
 *
 * Then an out-of-memory phase: using the fdb_alloc test hook, the 1st,
 * 2nd, 3rd ... allocation of an insert, a search and fdb_create is made to
 * fail in turn. Every failure must return FDB_ERR_OOM and leave the whole
 * structure (every node, both edge lists, map, counts, entry, next_seq)
 * exactly as before. */
#include "test_util.h"

#include <math.h>

#include "fdb_alloc.h"
#include "fdb_internal.h"
#include "gen_clusters.h"

#define OPS 10000
#define ID_RANGE 2500
#define DIM 8
#define SEED 777

enum { M_ABSENT = 0, M_LIVE = 1, M_REVOKED = 2 };

typedef struct { int state; float v[DIM]; } ModelRec;

typedef struct { double d; FdbId id; } Pair;

static int pair_cmp(const void *pa, const void *pb) {
  const Pair *a = (const Pair *)pa, *b = (const Pair *)pb;
  if (a->d != b->d) return a->d < b->d ? -1 : 1;
  return (a->id > b->id) - (a->id < b->id);
}

static double l2(const float *a, const float *b) {
  double s = 0.0;
  int i;
  for (i = 0; i < DIM; i++) {
    double d = (double)a[i] - (double)b[i];
    s += d * d;
  }
  return s;
}

/* Fingerprint of the WHOLE structure, including non-LIVE nodes and the
 * order of every list (stricter than fdb_graph_hash). */
static uint64_t full_fingerprint(const Fdb *db) {
  uint64_t h = 1469598103934665603ULL;
  uint32_t u, i;
#define MIX(x) do { h ^= (uint64_t)(x); h *= 1099511628211ULL; } while (0)
  MIX(db->n_nodes); MIX(db->entry); MIX(db->next_seq); MIX(db->map.len);
  MIX(db->live_count); MIX(db->revoked_count); MIX(db->zeroed_count); MIX(db->vs.count);
  for (u = 0; u < db->n_nodes; u++) {
    const FdbNode *n = &db->nodes[u];
    MIX(n->id); MIX(n->insertion_seq); MIX(n->state); MIX(n->slot);
    MIX(db->vs.state[u]);
    MIX(n->out.len);
    for (i = 0; i < n->out.len; i++) MIX(n->out.items[i]);
    MIX(n->in.len);
    for (i = 0; i < n->in.len; i++) MIX(n->in.items[i]);
  }
  /* every stored vector byte too (ChatGPT review: a rollback that changed
   * an existing vector was invisible before) */
  {
    const unsigned char *b = (const unsigned char *)db->vs.data;
    size_t k, nb = db->vs.count * db->vs.dim * sizeof(float);
    for (k = 0; k < nb; k++) MIX(b[k]);
  }
#undef MIX
  return h;
}

static void oom_phase(Fdb *db, const float *pool) {
  unsigned long n, failures = 0;
  const float *v = pool + 4095 * DIM;
  Hit h[10];
  size_t cnt;
  FdbStatus s;
  /* insert: fail allocation 1, 2, 3, ... until the insert succeeds */
  for (n = 1; n < 500; n++) {
    uint64_t before = full_fingerprint(db);
    fdb_alloc_fail_nth(n);
    s = fdb_insert(db, (FdbId)(ID_RANGE + 7), v);
    fdb_alloc_fail_nth(0);
    if (s == FDB_OK) break;
    failures++;
    CHECK_STATUS(s, FDB_ERR_OOM);
    CHECK(full_fingerprint(db) == before);
    CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
  }
  CHECK(s == FDB_OK && failures >= 3); /* the insert really did allocate several times */
  printf("OOM phase: insert failed cleanly at each of its first %lu allocations\n", failures);
  /* search: an OOM returns FDB_ERR_OOM with count 0, then searching works again */
  for (n = 1; n < 50; n++) {
    uint64_t before = full_fingerprint(db);
    fdb_alloc_fail_nth(n);
    cnt = 99;
    s = fdb_search(db, v, 10, h, &cnt);
    fdb_alloc_fail_nth(0);
    CHECK(full_fingerprint(db) == before);
    if (s == FDB_OK) break;
    CHECK_STATUS(s, FDB_ERR_OOM);
    CHECK(cnt == 0);
  }
  CHECK_STATUS(fdb_search(db, v, 10, h, &cnt), FDB_OK);
  CHECK(cnt == 10);
  /* The new record is stored and LIVE, and the answer key finds a record at
   * distance 0. (It need not be the graph's first hit: an older record may
   * hold the identical vector and win the tie by smaller ID, which 100-seed
   * fuzzing showed happens for about a third of seeds.) */
  {
    uint32_t node;
    Hit e[10];
    size_t ce;
    CHECK_STATUS(fdbi_find(db, (FdbId)(ID_RANGE + 7), &node), FDB_OK);
    CHECK(db->nodes[node].state == FDB_NODE_LIVE);
    CHECK_STATUS(fdb_search_exact(db, v, 10, e, &ce), FDB_OK);
    CHECK(ce == 10 && e[0].distance == 0.0);
  }
  /* create: every failing allocation gives OOM and a NULL handle (ASan
   * reports a leak if anything allocated before it is not freed) */
  for (n = 1; n < 50; n++) {
    FdbOptions o = tu_opts(DIM);
    Fdb *x = (Fdb *)&o;
    fdb_alloc_fail_nth(n);
    s = fdb_create(&o, &x);
    fdb_alloc_fail_nth(0);
    if (s == FDB_OK) { fdb_close(x); break; }
    CHECK_STATUS(s, FDB_ERR_OOM);
    CHECK(x == NULL);
  }
}

/* Second review: the main OOM phase runs on a large database whose tables
 * never need to grow. Here fresh databases sit exactly at a growth point
 * (hash map at 12 records, node table and vector store at 17, the search's
 * visited array at 65), and the next insert is failed at every allocation. */
/* Build the same small database again (identical every time). */
static Fdb *growth_db(const float *pool, size_t n) {
  FdbOptions o = tu_opts(DIM);
  Fdb *db = NULL;
  size_t i;
  REQUIRE(fdb_create(&o, &db) == FDB_OK);
  for (i = 0; i < n; i++) REQUIRE(fdb_insert(db, (FdbId)i, pool + i * DIM) == FDB_OK);
  return db;
}

static void oom_growth(const float *pool) {
  static const size_t sizes[3] = {11, 16, 64};
  int s;
  for (s = 0; s < 3; s++) {
    unsigned long n, failures = 0, grown_allocs = 0;
    FdbStatus st = FDB_ERR_OOM;
    /* A FRESH identical database for every failure index, so a table that
     * grew during an earlier failed attempt cannot shift which allocation
     * the n-th one is (ChatGPT review finding). */
    for (n = 1; n < 500; n++) {
      Fdb *db = growth_db(pool, sizes[s]);
      uint64_t before = full_fingerprint(db);
      unsigned long a0 = fdb_alloc_count();
      fdb_alloc_fail_nth(n);
      st = fdb_insert(db, (FdbId)sizes[s], pool + sizes[s] * DIM);
      fdb_alloc_fail_nth(0);
      if (st == FDB_OK) {
        grown_allocs = fdb_alloc_count() - a0;
        CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
        fdb_close(db);
        break;
      }
      failures++;
      CHECK_STATUS(st, FDB_ERR_OOM);
      CHECK(full_fingerprint(db) == before);
      CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
      fdb_close(db);
    }
    CHECK(st == FDB_OK);
    /* every allocation the successful insert made was failed once before */
    CHECK(failures == grown_allocs);
    printf("OOM growth: insert number %zu makes %lu allocations; failing each one in turn left the database unchanged\n",
           sizes[s] + 1, grown_allocs);
  }
}

int main(void) {
  FdbOptions o = tu_opts(DIM);
  Fdb *db = NULL;
  ModelRec *model = (ModelRec *)calloc(ID_RANGE, sizeof *model);
  Pair *pairs = (Pair *)malloc(ID_RANGE * sizeof *pairs);
  float *pool = gen_clusters(SEED, 0, 4096, DIM, 12, 2.0f);
  TuRng r = {SEED};
  size_t live = 0, revoked = 0, op;
  unsigned long n_ins = 0, n_dup = 0, n_search = 0, n_del = 0, n_del_bad = 0, n_bad = 0;
  char rep[2048];
  REQUIRE(model && pairs && pool);
  o.M = 8;
  o.ef_construction = 40;
  o.ef_search = 20;
  REQUIRE(fdb_create(&o, &db) == FDB_OK);

  for (op = 0; op < OPS; op++) {
    uint64_t kind = tu_below(&r, 100);
    FdbId id = (FdbId)tu_below(&r, ID_RANGE);
    if (kind < 45) { /* insert */
      const float *v = pool + tu_below(&r, 4096) * DIM;
      FdbStatus s = fdb_insert(db, id, v);
      if (model[id].state == M_ABSENT) {
        CHECK_STATUS(s, FDB_OK);
        model[id].state = M_LIVE;
        memcpy(model[id].v, v, sizeof model[id].v);
        live++;
        n_ins++;
      } else {
        CHECK_STATUS(s, FDB_ERR_DUP_ID);
        n_dup++;
      }
    } else if (kind < 75) { /* search: graph and exact */
      size_t k = (size_t)tu_below(&r, 15), want, got_n, i, np = 0;
      Hit h[16], e[16];
      const float *q = pool + tu_below(&r, 4096) * DIM;
      want = k < live ? k : live;
      CHECK_STATUS(fdb_search(db, q, k, h, &got_n), FDB_OK);
      CHECK(got_n == want);
      for (i = 0; i < got_n; i++) {
        CHECK(h[i].id < ID_RANGE && model[h[i].id].state == M_LIVE); /* I5 */
        if (h[i].id < ID_RANGE) CHECK(h[i].distance == l2(q, model[h[i].id].v));
      }
      CHECK_STATUS(fdb_search_exact(db, q, k, e, &got_n), FDB_OK);
      for (i = 0; i < ID_RANGE; i++)
        if (model[i].state == M_LIVE) { pairs[np].d = l2(q, model[i].v); pairs[np].id = (FdbId)i; np++; }
      qsort(pairs, np, sizeof *pairs, pair_cmp);
      CHECK(got_n == want);
      for (i = 0; i < got_n && i < np; i++) CHECK(e[i].id == pairs[i].id && e[i].distance == pairs[i].d);
      n_search++;
    } else if (kind < 95) { /* soft delete */
      FdbStatus s = fdb_delete(db, id, FDB_DEL_SOFT);
      if (model[id].state == M_LIVE) {
        CHECK_STATUS(s, FDB_OK);
        model[id].state = M_REVOKED;
        live--;
        revoked++;
        n_del++;
      } else {
        CHECK_STATUS(s, model[id].state == M_ABSENT ? FDB_ERR_NOT_FOUND : FDB_ERR_ALREADY_DELETED);
        n_del_bad++;
      }
    } else { /* bad input must be refused and change nothing */
      float bad[DIM];
      Hit h[4];
      size_t cnt;
      memcpy(bad, pool, sizeof bad);
      bad[tu_below(&r, DIM)] = (tu_below(&r, 2) == 0) ? (float)NAN : (float)INFINITY;
      CHECK_STATUS(fdb_insert(db, id, bad), FDB_ERR_NONFINITE); /* checked before the ID */
      CHECK_STATUS(fdb_search(db, bad, 4, h, &cnt), FDB_ERR_NONFINITE);
      CHECK_STATUS(fdb_insert(db, id, NULL), FDB_ERR_BAD_ARG);
      n_bad++;
    }
    {
      FdbStats st;
      CHECK_STATUS(fdb_stats(db, &st), FDB_OK);
      CHECK(st.live_count == live && st.revoked_count == revoked && st.zeroed_count == 0);
      CHECK(st.scored_zeroed == 0);
    }
    if (op % 250 == 0 || op == OPS - 1) {
      FdbStatus s = fdb_check_invariants(db, rep, sizeof rep);
      CHECK(s == FDB_OK);
      if (s != FDB_OK) fprintf(stderr, "after op %zu:\n%s", op, rep);
    }
  }
  printf("ops: %d (inserts %lu, duplicate inserts %lu, searches %lu, deletes %lu, "
         "refused deletes %lu, bad-input rounds %lu); final live %zu, revoked %zu\n",
         OPS, n_ins, n_dup, n_search, n_del, n_del_bad, n_bad, live, revoked);
  CHECK(n_ins > 1000 && n_search > 2000 && n_del > 500 && n_dup > 100 && n_del_bad > 100);
  oom_phase(db, pool);
  oom_growth(pool);
  CHECK_STATUS(fdb_check_invariants(db, rep, sizeof rep), FDB_OK);
  fdb_close(db);
  free(model);
  free(pairs);
  free(pool);
  return tu_finish("test_ops_fuzz");
}
