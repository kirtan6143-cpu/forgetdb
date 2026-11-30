/* test_coordinator.c - the release-mode delete coordinator and
 * fdb_scrub_slot (Friend A, task A6 / stop A5).
 *
 * fdb_delete(.., FDB_DEL_REPAIR) and (.., FDB_DEL_REBUILD) turn a LIVE and
 * a REVOKED record into ZEROED, with scored_zeroed == 0, invariants OK,
 * and, for a saved database, a new generation on disk that fdb-audit's
 * scanner passes (with a pattern scan for the deleted vector). Any
 * failure returns an error, never FDB_OK, and leaves either the old
 * generation or a pending intent that blocks reopening. */
#include "test_util.h"

#include "audit_scan.c" /* the independent scanner, compiled in (no exec in tests) */
#include "fdb_alloc.h"
#include "fdb_internal.h"
#include "fdb_path.h"
#include "gen_clusters.h"
#include "persist.h"
#include "recovery.h"

#define N 400
#define DIM 8
#define K 10

static char g_tmp[256];
static float *g_data, *g_qs;

static Fdb *build(size_t n) {
  FdbOptions o = tu_opts(DIM);
  Fdb *db = NULL;
  size_t i;
  REQUIRE(fdb_create(&o, &db) == FDB_OK);
  for (i = 0; i < n; i++) REQUIRE(fdb_insert(db, (FdbId)(i + 1), g_data + i * DIM) == FDB_OK);
  return db;
}

static void fixture_of(FdbId id, unsigned char *out) { /* the raw LE bytes of a record's original vector */
  size_t j;
  for (j = 0; j < DIM; j++) {
    float v = g_data[(id - 1) * DIM + j];
    uint32_t u;
    memcpy(&u, &v, 4);
    out[4 * j] = (unsigned char)u; out[4 * j + 1] = (unsigned char)(u >> 8);
    out[4 * j + 2] = (unsigned char)(u >> 16); out[4 * j + 3] = (unsigned char)(u >> 24);
  }
}

static int audit(const char *dir, FdbId target, AuditReport *rep) {
  AuditOptions o;
  unsigned char fx[DIM * 4];
  memset(&o, 0, sizeof o);
  fixture_of(target, fx);
  o.fixture = fx;
  o.fixture_len = sizeof fx;
  o.chunk = 61; /* small, odd chunks: matches cross chunk boundaries */
  return audit_scan(dir, &o, rep);
}

static void erased_ok(Fdb *db, FdbId id) {
  uint32_t node;
  FdbStats st;
  size_t i, j;
  REQUIRE(fdbi_find(db, id, &node) == FDB_OK);
  CHECK(db->nodes[node].state == FDB_NODE_ZEROED);
  CHECK(vs_slot_is_zero(&db->vs, node));
  CHECK(db->nodes[node].out.len == 0 && db->nodes[node].in.len == 0);
  CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
  fdb_stats_reset(db);
  for (i = 0; i < 60; i++) {
    Hit h[K];
    size_t n;
    REQUIRE(fdb_search(db, g_qs + i * DIM, K, h, &n) == FDB_OK);
    for (j = 0; j < n; j++) CHECK(h[j].id != id);
  }
  {
    Hit h[K];
    size_t n;
    REQUIRE(fdb_search(db, g_data + (id - 1) * DIM, K, h, &n) == FDB_OK); /* a query right on it */
    for (j = 0; j < n; j++) CHECK(h[j].id != id);
  }
  REQUIRE(fdb_stats(db, &st) == FDB_OK);
  CHECK(st.scored_zeroed == 0);
  CHECK_STATUS(fdb_delete(db, id, FDB_DEL_REPAIR), FDB_ERR_ALREADY_DELETED);
  CHECK_STATUS(fdb_delete(db, id, FDB_DEL_SOFT), FDB_ERR_ALREADY_DELETED);
}

static void test_in_memory(void) {
  Fdb *db = build(N);
  FdbStats st;
  /* LIVE -> ZEROED and REVOKED -> ZEROED, both modes */
  CHECK_STATUS(fdb_delete(db, 1, FDB_DEL_REPAIR), FDB_OK); /* the entry point */
  erased_ok(db, 1);
  CHECK_STATUS(fdb_delete(db, 50, FDB_DEL_REBUILD), FDB_OK);
  erased_ok(db, 50);
  CHECK_STATUS(fdb_delete(db, 60, FDB_DEL_SOFT), FDB_OK);
  CHECK_STATUS(fdb_delete(db, 60, FDB_DEL_REPAIR), FDB_OK);
  erased_ok(db, 60);
  CHECK_STATUS(fdb_delete(db, 70, FDB_DEL_SOFT), FDB_OK);
  CHECK_STATUS(fdb_delete(db, 70, FDB_DEL_REBUILD), FDB_OK);
  erased_ok(db, 70);
  REQUIRE(fdb_stats(db, &st) == FDB_OK);
  CHECK(st.live_count == N - 4 && st.revoked_count == 0 && st.zeroed_count == 4);
  CHECK(db->last_delete.total_ms >= db->last_delete.mutate_ms && db->last_delete.write_ms == 0.0);
  CHECK_STATUS(fdb_delete(db, 999999, FDB_DEL_REPAIR), FDB_ERR_NOT_FOUND);
  CHECK_STATUS(fdb_delete(db, 5, (FdbDeleteMode)7), FDB_ERR_BAD_ARG);
  /* a REBUILD delete gives the canonical graph: equal to never inserting */
  {
    Fdb *c = NULL;
    FdbOptions o = tu_opts(DIM);
    uint32_t u;
    CHECK_STATUS(fdb_delete(db, 80, FDB_DEL_REBUILD), FDB_OK);
    REQUIRE(fdb_create(&o, &c) == FDB_OK);
    for (u = 0; u < db->n_nodes; u++)
      if (db->nodes[u].state == FDB_NODE_LIVE) REQUIRE(fdb_insert(c, db->nodes[u].id, g_data + (db->nodes[u].id - 1) * DIM) == FDB_OK);
    CHECK(fdb_graph_hash(db) == fdb_graph_hash(c));
    fdb_close(c);
  }
  fdb_close(db);
  /* scrub refuses a node that still has edges, an erased node, a bad slot */
  db = build(20);
  CHECK_STATUS(fdb_scrub_slot(db, 3), FDB_ERR_INVARIANT);
  CHECK(!vs_slot_is_zero(&db->vs, 3));
  CHECK_STATUS(fdb_scrub_slot(db, 20), FDB_ERR_BAD_ARG);
  CHECK_STATUS(fdb_scrub_slot(NULL, 0), FDB_ERR_BAD_ARG);
  CHECK_STATUS(fdbi_clear_edges(db, 3), FDB_OK);
  CHECK_STATUS(fdb_scrub_slot(db, 3), FDB_OK);
  CHECK(vs_slot_is_zero(&db->vs, 3) && db->nodes[3].state == FDB_NODE_ZEROED);
  CHECK_STATUS(fdb_scrub_slot(db, 3), FDB_ERR_ALREADY_DELETED);
  fdb_close(db);
}

static void test_on_disk(void) {
  Fdb *db = build(N), *r = NULL;
  char dir[256];
  AuditReport rep;
  uint32_t nev = 0, node;
  REQUIRE(snprintf(dir, sizeof dir, "%s/db", g_tmp) < (int)sizeof dir);
  CHECK_STATUS(fdb_save(db, dir), FDB_OK);
  CHECK(audit(dir, 42, &rep) == AUDIT_PASS && rep.authorized_duplicates == 1); /* 42 is LIVE: its own slot */
  /* soft delete + save: the ghost, the audit fails */
  CHECK_STATUS(fdb_delete(db, 42, FDB_DEL_SOFT), FDB_OK);
  CHECK_STATUS(fdb_save(db, dir), FDB_OK);
  CHECK(audit(dir, 42, &rep) == AUDIT_FAIL && (rep.kinds & AK_REVOKED) && (rep.kinds & AK_PATTERN));
  /* release delete of the soft-deleted record: written, scanned, logged */
  CHECK_STATUS(fdb_delete(db, 42, FDB_DEL_REPAIR), FDB_OK);
  CHECK(db->generation == 3);
  CHECK(db->last_delete.write_ms > 0.0 && db->last_delete.scan_ms > 0.0);
  CHECK(!persist_file_exists(dir, "pending.bin"));
  CHECK_STATUS(events_count(dir, &nev), FDB_OK);
  CHECK(nev == 1);
  CHECK(audit(dir, 42, &rep) == AUDIT_PASS);
  CHECK(rep.unauthorized_matches == 0 && rep.authorized_duplicates == 0 && rep.events_state == 1);
  /* and a LIVE record with the other mode */
  CHECK_STATUS(fdb_delete(db, 7, FDB_DEL_REBUILD), FDB_OK);
  CHECK(audit(dir, 7, &rep) == AUDIT_PASS && rep.unauthorized_matches == 0 && rep.n_events == 2);
  /* reopen: the same database */
  CHECK_STATUS(fdb_open(dir, &r), FDB_OK);
  REQUIRE(r != NULL);
  CHECK(fdb_graph_hash(r) == fdb_graph_hash(db) && r->generation == db->generation);
  erased_ok(r, 42);
  erased_ok(r, 7);
  /* the reopened handle continues the generations and the log */
  CHECK_STATUS(fdb_delete(r, 8, FDB_DEL_REPAIR), FDB_OK);
  CHECK(r->generation == 5);
  CHECK_STATUS(events_count(dir, &nev), FDB_OK);
  CHECK(nev == 3);
  /* the old handle is now behind: its delete writes generation 6, not 5 */
  CHECK_STATUS(fdb_delete(db, 9, FDB_DEL_REPAIR), FDB_OK);
  CHECK(db->generation == 6);
  REQUIRE(fdbi_find(r, 8, &node) == FDB_OK);
  fdb_close(r);
  fdb_close(db);
  /* a plain save after a logged delete: the log says "unlogged save", still PASS */
  CHECK_STATUS(fdb_open(dir, &r), FDB_OK);
  REQUIRE(r != NULL);
  CHECK_STATUS(fdb_insert(r, 5000, g_data), FDB_OK);
  CHECK_STATUS(fdb_save(r, dir), FDB_OK);
  CHECK(audit(dir, 9, &rep) == AUDIT_PASS && rep.events_state == 2);
  fdb_close(r);
}

/* A pending.bin left by somebody else blocks a release delete, unchanged. */
static void test_stale_pending(void) {
  Fdb *db = build(100);
  char dir[256], p[512];
  REQUIRE(snprintf(dir, sizeof dir, "%s/stale", g_tmp) < (int)sizeof dir);
  CHECK_STATUS(fdb_save(db, dir), FDB_OK);
  REQUIRE(snprintf(p, sizeof p, "%s/pending.bin", dir) < (int)sizeof p);
  tu_write_file(p, "?", 1);
  CHECK_STATUS(fdb_delete(db, 3, FDB_DEL_REPAIR), FDB_ERR_DIRTY_STATE);
  CHECK(db->nodes[2].state == FDB_NODE_LIVE && !db->blocked);
  fdb_close(db);
}

/* Every allocation of a release delete on a saved database fails in turn.
 * The result is FDB_OK only when nothing failed (or the repair failed and
 * the rebuild fallback finished the job). Otherwise: an error, a blocked
 * handle, and on disk either the old generation with the record still
 * there, or a pending intent that `fdb recover` completes. */
static void test_failures(void) {
  unsigned long nth;
  int ok = 0, failed = 0, fallback = 0, recovered = 0, untouched = 0, i;
  for (nth = 1; nth < 20000 && !ok; nth++) {
    Fdb *db = build(150), *r = NULL;
    char dir[256], msg[256];
    FdbStatus s;
    AuditReport rep;
    REQUIRE(snprintf(dir, sizeof dir, "%s/f%lu", g_tmp, nth) < (int)sizeof dir);
    REQUIRE(fdb_save(db, dir) == FDB_OK);
    fdb_alloc_fail_nth(nth);
    s = fdb_delete(db, 20, FDB_DEL_REPAIR);
    fdb_alloc_fail_nth(0);
    if (s == FDB_OK) {
      if (db->last_delete.used_rebuild_fallback) {
        fallback = 1;
        CHECK(audit(dir, 20, &rep) == AUDIT_PASS);
        tu_rmtree(dir);
        fdb_close(db);
        continue;
      }
      ok = 1;
      CHECK(audit(dir, 20, &rep) == AUDIT_PASS);
    } else {
      failed = 1;
      CHECK(s == FDB_ERR_OOM || s == FDB_ERR_IO || s == FDB_ERR_INVARIANT);
      if (persist_file_exists(dir, "pending.bin")) {
        CHECK(db->blocked);
        CHECK_STATUS(fdb_save(db, dir), FDB_ERR_DIRTY_STATE);
        CHECK_STATUS(fdb_delete(db, 21, FDB_DEL_REPAIR), FDB_ERR_DIRTY_STATE);
        CHECK_STATUS(fdb_open(dir, &r), FDB_ERR_DIRTY_STATE);
        CHECK(r == NULL);
        CHECK_STATUS(fdb_recover(dir, msg, sizeof msg), FDB_OK);
        CHECK(audit(dir, 20, &rep) == AUDIT_PASS);
        recovered = 1;
      } else {
        /* nothing reached the folder: the record is still there, intact */
        CHECK_STATUS(fdb_open(dir, &r), FDB_OK);
        if (r) {
          uint32_t node;
          REQUIRE(fdbi_find(r, 20, &node) == FDB_OK);
          CHECK(r->nodes[node].state == FDB_NODE_LIVE);
          fdb_close(r);
        }
        untouched = 1;
      }
    }
    tu_rmtree(dir);
    fdb_close(db);
  }
  /* no allocation happens before the intent is written, so out-of-memory
   * always ends in "recovered"; the untouched path is tested below with a
   * real write failure */
  CHECK(ok && failed && recovered);
  (void)untouched;
  printf("failure injection: %lu allocation points, rebuild fallback seen: %s\n", nth - 1, fallback ? "yes" : "no");
  CHECK(fallback);
  (void)i;
}

/* The intent cannot be written (a folder squats on pending.bin.tmp): the
 * delete fails before anything changes; the handle is not blocked and the
 * record is still there, in memory and on disk. */
static void test_intent_write_fails(void) {
  Fdb *db = build(100), *r = NULL;
  char dir[256], sub[256];
  uint32_t node;
  REQUIRE(snprintf(dir, sizeof dir, "%s/nointent", g_tmp) < (int)sizeof dir);
  CHECK_STATUS(fdb_save(db, dir), FDB_OK);
  tu_mkdir_in(dir, "pending.bin.tmp", sub);
  CHECK(fdb_delete(db, 3, FDB_DEL_REPAIR) != FDB_OK);
  CHECK(!db->blocked && db->nodes[2].state == FDB_NODE_LIVE && !vs_slot_is_zero(&db->vs, 2));
  CHECK(!persist_file_exists(dir, "pending.bin"));
  CHECK_STATUS(fdb_open(dir, &r), FDB_OK);
  if (r) {
    REQUIRE(fdbi_find(r, 3, &node) == FDB_OK);
    CHECK(r->nodes[node].state == FDB_NODE_LIVE);
    fdb_close(r);
  }
  fdb_close(db);
  tu_rmtree(dir); /* the planted folder is two levels down: remove it here */
}

int main(void) {
  g_data = gen_clusters(4242, 0, N, DIM, 8, 4.0f);
  g_qs = gen_clusters(4242, 1, 60, DIM, 8, 4.0f);
  REQUIRE(g_data && g_qs);
  tu_mkdtemp("coord", g_tmp);
  test_in_memory();
  test_on_disk();
  test_stale_pending();
  test_failures();
  test_intent_write_fails();
  tu_rmtree(g_tmp);
  free(g_data);
  free(g_qs);
  return tu_finish("test_coordinator");
}
