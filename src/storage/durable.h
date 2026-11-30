/* durable.h - a release delete with its folder steps (Friend A, stop A5).
 *
 * Part 2 Team Guide, stop A5: "Steps 2, 5, 7 and 8 need a folder. The
 * engine handle does not remember one, so in v1 do them in the fdb
 * command-line program (open, write pending.bin, call fdb_delete, save,
 * run the audit, remove pending.bin)." This is that sequence, as one
 * function, so that `fdb delete`, fdb-bench and the tests all run the same
 * code. The folder is always passed in; nothing is stored in the handle. */
#ifndef FDB_DURABLE_H
#define FDB_DURABLE_H

#include "delete.h"
#include "fdb_internal.h"

typedef struct {
  FdbDeleteTrace mem;   /* the coordinator's in-memory phases (fdb_last_delete) */
  double write_ms;      /* pending.bin + the new generation + events.bin + clearing pending.bin */
  double scan_ms;       /* persist_verify: re-reading the written files */
  double total_ms;      /* the whole call */
  uint64_t generation;  /* the generation written */
} FdbFolderTrace;

/* Release-delete record `id` from `db`, which must have been opened from
 * (or last saved to) `dir`, and make the change durable:
 *   check the record exists and is not erased (nothing written otherwise)
 *   -> write pending.bin -> fdb_delete(db, id, mode) (the coordinator)
 *   -> write a new generation -> scan it (persist_verify)
 *   -> append to events.bin -> remove pending.bin.
 * mode must be FDB_DEL_REPAIR or FDB_DEL_REBUILD (a soft delete is
 * fdb_delete + fdb_save). On any failure after pending.bin was written the
 * error is returned and pending.bin stays: fdb_open and fdb_save refuse the
 * folder until fdb_recover runs, and the caller should close `db`.
 * t may be NULL. */
FdbStatus fdb_delete_in_folder(Fdb *db, const char *dir, FdbId id, FdbDeleteMode mode, FdbFolderTrace *t);

#endif
