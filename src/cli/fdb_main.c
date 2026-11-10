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

static void usage(void) {
  printf("usage: fdb <command>\n"
         "  version    print the version\n"
         "  selftest   build a small in-memory database and check it\n"
         "  trace      5-node walk-through: edges after each insert, a search,\n"
         "             a soft delete (use it for the paper trace, gate G10)\n"
         "  help       show this message\n");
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
  fprintf(stderr, "fdb: unknown command '%s'\n", argv[1]);
  usage();
  return 2;
}
