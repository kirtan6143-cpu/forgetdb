/*
 * delete.c - fdb_delete and the delete coordinator.
 *
 * Part 1 (K): argument checks and FDB_DEL_SOFT.
 * Part 2a (Friend A): replace delete_release() with the full coordinator
 * (docs/ARCHITECTURE.md section 4.4) and implement fdb_scrub_slot().
 */
#include <string.h>
#include <time.h>

#include "fdb_internal.h"
#include "persist.h"

/* ===================== Friend A starts here =====================
 *
 * Coordinator for FDB_DEL_REPAIR and FDB_DEL_REBUILD (ARCHITECTURE 4.4).
 * Order, as implemented below:
 *   1. pause queries (v1: single-threaded, so nothing to do)
 *   2. persist revocation intent to pending.bin (atomic replace + folder sync)
 *   3. mutate: REPAIR  -> fdb_repair_delete(db, slot)                (Friend B)
 *              REBUILD -> mark the node REVOKED if it is LIVE, then
 *                         fdb_rebuild_live(db)                      (Friend B)
 *      on repair failure: one rebuild attempt (the node is isolated first);
 *      the trace records that the fallback was used; if the rebuild fails
 *      too, the error is returned
 *   4. scrub owned ranges in RAM: fdb_scrub_slot(db, slot)
 *   5. validate: fdb_check_invariants must return FDB_OK
 *      (moved BEFORE writing, so a broken graph is never written)
 *   6. write the changed state as a new generation (atomic replace)
 *   7. scan the written files (persist_verify: re-read with checksums; the
 *      ZEROED slot is zero on disk, files equal memory, no leftover .tmp)
 *   8. commit evidence: append to events.bin, then remove pending.bin
 *   9. resume
 * Any I/O, format, invariant or scan failure: the handle is BLOCKED
 * (db->blocked = 1: fdb_save and fdb_delete refuse) and the error is
 * returned, never FDB_OK. If pending.bin was written it stays, so the
 * folder cannot be reopened until `fdb recover` finishes or refuses.
 *
 * A database that was never saved or opened (db->dir empty) has no files:
 * steps 2, 6, 7 and 8 are skipped and the delete is in memory only.
 *
 * Why the target's vector is never read after step 3 starts: repair (and
 * the fallback) first revokes the node and removes all its edges, so no
 * search can reach it; rebuild clears every edge before linking LIVE
 * nodes only; exact search never reads non-LIVE slots. So even a search on
 * a blocked handle keeps output and traversal safety (only quality may
 * suffer, and the exact fallback covers that).
 *
 * `node` may be LIVE or REVOKED (a soft-deleted record being erased).
 */
static double now_ms(void) {
  struct timespec ts;
  if (timespec_get(&ts, TIME_UTC) != TIME_UTC) return 0.0;
  return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static FdbStatus blocked_fail(Fdb *db, FdbDeleteTrace *t, double t0, FdbStatus s) {
  db->blocked = 1;
  t->total_ms = now_ms() - t0;
  db->last_delete = *t;
  return s == FDB_OK ? FDB_ERR_INVARIANT : s; /* never report success on this path */
}

static FdbStatus delete_release(Fdb *db, uint32_t node, FdbDeleteMode mode) {
  FdbDeleteTrace t;
  double t0 = now_ms(), tp;
  int bound = db->dir[0] != '\0';
  uint64_t live_before = db->live_count, new_gen = 0;
  FdbStatus s;
  char msg[256];

  memset(&t, 0, sizeof t);
  if (db->blocked) return FDB_ERR_DIRTY_STATE;

  /* 1. pause queries: nothing to do in a single-threaded v1 */

  /* 2. revocation intent, before anything changes */
  if (bound) {
    PendingIntent p;
    uint64_t disk;
    tp = now_ms();
    if (persist_file_exists(db->dir, "pending.bin")) return FDB_ERR_DIRTY_STATE; /* someone else's interrupted delete */
    persist_remove_leftover_tmp(db->dir);
    disk = persist_disk_generation(db->dir);
    new_gen = (disk > db->generation ? disk : db->generation);
    if (new_gen == UINT64_MAX) return FDB_ERR_BAD_FORMAT;
    new_gen++;
    p.target_id = db->nodes[node].id;
    p.target_slot = node;
    p.mode = (uint32_t)mode;
    p.base_generation = db->generation;
    p.new_generation = new_gen;
    s = pending_write(db->dir, &p);
    t.write_ms += now_ms() - tp;
    if (s != FDB_OK) {
      /* if the intent reached the folder (only the folder sync failed), the
       * folder is blocked on disk: block the handle too */
      if (persist_file_exists(db->dir, "pending.bin")) return blocked_fail(db, &t, t0, s);
      return s; /* nothing changed anywhere */
    }
  }

  /* 3. mutate the graph */
  tp = now_ms();
  if (mode == FDB_DEL_REPAIR) {
    s = fdb_repair_delete(db, node);
    if (s != FDB_OK) {
      /* one canonical rebuild attempt, with the node isolated first */
      t.used_rebuild_fallback = 1;
      s = FDB_OK;
      if (db->nodes[node].state == FDB_NODE_LIVE) s = fdbi_set_state(db, node, FDB_NODE_REVOKED);
      if (s == FDB_OK) s = fdbi_clear_edges(db, node);
      if (s == FDB_OK) s = fdb_rebuild_live(db);
    }
  } else {
    s = FDB_OK;
    if (db->nodes[node].state == FDB_NODE_LIVE) s = fdbi_set_state(db, node, FDB_NODE_REVOKED);
    if (s == FDB_OK) s = fdb_rebuild_live(db);
  }
  t.mutate_ms = now_ms() - tp;
  if (s != FDB_OK) return blocked_fail(db, &t, t0, s);

  /* 4. scrub the owned bytes in RAM (the node has no edges now) */
  tp = now_ms();
  s = fdb_scrub_slot(db, node);
  t.scrub_ms = now_ms() - tp;
  if (s != FDB_OK) return blocked_fail(db, &t, t0, s);

  /* 5. validate before anything is written */
  tp = now_ms();
  s = fdb_check_invariants(db, NULL, 0);
  t.validate_ms = now_ms() - tp;
  if (s != FDB_OK) return blocked_fail(db, &t, t0, s);

  if (bound) {
    PersistDigests dg;
    FdbEvent ev;
    /* 6. write the new generation */
    tp = now_ms();
    s = persist_write_all(db, db->dir, new_gen, &dg);
    t.write_ms += now_ms() - tp;
    if (s != FDB_OK) return blocked_fail(db, &t, t0, s);
    db->generation = new_gen;
    /* 7. scan what was written */
    tp = now_ms();
    s = persist_verify(db, db->dir, new_gen, msg, sizeof msg);
    t.scan_ms = now_ms() - tp;
    if (s != FDB_OK) return blocked_fail(db, &t, t0, s);
    /* 8. evidence, then the intent is done */
    tp = now_ms();
    memset(&ev, 0, sizeof ev);
    ev.generation = new_gen;
    ev.mode = (uint32_t)mode;
    ev.outcome = (uint32_t)t.used_rebuild_fallback;
    ev.live_before = live_before;
    ev.live_after = db->live_count;
    ev.zeroed_after = db->zeroed_count;
    ev.scrubbed_bytes = vs_slot_bytes(&db->vs);
    ev.dg = dg;
    s = events_append(db->dir, &ev);
    if (s == FDB_OK) s = pending_clear(db->dir);
    t.write_ms += now_ms() - tp;
    if (s != FDB_OK) return blocked_fail(db, &t, t0, s);
  }

  /* 9. resume */
  t.total_ms = now_ms() - t0;
  db->last_delete = t;
  return FDB_OK;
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
