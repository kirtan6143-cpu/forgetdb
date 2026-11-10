# ForgetDB: Architecture, Folder Layout and Work Split

Version 1.12 · 7 November 2026 · Course: VTU BCS304 (RVCE) · Language: pure C17
Team: Kirtan (Part 1), Friend A (Part 2a), Friend B (Part 2b)
Submission date: none set (every phase below is relative)

This file is the single source of truth. The header `include/fdb.h`, the file names in section 5, and the invariants in section 4 are the contract between the three of us. Change them only if all three agree.

**Evidence labels used here**
- VERIFIED: supported by a cited source (the paper's own report, not reproduced by us).
- INFERRED: our design choice, reasoning or estimate.
- NOT VERIFIED: a result or guarantee with no evidence yet. Nothing in this project is a measured result until it appears in `results/` from a saved run.

---

## 1. What we are building

A standalone vector search engine in C where **deleting a record means** four things, each with its own check:

1. The record never appears in results (output safety).
2. No search distance calculation reads the deleted vector (traversal safety).
3. Every byte the engine stores for that vector is zeroed in its own files (owned-file removal).
4. A separate read-only program, `fdb-audit`, inspects the files and reports what it found (independent evidence).

We also measure how much retrieval quality the repair costs and how closely the result matches an index that never contained the record (counterfactual comparison).

**Honest framing (INFERRED).** Graph repair, deletion audits and receipts already have prior work (see References). Our contribution is a complete, small, inspectable C implementation with a stated threat model and a joint measurement. We do not claim novelty of the algorithms, universal erasure, or physical-disk sanitisation.

**Non-goals.** Network server, encryption or key management, GPU, Python in the core, cloud, a language model inside the core, multi-threading, and anything that deletes files by path.

**Why a data-structures project (syllabus map).**

| Structure | Job in ForgetDB | Syllabus |
|---|---|---|
| Arrays and structs | Vector slots, node records, visited stamps | Module 1 |
| Min-heap and max-heap | Search frontier and best-so-far set | Module 5 (priority queues) |
| Hash table | External ID to slot | Module 5 (hashing) |
| Adjacency lists (graph) | Approximate nearest-neighbour routing | Module 4 (graphs) |
| Incoming-edge lists | Find every edge pointing at a deleted node | Module 1 (growable arrays; not linked lists, see the note below) |
| Queue | Reachability check (BFS) after repair | Module 2 |
| Stack or log | Optional mutation log for the replay stretch goal | Module 1 |

**Syllabus honesty note (decided by Kirtan: arrays).** Adjacency and incoming lists are growable arrays, so this project contains no linked list. Do not claim a structure the code does not contain.

---

## 2. Work split

| Person | Part | Owns | Rough effort share (INFERRED, not measured) |
|---|---|---|---|
| **Kirtan** | Part 1: foundation | Contract header, safety layer, heaps, hash map, vector store, exact search, single-layer graph, reverse edges, in-memory soft delete, verification package | about 40% |
| **Friend A** | Part 2a: storage and audit | File format, save and reopen, `fdb-audit` scanner, scrub-on-delete, delete coordinator, planted-fault tests, dataset generator, CSV writer, receipts (stretch) | about 30% |
| **Friend B** | Part 2b: repair and experiments | Canonical rebuild, local repair, counterfactual comparison, benchmark runner, SVG demo (stretch), replay experiment (stretch) | about 30% |
| **All** | Shared | Report sections, demo rehearsal, viva practice | equal |

Total project effort in the original guide: roughly 180 to 240 focused hours (INFERRED). Adjust if your calendar says otherwise. At that estimate Kirtan's 40% is roughly 72 to 96 hours.

**Nobody waits idle while Part 1 is built.** During Part 1, Friend A writes `docs/FORMAT.md` and `docs/THREAT_MODEL.md`, and Friend B writes `docs/EXPERIMENT_PROTOCOL.md` (datasets, deletion patterns, metrics, fixed parameters). Both can also study the invariants in section 4 and trace a 5-node graph on paper. These documents are inputs to Part 2.

**Part 1 is "done" only when the exit gate in section 6 passes.** After that, A and B should be able to continue with no questions to Kirtan or his AI assistant: everything they need is in this file, `docs/HANDOFF.md`, the headers, and the passing tests.

---

## 3. Repository layout and ownership

Legend: **K** Kirtan (Part 1), **A** Friend A, **B** Friend B, **ALL** shared. "P1" means delivered complete in Part 1. "stub" means exists in Part 1 with the final signature and returns `FDB_ERR_UNIMPLEMENTED`. Programs are named with hyphens (`fdb`, `fdb-audit`, `fdb-gen`, `fdb-bench`, `fdb-compare`, `fdb-svg`); their sources use underscores.

```
forgetdb/
├── README.md                      K  build, test, demo, scope, limitations
├── Makefile                       K  targets: all test verify verify-p1 verify-a verify-b clean
├── .gitignore                     K  build/, results/tmp/
├── .gitattributes                 K  forces LF line endings (WSL scripts)
│
├── include/
│   └── fdb.h                      K  FROZEN public API, status codes, enums (P1)
│
├── src/
│   ├── core/
│   │   ├── fdb_internal.h         K  internal structs and accessors shared by all modules (P1)
│   │   ├── heap.c / heap.h        K  min-heap and bounded max-heap, tie-break by id (P1)
│   │   ├── hashmap.c / hashmap.h  K  open addressing (linear probing), ID -> node, resize, backward-shift removal (P1)
│   │   ├── vector_store.c / .h    K  float32 slots; the only place coordinates live; checked accessor (P1)
│   │   ├── distance.c / .h        K  squared Euclidean, double accumulation (P1)
│   │   ├── fdb_alloc.c / .h       K  malloc/calloc/realloc wrappers with a test failure hook (P1)
│   │   ├── exact.c / .h           K  brute-force top-k over live slots (answer key) (P1)
│   │   ├── graph.c / graph.h      K  outgoing lists, node table, add_edge/remove_edge, fdb_graph_hash (P1)
│   │   ├── reverse.c / reverse.h  K  incoming lists kept in sync by graph.c (P1)
│   │   ├── search.c / search.h    K  beam search with two heaps and generation-stamped visited (P1)
│   │   ├── fdb.c                  K  public API glue: create, insert, search, close, stats, check_invariants (P1)
│   │   ├── delete.c               K creates (soft only), then A owns the full coordinator and `fdb_scrub_slot`
│   │   ├── repair.c / repair.h    stub in P1, B implements local repair
│   │   └── rebuild.c / rebuild.h  stub in P1, B implements canonical rebuild
│   │
│   ├── safety/
│   │   ├── fdb_path.c / .h        K  the ONLY module allowed to open files (P1)
│   │   └── fdb_wipe.c / .h        K  explicit wipe that the compiler cannot remove (P1)
│   │
│   ├── storage/
│   │   ├── format.c / .h          A  little-endian encode/decode, range checks
│   │   ├── persist.c / .h         A  fdb_save / fdb_open, DIRTY flag, pending intent (stub in P1)
│   │   ├── recovery.c / .h        A  reopen after interrupted delete: block, or scrub and rebuild
│   │   ├── sha256.c / .h          A  isolated SHA-256 with known-vector tests (stretch)
│   │   └── receipt.c / .h         A  hash-chained deletion receipts (stretch)
│   │
│   └── cli/
│       └── fdb_main.c             K skeleton (version, selftest, trace), A adds persistence commands
│
├── tools/
│   ├── fdb_audit.c                A  independent read-only scanner (own parser, not engine code)
│   ├── fdb_gen.c                  A  synthetic dataset generator (2D demo set, 128D set, notes)
│   ├── csv_writer.c / .h          A  small CSV row writer shared with fdb_bench
│   ├── fdb_bench.c                B  benchmark runner, CSV rows with metadata
│   ├── fdb_compare.c              B  historical vs never-inserted vs exact comparison
│   └── fdb_svg.c                  B  optional 2D graph picture (stretch)
│
├── tests/
│   ├── support/
│   │   ├── gen_clusters.c / .h    K  tiny cluster generator used by P1 tests
│   │   ├── stub_status.h          ALL one flag per Part 2 stub; set to 1 when replaced (test_stubs reads it)
│   │   └── test_util.h            K  assert macros, seeded RNG, temp-dir helper (build/tmp/fdbt_*)
│   ├── test_heap.c                K  random push/pop vs sorted reference, ties, capacity
│   ├── test_hashmap.c             K  collisions, resize, absent and duplicate IDs
│   ├── test_vector_store.c        K  slot lifecycle; accessor: LIVE and REVOKED readable (REVOKED counted), ZEROED refused
│   ├── test_graph_invariants.c    K  every add/remove keeps u->v iff u in incoming[v]
│   ├── test_search_recall.c       K  recall@10 vs exact; k=0, k>N, empty, all deleted
│   ├── test_soft_delete.c         K  hidden from results, but scored_revoked > 0 (honest baseline)
│   ├── test_path_guard.c          K  rejects ".." and separators in names, symlinked directories, unlisted names, bad extensions, missing marker
│   ├── test_canary.c              K  files beside the DB directory are untouched
│   ├── test_ops_fuzz.c            K  10k seeded random operations, invariants checked throughout
│   ├── test_determinism.c         K  two builds from the same input give the same fdb_graph_hash
│   ├── test_stubs.c               K  A and B functions return FDB_ERR_UNIMPLEMENTED until replaced
│   ├── test_persist.c             A  save/reopen equality, truncated and corrupt files
│   ├── test_audit_faults.c        A  planted faults (section 7) must be detected
│   ├── test_receipts.c            A  modified, reordered, truncated chain rejected (stretch)
│   ├── test_rebuild.c             B  rebuild equals independently filtered build
│   ├── test_repair.c              B  entry, bridge, high-indegree, clustered deletions
│   └── test_counterfactual.c      B  paired worlds, same IDs, same tie-breaks
│
├── scripts/
│   ├── check_banned.sh            K  fails on banned calls (section 9)
│   ├── check_header_frozen.sh     K  compares fdb.h hash with scripts/header.sha256
│   ├── header.sha256              K  recorded hash; update only by unanimous decision
│   ├── recall_recorded.txt        K  recall@10 recorded at handoff (check V7)
│   └── run_verify.sh              K  runs every check, prints PASS/FAIL table, exit code
│
├── docs/
│   ├── ARCHITECTURE.md            K  this file
│   ├── HANDOFF.md                 K  status block, known issues, task cards (written at handoff)
│   ├── PATCH_NOTES_V5.md          K  ChatGPT's v5 test-helper fixes and its own validation run
│   ├── TEAM_SETUP.md              K  fresh Windows laptop to a passing check (WSL2, Git, AI assistant)
│   ├── PHASES.md                  K  Part 2 as stop phases: checks, tags, sync points, prompts
│   ├── FORMAT.md                  A  byte-level file format
│   ├── THREAT_MODEL.md            A  what the audit does and does not establish
│   ├── EXPERIMENT_PROTOCOL.md     B  datasets, patterns, metrics, parameters
│   ├── DEMO.md                    ALL command-by-command demo script
│   ├── VIVA.md                    ALL each person's questions and answers
│   └── REPORT/                    ALL one section file per person
│
├── data/                          B  download notes, fixture hashes, FDB_MARKER (never real personal data)
├── results/                       B  raw CSV, run metadata, FDB_MARKER (results/tmp is git-ignored)
└── build/                         generated; the only folder `make clean` may remove
```

---

## 4. Core design

### 4.1 Data structures and where coordinates live

- **vector_store** holds all float32 coordinates in slots. **No other engine module keeps a copy of a vector.** Exactly two authorised copies exist: the in-memory slot and its image in `vectors.bin`, written only through the vector store. Graph nodes hold IDs and slot numbers only. This is what makes "every copy we create" enumerable. Test fixtures and datasets live outside the engine boundary.
- **Node** (in `graph.c`): `id`, `insertion_seq`, `state` (`LIVE`, `REVOKED`, `ZEROED`), `slot`, outgoing list, incoming list. LIVE = normal; REVOKED = soft-deleted, bytes retained (baseline only); ZEROED = release-mode deleted, bytes wiped, no edges; its opaque ID stays as a tombstone record (no vector bytes), which `FORMAT.md` must list as retained metadata.
- **Hash map**: `FdbId` to node index. Duplicate IDs are rejected. Two different IDs may hold equal vectors.
- **Search**: min-heap `frontier`, bounded max-heap `best`, generation-stamped `visited` array (no O(N) clear per query).
- **Graph**: single layer, parameters `M` (max out-degree), `ef_construction`, `ef_search`. **It is a single-layer proximity graph, not full HNSW. Do not call it HNSW in code, docs or viva** (INFERRED naming rule from the guide).
- **Determinism**: ties broken by `(distance, id)`. Entry point is the live node with the lowest `insertion_seq`. No global RNG in graph construction.
- **Layout rule (v1)**: node `i` owns vector slot `i`, nodes are stored in insertion order, slots are never reused.
- **Construction**: beam search with `ef_construction`, keep LIVE candidates, choose up to `M` with the diversity heuristic (keep a candidate only if it is closer to the new point than to every neighbour already kept; fill remaining room with the closest rejected ones), add edges both ways, prune any neighbour whose out-degree exceeds `M` with the same rule. **Reachability guard:** if pruning would drop the only incoming edge of a LIVE node, that edge is kept instead of the least preferred kept edge whose target has other incoming edges. Measured: on the recall fixture every LIVE node is reachable; on harder builds (M = 8, many identical vectors) the guard cut unreachable LIVE nodes from 24 to 6 in 42,000 (20 seeds), and a few small islands remain (see `HANDOFF.md` section 8).
- **Filling k**: search returns LIVE records only. If the beam finds fewer than `min(k, live)`, the beam doubles; if the whole reachable graph is not enough, exact search answers and `exact_fallback_queries` is incremented (always reported). A LIVE record that no edge reaches is therefore found only when the beam cannot fill k; keeping every LIVE node reachable is repair's job (B3, BFS check).
- **Linking helpers** (`fdb_internal.h`): `fdbi_link_node` runs the construction step from the entry and, by design, adds nothing when the node is the entry itself (insert and rebuild rely on this); `fdbi_link_node_from` runs it from any other LIVE start node, so repair can reconnect the entry. `fdbi_restore_node` appends a saved node with no edges, for `fdb_open`.
- **Counters**: `scored_revoked` counts every read of a soft-deleted vector by the engine, including reads during insert (construction), not only during searches.

### 4.2 Invariants (these are the acceptance tests)

| ID | Invariant | Checked by |
|---|---|---|
| I1 | For every directed edge u->v: v in `out[u]` iff u in `in[v]` | `fdb_check_invariants`, `test_graph_invariants` |
| I2 | `add_edge` and `remove_edge` are the only code that changes edge lists (`fdb.c` only creates empty lists and frees them at close and in insert rollback) | code review, plus a best-effort grep in `check_banned.sh` for direct list writes and list-helper calls outside `graph.c` and `reverse.c` (review is the real check; `test_graph_invariants.c` is exempt because it corrupts lists on purpose to prove the checker works) |
| I3 | No edge touches a ZEROED node (checked by `fdb_check_invariants`); and in a database that used only release modes, every edge endpoint is LIVE (REVOKED nodes from soft deletes keep their edges by design) | invariant checker, `test_repair` |
| I4 | Search never reads a ZEROED slot (`stats.scored_zeroed == 0`). After a release-mode delete the record is ZEROED, not REVOKED, so it cannot add to `stats.scored_revoked` either | stats counters, `test_repair`, `test_rebuild` |
| I5 | Returned IDs are always LIVE | `test_search_recall` |
| I6 | After release-mode delete, the vector slot and payload range are all zero bytes | `fdb-audit`, `test_audit_faults` |
| I7 | Vector reads go through one checked accessor: LIVE slots are readable; REVOKED slots (soft-deleted, baseline only) are readable but counted in `scored_revoked`; ZEROED slots are refused and counted in `scored_zeroed` | `test_vector_store` |
| I8 | Only `fdb_path.c` calls file-opening or file-changing functions (`fopen`, `freopen`, `open`, `creat`, `rename`, `remove`, `unlink`, `rmdir`, `mkdir`), apart from the test-helper exception in R3 | `check_banned.sh` |

"Zero violations in tested runs" is an empirical statement. Finite tests do not prove the absence of every bug.

### 4.3 Deletion modes

| Mode | Behaviour | Delivered by |
|---|---|---|
| `FDB_DEL_SOFT` | Mark REVOKED; keep vector and edges. Search may still score the record (counted in `scored_revoked`) but must return live results only, filling up to k. This is a **strong** baseline, not a strawman. Soft-deleting a REVOKED record again returns `FDB_ERR_ALREADY_DELETED`; a release-mode delete of a REVOKED record is allowed (that is how a soft-deleted record is finally erased). | K (P1) |
| `FDB_DEL_REPAIR` | Remove dead edges using incoming lists, reconnect affected neighbours from live candidates, zero the slot, validate. If reachability or integrity fails: one rebuild attempt; if still disconnected, explicit exact-search fallback or error. | B (algorithm), A (coordinator) |
| `FDB_DEL_REBUILD` | Reconstruct from live records only, in original insertion order, same parameters. Never copy old edges. This is the correctness reference for "never inserted". | B |

### 4.4 Delete coordinator state machine (A owns `delete.c`)

```
pause queries -> persist revocation intent (pending.bin) -> mutate (repair or rebuild)
 -> scrub owned ranges in RAM -> write the changed state to the files (atomic replace)
 -> validate invariants -> scan the files -> commit evidence -> resume
Any I/O, format or audit failure -> BLOCKED, no success status, no receipt.
```
First version: one writer, searches paused for the whole operation, fail closed after an interruption (automatic recovery is an extension).

### 4.5 Why "just undo the insertion" is wrong (viva material, INFERRED)

Later insertions may have chosen neighbours based on the deleted node's edges. Restoring old neighbour lists does not undo those dependent choices and can erase valid links added later. A mutation log records what happened, not what would have happened without the node. Exact replay therefore means recomputing from a valid checkpoint, which can approach full rebuild cost. Replay is a stretch goal and a valid negative result.

---

## 5. Interface contract (frozen in `include/fdb.h`)

Final signatures, delivered by K in Part 1. Functions owned by A or B exist from day one and return `FDB_ERR_UNIMPLEMENTED` until implemented, so everyone compiles against the same header from the start.

```c
typedef uint64_t FdbId;
typedef uint32_t FdbSlot;
typedef struct Fdb Fdb;                       /* opaque */

typedef enum {
  FDB_OK = 0, FDB_ERR_BAD_ARG, FDB_ERR_BAD_DIM, FDB_ERR_NONFINITE,
  FDB_ERR_DUP_ID, FDB_ERR_NOT_FOUND, FDB_ERR_ALREADY_DELETED,
  FDB_ERR_OOM, FDB_ERR_IO, FDB_ERR_BAD_FORMAT, FDB_ERR_DIRTY_STATE,
  FDB_ERR_PATH_REJECTED, FDB_ERR_AUDIT_FAIL, FDB_ERR_INVARIANT, FDB_ERR_UNIMPLEMENTED
} FdbStatus;

typedef enum { FDB_DEL_SOFT, FDB_DEL_REPAIR, FDB_DEL_REBUILD } FdbDeleteMode;

typedef struct { uint32_t dim, M, ef_construction, ef_search; uint64_t seed; } FdbOptions;
typedef struct { FdbId id; double distance; } Hit;

typedef struct {                               /* counters, reset with fdb_stats_reset */
  uint64_t distance_calls;
  uint64_t scored_revoked;                     /* soft-deleted nodes read by search (baseline: expected > 0) */
  uint64_t scored_zeroed;                      /* I4: must always be 0 */
  uint64_t exact_fallback_queries;             /* searches served by the exact fallback (must be reported) */
  uint64_t live_count, revoked_count, zeroed_count;
} FdbStats;

FdbStatus fdb_create(const FdbOptions *opt, Fdb **out);          /* K, in memory */
FdbStatus fdb_insert(Fdb *db, FdbId id, const float *vec);       /* K */
FdbStatus fdb_search(Fdb *db, const float *q, size_t k,
                     Hit *hits, size_t *count);                  /* K */
FdbStatus fdb_search_exact(Fdb *db, const float *q, size_t k,
                           Hit *hits, size_t *count);            /* K, answer key */
FdbStatus fdb_delete(Fdb *db, FdbId id, FdbDeleteMode mode);     /* K soft; A coordinator; B repair/rebuild */
FdbStatus fdb_stats(const Fdb *db, FdbStats *out);               /* K */
FdbStatus fdb_check_invariants(const Fdb *db, char *report, size_t cap); /* K: FDB_OK, or FDB_ERR_INVARIANT with text in report */
void      fdb_stats_reset(Fdb *db);                                  /* K */
uint64_t  fdb_graph_hash(const Fdb *db);  /* K: canonical fingerprint over LIVE node IDs and sorted
                                             edges between LIVE nodes; ignores slots,
                                             capacity and non-LIVE nodes; a test
                                             fingerprint, not a security hash */
FdbStatus fdb_save(Fdb *db, const char *dir);                    /* A */
FdbStatus fdb_open(const char *dir, Fdb **out);                  /* A */
void      fdb_close(Fdb *db);                                    /* K */
const char *fdb_status_name(FdbStatus s);                        /* K: e.g. "FDB_ERR_DUP_ID" */
```

**Internal hooks** (declared in `fdb_internal.h`, so A and B never need to guess):

```c
FdbStatus fdb_repair_delete(Fdb *db, FdbSlot revoked_slot);     /* B, repair.c   */
FdbStatus fdb_rebuild_live(Fdb *db);                             /* B, rebuild.c  */
FdbStatus fdb_scrub_slot(Fdb *db, FdbSlot slot);                 /* A, uses fdb_wipe */
```

**Ownership rules (carried from the guide)**
- The caller keeps its input vector; insert makes exactly one engine-owned copy.
- Every allocation has one owner and one cleanup path. Use checked multiplication before `N*d*sizeof(float)`.
- Reject NaN and Inf vectors before any heap comparison.
- `fdb_search` and `fdb_search_exact` need `hits` to hold room for `k` entries; `distance` is squared Euclidean. `FdbOptions.seed` is reserved for the multi-layer stretch; the single-layer graph is deterministic without it.
- Output pointers are cleared on failure. Repeated deletion must not corrupt counts or edges; it returns `FDB_ERR_ALREADY_DELETED` for a ZEROED record and for a repeated soft delete (a release-mode delete of a REVOKED record goes ahead, see 4.3). In v1 a deleted ID cannot be inserted again (`FDB_ERR_DUP_ID`).
- Never `fwrite` a struct. Use explicit little-endian integers and IEEE-754 binary32; range-check every length and offset against the real file length.

**Database directory contents (the allowlist in `fdb_path.c`)**
`FDB_MARKER`, `meta.bin`, `vectors.bin`, `nodes.bin`, `edges.bin`, `pending.bin`, `events.bin`, `payloads.bin` (optional), plus `<name>.tmp` for each of those except `FDB_MARKER`, used only for atomic replace (`fdb_path_replace_db_file`). Nothing else may be opened. Byte layout is A's `docs/FORMAT.md`; slots are never reused in v1.

---

## 6. Part 1: Kirtan's tasks and exit gate

### 6.1 Order of work (each step ends with its tests passing)

| Step | Deliverable | Done when |
|---|---|---|
| 1 | `fdb.h`, `fdb_internal.h`, Makefile skeleton, `fdb_path`, `fdb_wipe`, banned-call and header-freeze scripts, `fdb` CLI skeleton | `make verify-p1` runs and reports; path guard tests pass |
| 2 | Distance, vector store with checked accessor, exact search | Hand-calculated fixtures match; `test_vector_store` passes |
| 3 | Heaps and hash map (`test_heap`, `test_hashmap`) | Randomised tests match a sorted reference; ties correct |
| 4 | Graph, reverse lists, `add_edge`/`remove_edge` | `test_graph_invariants` passes under ASan and UBSan |
| 5 | Insert and search; recall against exact | Recall number recorded (see G7) |
| 6 | Soft delete with `scored_revoked` counter; `fdb_check_invariants`; fuzz test | `test_soft_delete` and `test_ops_fuzz` pass |
| 7 | Stubs for repair, rebuild, scrub, save, open (with `test_stubs`); handoff package | G1 to G10 all pass |

### 6.2 Exit gate (all must hold before handing over)

| Gate | Condition |
|---|---|
| G1 | Clean checkout builds with `make all` using `-std=c17 -Wall -Wextra -Wpedantic -Werror` |
| G2 | `make verify-p1` exits 0 on a clean checkout |
| G3 | All unit tests pass under AddressSanitizer and UndefinedBehaviorSanitizer |
| G4 | `scripts/check_banned.sh` passes; only `fdb_path.c` opens files |
| G5 | `test_canary` passes: canary files placed beside the DB directory are unchanged after the full suite |
| G6 | `test_ops_fuzz`: 10,000 seeded random insert/search/soft-delete operations with invariants I1, I5, I7 checked throughout |
| G7 | Recall@10 against exact search is **measured and recorded** on the fixed fixture: 2,000 clustered 32-D vectors (20 clusters, spread 8.0, seed 20261106), 200 held-out queries, M=16, efC=100, efS=64. Target: at least 0.90. Measured at handoff: 0.9945 (recorded in `HANDOFF.md` and `scripts/recall_recorded.txt`) |
| G8 | Soft delete hides a record from results while, for queries near that record, `scored_revoked > 0` (the baseline is honest) |
| G9 | Every A or B function returns `FDB_ERR_UNIMPLEMENTED` through the real headers (`fdb.h` and `fdb_internal.h`), with a test that checks it |
| G10 | Kirtan can trace one insert, one search and one delete on paper for a 5-node graph (the viva rule: do not submit code you cannot explain) |

---

## 7. Part 2a: Friend A (storage and audit)

| Task | Output | Acceptance |
|---|---|---|
| A1 | `docs/FORMAT.md`, `docs/THREAT_MODEL.md` (can start during Part 1) | Lists exactly which files the scanner covers and what "erased" means; exclusions stated |
| A2 | `fdb_gen.c`, `csv_writer.c` | Fixed-seed 2D demo set (about 200 points, 5 clusters, bridge region), 128-D set, short labelled notes using a simple feature-hashing vectoriser (label it lexical similarity); `csv_writer` is a small shared module used by `fdb-bench` |
| A3 | `format.c`, `persist.c`: `fdb_save`, `fdb_open`; tested by `test_persist.c` | Save and reopen gives identical search behaviour; truncated or corrupt files are rejected explicitly |
| A4 | Soft delete persisted; scanner can find the leftover bytes | Demonstrates the ghost: record hidden in search, vector still in `vectors.bin` (checked with a simple byte search until A5 exists) |
| A5 | `fdb_audit.c`: independent parser | Reads files read-only; checks revoked slots are zero, tails, unexpected files; pattern scan across chunk boundaries; classifies duplicate live vectors separately; exits nonzero on failure |
| A6 | `fdb_scrub_slot` and the full `delete.c` coordinator | State machine in 4.4; no success status before scrub, validation and scan |
| A7 | `test_audit_faults.c` | Each planted fault is detected: forgotten slot, duplicate in a temporary file, stale incoming edge, nonzero tail, truncated header, interrupted delete, altered receipt (if receipts built). Each test names which checker catches it: `fdb-audit` or `fdb_check_invariants` after reopen |
| A8 | `recovery.c` | A pending intent blocks reopen, then recovers or refuses with a precise message |
| A9 (stretch) | `sha256.c`, `receipt.c`, `test_receipts.c` | SHA-256 of "abc" equals `ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad`; chain verifies against a separately retained head; modified or reordered chains rejected |

**Scanner independence rule.** `fdb_audit.c` must have its own file-walking parser. It may share the format document and the hash code, but it must not call engine code to find where copies are.

**Receipt claim wording (INFERRED, from the guide).** A receipt binds an event to file digests and scan results relative to a trusted chain head. It does not prove no other copy exists.

---

## 8. Part 2b: Friend B (repair and experiments)

| Task | Output | Acceptance |
|---|---|---|
| B1 | `docs/EXPERIMENT_PROTOCOL.md` (can start during Part 1) | Datasets, deletion patterns (random, clustered, high in-degree), metrics, fixed parameters, held-out query set |
| B2 | `rebuild.c`: `fdb_rebuild_live` | Reads only LIVE records in insertion order; result equals an independently filtered build under the same parameters (equal `fdb_graph_hash`); all-deleted and single-record cases pass |
| B3 | `repair.c`: `fdb_repair_delete` | Uses `incoming[x]` and `outgoing[x]` (copy lists before mutating); no dead edges; reachability checked by BFS; one rebuild attempt on failure, then labelled exact fallback |
| B4 | `fdb_compare.c` | Three worlds: H (build, then delete), C (never inserted), E (exact on live set). Compares ordered IDs and scores on a fixed query set |
| B5 | `fdb_bench.c` | CSV rows with dataset checksum, seed, live count, deletion-ID hash, mode, parameters, compiler flags, timings. Separate columns for mutation, scrub, scan and total, plus fallback counts (`exact_fallback_queries`); uses A's `csv_writer` |
| B6 | `test_rebuild.c`, `test_repair.c`, `test_counterfactual.c` | Entry node, bridge region, high in-degree, random and clustered deletions all pass |
| B7 (stretch) | `fdb_svg.c` | 2D graph picture with repaired edges coloured |
| B8 (stretch) | Replay experiment | Append-only history plus one deletion batch only. If it cannot beat rebuild at equal correctness, report it as a measured negative result |

**Measurement rules (INFERRED, from the guide).** Compare identical live sets, queries, flags and machine. Report mutation-only and fully-audited time separately; a full scan is O(file bytes) and may dominate. Tune on one query set, evaluate on another. Report median and range across seeds. Include the rebuild's real quality advantage if it wins. The proposed target "repair recall within 2 percentage points of rebuild" is a target, not a result.

**Counterfactual caution.** Do not compare only before and after deletion: removing a returned record changes results even with exact search. Always compare against the never-inserted index C.

---

## 9. Safety and containment

**What "delete" means here.** In release modes `fdb_delete` takes a record ID and zeroes that record's bytes inside the database's own files; soft delete only marks the record. No ForgetDB command or API takes a path to delete. The only folder removals are `make clean` (the fixed `build/` folder) and the test helper (inside `build/tmp/`); nothing removes documents or system files.

We can make deleting outside the project structurally very hard and testable. We cannot promise a program has zero bugs, so layer 3 is the real backstop.

**Layer 1: the code has no way to do it**

| Rule | Detail |
|---|---|
| R1 | All file access (open, create, remove, rename, make directory) goes through `fdb_path.c`. File names inside a database folder come from the fixed list in section 5 |
| R2 | File names are plain names: no path separators, no `..`, no absolute paths. The directory argument may be relative or absolute; its last component must not be a symbolic link (checked with `lstat`) and must not be `.` or `..` (a bare `.` is allowed); earlier components may be links (macOS `/tmp` is one) and are resolved with `realpath`. The resolved folder must not be `/` or the user's home folder (taken from `$HOME`, from the password database, and under `sudo` also the invoking user's home). No folder directly under `/` (such as `/media`) is ever created or marked. A symlinked file is never opened, a file with more than one hard link is never opened for writing, and a marker file only counts if it has exactly one link |
| R3 | No `system`, `popen`, `exec*`, `syscall`, `nftw`, `rmdir`, `unlink` or `remove` outside `fdb_path.c`; no recursive delete anywhere. `check_banned.sh` scans `src/`, `tools/`, `tests/` and `include/`. The only exception is `tests/support/test_util.h`, which may create and remove temp folders under `build/tmp/` with the fixed prefix `fdbt_`. `fdb_path.c` itself may remove only allowlisted file names inside a database folder, plus, when creating a folder or marker fails halfway, the half-written marker and the empty folder that the same call had just created |
| R4 | `fdb-audit` opens everything read-only (`check_banned.sh` checks `tools/fdb_audit.c`, and every `tools/` helper it includes, for write functions, write modes, open flags, mutating engine calls, and stream writes other than to stdout/stderr) |
| R5 | `make clean` removes only the fixed relative folder `build/`, and only when run from the project folder. That is the only removal command in the Makefile and scripts: building, testing and verifying never run `rm` (the test programs remove only their own temp files, R3) |
| R6 | A directory is writable by ForgetDB only if it contains `FDB_MARKER` with the exact marker text of its kind: a **database** folder (engine files) or an **output** folder (tool outputs). The kinds never mix, and a hand-made marker with other text does not count. A marker is created only for a new folder (`fdb_path_create_dir`) or an empty one (`fdb_path_mark_empty_dir`); `fdb_save` (A) uses these. `test_path_guard` exercises every case. This stops a typo or hostile argument from pointing the tool at `~/Documents` |
| R7 | Tools write only through the output API of `fdb_path.c`: plain file names with an extension from {`.csv`, `.fvecs`, `.svg`, `.txt`, `.bin`} that are not engine file names, into an **output** folder (`data/`, `results/`, test folders under `build/tmp/`; `fdb demo prepare` marks each folder it creates as an output folder). Tools never write into a database folder, and the engine never writes into an output folder. Inputs are read through its read API with the same name and symlink rules |

**Layer 2: tests prove it**
- `test_path_guard`: rejects every pattern above and a missing marker.
- `test_canary`: canary files beside the DB directory are byte-identical after the whole suite and after random bad inputs.
- `check_banned.sh`: fails on banned calls (including aliases through `#define`, function pointers and `(name)(...)`), on raw `malloc`/`calloc`/`realloc` in `src/` (engine code uses `fdb_alloc.h`), on direct edge-list changes outside `graph.c`, on symbolic links among the sources, and on removal commands in the Makefile and scripts. It strips comments and string contents with perl (not the compiler, so it works the same with GCC and Clang, and with the bash 3.2 that macOS ships). It runs a built-in self-test of known-bad and known-good snippets every time and fails closed if perl is missing, a file cannot be read, or the self-test fails. Its patterns are still best effort; code review is the real check.

**Layer 3: the operating system enforces it even if our code is wrong**
Run builds, tests and demos in a Docker container, a virtual machine, or a separate low-privilege user account that can see only the project folder. Use synthetic data only. Treat this as the hard guarantee, and layers 1 and 2 as defence in depth.

**If we add an AI chat front end later (optional, not part of the core).** The chat layer gets no shell and no file tools. Its only action is `forget(record_id)`, which checks the ID exists, asks for confirmation, and supports a dry-run mode.

---

## 10. Verification package (`make verify`)

`scripts/run_verify.sh` prints a PASS/FAIL table and returns nonzero if any check fails. It runs the build itself first (V1), so a build failure still produces the table. Targets: `verify-p1` (Kirtan), `verify-a`, `verify-b`, `verify` runs all, and `test` runs every test program that exists. A missing required test file is a FAIL. The log is `build/verify/<mode>.log`.

| Check | What it does | Part |
|---|---|---|
| V1 | Build with `-std=c17 -Wall -Wextra -Wpedantic -Werror` | P1 |
| V2 | All unit tests under ASan and UBSan | P1, A, B |
| V3 | `check_banned.sh` (R1, R3, R4, R5, I2, I8); R2, R6 and R7 are tested by `test_path_guard` | P1 |
| V4 | `check_header_frozen.sh` against `scripts/header.sha256` | P1 |
| V5 | `test_canary` | P1 |
| V6 | 10,000-operation fuzz with invariant checks | P1 |
| V7 | Recall@10 versus exact, printed. Fails below the G7 target or more than 0.02 below the value in `scripts/recall_recorded.txt` (the STATUS value) | P1 |
| V8 | Determinism: two builds from the same input give the same `fdb_graph_hash` (`test_determinism`) | P1, B |
| V9 | Soft-delete baseline shows `scored_revoked > 0` on queries near the deleted record; release modes show `scored_zeroed == 0` and `scored_revoked == 0` | P1, B |
| V10 | Stubs return `FDB_ERR_UNIMPLEMENTED` until replaced | P1 |
| V11 | Save and reopen equality, corrupt-file rejection (`test_persist`) | A |
| V12 | All planted faults detected (`test_audit_faults`) | A |
| V13 | Rebuild equals filtered build; repair leaves no dead edges (`test_rebuild`, `test_repair`) | B |

Passing sanitizers and tests shows no failures were found in the tested runs. It does not prove memory safety for every input.

---

## 11. Handoff package and rules for the three of us

**Kirtan delivers (zip plus Git tag `part1-complete`)**
1. Source tree as in section 3 with Part 1 files complete.
2. `docs/HANDOFF.md` with the filled STATUS block below.
3. A passing `make verify-p1` log saved as `results/p1_verify.txt`.
4. A 30-minute walkthrough: one insert, one search, one soft delete on a 5-node graph, on paper and in the debugger.

**STATUS block template (filled at handoff; leave nothing blank)**
```
Part 1 tag/commit: ____          Date: ____
make verify-p1: PASS / FAIL (log: results/p1_verify.txt)
Recall@10 measured: ____  (fixture: ____, M/efC/efS: ____)
Known issues: ____
Compiler and version: ____       OS: ____
Header hash recorded in scripts/header.sha256: ____
```

**Team rules**
- One Git repository; each person works on a branch and merges at least weekly. Tag a working version every week.
- Edit only your own files. If you need a change in another person's file, open an issue or ask in the group; do not rewrite it.
- `include/fdb.h` changes need all three to agree, then update `scripts/header.sha256` in the same commit.
- `src/core/fdb_internal.h`: adding fields or helper functions is fine if you tell the group; changing the signature of a hook (section 5) needs all three to agree.
- Write the failing test first, then the fix.
- Environment: Linux or macOS (or WSL on Windows) with GCC or Clang that supports AddressSanitizer and UndefinedBehaviorSanitizer. The Makefile, shell scripts and `lstat` in `fdb_path.c` assume POSIX. Record compiler and OS versions in STATUS.
- Never claim an unmeasured result. Targets stay labelled as targets; results come from saved runs in `results/`.
- Everyone must be able to explain the whole path (insert, search, delete, scan). The viva covers the full project, not one module.
- AI-assisted code is allowed by the course (confirmed by Kirtan); still state in the report which parts were AI-assisted.

**Instructions for an AI assistant continuing this repository** (paste to your Claude)
> Read `docs/ARCHITECTURE.md` and the STATUS block in `docs/HANDOFF.md` first. Run `make verify-p1` before changing anything (and your own `make verify-a` or `make verify-b` as you go). You are working only on files owned by [A or B] in section 3. Do not modify `include/fdb.h`. Replace stubs without changing their signatures. Write a failing test before each change. Never add `system`, `popen`, `exec*`, recursive deletes, or any file access outside `src/safety/fdb_path.c`. Keep coordinates only in the vector store. Report measured numbers only from saved runs, and label everything else as a target. If something in this file conflicts with the code, stop and ask the human.

---

## 12. Milestones (relative; set real dates once the submission date is known)

| Phase | Kirtan | Friend A | Friend B |
|---|---|---|---|
| P1, first half | Steps 1 to 4 of section 6 | `FORMAT.md`, `THREAT_MODEL.md`, `fdb_gen.c` | `EXPERIMENT_PROTOCOL.md`, study invariants |
| P1, second half | Steps 5 to 7, handoff | Review the header, prototype the parser on paper fixtures | Prototype rebuild logic against the header |
| P2, middle | Review PRs, fix core bugs, write his report section | A3 to A6 | B2 to B3 |
| P2, later | Integration, demo script | A7 to A8, scanner polish | B4 to B6 |
| Final | Freeze features, run `make verify`, rehearse demo and viva, tag release | same | same |

**Integration order.** (1) A's save/open and scanner work against soft delete. (2) B's rebuild plugs into A's coordinator. (3) B's repair plugs in with rebuild as fallback. (4) Receipts and replay only if time remains.

**Release levels.** Minimum safe-to-ship: search, persistence, exact reference, soft-delete baseline, canonical rebuild, owned-slot scrub, independent scanner, tests, benchmarks. Full target: local repair, failure handling, receipts, counterfactual evaluation. Stretch: replay, multi-layer HNSW, larger workloads. Stop a stretch goal if it threatens the tested core.

---

## 13. Risks

| Risk | Early signal | Response |
|---|---|---|
| Graph takes too long (critical path) | Step 4 of section 6 (graph tests) not passing by the end of P1's first half | Smaller dataset; keep exact search as the oracle; defer everything else |
| Fixed single entry point lowers recall | Recall below the G7 target after tuning M and ef | Try a small set of deterministic entry points; record the change and re-run the determinism check |
| Repair breaks reachability or recall | Targeted deletions fail invariants | Rebuild fallback; keep the failing fixture as a regression test |
| Replay is unsafe | Replay differs from rebuild | Disable in release; report as a negative result |
| Audit time dominates | Scan and hash dominate latency | Report the breakdown; incremental audit is future work |
| No history effect found | H and C agree on tested queries | Report the null result; do not change the test until it appears |
| Memory or format bugs | Sanitizer failures, corrupt loads | Freeze features, add regression fixtures before benchmarking |
| Dataset unavailable | Download or licence unconfirmed | Finish on synthetic data; resolve public data before external-validity claims |
| Teammates blocked | Questions to Kirtan during P2 | Fix the docs, not just the answer; update this file |

---

## 14. Demo and viva

**Demo (about 30 seconds; commands are planned, not yet implemented).** Load the tiny synthetic set and search for a record. Soft-delete it: search no longer returns it, but `fdb-audit` finds its stored vector bytes. Run the release delete on an identical copy: slot is zero, no dead edges, scoped audit passes. Compare results with the never-inserted build and show recall, mutation time and audit time. Show the scope line on screen: *"Audit covers engine-owned logical files in this directory. The synthetic source fixture is outside the scope. No physical-device erasure claim."* If a scan fails, show FAIL with the file and offset. Never print a hard-coded green badge or an unmeasured number.

**Safe claim wording.** "The checker found no unauthorised copy in these enumerated logical files, under this format and scan procedure." Avoid "all data is provably gone", "search cannot reveal that deletion occurred", and "first auditable vector deletion system".

**Viva split.** Kirtan: graph, heaps, hash map, search, soft delete, safety layers. A: file format, scanner, scrub, threat model, receipts. B: repair, rebuild, counterfactual design, benchmarks. Everyone prepares: why a full rebuild is not always enough, why undoing one insertion fails, what the receipt does not prove, what happens if deletion is interrupted, and why this is a single-layer graph and not HNSW.

---

## 15. References (as cited in the project guide)

Results below are each paper's own reports, not reproduced by us. While preparing this file only the Culatana and Li paper's text was fetched and read (the fetched text looked complete). Ghost Vectors was seen through search excerpts and Ghost Echoes through a summary article; the rest are cited from the project guide, and the arXiv IDs for Xu, Yamashita and Xiao also appear in Culatana and Li's reference list. Re-read each paper before quoting its numbers.

- Chakraborttii et al., *Ghost Vectors*, arXiv:2606.18497 (2026). Soft-deleted vectors recoverable from index files in three systems; key-rotation timing at N=500.
- Mukkuzhi et al., *Ghost Echoes*, arXiv:2608.20352 (2026). Topology repair; its main metric compares pre- and post-delete results, so a never-inserted control is needed.
- Culatana and Li, *Beyond Output Filtering*, arXiv:2609.19456 (2026). Output safety versus traversal safety; on unmodified Faiss the built-in selector left distance work unchanged; honest-but-buggy operator model; clean rebuild had the best raw recall.
- Xu et al., *IP-DiskANN*, arXiv:2502.13826 (2025). In-place graph updates (prior art for repair).
- Yamashita, Amagata, Matsui, *How Should We Evaluate Data Deletion in Graph-Based ANN Indexes?*, arXiv:2512.06200 (2025). Logical versus physical deletion versus rebuild trade-off.
- Xiao et al., arXiv:2407.07871 (2024). Unreachable points under updates.
- Malkov and Yashunin, *HNSW*, arXiv:1603.09320 (2016). Why our single-layer graph is not HNSW.
- NIST SP 800-88 Rev. 2 (2025). Media sanitisation is separate from application-level checks.
- NIST FIPS 180-4. SHA-256 specification.

---

## Change log

- 1.0 (6 Nov 2026): first version.
- 1.1: review pass 1 (15 patches): node states and read counters, `fdb_graph_hash`, `fdb_stats_reset`, banned-call scope, platform note, entry-point risk, reference note.
- 1.2: review pass 2: syllabus honesty note (arrays, not linked lists), file-access rules for tools (R7), directory-argument rule (R2), state machine writes files before scanning, `FDB_ERR_INVARIANT`, fallback counter, missing tests and `csv_writer`, wording and label fixes.
- 1.3: review pass 3 (automated cross-reference check): every test file tied to a gate, step, task or check; tombstone rule and `zeroed_count`; `fdb-audit` naming in V12.
- 1.4 (Part 1 built): recorded what the code actually does. Arrays chosen (no linked list); hash map is open addressing with linear probing; `fdb_status_name` added to the header; `<name>.tmp` allowed for atomic replace; layout, construction and k-filling rules in 4.1; G7 fixture fixed (spread 8.0, because well-separated clusters gave recall 1.000 at every beam width) and measured 0.9945; recorded recall lives in `scripts/recall_recorded.txt`; `stub_status.h`, `.gitattributes`, `fdb trace` added; verify script builds first; AI use confirmed allowed; submission date: none set.
- 1.5 (after the independent review): marker kinds (database and output folders), R2 tightened (`link/.`, hard links, nothing under `/`, home from the password database), output names never engine names, soft-deleted records can still be erased by a release mode, `fdbi_link_node_from` and `fdbi_restore_node`, `fdb_alloc` wrappers with an OOM test hook, I2/I3 wording, `scored_revoked` meaning, compiler-independent `check_banned.sh`.
- 1.6 (after the second independent review): `check_banned.sh` rebuilt around one perl rule engine with a self-test (aliases, `syscall`, symlinked sources, `include/`, audit helpers, fewer false alarms); building never runs `rm` (`ar rcs` without `rm -f`); the config stamp includes the compiler's version line; verify marks tests "not run" after a failed build; `link//child` parents refused; no folder directly under `/` is marked; markers must have one link; `sudo` user's home protected; stronger tests (I1 after random edits, full "changes nothing" fingerprint in `test_stubs`, beam widening, OOM at table growth points, 3 more corruption cases); restore and entry updates made linear.
- 1.7 (extra checks: static analysis, coverage, 100-seed fuzzing, -O0/-O3): reachability guard in pruning; a vector store not set up (dim 0) refuses to grow instead of dividing by zero; `SUDO_USER` read once; tests for every path coverage showed unrun (REVOKED to ZEROED, entry repair, edge-add rollback on OOM, visited wrap, and more); a wrong assumption in the fuzz test fixed.
- 1.8 (WSL-like checks): full verification with GCC 11, 12, 13 and Clang 14, 18 (sanitizers on); WSL1 path simulated; the Makefile now stops with a clear message if any file has Windows (CRLF) line endings.
- 1.9 (third review, by ChatGPT; all 8 findings reproduced and fixed): a failing folder listing no longer counts as empty; the test cleanup helper refuses symlinked parents; inserts refuse to wrap `insertion_seq` and the checker verifies `next_seq`; `fdb_path_sync_dir` fails closed; initializer lists in `check_banned.sh`; out-of-memory test covers vector bytes and rebuilds the database per failure index; recall gate requires numbers; hash-map size overflow guard; `run_verify.sh` detects a machine that cannot run LeakSanitizer.
- 1.10 (v5 follow-up): test-helper writes and other mutations use no-follow
  parent-directory descriptors; hard-linked writes are refused before
  truncation; the cleanup regression uses an existing symlink-target child;
  the LeakSanitizer probe uses the verifier timeout when available. Public
  API and graph/search parameters are unchanged. Current validation is in
  `docs/PATCH_NOTES_V5.md` and `results/p1_verify.txt`.
- 1.11 (v6: Claude's check of ChatGPT's v5): v5's test-helper hardening
  kept unchanged. Added two test cases that planted bugs showed were
  missing: a file named `build/tmp/fdbt_*` directly in `build/tmp` (only the parent-folder check
  refuses it) and a last-name symlink to a single-link file. Re-ran
  everything with leak detection on (v5's machine could not), on GCC 11,
  12, 13 and Clang 14, 18, under Valgrind, as a non-root user and from a
  fresh unzip; 66 planted bugs (all caught) and a trace of every delete
  call the tests make. One unchecked read in `test_vector_store` is now
  checked (Clang's analyzer flagged it). `docs/PATCH_NOTES_V5.md` added to the file tree. The tag
  `part1-complete` again marks the current handoff.
- 1.12 (package v7, team kit): `docs/TEAM_SETUP.md` (WSL2, Git, GitHub,
  using an AI assistant) and `docs/PHASES.md` (Part 2 split into stops with
  a check, a tag and a report each, sync points S1 to S3 between A and B,
  and the prompts to paste). No code changes.
