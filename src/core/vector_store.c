/* vector_store.c - float32 slots and the checked accessor (K). */
#include "vector_store.h"

#include <stdlib.h>
#include <string.h>

#include "distance.h"
#include "fdb_wipe.h"
#include "fdb_alloc.h"

#define MAX_DIM 65536u

FdbStatus vs_init(FdbVectorStore *vs, uint32_t dim) {
  if (vs == NULL) return FDB_ERR_BAD_ARG;
  if (dim == 0 || dim > MAX_DIM) return FDB_ERR_BAD_DIM;
  memset(vs, 0, sizeof *vs);
  vs->dim = dim;
  return FDB_OK;
}

void vs_free(FdbVectorStore *vs) {
  if (vs == NULL) return;
  if (vs->data != NULL) fdb_wipe(vs->data, vs->cap * vs->dim * sizeof(float));
  free(vs->data);
  free(vs->state);
  memset(vs, 0, sizeof *vs);
}

FdbStatus vs_reserve(FdbVectorStore *vs, size_t n_slots) {
  size_t new_cap, floats, bytes;
  float *nd;
  uint8_t *ns;
  if (vs == NULL) return FDB_ERR_BAD_ARG;
  if (vs->dim == 0) return FDB_ERR_BAD_DIM; /* a store not set up with vs_init */
  if (n_slots <= vs->cap) return FDB_OK;
  new_cap = vs->cap ? vs->cap : 16;
  while (new_cap < n_slots) {
    if (new_cap > SIZE_MAX / 2) return FDB_ERR_OOM;
    new_cap *= 2;
  }
  /* checked multiplication: new_cap * dim * sizeof(float) */
  if (new_cap > SIZE_MAX / vs->dim) return FDB_ERR_OOM;
  floats = new_cap * vs->dim;
  if (floats > SIZE_MAX / sizeof(float)) return FDB_ERR_OOM;
  bytes = floats * sizeof(float);
  /* Allocate fresh and copy, so the old buffer can be wiped (realloc could
   * leave an unwiped copy behind in freed memory). */
  nd = (float *)fdb_malloc(bytes);
  if (nd == NULL) return FDB_ERR_OOM;
  ns = (uint8_t *)fdb_malloc(new_cap);
  if (ns == NULL) {
    free(nd);
    return FDB_ERR_OOM;
  }
  memset(nd, 0, bytes);
  memset(ns, 0, new_cap);
  if (vs->data != NULL) {
    memcpy(nd, vs->data, vs->count * vs->dim * sizeof(float));
    fdb_wipe(vs->data, vs->cap * vs->dim * sizeof(float));
    free(vs->data);
  }
  if (vs->state != NULL) {
    memcpy(ns, vs->state, vs->count);
    free(vs->state);
  }
  vs->data = nd;
  vs->state = ns;
  vs->cap = new_cap;
  return FDB_OK;
}

FdbStatus vs_append(FdbVectorStore *vs, const float *vec, FdbSlot *slot_out) {
  FdbStatus s;
  if (vs == NULL || vec == NULL || slot_out == NULL) return FDB_ERR_BAD_ARG;
  if (vs->count >= (size_t)UINT32_MAX) return FDB_ERR_OOM;
  s = vs_reserve(vs, vs->count + 1);
  if (s != FDB_OK) return s;
  memcpy(vs->data + vs->count * vs->dim, vec, (size_t)vs->dim * sizeof(float));
  vs->state[vs->count] = FDB_NODE_LIVE;
  *slot_out = (FdbSlot)vs->count;
  vs->count++;
  return FDB_OK;
}

void vs_pop_last(FdbVectorStore *vs) {
  if (vs == NULL || vs->count == 0) return;
  vs->count--;
  fdb_wipe(vs->data + vs->count * vs->dim, (size_t)vs->dim * sizeof(float));
  vs->state[vs->count] = FDB_NODE_LIVE;
}

const float *vs_read(const FdbVectorStore *vs, FdbSlot slot, FdbStats *ctr) {
  if (vs == NULL || (size_t)slot >= vs->count) return NULL;
  switch ((FdbNodeState)vs->state[slot]) {
    case FDB_NODE_LIVE:
      return vs->data + (size_t)slot * vs->dim;
    case FDB_NODE_REVOKED:
      if (ctr != NULL) ctr->scored_revoked++;
      return vs->data + (size_t)slot * vs->dim;
    case FDB_NODE_ZEROED:
      if (ctr != NULL) ctr->scored_zeroed++;
      return NULL;
  }
  return NULL;
}

FdbNodeState vs_state(const FdbVectorStore *vs, FdbSlot slot) {
  if (vs == NULL || (size_t)slot >= vs->count) return FDB_NODE_ZEROED;
  return (FdbNodeState)vs->state[slot];
}

FdbStatus vs_revoke(FdbVectorStore *vs, FdbSlot slot) {
  if (vs == NULL || (size_t)slot >= vs->count) return FDB_ERR_BAD_ARG;
  if (vs->state[slot] != FDB_NODE_LIVE) return FDB_ERR_ALREADY_DELETED;
  vs->state[slot] = FDB_NODE_REVOKED;
  return FDB_OK;
}

FdbStatus vs_zero(FdbVectorStore *vs, FdbSlot slot) {
  if (vs == NULL || (size_t)slot >= vs->count) return FDB_ERR_BAD_ARG;
  if (vs->state[slot] == FDB_NODE_ZEROED) return FDB_ERR_ALREADY_DELETED;
  fdb_wipe(vs->data + (size_t)slot * vs->dim, (size_t)vs->dim * sizeof(float));
  vs->state[slot] = FDB_NODE_ZEROED;
  return FDB_OK;
}

int vs_slot_is_zero(const FdbVectorStore *vs, FdbSlot slot) {
  if (vs == NULL || (size_t)slot >= vs->count) return 0;
  return fdb_is_zero(vs->data + (size_t)slot * vs->dim, (size_t)vs->dim * sizeof(float));
}

size_t vs_slot_bytes(const FdbVectorStore *vs) {
  return vs == NULL ? 0 : (size_t)vs->dim * 4u;
}

FdbStatus vs_encode_slot_le(const FdbVectorStore *vs, FdbSlot slot, unsigned char *out) {
  uint32_t i, bits;
  const float *v;
  if (vs == NULL || out == NULL || (size_t)slot >= vs->count) return FDB_ERR_BAD_ARG;
  if (vs->state[slot] == FDB_NODE_ZEROED) {
    memset(out, 0, vs_slot_bytes(vs));
    return FDB_OK;
  }
  v = vs->data + (size_t)slot * vs->dim;
  for (i = 0; i < vs->dim; i++) {
    memcpy(&bits, &v[i], 4);
    out[4 * i + 0] = (unsigned char)(bits & 0xFFu);
    out[4 * i + 1] = (unsigned char)((bits >> 8) & 0xFFu);
    out[4 * i + 2] = (unsigned char)((bits >> 16) & 0xFFu);
    out[4 * i + 3] = (unsigned char)((bits >> 24) & 0xFFu);
  }
  return FDB_OK;
}

FdbStatus vs_append_le(FdbVectorStore *vs, const unsigned char *in, FdbSlot *slot_out) {
  uint32_t i, bits;
  float *tmp;
  FdbStatus s;
  if (vs == NULL || in == NULL || slot_out == NULL) return FDB_ERR_BAD_ARG;
  tmp = (float *)fdb_malloc((size_t)vs->dim * sizeof(float));
  if (tmp == NULL) return FDB_ERR_OOM;
  for (i = 0; i < vs->dim; i++) {
    bits = (uint32_t)in[4 * i] | ((uint32_t)in[4 * i + 1] << 8) |
           ((uint32_t)in[4 * i + 2] << 16) | ((uint32_t)in[4 * i + 3] << 24);
    memcpy(&tmp[i], &bits, 4);
  }
  if (!fdb_vec_is_finite(tmp, vs->dim)) {
    s = FDB_ERR_BAD_FORMAT; /* a corrupt file must not inject NaN or Inf */
  } else {
    s = vs_append(vs, tmp, slot_out);
  }
  fdb_wipe(tmp, (size_t)vs->dim * sizeof(float));
  free(tmp);
  return s;
}
