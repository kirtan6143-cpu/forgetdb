/*
 * repair.c - local repair (Friend B). STUB in Part 1.
 *
 * Contract (docs/ARCHITECTURE.md, task B3):
 *   - input: the slot of a node that is being deleted (state LIVE or
 *     REVOKED; the coordinator decides when it becomes ZEROED);
 *   - copy in[x] and out[x] BEFORE mutating (graph_remove_edge changes them);
 *   - remove every edge touching x (graph_remove_edge only, invariant I2);
 *   - for each former in-neighbour p, reconnect from LIVE candidates
 *     (e.g. x's former out-neighbours plus a beam search from p), keeping
 *     out-degree <= M (graph_add_edge only);
 *   - check reachability from the entry by BFS over LIVE nodes;
 *   - leave fdb_check_invariants() returning FDB_OK.
 * Useful helpers: fdbi_dist_to_node, fdbi_clear_edges, search_beam
 * (search.h), graph_add_edge / graph_remove_edge (graph.h).
 */
#include "repair.h"

FdbStatus fdb_repair_delete(Fdb *db, FdbSlot revoked_slot) {
  (void)db;
  (void)revoked_slot;
  return FDB_ERR_UNIMPLEMENTED;
}
