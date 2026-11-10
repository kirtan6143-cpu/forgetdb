/* test_stubs.c - Part 2 functions return FDB_ERR_UNIMPLEMENTED until they
 * are replaced, and calling them changes NOTHING (K). Gate G9, check V10.
 *
 * When a friend finishes a function, they set its flag in
 * tests/support/stub_status.h to 1; this test then skips it and their own
 * tests (test_persist, test_rebuild, test_repair, ...) take over. */
#include "test_util.h"

#include "fdb_internal.h"
#include "gen_clusters.h"
#include "stub_status.h"

#define N 200
#define DIM 8

/* Fingerprint of EVERYTHING: every node (any state), both edge lists in
 * order, the map size, counts, entry, next_seq, and every vector byte.
 * (Second review: the old snapshot used fdb_graph_hash, which ignores
 * non-LIVE nodes, so a stub could wipe a soft-deleted record unnoticed.) */
typedef struct { uint64_t h; } Snapshot;

static uint64_t mix(uint64_t h, uint64_t x) { return (h ^ x) * 1099511628211ULL; }

static void snap(Fdb *db, Snapshot *s) {
  uint64_t h = 1469598103934665603ULL;
  uint32_t u, i;
  size_t b, nbytes = db->vs.count * db->vs.dim * sizeof(float);
  const unsigned char *bytes = (const unsigned char *)db->vs.data;
  h = mix(h, db->n_nodes); h = mix(h, db->entry); h = mix(h, db->next_seq);
  h = mix(h, db->map.len); h = mix(h, db->live_count); h = mix(h, db->revoked_count);
  h = mix(h, db->zeroed_count); h = mix(h, db->vs.count);
  for (u = 0; u < db->n_nodes; u++) {
    const FdbNode *n = &db->nodes[u];
    h = mix(h, n->id); h = mix(h, n->insertion_seq); h = mix(h, n->state); h = mix(h, n->slot);
    h = mix(h, db->vs.state[u]);
    h = mix(h, n->out.len);
    for (i = 0; i < n->out.len; i++) h = mix(h, n->out.items[i]);
    h = mix(h, n->in.len);
    for (i = 0; i < n->in.len; i++) h = mix(h, n->in.items[i]);
  }
  for (b = 0; b < nbytes; b++) h = mix(h, bytes[b]);
  s->h = h;
}

static int same(Fdb *db, const Snapshot *a) {
  Snapshot b;
  snap(db, &b);
  return a->h == b.h;
}

int main(void) {
  FdbOptions o = tu_opts(DIM);
  Fdb *db = NULL, *opened = (Fdb *)&o; /* non-NULL on purpose: must be cleared */
  float *data = gen_clusters(1, 0, N, DIM, 4, 2.0f);
  Snapshot s0;
  size_t i;
  int checked = 0;
  REQUIRE(data != NULL);
  REQUIRE(fdb_create(&o, &db) == FDB_OK);
  for (i = 0; i < N; i++) REQUIRE(fdb_insert(db, (FdbId)i, data + i * DIM) == FDB_OK);
  snap(db, &s0);

#if !FDB_IMPL_SAVE_OPEN
  CHECK_STATUS(fdb_save(db, "build/tmp"), FDB_ERR_UNIMPLEMENTED);
  CHECK_STATUS(fdb_open("build/tmp", &opened), FDB_ERR_UNIMPLEMENTED);
  CHECK(opened == NULL); /* output pointer cleared on failure */
  CHECK(same(db, &s0));
  checked += 2;
#endif
#if !FDB_IMPL_SCRUB_SLOT
  CHECK_STATUS(fdb_scrub_slot(db, 5), FDB_ERR_UNIMPLEMENTED);
  CHECK(same(db, &s0));
  CHECK(!vs_slot_is_zero(&db->vs, 5));
  checked++;
#endif
#if !FDB_IMPL_REPAIR
  CHECK_STATUS(fdb_repair_delete(db, 5), FDB_ERR_UNIMPLEMENTED);
  CHECK(same(db, &s0));
  checked++;
#endif
#if !FDB_IMPL_REBUILD
  CHECK_STATUS(fdb_rebuild_live(db), FDB_ERR_UNIMPLEMENTED);
  CHECK(same(db, &s0));
  checked++;
#endif
#if !FDB_IMPL_COORDINATOR
  /* release-mode delete must refuse without touching the record */
  CHECK_STATUS(fdb_delete(db, 5, FDB_DEL_REPAIR), FDB_ERR_UNIMPLEMENTED);
  CHECK_STATUS(fdb_delete(db, 5, FDB_DEL_REBUILD), FDB_ERR_UNIMPLEMENTED);
  CHECK(same(db, &s0));
  CHECK(db->nodes[5].state == FDB_NODE_LIVE);
  /* argument checks still come first */
  CHECK_STATUS(fdb_delete(db, 424242, FDB_DEL_REPAIR), FDB_ERR_NOT_FOUND);
  checked += 2;
#endif
#if !FDB_IMPL_COORDINATOR
  /* a soft-deleted record may still be erased later: the release-mode
   * delete reaches the coordinator (stub) instead of ALREADY_DELETED */
  CHECK_STATUS(fdb_delete(db, 7, FDB_DEL_SOFT), FDB_OK);
  snap(db, &s0);
  CHECK_STATUS(fdb_delete(db, 7, FDB_DEL_REPAIR), FDB_ERR_UNIMPLEMENTED);
  CHECK_STATUS(fdb_delete(db, 7, FDB_DEL_REBUILD), FDB_ERR_UNIMPLEMENTED);
  CHECK_STATUS(fdb_delete(db, 7, FDB_DEL_SOFT), FDB_ERR_ALREADY_DELETED);
  CHECK(same(db, &s0));
  CHECK(db->nodes[7].state == FDB_NODE_REVOKED);
#endif
  (void)opened; /* unused once save/open is implemented */
  (void)same;   /* unused once every flag is 1 */
  CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
  printf("stub functions still unimplemented and side-effect free: %d\n", checked);
  fdb_close(db);
  free(data);
  return tu_finish("test_stubs");
}
