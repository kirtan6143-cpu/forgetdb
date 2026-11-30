/* repair.h - local graph repair after a release-mode delete (B).
 * The hook itself, fdb_repair_delete, is declared in fdb_internal.h. */
#ifndef FDB_REPAIR_H
#define FDB_REPAIR_H

#include "fdb_internal.h"

/* Count LIVE records that no path from the entry reaches (BFS over
 * outgoing edges; REVOKED nodes are passed through, as search does).
 * FDB_ERR_OOM if the queue cannot be allocated. Used by repair, by the
 * benchmark (unreachable_h column) and by tests. */
FdbStatus fdb_reachability(Fdb *db, uint32_t *unreachable_live);

#endif
