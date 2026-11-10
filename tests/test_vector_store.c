/* test_vector_store.c - distance, vector store, checked accessor and exact
 * search against hand-calculated fixtures (K). Step 2; invariant I7. */
#include "test_util.h"

#include <math.h>

#include "distance.h"
#include "fdb_wipe.h"
#include "vector_store.h"

static void test_distance(void) {
  const float a[3] = {1.0f, 2.0f, 3.0f};
  const float b[3] = {4.0f, 6.0f, 3.0f};
  const float z[3] = {0.0f, 0.0f, 0.0f};
  float bad[3] = {1.0f, 0.0f, 0.0f};
  /* (1-4)^2 + (2-6)^2 + 0 = 9 + 16 = 25, by hand */
  CHECK(fdb_l2sq(a, b, 3) == 25.0);
  CHECK(fdb_l2sq(b, a, 3) == 25.0);
  CHECK(fdb_l2sq(a, a, 3) == 0.0);
  /* 1 + 4 + 9 = 14 */
  CHECK(fdb_l2sq(a, z, 3) == 14.0);
  CHECK(fdb_vec_is_finite(a, 3));
  bad[1] = (float)NAN;
  CHECK(!fdb_vec_is_finite(bad, 3));
  bad[1] = (float)INFINITY;
  CHECK(!fdb_vec_is_finite(bad, 3));
  bad[1] = -(float)INFINITY;
  CHECK(!fdb_vec_is_finite(bad, 3));
}

static void test_wipe(void) {
  unsigned char buf[37];
  memset(buf, 0xAB, sizeof buf);
  CHECK(!fdb_is_zero(buf, sizeof buf));
  fdb_wipe(buf, sizeof buf);
  CHECK(fdb_is_zero(buf, sizeof buf));
  fdb_wipe(NULL, 10); /* must not crash */
}

static void test_store(void) {
  FdbVectorStore vs;
  FdbStats ctr;
  FdbSlot s0, s1, s2, s;
  const float v0[4] = {1, 2, 3, 4}, v1[4] = {5, 6, 7, 8}, v2[4] = {-1, -2, -3, -4};
  float copy[4];
  const float *r;
  unsigned char le[16];
  size_t i;

  /* a store that was never set up (dim 0) refuses to grow instead of
   * dividing by zero (found by clang --analyze) */
  {
    FdbVectorStore raw;
    FdbSlot sl;
    const float one[1] = {1.0f};
    memset(&raw, 0, sizeof raw);
    CHECK_STATUS(vs_reserve(&raw, 10), FDB_ERR_BAD_DIM);
    CHECK_STATUS(vs_append(&raw, one, &sl), FDB_ERR_BAD_DIM);
    CHECK(raw.data == NULL && raw.count == 0);
  }
  CHECK_STATUS(vs_init(&vs, 0), FDB_ERR_BAD_DIM);
  CHECK_STATUS(vs_init(&vs, 70000), FDB_ERR_BAD_DIM);
  CHECK_STATUS(vs_init(&vs, 4), FDB_OK);
  memset(&ctr, 0, sizeof ctr);

  /* the store copies: changing the caller's array later changes nothing */
  memcpy(copy, v0, sizeof copy);
  CHECK_STATUS(vs_append(&vs, copy, &s0), FDB_OK);
  copy[0] = 99.0f;
  CHECK_STATUS(vs_append(&vs, v1, &s1), FDB_OK);
  CHECK_STATUS(vs_append(&vs, v2, &s2), FDB_OK);
  CHECK(s0 == 0 && s1 == 1 && s2 == 2);
  CHECK(vs_slot_bytes(&vs) == 16);

  /* LIVE: readable, not counted */
  r = vs_read(&vs, s0, &ctr);
  CHECK(r != NULL && r[0] == 1.0f && r[3] == 4.0f);
  CHECK(ctr.scored_revoked == 0 && ctr.scored_zeroed == 0);
  CHECK(vs_state(&vs, s0) == FDB_NODE_LIVE);

  /* REVOKED: still readable (soft-delete baseline) but every read counted */
  CHECK_STATUS(vs_revoke(&vs, s1), FDB_OK);
  CHECK_STATUS(vs_revoke(&vs, s1), FDB_ERR_ALREADY_DELETED);
  r = vs_read(&vs, s1, &ctr);
  CHECK(r != NULL && r[0] == 5.0f);
  r = vs_read(&vs, s1, &ctr);
  CHECK(r != NULL && r[0] == 5.0f);
  CHECK(ctr.scored_revoked == 2);
  CHECK(!vs_slot_is_zero(&vs, s1)); /* the ghost: bytes still there */

  /* ZEROED: bytes wiped, read refused and counted */
  CHECK_STATUS(vs_zero(&vs, s1), FDB_OK);
  CHECK(vs_slot_is_zero(&vs, s1));
  r = vs_read(&vs, s1, &ctr);
  CHECK(r == NULL);
  CHECK(ctr.scored_zeroed == 1);
  CHECK(ctr.scored_revoked == 2);
  CHECK_STATUS(vs_zero(&vs, s1), FDB_ERR_ALREADY_DELETED);
  CHECK_STATUS(vs_revoke(&vs, s1), FDB_ERR_ALREADY_DELETED);
  CHECK_STATUS(vs_zero(&vs, s2), FDB_OK); /* LIVE -> ZEROED directly */
  CHECK(vs_slot_is_zero(&vs, s2));

  /* out of range */
  CHECK(vs_read(&vs, 77, &ctr) == NULL);
  CHECK_STATUS(vs_revoke(&vs, 77), FDB_ERR_BAD_ARG);

  /* the neighbour of a zeroed slot is untouched */
  r = vs_read(&vs, s0, &ctr);
  CHECK(r != NULL && r[0] == 1.0f && r[1] == 2.0f && r[2] == 3.0f && r[3] == 4.0f);

  /* little-endian encoding for Friend A: 1.0f = 0x3F800000 -> 00 00 80 3F */
  CHECK_STATUS(vs_encode_slot_le(&vs, s0, le), FDB_OK);
  CHECK(le[0] == 0x00 && le[1] == 0x00 && le[2] == 0x80 && le[3] == 0x3F);
  /* 2.0f = 0x40000000 */
  CHECK(le[4] == 0x00 && le[5] == 0x00 && le[6] == 0x00 && le[7] == 0x40);
  CHECK_STATUS(vs_encode_slot_le(&vs, s1, le), FDB_OK);
  CHECK(fdb_is_zero(le, sizeof le)); /* ZEROED encodes as zeros */
  CHECK_STATUS(vs_encode_slot_le(&vs, s0, le), FDB_OK);
  CHECK_STATUS(vs_append_le(&vs, le, &s), FDB_OK);
  r = vs_read(&vs, s, &ctr);
  CHECK(r != NULL && r[0] == 1.0f && r[3] == 4.0f);
  /* a corrupt file must not inject NaN or Inf: 0x7FC00000 is NaN, 0x7F800000 is +Inf */
  {
    size_t before = vs.count;
    unsigned char bad[16];
    memset(bad, 0, sizeof bad);
    bad[8] = 0x00; bad[9] = 0x00; bad[10] = 0xC0; bad[11] = 0x7F;
    CHECK_STATUS(vs_append_le(&vs, bad, &s), FDB_ERR_BAD_FORMAT);
    bad[10] = 0x80;
    CHECK_STATUS(vs_append_le(&vs, bad, &s), FDB_ERR_BAD_FORMAT);
    CHECK(vs.count == before);
  }

  /* growth keeps old contents */
  for (i = 0; i < 100; i++) {
    float v[4];
    v[0] = (float)i; v[1] = v[2] = v[3] = 0.5f;
    CHECK_STATUS(vs_append(&vs, v, &s), FDB_OK);
  }
  r = vs_read(&vs, s0, &ctr);
  CHECK(r != NULL && r[2] == 3.0f);
  r = vs_read(&vs, (FdbSlot)(s - 1), &ctr);
  CHECK(r != NULL && r[0] == 98.0f);
  CHECK(vs_slot_is_zero(&vs, s1));

  /* pop_last undoes an append */
  {
    size_t before = vs.count;
    vs_pop_last(&vs);
    CHECK(vs.count == before - 1);
  }
  vs_free(&vs);
}

/* Exact search on a hand-made 2-D set. Points and squared distances to
 * the query (0,0), worked out by hand:
 *   id 10 (3,4)  -> 25      id 11 (1,1)  -> 2      id 12 (-2,0) -> 4
 *   id 13 (0,-1) -> 1       id 14 (1,1)  -> 2 (tie with 11: smaller id first)
 * Expected top-3: 13 (1), 11 (2), 14 (2). */
static void test_exact_fixture(void) {
  FdbOptions o = tu_opts(2);
  Fdb *db = NULL;
  const float p10[2] = {3, 4}, p11[2] = {1, 1}, p12[2] = {-2, 0}, p13[2] = {0, -1}, p14[2] = {1, 1};
  const float q[2] = {0, 0};
  Hit h[8];
  size_t n = 99;
  CHECK_STATUS(fdb_create(&o, &db), FDB_OK);
  REQUIRE(db != NULL);
  CHECK_STATUS(fdb_insert(db, 10, p10), FDB_OK);
  CHECK_STATUS(fdb_insert(db, 11, p11), FDB_OK);
  CHECK_STATUS(fdb_insert(db, 12, p12), FDB_OK);
  CHECK_STATUS(fdb_insert(db, 13, p13), FDB_OK);
  CHECK_STATUS(fdb_insert(db, 14, p14), FDB_OK); /* equal vector, different ID: allowed */

  CHECK_STATUS(fdb_search_exact(db, q, 3, h, &n), FDB_OK);
  CHECK(n == 3);
  CHECK(h[0].id == 13 && h[0].distance == 1.0);
  CHECK(h[1].id == 11 && h[1].distance == 2.0);
  CHECK(h[2].id == 14 && h[2].distance == 2.0);

  /* k larger than the set: everything, sorted */
  CHECK_STATUS(fdb_search_exact(db, q, 8, h, &n), FDB_OK);
  CHECK(n == 5);
  CHECK(h[3].id == 12 && h[3].distance == 4.0);
  CHECK(h[4].id == 10 && h[4].distance == 25.0);

  /* k = 0 */
  CHECK_STATUS(fdb_search_exact(db, q, 0, NULL, &n), FDB_OK);
  CHECK(n == 0);

  /* exact search never reads a soft-deleted slot */
  fdb_stats_reset(db);
  CHECK_STATUS(fdb_delete(db, 13, FDB_DEL_SOFT), FDB_OK);
  CHECK_STATUS(fdb_search_exact(db, q, 3, h, &n), FDB_OK);
  CHECK(n == 3 && h[0].id == 11 && h[1].id == 14 && h[2].id == 12);
  {
    FdbStats st;
    CHECK_STATUS(fdb_stats(db, &st), FDB_OK);
    CHECK(st.scored_revoked == 0);
    CHECK(st.distance_calls == 4);
    CHECK(st.live_count == 4 && st.revoked_count == 1 && st.zeroed_count == 0);
  }
  fdb_close(db);
}

static void test_status_names(void) {
  int s, k;
  for (s = FDB_OK; s <= FDB_ERR_UNIMPLEMENTED; s++) {
    const char *a = fdb_status_name((FdbStatus)s);
    CHECK(strncmp(a, "FDB_", 4) == 0 && strcmp(a, "FDB_STATUS_UNKNOWN") != 0);
    for (k = FDB_OK; k < s; k++) CHECK(strcmp(a, fdb_status_name((FdbStatus)k)) != 0);
  }
  CHECK(strcmp(fdb_status_name(FDB_ERR_DUP_ID), "FDB_ERR_DUP_ID") == 0);
  CHECK(strcmp(fdb_status_name((FdbStatus)99), "FDB_STATUS_UNKNOWN") == 0);
}

int main(void) {
  test_status_names();
  test_distance();
  test_wipe();
  test_store();
  test_exact_fixture();
  return tu_finish("test_vector_store");
}
