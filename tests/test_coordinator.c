/* test_coordinator.c - the release-delete coordinator, fdb_scrub_slot and
 * the folder steps around them (Friend A, stop A5).
 *
 * Done-when of the Part 2 Team Guide, stop A5: deletes in REBUILD and
 * REPAIR mode of a LIVE record, a soft-deleted record and the entry end
 * ZEROED, vs_slot_is_zero, invariants OK, scored_zeroed == 0 after
 * fdb_stats_reset and 50 searches; after saving, fdb-audit passes.
 * The engine handle does not remember a folder: fdb_delete is in memory,
 * fdb_delete_in_folder (what `fdb delete` calls) adds pending.bin, the new
 * generation, the scan and the log. Any failure returns an error, never
 * FDB_OK, and leaves either the old generation (record intact) or a
 * pending intent that blocks reopening until fdb_recover. */
#include "test_util.h"

#define FDB_AUDIT_NO_MAIN /* the independent scanner, compiled in (no exec in tests) */
#include "fdb_audit.c"
#include "fdb_alloc.h"
#include "fdb_internal.h"
#include "fdb_path.h"
#include "gen_clusters.h"
#include "durable.h"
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
  for (i = 0; i < 50; i++) { /* 50 searches (guide, stop A5) */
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
  FdbDeleteTrace t;
  /* REPAIR: the entry, a LIVE record, a soft-deleted record */
  CHECK_STATUS(fdb_delete(db, 1, FDB_DEL_REPAIR), FDB_OK);
  erased_ok(db, 1);
  CHECK_STATUS(fdb_delete(db, 50, FDB_DEL_REPAIR), FDB_OK);
  erased_ok(db, 50);
  CHECK_STATUS(fdb_delete(db, 60, FDB_DEL_SOFT), FDB_OK);
  CHECK_STATUS(fdb_delete(db, 60, FDB_DEL_REPAIR), FDB_OK);
  erased_ok(db, 60);
  /* REBUILD: the (new) entry, a LIVE record, a soft-deleted record */
  CHECK(db->entry == 1);
  CHECK_STATUS(fdb_delete(db, 2, FDB_DEL_REBUILD), FDB_OK);
  erased_ok(db, 2);
  CHECK_STATUS(fdb_delete(db, 51, FDB_DEL_REBUILD), FDB_OK);
  erased_ok(db, 51);
  CHECK_STATUS(fdb_delete(db, 70, FDB_DEL_SOFT), FDB_OK);
  CHECK_STATUS(fdb_delete(db, 70, FDB_DEL_REBUILD), FDB_OK);
  erased_ok(db, 70);
  REQUIRE(fdb_stats(db, &st) == FDB_OK);
  CHECK(st.live_count == N - 6 && st.revoked_count == 0 && st.zeroed_count == 6);
  t = fdb_last_delete(db);
  CHECK(t.ok && t.total_ms >= t.mutate_ms && !t.used_rebuild_fallback);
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
    CHECK(fdb_last_delete(c).ok == 0); /* the trace belongs to one handle */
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
  char dir[256], other[256];
  AuditReport rep;
  FdbFolderTrace t;
  uint32_t nev = 0;
  REQUIRE(snprintf(dir, sizeof dir, "%s/db", g_tmp) < (int)sizeof dir);
  CHECK_STATUS(fdb_save(db, dir), FDB_OK);
  CHECK(audit(dir, 42, &rep) == AUDIT_PASS && rep.authorized_duplicates == 1); /* 42 is LIVE: its own slot */
  /* soft delete + save: the ghost, the audit fails */
  CHECK_STATUS(fdb_delete(db, 42, FDB_DEL_SOFT), FDB_OK);
  CHECK_STATUS(fdb_save(db, dir), FDB_OK);
  CHECK(audit(dir, 42, &rep) == AUDIT_FAIL && (rep.kinds & AK_REVOKED) && (rep.kinds & AK_PATTERN));
  /* release delete of the soft-deleted record with its folder steps */
  CHECK_STATUS(fdb_delete_in_folder(db, dir, 42, FDB_DEL_REPAIR, &t), FDB_OK);
  CHECK(t.generation == 3 && persist_disk_generation(dir) == 3);
  CHECK(t.write_ms > 0.0 && t.scan_ms > 0.0 && t.mem.ok);
  CHECK(!persist_file_exists(dir, "pending.bin"));
  CHECK_STATUS(events_count(dir, &nev), FDB_OK);
  CHECK(nev == 1);
  CHECK(audit(dir, 42, &rep) == AUDIT_PASS);
  CHECK(rep.unauthorized_matches == 0 && rep.authorized_duplicates == 0 && rep.events_state == 1);
  /* the entry and a LIVE record with REBUILD */
  CHECK_STATUS(fdb_delete_in_folder(db, dir, 1, FDB_DEL_REBUILD, &t), FDB_OK);
  CHECK(audit(dir, 1, &rep) == AUDIT_PASS && rep.unauthorized_matches == 0 && rep.n_events == 2);
  CHECK_STATUS(fdb_delete_in_folder(db, dir, 7, FDB_DEL_REBUILD, &t), FDB_OK);
  CHECK(audit(dir, 7, &rep) == AUDIT_PASS && rep.unauthorized_matches == 0 && rep.n_events == 3);
  /* errors that need no intent write nothing */
  CHECK_STATUS(fdb_delete_in_folder(db, dir, 7, FDB_DEL_REPAIR, &t), FDB_ERR_ALREADY_DELETED);
  CHECK_STATUS(fdb_delete_in_folder(db, dir, 999999, FDB_DEL_REPAIR, &t), FDB_ERR_NOT_FOUND);
  CHECK_STATUS(fdb_delete_in_folder(db, dir, 8, FDB_DEL_SOFT, &t), FDB_ERR_BAD_ARG);
  CHECK(!persist_file_exists(dir, "pending.bin") && persist_disk_generation(dir) == 5);
  /* a handle that does not belong to the folder is refused */
  {
    Fdb *small = build(10);
    CHECK_STATUS(fdb_delete_in_folder(small, dir, 3, FDB_DEL_REPAIR, &t), FDB_ERR_BAD_ARG);
    CHECK(small->nodes[2].state == FDB_NODE_LIVE);
    fdb_close(small);
  }
  /* reopen: the same database */
  CHECK_STATUS(fdb_open(dir, &r), FDB_OK);
  REQUIRE(r != NULL);
  CHECK(fdb_graph_hash(r) == fdb_graph_hash(db));
  erased_ok(r, 42);
  erased_ok(r, 1);
  erased_ok(r, 7);
  /* the generation always comes from the folder: next one is 6 */
  CHECK_STATUS(fdb_delete_in_folder(r, dir, 8, FDB_DEL_REPAIR, &t), FDB_OK);
  CHECK(t.generation == 6);
  CHECK_STATUS(events_count(dir, &nev), FDB_OK);
  CHECK(nev == 4);
  fdb_close(r);
  fdb_close(db);
  /* a plain save after a logged delete: the log says "unlogged save", still PASS */
  CHECK_STATUS(fdb_open(dir, &r), FDB_OK);
  REQUIRE(r != NULL);
  CHECK_STATUS(fdb_insert(r, 5000, g_data), FDB_OK);
  CHECK_STATUS(fdb_save(r, dir), FDB_OK);
  CHECK(audit(dir, 8, &rep) == AUDIT_PASS && rep.events_state == 2);
  /* saving the same handle into a second, new folder starts at generation 1 */
  REQUIRE(snprintf(other, sizeof other, "%s/copy", g_tmp) < (int)sizeof other);
  CHECK_STATUS(fdb_save(r, other), FDB_OK);
  CHECK(persist_disk_generation(other) == 1);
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
  CHECK_STATUS(fdb_delete_in_folder(db, dir, 3, FDB_DEL_REPAIR, NULL), FDB_ERR_DIRTY_STATE);
  CHECK(db->nodes[2].state == FDB_NODE_LIVE && !vs_slot_is_zero(&db->vs, 2));
  CHECK_STATUS(fdb_save(db, dir), FDB_ERR_DIRTY_STATE);
  fdb_close(db);
}

/* Every allocation of a release delete in a folder fails in turn. The
 * result is FDB_OK only when nothing failed (or the repair failed and the
 * rebuild fallback finished the job). Otherwise: an error, and on disk
 * either the old generation with the record intact, or a pending intent
 * that blocks the folder until `fdb recover` completes the delete. */
static void test_failures(void) {
  unsigned long nth;
  int ok = 0, failed = 0, fallback = 0, recovered = 0;
  for (nth = 1; nth < 20000 && !ok; nth++) {
    Fdb *db = build(150), *r = NULL;
    char dir[256], msg[256];
    FdbStatus s;
    AuditReport rep;
    FdbFolderTrace t;
    REQUIRE(snprintf(dir, sizeof dir, "%s/f%lu", g_tmp, nth) < (int)sizeof dir);
    REQUIRE(fdb_save(db, dir) == FDB_OK);
    fdb_alloc_fail_nth(nth);
    s = fdb_delete_in_folder(db, dir, 20, FDB_DEL_REPAIR, &t);
    fdb_alloc_fail_nth(0);
    if (s == FDB_OK) {
      CHECK(audit(dir, 20, &rep) == AUDIT_PASS);
      if (t.mem.used_rebuild_fallback) fallback = 1;
      else ok = 1;
    } else {
      failed = 1;
      CHECK(s == FDB_ERR_OOM || s == FDB_ERR_IO || s == FDB_ERR_INVARIANT);
      if (persist_file_exists(dir, "pending.bin")) {
        CHECK_STATUS(fdb_save(db, dir), FDB_ERR_DIRTY_STATE);
        CHECK_STATUS(fdb_delete_in_folder(db, dir, 21, FDB_DEL_REPAIR, NULL), FDB_ERR_DIRTY_STATE);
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
      }
    }
    tu_rmtree(dir);
    fdb_close(db);
  }
  /* (no allocation happens before the intent is written, so out-of-memory
   * always ends "recovered"; the untouched path is tested below with a
   * real write failure) */
  CHECK(ok && failed && recovered && fallback);
  printf("failure injection: %lu allocation points, rebuild fallback seen: %s\n", nth - 1, fallback ? "yes" : "no");
}

/* The intent cannot be written (a folder squats on pending.bin.tmp): the
 * delete fails before anything changes; the record is still there, in
 * memory and on disk. */
static void test_intent_write_fails(void) {
  Fdb *db = build(100), *r = NULL;
  char dir[256], sub[256];
  uint32_t node;
  REQUIRE(snprintf(dir, sizeof dir, "%s/nointent", g_tmp) < (int)sizeof dir);
  CHECK_STATUS(fdb_save(db, dir), FDB_OK);
  tu_mkdir_in(dir, "pending.bin.tmp", sub);
  CHECK(fdb_delete_in_folder(db, dir, 3, FDB_DEL_REPAIR, NULL) != FDB_OK);
  CHECK(db->nodes[2].state == FDB_NODE_LIVE && !vs_slot_is_zero(&db->vs, 2));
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
  g_qs = gen_clusters(4242, 1, 50, DIM, 8, 4.0f);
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
