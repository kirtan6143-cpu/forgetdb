/* test_hashmap.c - collisions, resize, absent and duplicate IDs, removal (K).
 * Step 3. Compared against a plain array reference. */
#include "test_util.h"

#include "hashmap.h"

#define N_KEYS 5000

static void test_basic(void) {
  FdbHashMap m;
  uint32_t v = 0;
  CHECK_STATUS(hm_init(&m, 0), FDB_OK);
  CHECK(!hm_get(&m, 0, &v));
  CHECK_STATUS(hm_put(&m, 0, 7), FDB_OK); /* key 0 is a valid ID */
  CHECK(hm_get(&m, 0, &v) && v == 7);
  CHECK_STATUS(hm_put(&m, 0, 8), FDB_ERR_DUP_ID);
  CHECK(hm_get(&m, 0, &v) && v == 7);     /* duplicate did not overwrite */
  CHECK_STATUS(hm_put(&m, UINT64_MAX, 9), FDB_OK);
  CHECK(hm_get(&m, UINT64_MAX, &v) && v == 9);
  CHECK(m.len == 2);
  CHECK_STATUS(hm_remove(&m, 12345), FDB_ERR_NOT_FOUND);
  CHECK_STATUS(hm_remove(&m, 0), FDB_OK);
  CHECK(!hm_get(&m, 0, NULL));
  CHECK(m.len == 1);
  hm_free(&m);
}

/* Keys that are multiples of the table size used to collide in naive
 * "key % cap" maps; the mixer must spread them, and correctness must hold
 * regardless. */
static void test_random_vs_reference(void) {
  FdbHashMap m;
  uint64_t *keys = (uint64_t *)malloc(N_KEYS * sizeof *keys);
  int *present = (int *)calloc(N_KEYS, sizeof *present);
  TuRng r = {2024};
  size_t i, round, len = 0;
  REQUIRE(keys != NULL && present != NULL);
  CHECK_STATUS(hm_init(&m, 4), FDB_OK);
  for (i = 0; i < N_KEYS; i++) keys[i] = (i % 2) ? (uint64_t)i * 1024u : tu_next(&r);
  for (round = 0; round < 40000; round++) {
    size_t k = (size_t)tu_below(&r, N_KEYS);
    uint32_t v;
    switch (tu_below(&r, 3)) {
      case 0:
        if (present[k]) CHECK_STATUS(hm_put(&m, keys[k], (uint32_t)k), FDB_ERR_DUP_ID);
        else { CHECK_STATUS(hm_put(&m, keys[k], (uint32_t)k), FDB_OK); present[k] = 1; len++; }
        break;
      case 1:
        if (present[k]) { CHECK_STATUS(hm_remove(&m, keys[k]), FDB_OK); present[k] = 0; len--; }
        else CHECK_STATUS(hm_remove(&m, keys[k]), FDB_ERR_NOT_FOUND);
        break;
      default:
        if (present[k]) CHECK(hm_get(&m, keys[k], &v) && v == (uint32_t)k);
        else CHECK(!hm_get(&m, keys[k], &v));
        break;
    }
  }
  CHECK(m.len == len);
  /* full sweep at the end: every key agrees with the reference */
  for (i = 0; i < N_KEYS; i++) {
    uint32_t v;
    int got = hm_get(&m, keys[i], &v);
    CHECK(got == present[i]);
    if (got) CHECK(v == (uint32_t)i);
  }
  CHECK(m.len * 10 <= m.cap * 7); /* load factor kept */
  hm_free(&m);
  free(keys);
  free(present);
}

static void test_reserve(void) {
  FdbHashMap m;
  size_t cap, i;
  /* a request so large that len * 10 would overflow is refused, and the
   * map is unchanged (ChatGPT review finding) */
  CHECK_STATUS(hm_init(&m, 16), FDB_OK);
  CHECK_STATUS(hm_put(&m, 7, 1), FDB_OK);
  CHECK_STATUS(hm_reserve(&m, SIZE_MAX / 10 + 1), FDB_ERR_OOM);
  CHECK_STATUS(hm_reserve(&m, SIZE_MAX - 3), FDB_ERR_OOM);
  CHECK(m.cap == 16 && m.len == 1 && hm_get(&m, 7, NULL));
  hm_free(&m);
  CHECK_STATUS(hm_init(&m, 1000), FDB_OK);
  CHECK(m.cap == 1024); /* rounded up to a power of two */
  hm_free(&m);
  CHECK_STATUS(hm_init(&m, 16), FDB_OK);
  CHECK_STATUS(hm_reserve(&m, 1000), FDB_OK);
  cap = m.cap;
  for (i = 0; i < 1000; i++) CHECK_STATUS(hm_put(&m, i, (uint32_t)i), FDB_OK);
  CHECK(m.cap == cap); /* no growth needed after reserve */
  hm_free(&m);
}

/* Review finding: put into a zeroed map used to loop forever. */
static void test_zeroed_map(void) {
  FdbHashMap m;
  uint32_t v = 0;
  memset(&m, 0, sizeof m);
  CHECK(!hm_get(&m, 5, &v));
  CHECK_STATUS(hm_remove(&m, 5), FDB_ERR_NOT_FOUND);
  CHECK_STATUS(hm_put(&m, 5, 9), FDB_OK);
  CHECK(hm_get(&m, 5, &v) && v == 9);
  hm_free(&m);
}

int main(void) {
  test_basic();
  test_zeroed_map();
  test_random_vs_reference();
  test_reserve();
  return tu_finish("test_hashmap");
}
