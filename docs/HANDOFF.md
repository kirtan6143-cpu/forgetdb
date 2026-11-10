# ForgetDB Part 1 Handoff

From Kirtan (Part 1) to Friend A (Part 2a: storage and audit) and Friend B
(Part 2b: repair and experiments). **New laptop? Start with
`docs/TEAM_SETUP.md`, then work in the stops of `docs/PHASES.md`.** Read this file, then
`docs/ARCHITECTURE.md` (the single source of truth). Everything you need to
continue without asking Kirtan is in these two files, the headers and the
passing tests.

---

## 1. STATUS block

```
Part 1 tag/commit: part1-complete (see `git log -1`)   Date: 7 November 2026
make verify-p1: PASS (log: results/p1_verify.txt), leak detection ON
Recall@10 measured: 0.9945  (fixture: 2,000 clustered 32-D vectors, 20 clusters,
                    spread 8.0, seed 20261106, 200 held-out queries;
                    M/efC/efS: 16/100/64). Recorded in scripts/recall_recorded.txt
Known issues: see section 8 (none failing; limits listed)
Compiler and version: gcc 13.3.0 (Ubuntu 13.3.0-6ubuntu2~24.04.1). Full make
                    verify-p1 (sanitizers and leak checks on) also passes with
                    gcc 11, gcc 12, clang 14 and clang 18; recall 0.9945 with each
OS: Ubuntu 24.04.5 LTS (x86_64). Not run on real WSL (no Windows machine
                    available): run make verify-p1 on your laptop first.
Header hash recorded in scripts/header.sha256: see that file (check V4 compares it)
```

This package is **v6**. It is ChatGPT's v5 (see `docs/PATCH_NOTES_V5.md`)
checked and re-run by Claude, plus two more test cases. What v6 adds:
- v5's fixes are kept as they are: the test helpers in
  `tests/support/test_util.h` now open every folder without following
  links, refuse hard-linked files before emptying them, and stay inside
  `build/tmp/fdbt_*` folders. The engine (`src/`, `include/`), the
  Makefile and `tools/` are byte-for-byte the same as v4.
- v5's machine could not run the leak checker (its table said SKIP). Here
  it ran, and every test passes with leak checks on.
- 9 bugs were planted in the new helper code, one per fresh copy. 6 make
  the tests fail. The other 3 remove one check while a second check still
  refuses the same input, so behaviour does not change and no test can see
  it. Two of the 6 were missed by v5's tests (writing a file named
  `build/tmp/fdbt_x.txt` straight into `build/tmp`; writing through a symlink
  that is the last part of the name), so v6 adds those two test cases.
- Every delete, rename and truncate call the whole test suite makes was
  recorded with `strace`: all of them are inside `build/tmp/fdbt_*` folders.

Earlier evidence. Items marked (re-run for v6) were run again on this exact
code; the others were measured on v4, whose engine code is identical:
- **Independent review.** A separate reviewer that had not seen the work
  read the spec and the code and tried to break it. It reported 20 defects
  and several doc mismatches that the tests had missed (the worst: the
  banned-call check passed everything when the compiler was Clang; following
  this handoff's stub workflow would have broken a Part 1 test; a pruning
  buffer could overflow). All were fixed and each now has a test.
- **Second independent review** of those fixes reported 14 more issues (12
  confirmed): mostly gaps in `check_banned.sh`, tests that could pass while
  the property they claimed was broken, a `link//child` folder trick, and
  doc mismatches. None let `make verify-p1` show PASS while a row failed.
  All were fixed; the one not covered by a test is noted in section 8.
- **Extra checks after the reviews.**
  - (re-run for v6 on the tests) GCC's `-fanalyzer` found nothing. Clang's static analyzer found 2
    small issues (a store that was never set up could divide by zero;
    `SUDO_USER` was read twice). Both are fixed; the first has a test.
  - Line coverage of the engine is 90 to 100% per file. Every path that
    coverage showed no test ran (including erasing a soft-deleted record,
    REVOKED to ZEROED) now has a test. The error paths still not run are
    listed in section 8.
  - The fuzz test was run with 100 different seeds (1,000,000 random
    operations under the sanitizers). That found a wrong assumption in the
    test itself (fixed) and a known weakness of this kind of graph, where
    pruning can leave a record unreachable. It is now reduced by a guard
    and has a test (section 8 gives the numbers). After the fixes all 100
    seeds pass.
  - All 11 tests also pass built at -O0 and -O3 with the sanitizers on,
    with the same recall.
- **(re-run for v6) WSL-like checks (real WSL needs a Windows machine, which I do not
  have).** Full `make verify-p1` with the compilers WSL's Ubuntu releases
  use (GCC 11, 12, 13; Clang 14, 18) all pass. The WSL1 path was simulated
  (leak checks switch off with a SKIP row, everything else passes). Windows
  line endings are now caught by the Makefile before anything runs, with a
  message naming the files and the fix.
- **Third review, by a different AI (ChatGPT).** It reported 8 findings. I
  reproduced each one myself before changing anything; all 8 were real,
  mostly narrow edge cases, and all are fixed:
  1. a folder-listing error could let a non-empty folder be marked writable;
  2. the test cleanup helper could follow a symlinked parent folder;
  3. a restored huge sequence number could make a later insert wrap to 0;
  4. folder sync reported success when the disk could not sync;
  5. `{ remove }` in an initializer list slipped past `check_banned.sh`;
  6. the out-of-memory test ignored vector bytes and could skip an allocation;
  7. the recall gate accepted a non-number;
  8. a hash-map size calculation could overflow before its guard.

  Each now has a test, except 1 and 4: those were confirmed fixed with a
  fault-injection probe (GNU `ld --wrap`), see section 8. Its run also
  showed that sandboxes which block the leak checker made every test fail;
  `run_verify.sh` now detects that and shows one SKIP row instead.
- **(re-run for v6) Planted bugs.** On the v6 code, 66 deliberate bugs were planted one
  at a time, each in its own fresh copy, and **all 66 made
  `make verify-p1` fail** (including a real memory leak, a wrapping
  sequence number, a missing overflow guard, and a cleanup helper that
  follows symlinked parents). Examples: search returning soft-deleted records,
  a missing incoming-list update, a no-op wipe, the marker check removed,
  symlinks or hard links allowed, `link//child` accepted, the exact
  fallback returning nothing, the beam never widening, the insert rollback
  removed, invariant checks deleted, the reachability guard removed, wrong
  counts when a soft-deleted record is erased, a stub that wipes a
  soft-deleted record, NaN accepted from file bytes, a header change,
  `system()`, `syscall()`, a `#define` alias of `rename`, an `rm` line in
  the Makefile, a symlinked source file, an fdb-audit that writes. Earlier
  rounds exposed three test gaps; each now has a test, which is why all 66
  are caught. One more (a folder created directly under `/`) was caught in
  an earlier run and left out of the final one, because a broken copy would
  really create a folder at the top of the machine. This shows the checks
  can fail; it does not prove there are no other bugs.
- (re-run for v6) All test programs and `fdb selftest` run clean under Valgrind (no errors,
  no definite or indirect leaks); every test also passes when built with
  Clang (same recall, 0.9945); the suite passes as an ordinary (non-admin)
  user and from a fresh unzip into an empty folder.
- Every combination of the five flags in `tests/support/stub_status.h`
  compiles cleanly, so finishing your functions in any order never breaks
  the build.

---

## 2. Setup (do this first, on your own machine)

**WSL on Windows:** use **WSL2** (in PowerShell, `wsl -l -v` shows VERSION 2;
on WSL1 leak checks are switched off and the table says so). **Work inside
the Linux file system** (for example `~/forgetdb`), not under `/mnt/c/...`:
the Windows drive does not handle symbolic links, hard links and Unix
permissions the same way, and the safety tests create them on purpose.

```sh
sudo apt update && sudo apt install -y build-essential git unzip valgrind
cd ~
unzip forgetdb-part1.zip          # or: git clone <your repo> forgetdb
cd forgetdb
make verify-p1
```

Expected: a table where every row says PASS and a last line
`RESULT: PASS (verify p1)`. It takes about a minute. Compare with
`results/p1_verify.txt`, the table from Kirtan's run.

If anything fails on your machine, **stop and fix that first** (section 9),
before building on top. Record your compiler (`cc --version`) and OS in
your report.

Then try:
```sh
build/rel/bin/fdb trace     # prints the 5-node graph after each insert, a search, a soft delete
build/rel/bin/fdb selftest
make verify-a               # Friend A: FAILS today (your tests do not exist yet) - that is expected
make verify-b               # Friend B: FAILS today for the same reason
```

---

## 3. What Part 1 delivers

| Area | Files | What it does |
|---|---|---|
| Contract | `include/fdb.h` | Frozen API, status codes, options, stats. Hash checked by V4 |
| Internals | `src/core/fdb_internal.h` | `struct Fdb`, `FdbNode`, the three hooks, helpers for A and B |
| Safety | `src/safety/fdb_path.c/.h` | The only file-system code: name allowlist, database and output folder markers, symlink and hard-link refusal, atomic replace, fsync, folder creation |
| Safety | `src/safety/fdb_wipe.c/.h` | Volatile wipe the compiler cannot remove; `fdb_is_zero` |
| Memory | `src/core/fdb_alloc.c/.h` | `fdb_malloc`/`fdb_calloc`/`fdb_realloc`, with a test hook that makes the n-th allocation fail |
| Vectors | `src/core/vector_store.c/.h` | The only place coordinates live; checked accessor `vs_read` (I7); little-endian encode/decode for persistence (decode refuses NaN/Inf) |
| Distance | `src/core/distance.c/.h` | Squared Euclidean, double accumulation; finite check |
| Answer key | `src/core/exact.c/.h` | Brute-force top-k over LIVE records |
| Heaps | `src/core/heap.c/.h` | Min-heap and bounded max-heap, order (distance, id) |
| Hash map | `src/core/hashmap.c/.h` | ID to node index; open addressing, linear probing, backward-shift removal |
| Graph | `src/core/graph.c/.h`, `reverse.c/.h` | Edges (only `graph_add_edge`/`graph_remove_edge`), incoming lists, construction with the diversity heuristic, invariant checks, `fdb_graph_hash` |
| Search | `src/core/search.c/.h` | Beam search (two heaps, generation-stamped visited) from the entry or from any start node; widens the beam to fill k, then a counted exact fallback |
| API glue | `src/core/fdb.c` | create, insert (with rollback on failure), search, stats, invariants, close, `fdbi_restore_node` |
| Delete | `src/core/delete.c` | `FDB_DEL_SOFT` done; coordinator and `fdb_scrub_slot` are A's stubs |
| Stubs | `repair.c`, `rebuild.c`, `src/storage/persist.c` | Final signatures, return `FDB_ERR_UNIMPLEMENTED`, change nothing |
| CLI | `src/cli/fdb_main.c` | `fdb version`, `selftest`, `trace` |
| Tests | `tests/test_*.c` (11 programs) | See section 4 |
| Checks | `scripts/*.sh`, `Makefile` | `make verify-p1/-a/-b`, banned calls, header freeze, recall |

**Facts the code relies on** (break one and tests fail):
- Node `i` owns vector slot `i`; nodes are stored in insertion order;
  slots are never reused in v1.
- The entry point is the LIVE node with the lowest index.
- A deleted ID stays in the hash map as a tombstone; inserting it again
  returns `FDB_ERR_DUP_ID`.
- Soft-deleting a REVOKED record again returns `FDB_ERR_ALREADY_DELETED`,
  but a release-mode delete (REPAIR or REBUILD) of a REVOKED record goes to
  the coordinator: that is how a soft-deleted record is finally erased.
- `FdbStats.distance_calls` counts every distance the engine computes
  (searches, exact search, and construction). `scored_revoked` likewise
  counts every read of a soft-deleted vector, **including reads during
  inserts**, not only searches. Reset the counters (`fdb_stats_reset`)
  right before the operation you want to measure.
- A search never returns a non-LIVE record. If the beam cannot find
  `min(k, live)` LIVE records it doubles the beam; if the whole reachable
  graph is not enough, it answers with exact search and adds 1 to
  `exact_fallback_queries`. That counter must be reported, never hidden.
  Consequence: a LIVE record that no edge reaches is found only when the
  beam cannot fill k. Keeping every LIVE node reachable is repair's job.
- `fdbi_link_node` does nothing for the entry node itself (by design: insert
  and rebuild need that). To reconnect the entry, use `fdbi_link_node_from`.
- Pruning has a reachability guard: it will not drop the only incoming edge
  of a LIVE node if another edge can go instead (`prune_node` in `graph.c`).
- Engine code (`src/`) allocates with `fdb_malloc`/`fdb_calloc`/`fdb_realloc`
  (`fdb_alloc.h`), so the out-of-memory tests cover it. `check_banned.sh`
  enforces this.

---

## 4. Tests and what each proves

| Test | Proves | Gate / check |
|---|---|---|
| `test_heap` | Heaps match a sorted reference; ties broken by ID; bound respected | step 3 |
| `test_hashmap` | 40,000 random put/get/remove operations match a reference; resize; key 0 and `UINT64_MAX`; a zeroed map works | step 3 |
| `test_vector_store` | Hand-calculated distances; LIVE/REVOKED/ZEROED accessor rules; a store that was never set up refuses to grow; wipe; little-endian bytes; NaN/Inf bytes refused; every status name; exact search on a hand-worked fixture | step 2, I7 |
| `test_graph_invariants` | I1 after each of the first 150 inserts (then every 25th) and after 3,000 random edge operations (and a deliberately broken last node is seen); 21 deliberately broken structures, each caught by `fdb_check_invariants`; pruning a node far above M; reconnecting the entry node; erasing a soft-deleted record (REVOKED to ZEROED) with correct counts; repairing a wrong entry point; rollback when adding an edge runs out of memory; every record reachable on the recall fixture and on a harder build where the reachability guard matters | step 4, I1, I3 |
| `test_search_recall` | Recall 0.9945; beam-width sweep (recall rises with ef while distance calls stay far below brute force); with 96% of records soft-deleted the beam widens and fills k with no exact fallback; an unreachable record is found by the exact fallback and counted; huge `ef` values; the visited counter wrapping around; k=0, k>N, empty, all deleted, NaN query | G7, V7, I5 |
| `test_soft_delete` | Record hidden from graph and exact search, but its bytes remain and a search near it reads it (`scored_revoked > 0`) | G8, V9 |
| `test_ops_fuzz` | 10,000 seeded random operations against a model, exact search equal to the model distance for distance; then out-of-memory injection: each allocation of an insert, a search and `fdb_create` is failed in turn, and for inserts that must grow the hash map, node table, vector store and visited array every one of their allocations is failed in turn on a freshly rebuilt identical database; each failure leaves the whole structure unchanged, every stored vector byte included | G6, V6 |
| `test_determinism` | Same input gives the same `fdb_graph_hash` and identical results; list order does not matter; a node-by-node restore (what `fdb_open` will do) reproduces the database, and bad restore input is refused | V8 |
| `test_path_guard` | 188 checks: names, folders (`link/.`, `link//`, `..`, `/`, home with and without `$HOME`), marker kinds, fake, padded and hard-linked markers, symlinks, hard links, modes, replace, remove, create, sync | R1, R2, R6, R7 |
| `test_canary` | Files beside the database folder survive attack names, planted symlinks, a symlinked folder, 2,000 random names and an engine workload | G5, V5 |
| `test_stubs` | Every Part 2 function returns `FDB_ERR_UNIMPLEMENTED` and changes nothing (checked with a fingerprint of every node, both edge lists and every vector byte); a release-mode delete of a soft-deleted record reaches the coordinator | G9, V10 |

`scripts/run_verify.sh` also places canary files in `build/tmp/` and
`build/` before the tests and checks them afterwards (V5, second row).

---

## 5. Rules (short version; full version in ARCHITECTURE section 11)

1. Edit only your own files (owners in ARCHITECTURE section 3).
2. Never change `include/fdb.h` alone. If all three agree: edit it, run
   `bash scripts/check_header_frozen.sh --record`, commit both files together.
3. All file access through `src/safety/fdb_path.h`. `check_banned.sh` fails
   on `fopen`, `open`, `rename`, `remove`, `unlink`, `mkdir`, `system`,
   `popen`, `exec*` and friends anywhere else (tests use
   `tests/support/test_util.h`).
4. Edge lists change only through `graph_add_edge` / `graph_remove_edge`.
5. Coordinates live only in the vector store. To write them to a file use
   `vs_encode_slot_le`; to load them back use `fdbi_restore_node` (never
   `vs_append_le` directly: it adds a slot with no node, map entry or counts).
6. In `src/`, allocate with `fdb_malloc` / `fdb_calloc` / `fdb_realloc`.
7. Write the failing test first. Run `make verify-p1` plus your own
   `make verify-a` or `make verify-b` before every merge.
8. When you replace a stub, set its flag to 1 in `tests/support/stub_status.h`
   in the same commit.
9. Never write a measured number that did not come from a saved run in `results/`.

---

## 6. Friend A: start card (storage and audit)

**Your files:** `src/storage/*` (`format`, `persist`, `recovery`, `sha256`,
`receipt`), `tools/fdb_audit.c`, `tools/fdb_gen.c`, `tools/csv_writer.c/.h`,
the coordinator section and `fdb_scrub_slot` in `src/core/delete.c`,
persistence commands in `src/cli/fdb_main.c`, tests `test_persist`,
`test_audit_faults`, `test_receipts`, docs `FORMAT.md`, `THREAT_MODEL.md`.

**New files build automatically:** any `.c` in `src/storage/` joins the
library; `tools/fdb_<name>.c` becomes the program `build/rel/bin/fdb-<name>`;
other `.c` files in `tools/` (like `csv_writer.c`) are linked into every tool;
`tests/test_<name>.c` becomes a test.

**Order that works:**
1. A1 docs: `docs/FORMAT.md` (byte layout of every allowlisted file, little-endian,
   version field, lengths) and `docs/THREAT_MODEL.md` (what the scan covers:
   only the allowlisted files in one database folder; what it does not:
   OS caches, swap, SSD remapping, backups, the source dataset).
2. A3 `fdb_save` / `fdb_open` in `persist.c` (+ `format.c`). Write
   `tests/test_persist.c` first: save, reopen, same `fdb_graph_hash`, same
   search results; truncated file, wrong magic, bad length all rejected with
   `FDB_ERR_BAD_FORMAT`; `*out` is NULL on failure. `tests/test_determinism.c`
   already contains `restore_copy()`, an in-memory version of exactly what
   `fdb_open` must do; copy its pattern. Then set `FDB_IMPL_SAVE_OPEN 1`.
3. A2 `fdb_gen.c` and `csv_writer.c` (write only with `fdb_path_open_output`,
   into an output folder such as `data/` or `results/`).
4. A4 show the ghost: soft delete, save, find the vector bytes in `vectors.bin`.
5. A5 `fdb_audit.c`: its **own** parser of your format (never call engine code
   to find copies), read-only (`fdb_path_open_input` only; `check_banned.sh`
   enforces R4), nonzero exit on any finding.
6. A6 `fdb_scrub_slot`, then the coordinator `delete_release()` in
   `delete.c`, following the 9 steps written in that file. The node may be
   LIVE or REVOKED. Set `FDB_IMPL_SCRUB_SLOT` and `FDB_IMPL_COORDINATOR` to 1.
7. A7 `test_audit_faults.c`, A8 `recovery.c`, A9 receipts (stretch).

**Part 1 functions you will use:**

| Need | Use |
|---|---|
| Create a new database folder (adds its marker) | `fdb_path_create_dir(dir, FDB_DIR_DATABASE)` |
| Use an existing empty folder | `fdb_path_mark_empty_dir(dir, FDB_DIR_DATABASE)` |
| Write a file atomically and durably | `f = fdb_path_open_db(dir, "vectors.bin.tmp", "wb", &st)`, write, `fdb_path_sync_file(f)`, `fdb_path_close(f)`, `fdb_path_replace_db_file(dir, "vectors.bin")`, then `fdb_path_sync_dir(dir)`. If any step returns an error, the save is NOT durable: report it, never `FDB_OK`. `fdb_path_sync_dir` returns `FDB_ERR_IO` on file systems that cannot sync a folder (some Windows-backed mounts such as `/mnt/c`) |
| Read a file | `fdb_path_open_db(dir, name, "rb", &st)` |
| Tool outputs (CSV, fvecs, SVG) | `fdb_path_open_output(dir, name, "wb", &st)` into an output folder (`data/`, `results/`, or one made with `FDB_DIR_OUTPUT`) |
| Vector bytes | `vs_slot_bytes`, `vs_encode_slot_le` (save) |
| Restore a node on open | `fdbi_restore_node(db, id, insertion_seq, state, bytes)` in saved order, then edges with `graph_add_edge` |
| Find a node / change state | `fdbi_find`, `fdbi_set_state(db, node, FDB_NODE_ZEROED)` (wipes; node must have no edges) |
| Check after load | `fdb_check_invariants` |

Watch out:
- `fdb_open` must restore nodes in their original order, including REVOKED
  and ZEROED tombstones, so node `i` still owns slot `i` and IDs stay
  reserved. `fdbi_restore_node` keeps counts, `next_seq` and the entry point
  right; it refuses NaN/Inf bytes, duplicate IDs and a non-increasing
  `insertion_seq` with nothing changed.
- A marker is created only for a new or empty folder (rule R6). A database
  folder and an output folder are different kinds: the engine never writes
  into an output folder and tools never write into a database folder.

---

## 7. Friend B: start card (repair and experiments)

**Your files:** `src/core/repair.c/.h`, `src/core/rebuild.c/.h`,
`tools/fdb_bench.c`, `tools/fdb_compare.c`, `tools/fdb_svg.c` (stretch),
tests `test_rebuild`, `test_repair`, `test_counterfactual`,
`docs/EXPERIMENT_PROTOCOL.md`, and `data/`, `results/`.

**Order that works:**
1. B1 `docs/EXPERIMENT_PROTOCOL.md`.
2. B2 rebuild. **This recipe was checked at handoff** (a scratch test,
   not shipped, run again after the review fixes): after soft-deleting every
   7th record and the first three (including the entry point), clearing all
   edges and calling `fdbi_link_node` for each LIVE node in index order gave a
   graph with exactly the same `fdb_graph_hash` as inserting only the LIVE
   records into a fresh database, and `fdb_check_invariants` returned `FDB_OK`.
   ```c
   for (u = 0; u < db->n_nodes; u++) fdbi_clear_edges(db, u);
   for (u = 0; u < db->n_nodes; u++)
     if (db->nodes[u].state == FDB_NODE_LIVE) fdbi_link_node(db, u);   /* check the status */
   ```
   Turn that into `tests/test_rebuild.c` (your acceptance test B2) before
   writing `rebuild.c`, include the all-deleted and single-record cases,
   then set `FDB_IMPL_REBUILD 1`.
3. B3 repair in `repair.c` (contract written at the top of the file):
   copy `in[x]` and `out[x]` before mutating, remove x's edges, reconnect
   each former in-neighbour from LIVE candidates within degree `M`, BFS
   reachability over LIVE nodes from `db->entry`, then
   `fdb_check_invariants`. If the entry loses all its out-edges, reconnect
   it with `fdbi_link_node_from(db, entry, some_other_live_node)`;
   `fdbi_link_node` would do nothing for the entry. Set `FDB_IMPL_REPAIR 1`.
   For REBUILD mode the coordinator (A) marks a LIVE node REVOKED first and
   skips that step for a node that is already REVOKED.
4. B4 `fdb_compare.c` (worlds H, C, E), B5 `fdb_bench.c` (uses A's
   `csv_writer`; write only through `fdb_path_open_output` into `results/`),
   B6 tests, then stretch goals.

**Part 1 functions you will use:** `search_beam` and `search_beam_from`
(search.h), `fdbi_link_node`, `fdbi_link_node_from`, `fdbi_clear_edges`,
`fdbi_dist_to_node`, `graph_add_edge`, `graph_remove_edge`,
`graph_has_edge`, `fdb_graph_hash`, `fdb_search_exact` (the answer key),
`fdb_stats` / `fdb_stats_reset`.

Watch out:
- `search_beam` returns REVOKED nodes too (they still route a soft-delete
  search). Filter by `db->nodes[i].state` when picking neighbours.
- Until A's coordinator exists, call your hooks directly in your tests
  (`fdb_repair_delete(db, slot)`), not through `fdb_delete`.
- For V9 (`scored_revoked == 0` in release modes): reset the counters right
  before the searches you measure, because inserts also count reads of
  soft-deleted vectors.
- For timing, use the release build (`build/rel/`), never the sanitizer
  build, and record the flags.

---

## 8. Known issues and limits (honest list)

- **Test helper boundary:** file writes, directory creation and link creation
  use checked parent directories; cleanup stays one child-directory level
  deep and fails on unexpected deeper directories. The working directory
  must be the trusted project root. Concurrent relocation of opened folders
  by another process is outside this project's threat model.

- **Not run on real WSL or macOS.** Tested on Ubuntu 24.04 with GCC 11, 12,
  13 and Clang 14, 18 (all with the sanitizers), with WSL1 detection
  simulated and Windows line endings caught. A real WSL machine can still
  differ (for example its file system under `/mnt/c`). Run
  `make verify-p1` on your machine first.
- **Recall is for one synthetic fixture.** 0.9945 on overlapping Gaussian-like
  clusters. It says nothing about real datasets. An earlier fixture with
  well-separated clusters gave 1.000 at every beam width, so it was replaced
  because it tested nothing.
- **Single-layer graph, fixed entry point.** Fine at these sizes; may lose
  recall on much larger or harder data (ARCHITECTURE section 13 risk).
- **No linked list.** Adjacency and incoming lists are growable arrays (decided
  by Kirtan). Do not claim a linked list in the report.
- **Soft delete leaks on purpose.** It is the baseline; release modes are Part 2.
- **Single-threaded.** No locking anywhere, and the allocation test hook is
  a plain global.
- **Safety-layer threat model.** It protects against an honest but buggy
  operator (typos, wrong paths, planted links), not against another program
  racing it on the same machine between a check and an open. Folders higher
  up a path may be symbolic links (macOS `/tmp` is one); only the last
  component is refused. Layer 3 (run in a container, VM or separate user)
  is the real backstop, as ARCHITECTURE section 9 says.
- **Memory wipe scope.** `fdb_close` and growth wipe old vector buffers, but
  the OS may still hold copies (swap, freed pages). No claim beyond our own buffers.
- **`fdb_graph_hash` returns 0 if it runs out of memory** while sorting. Treat 0
  as "could not compute".
- **WSL1:** LeakSanitizer cannot run there; the verify table shows a SKIP row
  for leak detection. Use WSL2 for the full checks.
- **A few records can still be unreachable in hard builds.** Pruning can
  leave a record with no path from the entry point; such a record is found
  only when the search cannot fill k (then the exact fallback runs). The
  reachability guard reduces this but does not remove it. Measured: 0 on the
  recall fixture; with M = 8 and many identical vectors, 6 of 42,000 records
  over 20 builds (24 without the guard), and 6 of 26,103 with about 38% of
  records soft-deleted. Friend B's repair must keep its BFS reachability
  check (B3). This is a limit of this graph type, not a crash or wrong answer.
- **Rare error paths without a test:** failures of `open`, `fstat`,
  `ftruncate` or `fdopen` after the safety checks pass, and a failed write
  of a marker file. They need fault injection at the operating-system level;
  they were checked by reading the code. Two such paths, a failing folder
  listing (`readdir`) and a failing folder sync (`fsync`), were checked at
  handoff with a probe linked with GNU `ld --wrap`; that probe is not part
  of the suite because macOS's linker has no `--wrap`.
- **`check_banned.sh` may false-alarm on a variable** named `open`,
  `rename`, `remove`, `link`, `truncate` or `system` used inside a `{ ... }`
  initializer list or after `=`. Rename the variable; that is cheaper than
  weakening the check.
- **One safety rule has no test:** "never mark a folder directly under `/`"
  (like `/media`) is in the code but not exercised, because a test that
  broke it would really write there. It was checked by reading the code.
- **Building never deletes.** The library is updated with `ar rcs`, so if
  you delete or rename a `.c` file its old object stays inside the library
  until you run `make clean` once (the only command that removes anything:
  the `build/` folder).
- **Beam widening restarts the search.** Each doubling runs a new beam, so
  queries on a heavily soft-deleted database cost more (about 1,055
  distance calls per query at 600 records with 96% deleted, measured by the
  second reviewer). Worth knowing for B's benchmarks.

---

## 9. Troubleshooting

| Symptom | Fix |
|---|---|
| `cc: not found` or `make: not found` | `sudo apt install -y build-essential` |
| `Run make from the forgetdb folder` | `cd` into the folder that contains `include/fdb.h` first |
| Link error mentioning `libclang_rt.asan` | Your Clang has no sanitizer runtime: use GCC (`CC=gcc make verify-p1`; it rebuilds automatically when the compiler changes) or install the runtime package for your Clang version |
| `check_banned: perl not found` | `sudo apt install -y perl` (normally already installed) |
| A save fails with `FDB_ERR_IO` from `fdb_path_sync_dir` | The folder is on a file system that cannot sync folders (for example under `/mnt/c`). Keep databases inside the WSL home folder |
| `NOTE leak detection SKIP` row | This machine cannot run LeakSanitizer (WSL1 or a sandbox). Everything else was still checked; for the full leak check use WSL2 or a normal Linux |
| `Windows line endings (CRLF) in: ...` (or `$'\r': command not found`) | A file was edited or copied on the Windows side. Fix each named file inside WSL with `sed -i 's/\r$//' FILE`, or unzip the project again inside your WSL home folder. For git: `git config core.autocrlf false`; the repo's `.gitattributes` forces LF |
| `test_path_guard` or `test_canary` fail only on your machine | Are you under `/mnt/c`? Move the project into the Linux file system (`~/forgetdb`) |
| Every V2 row fails with a LeakSanitizer message | You are on WSL1; convert to WSL2 (`wsl --set-version <distro> 2`) |
| V4 header check fails | Someone edited `include/fdb.h`. Revert, or record the agreed change (section 5, rule 2) |
| V7 recall fails after your change | You changed construction or search behaviour; the number must stay >= 0.90 and within 0.02 of `scripts/recall_recorded.txt` |
| Odd link errors (duplicate or missing symbols) after you deleted or renamed a `.c` file | Run `make clean` once (it removes only `build/`), then build again |
| `check_banned: FAIL (self-test failed ...)` | The checker's own rules were edited and now misjudge a known snippet; undo the edit to `scripts/check_banned.sh` |
| A test fails | The log is `build/verify/p1.log`; each failure line shows file and line |

---

## 10. Paste this into your Claude (or any AI assistant)

The full version, with the per-stop prompt and the rule to stop and wait at
the end of each stop, is in `docs/PHASES.md` section 2. Short version:

> Read `docs/ARCHITECTURE.md` and `docs/HANDOFF.md` first, especially the STATUS
> block and my start card. Run `make verify-p1` before changing anything (and
> my own `make verify-a` or `make verify-b` as I go). I am Friend [A or B]; work
> only on files owned by [A or B] in ARCHITECTURE section 3. Do not modify
> `include/fdb.h`. Replace stubs without changing their signatures, and set the
> matching flag in `tests/support/stub_status.h`. Write a failing test before
> each change. Never add `system`, `popen`, `exec*`, recursive deletes, or any
> file access outside `src/safety/fdb_path.c`; use its functions instead
> (database folders and output folders are different marker kinds). In `src/`,
> allocate only with `fdb_malloc` / `fdb_calloc` / `fdb_realloc`. Change edge
> lists only through `graph_add_edge` / `graph_remove_edge`. Keep coordinates
> only in the vector store (`vs_encode_slot_le` to save, `fdbi_restore_node` to
> load). Report measured numbers only from saved runs in `results/`, and label
> everything else as a target. If something in these files conflicts with the
> code, stop and ask me.

---

## 11. Kirtan's G10 checklist (before the 30-minute walkthrough)

Run `build/rel/bin/fdb trace` and explain, on paper. Options: M = 2,
ef_construction = 4, ef_search = 2; distances are squared Euclidean.

1. **Inserts 1 to 3** (0,0), (1,0), (0,1): with three points every node keeps
   both others (M = 2), so the trace shows a small triangle.
2. **Insert id 4 at (5,5).** The beam search from the entry (id 1) reaches ids
   1, 2, 3. Squared distances to (5,5): id 2 = 16 + 25 = 41, id 3 = 41, id 1 = 50.
   Sorted by (distance, id): 2, 3, 1. Diversity rule: keep 2; reject 3 because
   dist(3, 2) = 2 < 41; reject 1 because dist(1, 2) = 1 < 50. Fill the free
   slot (M = 2) with the closest rejected one: 3. Edges 4->2, 4->3, 2->4, 3->4.
3. **Pruning after insert 4.** Node 2 now has out-edges {1, 3, 4}, more than
   M = 2. Seen from node 2: id 1 at 1, id 3 at 2, id 4 at 41. Keep 1; reject 3
   (dist(3, 1) = 1 < 2); keep 4 (dist(4, 1) = 50 > 41). So edge 2->3 is
   removed, and `rev_remove` takes id 2 out of the incoming list of id 3.
   Node 3 is pruned the same way: from node 3, id 1 at 1, id 2 at 2, id 4 at
   41; keep 1, reject 2 (dist(2, 1) = 1 < 2), keep 4; edge 3->2 is removed.
4. **Insert id 5 at (6,5).** The beam reaches all four nodes: id 4 = 1,
   id 2 = 50, id 3 = 52, id 1 = 61. Keep 4; reject 2 (dist(2, 4) = 41 < 50),
   3 (dist(3, 4) = 41 < 52) and 1 (dist(1, 4) = 50 < 61); fill with 2.
   Edges 5->4, 4->5, 5->2, 2->5. Then two prunes: node 4 has {2, 3, 5}:
   from 4, id 5 at 1, id 2 at 41, id 3 at 41; keep 5, keep 2 (dist(2, 5) = 50 > 41),
   drop 4->3. Node 2 has {1, 4, 5}: keep 1, keep 4, drop 2->5. The trace
   shows `id 4 out: 2 5`, `id 2 out: 1 4`, `id 5 in: 4`.
5. **Search (5.5, 4.5), k = 1**, on that final graph (beam width
   ef = max(ef_search, k) = 2). Start at the entry id 1 (distance 50.5).
   Expand id 1: id 2 = 40.5, id 3 = 42.5; best = {2, 3}. Expand id 2:
   id 4 = 0.5 enters; best = {4, 2}. Expand id 4: id 5 = 0.5 enters;
   best = {4, 5}. Expand id 5: nothing new. Next frontier item is id 3 at
   42.5, worse than the worst in best (0.5): stop. 5 distance calls (one
   per node). **id 4 and id 5 are tied at 0.5; id 4 wins only because ties
   are broken by smaller ID.**
6. **Soft delete id 5.** State becomes REVOKED, bytes and edges stay; the
   same search still reads id 5 (`revoked reads 1`) but does not return it.

Also be ready for: why two heaps; why a generation-stamped visited array; why
ties are broken by ID; why the incoming lists exist (deletion needs every edge
pointing at a node); why this is not HNSW; what soft delete leaks.
