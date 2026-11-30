/*
 * delete.c - fdb_delete and the delete coordinator.
 *
 * Part 1 (K): argument checks and FDB_DEL_SOFT.
 * Part 2a (Friend A): replace delete_release() with the full coordinator
 * (docs/ARCHITECTURE.md section 4.4) and implement fdb_scrub_slot().
 */
#include <string.h>
#include <time.h>

#include "delete.h"
#include "fdb_internal.h"

/* ===================== Friend A starts here =====================
 *
 * Coordinator for FDB_DEL_REPAIR and FDB_DEL_REBUILD (ARCHITECTURE 4.4,
 * Part 2 Team Guide stop A5). The engine handle does not remember a
 * folder, so this function does the in-memory steps; the folder steps
 * (2, 5, 7, 8 below) are done around it by fdb_delete_in_folder
 * (src/storage/durable.c), which the `fdb delete DIR --id N --mode ...`
 * command calls. The full order, with who does each step:
 *   1. pause queries                  here (single-threaded v1: nothing to do)
 *   2. write pending.bin              fdb_delete_in_folder, BEFORE calling us
 *   3a. hide first: LIVE -> REVOKED   here (moves the entry point off the node,
 *                                     so repair's reachability check starts
 *                                     from a node that stays)
 *   3b. change the graph              here: REPAIR -> fdb_repair_delete (B);
 *                                     on failure ONE fdb_rebuild_live attempt,
 *                                     recorded in the trace. REBUILD ->
 *                                     fdb_rebuild_live (B)
 *   4. wipe the bytes in memory       here: fdb_scrub_slot
 *   6. validate                       here: fdb_check_invariants
 *   5. save the changed files         fdb_delete_in_folder (new generation)
 *   7. scan the saved files           fdb_delete_in_folder (persist_verify)
 *   8. record evidence, remove
 *      pending.bin                    fdb_delete_in_folder (events.bin)
 *   9. resume
 * (Validation runs before saving, so a broken graph is never written.)
 * Any failure returns the error, never FDB_OK. If the folder steps had
 * started, pending.bin stays, so the folder cannot be reopened until
 * `fdb recover` finishes or refuses the delete.
 *
 * Why the target's vector is never read once step 3 starts: it is REVOKED
 * and repair removes all its edges first (rebuild removes every edge), so
 * no search can reach it, and exact search never reads non-LIVE slots.
 *
 * `node` may be LIVE or REVOKED (a soft-deleted record being erased).
 */
static double now_ms(void) {
  struct timespec ts;
  if (timespec_get(&ts, TIME_UTC) != TIME_UTC) return 0.0;
  return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

/* the last release delete's trace and the handle it belongs to (see delete.h) */
static const Fdb *g_trace_db = NULL;
static FdbDeleteTrace g_trace;

FdbDeleteTrace fdb_last_delete(const Fdb *db) {
  FdbDeleteTrace none;
  if (db != NULL && db == g_trace_db) return g_trace;
  memset(&none, 0, sizeof none);
  return none;
}

static FdbStatus finish(const Fdb *db, FdbDeleteTrace *t, double t0, FdbStatus s) {
  t->total_ms = now_ms() - t0;
  t->ok = s == FDB_OK;
  g_trace = *t;
  g_trace_db = db;
  return s;
}

static FdbStatus delete_release(Fdb *db, uint32_t node, FdbDeleteMode mode) {
  FdbDeleteTrace t;
  double t0 = now_ms(), tp;
  FdbStatus s = FDB_OK;

  memset(&t, 0, sizeof t);
  /* 1. pause queries: nothing to do in a single-threaded v1 */

  /* 3a. hide it first (both modes) */
  if (db->nodes[node].state == FDB_NODE_LIVE && (s = fdbi_set_state(db, node, FDB_NODE_REVOKED)) != FDB_OK)
    return finish(db, &t, t0, s);

  /* 3b. change the graph */
  tp = now_ms();
  if (mode == FDB_DEL_REPAIR) {
    s = fdb_repair_delete(db, node);
    if (s != FDB_OK) {
      /* one canonical rebuild attempt, with the node isolated first */
      t.used_rebuild_fallback = 1;
      s = fdbi_clear_edges(db, node);
      if (s == FDB_OK) s = fdb_rebuild_live(db);
    }
  } else {
    s = fdb_rebuild_live(db);
  }
  t.mutate_ms = now_ms() - tp;
  if (s != FDB_OK) return finish(db, &t, t0, s); /* never FDB_OK on this path */

  /* 4. wipe the owned bytes in RAM (the node has no edges now) */
  tp = now_ms();
  s = fdb_scrub_slot(db, node);
  t.scrub_ms = now_ms() - tp;
  if (s != FDB_OK) return finish(db, &t, t0, s);

  /* 6. validate */
  tp = now_ms();
  s = fdb_check_invariants(db, NULL, 0);
  t.validate_ms = now_ms() - tp;
  /* 9. resume */
  return finish(db, &t, t0, s);
}

/* Wipe every engine-owned in-memory byte of a slot and mark it ZEROED.
 * The node must have no edges left (repair or rebuild removed them).
 * fdbi_set_state(.., ZEROED) calls vs_zero, which wipes the slot with
 * fdb_wipe (volatile stores the compiler cannot remove) and keeps counts
 * and the entry point right. v1 has no payload ranges. The wipe is then
 * checked, so a no-op wipe cannot report success. */
FdbStatus fdb_scrub_slot(Fdb *db, FdbSlot slot) {
  FdbStatus s;
  if (db == NULL || slot >= db->n_nodes) return FDB_ERR_BAD_ARG;
  if (db->nodes[slot].state == FDB_NODE_ZEROED) return FDB_ERR_ALREADY_DELETED;
  if (db->nodes[slot].out.len != 0 || db->nodes[slot].in.len != 0) return FDB_ERR_INVARIANT;
  if ((s = fdbi_set_state(db, slot, FDB_NODE_ZEROED)) != FDB_OK) return s;
  if (!vs_slot_is_zero(&db->vs, slot)) return FDB_ERR_INVARIANT;
  return FDB_OK;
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
