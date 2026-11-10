/* distance.c - squared Euclidean distance (K). */
#include "distance.h"

#include <math.h>

double fdb_l2sq(const float *a, const float *b, uint32_t dim) {
  double s = 0.0;
  uint32_t i;
  for (i = 0; i < dim; i++) {
    double d = (double)a[i] - (double)b[i];
    s += d * d;
  }
  return s;
}

int fdb_vec_is_finite(const float *v, uint32_t dim) {
  uint32_t i;
  for (i = 0; i < dim; i++)
    if (!isfinite(v[i])) return 0;
  return 1;
}
