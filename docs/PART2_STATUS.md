# ForgetDB Part 2 status (stops A1 to A6 and B1 to B5)

Written for the team (Kirtan, Friend A, Friend B) after Part 2's core was
built on top of Part 1 (commit 34708c2). Read with the **Part 2 Team
Guide** (Kirtan, 30 Nov 2026), `docs/ARCHITECTURE.md`, `docs/HANDOFF.md`
and `docs/PHASES.md`. Section 9 checks this work against the team guide.

**AI assistance (state this in the report).** Part 2 (every file listed in
section 2) was written by Claude (Anthropic), working one stop at a time
with the PHASES workflow: a test first where noted, then the code, then
`make verify-p1` and `make test`, a commit and a tag. Every team member
must still be able to explain every line (PHASES rule 5); section 6 is a
study guide for that.

---

## 1. STATUS block

```
Base: Part 1 commit 34708c2. Part 2 tags: a-stop-1..a-stop-6, b-stop-1..b-stop-5,
      part2-core, then guide-aligned (this version)
make verify (p1 + a + b): see results/part2_verify.txt (all rows PASS)
make test (every test program, sanitizers, leak checks on): PASS (17 programs)
Stub flags: all five are 1 (no Part 2 stub left)
Compiler: gcc 13.3.0 (Ubuntu 24.04, x86_64, 2 vCPU Xeon @ 2.30GHz)
Part 1 files: include/fdb.h, fdb_internal.h and every other Kirtan file
      byte-identical to 34708c2 (only the marked Friend A section of delete.c
      and the CLI commands changed, as the guide assigns)
Benchmark: results/b5_bench_clu128.csv, results/b5_bench_clu32h.csv (+ _meta.txt)
```

## 2. What was built, stop by stop

| Stop | Tag | Delivered | Gate |
|---|---|---|---|
| A1 + B1 | `a-stop-1`, `b-stop-1` | `docs/FORMAT.md`, `docs/THREAT_MODEL.md`, `docs/EXPERIMENT_PROTOCOL.md` | S1 (docs exist; read them together) |
| B2 | `b-stop-2` | `fdb_rebuild_live` (src/core/rebuild.c), `tests/test_rebuild.c` | rebuilt graph hash == filtered build; all-deleted, one-record, OOM cases |
| A2 | `a-stop-2` | `fdb_save` / `fdb_open` (src/storage/persist.c, format.c), `tests/test_persist.c` | round trip identical; 70+ damaged-file cases refused with `*out == NULL`; OOM in open/save |
| A3 | `a-stop-3` | `fdb-gen`, `tools/csv_writer.c/.h`, `tools/tool_io.c/.h` | same seed, same bytes (checked); `check_banned` PASS; S2: csv_writer API in its header |
| A4 | `a-stop-4` | `fdb-audit` (tools/fdb_audit.c), CLI `build/info/search/delete/check` | `fdb-audit` exits 1 on a soft-deleted DB, 0 on a clean one: `results/a4_ghost_demo.txt` |
| B3 | `b-stop-3` | `fdb_repair_delete` + `fdb_reachability` (src/core/repair.c), `tests/test_repair.c` | entry, bridge, in-degree, random, clustered: no dead edges, BFS-reachable, invariants OK; recall saved in `results/b3_repair_recall.txt` |
| A5 | `a-stop-5` | `fdb_scrub_slot` + coordinator `delete_release` (src/core/delete.c, in memory), the folder steps `fdb_delete_in_folder` (src/storage/durable.c, called by `fdb delete`), `src/storage/recovery.c`, CLI `recover`, `tests/test_coordinator.c` | LIVE and REVOKED records become ZEROED in both modes; `scored_zeroed == 0`; audit PASS after the delete; every failure path returns an error |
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

- **No Part 1 file of Kirtan's is changed** (team guide: "you never edit
  Kirtan's boxes"). `include/fdb.h`, `src/core/fdb_internal.h`, the
  Makefile and every script are byte-identical to 34708c2; `make verify`'s
  V4 confirms the header.
- `src/core/delete.c`: only the marked Friend A section (`delete_release`,
  `fdb_scrub_slot`) and its includes.
- `src/cli/fdb_main.c`: persistence commands added (the file says A adds
  them). Kirtan's `version`, `selftest`, `trace` are unchanged.
- `tests/support/stub_status.h`: all five flags set to 1, each in the stop
  that replaced the stub.
- New engine-internal headers (Friend A / B files): `src/core/delete.h`
  (`FdbDeleteTrace`, `fdb_last_delete`), `src/storage/persist.h`,
  `src/storage/durable.h` (`fdb_delete_in_folder`),
  `src/storage/recovery.h` (`fdb_recover`), `src/core/repair.h`
  (`fdb_reachability`).
- ARCHITECTURE's file tree could also list `tests/test_coordinator.c`,
  `src/storage/durable.c`, `tools/worlds.c` and `tools/tool_io.c` (Kirtan's
  file: not edited).

## 5. Deviations from the plan (honest list)

- **One person did both A and B**, on one branch (`main`), so the sync
  points S1 to S3 were trivially met and the stop order interleaved (A1/B1,
  B2, A2, A3, A4, B3, A5, A6, B4, B5). Tags exist for every stop. The guide's
  `friend-a` / `friend-b` branches were not used; for F1 this history can be
  pushed as it is.
- **Test-first was not followed for A5**: the coordinator was written
  before `test_coordinator.c`. Recovery (A8) was also written in A5,
  because the coordinator test needed it. Both are covered by tests now,
  and the planted-bug check (section 7) shows those tests fail when the
  coordinator, the folder steps or recovery are broken.
- **Validation before saving**: `fdb_check_invariants` (step 6) runs before
  the files are written (step 5), so a broken graph is never written; the
  written files are then scanned (step 7). Stricter than the guide's order.
- **Repair fallback also on out-of-memory**: the guide's sketch rebuilds
  only when repair fails for another reason; here any repair failure gets
  one rebuild attempt (the rebuild may fail too and then the error is
  returned).
- **The file format is not the guide's suggested table** (allowed: "it is a
  suggestion"); FORMAT.md section 5 explains each difference.
- **REBUILD timing in the benchmark is sampled** (EXPERIMENT_PROTOCOL 7):
  5 real `fdb_delete` calls are timed, the rest of the batch reaches the
  same canonical graph with one rebuild (checked by `graph_equal` in every
  REBUILD row).
- **Datasets are synthetic only**: SIFT could not be downloaded here.
- **Receipts (A7)** and the replay experiment are stretch goals and were
  not started. B6's SVG picture is done (`fdb-svg`, tag `b-stop-6`).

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

**The release delete (A).** The engine handle does not remember a folder,
so the work is split as the team guide says. `fdb delete DIR --id N --mode
repair|rebuild` opens the folder and calls `fdb_delete_in_folder`: it checks
the record exists, writes `pending.bin` (the intent), calls `fdb_delete`,
whose coordinator works in memory (hide the record: LIVE to REVOKED; repair
or rebuild; `fdb_scrub_slot`, a volatile wipe that is then checked; the
invariant check), then writes a new generation, re-reads and checks it
(ZEROED slot zero on disk, files equal memory, no `.tmp` left), appends an
event and removes `pending.bin`. Any failure returns the error; if the
intent was written it stays, and `fdb open` and `fdb_save` refuse the folder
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

## 7. Evidence (every number below comes from a file in `results/`)

| File | What it shows |
|---|---|
| `part2_verify.txt` | `make verify` (V1 to V13) and `make test` (17 programs, ASan + UBSan, leak checks on): all PASS |
| `part2_mutation_checks.txt` | 25 bugs planted one at a time in fresh copies (re-run after the guide alignment): **24 caught**. The miss removes a length check that a second check duplicates (behaviour unchanged). Two real gaps found by the first run were closed with new checks |
| `a4_ghost_demo.txt` | before: id 42 found at distance 0; after a soft delete: hidden, but the search still read its vector once and `fdb-audit` exits 1 with `vectors.bin offset 360..367` |
| `a6_audit_faults.txt` | each planted fault and the checker that catches it (scanner and/or `fdb_open`); three interrupted-delete variants recovered; three recovery refusals with their messages |
| `b3_repair_recall.txt` | G7 fixture, 10% random deletes: repair 0.9935, rebuild 0.9915 (one seed) |
| `b5_bench_*.csv`, `*_meta.txt`, `b5_console_*.txt`, `b5_datasets.txt` | the benchmark (below) |

### 7.1 Benchmark: 108 trials + 18 in-degree stress trials

Setup (from the `_meta.txt` files): N = 10,000 per dataset, 200 evaluation
queries, M 16, efC 100, efS 64, k 10, gcc 13.3.0 release build, Linux x86_64,
2 vCPU. Two runs in parallel, one per core. Synthetic data only. The saved
files are a re-run on the final, guide-aligned code; every quality column
(recall, gap, disagreement, gates) came out identical to the first run at
tag `b-stop-5` (the graph is deterministic); timings moved by up to ~20%.

**Hard gates: 0 violations in 126 rows.** No deleted ID returned in any
mode; release modes read no deleted vector (`scored_revoked = scored_zeroed
= 0`); every REBUILD row has `graph_equal = 1`; every audited sample's
independent scan PASSed; 0 exact fallbacks, 0 unreachable records, 0 repair
fallbacks to rebuild. ("Zero in tested runs", not a proof.)

Median over 3 seeds (range in the CSV). Gap = median over the seeds of
(rebuild recall minus repair recall), in percentage points (pp); disagree = share of queries whose ordered
results differ from the never-inserted index.

| dataset | pattern | deleted | repair recall | rebuild recall | gap | repair disagree | repair / rebuild per delete |
|---|---|---|---|---|---|---|---|
| clu128 | random | 1% | 0.9800 | 0.9705 | -0.95 | 0.015 | 31.0 ms / 2650 ms |
| clu128 | random | 10% | 0.9845 | 0.9875 | +0.20 | 0.070 | 30.5 ms / 2276 ms |
| clu128 | random | 30% | 0.9780 | 0.9950 | +1.85 | 0.070 | 27.4 ms / 2669 ms |
| clu128 | clustered | 1% | 0.9800 | 0.9800 | 0.00 | 0.000 | 33.6 ms / 2847 ms |
| clu128 | clustered | 10% | 0.9430 | 0.9530 | +1.55 | 0.075 | 32.3 ms / 2731 ms |
| clu128 | clustered | 30% | **0.9105** | 0.9685 | **+5.35** | 0.135 | 25.7 ms / 2847 ms |
| clu32h | random | 1% | 0.9740 | 0.9745 | +0.05 | 0.025 | 34.3 ms / 1549 ms |
| clu32h | random | 10% | 0.9725 | 0.9705 | -0.20 | 0.140 | 28.2 ms / 1370 ms |
| clu32h | random | 30% | 0.9765 | 0.9750 | 0.00 | 0.160 | 25.7 ms / 1594 ms |
| clu32h | clustered | 1% | 0.9725 | 0.9735 | +0.10 | 0.025 | 35.8 ms / 1616 ms |
| clu32h | clustered | 10% | 0.9720 | 0.9695 | -0.25 | 0.125 | 30.5 ms / 1710 ms |
| clu32h | clustered | 30% | 0.9740 | 0.9715 | -0.05 | 0.185 | 26.4 ms / 1418 ms |

What the run says (and does not):

- **The 2-point target is missed in one cell**: clustered 30% deletions on
  the 128-D set (gap 5.35 pp). It holds in the other eleven cells. Report it
  as a negative result: local repair loses quality when a whole region is
  deleted, and REBUILD is the fallback for that case.
- **REBUILD equals never-inserted, always** (disagree 0.000, by
  construction), at 45 to 111 times the per-delete cost of REPAIR.
- **REPAIR still differs from never-inserted** on 0 to 18.5% of queries:
  leftover history is measurable, as the guide expected.
- **SOFT** reads deleted vectors on every configuration (median
  `scored_revoked` 1,175 to 89,024 per 200 queries): the traversal leak.
- **Audited cost** (a full release delete on a saved copy, mean of 3,
  median across trials): clu128 REPAIR 77.8 ms, of which mutate 17.3, scrub
  0.001, validate 14.7, write 33.2, scan 11.4; clu32h REPAIR 49.7 ms. Writing
  and checking the files cost more than changing the graph. One independent
  scan of the folder: 8.1 ms (clu128), 3.2 ms (clu32h).
- Each repair delete at N = 10,000 costs about 26 to 33 ms, mostly the beam
  search (ef = efC = 100) run for each former in-neighbour. A smaller repair
  beam is an obvious experiment, not done.

### 7.2 Other observations

- On the 200-point demo set, a graph built with M 8 / efS 16 missed record
  42 itself when queried with its own vector (beam stuck in the bridge;
  self-query recall@10 0.8165); with the default M 16 / efS 64 it is 1.000.
  Use the defaults for the demo. (Measured once while preparing A4; the
  numbers come from a scratch probe, not a saved run.)

## 8. What is left (the last part of the project)

1. **F1 integration** on the team's real repository: the stops are already
   on one line of history, so "merging" is pushing these commits and tags,
   then `make verify` on all three laptops (WSL2: run it there, this was
   only run on Ubuntu 24.04).
2. **F2**: `docs/DEMO.md` (the commands in section 3 are a start; a
   `fdb demo prepare` command is optional), `docs/VIVA.md`, report
   sections (`docs/REPORT/`), demo rehearsal. Each person must be able to
   trace insert, search, soft delete, release delete and the scan on paper.
3. **F3**: tag `release-1` where `make verify` passes.
4. Stretch, only if time remains: A9 SHA-256 receipts (`test_receipts`
   is already an optional row in `make verify-a`), B7 SVG picture, B8
   replay experiment.
5. Thursday (guide section 9): the report draft sections in the guide's
   table; for Part 2's slot, sections 2 and 7 here are the material.

## 9. Checked against the Part 2 Team Guide (30 Nov 2026)

| Guide says | Status |
|---|---|
| Never edit Kirtan's files; fill the stubs, add new files | Done. Kirtan's files byte-identical to 34708c2 (an earlier version had added fields to `fdb_internal.h`; reverted) |
| The auditor is `tools/fdb_audit.c` (not `audit_scan.c`) | Done. The scanner and the program are one file; tests and `fdb-bench` compile it in with `FDB_AUDIT_NO_MAIN` |
| A5: the handle does not remember a folder; steps 2, 5, 7, 8 happen in the `fdb` program; write the choice into FORMAT.md | Done: `fdb delete` calls `fdb_delete_in_folder`; FORMAT.md section 4 |
| A5: mark REVOKED first in both modes (moves the entry off the node) | Done (`delete_release` step 3a); a planted bug removing it is caught |
| A5 done-when: REBUILD and REPAIR on a LIVE record, a soft-deleted record and the entry; ZEROED, `vs_slot_is_zero`, invariants, `scored_zeroed == 0` after reset and 50 searches; audit passes after save | `test_coordinator` (in memory and in a folder) |
| A2 tests: 500 records, 50 queries, wrong magic, truncated vectors.bin, bad length, node state 9, edge to node 99999, NaN, save twice; `tu_mkdtemp` / `tu_rmtree` | `test_persist` (plus 60 more damage cases and OOM) |
| A2: create / mark-empty / reuse the folder, `.tmp` then rename, meta.bin last, `fdb_path_sync_dir`, never FDB_OK after a failure | Done (`persist_prepare_dir`, `persist_write_all`) |
| A3: fdb-gen 2-D demo set (200 points, 5 clusters, bridge) and a 128-number set, same seed same bytes; csv_writer | Done (`results/a4_ghost_demo.txt` uses the demo set) |
| A4: ghost demo with ID 42, then an independent read-only auditor; exits nonzero on a soft-deleted save, 0 on a clean one | `results/a4_ghost_demo.txt` |
| A6: forgotten slot, leftover `.tmp`, stale edge, vectors.bin tail, truncated header, interrupted delete; each names its checker; recovery redoes or refuses; `make verify-a` PASS | `results/a6_audit_faults.txt` |
| B2: 600 records, every 7th + first three soft-deleted, hash equal to the filtered build; all deleted; one record; dead nodes have no edges | `test_rebuild` |
| B3: copy in/out first, clear x's edges, reconnect predecessors within M, reconnect the entry, BFS check, error -> coordinator rebuilds; tests: entry, bridge, most incoming, 10% random, 10% clustered | `test_repair` (repair also adds a short beam search and the diversity rule, which the guide suggests as an improvement, plus a reachability fix-up) |
| B4: worlds H, C, E; recall of H and C, ordered-ID disagreement; rebuild makes H == C; `make verify-b` PASS | `fdb-compare`, `test_counterfactual` |
| B5: CSV rows with dataset, seed, live count, pattern, fraction, mode, M/ef, compiler, recall@10, distance calls, exact fallbacks, separate times (graph change, scrub, save, audit, total); release build; 3 seeds, median and range | `results/b5_bench_*.csv` + `_meta.txt` |
| Wording: "single-layer proximity graph", never HNSW; no "provably gone"; numbers only from `results/` | Followed in all Part 2 docs |
| Stretch (A7 receipts, B6 SVG/replay) only if time is left | B6 SVG done (`tools/fdb_svg.c`, `results/b6_*.svg`); A7 receipts and replay not started |
| Friend B's report sections (literature review, results, own implementation part) and viva questions | Drafts in `docs/REPORT/03_literature_review.md`, `08_results.md`, `07_implementation_part2b.md`; answers in `docs/VIVA_B.md` |
