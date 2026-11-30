/*
 * fdb_internal.h - internal structures shared by all engine modules (K).
 *
 * Team rule (docs/ARCHITECTURE.md section 11): adding fields or helper
 * functions here is fine if you tell the group; changing the signature of
 * a hook (fdb_repair_delete, fdb_rebuild_live, fdb_scrub_slot) needs all
 * three to agree.
 *
 * Layout facts everyone relies on:
 *   - node i owns vector slot i (slots are never reused in v1);
 *   - nodes are stored in insertion order, so a smaller index means a
 *     smaller insertion_seq;
 *   - the entry point is the LIVE node with the lowest insertion_seq;
 *   - edge lists change ONLY through graph_add_edge / graph_remove_edge.
 */
#ifndef FDB_INTERNAL_H
#define FDB_INTERNAL_H

#include "fdb.h"
#include "hashmap.h"
#include "heap.h"
#include "vector_store.h"

#define FDB_NO_NODE UINT32_MAX

/* Part 2a (Friend A): size of the bound database folder path (same value
 * as FDB_PATH_CAP in fdb_path.h, repeated so this header needs no stdio). */
#define FDB_DIR_CAP 4096

/* Part 2a (Friend A): wall-clock phases of the last release-mode delete,
 * filled by the coordinator in delete.c (timespec_get, C11). Milliseconds.
 * write_ms and scan_ms stay 0 for an in-memory database (no folder). */
typedef struct {
  double mutate_ms;     /* repair or rebuild (plus the fallback rebuild, if any) */
  double scrub_ms;      /* wiping the slot in RAM (fdb_scrub_slot) */
  double validate_ms;   /* fdb_check_invariants */
  double write_ms;      /* pending.bin, the new generation, events.bin */
  double scan_ms;       /* re-reading the written files (persist_verify) */
  double total_ms;      /* the whole fdb_delete call */
  int used_rebuild_fallback; /* 1 if repair failed and a rebuild was used */
} FdbDeleteTrace;

/* Growable array of node indices (adjacency and incoming lists). */
typedef struct {
  uint32_t *items;
  uint32_t len;
  uint32_t cap;
} FdbIdxList;

typedef struct {
  FdbId id;
  uint64_t insertion_seq;
  FdbNodeState state;  /* must equal vs_state(&db->vs, slot); checked by fdb_check_invariants */
  FdbSlot slot;        /* == node index in v1 */
  FdbIdxList out;      /* outgoing edges u->v, at most opt.M entries */
  FdbIdxList in;       /* incoming edges: u is in in[v] iff v is in out[u] (I1) */
} FdbNode;

struct Fdb {
  FdbOptions opt;
  FdbVectorStore vs;          /* the only copy of coordinates in memory */
  FdbNode *nodes;
  uint32_t n_nodes;
  uint32_t cap_nodes;
  FdbHashMap map;             /* FdbId -> node index (tombstones stay) */
  uint64_t next_seq;
  uint32_t entry;             /* FDB_NO_NODE when there is no LIVE node */
  FdbStats ctr;               /* counters: distance_calls, scored_*, exact_fallback_queries */
  uint64_t live_count, revoked_count, zeroed_count;
  uint32_t *visited;          /* generation stamps, one per node */
  uint32_t cap_visited;
  uint32_t visit_gen;
  FdbHeap frontier;           /* search scratch: min-heap */
  FdbHeap best;               /* search scratch: bounded max-heap */
  /* ---- Part 2a (Friend A). fdb_create zeroes these (calloc). ---- */
  char dir[FDB_DIR_CAP];      /* "" = in memory only; else the database folder this
                                 handle was opened from or last saved to (resolved) */
  uint64_t generation;        /* generation of the files in dir (0 = never saved) */
  int blocked;                /* 1 after a failed release delete: save and delete refuse */
  FdbDeleteTrace last_delete; /* phases of the last release delete */
};

/* ---------- hooks owned by Friends A and B (stubs in Part 1) ---------- */
FdbStatus fdb_repair_delete(Fdb *db, FdbSlot revoked_slot);     /* B, repair.c   */
FdbStatus fdb_rebuild_live(Fdb *db);                             /* B, rebuild.c  */
FdbStatus fdb_scrub_slot(Fdb *db, FdbSlot slot);                 /* A, uses fdb_wipe */

/* ---------- helpers from Part 1 that A and B may call ---------- */

/* Look up an ID. FDB_OK and *node_out, or FDB_ERR_NOT_FOUND. */
FdbStatus fdbi_find(const Fdb *db, FdbId id, uint32_t *node_out);

/* Change a node's state, keeping node, vector store, counts and the entry
 * point in sync. Allowed: LIVE->REVOKED, LIVE->ZEROED, REVOKED->ZEROED.
 * ->ZEROED wipes the slot bytes (vs_zero) and REQUIRES the node to have no
 * edges left (remove them first with fdbi_clear_edges or repair). */
FdbStatus fdbi_set_state(Fdb *db, uint32_t node, FdbNodeState s);

/* Recompute db->entry = lowest-index LIVE node (or FDB_NO_NODE). */
void fdbi_update_entry(Fdb *db);

/* Distance from q to a node's stored vector, through the checked accessor
 * (counts distance_calls and scored_revoked/scored_zeroed). Returns 0 and
 * leaves *d untouched if the slot cannot be read (ZEROED). */
int fdbi_dist_to_node(Fdb *db, const float *q, uint32_t node, double *d);

/* Run the construction step for an existing LIVE node that has no outgoing
 * edges yet: beam search from the entry, pick up to M neighbours with the
 * diversity heuristic, add edges both ways, prune neighbours over M.
 * Used by fdb_insert; Friend B's rebuild can call it per node in
 * insertion order. Fails with FDB_ERR_OOM before changing any edge.
 * NOTE: when `node` IS the entry point this returns FDB_OK and adds no
 * edges (the entry gains edges when later nodes link to it). That is what
 * insert and rebuild need. To reconnect the entry itself, use
 * fdbi_link_node_from. */
FdbStatus fdbi_link_node(Fdb *db, uint32_t node);

/* Same construction step, but the beam search starts at `start` (a LIVE
 * node other than `node`). Works for any LIVE node with no outgoing edges,
 * including the entry point. */
FdbStatus fdbi_link_node_from(Fdb *db, uint32_t node, uint32_t start);

/* For Friend A's fdb_open: append one node exactly as it was saved, with
 * NO edges (add them afterwards with graph_add_edge). Nodes must be
 * restored in their saved order with strictly increasing insertion_seq.
 *   vec_le: the slot bytes from vs_encode_slot_le (NULL allowed only for
 *           ZEROED, which restores an all-zero slot); NaN/Inf ->
 *           FDB_ERR_BAD_FORMAT
 *   state : LIVE, REVOKED or ZEROED
 * Updates the hash map, counts, next_seq and the entry point. On any
 * error nothing is changed. */
FdbStatus fdbi_restore_node(Fdb *db, FdbId id, uint64_t insertion_seq, FdbNodeState state,
                            const unsigned char *vec_le);

/* Remove every outgoing and incoming edge of a node. Cannot fail on a
 * consistent graph; returns FDB_ERR_INVARIANT if I1 was already broken. */
FdbStatus fdbi_clear_edges(Fdb *db, uint32_t node);

/* Invariant report writer used by fdb_check_invariants and graph_check. */
typedef struct FdbReport {
  char *buf;        /* may be NULL when cap == 0 */
  size_t cap;
  size_t used;
  size_t problems;
} FdbReport;
void fdbi_report(FdbReport *r, const char *fmt, ...);  /* counts one problem */

#endif
