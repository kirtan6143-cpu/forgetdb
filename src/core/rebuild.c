/*
 * rebuild.c - canonical rebuild (Friend B, task B2).
 *
 * Contract (docs/ARCHITECTURE.md, task B2):
 *   - remove EVERY edge (fdbi_clear_edges on each node); never copy old edges;
 *   - then, for each LIVE node in index order (= insertion order), call
 *     fdbi_link_node(db, node). Because the entry is the lowest LIVE node
 *     and unlinked nodes have no edges, this reproduces exactly what
 *     inserting only the LIVE records would have built;
 *   - REVOKED and ZEROED nodes end with no edges;
 *   - acceptance: fdb_graph_hash equals that of a fresh database built by
 *     inserting only the LIVE records in the same order, same options
 *     (tests/test_rebuild.c).
 *
 * Why it equals the "never inserted" build: when node u is linked, the
 * graph contains exactly the edges that LIVE nodes 0..u-1 built among
 * themselves, and the same entry point (lowest LIVE node). A fresh insert of
 * the same records in the same order sees the same graph at that moment,
 * runs the same deterministic beam search and diversity rule, and so makes
 * the same choices. Deleted nodes have no edges, so no search can reach or
 * read them (scored_revoked and scored_zeroed stay 0).
 *
 * Failure: fdbi_link_node returns FDB_ERR_OOM before it changes any edge,
 * but earlier nodes are already linked, so a failed rebuild leaves a
 * smaller but consistent graph (invariants hold; some LIVE nodes have no
 * edges yet). The error is returned; the coordinator never reports
 * success for it. Calling fdb_rebuild_live again starts from scratch.
 *
 * Cost: one fresh insertion per LIVE record, i.e. a full build.
 */
#include "rebuild.h"

FdbStatus fdb_rebuild_live(Fdb *db) {
  uint32_t u;
  FdbStatus s;
  if (db == NULL) return FDB_ERR_BAD_ARG;
  /* 1. forget the old graph completely (never copy old edges) */
  for (u = 0; u < db->n_nodes; u++) {
    s = fdbi_clear_edges(db, u);
    if (s != FDB_OK) return s; /* only if I1 was already broken */
  }
  /* 2. the entry is the lowest LIVE node (fdbi_set_state keeps it right,
   * recomputing costs one pass and makes the rebuild self-contained) */
  fdbi_update_entry(db);
  /* 3. link every LIVE node in insertion order, exactly as fdb_insert does */
  for (u = 0; u < db->n_nodes; u++) {
    if (db->nodes[u].state != FDB_NODE_LIVE) continue;
    s = fdbi_link_node(db, u);
    if (s != FDB_OK) return s;
  }
  return FDB_OK;
}
