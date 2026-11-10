/* test_soft_delete.c - the honest baseline (K). Step 6, gate G8, check V9.
 * Soft delete hides a record from results, but its bytes stay in memory
 * and searches near it still read it (scored_revoked > 0). That leak is
 * exactly what Part 2's release modes must remove. */
#include "test_util.h"

#include "fdb_internal.h"
#include "gen_clusters.h"

#define N 1000
#define DIM 16

int main(void) {
  FdbOptions o = tu_opts(DIM);
  Fdb *db = NULL;
  float *data = gen_clusters(4242, 0, N, DIM, 10, 3.0f);
  Hit h[10];
  size_t n, i;
  FdbStats st;
  const FdbId victim = 1500 + 123; /* record at index 123 */
  const float *vq;
  uint32_t node;
  uint64_t hash_before;
  char rep[1024];
  REQUIRE(data != NULL);
  CHECK_STATUS(fdb_create(&o, &db), FDB_OK);
  REQUIRE(db != NULL);
  for (i = 0; i < N; i++) CHECK_STATUS(fdb_insert(db, (FdbId)(1500 + i), data + i * DIM), FDB_OK);
  vq = data + 123 * DIM;

  /* before: the record is its own nearest neighbour */
  CHECK_STATUS(fdb_search(db, vq, 10, h, &n), FDB_OK);
  CHECK(n == 10 && h[0].id == victim && h[0].distance == 0.0);

  hash_before = fdb_graph_hash(db);
  CHECK_STATUS(fdb_delete(db, victim, FDB_DEL_SOFT), FDB_OK);

  /* output safety: gone from graph search and from exact search */
  fdb_stats_reset(db);
  CHECK_STATUS(fdb_search(db, vq, 10, h, &n), FDB_OK);
  CHECK(n == 10);
  for (i = 0; i < n; i++) CHECK(h[i].id != victim);
  CHECK_STATUS(fdb_stats(db, &st), FDB_OK);
  /* traversal: the search near the record still READ the deleted vector */
  printf("soft delete: hidden from results; search near it read the revoked vector %llu time(s)\n",
         (unsigned long long)st.scored_revoked);
  CHECK(st.scored_revoked > 0);   /* G8: the baseline is honest about its leak */
  CHECK(st.scored_zeroed == 0);   /* I4 */
  CHECK(st.live_count == N - 1 && st.revoked_count == 1 && st.zeroed_count == 0);
  CHECK_STATUS(fdb_search_exact(db, vq, 10, h, &n), FDB_OK);
  for (i = 0; i < n; i++) CHECK(h[i].id != victim);

  /* the ghost: bytes and edges are still there (Part 2 must fix this) */
  CHECK_STATUS(fdbi_find(db, victim, &node), FDB_OK);
  CHECK(db->nodes[node].state == FDB_NODE_REVOKED);
  CHECK(!vs_slot_is_zero(&db->vs, db->nodes[node].slot));
  CHECK(db->nodes[node].out.len > 0);
  {
    const float *raw = vs_read(&db->vs, db->nodes[node].slot, NULL);
    CHECK(raw != NULL && memcmp(raw, vq, DIM * sizeof(float)) == 0);
  }
  /* the fingerprint covers LIVE nodes only, so it changed */
  CHECK(fdb_graph_hash(db) != hash_before);

  /* error cases */
  CHECK_STATUS(fdb_delete(db, victim, FDB_DEL_SOFT), FDB_ERR_ALREADY_DELETED);
  CHECK_STATUS(fdb_delete(db, 999999, FDB_DEL_SOFT), FDB_ERR_NOT_FOUND);
  CHECK_STATUS(fdb_delete(NULL, victim, FDB_DEL_SOFT), FDB_ERR_BAD_ARG);
  CHECK_STATUS(fdb_delete(db, 1500, (FdbDeleteMode)99), FDB_ERR_BAD_ARG);
  CHECK_STATUS(fdb_insert(db, victim, vq), FDB_ERR_DUP_ID); /* tombstone keeps the ID in v1 */
  CHECK_STATUS(fdb_stats(db, &st), FDB_OK);
  CHECK(st.live_count == N - 1 && st.revoked_count == 1); /* repeated delete changed nothing */

  /* deleting the entry point moves the entry to the next LIVE node */
  CHECK(db->entry == 0);
  CHECK_STATUS(fdb_delete(db, 1500, FDB_DEL_SOFT), FDB_OK);
  CHECK(db->entry == 1);
  CHECK_STATUS(fdb_search(db, data, 10, h, &n), FDB_OK);
  CHECK(n == 10);
  for (i = 0; i < n; i++) CHECK(h[i].id != 1500 && h[i].id != victim);

  /* inserts after soft deletes still work and keep the invariants */
  {
    float v[DIM];
    for (i = 0; i < DIM; i++) v[i] = 0.25f * (float)i;
    CHECK_STATUS(fdb_insert(db, 77777, v), FDB_OK);
    CHECK_STATUS(fdb_search(db, v, 1, h, &n), FDB_OK);
    CHECK(n == 1 && h[0].id == 77777);
  }
  CHECK_STATUS(fdb_check_invariants(db, rep, sizeof rep), FDB_OK);

  fdb_close(db);
  free(data);
  return tu_finish("test_soft_delete");
}
