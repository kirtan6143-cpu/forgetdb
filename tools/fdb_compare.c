/*
 * fdb_compare.c - program `fdb-compare` (Friend B, task B4).
 *
 * In-memory worlds (H build-then-delete, C never inserted, E exact):
 *   fdb-compare worlds --data PATH.fvecs --queries PATH.fvecs
 *               --pattern random|clustered|indegree --fraction F
 *               [--mode soft|repair|rebuild|all] [--seed S] [--k 10]
 *               [--M 16] [--efc 100] [--efs 64] [--limit N]
 *
 * Two saved database folders (for the demo: a repaired copy vs a copy built
 * without the record):
 *   fdb-compare dbs H_DIR C_DIR --queries PATH.fvecs [--k 10]
 *
 * Read-only for data; prints a table. Numbers printed here are measured on
 * the machine that runs it; save the output under results/ to cite them.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fdb.h"
#include "fdb_internal.h"
#include "persist.h"
#include "tool_io.h"
#include "worlds.h"

static const char *arg(int argc, char **argv, int from, const char *key, const char *def) {
  int i;
  for (i = from; i + 1 < argc; i++)
    if (strcmp(argv[i], key) == 0) return argv[i + 1];
  return def;
}

static int usage(void) {
  fputs("usage: fdb-compare worlds --data PATH.fvecs --queries PATH.fvecs --pattern random|clustered|indegree\n"
        "                          --fraction F [--mode soft|repair|rebuild|all] [--seed S] [--k 10]\n"
        "                          [--M 16] [--efc 100] [--efs 64] [--limit N]\n"
        "       fdb-compare dbs H_DIR C_DIR --queries PATH.fvecs [--k 10]\n", stderr);
  return 2;
}

static int cmd_worlds(int argc, char **argv) {
  const char *dpath = arg(argc, argv, 2, "--data", NULL), *qpath = arg(argc, argv, 2, "--queries", NULL);
  const char *pat = arg(argc, argv, 2, "--pattern", "random"), *mode = arg(argc, argv, 2, "--mode", "all");
  double frac = atof(arg(argc, argv, 2, "--fraction", "0.1"));
  uint64_t seed = strtoull(arg(argc, argv, 2, "--seed", "1"), NULL, 10);
  size_t k = (size_t)strtoul(arg(argc, argv, 2, "--k", "10"), NULL, 10);
  size_t limit = (size_t)strtoul(arg(argc, argv, 2, "--limit", "0"), NULL, 10);
  float *data = NULL, *qs = NULL;
  size_t n, nq, n_del;
  uint32_t dim, qdim, *del;
  WorldsPattern wp;
  WorldsConfig c;
  FdbStatus s;
  int m;
  if (dpath == NULL || qpath == NULL || k == 0) return usage();
  if (strcmp(pat, "random") == 0) wp = WP_RANDOM;
  else if (strcmp(pat, "clustered") == 0) wp = WP_CLUSTERED;
  else if (strcmp(pat, "indegree") == 0) wp = WP_INDEGREE;
  else return usage();
  if ((s = tio_read_fvecs(dpath, &data, &n, &dim)) != FDB_OK) { fprintf(stderr, "fdb-compare: %s: %s\n", dpath, fdb_status_name(s)); return 1; }
  if ((s = tio_read_fvecs(qpath, &qs, &nq, &qdim)) != FDB_OK || qdim != dim) {
    fprintf(stderr, "fdb-compare: %s: %s\n", qpath, s != FDB_OK ? fdb_status_name(s) : "dimension differs from the data");
    free(data);
    free(qs);
    return 1;
  }
  if (limit && limit < n) n = limit;
  memset(&c, 0, sizeof c);
  c.data = data;
  c.n = n;
  c.dim = dim;
  c.opt.dim = dim;
  c.opt.M = (uint32_t)strtoul(arg(argc, argv, 2, "--M", "16"), NULL, 10);
  c.opt.ef_construction = (uint32_t)strtoul(arg(argc, argv, 2, "--efc", "100"), NULL, 10);
  c.opt.ef_search = (uint32_t)strtoul(arg(argc, argv, 2, "--efs", "64"), NULL, 10);
  c.queries = qs;
  c.nq = nq;
  c.k = k;
  del = (uint32_t *)malloc(n * sizeof *del + 1);
  if (del == NULL) { free(data); free(qs); return 1; }
  if ((s = worlds_pick(wp, frac, seed, data, n, dim, &c.opt, del, &n_del)) != FDB_OK) {
    fprintf(stderr, "fdb-compare: picking deletions: %s\n", fdb_status_name(s));
    free(data); free(qs); free(del);
    return 1;
  }
  c.del = del;
  c.n_del = n_del;
  printf("data %s: %zu records, dim %u; queries %s: %zu; M %u efC %u efS %u k %zu\n", dpath, n, dim, qpath, nq,
         c.opt.M, c.opt.ef_construction, c.opt.ef_search, k);
  printf("deleting %zu records (%s, fraction %.3f, seed %llu)\n\n", n_del, pat, frac, (unsigned long long)seed);
  printf("%-8s %-6s %-9s %-9s %-9s %-9s %-11s %-11s %-9s %-9s\n", "mode", "H==C", "disagree", "recall_H", "recall_C",
         "returned", "read_revok", "read_zeroed", "fallback", "unreach");
  for (m = FDB_DEL_SOFT; m <= FDB_DEL_REBUILD; m++) {
    WorldsResult r;
    if (strcmp(mode, "all") != 0 && strcmp(mode, worlds_mode_name((FdbDeleteMode)m)) != 0) continue;
    c.mode = (FdbDeleteMode)m;
    if ((s = worlds_run(&c, &r)) != FDB_OK) {
      fprintf(stderr, "fdb-compare: %s: %s\n", worlds_mode_name(c.mode), fdb_status_name(s));
      continue;
    }
    printf("%-8s %-6s %-9.4f %-9.4f %-9.4f %-9llu %-11llu %-11llu %-9llu %-9u   (deletes %.1f ms)\n",
           worlds_mode_name(c.mode), r.graph_equal ? "yes" : "no", r.disagree_frac, r.recall_h, r.recall_c,
           (unsigned long long)r.returned_deleted, (unsigned long long)r.scored_revoked,
           (unsigned long long)r.scored_zeroed, (unsigned long long)r.fallback_h, r.unreachable_h, r.mutate_ms);
  }
  printf("\nH==C: identical graph. disagree: share of queries whose ordered result IDs differ between H and C.\n"
         "read_revok / read_zeroed: deleted vectors read by H's searches (release modes must be 0).\n");
  free(data);
  free(qs);
  free(del);
  return 0;
}

static int cmd_dbs(int argc, char **argv) {
  const char *qpath = arg(argc, argv, 4, "--queries", NULL);
  size_t k = (size_t)strtoul(arg(argc, argv, 4, "--k", "10"), NULL, 10);
  Fdb *h = NULL, *c = NULL;
  float *qs = NULL;
  size_t nq, q, j, differ = 0;
  uint32_t qdim, u;
  Hit *a, *b;
  FdbStatus s;
  int live_same = 1;
  if (argc < 4 || qpath == NULL || k == 0) return usage();
  if ((s = fdb_open(argv[2], &h)) != FDB_OK || (s = fdb_open(argv[3], &c)) != FDB_OK) {
    fprintf(stderr, "fdb-compare: open: %s\n", fdb_status_name(s));
    fdb_close(h);
    return 1;
  }
  if ((s = tio_read_fvecs(qpath, &qs, &nq, &qdim)) != FDB_OK || qdim != h->opt.dim || qdim != c->opt.dim) {
    fprintf(stderr, "fdb-compare: %s: %s\n", qpath, s != FDB_OK ? fdb_status_name(s) : "dimension differs");
    fdb_close(h); fdb_close(c); free(qs);
    return 1;
  }
  /* the two folders must hold the same LIVE IDs, or the comparison means nothing */
  if (h->live_count != c->live_count) live_same = 0;
  for (u = 0; u < h->n_nodes && live_same; u++) {
    uint32_t node;
    if (h->nodes[u].state != FDB_NODE_LIVE) continue;
    if (fdbi_find(c, h->nodes[u].id, &node) != FDB_OK || c->nodes[node].state != FDB_NODE_LIVE) live_same = 0;
  }
  a = (Hit *)malloc(k * sizeof *a);
  b = (Hit *)malloc(k * sizeof *b);
  if (!a || !b) { free(a); free(b); fdb_close(h); fdb_close(c); free(qs); return 1; }
  for (q = 0; q < nq; q++) {
    size_t na, nb;
    int d = 0;
    (void)fdb_search(h, qs + q * qdim, k, a, &na);
    (void)fdb_search(c, qs + q * qdim, k, b, &nb);
    if (na != nb) d = 1;
    for (j = 0; j < na && j < nb; j++) if (a[j].id != b[j].id) d = 1;
    differ += (size_t)d;
  }
  printf("H %s (generation %llu, live %llu)  vs  C %s (generation %llu, live %llu)\n", argv[2],
         (unsigned long long)persist_disk_generation(argv[2]), (unsigned long long)h->live_count, argv[3],
         (unsigned long long)persist_disk_generation(argv[3]), (unsigned long long)c->live_count);
  printf("same live IDs: %s\nsame graph: %s\nqueries: %zu, k %zu, ordered results differ on %zu (%.4f)\n",
         live_same ? "yes" : "NO (comparison not meaningful)", fdb_graph_hash(h) == fdb_graph_hash(c) ? "yes" : "no", nq,
         k, differ, nq ? (double)differ / (double)nq : 0.0);
  free(a); free(b); free(qs);
  fdb_close(h);
  fdb_close(c);
  return live_same ? 0 : 1;
}

int main(int argc, char **argv) {
  if (argc >= 2 && strcmp(argv[1], "worlds") == 0) return cmd_worlds(argc, argv);
  if (argc >= 2 && strcmp(argv[1], "dbs") == 0) return cmd_dbs(argc, argv);
  return usage();
}
