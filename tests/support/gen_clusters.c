/* gen_clusters.c - deterministic clustered test data (K). */
#include "gen_clusters.h"

#include <stdlib.h>

static uint64_t sm(uint64_t *s) {
  uint64_t z = (*s += 0x9E3779B97F4A7C15ULL);
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
  return z ^ (z >> 31);
}
static double u01(uint64_t *s) { return (double)(sm(s) >> 11) / 9007199254740992.0; }

float *gen_clusters(uint64_t seed, uint64_t stream, size_t n_points, uint32_t dim,
                    uint32_t n_clusters, float spread) {
  uint64_t cs = seed, ps = seed ^ (0xD1B54A32D192ED03ULL * (stream + 1));
  float *centres, *pts;
  size_t i, c;
  uint32_t d;
  int t;
  if (n_clusters == 0 || dim == 0) return NULL;
  if (n_points > SIZE_MAX / dim / sizeof(float)) return NULL;
  centres = (float *)malloc((size_t)n_clusters * dim * sizeof(float));
  pts = (float *)malloc((n_points ? n_points : 1) * dim * sizeof(float));
  if (centres == NULL || pts == NULL) {
    free(centres);
    free(pts);
    return NULL;
  }
  for (i = 0; i < (size_t)n_clusters * dim; i++) centres[i] = (float)(u01(&cs) * 20.0 - 10.0);
  for (i = 0; i < n_points; i++) {
    c = (size_t)(sm(&ps) % n_clusters);
    for (d = 0; d < dim; d++) {
      double g = 0.0;
      for (t = 0; t < 12; t++) g += u01(&ps);
      pts[i * dim + d] = (float)(centres[c * dim + d] + (g - 6.0) * spread);
    }
  }
  free(centres);
  return pts;
}
