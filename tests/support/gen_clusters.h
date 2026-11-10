/* gen_clusters.h - tiny deterministic cluster generator for tests (K).
 *
 * Centres are uniform in [-10, 10]^dim; points are centre + noise, where
 * each noise component is (sum of 12 uniforms - 6) * spread, a close
 * approximation of a normal distribution that needs no maths library,
 * so the same seed gives the same floats on every machine.
 * This is test data, outside the engine boundary. */
#ifndef FDB_GEN_CLUSTERS_H
#define FDB_GEN_CLUSTERS_H

#include <stddef.h>
#include <stdint.h>

/* Returns malloc'd (n_points * dim) floats, or NULL on OOM.
 * stream picks independent point sets from the same centres: use
 * stream 0 for the data and stream 1 for queries. */
float *gen_clusters(uint64_t seed, uint64_t stream, size_t n_points, uint32_t dim,
                    uint32_t n_clusters, float spread);

#endif
