/*
 * fdb_main.c - the `fdb` command-line program.
 * Part 1 (K): help, version, selftest, trace. Friend A adds persistence commands
 * (for example: fdb load, fdb save, fdb delete --mode ..., fdb demo prepare).
 * Rule: any command that touches files must use src/safety/fdb_path.h.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdb.h"
#include "fdb_internal.h" /* trace prints the internal lists (teaching aid) */
#include "fdb_path.h"     /* database commands: all file access through the path layer */
#include "durable.h"
#include "persist.h"
#include "recovery.h"

static void usage(void) {
  printf("usage: fdb <command>\n"
         "  version    print the version\n"
         "  selftest   build a small in-memory database and check it\n"
         "  trace      5-node walk-through: edges after each insert, a search,\n"
         "             a soft delete (use it for the paper trace, gate G10)\n"
         "  help       show this message\n"
         "Database folders (Friend A):\n"
         "  build DB --input PATH.fvecs [--M 16] [--efc 100] [--efs 64] [--first-id 1]\n"
         "             insert every vector (IDs first-id, first-id+1, ...) and save\n"
         "  info DB    options, counts, generation, deletion log\n"
         "  search DB (--query-id ID | --query PATH.fvecs --index I) [--k 5]\n"
         "  delete DB --id ID --mode soft|repair|rebuild\n"
         "             soft: hide and save (the vector stays in vectors.bin)\n"
         "             repair/rebuild: release delete through the coordinator\n"
         "  check DB   reopen and run the invariant check\n"
         "  recover DB finish or refuse an interrupted release delete\n");
}

/* small deterministic generator, so the CLI needs nothing from tests/ */
static uint64_t rng_state = 0x9E3779B97F4A7C15ULL;
static double rnd01(void) {
  uint64_t z = (rng_state += 0x9E3779B97F4A7C15ULL);
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
  z ^= z >> 31;
  return (double)(z >> 11) / 9007199254740992.0;
}

static int selftest(void) {
  enum { N = 500, DIM = 8, Q = 20, K = 10 };
  FdbOptions o;
  Fdb *db = NULL;
  float *data;
  Hit ha[K], he[K];
  size_t na, ne, i, j, hit = 0, total = 0;
  FdbStatus s;
  FdbStats st;
  char rep[512];
  int ok = 1;

  memset(&o, 0, sizeof o);
  o.dim = DIM; o.M = 12; o.ef_construction = 64; o.ef_search = 32;
  data = (float *)malloc(sizeof(float) * N * DIM);
  if (data == NULL) { printf("selftest: out of memory\n"); return 1; }
  for (i = 0; i < (size_t)N * DIM; i++) data[i] = (float)(rnd01() * 10.0);

  s = fdb_create(&o, &db);
  if (s != FDB_OK) { printf("create: %s\n", fdb_status_name(s)); free(data); return 1; }
  for (i = 0; i < N; i++) {
    s = fdb_insert(db, (FdbId)(i + 1), data + i * DIM);
    if (s != FDB_OK) { printf("insert: %s\n", fdb_status_name(s)); ok = 0; break; }
  }
  for (i = 0; ok && i < Q; i++) {
    const float *q = data + (i * 7 % N) * DIM;
    if (fdb_search(db, q, K, ha, &na) != FDB_OK || fdb_search_exact(db, q, K, he, &ne) != FDB_OK) { ok = 0; break; }
    for (j = 0; j < ne; j++) {
      size_t t;
      for (t = 0; t < na; t++) if (ha[t].id == he[j].id) { hit++; break; }
    }
    total += ne;
  }
  /* soft delete record 1, then it must not be returned */
  if (ok && fdb_delete(db, 1, FDB_DEL_SOFT) != FDB_OK) ok = 0;
  if (ok && fdb_search(db, data, K, ha, &na) == FDB_OK) {
    for (j = 0; j < na; j++) if (ha[j].id == 1) ok = 0;
  }
  if (ok && fdb_check_invariants(db, rep, sizeof rep) != FDB_OK) {
    printf("invariants failed:\n%s", rep);
    ok = 0;
  }
  if (ok) {
    (void)fdb_stats(db, &st);
    printf("selftest: %d records, recall@%d = %.3f, live %llu, revoked %llu\n", N, K,
           total ? (double)hit / (double)total : 0.0, (unsigned long long)st.live_count,
           (unsigned long long)st.revoked_count);
  }
  printf("selftest: %s\n", ok ? "PASS" : "FAIL");
  fdb_close(db);
  free(data);
  return ok ? 0 : 1;
}

static void print_graph(const Fdb *db) {
  uint32_t u, i;
  for (u = 0; u < db->n_nodes; u++) {
    const FdbNode *n = &db->nodes[u];
    const float *v = vs_read(&db->vs, n->slot, NULL);
    printf("    node %u id %llu (%.0f,%.0f) %-7s out:", u, (unsigned long long)n->id,
           v ? (double)v[0] : 0.0, v ? (double)v[1] : 0.0,
           n->state == FDB_NODE_LIVE ? "LIVE" : n->state == FDB_NODE_REVOKED ? "REVOKED" : "ZEROED");
    for (i = 0; i < n->out.len; i++) printf(" %llu", (unsigned long long)db->nodes[n->out.items[i]].id);
    printf("   in:");
    for (i = 0; i < n->in.len; i++) printf(" %llu", (unsigned long long)db->nodes[n->in.items[i]].id);
    printf("\n");
  }
}

static int trace(void) {
  /* five 2-D points: three near the origin, two near (5,5) */
  static const float pts[5][2] = {{0, 0}, {1, 0}, {0, 1}, {5, 5}, {6, 5}};
  static const float q[2] = {5.5f, 4.5f};
  FdbOptions o;
  Fdb *db = NULL;
  Hit h[2];
  size_t n, i;
  FdbStats st;
  memset(&o, 0, sizeof o);
  o.dim = 2; o.M = 2; o.ef_construction = 4; o.ef_search = 2;
  if (fdb_create(&o, &db) != FDB_OK) return 1;
  printf("Options: dim=2, M=2 (max out-degree), ef_construction=4, ef_search=2\n"
         "Distances are squared Euclidean. Entry point = lowest LIVE node.\n\n");
  for (i = 0; i < 5; i++) {
    printf("insert id %zu at (%.0f,%.0f)\n", i + 1, (double)pts[i][0], (double)pts[i][1]);
    if (fdb_insert(db, (FdbId)(i + 1), pts[i]) != FDB_OK) { fdb_close(db); return 1; }
    print_graph(db);
  }
  fdb_stats_reset(db);
  (void)fdb_search(db, q, 1, h, &n);
  (void)fdb_stats(db, &st);
  printf("\nsearch (5.5,4.5) k=1 -> id %llu, distance %.2f; distance calls %llu, revoked reads %llu\n",
         n ? (unsigned long long)h[0].id : 0ULL, n ? h[0].distance : 0.0,
         (unsigned long long)st.distance_calls, (unsigned long long)st.scored_revoked);
  printf("\nsoft delete id 5\n");
  (void)fdb_delete(db, 5, FDB_DEL_SOFT);
  print_graph(db);
  fdb_stats_reset(db);
  (void)fdb_search(db, q, 1, h, &n);
  (void)fdb_stats(db, &st);
  printf("\nsearch (5.5,4.5) k=1 -> id %llu, distance %.2f; distance calls %llu, revoked reads %llu\n",
         n ? (unsigned long long)h[0].id : 0ULL, n ? h[0].distance : 0.0,
         (unsigned long long)st.distance_calls, (unsigned long long)st.scored_revoked);
  printf("id 5 is hidden from the result, but the search still read its vector:\n"
         "that is the soft-delete leak Part 2 removes.\n");
  fdb_close(db);
  return 0;
}

/* ====================== database commands (Friend A) ====================== */

static const char *opt_str(int argc, char **argv, const char *key) {
  int i;
  for (i = 3; i + 1 < argc; i++)
    if (strcmp(argv[i], key) == 0) return argv[i + 1];
  return NULL;
}

static int opt_u64(int argc, char **argv, const char *key, uint64_t def, uint64_t *out) {
  const char *v = opt_str(argc, argv, key);
  char *end;
  if (v == NULL) { *out = def; return 1; }
  *out = strtoull(v, &end, 10);
  return *v != '\0' && *end == '\0';
}

static int fail_status(const char *what, FdbStatus s) {
  fprintf(stderr, "fdb: %s: %s\n", what, fdb_status_name(s));
  return 1;
}

/* Read a .fvecs file read-only through the path layer (the CLI is not
 * linked with tools/, so this is its own small reader). */
static FdbStatus read_fvecs(const char *path, float **data, size_t *n, uint32_t *dim) {
  char dir[FDB_PATH_CAP], name[256];
  const char *slash = strrchr(path, '/');
  FdbStatus st;
  FILE *f;
  long len;
  unsigned char b[4];
  size_t i, j, count;
  uint32_t d;
  *data = NULL;
  if (slash == NULL) { strcpy(dir, "."); if (strlen(path) >= sizeof name) return FDB_ERR_BAD_ARG; strcpy(name, path); }
  else {
    size_t dn = (size_t)(slash - path);
    if (dn == 0 || dn >= sizeof dir || strlen(slash + 1) >= sizeof name) return FDB_ERR_BAD_ARG;
    memcpy(dir, path, dn); dir[dn] = '\0';
    strcpy(name, slash + 1);
  }
  f = fdb_path_open_input(dir, name, &st);
  if (f == NULL) return st;
  if (fseek(f, 0, SEEK_END) != 0 || (len = ftell(f)) < 4 || fseek(f, 0, SEEK_SET) != 0 || fread(b, 1, 4, f) != 4) {
    (void)fdb_path_close(f);
    return FDB_ERR_BAD_FORMAT;
  }
  d = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
  if (d == 0 || d > 65536u || (size_t)len % (4 + 4 * (size_t)d) != 0) { (void)fdb_path_close(f); return FDB_ERR_BAD_FORMAT; }
  count = (size_t)len / (4 + 4 * (size_t)d);
  *data = (float *)malloc(count * d * sizeof(float) + 1);
  if (*data == NULL || fseek(f, 0, SEEK_SET) != 0) { free(*data); *data = NULL; (void)fdb_path_close(f); return FDB_ERR_OOM; }
  for (i = 0; i < count; i++) {
    if (fread(b, 1, 4, f) != 4 || ((uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24)) != d) {
      free(*data); *data = NULL; (void)fdb_path_close(f); return FDB_ERR_BAD_FORMAT;
    }
    for (j = 0; j < d; j++) {
      uint32_t u;
      float v;
      if (fread(b, 1, 4, f) != 4) { free(*data); *data = NULL; (void)fdb_path_close(f); return FDB_ERR_BAD_FORMAT; }
      u = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
      memcpy(&v, &u, 4);
      (*data)[i * d + j] = v;
    }
  }
  (void)fdb_path_close(f);
  *n = count;
  *dim = d;
  return FDB_OK;
}

static int cmd_build(int argc, char **argv) {
  const char *in = opt_str(argc, argv, "--input");
  uint64_t M, efc, efs, first;
  FdbOptions o;
  Fdb *db = NULL;
  float *data;
  size_t n, i;
  uint32_t dim;
  FdbStatus s;
  if (argc < 3 || in == NULL || !opt_u64(argc, argv, "--M", 16, &M) || !opt_u64(argc, argv, "--efc", 100, &efc) ||
      !opt_u64(argc, argv, "--efs", 64, &efs) || !opt_u64(argc, argv, "--first-id", 1, &first)) {
    usage();
    return 2;
  }
  if ((s = read_fvecs(in, &data, &n, &dim)) != FDB_OK) return fail_status(in, s);
  memset(&o, 0, sizeof o);
  o.dim = dim; o.M = (uint32_t)M; o.ef_construction = (uint32_t)efc; o.ef_search = (uint32_t)efs;
  if ((s = fdb_create(&o, &db)) != FDB_OK) { free(data); return fail_status("create", s); }
  for (i = 0; i < n; i++)
    if ((s = fdb_insert(db, (FdbId)(first + i), data + i * dim)) != FDB_OK) {
      free(data); fdb_close(db); return fail_status("insert", s);
    }
  free(data);
  s = fdb_save(db, argv[2]);
  if (s == FDB_OK) printf("fdb: built %s: %zu records, dim %u, M %u, efC %u, efS %u, generation %llu\n", argv[2], n, dim,
                          o.M, o.ef_construction, o.ef_search, (unsigned long long)persist_disk_generation(argv[2]));
  fdb_close(db);
  return s == FDB_OK ? 0 : fail_status("save", s);
}

static int open_db(const char *dir, Fdb **db) {
  FdbStatus s = fdb_open(dir, db);
  if (s != FDB_OK) {
    fprintf(stderr, "fdb: open %s: %s%s\n", dir, fdb_status_name(s),
            s == FDB_ERR_DIRTY_STATE ? " (an interrupted delete is pending: run `fdb recover`)" : "");
    return 0;
  }
  return 1;
}

static int cmd_info(int argc, char **argv) {
  Fdb *db;
  FdbStats st;
  if (argc < 3) { usage(); return 2; }
  if (!open_db(argv[2], &db)) return 1;
  (void)fdb_stats(db, &st);
  printf("folder:     %s\ngeneration: %llu\noptions:    dim %u, M %u, efC %u, efS %u\n"
         "records:    %u (live %llu, revoked %llu, zeroed %llu)\n",
         argv[2], (unsigned long long)persist_disk_generation(argv[2]), db->opt.dim, db->opt.M, db->opt.ef_construction,
         db->opt.ef_search, db->n_nodes, (unsigned long long)st.live_count, (unsigned long long)st.revoked_count,
         (unsigned long long)st.zeroed_count);
  fdb_close(db);
  return 0;
}

static int cmd_search(int argc, char **argv) {
  Fdb *db;
  uint64_t qid, idx, k;
  const char *qpath = opt_str(argc, argv, "--query");
  float *q = NULL, *data = NULL;
  Hit *hits;
  size_t n, i;
  FdbStats st;
  FdbStatus s;
  if (argc < 3 || !opt_u64(argc, argv, "--k", 5, &k) || k == 0 || k > 10000) { usage(); return 2; }
  if (!open_db(argv[2], &db)) return 1;
  if (opt_str(argc, argv, "--query-id") != NULL) {
    uint32_t node;
    const float *v;
    if (!opt_u64(argc, argv, "--query-id", 0, &qid)) { fdb_close(db); usage(); return 2; }
    if (fdbi_find(db, qid, &node) != FDB_OK) { fdb_close(db); fprintf(stderr, "fdb: id %llu not found\n", (unsigned long long)qid); return 1; }
    if (db->nodes[node].state != FDB_NODE_LIVE) {
      fprintf(stderr, "fdb: id %llu is %s; use --query PATH.fvecs --index I to search with its original vector\n",
              (unsigned long long)qid, db->nodes[node].state == FDB_NODE_REVOKED ? "soft-deleted" : "erased");
      fdb_close(db);
      return 1;
    }
    v = vs_read(&db->vs, db->nodes[node].slot, NULL);
    q = (float *)malloc(db->opt.dim * sizeof(float));
    if (q == NULL || v == NULL) { free(q); fdb_close(db); return 1; }
    memcpy(q, v, db->opt.dim * sizeof(float));
    printf("query: the vector of id %llu\n", (unsigned long long)qid);
  } else if (qpath != NULL && opt_u64(argc, argv, "--index", 0, &idx)) {
    uint32_t dim;
    if ((s = read_fvecs(qpath, &data, &n, &dim)) != FDB_OK) { fdb_close(db); return fail_status(qpath, s); }
    if (dim != db->opt.dim || idx >= n) { free(data); fdb_close(db); fprintf(stderr, "fdb: bad query index or dimension\n"); return 1; }
    q = data + idx * dim;
    printf("query: record index %llu of %s\n", (unsigned long long)idx, qpath);
  } else {
    fdb_close(db);
    usage();
    return 2;
  }
  hits = (Hit *)malloc((size_t)k * sizeof *hits);
  if (hits == NULL) { if (data) free(data); else free(q); fdb_close(db); return 1; }
  fdb_stats_reset(db);
  s = fdb_search(db, q, (size_t)k, hits, &n);
  (void)fdb_stats(db, &st);
  if (s == FDB_OK) {
    for (i = 0; i < n; i++) printf("  %zu. id %llu  distance %.6f\n", i + 1, (unsigned long long)hits[i].id, hits[i].distance);
    printf("distance calls %llu, soft-deleted vectors read %llu, erased vectors read %llu, exact fallback %llu\n",
           (unsigned long long)st.distance_calls, (unsigned long long)st.scored_revoked,
           (unsigned long long)st.scored_zeroed, (unsigned long long)st.exact_fallback_queries);
  }
  free(hits);
  if (data) free(data); else free(q);
  fdb_close(db);
  return s == FDB_OK ? 0 : fail_status("search", s);
}

static int cmd_delete(int argc, char **argv) {
  Fdb *db;
  uint64_t id;
  const char *mode = opt_str(argc, argv, "--mode");
  FdbDeleteMode m;
  FdbStatus s;
  if (argc < 3 || mode == NULL || opt_str(argc, argv, "--id") == NULL || !opt_u64(argc, argv, "--id", 0, &id)) { usage(); return 2; }
  if (strcmp(mode, "soft") == 0) m = FDB_DEL_SOFT;
  else if (strcmp(mode, "repair") == 0) m = FDB_DEL_REPAIR;
  else if (strcmp(mode, "rebuild") == 0) m = FDB_DEL_REBUILD;
  else { usage(); return 2; }
  if (!open_db(argv[2], &db)) return 1;
  if (m == FDB_DEL_SOFT) {
    /* soft delete: hide, then save (the vector stays in vectors.bin) */
    s = fdb_delete(db, (FdbId)id, m);
    if (s == FDB_OK) s = fdb_save(db, argv[2]);
    if (s == FDB_OK)
      printf("fdb: deleted id %llu (soft), generation %llu\n"
             "     hidden from results, but its vector is still stored in vectors.bin\n",
             (unsigned long long)id, (unsigned long long)persist_disk_generation(argv[2]));
  } else {
    /* release delete (team guide, stop A5): the engine handle does not
     * remember a folder, so this command does the folder steps around the
     * coordinator: write pending.bin, fdb_delete, save a new generation,
     * scan it, log the event, remove pending.bin (fdb_delete_in_folder) */
    FdbFolderTrace t;
    s = fdb_delete_in_folder(db, argv[2], (FdbId)id, m, &t);
    if (s == FDB_OK) {
      printf("fdb: deleted id %llu (%s), generation %llu: erased, written, scanned, logged\n", (unsigned long long)id,
             mode, (unsigned long long)t.generation);
      printf("     mutate %.3f ms, scrub %.3f ms, validate %.3f ms, write %.3f ms, scan %.3f ms, total %.3f ms%s\n",
             t.mem.mutate_ms, t.mem.scrub_ms, t.mem.validate_ms, t.write_ms, t.scan_ms, t.total_ms,
             t.mem.used_rebuild_fallback ? " (repair failed: rebuild fallback used)" : "");
      printf("     check it independently: fdb-audit scan %s\n", argv[2]);
    } else if (persist_file_exists(argv[2], "pending.bin")) {
      fprintf(stderr, "fdb: the delete did not finish; pending.bin blocks the folder: run `fdb recover %s`\n", argv[2]);
    }
  }
  fdb_close(db);
  return s == FDB_OK ? 0 : fail_status("delete", s);
}

static int cmd_check(int argc, char **argv) {
  Fdb *db;
  char rep[2048];
  FdbStatus s;
  if (argc < 3) { usage(); return 2; }
  if (!open_db(argv[2], &db)) return 1;
  s = fdb_check_invariants(db, rep, sizeof rep);
  printf("invariants: %s\n%s", s == FDB_OK ? "OK" : "FAIL", s == FDB_OK ? "" : rep);
  fdb_close(db);
  return s == FDB_OK ? 0 : 1;
}

static int cmd_recover(int argc, char **argv) {
  char msg[512];
  FdbStatus s;
  if (argc < 3) { usage(); return 2; }
  s = fdb_recover(argv[2], msg, sizeof msg);
  printf("fdb: %s\n", msg);
  return s == FDB_OK ? 0 : 1;
}

int main(int argc, char **argv) {
  if (argc < 2 || strcmp(argv[1], "help") == 0 || strcmp(argv[1], "--help") == 0) {
    usage();
    return argc < 2 ? 2 : 0;
  }
  if (strcmp(argv[1], "version") == 0) {
    printf("forgetdb %s\n", FDB_VERSION_STRING);
    return 0;
  }
  if (strcmp(argv[1], "selftest") == 0) return selftest();
  if (strcmp(argv[1], "trace") == 0) return trace();
  if (strcmp(argv[1], "build") == 0) return cmd_build(argc, argv);
  if (strcmp(argv[1], "info") == 0) return cmd_info(argc, argv);
  if (strcmp(argv[1], "search") == 0) return cmd_search(argc, argv);
  if (strcmp(argv[1], "delete") == 0) return cmd_delete(argc, argv);
  if (strcmp(argv[1], "check") == 0) return cmd_check(argc, argv);
  if (strcmp(argv[1], "recover") == 0) return cmd_recover(argc, argv);
  fprintf(stderr, "fdb: unknown command '%s'\n", argv[1]);
  usage();
  return 2;
}
