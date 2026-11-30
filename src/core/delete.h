/* delete.h - what the release-delete coordinator reports (Friend A).
 *
 * The coordinator (delete_release in delete.c) is called through
 * fdb_delete(db, id, FDB_DEL_REPAIR or FDB_DEL_REBUILD) and works in
 * memory only: the engine handle does not remember a folder (Part 2 Team
 * Guide, stop A5). Writing the files around it is done by
 * fdb_delete_in_folder (src/storage/durable.h), which the `fdb delete`
 * command calls.
 *
 * struct Fdb (Kirtan's fdb_internal.h) is not changed for this: the trace
 * of the last release delete is kept here, next to the coordinator, with
 * the handle it belongs to. v1 is single-threaded, so one slot is enough. */
#ifndef FDB_DELETE_H
#define FDB_DELETE_H

#include "fdb_internal.h"

/* Wall-clock phases of a release delete, in milliseconds (timespec_get). */
typedef struct {
  double mutate_ms;          /* repair or rebuild (plus the fallback rebuild, if any) */
  double scrub_ms;           /* fdb_scrub_slot: wiping the slot in RAM */
  double validate_ms;        /* fdb_check_invariants */
  double total_ms;           /* the whole fdb_delete call */
  int used_rebuild_fallback; /* 1 if repair failed and a rebuild finished the job */
  int ok;                    /* 1 if the delete returned FDB_OK */
} FdbDeleteTrace;

/* The trace of the last release-mode fdb_delete on this handle, or all
 * zeros if there was none (or the last one was on another handle). */
FdbDeleteTrace fdb_last_delete(const Fdb *db);

#endif
