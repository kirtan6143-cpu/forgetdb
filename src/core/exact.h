/* exact.h - brute-force top-k over LIVE slots: the answer key (K). */
#ifndef FDB_EXACT_H
#define FDB_EXACT_H

#include "fdb_internal.h"

/* Scans every LIVE node, keeps the k smallest by (distance, id) in a
 * bounded max-heap, writes them in ascending order. Never reads REVOKED
 * or ZEROED slots. */
FdbStatus exact_topk(Fdb *db, const float *q, size_t k, Hit *hits, size_t *count);

#endif
