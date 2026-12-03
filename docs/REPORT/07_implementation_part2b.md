# 7.x Implementation, Part 2b: graph maintenance and experiments (draft; Friend B)

> Draft of Friend B's share of the Implementation section (the guide asks
> each person to write their own part). Part 1 (Kirtan) and Part 2a
> (Friend A: files, coordinator, auditor) have their own subsections.
> AI assistance: this part was written with Claude (Anthropic); state this
> in the report as the guide requires.

## 7.x.1 Canonical rebuild (`src/core/rebuild.c`)

`fdb_rebuild_live(db)` removes **every** edge (`fdbi_clear_edges` on each
node) and then links each LIVE node again, in insertion order, with the
same construction step that `fdb_insert` uses (`fdbi_link_node`).

Why the result equals the index that never contained the deleted records:
when node *u* is linked, the graph holds exactly the edges that the LIVE
nodes before *u* built among themselves, and the entry point is the lowest
LIVE node. A fresh index built from only the LIVE records, in the same
order, sees the same graph at that moment, runs the same deterministic
beam search and neighbour-selection rule, and so makes the same choices.
`tests/test_rebuild.c` checks this by comparing graph hashes (600 records,
every 7th and the first three deleted), plus the empty, all-deleted and
one-record cases and out-of-memory at every allocation.

Cost: one full build, O(n · ef · M) distance computations, so it is slow
(1.4 to 2.8 s per delete at n = 10,000 in our runs).

## 7.x.2 Local repair (`src/core/repair.c`)

`fdb_repair_delete(db, x)` fixes only the neighbourhood of the deleted
node *x*:

1. **Allocate every buffer first.** If memory runs out here, nothing has
   changed.
2. **Copy `in[x]` and `out[x]`** before changing anything: removing edges
   changes those lists while we would be reading them.
3. **Isolate x**: mark it REVOKED if it is still LIVE, then remove every
   edge touching it (`graph_remove_edge` keeps the incoming lists
   consistent). From now on no search can reach x, so its vector is never
   read again.
4. **One replacement edge for each former in-neighbour p.** p lost one
   route (p → x). Candidates are x's former out-neighbours (the places p
   used to reach through x) plus the nodes a short beam search from p
   finds. The new edge goes to the closest candidate that passes the same
   diversity rule as construction (closer to p than to any neighbour p
   already has), or to the closest candidate if none passes. p's other
   edges are kept, so repair never removes a route another node depends on.
5. **Entry point.** If the entry point has no outgoing edge left while
   other LIVE nodes exist, it is reconnected.
6. **Reachability check (BFS with an array queue).** Walk from the entry
   point over outgoing edges. Any LIVE node not reached gets an edge from
   its nearest reachable LIVE node (if that node is full, it gives up an
   edge whose target has another incoming edge). Repeat a few passes; if a
   LIVE node is still unreachable, return an error and the coordinator
   rebuilds instead.
7. `fdb_check_invariants` must pass.

Cost: the BFS is O(nodes + edges); the beam searches dominate, about
26 to 36 ms per delete at n = 10,000. `tests/test_repair.c` deletes the
entry point repeatedly, a bridge between two clusters, the 40 highest
in-degree nodes, 10% random and 10% clustered, and checks after each
delete: x has no edges, no edge touches a deleted node, every LIVE node is
reachable, invariants hold, searches never return or read a deleted record,
and every affected neighbour got its edge back.

## 7.x.3 The three worlds (`tools/worlds.c`, `fdb-compare`)

For one deletion set and one mode, `worlds_run` builds:

- **H**: insert all records, then delete the set one by one with the mode
  under test;
- **C**: a fresh index with only the survivors, in the same order and with
  the same settings;
- **E**: exact (brute-force) search on the live set.

It reports recall of H and C against E, the share of queries whose ordered
results differ between H and C, whether the two graphs are identical, how
many deleted IDs H returned, how many deleted vectors H's searches read,
and query and delete times. `fdb-compare worlds` prints this for any data
file; `fdb-compare dbs` compares two saved databases.
`tests/test_counterfactual.c` checks that REBUILD always gives H = C, that
an empty deletion set gives H = C, that ties are broken the same way in
both worlds, and that the disagreement counter really counts.

## 7.x.4 Benchmark (`fdb-bench`) and picture (`fdb-svg`)

`fdb-bench` runs the matrix in `docs/EXPERIMENT_PROTOCOL.md` and writes
one CSV row per trial, plus a metadata file (compiler, build, settings,
input checksums). For REPAIR and REBUILD it also deletes 3 records on a
saved copy through the full durable path and runs the independent auditor,
so the time of each phase is measured separately.

`fdb-svg` (stretch goal B6) draws the 2-D demo graph before and after a
delete: kept edges grey, edges added by repair orange, removed edges
dashed, the deleted record as a red cross drawn from the input file
(the engine no longer has its coordinates). See `results/b6_*.svg`.

## 7.x.5 Data structures used in this part

| Structure | Where | Why |
|---|---|---|
| Outgoing and incoming adjacency lists | repair, rebuild | incoming lists find every node that pointed at x without scanning all edges |
| Array queue | BFS reachability | O(nodes + edges) check that every LIVE node can still be reached |
| Two heaps (min-heap frontier, bounded max-heap of best results) | beam search inside repair | the same search as Part 1, reused to find replacement candidates |
| Sorted arrays + binary search | `fdb-svg` | compare edge sets before and after |
| Fisher–Yates shuffle, sorting by (distance, ID) | deletion patterns | deterministic, reproducible deletion sets |
