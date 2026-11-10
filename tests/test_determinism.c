/* test_determinism.c - same input, same graph (K). Check V8.
 * Two builds from the same input give the same fdb_graph_hash and the same
 * search results; the hash ignores list order and non-LIVE nodes; and a
 * node-by-node restore (what fdb_open will do) reproduces the database. */
#include "test_util.h"

#include "fdb_internal.h"
#include "gen_clusters.h"
#include "graph.h"

#define N 800
#define DIM 16

static Fdb *build_order(const float *data, const size_t *order) {
  FdbOptions o = tu_opts(DIM);
  Fdb *db = NULL;
  size_t i;
  REQUIRE(fdb_create(&o, &db) == FDB_OK);
  for (i = 0; i < N; i++) {
    size_t k = order ? order[i] : i;
    CHECK_STATUS(fdb_insert(db, (FdbId)(k + 1), data + k * DIM), FDB_OK);
  }
  return db;
}

/* Rebuild a database node by node from another, the way Friend A's
 * fdb_open will: vectors through vs_encode_slot_le, nodes through
 * fdbi_restore_node in saved order, then every edge through graph_add_edge.
 * The copy must equal the original. */
static Fdb *restore_copy(const Fdb *src) {
  Fdb *dst = NULL;
  unsigned char *buf = (unsigned char *)malloc(vs_slot_bytes(&src->vs));
  uint32_t u, i;
  REQUIRE(buf != NULL);
  REQUIRE(fdb_create(&src->opt, &dst) == FDB_OK);
  for (u = 0; u < src->n_nodes; u++) {
    const FdbNode *n = &src->nodes[u];
    CHECK_STATUS(vs_encode_slot_le(&src->vs, n->slot, buf), FDB_OK);
    CHECK_STATUS(fdbi_restore_node(dst, n->id, n->insertion_seq, n->state,
                                   n->state == FDB_NODE_ZEROED ? NULL : buf), FDB_OK);
  }
  for (u = 0; u < src->n_nodes; u++)
    for (i = 0; i < src->nodes[u].out.len; i++)
      CHECK_STATUS(graph_add_edge(dst, u, src->nodes[u].out.items[i]), FDB_OK);
  free(buf);
  return dst;
}

static void test_restore(const float *data, const float *qs) {
  Fdb *a = build_order(data, NULL), *r;
  size_t i, j;
  unsigned char bad[DIM * 4];
  uint32_t node;
  /* mix of states: soft-deleted (incl. the entry) and one erased tombstone */
  CHECK_STATUS(fdb_delete(a, 1, FDB_DEL_SOFT), FDB_OK);
  CHECK_STATUS(fdb_delete(a, 77, FDB_DEL_SOFT), FDB_OK);
  CHECK_STATUS(fdbi_find(a, 300, &node), FDB_OK);
  CHECK_STATUS(fdbi_clear_edges(a, node), FDB_OK);
  CHECK_STATUS(fdbi_set_state(a, node, FDB_NODE_ZEROED), FDB_OK);
  r = restore_copy(a);
  CHECK_STATUS(fdb_check_invariants(r, NULL, 0), FDB_OK);
  CHECK(fdb_graph_hash(r) == fdb_graph_hash(a));
  CHECK(r->entry == a->entry && r->next_seq == a->next_seq);
  CHECK(r->live_count == a->live_count && r->revoked_count == a->revoked_count &&
        r->zeroed_count == a->zeroed_count);
  for (i = 0; i < 50; i++) {
    Hit x[10], y[10];
    size_t nx, ny;
    CHECK_STATUS(fdb_search(a, qs + i * DIM, 10, x, &nx), FDB_OK);
    CHECK_STATUS(fdb_search(r, qs + i * DIM, 10, y, &ny), FDB_OK);
    CHECK(nx == ny);
    for (j = 0; j < nx && j < ny; j++) CHECK(x[j].id == y[j].id && x[j].distance == y[j].distance);
  }
  /* tombstones keep their IDs reserved after restore */
  CHECK_STATUS(fdb_insert(r, 300, data), FDB_ERR_DUP_ID);
  CHECK_STATUS(fdb_insert(r, 1, data), FDB_ERR_DUP_ID);
  /* bad restore input is refused and changes nothing */
  {
    uint64_t h0 = fdb_graph_hash(r);
    uint32_t n0 = r->n_nodes;
    uint32_t bits = 0x7FC00000u; /* a NaN */
    memset(bad, 0, sizeof bad);
    memcpy(bad, &bits, 4);
    CHECK_STATUS(fdbi_restore_node(r, 5000, r->next_seq, FDB_NODE_LIVE, bad), FDB_ERR_BAD_FORMAT);
    memset(bad, 0, sizeof bad);
    CHECK_STATUS(fdbi_restore_node(r, 5001, 3, FDB_NODE_LIVE, bad), FDB_ERR_BAD_FORMAT); /* seq goes back */
    CHECK_STATUS(fdbi_restore_node(r, 42, r->next_seq, FDB_NODE_LIVE, bad), FDB_ERR_DUP_ID);
    CHECK_STATUS(fdbi_restore_node(r, 5002, r->next_seq, (FdbNodeState)9, bad), FDB_ERR_BAD_FORMAT);
    CHECK_STATUS(fdbi_restore_node(r, 5003, r->next_seq, FDB_NODE_LIVE, NULL), FDB_ERR_BAD_ARG);
    CHECK(r->n_nodes == n0 && fdb_graph_hash(r) == h0);
    CHECK_STATUS(fdb_check_invariants(r, NULL, 0), FDB_OK);
  }
  fdb_close(a);
  fdb_close(r);

  /* a restored node with a huge saved seq: the next insert must be refused
   * instead of wrapping the sequence to 0 (ChatGPT review finding) */
  {
    FdbOptions o = tu_opts(DIM);
    Fdb *z = NULL;
    unsigned char zeros[DIM * 4];
    uint64_t h0;
    memset(zeros, 0, sizeof zeros);
    REQUIRE(fdb_create(&o, &z) == FDB_OK);
    CHECK_STATUS(fdbi_restore_node(z, 1, UINT64_MAX - 1, FDB_NODE_LIVE, zeros), FDB_OK);
    h0 = fdb_graph_hash(z);
    CHECK_STATUS(fdb_insert(z, 2, data), FDB_ERR_OOM);
    CHECK(z->n_nodes == 1 && fdb_graph_hash(z) == h0);
    CHECK_STATUS(fdb_check_invariants(z, NULL, 0), FDB_OK);
    z->next_seq = 5; /* corrupt: below the last insertion_seq */
    {
      char rep[256];
      CHECK_STATUS(fdb_check_invariants(z, rep, sizeof rep), FDB_ERR_INVARIANT);
      CHECK(strstr(rep, "next_seq") != NULL);
    }
    fdb_close(z);
  }
}

int main(void) {
  float *data = gen_clusters(31337, 0, N, DIM, 8, 4.0f);
  float *qs = gen_clusters(31337, 1, 50, DIM, 8, 4.0f);
  size_t *rev = (size_t *)malloc(N * sizeof *rev);
  Fdb *a, *b, *c;
  uint64_t ha, hb, hc, h_before;
  size_t i, j;
  REQUIRE(data && qs && rev);
  for (i = 0; i < N; i++) rev[i] = N - 1 - i;

  a = build_order(data, NULL);
  b = build_order(data, NULL);
  c = build_order(data, rev);
  ha = fdb_graph_hash(a);
  hb = fdb_graph_hash(b);
  hc = fdb_graph_hash(c);
  printf("graph hash: build A %016llx, build B %016llx, reversed order %016llx\n",
         (unsigned long long)ha, (unsigned long long)hb, (unsigned long long)hc);
  CHECK(ha != 0);
  CHECK(ha == hb);
  CHECK(ha != hc); /* a different insertion order builds a different graph */

  /* identical builds answer identically, distance for distance */
  for (i = 0; i < 50; i++) {
    Hit x[10], y[10];
    size_t nx, ny;
    CHECK_STATUS(fdb_search(a, qs + i * DIM, 10, x, &nx), FDB_OK);
    CHECK_STATUS(fdb_search(b, qs + i * DIM, 10, y, &ny), FDB_OK);
    CHECK(nx == ny);
    for (j = 0; j < nx && j < ny; j++) CHECK(x[j].id == y[j].id && x[j].distance == y[j].distance);
  }

  /* list order does not matter: remove and re-add an edge (moves it to the
   * end of the list) and the hash is unchanged */
  {
    uint32_t u = 5, v = a->nodes[5].out.items[0];
    CHECK_STATUS(graph_remove_edge(a, u, v), FDB_OK);
    CHECK(fdb_graph_hash(a) != ha);
    CHECK_STATUS(graph_add_edge(a, u, v), FDB_OK);
    CHECK(fdb_graph_hash(a) == ha);
  }

  /* soft delete: the deleted node and its edges leave the fingerprint;
   * doing the same delete in both builds keeps them equal */
  h_before = fdb_graph_hash(a);
  CHECK_STATUS(fdb_delete(a, 42, FDB_DEL_SOFT), FDB_OK);
  CHECK_STATUS(fdb_delete(b, 42, FDB_DEL_SOFT), FDB_OK);
  CHECK(fdb_graph_hash(a) != h_before);
  CHECK(fdb_graph_hash(a) == fdb_graph_hash(b));

  /* empty databases hash equal */
  {
    FdbOptions o = tu_opts(DIM);
    Fdb *e1 = NULL, *e2 = NULL;
    REQUIRE(fdb_create(&o, &e1) == FDB_OK && fdb_create(&o, &e2) == FDB_OK);
    CHECK(fdb_graph_hash(e1) == fdb_graph_hash(e2));
    CHECK(fdb_graph_hash(NULL) == 0);
    fdb_close(e1);
    fdb_close(e2);
  }

  fdb_close(a);
  fdb_close(b);
  fdb_close(c);
  test_restore(data, qs);
  free(data);
  free(qs);
  free(rev);
  return tu_finish("test_determinism");
}
