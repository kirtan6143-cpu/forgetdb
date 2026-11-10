/* hashmap.c - open addressing, linear probing (K). */
#include "hashmap.h"
#include "fdb_alloc.h"

#include <stdlib.h>
#include <string.h>

/* splitmix64 finaliser: spreads nearby IDs (1, 2, 3, ...) across the table */
static uint64_t mix(uint64_t x) {
  x ^= x >> 30;
  x *= 0xbf58476d1ce4e5b9ULL;
  x ^= x >> 27;
  x *= 0x94d049bb133111ebULL;
  x ^= x >> 31;
  return x;
}

static int too_full(size_t len, size_t cap) { return len * 10 > cap * 7; }

static FdbStatus alloc_table(FdbHashMap *t, size_t cap) {
  memset(t, 0, sizeof *t);
  if (cap > SIZE_MAX / sizeof(uint64_t)) return FDB_ERR_OOM;
  t->keys = (uint64_t *)fdb_calloc(cap, sizeof(uint64_t));
  t->vals = (uint32_t *)fdb_calloc(cap, sizeof(uint32_t));
  t->used = (uint8_t *)fdb_calloc(cap, 1);
  if (t->keys == NULL || t->vals == NULL || t->used == NULL) {
    hm_free(t);
    return FDB_ERR_OOM;
  }
  t->cap = cap;
  return FDB_OK;
}

FdbStatus hm_init(FdbHashMap *m, size_t initial_cap) {
  size_t cap = 16;
  if (m == NULL) return FDB_ERR_BAD_ARG;
  while (cap < initial_cap) {
    if (cap > SIZE_MAX / 2) return FDB_ERR_OOM;
    cap *= 2;
  }
  return alloc_table(m, cap);
}

void hm_free(FdbHashMap *m) {
  if (m == NULL) return;
  free(m->keys);
  free(m->vals);
  free(m->used);
  memset(m, 0, sizeof *m);
}

static size_t find_slot(const FdbHashMap *m, uint64_t key, int *found) {
  size_t mask = m->cap - 1;
  size_t i = (size_t)(mix(key) & mask);
  for (;;) {
    if (!m->used[i]) { *found = 0; return i; }
    if (m->keys[i] == key) { *found = 1; return i; }
    i = (i + 1) & mask;
  }
}

int hm_get(const FdbHashMap *m, uint64_t key, uint32_t *val_out) {
  int found;
  size_t i;
  if (m == NULL || m->cap == 0) return 0;
  i = find_slot(m, key, &found);
  if (found && val_out != NULL) *val_out = m->vals[i];
  return found;
}

static FdbStatus grow_to(FdbHashMap *m, size_t new_cap) {
  FdbHashMap t;
  size_t i;
  FdbStatus s = alloc_table(&t, new_cap);
  if (s != FDB_OK) return s;
  for (i = 0; i < m->cap; i++) {
    if (m->used[i]) {
      int found;
      size_t j = find_slot(&t, m->keys[i], &found);
      t.used[j] = 1;
      t.keys[j] = m->keys[i];
      t.vals[j] = m->vals[i];
      t.len++;
    }
  }
  hm_free(m);
  *m = t;
  return FDB_OK;
}

FdbStatus hm_reserve(FdbHashMap *m, size_t n_entries) {
  size_t cap;
  if (m == NULL) return FDB_ERR_BAD_ARG;
  if (m->len > SIZE_MAX - n_entries) return FDB_ERR_OOM;
  /* too_full() multiplies by 10: refuse sizes where that would overflow */
  if (m->len + n_entries > SIZE_MAX / 10) return FDB_ERR_OOM;
  cap = m->cap ? m->cap : 16; /* a zeroed (never initialised) map grows from 16 */
  while (too_full(m->len + n_entries, cap)) {
    if (cap > SIZE_MAX / 20) return FDB_ERR_OOM; /* keeps len*10 from overflowing */
    cap *= 2;
  }
  return (cap == m->cap && m->cap != 0) ? FDB_OK : grow_to(m, cap);
}

FdbStatus hm_put(FdbHashMap *m, uint64_t key, uint32_t val) {
  int found;
  size_t i;
  FdbStatus s;
  if (m == NULL) return FDB_ERR_BAD_ARG;
  if (hm_get(m, key, NULL)) return FDB_ERR_DUP_ID;
  s = hm_reserve(m, 1);
  if (s != FDB_OK) return s;
  i = find_slot(m, key, &found);
  m->used[i] = 1;
  m->keys[i] = key;
  m->vals[i] = val;
  m->len++;
  return FDB_OK;
}

FdbStatus hm_remove(FdbHashMap *m, uint64_t key) {
  int found;
  size_t mask, i, j;
  if (m == NULL || m->cap == 0) return FDB_ERR_NOT_FOUND;
  i = find_slot(m, key, &found);
  if (!found) return FDB_ERR_NOT_FOUND;
  mask = m->cap - 1;
  /* backward-shift deletion: pull later entries of the same probe run back */
  m->used[i] = 0;
  j = i;
  for (;;) {
    size_t home;
    j = (j + 1) & mask;
    if (!m->used[j]) break;
    home = (size_t)(mix(m->keys[j]) & mask);
    /* entry at j may move to i only if i lies cyclically in [home, j) */
    if ((j > i && (home <= i || home > j)) || (j < i && (home <= i && home > j))) {
      m->keys[i] = m->keys[j];
      m->vals[i] = m->vals[j];
      m->used[i] = 1;
      m->used[j] = 0;
      i = j;
    }
  }
  m->len--;
  return FDB_OK;
}
