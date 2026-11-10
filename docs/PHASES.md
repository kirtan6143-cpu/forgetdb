# Part 2 in stop phases (Friend A and Friend B)

Part 2 is split into **stops**. A stop is a small piece of work that ends
with a check you can run, a commit, a tag, and a short report to the group.
At the end of every stop, **you and your AI assistant stop**: nothing from
the next stop starts until the check passes and, where marked, the other
person has reached their stop too (a **sync point**).

Why: a stop is small enough to understand fully (the viva covers all of it),
a broken stop is caught before anything is built on it, and the three of you
always know where the others are.

Task names (A1, B2, ...) are the ones in `docs/ARCHITECTURE.md` sections 7
and 8. Details for each are in `docs/HANDOFF.md` sections 6 (A) and 7 (B).

---

## 1. Rules for every stop

**Start of a stop**
1. `git pull` (or `git merge main` on your branch), then `make verify-p1`.
   It must say PASS. If not, fix that first or ask Kirtan.
2. Write the stop's **test first** and watch it fail for the right reason.

**End of a stop: the STOP checklist** (all must hold)
1. `make verify-p1` says `RESULT: PASS`.
2. `make test` says `RESULT: PASS` (every test that exists, yours included).
3. The stop's own "done when" line below holds.
4. If you replaced a stub, its flag in `tests/support/stub_status.h` is 1
   in the same commit.
5. You can explain every changed line without the assistant.
6. Commit, tag and push:
   ```sh
   git add -A
   git commit -m "A stop 2: fdb_save and fdb_open (test_persist)"
   git tag a-stop-2                 # Friend B: b-stop-N
   git push && git push origin a-stop-2
   ```
7. Send the **report** (section 4) to the group.

**Always**
- Edit only your own files (owners: ARCHITECTURE section 3). Need a change
  in someone else's file? Ask them.
- Never edit `include/fdb.h` alone (all three must agree; HANDOFF section 5).
- No deleting outside `build/`: no `rm` of project files, no `git clean`, no
  `git reset --hard`, no `git push --force`. The assistant must ask you
  before running any command that deletes or overwrites files.
- Numbers in docs or the report come only from saved runs in `results/`.

---

## 2. Project prompt (paste at the start of every new AI chat)

> You are helping me with ForgetDB, a pure C17 vector database for a VTU
> BCS304 data-structures project. I am Friend [A or B]. First read
> `docs/ARCHITECTURE.md`, `docs/HANDOFF.md` (STATUS block, my start card,
> rules, known issues) and `docs/PHASES.md`. Work only on the files my role
> owns in ARCHITECTURE section 3. Do not modify `include/fdb.h`. Replace stubs
> without changing their signatures and set the matching flag in
> `tests/support/stub_status.h`. Write a failing test before each change. All
> file access goes through `src/safety/fdb_path.h` (database folders and
> output folders are different marker kinds); never add `system`, `popen`,
> `exec*`, recursive deletes or any other file access. In `src/`, allocate
> only with `fdb_malloc` / `fdb_calloc` / `fdb_realloc`. Change edge lists only
> with `graph_add_edge` / `graph_remove_edge`. Keep coordinates only in the
> vector store (`vs_encode_slot_le` to save, `fdbi_restore_node` to load).
> Ask me before running any command that deletes or overwrites files outside
> `build/` (including `make clean`, `git clean`, `git reset --hard`).
> We work in stops (`docs/PHASES.md`): do only the stop I name, finish with
> its STOP checklist, show me the outputs of `make verify-p1` and `make test`,
> then stop and wait. Explain what you changed so I can defend it in a viva.
> Report measured numbers only from saved runs, and label everything else as
> a target. If the docs and the code disagree, stop and ask me.

**Stop prompt** (paste after the project prompt):

> Do [A or B] stop [N] from `docs/PHASES.md`. Start by running
> `make verify-p1`. Then write the test first, show me it failing, and only
> then implement. End with the STOP checklist and wait for me.

---

## 3. The stops

### Friend A: storage and audit

| Stop | Task | Do | Done when | Wait for |
|---|---|---|---|---|
| **A0** | setup | `docs/TEAM_SETUP.md`; run `fdb trace`, read ARCHITECTURE sections 1, 4, 5, 9 and HANDOFF sections 3, 6 | `make verify-p1` PASS on your laptop; you can explain I1 to I8 and the three node states | nothing |
| **A1** | A1 | Write `docs/FORMAT.md` (byte layout of every allowlisted file: magic, version, little-endian fields, lengths, how REVOKED and ZEROED records and tombstone IDs are stored) and `docs/THREAT_MODEL.md` (what the scan covers and what it does not: OS caches, swap, SSD remapping, backups, the source dataset) | Kirtan and Friend B have read FORMAT.md and agreed (**sync point S1**) | S1 agreement before A2 |
| **A2** | A3 | `tests/test_persist.c` first (save, reopen, same `fdb_graph_hash` and search results, REVOKED and ZEROED records kept, truncated / wrong-magic / bad-length files give `FDB_ERR_BAD_FORMAT` with `*out == NULL`); then `src/storage/format.c` and `persist.c` (copy the pattern of `restore_copy()` in `tests/test_determinism.c`); set `FDB_IMPL_SAVE_OPEN 1` | `build/san/tests/test_persist` and `test_stubs` pass. (`make verify-a` still fails: `test_audit_faults` does not exist yet. Expected.) | nothing |
| **A3** | A2 | `tools/fdb_gen.c` (fixed-seed 2D demo set, 128-D set, labelled notes) and `tools/csv_writer.c/.h`, writing only with `fdb_path_open_output` into `data/` or `results/` | `build/rel/bin/fdb-gen` writes the same bytes twice from the same seed; `check_banned.sh` passes; tell Friend B the `csv_writer` functions (**sync point S2**) | nothing |
| **A4** | A4 + A5 | Show the ghost (soft delete, save, the vector bytes are still in `vectors.bin`); then `tools/fdb_audit.c` with its **own** parser of FORMAT.md, read-only, nonzero exit on any finding | `fdb-audit` exits nonzero on a saved database with a soft-deleted record and 0 on one without; `check_banned.sh` passes (R4) | nothing |
| **A5** | A6 | `fdb_scrub_slot`, then the coordinator `delete_release()` in `src/core/delete.c`, following the 9 steps written there (a REVOKED record may be erased too); set `FDB_IMPL_SCRUB_SLOT 1` and `FDB_IMPL_COORDINATOR 1` | `fdb_delete(.., FDB_DEL_REBUILD)` and `FDB_DEL_REPAIR` turn a LIVE and a REVOKED record into ZEROED, `scored_zeroed == 0`, invariants OK, `fdb-audit` passes after save; any failure returns an error, never `FDB_OK` | **S3**: tag `b-stop-2` (rebuild) before starting; `b-stop-3` (repair) before testing REPAIR mode |
| **A6** | A7 + A8 | `tests/test_audit_faults.c` (each planted fault in ARCHITECTURE A7 detected, and the test names which checker catches it) and `src/storage/recovery.c` (a pending intent blocks reopen, then recovers or refuses with a precise message) | **`make verify-a` PASS** | nothing |
| A7 | A9 (stretch) | `sha256.c`, `receipt.c`, `test_receipts.c` | SHA-256 of "abc" matches; altered / reordered chains rejected | only if A6 and the integration are done |

### Friend B: repair and experiments

| Stop | Task | Do | Done when | Wait for |
|---|---|---|---|---|
| **B0** | setup | `docs/TEAM_SETUP.md`; run `fdb trace`, read ARCHITECTURE sections 1, 4, 8 and HANDOFF sections 3, 7, 8 | `make verify-p1` PASS on your laptop; you can explain the diversity rule, pruning and the reachability guard on the `fdb trace` graph | nothing |
| **B1** | B1 | `docs/EXPERIMENT_PROTOCOL.md`: datasets, deletion patterns (random, clustered, high in-degree), metrics, fixed parameters, separate tuning and evaluation query sets | Kirtan and Friend A have read it; also read Friend A's FORMAT.md (**S1**) | S1 |
| **B2** | B2 | `tests/test_rebuild.c` first (the recipe in HANDOFF section 7 was checked at handoff: rebuilt graph has the same `fdb_graph_hash` as inserting only the LIVE records; plus all-deleted and single-record cases); then `fdb_rebuild_live` in `src/core/rebuild.c`; set `FDB_IMPL_REBUILD 1`; tag `b-stop-2` (this unblocks Friend A's A5, **S3**) | `test_rebuild` and `test_stubs` pass | nothing |
| **B3** | B3 | `tests/test_repair.c` first (deleting the entry node, a bridge node, a high in-degree node, random and clustered batches; no dead edges, BFS reachability, invariants OK); then `fdb_repair_delete` in `src/core/repair.c` (copy `in[x]` and `out[x]` before mutating; reconnect the entry with `fdbi_link_node_from`); call the hook directly until A5 exists; set `FDB_IMPL_REPAIR 1` | `test_repair` passes; report recall after repair vs after rebuild as **measured in a saved run**, not a guess | nothing |
| **B4** | B4 | `tools/fdb_compare.c` (worlds H build-then-delete, C never inserted, E exact on the live set) and `tests/test_counterfactual.c` (same IDs, same tie-breaks) | **`make verify-b` PASS** | nothing |
| **B5** | B5 | `tools/fdb_bench.c`: CSV rows with the metadata in ARCHITECTURE B5, using Friend A's `csv_writer`, written with `fdb_path_open_output` into `results/`; timings from the release build only | one complete saved run in `results/` with its metadata; fallback counts reported | **S2** (`csv_writer`); full release-mode timings need **A5** too |
| B6 | B7, B8 (stretch) | SVG picture; replay experiment | as in ARCHITECTURE section 8 | only if B5 and the integration are done |

### All three: integration and final

| Stop | Who | Do | Done when |
|---|---|---|---|
| **F1** | all | Merge both branches into `main` in this order: A's save/open and scanner with soft delete; B's rebuild through A's coordinator; B's repair with rebuild as fallback (ARCHITECTURE section 12) | `make verify` (everything) PASS on `main` on all three laptops |
| **F2** | all | `docs/DEMO.md`, `docs/VIVA.md`, report sections; rehearse the demo and the viva questions in ARCHITECTURE section 14 | each person can trace insert, search, soft delete, release delete and the audit scan on paper |
| **F3** | Kirtan | Tag the release and keep the zip | tag `release-1` on a `main` where `make verify` passes |

---

## 4. Report to send to the group at every stop

```
[A or B] stop N done: <one line on what now works>
Tag: a-stop-N (or b-stop-N), commit <first 7 characters of git log -1>
make verify-p1: PASS     make test: PASS     (make verify-a/-b: PASS / not yet)
Stub flags now 1: <names, or none>
Measured (from results/<file>): <numbers, or "none this stop">
Needs from others: <nothing, or what and from whom>
Next: stop N+1, <task>
```

---

## 5. If something goes wrong

- **`make verify-p1` fails after your change:** your change broke Part 1.
  Undo the last change (`git diff` shows it; `git restore <file>` undoes one
  file's uncommitted edits) and try again. Do not edit Part 1 files to make
  your work pass; ask Kirtan.
- **A Part 1 function does not do what HANDOFF says:** stop and tell Kirtan
  with the smallest test that shows it. That is a Part 1 bug; it gets fixed
  on `main` with a test.
- **The docs and the code disagree:** the code plus its tests win for what
  the code does today; tell the group so the doc is fixed.
- **Stuck on a sync point:** do the next stop that does not depend on it
  (A: A3, A4; B: B3, B4), or write tests for the waiting stop.
