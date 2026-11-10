/*
 * hashmap.h - external ID -> node index (K).
 *
 * Open addressing with linear probing; capacity is a power of two and the
 * table grows when it is more than 70% full. Removal uses backward-shift
 * deletion, so no tombstone markers are needed. (In v1 deleted records keep
 * their ID in the map as a tombstone; removal exists for insert rollback.)
 */
#ifndef FDB_HASHMAP_H
#define FDB_HASHMAP_H

#include <stddef.h>
#include <stdint.h>
#include "fdb.h"

typedef struct {
  uint64_t *keys;
  uint32_t *vals;
  uint8_t *used;
  size_t cap;   /* power of two */
  size_t len;
} FdbHashMap;

FdbStatus hm_init(FdbHashMap *m, size_t initial_cap);
void hm_free(FdbHashMap *m);
int hm_get(const FdbHashMap *m, uint64_t key, uint32_t *val_out); /* 1 if found */
FdbStatus hm_put(FdbHashMap *m, uint64_t key, uint32_t val);      /* FDB_ERR_DUP_ID if present */
FdbStatus hm_remove(FdbHashMap *m, uint64_t key);                 /* FDB_ERR_NOT_FOUND if absent */
FdbStatus hm_reserve(FdbHashMap *m, size_t n_entries);  /* afterwards n puts cannot fail with OOM */

#endif
