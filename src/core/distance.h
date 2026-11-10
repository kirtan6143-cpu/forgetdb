/* distance.h - squared Euclidean distance (K). */
#ifndef FDB_DISTANCE_H
#define FDB_DISTANCE_H

#include <stdint.h>

/* Sum of (a[i]-b[i])^2, accumulated in double for stable results.
 * No square root: ranking by squared distance equals ranking by distance. */
double fdb_l2sq(const float *a, const float *b, uint32_t dim);

/* 1 if every component is finite (no NaN, no Inf), else 0. */
int fdb_vec_is_finite(const float *v, uint32_t dim);

#endif
