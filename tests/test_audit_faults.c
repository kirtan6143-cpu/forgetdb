/* test_audit_faults.c - planted faults must be detected (Friend A, A7/A8;
 * check V12).
 *
 * Every fault from ARCHITECTURE task A7 is planted in a freshly deleted,
 * otherwise clean database folder, and the test names the checker(s) that
 * catch it: the independent scanner (fdb-audit's audit_scan, compiled in
 * here because tests may not start programs) and/or the engine's own
 * reader (fdb_open, which ends with fdb_check_invariants). Interrupted
 * deletes are completed by fdb_recover, or refused with a precise message.
 * The deletion log stands in for "altered receipt" (receipts are the A9
 * stretch goal). */
#include "test_util.h"

#define FDB_AUDIT_NO_MAIN /* the independent scanner (tools/fdb_audit.c), compiled in */
#include "fdb_audit.c"
#include "fdb_internal.h"
#include "fdb_path.h"
#include "gen_clusters.h"
#include "durable.h"
#include "persist.h"
#include "recovery.h"

#define N 200
#define DIM 8
#define TARGET 77 /* the record that is deleted (slot 76) */

static char g_tmp[256];
static float *g_data;
static int g_n = 0;

/* ---------- small file helpers ---------- */
static uint64_t fnv(const unsigned char *p, size_t n) {
  uint64_t h = 1469598103934665603ULL;
  size_t i;
  for (i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; }
  return h;
}
static void put64(unsigned char *p, uint64_t v) { int i; for (i = 0; i < 8; i++) p[i] = (unsigned char)(v >> (8 * i)); }
static void put32(unsigned char *p, uint32_t v) { int i; for (i = 0; i < 4; i++) p[i] = (unsigned char)(v >> (8 * i)); }
static uint32_t get32(const unsigned char *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static void fix(unsigned char *b, size_t n) { put64(b + n - 8, fnv(b, n - 8)); }
static void pathof(char *out, const char *dir, const char *name) { REQUIRE(snprintf(out, 512, "%s/%s", dir, name) < 512); }
static unsigned char *rd(const char *dir, const char *name, size_t *n) {
  char p[512];
  unsigned char *b;
  pathof(p, dir, name);
  b = tu_read_file(p, n);
  REQUIRE(b != NULL);
  return b;
}
static void wr(const char *dir, const char *name, const void *b, size_t n) {
  char p[512];
  pathof(p, dir, name);
  tu_write_file(p, b, n);
}
static void target_bytes(FdbId id, unsigned char *out) {
  size_t j;
  for (j = 0; j < DIM; j++) {
    uint32_t u;
    memcpy(&u, &g_data[(id - 1) * DIM + j], 4);
    put32(out + 4 * j, u);
  }
}

/* ---------- folders ---------- */
static Fdb *build(void) {
  FdbOptions o = tu_opts(DIM);
  Fdb *db = NULL;
  size_t i;
  REQUIRE(fdb_create(&o, &db) == FDB_OK);
  for (i = 0; i < N; i++) REQUIRE(fdb_insert(db, (FdbId)(i + 1), g_data + i * DIM) == FDB_OK);
  return db;
}
/* new folder holding the database BEFORE the delete (target LIVE), gen 1 */
static void make_before(char *dir) {
  Fdb *db = build();
  REQUIRE(snprintf(dir, 256, "%s/b%d", g_tmp, g_n++) < 256);
  REQUIRE(fdb_save(db, dir) == FDB_OK);
  fdb_close(db);
}
/* new folder holding the database AFTER a clean release delete, gen 2 */
static void make_after(char *dir) {
  Fdb *db = build();
  REQUIRE(snprintf(dir, 256, "%s/a%d", g_tmp, g_n++) < 256);
  REQUIRE(fdb_save(db, dir) == FDB_OK);
  REQUIRE(fdb_delete_in_folder(db, dir, TARGET, FDB_DEL_REPAIR, NULL) == FDB_OK);
  fdb_close(db);
}

static int scan(const char *dir, size_t chunk, AuditReport *rep) {
  AuditOptions o;
  unsigned char fx[DIM * 4];
  memset(&o, 0, sizeof o);
  target_bytes(TARGET, fx);
  o.fixture = fx;
  o.fixture_len = sizeof fx;
  o.chunk = chunk;
  return audit_scan(dir, &o, rep);
}

static const char *open_status(const char *dir) {
  Fdb *db = NULL;
  FdbStatus s = fdb_open(dir, &db);
  if (db) fdb_close(db);
  return fdb_status_name(s);
}

/* expect: audit FAIL with all `kinds`; engine open returns `open_want` */
static void expect(const char *fault, const char *dir, unsigned kinds, FdbStatus open_want) {
  AuditReport rep;
  Fdb *db = NULL;
  FdbStatus s;
  int r = scan(dir, 0, &rep);
  CHECK(r == AUDIT_FAIL);
  CHECK((rep.kinds & kinds) == kinds);
  s = fdb_open(dir, &db);
  CHECK(s == open_want);
  if (db) fdb_close(db);
  printf("fault %-34s caught by: fdb-audit [kinds 0x%03x: %s]%s%s\n", fault, rep.kinds, rep.first_finding,
         s != FDB_OK ? " and fdb_open -> " : "", s != FDB_OK ? fdb_status_name(s) : "");
  if ((rep.kinds & kinds) != kinds || r != AUDIT_FAIL || s != open_want)
    fprintf(stderr, "  FAIL fault %s: audit %d kinds 0x%x (want 0x%x), open %s (want %s)\n", fault, r, rep.kinds, kinds,
            fdb_status_name(s), fdb_status_name(open_want));
}

static void test_clean_baseline(void) {
  char dir[256];
  AuditReport rep;
  make_after(dir);
  CHECK(scan(dir, 0, &rep) == AUDIT_PASS);
  CHECK(rep.findings == 0 && rep.unauthorized_matches == 0 && rep.zeroed == 1 && rep.events_state == 1);
  CHECK(strcmp(open_status(dir), "FDB_OK") == 0);
  printf("baseline: clean folder after a release delete: audit PASS, %lu bytes pattern-scanned\n", rep.bytes_scanned);
}

static void test_ghost(void) {
  char dir[256];
  Fdb *db;
  make_before(dir);
  REQUIRE(fdb_open(dir, &db) == FDB_OK);
  REQUIRE(fdb_delete(db, TARGET, FDB_DEL_SOFT) == FDB_OK && fdb_save(db, dir) == FDB_OK);
  fdb_close(db);
  expect("soft-delete ghost", dir, AK_REVOKED | AK_PATTERN, FDB_OK);
}

static void test_forgotten_slot(void) {
  char dir[256];
  size_t n;
  unsigned char *b;
  make_after(dir);
  b = rd(dir, "vectors.bin", &n);
  target_bytes(TARGET, b + 32 + (size_t)(TARGET - 1) * DIM * 4); /* the scrub "forgot" the file slot */
  fix(b, n);
  wr(dir, "vectors.bin", b, n);
  free(b);
  expect("forgotten slot", dir, AK_ZEROED_RESIDUE | AK_PATTERN, FDB_ERR_BAD_FORMAT);
}

static void test_tmp_duplicate(void) {
  char dir[256];
  unsigned char fx[DIM * 4];
  make_after(dir);
  target_bytes(TARGET, fx);
  wr(dir, "vectors.bin.tmp", fx, sizeof fx);
  expect("duplicate in a temporary file", dir, AK_TMP | AK_PATTERN, FDB_OK);
}

static void test_stale_edge(void) {
  char dir[256];
  size_t n;
  unsigned char *b;
  make_after(dir);
  b = rd(dir, "edges.bin", &n);
  REQUIRE(get32(b + 32) >= 1);
  put32(b + 36, TARGET - 1); /* node 0's first edge now points at the erased record */
  fix(b, n);
  wr(dir, "edges.bin", b, n);
  free(b);
  expect("stale edge to an erased record", dir, AK_GRAPH, FDB_ERR_BAD_FORMAT);
}

static void test_tail(void) {
  char dir[256];
  size_t n;
  unsigned char *b;
  make_after(dir);
  b = rd(dir, "vectors.bin", &n);
  b = (unsigned char *)realloc(b, n + 4);
  REQUIRE(b != NULL);
  memset(b + n, 0xAB, 4);
  wr(dir, "vectors.bin", b, n + 4);
  free(b);
  expect("nonzero tail", dir, AK_STRUCT, FDB_ERR_BAD_FORMAT);
}

static void test_truncated_header(void) {
  char dir[256];
  size_t n;
  unsigned char *b;
  make_after(dir);
  b = rd(dir, "meta.bin", &n);
  wr(dir, "meta.bin", b, 10);
  free(b);
  expect("truncated header", dir, AK_STRUCT, FDB_ERR_BAD_FORMAT);
}

static void test_unexpected(void) {
  char dir[256], sub[256];
  unsigned char fx[DIM * 4];
  make_after(dir);
  target_bytes(TARGET, fx);
  wr(dir, "copy.bin", fx, sizeof fx);
  expect("unexpected file with a copy", dir, AK_SCOPE | AK_PATTERN, FDB_OK);
  make_after(dir);
  wr(dir, "README", "x", 1);
  expect("unexpected file (not openable)", dir, AK_SCOPE, FDB_OK);
  make_after(dir);
  tu_mkdir_in(dir, "sub", sub);
  expect("unexpected sub-folder", dir, AK_SCOPE, FDB_OK);
  tu_rmtree(dir); /* two levels deep: remove it here */
}

static void test_log_tamper(void) {
  char dir[256];
  size_t n;
  unsigned char *b;
  Fdb *db;
  /* a digest in the last event no longer matches the files */
  make_after(dir);
  b = rd(dir, "events.bin", &n);
  b[32 + 60] ^= 1;
  fix(b, n);
  wr(dir, "events.bin", b, n);
  free(b);
  expect("altered log (digest)", dir, AK_EVENTS, FDB_OK);
  /* two events swapped */
  make_after(dir);
  REQUIRE(fdb_open(dir, &db) == FDB_OK);
  REQUIRE(fdb_delete_in_folder(db, dir, 5, FDB_DEL_REPAIR, NULL) == FDB_OK);
  fdb_close(db);
  b = rd(dir, "events.bin", &n);
  REQUIRE(get32(b + 24) == 2);
  {
    unsigned char t[92];
    memcpy(t, b + 32, 92);
    memcpy(b + 32, b + 32 + 92, 92);
    memcpy(b + 32 + 92, t, 92);
  }
  fix(b, n);
  wr(dir, "events.bin", b, n);
  free(b);
  expect("reordered log", dir, AK_EVENTS, FDB_OK);
  /* truncated */
  make_after(dir);
  b = rd(dir, "events.bin", &n);
  wr(dir, "events.bin", b, n - 5);
  free(b);
  expect("truncated log", dir, AK_STRUCT, FDB_OK);
}

/* an interrupted delete: pending.bin is there; recovery must finish it */
static void recover_ok(const char *fault, const char *dir, unsigned kinds) {
  char msg[512];
  AuditReport rep;
  Fdb *db = NULL;
  uint32_t node;
  expect(fault, dir, AK_PENDING | kinds, FDB_ERR_DIRTY_STATE);
  CHECK_STATUS(fdb_recover(dir, msg, sizeof msg), FDB_OK);
  printf("      %s\n", msg);
  CHECK(strstr(msg, "recovered") != NULL);
  CHECK(scan(dir, 0, &rep) == AUDIT_PASS && rep.unauthorized_matches == 0);
  CHECK_STATUS(fdb_open(dir, &db), FDB_OK);
  if (db) {
    REQUIRE(fdbi_find(db, TARGET, &node) == FDB_OK);
    CHECK(db->nodes[node].state == FDB_NODE_ZEROED);
    CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
    fdb_close(db);
  }
  CHECK_STATUS(fdb_recover(dir, msg, sizeof msg), FDB_OK); /* again: nothing to do */
  CHECK(strstr(msg, "nothing to recover") != NULL);
}

static void plant_intent(const char *dir, FdbId id, uint32_t slot) {
  PendingIntent p;
  p.target_id = id;
  p.target_slot = slot;
  p.mode = FDB_DEL_REPAIR;
  p.base_generation = 1;
  p.new_generation = 2;
  REQUIRE(pending_write(dir, &p) == FDB_OK);
}

static void copy_file(const char *from, const char *to, const char *name) {
  size_t n;
  unsigned char *b = rd(from, name, &n);
  wr(to, name, b, n);
  free(b);
}

static void test_interrupted(void) {
  char before[256], after[256];
  /* crashed right after the intent was written: nothing else changed */
  make_before(before);
  plant_intent(before, TARGET, TARGET - 1);
  recover_ok("interrupted delete (before mutate)", before, 0); /* target still LIVE: only the intent is a finding */
  /* crashed between renames: new vectors.bin, old everything else */
  make_before(before);
  make_after(after);
  copy_file(after, before, "vectors.bin");
  plant_intent(before, TARGET, TARGET - 1);
  recover_ok("interrupted delete (mixed generations)", before, AK_STRUCT);
  /* the other mix: new nodes.bin says ZEROED, old vectors.bin still has bytes */
  make_before(before);
  make_after(after);
  copy_file(after, before, "nodes.bin");
  plant_intent(before, TARGET, TARGET - 1);
  recover_ok("interrupted delete (bytes still on disk)", before, AK_ZEROED_RESIDUE | AK_PATTERN);
}

static void refused(const char *what, const char *dir, const char *needle) {
  char msg[512];
  Fdb *db = NULL;
  FdbStatus s = fdb_recover(dir, msg, sizeof msg);
  CHECK(s != FDB_OK);
  CHECK(strstr(msg, needle) != NULL);
  CHECK(persist_file_exists(dir, "pending.bin")); /* still blocked */
  CHECK_STATUS(fdb_open(dir, &db), FDB_ERR_DIRTY_STATE);
  CHECK(db == NULL);
  printf("recovery refuses %-28s -> %s: %s\n", what, fdb_status_name(s), msg);
}

static void test_recovery_refusals(void) {
  char dir[256];
  size_t n;
  unsigned char *b;
  make_before(dir);
  wr(dir, "pending.bin", "x", 1);
  refused("a damaged intent", dir, "pending.bin is damaged");
  make_before(dir);
  plant_intent(dir, 123456, TARGET - 1);
  refused("an intent naming another id", dir, "names id");
  make_before(dir);
  plant_intent(dir, TARGET, TARGET - 1);
  b = rd(dir, "nodes.bin", &n);
  b[40] ^= 1;
  wr(dir, "nodes.bin", b, n);
  free(b);
  refused("with a corrupt nodes.bin", dir, "nodes.bin");
}

/* The pattern is found exactly once whatever the chunk size, including
 * chunks smaller than the pattern and sizes that split it anywhere. */
static void test_chunk_boundaries(void) {
  char dir[256];
  Fdb *db;
  size_t chunk;
  int all_one = 1;
  make_before(dir);
  REQUIRE(fdb_open(dir, &db) == FDB_OK);
  REQUIRE(fdb_delete(db, TARGET, FDB_DEL_SOFT) == FDB_OK && fdb_save(db, dir) == FDB_OK);
  fdb_close(db);
  for (chunk = 1; chunk <= 3 * DIM * 4 + 7; chunk++) {
    AuditReport rep;
    (void)scan(dir, chunk, &rep);
    if (rep.unauthorized_matches != 1) {
      all_one = 0;
      fprintf(stderr, "  chunk %zu: %lu matches\n", chunk, rep.unauthorized_matches);
    }
  }
  CHECK(all_one);
  printf("pattern scan: exactly one match for every chunk size 1..%d\n", 3 * DIM * 4 + 7);
}

/* Another record with an identical vector is NOT a residue. */
static void test_live_duplicate(void) {
  char dir[256];
  Fdb *db = build();
  AuditReport rep;
  REQUIRE(fdb_insert(db, 9999, g_data + (TARGET - 1) * DIM) == FDB_OK);
  REQUIRE(snprintf(dir, sizeof dir, "%s/dup", g_tmp) < (int)sizeof dir);
  REQUIRE(fdb_save(db, dir) == FDB_OK);
  REQUIRE(fdb_delete_in_folder(db, dir, TARGET, FDB_DEL_REBUILD, NULL) == FDB_OK);
  CHECK(scan(dir, 0, &rep) == AUDIT_PASS);
  CHECK(rep.authorized_duplicates == 1 && rep.unauthorized_matches == 0);
  {
    Hit h[1];
    size_t n;
    CHECK_STATUS(fdb_search(db, g_data + (TARGET - 1) * DIM, 1, h, &n), FDB_OK);
    CHECK(n == 1 && h[0].id == 9999); /* the other record is still found */
  }
  fdb_close(db);
  printf("identical live vector: listed as an authorised duplicate, audit PASS\n");
}

static void test_incomplete(void) {
  char dir[256];
  AuditReport rep;
  AuditOptions o;
  unsigned char zeros[DIM * 4], shorter[5] = {1, 2, 3, 4, 5};
  memset(&o, 0, sizeof o);
  tu_mkdir_in(g_tmp, "plain", dir); /* not a database folder */
  CHECK(audit_scan(dir, &o, &rep) == AUDIT_INCOMPLETE);
  make_after(dir);
  memset(zeros, 0, sizeof zeros);
  o.fixture = zeros;
  o.fixture_len = sizeof zeros;
  CHECK(audit_scan(dir, &o, &rep) == AUDIT_INCOMPLETE); /* would match every erased slot */
  o.fixture = shorter;
  o.fixture_len = sizeof shorter;
  CHECK(audit_scan(dir, &o, &rep) == AUDIT_INCOMPLETE); /* not one record long */
}

int main(void) {
  g_data = gen_clusters(777, 0, N, DIM, 6, 3.0f);
  REQUIRE(g_data != NULL);
  tu_mkdtemp("faults", g_tmp);
  test_clean_baseline();
  test_ghost();
  test_forgotten_slot();
  test_tmp_duplicate();
  test_stale_edge();
  test_tail();
  test_truncated_header();
  test_unexpected();
  test_log_tamper();
  test_interrupted();
  test_recovery_refusals();
  test_chunk_boundaries();
  test_live_duplicate();
  test_incomplete();
  tu_rmtree(g_tmp);
  free(g_data);
  return tu_finish("test_audit_faults");
}
