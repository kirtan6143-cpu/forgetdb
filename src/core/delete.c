/*
 * delete.c - fdb_delete and the delete coordinator.
 *
 * Part 1 (K): argument checks and FDB_DEL_SOFT.
 * Part 2a (Friend A): replace delete_release() with the full coordinator
 * (docs/ARCHITECTURE.md section 4.4) and implement fdb_scrub_slot().
 */
#include "fdb_internal.h"

/* ===================== Friend A starts here =====================
 *
 * Coordinator for FDB_DEL_REPAIR and FDB_DEL_REBUILD. Required order:
 *   1. pause queries (v1: single-threaded, so nothing to do)
 *   2. persist revocation intent to pending.bin (needs fdb_save layout)
 *   3. mutate: mode REPAIR -> fdb_repair_delete(db, slot)   (Friend B)
 *              mode REBUILD -> if the node is LIVE, mark it REVOKED first
 *                              (fdbi_set_state; an already REVOKED node is
 *                              skipped), then fdb_rebuild_live(db) (Friend B)
 *      on repair failure: one fdb_rebuild_live attempt; if still failing,
 *      return the error (or a labelled exact fallback; never hide it)
 *   4. scrub owned ranges in RAM: fdb_scrub_slot(db, slot)
 *   5. write the changed state to the files (atomic replace)
 *   6. validate: fdb_check_invariants must return FDB_OK
 *   7. scan the files (fdb-audit logic)
 *   8. commit evidence (events.bin, receipt if built), clear pending.bin
 *   9. resume
 * Any I/O, format or audit failure: BLOCKED. Return the error, never FDB_OK.
 *
 * `node` may be LIVE or REVOKED (a soft-deleted record being erased).
 * Until then this returns FDB_ERR_UNIMPLEMENTED and changes NOTHING.
 */
static FdbStatus delete_release(Fdb *db, uint32_t node, FdbDeleteMode mode) {
  (void)db;
  (void)node;
  (void)mode;
  return FDB_ERR_UNIMPLEMENTED;
}

/* Wipe every engine-owned in-memory byte of a slot and mark it ZEROED.
 * Expected implementation: check the node has no edges, then
 * fdbi_set_state(db, node, FDB_NODE_ZEROED) (which calls vs_zero ->
 * fdb_wipe), plus any payload range once payloads exist. */
FdbStatus fdb_scrub_slot(Fdb *db, FdbSlot slot) {
  (void)db;
  (void)slot;
  return FDB_ERR_UNIMPLEMENTED;
}
/* ===================== Friend A ends here ======================= */

FdbStatus fdb_delete(Fdb *db, FdbId id, FdbDeleteMode mode) {
  uint32_t node;
  FdbStatus s;
  if (db == NULL) return FDB_ERR_BAD_ARG;
  if (mode != FDB_DEL_SOFT && mode != FDB_DEL_REPAIR && mode != FDB_DEL_REBUILD)
    return FDB_ERR_BAD_ARG;
  s = fdbi_find(db, id, &node);
  if (s != FDB_OK) return s;
  /* ZEROED: already erased. REVOKED: soft-deleting again is a repeat, but a
   * release-mode delete of a soft-deleted record is allowed (that is how a
   * soft-deleted record finally gets erased). */
  if (db->nodes[node].state == FDB_NODE_ZEROED) return FDB_ERR_ALREADY_DELETED;
  if (db->nodes[node].state == FDB_NODE_REVOKED && mode == FDB_DEL_SOFT)
    return FDB_ERR_ALREADY_DELETED;
  if (mode == FDB_DEL_SOFT) {
    /* Baseline: hide from results, keep bytes and edges. Searches may still
     * read this vector; each read is counted in scored_revoked. */
    return fdbi_set_state(db, node, FDB_NODE_REVOKED);
  }
  return delete_release(db, node, mode);
}
