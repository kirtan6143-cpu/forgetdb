/*
 * rebuild.c - canonical rebuild (Friend B). STUB in Part 1.
 *
 * Contract (docs/ARCHITECTURE.md, task B2):
 *   - remove EVERY edge (fdbi_clear_edges on each node); never copy old edges;
 *   - then, for each LIVE node in index order (= insertion order), call
 *     fdbi_link_node(db, node). Because the entry is the lowest LIVE node
 *     and unlinked nodes have no edges, this reproduces exactly what
 *     inserting only the LIVE records would have built;
 *   - REVOKED and ZEROED nodes end with no edges;
 *   - acceptance: fdb_graph_hash equals that of a fresh database built by
 *     inserting only the LIVE records in the same order, same options.
 * Watch out: fdbi_link_node returns FDB_ERR_OOM before changing edges, but
 * a rebuild that fails halfway leaves a partial graph; report the error.
 */
#include "rebuild.h"

FdbStatus fdb_rebuild_live(Fdb *db) {
  (void)db;
  return FDB_ERR_UNIMPLEMENTED;
}
