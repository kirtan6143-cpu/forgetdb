# ForgetDB experiment protocol (Friend B, task B1)

Purpose: compare the three deletion modes (SOFT baseline, REPAIR, REBUILD)
on the same inputs, for retrieval quality, cost and residual history.
Everything here is a **plan and a set of fixed parameters**. A number is a
result only once it is in a saved run under `results/` with its metadata.

## 1. Questions (from the project guide, RQ1 to RQ4)

1. Do release modes keep the invariants (no deleted ID returned, no read of
   a deleted vector, zeroed slot, clean audit) in every tested run?
2. What does local repair cost and lose compared to a canonical rebuild?
3. How much do search results of a repaired index still differ from an
   index that never contained the deleted records?
4. How is the time of a deletion split between mutation, scrub, writing the
   files and checking them?

## 2. Datasets (all synthetic, generated in C by `fdb-gen`)

| Name | Command | Shape | Why |
|---|---|---|---|
| D1 `clu128` | `fdb-gen vec --dim 128 --n N --clusters 20 --spread 4.0 --seed S` | clustered, 128-D | the guide's controlled 128-D set |
| D2 `clu32h` | `fdb-gen vec --dim 32 --n N --clusters 20 --spread 8.0 --seed S` | heavily overlapping clusters, 32-D | the Part 1 recall fixture's shape, harder for the graph |

- Query sets come from the same cluster centres with independent point
  streams: `--stream 1` is the **tuning** set, `--stream 2` the
  **evaluation** set. Parameters are never changed after looking at the
  evaluation set.
- SIFT (TexMex) is **not used**: it could not be downloaded or its terms
  checked in this environment. Results are therefore about synthetic data
  only and say nothing about real descriptors (external validity: none yet).
- The CSV records an FNV-1a 64 checksum of each input file.

## 3. Deletion patterns (the same IDs for every mode)

| Pattern | Rule |
|---|---|
| `random` | Fisher-Yates shuffle of all IDs with the run seed; take the first `f * N` |
| `clustered` | anchor = a record picked by the run seed; delete the `f * N` records nearest to it by exact distance (ties by ID), the anchor included. (A fixed anchor would make the three seeds identical trials.) |
| `indegree` | sort records by in-degree in the freshly built graph, highest first, ties by smaller ID; take the first `f * N` (a structural stress test, labelled as such) |

Fractions `f`: 1%, 10%, 30%. Deletions are applied one by one, in the order
listed, through `fdb_delete`.

## 4. Fixed parameters

`M = 16`, `ef_construction = 100`, `ef_search = 64`, `k = 10`. These are
starting settings carried over from Part 1, not tuned optima. The beam
widening and exact fallback of `fdb_search` stay on; every fallback is
counted (`exact_fallback_queries`) and reported.

## 5. Worlds for one trial

| World | How it is built | Used for |
|---|---|---|
| H (historical) | insert all N in ID order, then delete the set with the mode under test | the system being evaluated |
| C (counterfactual) | fresh database, insert only the surviving records in the same order | reference for leftover history |
| E (exact) | `fdb_search_exact` on H's live set (equal to C's live set) | reference for quality |

H and C have identical live IDs, vectors, options and tie-breaking, and the
graph has no randomness, so any difference comes from history.

## 6. Metrics (one CSV row per trial)

| Column | Definition |
|---|---|
| `recall_h`, `recall_c` | mean over evaluation queries of `|returned ∩ exact top-k| / min(k, live)` |
| `disagree_frac` | fraction of evaluation queries whose ordered returned IDs differ between H and C |
| `graph_equal` | 1 if `fdb_graph_hash(H) == fdb_graph_hash(C)` |
| `returned_deleted` | deleted IDs returned by H (must be 0 in every mode) |
| `scored_revoked`, `scored_zeroed` | reads of deleted vectors during the evaluation searches on H (release modes: both must be 0; SOFT: expected > 0) |
| `fallback_h` | evaluation queries on H answered by the exact fallback |
| `unreachable_h` | LIVE records of H not reachable from the entry (BFS) |
| `mutate_ms` | wall time of all deletions of the trial, in memory (no files) |
| `query_us_median`, `query_us_p95` | per-query time on H, evaluation set, warm-up pass first |
| `dist_per_query` | engine distance calls per evaluation query on H |
| audited columns | for a sample of deletions on a saved copy: `audited_total_ms` (a whole `fdb_delete_in_folder` call) split into `mutate`, `scrub`, `validate`, `write`, `scan` from its trace |

Timings come from the release build (`-O2`, no sanitizers) only, with the
compiler line and flags in the CSV.

## 7. Matrix and procedure

Core matrix (as in the guide): **2 datasets x 3 modes x 2 patterns
(`random`, `clustered`) x 3 fractions x 3 seeds = 108 trials**. `indegree`
is an extra stress run (one seed; the pattern does not use the seed).

1. Pilot: one seed, N = 2,000, to check run time and catch bugs.
2. Full: N = 10,000 per dataset, 200 evaluation queries (stream 2).
3. For each trial build H fresh (no reuse between modes), delete, evaluate,
   build C, evaluate, write the row (`fdb-bench`, tools/worlds.c).

Two cost-control rules, both recorded in the CSV:

- **REBUILD timing is sampled.** A REBUILD delete re-builds the whole graph
  (one fresh insertion per live record), so 3,000 of them at N = 10,000
  would take hours. The first 5 deletions go through `fdb_delete` and are
  timed (`per_delete_ms`); the rest are revoked and the graph is rebuilt
  once, then each slot is scrubbed (`rebuild_batched = 1`). The canonical
  graph depends only on the live set, so the end state is the same; every
  REBUILD row checks it (`graph_equal = 1` is a hard gate).
- **Audited deletes are sampled.** For REPAIR and REBUILD, a saved copy is
  built and the first 3 deletions run through `fdb_delete_in_folder`
  (intent, coordinator, write, scan, log); the `audited_*` columns are their means. Then
  the independent scanner runs once (`audit_scan_ms`, `audit_result`).

Report median and range across seeds. Queries inside one graph are not
independent replications of the graph.

## 8. Fairness rules

- Same live set, queries, options, compiler flags and machine for every mode.
- The SOFT baseline is the strong one: `fdb_search` fills `k` with live
  results (beam widening), it is not "find k then drop the deleted".
- If REBUILD wins on quality, say so. REBUILD equals C by construction
  (`graph_equal = 1`), which is why it is the correctness reference.
- "Repair recall within 2 percentage points of rebuild" is a **target**,
  not a result. If it is missed, report the gap.
- A null result (H and C agree) is reported as such; the test is not
  changed until a difference appears.

## 9. Ablations (extra, not part of the 108)

- Audited vs in-memory deletion time (cost of writing and checking files).
- `indegree` pattern (structural stress).
- Repair without its reachability fix-up step is **not** run: it is not a
  separate code path in v1.
