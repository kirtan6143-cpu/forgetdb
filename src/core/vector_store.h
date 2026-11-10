/*
 * vector_store.h - the ONLY place vector coordinates live (K).
 *
 * Slot i holds dim float32 values and a state:
 *   LIVE     normal record
 *   REVOKED  soft-deleted (baseline only): bytes kept, readable, every read counted
 *   ZEROED   release-mode deleted: bytes wiped, reads refused and counted
 * Slots are never reused in v1. Node i in the graph owns slot i.
 */
#ifndef FDB_VECTOR_STORE_H
#define FDB_VECTOR_STORE_H

#include <stddef.h>
#include <stdint.h>
#include "fdb.h"

typedef enum {
  FDB_NODE_LIVE = 0,
  FDB_NODE_REVOKED = 1,
  FDB_NODE_ZEROED = 2
} FdbNodeState;

typedef struct {
  float *data;       /* cap * dim floats */
  uint8_t *state;    /* cap entries of FdbNodeState */
  uint32_t dim;
  size_t count;      /* slots in use */
  size_t cap;        /* slots allocated */
} FdbVectorStore;

FdbStatus vs_init(FdbVectorStore *vs, uint32_t dim);
void vs_free(FdbVectorStore *vs);                 /* wipes the data before freeing */
FdbStatus vs_reserve(FdbVectorStore *vs, size_t n_slots);
FdbStatus vs_append(FdbVectorStore *vs, const float *vec, FdbSlot *slot_out);
void vs_pop_last(FdbVectorStore *vs);             /* undo the last append (wipes it) */

/* THE checked accessor (invariant I7). Every engine read of a vector goes
 * through here. LIVE: returns the vector. REVOKED: returns it and adds 1 to
 * ctr->scored_revoked. ZEROED or out of range: returns NULL and, for ZEROED,
 * adds 1 to ctr->scored_zeroed. ctr may be NULL (then nothing is counted;
 * only invariant checks and persistence pass NULL). */
const float *vs_read(const FdbVectorStore *vs, FdbSlot slot, FdbStats *ctr);

FdbNodeState vs_state(const FdbVectorStore *vs, FdbSlot slot);
FdbStatus vs_revoke(FdbVectorStore *vs, FdbSlot slot);   /* LIVE -> REVOKED */
FdbStatus vs_zero(FdbVectorStore *vs, FdbSlot slot);     /* LIVE/REVOKED -> ZEROED, wipes bytes */
int vs_slot_is_zero(const FdbVectorStore *vs, FdbSlot slot);
size_t vs_slot_bytes(const FdbVectorStore *vs);          /* dim * 4 */

/* For Friend A (persistence). Encode one slot as little-endian IEEE-754
 * binary32 into out (vs_slot_bytes bytes). A ZEROED slot encodes as zeros.
 * This keeps "vectors.bin is written only through the vector store". */
FdbStatus vs_encode_slot_le(const FdbVectorStore *vs, FdbSlot slot, unsigned char *out);
/* Decode bytes produced by vs_encode_slot_le into a new LIVE slot.
 * NaN or Inf in the bytes -> FDB_ERR_BAD_FORMAT (nothing appended). */
FdbStatus vs_append_le(FdbVectorStore *vs, const unsigned char *in, FdbSlot *slot_out);

#endif
