/* recovery.h - reopen after an interrupted release delete (Friend A, A8).
 * Procedure: docs/FORMAT.md section 6. CLI: `fdb recover DIR`. */
#ifndef FDB_RECOVERY_H
#define FDB_RECOVERY_H

#include <stddef.h>

#include "fdb.h"

/* Finish an interrupted release delete in a database folder, or refuse.
 *   FDB_OK          recovered (or nothing to do: no pending.bin); msg says which
 *   other           refused; pending.bin stays, so the folder stays blocked,
 *                   and msg names the file and the check that failed
 * Recovery erases the record named in pending.bin (its slot is written as
 * zeros whatever vectors.bin held), rebuilds the graph from LIVE records,
 * writes a new generation, re-scans it, logs an event (mode 3) and only
 * then removes pending.bin. */
FdbStatus fdb_recover(const char *dir, char *msg, size_t cap);

#endif
