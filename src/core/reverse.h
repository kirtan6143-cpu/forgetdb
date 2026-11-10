/*
 * reverse.h - incoming-edge lists (K).
 *
 * Only graph.c may call these, from graph_add_edge and graph_remove_edge,
 * so that "v in out[u] iff u in in[v]" (invariant I1) always holds.
 */
#ifndef FDB_REVERSE_H
#define FDB_REVERSE_H

#include "fdb_internal.h"

/* Growable index list helpers (shared by graph.c and reverse.c). */
FdbStatus idxlist_reserve(FdbIdxList *l, uint32_t cap);
FdbStatus idxlist_push(FdbIdxList *l, uint32_t v);
long idxlist_find(const FdbIdxList *l, uint32_t v);   /* index or -1 */
void idxlist_free(FdbIdxList *l);

/* Record that u -> v exists (adds u to in[v]). */
FdbStatus rev_add(FdbNode *v_node, uint32_t u);
/* Forget that u -> v exists. FDB_ERR_INVARIANT if u was not in in[v]. */
FdbStatus rev_remove(FdbNode *v_node, uint32_t u);

#endif
