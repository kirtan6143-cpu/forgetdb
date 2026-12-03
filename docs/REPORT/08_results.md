# 8. Results (draft; Friend B's section)

> Every number here is copied from a saved run in `results/` (file named in
> each subsection). Nothing is estimated. Results are on **synthetic data
> only**, on one machine (gcc 13.3.0, `-O2` release build, Linux x86_64,
> 2 vCPU); they say nothing about real embeddings or other hardware.
> Section numbers follow the research questions RQ1 to RQ4.

## 8.1 Setup

| Item | Value | Source |
|---|---|---|
| Datasets | `clu128`: 10,000 vectors, 128-D, 20 clusters, spread 4.0; `clu32h`: 10,000 vectors, 32-D, 20 heavily overlapping clusters, spread 8.0 (both generated in C by `fdb-gen`) | `results/b5_datasets.txt` |
| Queries | 200 held-out queries per dataset (a separate random stream) | same |
| Index settings | M = 16, efConstruction = 100, efSearch = 64, k = 10 | `results/b5_*_meta.txt` |
| Deletion patterns | random; clustered (the records nearest an anchor chosen by the seed); in-degree (highest in-degree first; stress test, 1 seed) | `docs/EXPERIMENT_PROTOCOL.md` |
| Fractions, seeds | 1%, 10%, 30%; seeds 1, 2, 3 | same |
| Trials | 108 core trials (2 datasets x 3 modes x 2 patterns x 3 fractions x 3 seeds) + 18 in-degree trials | `results/b5_bench_*.csv`, `results/b5_indegree_*.csv` |

Three worlds are compared in every trial: **H** (insert everything, then
delete with the mode under test), **C** (insert only the survivors, same
order: the index that never contained the deleted records) and **E**
(exact search on the same live set). Recall is the mean, over queries, of
|returned ∩ exact top-10| / 10.

Baseline before any deletion (Part 1): the graph search reaches recall@10 =
**0.9945** against brute force on the 2,000 x 32-D test fixture. At
efSearch = 10 it needs about 12 times fewer distance computations than
brute force (167 vs 2,000 per query), at recall 0.8620.
Source: `results/p1_verify.txt`.

## 8.2 RQ1: are the deletion promises kept?

| Check | Result | Source |
|---|---|---|
| Deleted IDs returned by search, all 126 trials, all modes | **0** | `results/b5_*.csv` (`returned_deleted`) |
| Deleted vectors read by searches, REPAIR and REBUILD | **0** in every trial | (`scored_revoked`, `scored_zeroed`) |
| Deleted vectors read by searches, SOFT baseline | median **1,175 to 89,024** per 200 queries, depending on the configuration | (`scored_revoked`) |
| Independent audit after real deletes on a saved copy | **PASS** in every audited trial | (`audit_result`) |
| REBUILD gives exactly the never-inserted graph | yes, in every REBUILD trial (`graph_equal = 1`) | (`graph_equal`) |
| Records unreachable from the entry point after deletion | **0**; queries needing the exact fallback: **0** | (`unreachable_h`, `fallback_h`) |
| Planted faults (forgotten slot, leftover temporary file, stale edge, extra bytes, truncated header, interrupted delete, altered log, unexpected file) | each detected; the checker that caught it is named | `results/a6_audit_faults.txt` |
| Deliberately planted bugs in the Part 2 code | **24 of 25** caught by the tests; the one miss removes a check that a second check duplicates | `results/part2_mutation_checks.txt` |

So, in the tested runs, the three engine-side promises held for both real
deletion modes, and the soft delete broke the "never read" promise every
time. "Zero in tested runs" is a measurement, not a proof.

The demonstration case (`results/a4_ghost_demo.txt`): after a soft delete
of record 42, a search no longer returns it but still reads its vector
once, and the auditor finds its 8 bytes at `vectors.bin` offsets 360 to 367.
After a REPAIR delete the auditor passes.

## 8.3 RQ2: what does local repair cost and lose, compared with rebuild?

Median over 3 seeds. Gap = median over seeds of (rebuild recall − repair
recall), in percentage points. Disagreement = share of queries whose
ordered result IDs differ from the never-inserted index C.
Source: `results/b5_bench_clu128.csv`, `results/b5_bench_clu32h.csv`.

| Dataset | Pattern | Deleted | Repair recall | Rebuild recall | Gap (pp) | Repair disagreement | Time per delete: repair / rebuild |
|---|---|---|---|---|---|---|---|
| clu128 | random | 1% | 0.9800 | 0.9705 | −0.95 | 0.015 | 31.0 ms / 2650 ms |
| clu128 | random | 10% | 0.9845 | 0.9875 | +0.20 | 0.070 | 30.5 ms / 2276 ms |
| clu128 | random | 30% | 0.9780 | 0.9950 | +1.85 | 0.070 | 27.4 ms / 2669 ms |
| clu128 | clustered | 1% | 0.9800 | 0.9800 | 0.00 | 0.000 | 33.6 ms / 2847 ms |
| clu128 | clustered | 10% | 0.9430 | 0.9530 | +1.55 | 0.075 | 32.3 ms / 2731 ms |
| clu128 | clustered | 30% | **0.9105** | 0.9685 | **+5.35** | 0.135 | 25.7 ms / 2847 ms |
| clu32h | random | 1% | 0.9740 | 0.9745 | +0.05 | 0.025 | 34.3 ms / 1549 ms |
| clu32h | random | 10% | 0.9725 | 0.9705 | −0.20 | 0.140 | 28.2 ms / 1370 ms |
| clu32h | random | 30% | 0.9765 | 0.9750 | 0.00 | 0.160 | 25.7 ms / 1594 ms |
| clu32h | clustered | 1% | 0.9725 | 0.9735 | +0.10 | 0.025 | 35.8 ms / 1616 ms |
| clu32h | clustered | 10% | 0.9720 | 0.9695 | −0.25 | 0.125 | 30.5 ms / 1710 ms |
| clu32h | clustered | 30% | 0.9740 | 0.9715 | −0.05 | 0.185 | 26.4 ms / 1418 ms |

Findings:

1. **Cost.** A repair delete costs about 26 to 36 ms; a rebuild delete
   (which re-inserts every live record) costs 1.4 to 2.8 s, i.e. **45 to 111
   times more** per delete.
2. **Quality.** The target "repair recall within 2 points of rebuild" holds
   in 11 of the 12 configurations. It **fails** for clustered 30%
   deletions in 128-D (gap 5.35 points): when a whole region of the data
   is removed, giving each affected node one replacement edge is not
   enough to restore good routes. This is a measured negative result.
3. In some configurations repair is slightly *better* than rebuild
   (negative gap). Repair keeps the surviving nodes' edges (apart from a
   rare swap in its reachability fix-up) and adds new ones, so the graph
   can end with useful extra routes; the differences are within about one
   point.

**Stress test (in-degree pattern, 1 seed, so no ranges).** Deleting the
best-connected records first is the hardest case for repair.
Source: `results/b5_indegree_*.csv`.

| Dataset | Deleted | Soft recall | Repair recall | Rebuild recall |
|---|---|---|---|---|
| clu128 | 10% | 0.9675 | 0.9755 | 0.9860 |
| clu128 | 30% | 0.9165 | **0.8755** | 0.9815 |
| clu32h | 30% | 0.9260 | 0.9750 | 0.9760 |

With 30% of the hubs removed from the 128-D set, repair falls 10.6 points
below rebuild (one seed). Together with the clustered result, this suggests
when to choose which mode: **repair for scattered deletions, rebuild (or a
periodic rebuild) after large or concentrated deletions.**

A one-seed check on the Part 1 recall fixture (2,000 x 32-D, 10% random
deletions) gave repair 0.9935 vs rebuild 0.9915 (`results/b3_repair_recall.txt`).

## 8.4 RQ3: how much history is left after a delete?

REBUILD's results agree with the never-inserted index C on **every** query
(disagreement 0.000 in all 36 REBUILD trials), because the rebuilt graph
*is* C's graph (`graph_equal = 1`). REPAIR's results differ from C on
**0% to 18.5%** of queries (medians per configuration; up to 25% in the
in-degree stress test). So after a repair, the graph still carries
measurable traces of records that were deleted: some edges exist only
because those records were once there. Deleting record 42 from the demo
set changes 18 directed edges with repair and 19 with rebuild, out of
3,200 (`results/b6_svg.txt`); figures `results/b6_repair42.svg` and
`results/b6_bridge_repair.svg` show which edges.

Comparing with C rather than with the index *before* the delete matters:
even exact search, which keeps no history, changes its answer when a
returned record is deleted (`test_counterfactual`).

## 8.5 RQ4: where does the time of a delete go?

A full release delete on a saved database (mean of 3 deletes per trial,
median across trials; source `results/b5_bench_*.csv`, `audited_*`
columns):

| Dataset | Mode | Total | Graph change | Wipe | Invariant check | Writing files | Re-reading files | Independent audit (separate run) |
|---|---|---|---|---|---|---|---|---|
| clu128 | repair | 77.8 ms | 17.3 | 0.001 | 14.7 | 33.2 | 11.4 | 8.1 |
| clu128 | rebuild | 2645.0 ms | 2579.8 | 0.001 | 13.0 | 33.7 | 11.6 | 8.2 |
| clu32h | repair | 49.7 ms | 15.6 | 0.001 | 12.7 | 15.4 | 4.8 | 3.2 |
| clu32h | rebuild | 1542.9 ms | 1506.1 | 0.000 | 13.3 | 15.7 | 5.1 | 3.2 |

For REPAIR, **making the delete durable and checked costs more than the
delete itself**: writing, checking and re-reading take about two thirds
(32-D) to three quarters (128-D) of the time; wiping the bytes in memory is negligible. For
REBUILD the graph reconstruction dominates everything else.

## 8.6 Threats to validity

- Synthetic data only; real embeddings may have different structure.
- One machine, two benchmark processes in parallel (one per core); timings
  vary by up to about 20% between runs, while recall and agreement are
  deterministic and were identical on a re-run.
- REBUILD's per-delete time is the mean of 5 timed deletes per trial; the
  rest of each batch was applied with one rebuild (same final graph,
  checked by `graph_equal`).
- The in-degree stress test has one seed.
- The parameters are starting values, not tuned optima.
