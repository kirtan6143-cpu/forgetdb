/*
 * graph.h - single-layer proximity graph (K).
 * This is NOT HNSW: there is one layer and a fixed entry point.
 */
#ifndef FDB_GRAPH_H
#define FDB_GRAPH_H

#include "fdb_internal.h"

/* The only two functions that change edge lists (invariant I2).
 * add: u != v, both exist, neither ZEROED, edge not present yet. */
FdbStatus graph_add_edge(Fdb *db, uint32_t u, uint32_t v);
/* remove: FDB_ERR_NOT_FOUND if u->v does not exist. */
FdbStatus graph_remove_edge(Fdb *db, uint32_t u, uint32_t v);
int graph_has_edge(const Fdb *db, uint32_t u, uint32_t v);

/* Check I1, endpoint rules (no edge touches a ZEROED node), the degree
 * bound, self-loops and duplicate edges. Problems go into rep. */
void graph_check(const Fdb *db, FdbReport *rep);

#endif
