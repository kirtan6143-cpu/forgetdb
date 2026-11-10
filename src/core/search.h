/*
 * search.h - beam search over the graph (K).
 *
 * Two heaps: a min-heap frontier (what to expand next) and a bounded
 * max-heap best set (the ef closest seen so far). A generation-stamped
 * visited array avoids clearing O(N) memory per query.
 */
#ifndef FDB_SEARCH_H
#define FDB_SEARCH_H

#include "fdb_internal.h"

/* Beam search from db->entry with beam width ef (>= 1).
 * Writes up to ef items to out (room for ef) in ascending (dist, id) order
 * and sets *n. Items may be LIVE or REVOKED (soft-deleted nodes still
 * route the search; reading them is counted in scored_revoked). ZEROED
 * nodes are never read. No entry point -> *n = 0, FDB_OK. */
FdbStatus search_beam(Fdb *db, const float *q, size_t ef, FdbHeapItem *out, size_t *n);

/* Same, but start from node `start` instead of the entry point (start must
 * exist and not be ZEROED, else FDB_ERR_BAD_ARG). For repair code that
 * needs to search from somewhere other than the entry. */
FdbStatus search_beam_from(Fdb *db, const float *q, size_t ef, uint32_t start,
                           FdbHeapItem *out, size_t *n);

/* Public-search core: top-k LIVE results. Widens the beam (doubling) until
 * min(k, live_count) LIVE results are found; if the whole reachable graph
 * is not enough, answers with exact search and counts
 * exact_fallback_queries. */
FdbStatus search_topk(Fdb *db, const float *q, size_t k, Hit *hits, size_t *count);

#endif
