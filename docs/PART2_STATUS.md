# ForgetDB Part 2 status (stops A1 to A6 and B1 to B5)

Written for the team (Kirtan, Friend A, Friend B) after Part 2's core was
built on top of `part1-complete`. Read with `docs/ARCHITECTURE.md`,
`docs/HANDOFF.md` and `docs/PHASES.md`.

**AI assistance (state this in the report).** Part 2 (every file listed in
section 2) was written by Claude (Anthropic), working one stop at a time
with the PHASES workflow: a test first where noted, then the code, then
`make verify-p1` and `make test`, a commit and a tag. Every team member
must still be able to explain every line (PHASES rule 5); section 6 is a
study guide for that.

---

## 1. STATUS block

```
Base: part1-complete (34708c2). Part 2 tags: a-stop-1..a-stop-6, b-stop-1..b-stop-5
make verify (p1 + a + b): see results/part2_verify.txt (all rows PASS)
make test (every test program, sanitizers, leak checks on): PASS
Stub flags: all five are 1 (no Part 2 stub left)
Compiler: gcc 13.3.0 (Ubuntu 24.04, x86_64, 2 vCPU Xeon @ 2.30GHz)
Header include/fdb.h: unchanged (V4 passes); fdb_internal.h: fields added (section 4)
Benchmark: results/b5_bench_clu128.csv, results/b5_bench_clu32h.csv (+ _meta.txt)
```

## 2. What was built, stop by stop

| Stop | Tag | Delivered | Gate |
|---|---|---|---|
| A1 + B1 | `a-stop-1`, `b-stop-1` | `docs/FORMAT.md`, `docs/THREAT_MODEL.md`, `docs/EXPERIMENT_PROTOCOL.md` | S1 (docs exist; read them together) |
| B2 | `b-stop-2` | `fdb_rebuild_live` (src/core/rebuild.c), `tests/test_rebuild.c` | rebuilt graph hash == filtered build; all-deleted, one-record, OOM cases |
| A2 | `a-stop-2` | `fdb_save` / `fdb_open` (src/storage/persist.c, format.c), `tests/test_persist.c` | round trip identical; 70+ damaged-file cases refused with `*out == NULL`; OOM in open/save |
| A3 | `a-stop-3` | `fdb-gen`, `tools/csv_writer.c/.h`, `tools/tool_io.c/.h` | same seed, same bytes (checked); `check_banned` PASS; S2: csv_writer API in its header |
| A4 | `a-stop-4` | `fdb-audit` (tools/audit_scan.c + fdb_audit.c), CLI `build/info/search/delete/check` | `fdb-audit` exits 1 on a soft-deleted DB, 0 on a clean one: `results/a4_ghost_demo.txt` |
| B3 | `b-stop-3` | `fdb_repair_delete` + `fdb_reachability` (src/core/repair.c), `tests/test_repair.c` | entry, bridge, in-degree, random, clustered: no dead edges, BFS-reachable, invariants OK; recall saved in `results/b3_repair_recall.txt` |
| A5 | `a-stop-5` | `fdb_scrub_slot` + coordinator `delete_release` (src/core/delete.c), `src/storage/recovery.c`, CLI `recover`, `tests/test_coordinator.c` | LIVE and REVOKED records become ZEROED in both modes; `scored_zeroed == 0`; audit PASS after the delete; every failure path returns an error |
| A6 | `a-stop-6` | `tests/test_audit_faults.c` | **`make verify-a` PASS**; every planted fault caught and named: `results/a6_audit_faults.txt` |
| B4 | `b-stop-4` | `fdb-compare` (tools/fdb_compare.c, tools/worlds.c), `tests/test_counterfactual.c` | **`make verify-b` PASS** |
| B5 | `b-stop-5` | `fdb-bench` (tools/fdb_bench.c), the saved 108-trial run | rows with metadata in `results/`; fallback counts reported |

New test programs: `test_rebuild`, `test_persist`, `test_repair`,
`test_coordinator`, `test_audit_faults`, `test_counterfactual` (all run by
`make test`; V11 to V13 run the ones the verify script knows).

## 3. Commands that work now

```sh
make all && make verify            # everything, PASS/FAIL table
B=build/rel/bin
$B/fdb-gen demo2d --seed 7 --out build/demo/data
$B/fdb-gen fixture --in build/demo/data/demo2d.fvecs --index 41 --out build/demo/data --name target42.bin
$B/fdb build build/demo/db --input build/demo/data/demo2d.fvecs
$B/fdb search build/demo/db --query-id 42 --k 3
$B/fdb delete build/demo/db --id 42 --mode soft     # hidden, but still stored
$B/fdb-audit scan build/demo/db --fixture build/demo/data/target42.bin   # FAIL, offset shown
$B/fdb delete build/demo/db --id 42 --mode repair   # or rebuild: erased, written, scanned, logged
$B/fdb-audit scan build/demo/db --fixture build/demo/data/target42.bin   # PASS
$B/fdb recover build/demo/db                        # after an interrupted delete
$B/fdb-compare worlds --data D.fvecs --queries Q.fvecs --pattern clustered --fraction 0.3
$B/fdb-compare dbs H_DIR C_DIR --queries Q.fvecs
$B/fdb-bench --data D.fvecs --queries Q.fvecs --dataset NAME --out results --name NAME.csv
```

`fdb demo prepare` (the one-command demo in the guide) is **not** built: it
belongs to F2 (`docs/DEMO.md`).

## 4. Changes to shared files (the team rules ask to tell the group)

- `src/core/fdb_internal.h` (Kirtan's file; adding fields is allowed):
  `struct Fdb` gained `dir`, `generation`, `blocked` and `last_delete`
  (an `FdbDeleteTrace` with the coordinator's phase timings). `fdb_create`
  zeroes them (calloc). No hook signature changed.
- `tests/support/stub_status.h`: all five flags set to 1, each in the stop
  that replaced the stub.
- `src/cli/fdb_main.c`: persistence commands added (the file says A adds
  them). Kirtan's `version`, `selftest`, `trace` are unchanged.
- `include/fdb.h`, the Makefile and every script: **unchanged**.
- New engine-internal APIs: `src/storage/persist.h` (shared with the
  coordinator and recovery), `src/storage/recovery.h` (`fdb_recover`),
  `src/core/repair.h` (`fdb_reachability`).

**Request to Kirtan (not done, his file):** `fdb_search` in `src/core/fdb.c`
does not look at `db->blocked`. Output and traversal safety still hold on a
blocked handle (the target is isolated or zeroed before any failure point,
see the comment above `delete_release`), so this is about quality, not
leakage; a one-line `if (db->blocked) return FDB_ERR_DIRTY_STATE;` would
make the "searches paused" rule explicit. ARCHITECTURE's file tree should
also list `tests/test_coordinator.c`, `tools/audit_scan.c`, `tools/worlds.c`,
`tools/tool_io.c`.

## 5. Deviations from the plan (honest list)

- **One person did both A and B**, on one branch, so the sync points S1 to
  S3 were trivially met and the stop order interleaved (A1/B1, B2, A2, A3,
  A4, B3, A5, A6, B4, B5). Tags exist for every stop.
- **Test-first was not followed for A5**: the coordinator was written
  before `test_coordinator.c`. Recovery (A8) was also written in A5,
  because the coordinator test needed it. Both are covered by tests now,
  and the planted-bug check (section 7) shows those tests fail when the
  coordinator or recovery is broken.
- **Coordinator step order**: validation (`fdb_check_invariants`) runs
  *before* writing the files instead of after, so a broken graph is never
  written; the written files are then scanned (step 7). Stricter than 4.4.
- **The scanner is a library** (`tools/audit_scan.c`): `fdb-audit` is a thin
  `main`, and the tests compile the same file in (`#include "audit_scan.c"`),
  because tests may not start programs (no `exec`).
- **REBUILD timing in the benchmark is sampled** (EXPERIMENT_PROTOCOL 7):
  5 real `fdb_delete` calls are timed, the rest of the batch reaches the
  same canonical graph with one rebuild (checked by `graph_equal` in every
  REBUILD row).
- **Datasets are synthetic only**: SIFT could not be downloaded here.
- **Receipts (A9), SVG (B7) and replay (B8)** are stretch goals and were
  not started.

## 6. How it works (study guide for the viva)

**Save / open (A).** Four files plus a marker; each starts with a 24-byte
header (magic, version, flags, generation) and ends with an FNV-1a
checksum. `fdb_save` writes all four `.tmp` files, fsyncs them, renames
them (meta.bin last), syncs the folder. `fdb_open` checks every length
against the real file size before allocating, restores node by node with
`fdbi_restore_node` (so the vector store stays the only place coordinates
live), re-adds edges with `graph_add_edge` (which refuses edges to erased
records), compares generations and counts, and ends with
`fdb_check_invariants`.

**The release delete (A, coordinator).** `pending.bin` first (the intent),
then repair or rebuild, then `fdb_scrub_slot` (volatile wipe, then checked),
then the invariant check, then a new generation is written, then re-read and
checked (ZEROED slot zero on disk, files equal memory, no `.tmp` left), then
an event is appended and `pending.bin` removed. Any failure: error and a
blocked handle; if the intent was written it stays, and `fdb open` refuses
until `fdb recover`.

**Recovery (A).** Trust only what a release delete never changes (the list
of records and the other records' vectors); force the target's slot to zero;
ignore `edges.bin`; rebuild canonically; write a newer generation; scan;
log; then remove the intent.

**The scanner (A).** Own parser. Lists the folder (unexpected entries,
leftover `.tmp`, `pending.bin`); checks every header and checksum; flags
every REVOKED slot (the ghost) and every ZEROED slot that is not zero; flags
edges touching erased records; checks the last logged event against the
files; and, with `--fixture`, searches every file in chunks that overlap by
`len - 1` bytes, so a match across two chunks is found exactly once. A match
on a LIVE record's own slot is an authorised duplicate.

**Rebuild (B).** Clear every edge, then link LIVE nodes in insertion order
with the same construction step as insert. Same live set, same order, same
deterministic rule: the same graph as never inserting the deleted records.

**Repair (B).** Allocate first; revoke and isolate x; give each former
in-neighbour one replacement edge (from x's former out-neighbours plus a
beam search, closest candidate that passes the diversity rule); reconnect an
entry left with no out-edges; BFS from the entry and attach any unreachable
LIVE node to its nearest reachable LIVE node; invariants. If anything fails,
the coordinator isolates x and rebuilds.

**Counterfactual (B).** H (build, delete), C (never inserted, same order),
E (exact on the live set). REBUILD gives H == C by construction; REPAIR is
measured; SOFT reads deleted vectors. Comparing before/after a delete is
wrong because even exact search changes its answer when a returned record is
deleted (`test_before_after_is_wrong`).

## 7. Evidence

Filled in below from saved runs only.
