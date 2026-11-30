/* test_persist.c - fdb_save / fdb_open (Friend A, task A3; check V11).
 *
 * Save and reopen gives the same database (graph hash, search results,
 * node states, tombstones, counters); every kind of damaged file is refused
 * with FDB_ERR_BAD_FORMAT and *out == NULL; a pending intent blocks open
 * and save; out-of-memory leaves nothing half-done. Byte layout:
 * docs/FORMAT.md. */
#include "test_util.h"

#include "fdb_alloc.h"
#include "fdb_internal.h"
#include "fdb_path.h"
#include "gen_clusters.h"
#include "graph.h"

#define N 500   /* the guide's stop A2 recipe: 500 records, 50 queries */
#define DIM 8
#define NQ 50

static char g_tmp[256];

/* ---- little helpers for crafting damaged files ---- */
static uint64_t fnv(const unsigned char *p, size_t n) {
  uint64_t h = 1469598103934665603ULL;
  size_t i;
  for (i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; }
  return h;
}
static void put32(unsigned char *p, uint32_t v) { int i; for (i = 0; i < 4; i++) p[i] = (unsigned char)(v >> (8 * i)); }
static void put64(unsigned char *p, uint64_t v) { int i; for (i = 0; i < 8; i++) p[i] = (unsigned char)(v >> (8 * i)); }
static uint64_t get64(const unsigned char *p) { uint64_t v = 0; int i; for (i = 7; i >= 0; i--) v = (v << 8) | p[i]; return v; }
static uint32_t get32(const unsigned char *p) { uint32_t v = 0; int i; for (i = 3; i >= 0; i--) v = (v << 8) | p[i]; return v; }
static void fix_checksum(unsigned char *b, size_t n) { put64(b + n - 8, fnv(b, n - 8)); }

static void path_of(char *out, const char *dir, const char *name) {
  REQUIRE(snprintf(out, 512, "%s/%s", dir, name) < 512);
}

static Fdb *build(const float *data) {
  FdbOptions o = tu_opts(DIM);
  Fdb *db = NULL;
  size_t i;
  REQUIRE(fdb_create(&o, &db) == FDB_OK);
  for (i = 0; i < N; i++) REQUIRE(fdb_insert(db, (FdbId)(1000 + i), data + i * DIM) == FDB_OK);
  /* a mix of states: soft-deleted (the entry among them) and erased tombstones */
  REQUIRE(fdb_delete(db, 1000, FDB_DEL_SOFT) == FDB_OK);
  REQUIRE(fdb_delete(db, 1050, FDB_DEL_SOFT) == FDB_OK);
  REQUIRE(fdb_delete(db, 1051, FDB_DEL_SOFT) == FDB_OK);
  {
    uint32_t node;
    REQUIRE(fdbi_find(db, 1100, &node) == FDB_OK);
    REQUIRE(fdbi_clear_edges(db, node) == FDB_OK);
    REQUIRE(fdbi_set_state(db, node, FDB_NODE_ZEROED) == FDB_OK);
    REQUIRE(fdbi_find(db, 1051, &node) == FDB_OK); /* REVOKED -> ZEROED too */
    REQUIRE(fdbi_clear_edges(db, node) == FDB_OK);
    REQUIRE(fdbi_set_state(db, node, FDB_NODE_ZEROED) == FDB_OK);
  }
  return db;
}

/* save db into a new folder <tmp>/<name>; returns the folder in out */
static void save_new(Fdb *db, const char *name, char *out) {
  REQUIRE(snprintf(out, 256, "%s/%s", g_tmp, name) < 256);
  CHECK_STATUS(fdb_save(db, out), FDB_OK);
}

static void same_db(Fdb *a, Fdb *b, const float *qs) {
  uint32_t u;
  size_t i, j;
  unsigned char ba[DIM * 4], bb[DIM * 4];
  CHECK(fdb_graph_hash(a) == fdb_graph_hash(b));
  CHECK(a->n_nodes == b->n_nodes && a->entry == b->entry && a->next_seq == b->next_seq);
  CHECK(a->live_count == b->live_count && a->revoked_count == b->revoked_count &&
        a->zeroed_count == b->zeroed_count);
  for (u = 0; u < a->n_nodes && u < b->n_nodes; u++) {
    CHECK(a->nodes[u].id == b->nodes[u].id);
    CHECK(a->nodes[u].insertion_seq == b->nodes[u].insertion_seq);
    CHECK(a->nodes[u].state == b->nodes[u].state);
    CHECK(a->nodes[u].out.len == b->nodes[u].out.len);
    for (i = 0; i < a->nodes[u].out.len && i < b->nodes[u].out.len; i++)
      CHECK(a->nodes[u].out.items[i] == b->nodes[u].out.items[i]); /* same order too */
    CHECK(vs_encode_slot_le(&a->vs, u, ba) == FDB_OK && vs_encode_slot_le(&b->vs, u, bb) == FDB_OK);
    CHECK(memcmp(ba, bb, sizeof ba) == 0);
  }
  for (i = 0; i < NQ; i++) {
    Hit x[10], y[10];
    size_t nx, ny;
    CHECK_STATUS(fdb_search(a, qs + i * DIM, 10, x, &nx), FDB_OK);
    CHECK_STATUS(fdb_search(b, qs + i * DIM, 10, y, &ny), FDB_OK);
    CHECK(nx == ny);
    for (j = 0; j < nx && j < ny; j++) CHECK(x[j].id == y[j].id && x[j].distance == y[j].distance);
  }
}

static uint64_t file_generation(const char *dir, const char *name) {
  char p[512];
  size_t n;
  unsigned char *b;
  uint64_t g;
  path_of(p, dir, name);
  b = tu_read_file(p, &n);
  REQUIRE(b != NULL && n >= 24);
  g = get64(b + 16);
  free(b);
  return g;
}

static void test_roundtrip(const float *data, const float *qs) {
  Fdb *a = build(data), *b = (Fdb *)&g_tmp, *c = NULL;
  char dir[256], dir2[256], p[512];
  size_t n;
  unsigned char *vb;
  uint32_t node;
  save_new(a, "db", dir);
  CHECK(fdb_path_has_marker(dir, FDB_DIR_DATABASE));
  CHECK(file_generation(dir, "meta.bin") == 1);
  CHECK_STATUS(fdb_open(dir, &b), FDB_OK);
  REQUIRE(b != NULL);
  CHECK_STATUS(fdb_check_invariants(b, NULL, 0), FDB_OK);
  same_db(a, b, qs);
  /* tombstones keep their IDs reserved; the ghost of a soft delete is kept */
  CHECK_STATUS(fdb_insert(b, 1100, data), FDB_ERR_DUP_ID);
  CHECK_STATUS(fdb_insert(b, 1000, data), FDB_ERR_DUP_ID);
  REQUIRE(fdbi_find(b, 1050, &node) == FDB_OK);
  CHECK(b->nodes[node].state == FDB_NODE_REVOKED && !vs_slot_is_zero(&b->vs, node));
  REQUIRE(fdbi_find(b, 1100, &node) == FDB_OK);
  CHECK(b->nodes[node].state == FDB_NODE_ZEROED && vs_slot_is_zero(&b->vs, node));
  /* the ZEROED slot is zero bytes in vectors.bin too (FORMAT.md 2.2) */
  path_of(p, dir, "vectors.bin");
  vb = tu_read_file(p, &n);
  REQUIRE(vb != NULL);
  CHECK(n == 40 + (size_t)N * DIM * 4);
  {
    size_t off = 32 + (size_t)node * DIM * 4, k;
    int zero = 1;
    for (k = 0; k < DIM * 4; k++) if (vb[off + k]) zero = 0;
    CHECK(zero);
  }
  free(vb);
  /* both copies accept the same new record and stay identical */
  CHECK_STATUS(fdb_insert(a, 5, data + 7 * DIM), FDB_OK);
  CHECK_STATUS(fdb_insert(b, 5, data + 7 * DIM), FDB_OK);
  CHECK(fdb_graph_hash(a) == fdb_graph_hash(b) && a->next_seq == b->next_seq);
  /* saving again into the same folder bumps the generation; reopen matches */
  CHECK_STATUS(fdb_save(b, dir), FDB_OK);
  CHECK(file_generation(dir, "meta.bin") == 2 && file_generation(dir, "vectors.bin") == 2 &&
        file_generation(dir, "nodes.bin") == 2 && file_generation(dir, "edges.bin") == 2);
  CHECK_STATUS(fdb_open(dir, &c), FDB_OK);
  REQUIRE(c != NULL);
  same_db(b, c, qs);
  fdb_close(c);
  /* a handle opened from an older generation still saves a newer one */
  CHECK_STATUS(fdb_save(a, dir), FDB_OK);
  CHECK(file_generation(dir, "meta.bin") == 3);
  /* saving does not change the database; a second copy is identical */
  save_new(a, "db2", dir2);
  CHECK_STATUS(fdb_open(dir2, &c), FDB_OK);
  REQUIRE(c != NULL);
  same_db(a, c, qs);
  fdb_close(c);
  /* empty database */
  {
    FdbOptions o = tu_opts(3);
    Fdb *e = NULL, *e2 = NULL;
    Hit h[2];
    float q[3] = {0, 0, 0};
    REQUIRE(fdb_create(&o, &e) == FDB_OK);
    save_new(e, "empty", dir2);
    CHECK_STATUS(fdb_open(dir2, &e2), FDB_OK);
    REQUIRE(e2 != NULL);
    CHECK(e2->n_nodes == 0 && e2->entry == FDB_NO_NODE && e2->opt.dim == 3);
    CHECK_STATUS(fdb_search(e2, q, 2, h, &n), FDB_OK);
    CHECK(n == 0);
    fdb_close(e);
    fdb_close(e2);
  }
  fdb_close(a);
  fdb_close(b);
}

static void test_folders(const float *data) {
  Fdb *a = build(data), *o = (Fdb *)&g_tmp;
  char dir[256], p[512];
  /* an existing EMPTY folder is marked and used */
  tu_mkdir_in(g_tmp, "emptydir", dir);
  CHECK_STATUS(fdb_save(a, dir), FDB_OK);
  /* a non-empty folder without a marker is refused, and untouched */
  tu_mkdir_in(g_tmp, "notes", dir);
  path_of(p, dir, "mine.txt");
  tu_write_file(p, "hello", 5);
  CHECK_STATUS(fdb_save(a, dir), FDB_ERR_PATH_REJECTED);
  CHECK(!fdb_path_has_marker(dir, FDB_DIR_DATABASE));
  path_of(p, dir, "meta.bin");
  CHECK(!tu_exists(p));
  /* an OUTPUT folder is never used as a database */
  tu_mkdir_in(g_tmp, "outdir", dir);
  CHECK_STATUS(fdb_path_mark_empty_dir(dir, FDB_DIR_OUTPUT), FDB_OK);
  CHECK_STATUS(fdb_save(a, dir), FDB_ERR_PATH_REJECTED);
  CHECK_STATUS(fdb_open(dir, &o), FDB_ERR_PATH_REJECTED);
  CHECK(o == NULL);
  /* opening a folder that does not exist / has no marker */
  o = (Fdb *)&g_tmp;
  REQUIRE(snprintf(dir, sizeof dir, "%s/nothere", g_tmp) < (int)sizeof dir);
  CHECK(fdb_open(dir, &o) != FDB_OK && o == NULL);
  /* bad arguments */
  CHECK_STATUS(fdb_save(NULL, dir), FDB_ERR_BAD_ARG);
  CHECK_STATUS(fdb_save(a, NULL), FDB_ERR_BAD_ARG);
  CHECK_STATUS(fdb_open(NULL, &o), FDB_ERR_BAD_ARG);
  CHECK_STATUS(fdb_open(dir, NULL), FDB_ERR_BAD_ARG);
  fdb_close(a);
}

/* Corrupt one file of a fresh copy and expect BAD_FORMAT with *out == NULL. */
typedef void (*Damage)(unsigned char *b, size_t *n, void *arg);

static int g_case = 0;
static void expect_refused(Fdb *src, const char *file, Damage dmg, void *arg, FdbStatus want,
                           int line) {
  char dir[256], name[64], p[512];
  unsigned char *b;
  size_t n;
  Fdb *o = (Fdb *)&g_case;
  FdbStatus s;
  REQUIRE(snprintf(name, sizeof name, "case%d", g_case++) < (int)sizeof name);
  save_new(src, name, dir);
  path_of(p, dir, file);
  b = tu_read_file(p, &n);
  REQUIRE(b != NULL);
  b = (unsigned char *)realloc(b, n + 64);
  REQUIRE(b != NULL);
  dmg(b, &n, arg);
  tu_write_file(p, b, n);
  free(b);
  s = fdb_open(dir, &o);
  tu_checks++;
  if (s != want || o != NULL) {
    tu_failures++;
    fprintf(stderr, "  FAIL line %d: damaged %s opened with %s (want %s), out %s\n", line, file,
            fdb_status_name(s), fdb_status_name(want), o ? "not NULL" : "NULL");
  }
  if (o != NULL && o != (Fdb *)&g_case) fdb_close(o);
}
#define REFUSED(src, file, dmg, arg) expect_refused(src, file, dmg, arg, FDB_ERR_BAD_FORMAT, __LINE__)

static void d_trunc1(unsigned char *b, size_t *n, void *a) { (void)b; (void)a; *n -= 1; }
static void d_trunc_half(unsigned char *b, size_t *n, void *a) { (void)b; (void)a; *n /= 2; }
static void d_empty(unsigned char *b, size_t *n, void *a) { (void)b; (void)a; *n = 0; }
static void d_extra(unsigned char *b, size_t *n, void *a) { (void)a; b[*n] = 0; *n += 1; }
static void d_magic(unsigned char *b, size_t *n, void *a) { (void)a; b[0] ^= 0x20; fix_checksum(b, *n); }
static void d_version(unsigned char *b, size_t *n, void *a) { (void)a; put32(b + 8, 2); fix_checksum(b, *n); }
static void d_flags(unsigned char *b, size_t *n, void *a) { (void)a; put32(b + 12, 1); fix_checksum(b, *n); }
static void d_flip_body(unsigned char *b, size_t *n, void *a) { (void)a; b[*n / 2] ^= 0x01; }
static void d_generation(unsigned char *b, size_t *n, void *a) { (void)a; put64(b + 16, get64(b + 16) + 1); fix_checksum(b, *n); }
/* put a value at an offset and fix the checksum, so only the field is wrong */
typedef struct { long off; uint32_t val; } Set32;
static void d_set32(unsigned char *b, size_t *n, void *a) {
  Set32 *s = (Set32 *)a;
  put32(b + s->off, s->val);
  fix_checksum(b, *n);
}
typedef struct { long off; uint64_t val; } Set64;
static void d_set64(unsigned char *b, size_t *n, void *a) {
  Set64 *s = (Set64 *)a;
  put64(b + s->off, s->val);
  fix_checksum(b, *n);
}
typedef struct { long off; unsigned char val; } Set8;
static void d_set8(unsigned char *b, size_t *n, void *a) {
  Set8 *s = (Set8 *)a;
  b[s->off] = s->val;
  fix_checksum(b, *n);
}

static void test_damage(const float *data) {
  Fdb *a = build(data);
  static const char *files[] = {"meta.bin", "vectors.bin", "nodes.bin", "edges.bin"};
  size_t f;
  uint32_t zero_node, live_node, revoked_node;
  REQUIRE(fdbi_find(a, 1100, &zero_node) == FDB_OK);
  REQUIRE(fdbi_find(a, 1001, &live_node) == FDB_OK);
  REQUIRE(fdbi_find(a, 1050, &revoked_node) == FDB_OK);
  /* generic damage, every main file */
  for (f = 0; f < 4; f++) {
    REFUSED(a, files[f], d_trunc1, NULL);
    REFUSED(a, files[f], d_trunc_half, NULL);
    REFUSED(a, files[f], d_empty, NULL);
    REFUSED(a, files[f], d_extra, NULL);
    REFUSED(a, files[f], d_magic, NULL);
    REFUSED(a, files[f], d_version, NULL);
    REFUSED(a, files[f], d_flags, NULL);
    REFUSED(a, files[f], d_flip_body, NULL);
    REFUSED(a, files[f], d_generation, NULL); /* generations no longer agree */
  }
  /* meta.bin fields with a valid checksum */
  { Set32 s = {48, 0xFFFFFFFFu}; REFUSED(a, "meta.bin", d_set32, &s); } /* huge n_nodes: no huge allocation */
  { Set32 s = {48, N - 1}; REFUSED(a, "meta.bin", d_set32, &s); }      /* n_nodes disagrees */
  { Set32 s = {24, 0}; REFUSED(a, "meta.bin", d_set32, &s); }          /* dim 0 */
  { Set32 s = {24, DIM + 1}; REFUSED(a, "meta.bin", d_set32, &s); }    /* dim disagrees with vectors.bin */
  { Set32 s = {28, 1}; REFUSED(a, "meta.bin", d_set32, &s); }          /* M = 1 */
  { Set32 s = {52, 7}; REFUSED(a, "meta.bin", d_set32, &s); }          /* reserved field */
  { Set64 s = {64, N}; REFUSED(a, "meta.bin", d_set64, &s); }          /* live_count wrong */
  { Set64 s = {56, 3}; REFUSED(a, "meta.bin", d_set64, &s); }          /* next_seq goes back */
  /* vectors.bin */
  { Set32 s = {24, DIM + 1}; REFUSED(a, "vectors.bin", d_set32, &s); }
  { Set32 s = {28, N + 1}; REFUSED(a, "vectors.bin", d_set32, &s); }
  { Set32 s = {(long)(32 + (size_t)zero_node * DIM * 4), 0x3F800000u};  /* residue in a ZEROED slot */
    REFUSED(a, "vectors.bin", d_set32, &s); }
  { Set32 s = {(long)(32 + (size_t)live_node * DIM * 4), 0x7FC00000u};  /* NaN in a LIVE slot */
    REFUSED(a, "vectors.bin", d_set32, &s); }
  /* nodes.bin */
  { Set32 s = {24, N + 1}; REFUSED(a, "nodes.bin", d_set32, &s); }
  { Set8 s = {(long)(32 + 24 * 5 + 20), 9}; REFUSED(a, "nodes.bin", d_set8, &s); }     /* a node state of 9 */
  { Set32 s = {(long)(32 + 24 * 5 + 16), 6}; REFUSED(a, "nodes.bin", d_set32, &s); }   /* slot != index */
  { Set64 s = {(long)(32 + 24 * 5 + 8), 1}; REFUSED(a, "nodes.bin", d_set64, &s); }    /* seq goes back */
  { Set64 s = {(long)(32 + 24 * 5), 1001}; REFUSED(a, "nodes.bin", d_set64, &s); }     /* duplicate ID */
  { Set8 s = {(long)(32 + 24 * 5 + 21), 1}; REFUSED(a, "nodes.bin", d_set8, &s); }     /* reserved byte */
  { Set8 s = {(long)(32 + 24 * (long)live_node + 20), FDB_NODE_ZEROED};                /* ZEROED with bytes */
    REFUSED(a, "nodes.bin", d_set8, &s); }
  /* edges.bin: walk to node 1's list and point an edge at the ZEROED node,
   * out of range, at itself, or duplicate it */
  {
    char dir[256], p[512], name[64];
    unsigned char *b;
    size_t n, off;
    uint32_t len0, len1, first;
    REQUIRE(snprintf(name, sizeof name, "probe%d", g_case++) < (int)sizeof name);
    save_new(a, name, dir);
    path_of(p, dir, "edges.bin");
    b = tu_read_file(p, &n);
    REQUIRE(b != NULL);
    len0 = get32(b + 32);
    off = 32 + 4 + 4 * (size_t)len0; /* node 1's out_len */
    len1 = get32(b + off);
    REQUIRE(len1 >= 2);
    first = get32(b + off + 4);
    free(b);
    { Set32 s = {(long)(off + 4), zero_node}; REFUSED(a, "edges.bin", d_set32, &s); }
    { Set32 s = {(long)(off + 4), 99999}; REFUSED(a, "edges.bin", d_set32, &s); }      /* an edge to node 99999 */
    { Set32 s = {(long)(off + 4), 1}; REFUSED(a, "edges.bin", d_set32, &s); }           /* self-loop */
    { Set32 s = {(long)(off + 8), first}; REFUSED(a, "edges.bin", d_set32, &s); }       /* duplicate edge */
    { Set32 s = {(long)off, 2000}; REFUSED(a, "edges.bin", d_set32, &s); }              /* out_len > M */
    { Set32 s = {28, 1}; REFUSED(a, "edges.bin", d_set32, &s); }                        /* total_edges wrong */
  }
  (void)revoked_node;
  /* a missing main file */
  {
    char dir[256], name[64];
    Fdb *o = (Fdb *)&g_case;
    for (f = 0; f < 4; f++) {
      REQUIRE(snprintf(name, sizeof name, "missing%zu", f) < (int)sizeof name);
      save_new(a, name, dir);
      CHECK_STATUS(fdb_path_remove_db_file(dir, files[f]), FDB_OK);
      CHECK_STATUS(fdb_open(dir, &o), FDB_ERR_BAD_FORMAT);
      CHECK(o == NULL);
      o = (Fdb *)&g_case;
    }
  }
  fdb_close(a);
}

static void test_pending(const float *data) {
  Fdb *a = build(data), *o = (Fdb *)&g_tmp;
  char dir[256], p[512];
  save_new(a, "pend", dir);
  path_of(p, dir, "pending.bin");
  tu_write_file(p, "x", 1); /* even a damaged intent blocks: never guess */
  CHECK_STATUS(fdb_open(dir, &o), FDB_ERR_DIRTY_STATE);
  CHECK(o == NULL);
  CHECK_STATUS(fdb_save(a, dir), FDB_ERR_DIRTY_STATE);
  CHECK(file_generation(dir, "meta.bin") == 1); /* nothing was overwritten */
  fdb_close(a);
}

/* Each allocation of fdb_open fails in turn: OOM (never OK with a half
 * database), *out NULL, no leak (LeakSanitizer). Each allocation of
 * fdb_save fails in turn: an error, and the folder still opens as the
 * previous generation or the new one, never a mix. */
static void test_oom(const float *data, const float *qs) {
  Fdb *a = build(data), *o;
  char dir[256];
  unsigned long nth;
  int ok = 0;
  save_new(a, "oom", dir);
  for (nth = 1; nth < 100000 && !ok; nth++) {
    FdbStatus s;
    o = (Fdb *)&g_tmp;
    fdb_alloc_fail_nth(nth);
    s = fdb_open(dir, &o);
    fdb_alloc_fail_nth(0);
    if (s == FDB_OK) { ok = 1; same_db(a, o, qs); fdb_close(o); }
    else { CHECK(s == FDB_ERR_OOM); CHECK(o == NULL); }
  }
  CHECK(ok);
  ok = 0;
  for (nth = 1; nth < 100000 && !ok; nth++) {
    FdbStatus s;
    uint64_t g = file_generation(dir, "meta.bin");
    fdb_alloc_fail_nth(nth);
    s = fdb_save(a, dir);
    fdb_alloc_fail_nth(0);
    if (s == FDB_OK) ok = 1;
    else {
      CHECK(s == FDB_ERR_OOM);
      CHECK(file_generation(dir, "meta.bin") == g);
    }
    o = NULL;
    CHECK_STATUS(fdb_open(dir, &o), FDB_OK);
    if (o) fdb_close(o);
  }
  CHECK(ok);
  fdb_close(a);
}

int main(void) {
  float *data = gen_clusters(77, 0, N, DIM, 6, 2.0f);
  float *qs = gen_clusters(77, 1, NQ, DIM, 6, 2.0f);
  REQUIRE(data && qs);
  tu_mkdtemp("persist", g_tmp);
  test_roundtrip(data, qs);
  test_folders(data);
  test_damage(data);
  test_pending(data);
  test_oom(data, qs);
  tu_rmtree(g_tmp);
  free(data);
  free(qs);
  return tu_finish("test_persist");
}
