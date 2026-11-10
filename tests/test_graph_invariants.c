/* test_graph_invariants.c - every edge change keeps "v in out[u] iff u in
 * in[v]" (invariant I1), the degree bound holds, and the checker really
 * catches broken graphs (K). Step 4.
 *
 * NOTE for check_banned.sh: this file deliberately corrupts edge lists in
 * test_checker_catches_corruption() to prove fdb_check_invariants detects
 * it, so it is exempt from the I2 grep. Nowhere else may do this. */
#include "test_util.h"

#include "fdb_alloc.h"
#include "fdb_internal.h"
#include "gen_clusters.h"
#include "graph.h"
#include "reverse.h"

static Fdb *build(size_t n, uint32_t dim, uint64_t seed, uint32_t M) {
  FdbOptions o = tu_opts(dim);
  Fdb *db = NULL;
  float *data = gen_clusters(seed, 0, n, dim, 5, 2.0f);
  size_t i;
  char rep[1024];
  o.M = M;
  REQUIRE(data != NULL);
  REQUIRE(fdb_create(&o, &db) == FDB_OK);
  for (i = 0; i < n; i++) {
    CHECK_STATUS(fdb_insert(db, (FdbId)(i * 3 + 1), data + i * dim), FDB_OK);
    /* invariants after every single insert for the first 150, then every 25 */
    if (i < 150 || i % 25 == 0) {
      FdbStatus s = fdb_check_invariants(db, rep, sizeof rep);
      CHECK(s == FDB_OK);
      if (s != FDB_OK) fprintf(stderr, "%s", rep);
    }
  }
  free(data);
  return db;
}

static void test_insert_keeps_invariants(void) {
  Fdb *db = build(600, 6, 11, 8);
  uint32_t u;
  size_t edges = 0;
  CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
  for (u = 0; u < db->n_nodes; u++) {
    CHECK(db->nodes[u].out.len <= db->opt.M);
    edges += db->nodes[u].out.len;
  }
  CHECK(edges > db->n_nodes); /* a real graph, not a list */
  fdb_close(db);
}

/* I1 must hold after random direct edge changes. M = 1024 so direct adds
 * never exceed the degree bound: the report then lists only real problems,
 * and a large buffer that must not fill up keeps a late I1 line visible
 * (second-review finding: a full 1 KB report used to hide it). */
static int i1_clean(const Fdb *db, char *rep, size_t cap) {
  FdbReport rr;
  rr.buf = rep; rr.cap = cap; rr.used = 0; rr.problems = 0;
  rep[0] = '\0';
  graph_check(db, &rr);
  REQUIRE(rr.used + 1 < rr.cap); /* nothing was cut off */
  return rr.problems == 0;
}

static void test_random_edge_ops(void) {
  Fdb *db = build(80, 4, 5, 1024);
  TuRng r = {99};
  int i;
  static char rep[65536];
  for (i = 0; i < 3000; i++) {
    uint32_t u = (uint32_t)tu_below(&r, db->n_nodes), v = (uint32_t)tu_below(&r, db->n_nodes);
    if (tu_below(&r, 2) == 0) {
      int had = graph_has_edge(db, u, v);
      FdbStatus s = graph_add_edge(db, u, v);
      if (u == v || had) CHECK(s == FDB_ERR_BAD_ARG);
      else CHECK(s == FDB_OK && graph_has_edge(db, u, v));
    } else {
      int had = graph_has_edge(db, u, v);
      FdbStatus s = graph_remove_edge(db, u, v);
      CHECK(s == (had ? FDB_OK : FDB_ERR_NOT_FOUND));
      CHECK(!graph_has_edge(db, u, v));
    }
    if (i % 50 == 0) {
      int ok = i1_clean(db, rep, sizeof rep);
      CHECK(ok);
      if (!ok) fprintf(stderr, "after op %d:\n%s", i, rep);
    }
  }
  /* clear every edge of a few nodes */
  for (i = 0; i < 10; i++) {
    uint32_t u = (uint32_t)tu_below(&r, db->n_nodes);
    CHECK_STATUS(fdbi_clear_edges(db, u), FDB_OK);
    CHECK(db->nodes[u].out.len == 0 && db->nodes[u].in.len == 0);
  }
  CHECK(i1_clean(db, rep, sizeof rep));
  /* and the check really does see a late break: corrupt the LAST node */
  {
    FdbNode *last = &db->nodes[db->n_nodes - 1];
    uint32_t w = 0;
    if (graph_has_edge(db, w, db->n_nodes - 1)) CHECK_STATUS(graph_remove_edge(db, w, db->n_nodes - 1), FDB_OK);
    REQUIRE(idxlist_push(&last->in, w) == FDB_OK); /* claims 0 -> last, which is false */
    CHECK(!i1_clean(db, rep, sizeof rep));
    CHECK(strstr(rep, "I1") != NULL);
    last->in.len--; /* undo, so fdb_close sees a consistent graph */
  }
  fdb_close(db);
}

static void test_add_edge_rules(void) {
  Fdb *db = build(10, 2, 3, 4);
  CHECK_STATUS(graph_add_edge(db, 0, 0), FDB_ERR_BAD_ARG);   /* self-loop */
  CHECK_STATUS(graph_add_edge(db, 0, 99), FDB_ERR_BAD_ARG);  /* missing node */
  CHECK_STATUS(graph_remove_edge(db, 99, 0), FDB_ERR_BAD_ARG);
  if (!graph_has_edge(db, 2, 7)) CHECK_STATUS(graph_add_edge(db, 2, 7), FDB_OK);
  CHECK_STATUS(graph_add_edge(db, 2, 7), FDB_ERR_BAD_ARG);   /* duplicate */
  /* a ZEROED node can have no edges: zero node 3 the proper way */
  CHECK_STATUS(fdbi_set_state(db, 3, FDB_NODE_ZEROED), FDB_ERR_INVARIANT); /* still has edges */
  CHECK_STATUS(fdbi_clear_edges(db, 3), FDB_OK);
  CHECK_STATUS(fdbi_set_state(db, 3, FDB_NODE_ZEROED), FDB_OK);
  CHECK_STATUS(graph_add_edge(db, 3, 4), FDB_ERR_BAD_ARG);
  CHECK_STATUS(graph_add_edge(db, 4, 3), FDB_ERR_BAD_ARG);
  CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
  fdb_close(db);
}

static void expect_caught(Fdb *db, const char *what, const char *needle) {
  char rep[2048];
  FdbStatus s = fdb_check_invariants(db, rep, sizeof rep);
  CHECK(s == FDB_ERR_INVARIANT);
  if (needle != NULL) CHECK(strstr(rep, needle) != NULL);
  if (s != FDB_ERR_INVARIANT) fprintf(stderr, "  checker missed: %s\n", what);
}

/* Deliberately break the structure in each way and confirm the checker
 * reports it. Each case uses a fresh database. */
static void test_checker_catches_corruption(void) {
  Fdb *db;
  uint32_t u, v;

  /* 1. incoming entry missing (one-sided edge) */
  db = build(30, 2, 8, 4);
  for (u = 0; u < db->n_nodes && db->nodes[u].out.len == 0; u++) {}
  REQUIRE(u < db->n_nodes);
  v = db->nodes[u].out.items[0];
  {
    FdbNode *nv = &db->nodes[v];
    uint32_t i;
    for (i = 0; i < nv->in.len; i++)
      if (nv->in.items[i] == u) { nv->in.items[i] = nv->in.items[nv->in.len - 1]; nv->in.len--; break; }
  }
  expect_caught(db, "missing incoming entry", "I1");
  fdb_close(db);

  /* 2. stale incoming entry (no matching outgoing edge) */
  db = build(30, 2, 8, 4);
  {
    uint32_t w = db->n_nodes - 1;
    if (graph_has_edge(db, w, 0)) CHECK_STATUS(graph_remove_edge(db, w, 0), FDB_OK);
    REQUIRE(idxlist_push(&db->nodes[0].in, w) == FDB_OK); /* in[0] claims w->0, which is false */
  }
  expect_caught(db, "stale incoming entry", "I1");
  fdb_close(db);

  /* 3. state mismatch between node table and vector store (I7) */
  db = build(10, 2, 8, 4);
  db->nodes[4].state = FDB_NODE_REVOKED;
  expect_caught(db, "state mismatch", "I7");
  fdb_close(db);

  /* 4. wrong live count */
  db = build(10, 2, 8, 4);
  db->live_count++;
  expect_caught(db, "count mismatch", "counts differ");
  fdb_close(db);

  /* 5. wrong entry point */
  db = build(10, 2, 8, 4);
  db->entry = 5;
  expect_caught(db, "entry point", "entry point");
  fdb_close(db);

  /* 6. scored_zeroed not zero (I4) */
  db = build(10, 2, 8, 4);
  db->ctr.scored_zeroed = 1;
  expect_caught(db, "scored_zeroed", "I4");
  fdb_close(db);

  /* 7. out-degree above M (add edges directly until node 0 is over) */
  db = build(40, 2, 8, 4);
  for (v = 1; v < db->n_nodes && db->nodes[0].out.len <= db->opt.M; v++)
    if (!graph_has_edge(db, 0, v)) CHECK_STATUS(graph_add_edge(db, 0, v), FDB_OK);
  CHECK(db->nodes[0].out.len > db->opt.M);
  expect_caught(db, "degree bound", "out-degree");
  fdb_close(db);

  /* 8. ZEROED slot with non-zero bytes (I6 in memory) */
  db = build(10, 2, 8, 4);
  CHECK_STATUS(fdbi_clear_edges(db, 6), FDB_OK);
  CHECK_STATUS(fdbi_set_state(db, 6, FDB_NODE_ZEROED), FDB_OK);
  CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
  db->vs.data[6 * db->vs.dim] = 1.0f;
  expect_caught(db, "zeroed bytes", "I6");
  fdb_close(db);

  /* 9. hash map no longer points back at a node */
  db = build(10, 2, 8, 4);
  db->nodes[3].id = 999999; /* the map still says the old ID is node 3 */
  expect_caught(db, "map back-pointer", "hash map does not point back");
  fdb_close(db);

  /* 10. insertion order broken */
  db = build(10, 2, 8, 4);
  db->nodes[4].insertion_seq = db->nodes[3].insertion_seq;
  expect_caught(db, "insertion_seq", "insertion_seq");
  fdb_close(db);

  /* 11. node does not own its own slot (v1 rule) */
  db = build(10, 2, 8, 4);
  db->nodes[2].slot = 3;
  expect_caught(db, "slot", "slot");
  fdb_close(db);

  /* 12. vector store and node table disagree on the count */
  db = build(10, 2, 8, 4);
  db->vs.count--;
  expect_caught(db, "store count", "vector store has");
  fdb_close(db);

  /* 13. an edge into a ZEROED node (I3) */
  db = build(10, 2, 8, 4);
  CHECK_STATUS(fdbi_clear_edges(db, 7), FDB_OK);
  CHECK_STATUS(fdbi_set_state(db, 7, FDB_NODE_ZEROED), FDB_OK);
  db->nodes[7].state = FDB_NODE_LIVE;               /* sneak past graph_add_edge's check */
  CHECK_STATUS(graph_add_edge(db, 1, 7), FDB_OK);
  db->nodes[7].state = FDB_NODE_ZEROED;
  expect_caught(db, "edge to zeroed", "points at a ZEROED node");
  fdb_close(db);

  /* 14. a ZEROED node that still has outgoing edges (I3) */
  db = build(10, 2, 8, 4);
  CHECK_STATUS(fdbi_clear_edges(db, 8), FDB_OK);
  CHECK_STATUS(fdbi_set_state(db, 8, FDB_NODE_ZEROED), FDB_OK);
  db->nodes[8].state = FDB_NODE_LIVE;
  CHECK_STATUS(graph_add_edge(db, 8, 1), FDB_OK);
  db->nodes[8].state = FDB_NODE_ZEROED;
  expect_caught(db, "zeroed with edges", "ZEROED but still has edges");
  fdb_close(db);
}

/* Coverage findings: paths no test had run. */
static void test_coverage_paths(void) {
  Fdb *db;
  char rep[1024];
  uint32_t u = 0, v;
  int found = 0;

  /* soft-deleted (REVOKED) record erased to ZEROED: the step Part 2 relies on */
  db = build(40, 3, 9, 6);
  CHECK_STATUS(fdb_delete(db, 10, FDB_DEL_SOFT), FDB_OK); /* id 10 = node 3 (ids are i*3+1) */
  CHECK_STATUS(fdbi_find(db, 10, &u), FDB_OK);
  CHECK(db->live_count == 39 && db->revoked_count == 1 && db->zeroed_count == 0);
  CHECK_STATUS(fdbi_set_state(db, u, FDB_NODE_ZEROED), FDB_ERR_INVARIANT); /* edges first */
  CHECK_STATUS(fdbi_clear_edges(db, u), FDB_OK);
  CHECK_STATUS(fdbi_set_state(db, u, FDB_NODE_ZEROED), FDB_OK);
  CHECK(db->live_count == 39 && db->revoked_count == 0 && db->zeroed_count == 1);
  CHECK(vs_slot_is_zero(&db->vs, db->nodes[u].slot));
  CHECK_STATUS(fdbi_set_state(db, u, FDB_NODE_ZEROED), FDB_ERR_ALREADY_DELETED);
  CHECK_STATUS(fdb_delete(db, 10, FDB_DEL_REPAIR), FDB_ERR_ALREADY_DELETED); /* ZEROED is final */
  CHECK_STATUS(fdb_check_invariants(db, rep, sizeof rep), FDB_OK);
  fdb_close(db);

  /* fdbi_update_entry repairs a wrong entry point */
  db = build(10, 2, 8, 4);
  CHECK_STATUS(fdb_delete(db, 1, FDB_DEL_SOFT), FDB_OK); /* node 0 */
  db->entry = 7;
  CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_ERR_INVARIANT);
  fdbi_update_entry(db);
  CHECK(db->entry == 1);
  CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
  fdb_close(db);

  /* graph_add_edge rolls back when the incoming list cannot grow */
  db = build(60, 2, 13, 4);
  for (v = 0; v < db->n_nodes && !found; v++) {
    if (db->nodes[v].in.len != db->nodes[v].in.cap) continue;
    for (u = 0; u < db->n_nodes; u++) {
      if (u == v || graph_has_edge(db, u, v)) continue;
      if (db->nodes[u].out.len >= db->nodes[u].out.cap) continue;
      found = 1;
      break;
    }
    if (found) break;
  }
  REQUIRE(found);
  {
    uint32_t out_before = db->nodes[u].out.len, in_before = db->nodes[v].in.len;
    fdb_alloc_fail_nth(1); /* the first allocation is the incoming list's growth */
    CHECK_STATUS(graph_add_edge(db, u, v), FDB_ERR_OOM);
    fdb_alloc_fail_nth(0);
    CHECK(db->nodes[u].out.len == out_before && db->nodes[v].in.len == in_before);
    CHECK(!graph_has_edge(db, u, v));
    CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
  }
  /* fdb_graph_hash says 0 ("could not compute") when it runs out of memory */
  fdb_alloc_fail_nth(1);
  CHECK(fdb_graph_hash(db) == 0);
  fdb_alloc_fail_nth(0);
  CHECK(fdb_graph_hash(db) != 0);
  fdb_close(db);

  /* corruption: an edge to a node that does not exist, an incoming entry
   * from one, and an unknown state value */
  db = build(10, 2, 8, 4);
  REQUIRE(idxlist_push(&db->nodes[2].out, 999) == FDB_OK);
  expect_caught(db, "edge to missing node", "edge to missing node");
  db->nodes[2].out.len--;
  REQUIRE(idxlist_push(&db->nodes[4].in, 888) == FDB_OK);
  expect_caught(db, "incoming from missing node", "incoming entry from missing node");
  db->nodes[4].in.len--;
  db->nodes[6].state = (FdbNodeState)7;
  expect_caught(db, "unknown state", "unknown state");
  db->nodes[6].state = FDB_NODE_LIVE;
  CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
  fdb_close(db);
}

/* LIVE records that a walk along edges from the entry point cannot reach. */
static size_t unreachable_live(const Fdb *db) {
  uint32_t *q = (uint32_t *)malloc((size_t)db->n_nodes * sizeof *q);
  unsigned char *seen = (unsigned char *)calloc(db->n_nodes, 1);
  size_t head = 0, tail = 0, live_seen = 0;
  uint32_t u, i;
  REQUIRE(q != NULL && seen != NULL);
  if (db->entry != FDB_NO_NODE) {
    q[tail++] = db->entry;
    seen[db->entry] = 1;
  }
  while (head < tail) {
    u = q[head++];
    if (db->nodes[u].state == FDB_NODE_LIVE) live_seen++;
    for (i = 0; i < db->nodes[u].out.len; i++) {
      uint32_t v = db->nodes[u].out.items[i];
      if (!seen[v]) { seen[v] = 1; q[tail++] = v; }
    }
  }
  free(q);
  free(seen);
  return (size_t)db->live_count - live_seen;
}

/* Reachability guard in pruning (found by 100-seed fuzzing: a record could
 * lose its last incoming edge and become unfindable). On the recall fixture
 * every record is reachable; on this harder fixed build (M = 8, many
 * identical vectors) the guard turns 3 unreachable records into 0. Some
 * other builds still keep 1 or 2 (small islands); see HANDOFF section 8. */
static void test_reachability(void) {
  {
    FdbOptions o = tu_opts(32);
    Fdb *db = NULL;
    float *d = gen_clusters(20261106u, 0, 2000, 32, 20, 8.0f);
    size_t i;
    REQUIRE(d != NULL && fdb_create(&o, &db) == FDB_OK);
    for (i = 0; i < 2000; i++) REQUIRE(fdb_insert(db, (FdbId)i, d + i * 32) == FDB_OK);
    CHECK(unreachable_live(db) == 0);
    fdb_close(db);
    free(d);
  }
  {
    FdbOptions o = tu_opts(8);
    Fdb *db = NULL;
    float *pool = gen_clusters(4, 0, 4096, 8, 12, 2.0f);
    TuRng r = {4};
    size_t i;
    o.M = 8;
    o.ef_construction = 40;
    o.ef_search = 20;
    REQUIRE(pool != NULL && fdb_create(&o, &db) == FDB_OK);
    for (i = 0; i < 2100; i++) REQUIRE(fdb_insert(db, (FdbId)i, pool + tu_below(&r, 4096) * 8) == FDB_OK);
    CHECK(unreachable_live(db) == 0);
    CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
    fdb_close(db);
    free(pool);
  }
}

/* Second-review findings: these three checks were never exercised. */
static void test_more_corruption(void) {
  Fdb *db;
  /* duplicate edge u->v (pushed twice, with a matching second in-entry) */
  db = build(12, 2, 8, 4);
  {
    uint32_t v = db->nodes[2].out.items[0];
    REQUIRE(idxlist_push(&db->nodes[2].out, v) == FDB_OK);
    REQUIRE(idxlist_push(&db->nodes[v].in, 2) == FDB_OK);
    expect_caught(db, "duplicate edge", "duplicate edge");
    db->nodes[2].out.len--;
    db->nodes[v].in.len--;
  }
  fdb_close(db);
  /* self-loop u->u (with its in-entry, so only the loop itself is wrong) */
  db = build(12, 2, 8, 4);
  REQUIRE(idxlist_push(&db->nodes[3].out, 3) == FDB_OK);
  REQUIRE(idxlist_push(&db->nodes[3].in, 3) == FDB_OK);
  expect_caught(db, "self-loop", "self-loop");
  db->nodes[3].out.len--;
  db->nodes[3].in.len--;
  fdb_close(db);
  /* balanced I1 break: one incoming entry duplicated, another missing, so
   * the totals still match and every incoming entry still has its edge.
   * Only the per-edge back-count catches this one (planted-bug S9). */
  db = build(30, 2, 8, 4);
  {
    uint32_t a = 0, b, va, vb, i;
    for (a = 0; a < db->n_nodes && db->nodes[a].out.len < 2; a++) {}
    REQUIRE(a < db->n_nodes);
    va = db->nodes[a].out.items[0];
    vb = db->nodes[a].out.items[1];
    b = a; /* edge a->vb loses its incoming entry; edge a->va gets a second one */
    for (i = 0; i < db->nodes[vb].in.len; i++)
      if (db->nodes[vb].in.items[i] == b) {
        db->nodes[vb].in.items[i] = db->nodes[vb].in.items[db->nodes[vb].in.len - 1];
        db->nodes[vb].in.len--;
        break;
      }
    REQUIRE(idxlist_push(&db->nodes[va].in, a) == FDB_OK);
    expect_caught(db, "balanced I1 break", "appears 2 times");
  }
  fdb_close(db);
  /* hash map holds an extra ID that no node owns */
  db = build(12, 2, 8, 4);
  REQUIRE(hm_put(&db->map, 777777, 0) == FDB_OK);
  expect_caught(db, "map length", "hash map has");
  fdb_close(db);
}

/* Review finding: a neighbour with far more than M edges (possible when
 * repair code adds edges directly) must be pruned without overflowing the
 * scratch buffers. Run under ASan/UBSan, so an overflow fails the test. */
static void test_prune_over_degree(void) {
  FdbOptions o = tu_opts(2);
  Fdb *db = NULL;
  float v[2];
  uint32_t i;
  char rep[1024];
  o.M = 2;
  REQUIRE(fdb_create(&o, &db) == FDB_OK);
  for (i = 0; i < 10; i++) {
    v[0] = (float)i; v[1] = (float)(i * i % 7);
    REQUIRE(fdb_insert(db, (FdbId)(i + 1), v) == FDB_OK);
  }
  for (i = 1; i < 10; i++)
    if (!graph_has_edge(db, 0, i)) CHECK_STATUS(graph_add_edge(db, 0, i), FDB_OK);
  CHECK(db->nodes[0].out.len == 9); /* far above M = 2 */
  /* a new point right next to node 0 links to it and triggers its pruning */
  v[0] = 0.01f; v[1] = 0.0f;
  CHECK_STATUS(fdb_insert(db, 100, v), FDB_OK);
  CHECK(db->nodes[0].out.len <= o.M);
  CHECK_STATUS(fdb_check_invariants(db, rep, sizeof rep), FDB_OK);
  fdb_close(db);
}

/* Review finding: fdbi_link_node does nothing for the entry point (by
 * design, for insert and rebuild); fdbi_link_node_from must reconnect it. */
static void test_link_entry(void) {
  Fdb *db = build(200, 4, 21, 8);
  uint32_t e = db->entry, start;
  FdbStats st;
  Hit h[10];
  size_t n;
  CHECK(e == 0);
  CHECK_STATUS(fdbi_clear_edges(db, e), FDB_OK);
  CHECK_STATUS(fdbi_link_node(db, e), FDB_OK);
  CHECK(db->nodes[e].out.len == 0);                     /* documented no-op */
  CHECK_STATUS(fdbi_link_node_from(db, e, e), FDB_ERR_BAD_ARG);
  CHECK_STATUS(fdbi_link_node_from(db, e, 9999), FDB_ERR_BAD_ARG);
  start = 1;
  CHECK_STATUS(fdbi_link_node_from(db, e, start), FDB_OK);
  CHECK(db->nodes[e].out.len > 0);
  CHECK_STATUS(fdbi_link_node_from(db, e, start), FDB_ERR_BAD_ARG); /* has edges now */
  CHECK_STATUS(fdb_check_invariants(db, NULL, 0), FDB_OK);
  fdb_stats_reset(db);
  CHECK_STATUS(fdb_search(db, (const float *)db->vs.data, 10, h, &n), FDB_OK);
  CHECK(n == 10 && h[0].id == db->nodes[e].id);
  CHECK_STATUS(fdb_stats(db, &st), FDB_OK);
  CHECK(st.exact_fallback_queries == 0);
  /* nothing goes back to LIVE */
  CHECK_STATUS(fdbi_set_state(db, 5, FDB_NODE_LIVE), FDB_ERR_BAD_ARG);
  fdb_close(db);
}

int main(void) {
  test_insert_keeps_invariants();
  test_random_edge_ops();
  test_add_edge_rules();
  test_checker_catches_corruption();
  test_more_corruption();
  test_coverage_paths();
  test_reachability();
  test_prune_over_degree();
  test_link_entry();
  return tu_finish("test_graph_invariants");
}
