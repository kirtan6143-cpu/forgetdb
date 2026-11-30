/*
 * fdb_bench.c - program `fdb-bench` (Friend B, task B5).
 * Protocol: docs/EXPERIMENT_PROTOCOL.md.
 *
 *   fdb-bench --data PATH.fvecs --queries PATH.fvecs --dataset NAME
 *             --out DIR --name NAME.csv
 *             [--patterns random,clustered,indegree] [--fractions 0.01,0.1,0.3]
 *             [--seeds 1,2,3] [--modes soft,repair,rebuild] [--limit N]
 *             [--M 16] [--efc 100] [--efs 64] [--k 10]
 *             [--rebuild-sample 5] [--audit-sample 3] [--dbdir build/bench_db]
 *
 * One CSV row per trial (dataset x pattern x fraction x seed x mode), written
 * with csv_writer through fdb_path_open_output into an OUTPUT folder (R7),
 * plus NAME.txt with the run metadata. Each trial builds its worlds fresh
 * (worlds.c). For REPAIR and REBUILD it also builds a saved copy in
 * --dbdir (a DATABASE folder the engine writes; reused between trials) and
 * times the first --audit-sample release deletes through
 * fdb_delete_in_folder (intent, coordinator, write, scan, log), then runs
 * the independent scanner (tools/fdb_audit.c, compiled in) once and times it.
 *
 * Timings are only meaningful from the release build (build/rel, -O2, no
 * sanitizers); the metadata says which build produced them.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L /* lstat (the compiled-in scanner) and uname */
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>

#include "csv_writer.h"
#include "durable.h"
#include "fdb.h"
#include "fdb_internal.h"
#include "tool_io.h"
#include "worlds.h"

#define FDB_AUDIT_NO_MAIN /* the independent scanner, compiled in (tools/fdb_audit.c) */
#include "fdb_audit.c"

#if defined(__SANITIZE_ADDRESS__)
#define BUILD_KIND "sanitizer build (timings NOT valid)"
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define BUILD_KIND "sanitizer build (timings NOT valid)"
#endif
#endif
#ifndef BUILD_KIND
#ifdef __OPTIMIZE__
#define BUILD_KIND "release build (-std=c17 -O2, Makefile REL_FLAGS)"
#else
#define BUILD_KIND "unoptimised build (timings NOT comparable)"
#endif
#endif
#ifdef __VERSION__
#define COMPILER __VERSION__
#else
#define COMPILER "unknown"
#endif

static const char *arg(int argc, char **argv, const char *key, const char *def) {
  int i;
  for (i = 1; i + 1 < argc; i++)
    if (strcmp(argv[i], key) == 0) return argv[i + 1];
  return def;
}

/* split "a,b,c" into at most cap items (pointers into a copy) */
static int split(const char *s, char *buf, size_t bufcap, char **items, int cap) {
  int n = 0;
  char *p;
  if (strlen(s) + 1 > bufcap) return 0;
  strcpy(buf, s);
  for (p = strtok(buf, ","); p && n < cap; p = strtok(NULL, ",")) items[n++] = p;
  return n;
}

static uint64_t fnv_ids(const uint32_t *ids, size_t n) {
  uint64_t h = 1469598103934665603ULL;
  size_t i;
  int b;
  for (i = 0; i < n; i++)
    for (b = 0; b < 4; b++) { h ^= (ids[i] >> (8 * b)) & 0xFFu; h *= 1099511628211ULL; }
  return h;
}

typedef struct {
  size_t n;
  double total, mutate, scrub, validate, write, scan, audit_ms;
  int audit_result, fallbacks;
} Audited;

/* Release deletes through the full coordinator on a saved copy. */
static FdbStatus audited(const WorldsConfig *c, const char *dbdir, size_t sample, Audited *a) {
  Fdb *db = NULL;
  size_t i;
  FdbStatus s;
  AuditOptions ao;
  AuditReport rep;
  double t0;
  memset(a, 0, sizeof *a);
  a->audit_result = -1;
  if (sample > c->n_del) sample = c->n_del;
  if ((s = fdb_create(&c->opt, &db)) != FDB_OK) return s;
  for (i = 0; i < c->n; i++)
    if ((s = fdb_insert(db, (FdbId)i, c->data + i * c->dim)) != FDB_OK) goto done;
  if ((s = fdb_save(db, dbdir)) != FDB_OK) goto done;
  for (i = 0; i < sample; i++) {
    FdbFolderTrace t;
    if ((s = fdb_delete_in_folder(db, dbdir, c->del[i], c->mode, &t)) != FDB_OK) goto done;
    a->total += t.total_ms;
    a->mutate += t.mem.mutate_ms;
    a->scrub += t.mem.scrub_ms;
    a->validate += t.mem.validate_ms;
    a->write += t.write_ms;
    a->scan += t.scan_ms;
    a->fallbacks += t.mem.used_rebuild_fallback;
  }
  a->n = sample;
  if (sample) {
    a->total /= (double)sample; a->mutate /= (double)sample; a->scrub /= (double)sample;
    a->validate /= (double)sample; a->write /= (double)sample; a->scan /= (double)sample;
  }
  memset(&ao, 0, sizeof ao);
  t0 = worlds_now_ms();
  a->audit_result = audit_scan(dbdir, &ao, &rep);
  a->audit_ms = worlds_now_ms() - t0;
done:
  fdb_close(db);
  return s;
}

static void header(CsvWriter *w) {
  static const char *const cols[] = {
      "dataset", "data_fnv", "queries_fnv", "n", "dim", "nq", "M", "efc", "efs", "k", "pattern", "fraction", "seed",
      "n_del", "del_ids_fnv", "mode", "live", "recall_h", "recall_c", "disagree_frac", "score_diff_queries",
      "graph_equal", "returned_deleted", "scored_revoked", "scored_zeroed", "fallback_h", "unreachable_h",
      "repair_fallback_rebuilds", "rebuild_batched", "build_ms", "mutate_ms", "per_delete_ms", "query_us_median",
      "query_us_p95", "dist_per_query", "audited_n", "audited_total_ms", "audited_mutate_ms", "audited_scrub_ms",
      "audited_validate_ms", "audited_write_ms", "audited_scan_ms", "audited_fallbacks", "audit_scan_ms",
      "audit_result"};
  size_t i;
  for (i = 0; i < sizeof cols / sizeof cols[0]; i++) csv_str(w, cols[i]);
  csv_end_row(w);
}

int main(int argc, char **argv) {
  const char *dpath = arg(argc, argv, "--data", NULL), *qpath = arg(argc, argv, "--queries", NULL);
  const char *dname = arg(argc, argv, "--dataset", NULL), *out = arg(argc, argv, "--out", NULL);
  const char *name = arg(argc, argv, "--name", NULL), *dbdir = arg(argc, argv, "--dbdir", "build/bench_db");
  char pbuf[256], fbuf[256], sbuf[256], mbuf[256], meta_name[256], *pats[8], *fracs[8], *seeds[8], *modes[8];
  int np, nf, ns, nm, ip, ifr, is, im, trials = 0, problems = 0;
  size_t n, nq, limit = (size_t)strtoul(arg(argc, argv, "--limit", "0"), NULL, 10);
  size_t audit_sample = (size_t)strtoul(arg(argc, argv, "--audit-sample", "3"), NULL, 10);
  uint32_t dim, qdim, *del = NULL;
  float *data = NULL, *qs = NULL;
  uint64_t dfnv = 0, qfnv = 0;
  WorldsConfig c;
  CsvWriter w;
  FdbStatus s;
  double t_start = worlds_now_ms();

  if (!dpath || !qpath || !dname || !out || !name) {
    fputs("usage: fdb-bench --data PATH.fvecs --queries PATH.fvecs --dataset NAME --out DIR --name NAME.csv [options]\n"
          "       (options: see the comment at the top of tools/fdb_bench.c)\n", stderr);
    return 2;
  }
  np = split(arg(argc, argv, "--patterns", "random,clustered"), pbuf, sizeof pbuf, pats, 8);
  nf = split(arg(argc, argv, "--fractions", "0.01,0.1,0.3"), fbuf, sizeof fbuf, fracs, 8);
  ns = split(arg(argc, argv, "--seeds", "1,2,3"), sbuf, sizeof sbuf, seeds, 8);
  nm = split(arg(argc, argv, "--modes", "soft,repair,rebuild"), mbuf, sizeof mbuf, modes, 8);
  if (!np || !nf || !ns || !nm) return 2;
  if ((s = tio_read_fvecs(dpath, &data, &n, &dim)) != FDB_OK || (s = tio_read_fvecs(qpath, &qs, &nq, &qdim)) != FDB_OK ||
      qdim != dim) {
    fprintf(stderr, "fdb-bench: reading inputs: %s\n", s != FDB_OK ? fdb_status_name(s) : "dimensions differ");
    free(data); free(qs);
    return 1;
  }
  if (tio_file_fnv(dpath, &dfnv) != FDB_OK || tio_file_fnv(qpath, &qfnv) != FDB_OK) { free(data); free(qs); return 1; }
  if (limit && limit < n) n = limit;
  del = (uint32_t *)malloc(n * sizeof *del + 1);
  if (del == NULL) { free(data); free(qs); return 1; }
  if ((s = tio_prepare_output_dir(out)) != FDB_OK || (s = csv_open(&w, out, name)) != FDB_OK) {
    fprintf(stderr, "fdb-bench: %s/%s: %s\n", out, name, fdb_status_name(s));
    free(data); free(qs); free(del);
    return 1;
  }
  header(&w);
  memset(&c, 0, sizeof c);
  c.data = data;
  c.n = n;
  c.dim = dim;
  c.opt.dim = dim;
  c.opt.M = (uint32_t)strtoul(arg(argc, argv, "--M", "16"), NULL, 10);
  c.opt.ef_construction = (uint32_t)strtoul(arg(argc, argv, "--efc", "100"), NULL, 10);
  c.opt.ef_search = (uint32_t)strtoul(arg(argc, argv, "--efs", "64"), NULL, 10);
  c.queries = qs;
  c.nq = nq;
  c.k = (size_t)strtoul(arg(argc, argv, "--k", "10"), NULL, 10);
  c.rebuild_sample = (size_t)strtoul(arg(argc, argv, "--rebuild-sample", "5"), NULL, 10);

  for (ip = 0; ip < np; ip++)
    for (ifr = 0; ifr < nf; ifr++)
      for (is = 0; is < ns; is++) {
        WorldsPattern wp = strcmp(pats[ip], "clustered") == 0 ? WP_CLUSTERED
                           : strcmp(pats[ip], "indegree") == 0 ? WP_INDEGREE : WP_RANDOM;
        double frac = atof(fracs[ifr]);
        uint64_t seed = strtoull(seeds[is], NULL, 10);
        size_t n_del;
        if ((s = worlds_pick(wp, frac, seed, data, n, dim, &c.opt, del, &n_del)) != FDB_OK) {
          fprintf(stderr, "fdb-bench: pick: %s\n", fdb_status_name(s));
          problems++;
          continue;
        }
        c.del = del;
        c.n_del = n_del;
        for (im = 0; im < nm; im++) {
          WorldsResult r;
          Audited a;
          FdbDeleteMode mode = strcmp(modes[im], "repair") == 0 ? FDB_DEL_REPAIR
                               : strcmp(modes[im], "rebuild") == 0 ? FDB_DEL_REBUILD : FDB_DEL_SOFT;
          c.mode = mode;
          if ((s = worlds_run(&c, &r)) != FDB_OK) {
            fprintf(stderr, "fdb-bench: %s %s %.3f seed %llu: %s\n", pats[ip], modes[im], frac, (unsigned long long)seed,
                    fdb_status_name(s));
            problems++;
            continue;
          }
          memset(&a, 0, sizeof a);
          a.audit_result = -1;
          if (mode != FDB_DEL_SOFT && audit_sample > 0 && (s = audited(&c, dbdir, audit_sample, &a)) != FDB_OK) {
            fprintf(stderr, "fdb-bench: audited sample: %s\n", fdb_status_name(s));
            problems++;
          }
          /* the hard gates of the protocol: count any violation loudly */
          if (r.returned_deleted || (mode != FDB_DEL_SOFT && (r.scored_revoked || r.scored_zeroed)) ||
              (mode == FDB_DEL_REBUILD && !r.graph_equal) || (mode != FDB_DEL_SOFT && a.audit_result != 0 && audit_sample))
            problems++;
          csv_str(&w, dname); csv_hex64(&w, dfnv); csv_hex64(&w, qfnv);
          csv_u64(&w, n); csv_u64(&w, dim); csv_u64(&w, nq);
          csv_u64(&w, c.opt.M); csv_u64(&w, c.opt.ef_construction); csv_u64(&w, c.opt.ef_search); csv_u64(&w, c.k);
          csv_str(&w, worlds_pattern_name(wp)); csv_f64(&w, frac, 3); csv_u64(&w, seed);
          csv_u64(&w, n_del); csv_hex64(&w, fnv_ids(del, n_del)); csv_str(&w, worlds_mode_name(mode));
          csv_u64(&w, r.live); csv_f64(&w, r.recall_h, 4); csv_f64(&w, r.recall_c, 4); csv_f64(&w, r.disagree_frac, 4);
          csv_u64(&w, r.score_diff_queries); csv_u64(&w, (uint64_t)r.graph_equal); csv_u64(&w, r.returned_deleted);
          csv_u64(&w, r.scored_revoked); csv_u64(&w, r.scored_zeroed); csv_u64(&w, r.fallback_h);
          csv_u64(&w, r.unreachable_h); csv_u64(&w, r.fallback_rebuilds); csv_u64(&w, (uint64_t)r.rebuild_batched);
          csv_f64(&w, r.build_ms, 1); csv_f64(&w, r.mutate_ms, 1); csv_f64(&w, r.per_delete_ms, 3);
          csv_f64(&w, r.q_med_us, 1); csv_f64(&w, r.q_p95_us, 1); csv_f64(&w, r.dist_per_query, 1);
          csv_u64(&w, a.n);
          if (a.n) {
            csv_f64(&w, a.total, 3); csv_f64(&w, a.mutate, 3); csv_f64(&w, a.scrub, 4); csv_f64(&w, a.validate, 3);
            csv_f64(&w, a.write, 3); csv_f64(&w, a.scan, 3); csv_u64(&w, (uint64_t)a.fallbacks);
            csv_f64(&w, a.audit_ms, 3);
            csv_str(&w, a.audit_result == 0 ? "PASS" : a.audit_result == 1 ? "FAIL" : "INCOMPLETE");
          } else {
            int z;
            for (z = 0; z < 9; z++) csv_str(&w, "");
          }
          csv_end_row(&w);
          trials++;
          printf("%s %-9s f=%.3f seed=%llu %-7s recall_h=%.4f recall_c=%.4f disagree=%.4f H==C=%d per_delete=%.3fms audit=%s\n",
                 dname, pats[ip], frac, (unsigned long long)seed, modes[im], r.recall_h, r.recall_c, r.disagree_frac,
                 r.graph_equal, r.per_delete_ms, a.n ? (a.audit_result == 0 ? "PASS" : "FAIL") : "-");
          fflush(stdout);
        }
      }
  s = csv_close(&w);

  /* run metadata next to the CSV */
  {
    char text[4096];
    struct utsname u;
    int len;
    size_t dot = strcspn(name, ".");
    if (uname(&u) != 0) { strcpy(u.sysname, "?"); strcpy(u.release, "?"); strcpy(u.machine, "?"); }
    if (dot + 9 > sizeof meta_name) dot = sizeof meta_name - 9;
    memcpy(meta_name, name, dot);
    strcpy(meta_name + dot, "_meta.txt");
    len = snprintf(text, sizeof text,
                   "fdb-bench run metadata\nrows: %d\nproblems (hard-gate violations or errors): %d\n"
                   "wall time: %.1f s\ndata: %s (fnv %016llx, %zu records used, dim %u)\nqueries: %s (fnv %016llx, %zu)\n"
                   "options: M %u, efC %u, efS %u, k %zu, rebuild sample %zu, audited sample %zu\n"
                   "compiler: %s\nbuild: %s\nos: %s %s %s\n",
                   trials, problems, (worlds_now_ms() - t_start) / 1000.0, dpath, (unsigned long long)dfnv, n, dim, qpath,
                   (unsigned long long)qfnv, nq, c.opt.M, c.opt.ef_construction, c.opt.ef_search, c.k,
                   c.rebuild_sample, audit_sample, COMPILER, BUILD_KIND, u.sysname, u.release, u.machine);
    if (len > 0 && tio_write_raw(out, meta_name, text, (size_t)len) != FDB_OK) problems++;
  }
  free(data);
  free(qs);
  free(del);
  printf("fdb-bench: %d rows written to %s/%s (%s); problems: %d\n", trials, out, name, fdb_status_name(s), problems);
  return (s == FDB_OK && problems == 0) ? 0 : 1;
}
