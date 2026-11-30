/*
 * worlds.h - paired-world comparison shared by fdb-compare, fdb-bench and
 * tests/test_counterfactual.c (Friend B, tasks B4/B5).
 * Protocol: docs/EXPERIMENT_PROTOCOL.md sections 3 to 6.
 *
 *   H (historical)     insert all records (ID = index, in index order), then
 *                      delete the set, one by one, with the mode under test
 *   C (counterfactual) a fresh database with only the survivors, same order
 *   E (exact)          fdb_search_exact on H's live set (= C's live set)
 *
 * Everything here is in memory (no folders); audited, on-disk timings are
 * measured separately by fdb-bench. Timings use timespec_get (C11).
 */
#ifndef FDB_WORLDS_H
#define FDB_WORLDS_H

#include <stddef.h>
#include <stdint.h>

#include "fdb.h"

typedef enum { WP_RANDOM = 0, WP_CLUSTERED = 1, WP_INDEGREE = 2 } WorldsPattern;

typedef struct {
  const float *data;        /* n * dim, record i has ID i */
  size_t n;
  uint32_t dim;
  FdbOptions opt;
  const uint32_t *del;      /* IDs to delete, in this order */
  size_t n_del;
  FdbDeleteMode mode;
  const float *queries;     /* nq * dim (the evaluation set) */
  size_t nq;
  size_t k;
  /* REBUILD mode only. 0: every deletion goes through fdb_delete (a full
   * rebuild each time). S > 0: the first S deletions go through fdb_delete
   * and are timed (per_delete_ms); the rest are revoked, then ONE
   * fdb_rebuild_live, then each slot is scrubbed. The end state is the
   * same canonical graph either way (it depends only on the live set;
   * graph_equal checks it), but S keeps large batches affordable. */
  size_t rebuild_sample;
} WorldsConfig;

typedef struct {
  size_t live;
  double recall_h, recall_c;          /* vs E, mean of |hit| / min(k, live) */
  double disagree_frac;               /* queries whose ordered IDs differ, H vs C */
  size_t score_diff_queries;          /* queries whose distances differ, H vs C */
  int graph_equal;                    /* fdb_graph_hash(H) == fdb_graph_hash(C) */
  uint64_t returned_deleted;          /* deleted IDs returned by H (must be 0) */
  uint64_t scored_revoked, scored_zeroed; /* deleted vectors read by H's evaluation searches */
  uint64_t fallback_h;                /* evaluation queries on H served by exact fallback */
  uint32_t unreachable_h;             /* LIVE records of H not reachable from the entry */
  uint64_t fallback_rebuilds;         /* repair deletes that fell back to rebuild */
  double build_ms;                    /* inserting all records into H */
  double mutate_ms;                   /* all deletions on H */
  double per_delete_ms;               /* mean time of one fdb_delete (sampled when batched) */
  int rebuild_batched;                /* 1 if the REBUILD shortcut above was used */
  double q_med_us, q_p95_us;          /* per-query time on H (after a warm-up pass) */
  double dist_per_query;              /* engine distance calls per evaluation query on H */
} WorldsResult;

double worlds_now_ms(void);

/* Choose the deletion set (EXPERIMENT_PROTOCOL.md 3): random (Fisher-Yates
 * with the seed), clustered (the records nearest an anchor record that the
 * seed picks, ties by ID), indegree (highest in-degree in a fresh build
 * first, ties by ID; the seed is not used). out needs room for n
 * IDs; *n_out = floor(fraction * n). WP_INDEGREE builds the graph and so
 * needs opt (others ignore it). */
FdbStatus worlds_pick(WorldsPattern p, double fraction, uint64_t seed, const float *data, size_t n, uint32_t dim,
                      const FdbOptions *opt, uint32_t *out, size_t *n_out);

FdbStatus worlds_run(const WorldsConfig *c, WorldsResult *r);

const char *worlds_mode_name(FdbDeleteMode m);
const char *worlds_pattern_name(WorldsPattern p);

#endif
