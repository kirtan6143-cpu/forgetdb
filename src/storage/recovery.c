/*
 * recovery.c - reopen after an interrupted release delete (Friend A, A8).
 *
 * While pending.bin exists, fdb_open refuses with FDB_ERR_DIRTY_STATE and
 * fdb_save refuses to overwrite the folder. fdb_recover either completes
 * the deletion or refuses with a precise message; it never reports
 * success for a state it did not write and re-check (docs/FORMAT.md 4).
 *
 * Why this is safe whatever moment the crash happened at:
 *   - the intent names the record (ID and slot) and was written BEFORE
 *     anything changed;
 *   - the four main files may be from the old generation, the new one, or
 *     a mix (crash between renames). Recovery does not trust edges.bin at
 *     all, and forces the target's slot to zero whatever vectors.bin says,
 *     so all that is needed from the old files is the list of records,
 *     their states and the other records' vectors, which a release delete
 *     never changes;
 *   - the graph is rebuilt canonically from the LIVE records, then written
 *     as a generation newer than anything found, re-scanned and logged;
 *     pending.bin is removed last.
 */
#include "recovery.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "fdb_internal.h"
#include "fdb_path.h"
#include "persist.h"

static void say(char *msg, size_t cap, const char *fmt, ...) {
  va_list ap;
  if (msg == NULL || cap == 0) return;
  va_start(ap, fmt);
  (void)vsnprintf(msg, cap, fmt, ap);
  va_end(ap);
}

FdbStatus fdb_recover(const char *dir, char *msg, size_t cap) {
  PendingIntent p;
  Fdb *db = NULL;
  PersistDigests dg;
  FdbEvent ev;
  char why[256];
  uint64_t gen;
  FdbStatus s;

  if (msg != NULL && cap > 0) msg[0] = '\0';
  if (dir == NULL) return FDB_ERR_BAD_ARG;
  if (!fdb_path_has_marker(dir, FDB_DIR_DATABASE)) {
    say(msg, cap, "%s is not a ForgetDB database folder", dir);
    return FDB_ERR_PATH_REJECTED;
  }
  s = pending_read(dir, &p);
  if (s == FDB_ERR_NOT_FOUND) {
    say(msg, cap, "nothing to recover: no pending.bin in %s", dir);
    return FDB_OK;
  }
  if (s != FDB_OK) {
    say(msg, cap, "refused: pending.bin is damaged (%s), so the record being deleted is unknown; "
                  "the folder stays blocked (restore it from a backup or inspect it by hand)", fdb_status_name(s));
    return s;
  }

  /* records and vectors, with the target forced to ZEROED; edges are not loaded */
  s = persist_load(dir, PERSIST_RECOVER, p.target_slot, &db, why, sizeof why);
  if (s != FDB_OK) {
    say(msg, cap, "refused: %s (%s); pending.bin kept, the folder stays blocked", why[0] ? why : "cannot load", fdb_status_name(s));
    return s;
  }
  if (p.target_slot >= db->n_nodes || db->nodes[p.target_slot].id != p.target_id) {
    say(msg, cap, "refused: pending.bin names id %llu at slot %u, but nodes.bin has %s there; pending.bin kept",
        (unsigned long long)p.target_id, p.target_slot, p.target_slot >= db->n_nodes ? "no record" : "another id");
    fdb_close(db);
    return FDB_ERR_BAD_FORMAT;
  }

  /* canonical rebuild from LIVE records, then the usual checks */
  if ((s = fdb_rebuild_live(db)) != FDB_OK || (s = fdb_check_invariants(db, why, sizeof why)) != FDB_OK) {
    say(msg, cap, "refused: rebuild or invariant check failed (%s); pending.bin kept", fdb_status_name(s));
    fdb_close(db);
    return s;
  }

  /* a generation newer than anything that may be on disk */
  gen = db->generation > p.new_generation ? db->generation : p.new_generation;
  if (gen == UINT64_MAX) {
    fdb_close(db);
    return FDB_ERR_BAD_FORMAT;
  }
  gen++;
  persist_remove_leftover_tmp(dir);
  if ((s = persist_write_all(db, dir, gen, &dg)) != FDB_OK) {
    say(msg, cap, "refused: writing the recovered state failed (%s); pending.bin kept", fdb_status_name(s));
    fdb_close(db);
    return s;
  }
  if ((s = persist_verify(db, dir, gen, why, sizeof why)) != FDB_OK) {
    say(msg, cap, "refused: the recovered files did not pass the scan: %s; pending.bin kept", why);
    fdb_close(db);
    return s;
  }
  memset(&ev, 0, sizeof ev);
  ev.generation = gen;
  ev.mode = FDB_EVENT_MODE_RECOVERY;
  ev.outcome = 0;
  ev.live_before = db->live_count; /* not known for an interrupted delete: recorded as the count after */
  ev.live_after = db->live_count;
  ev.zeroed_after = db->zeroed_count;
  ev.scrubbed_bytes = vs_slot_bytes(&db->vs);
  ev.dg = dg;
  if ((s = events_append(dir, &ev)) != FDB_OK || (s = pending_clear(dir)) != FDB_OK) {
    say(msg, cap, "refused: logging or clearing the intent failed (%s)", fdb_status_name(s));
    fdb_close(db);
    return s;
  }
  say(msg, cap, "recovered: record id %llu (slot %u) erased, graph rebuilt from %llu live records, generation %llu",
      (unsigned long long)p.target_id, p.target_slot, (unsigned long long)db->live_count, (unsigned long long)gen);
  fdb_close(db);
  return FDB_OK;
}
