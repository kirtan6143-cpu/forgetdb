/* persist.h - save and reopen a database folder (Friend A, task A3).
 * fdb_save and fdb_open are declared in include/fdb.h; these are the
 * internal helpers they share with fdb_delete_in_folder (durable.c) and
 * recovery (recovery.c). Layout: docs/FORMAT.md. */
#ifndef FDB_PERSIST_H
#define FDB_PERSIST_H

#include "fdb_internal.h"

/* FNV-1a 64 digests (the checksum fields) of the files a save wrote. */
typedef struct {
  uint64_t vectors, nodes, edges, meta;
} PersistDigests;

/* The revocation intent in pending.bin (FORMAT.md 2.5). */
typedef struct {
  FdbId target_id;
  uint32_t target_slot;
  uint32_t mode;             /* FDB_DEL_REPAIR or FDB_DEL_REBUILD */
  uint64_t base_generation;  /* on disk when the intent was written */
  uint64_t new_generation;   /* the generation the delete is writing */
} PendingIntent;

/* One record of events.bin (FORMAT.md 2.6). sequence is filled in by
 * events_append. */
#define FDB_EVENT_MODE_RECOVERY 3u
typedef struct {
  uint64_t sequence, generation;
  uint32_t mode, outcome;
  uint64_t live_before, live_after, zeroed_after, scrubbed_bytes;
  PersistDigests dg;
} FdbEvent;

/* Make dir usable as a database folder: already marked as a database, or
 * new (created with a marker), or empty (marked). Anything else is refused. */
FdbStatus persist_prepare_dir(const char *dir);

/* Remove any leftover "<name>.tmp" (from a crash during an earlier write)
 * for every allowlisted file: such a file may hold an old copy of a vector.
 * Best effort; called before the coordinator and fdb_save write. */
void persist_remove_leftover_tmp(const char *dir);

/* 1 if dir holds a file with this allowlisted name (no other checks). */
int persist_file_exists(const char *dir, const char *name);

/* Record count and dimension from a fully checked meta.bin. */
FdbStatus persist_read_shape(const char *dir, uint32_t *n, uint32_t *dim);

/* Generation in meta.bin's header, or 0 if it cannot be read. */
uint64_t persist_disk_generation(const char *dir);

/* (The engine handle does not remember its folder: every function here
 * takes the folder explicitly. Part 2 Team Guide, stop A5.) */

/* Write vectors.bin, nodes.bin, edges.bin and meta.bin with this
 * generation: all four .tmp files first, then the four renames (meta.bin
 * last), then a folder sync. On failure before the renames, the old
 * files are untouched and the .tmp files are removed. dg may be NULL. */
FdbStatus persist_write_all(const Fdb *db, const char *dir, uint64_t generation, PersistDigests *dg);

/* Load a database folder. flags:
 *   0               normal open (all checks; pending.bin must be absent)
 *   PERSIST_RECOVER recovery: ignore pending.bin, skip edges.bin, accept
 *                   different generations, and restore node `zero_slot`
 *                   as ZEROED whatever vectors.bin holds there.
 * gen_out (may be NULL) gets meta.bin's generation (in recovery: the
 * newest generation among the files read).
 * msg (cap bytes, may be NULL) gets a one-line reason on failure. */
#define PERSIST_RECOVER 1u
FdbStatus persist_load(const char *dir, unsigned flags, uint32_t zero_slot, Fdb **out,
                       uint64_t *gen_out, char *msg, size_t cap);

/* The coordinator's own scan of what it just wrote (step 7). Re-reads
 * every main file from disk with full checksum and length checks and
 * confirms: all four have `generation`; the node states equal db's; every
 * ZEROED slot is zero bytes in vectors.bin; no edge touches a ZEROED node;
 * no leftover "<name>.tmp" exists. FDB_ERR_AUDIT_FAIL (or BAD_FORMAT/IO)
 * with a reason in msg otherwise. fdb-audit is the independent check. */
FdbStatus persist_verify(const Fdb *db, const char *dir, uint64_t generation, char *msg, size_t cap);

FdbStatus pending_write(const char *dir, const PendingIntent *p);
/* FDB_ERR_NOT_FOUND if there is no pending.bin, BAD_FORMAT if damaged. */
FdbStatus pending_read(const char *dir, PendingIntent *p);
FdbStatus pending_clear(const char *dir);

/* Append one event (atomic rewrite of events.bin). ev->sequence is set to
 * the number of events already in the file. */
FdbStatus events_append(const char *dir, FdbEvent *ev);
/* Number of events in events.bin (0 if absent); BAD_FORMAT if damaged. */
FdbStatus events_count(const char *dir, uint32_t *n);

#endif
