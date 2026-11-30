/* durable.c - a release delete with its folder steps (Friend A, stop A5).
 * See durable.h and the step list above delete_release in delete.c. */
#include "durable.h"

#include <string.h>
#include <time.h>

#include "fdb_path.h"
#include "persist.h"

static double now_ms(void) {
  struct timespec ts;
  if (timespec_get(&ts, TIME_UTC) != TIME_UTC) return 0.0;
  return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

/* the handle must belong to the folder: same record count and dimension
 * as meta.bin (a cheap check; meta.bin is 96 bytes) */
static int folder_matches(const Fdb *db, const char *dir) {
  uint32_t n, dim;
  if (persist_read_shape(dir, &n, &dim) != FDB_OK) return 0;
  return n == db->n_nodes && dim == db->opt.dim;
}

FdbStatus fdb_delete_in_folder(Fdb *db, const char *dir, FdbId id, FdbDeleteMode mode, FdbFolderTrace *t) {
  FdbFolderTrace local;
  PendingIntent p;
  PersistDigests dg;
  FdbEvent ev;
  uint32_t node;
  uint64_t live_before, gen;
  double t0 = now_ms(), tp;
  char msg[256];
  FdbStatus s;

  if (t == NULL) t = &local;
  memset(t, 0, sizeof *t);
  if (db == NULL || dir == NULL || (mode != FDB_DEL_REPAIR && mode != FDB_DEL_REBUILD)) return FDB_ERR_BAD_ARG;
  if (!fdb_path_has_marker(dir, FDB_DIR_DATABASE)) return FDB_ERR_PATH_REJECTED;
  /* someone else's interrupted delete: refuse, change nothing */
  if (persist_file_exists(dir, "pending.bin")) return FDB_ERR_DIRTY_STATE;
  /* errors that need no intent: nothing is written for them */
  if ((s = fdbi_find(db, id, &node)) != FDB_OK) return s;
  if (db->nodes[node].state == FDB_NODE_ZEROED) return FDB_ERR_ALREADY_DELETED;
  if (!folder_matches(db, dir)) return FDB_ERR_BAD_ARG; /* the handle does not belong to this folder */
  live_before = db->live_count;

  /* 2. the intent, before anything changes */
  tp = now_ms();
  persist_remove_leftover_tmp(dir);
  gen = persist_disk_generation(dir);
  if (gen == UINT64_MAX) return FDB_ERR_BAD_FORMAT;
  gen++;
  p.target_id = id;
  p.target_slot = node;
  p.mode = (uint32_t)mode;
  p.base_generation = gen - 1;
  p.new_generation = gen;
  s = pending_write(dir, &p);
  t->write_ms += now_ms() - tp;
  if (s != FDB_OK) return s; /* if only the folder sync failed, pending.bin blocks the folder: fail closed */

  /* 3, 4, 6. the coordinator, in memory */
  s = fdb_delete(db, id, mode);
  t->mem = fdb_last_delete(db);
  if (s != FDB_OK) return s;

  /* 5. the new generation */
  tp = now_ms();
  s = persist_write_all(db, dir, gen, &dg);
  t->write_ms += now_ms() - tp;
  if (s != FDB_OK) return s;
  t->generation = gen;

  /* 7. scan what was written */
  tp = now_ms();
  s = persist_verify(db, dir, gen, msg, sizeof msg);
  t->scan_ms = now_ms() - tp;
  if (s != FDB_OK) return s;

  /* 8. evidence, then the intent is done */
  tp = now_ms();
  memset(&ev, 0, sizeof ev);
  ev.generation = gen;
  ev.mode = (uint32_t)mode;
  ev.outcome = (uint32_t)t->mem.used_rebuild_fallback;
  ev.live_before = live_before;
  ev.live_after = db->live_count;
  ev.zeroed_after = db->zeroed_count;
  ev.scrubbed_bytes = vs_slot_bytes(&db->vs);
  ev.dg = dg;
  s = events_append(dir, &ev);
  if (s == FDB_OK) s = pending_clear(dir);
  t->write_ms += now_ms() - tp;
  if (s != FDB_OK) return s;

  /* 9. resume */
  t->total_ms = now_ms() - t0;
  return FDB_OK;
}
