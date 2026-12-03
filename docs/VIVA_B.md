# Friend B viva: answers to study (rebuild, repair, BFS, the three worlds, benchmark)

The six questions are the ones the Part 2 Team Guide lists for Friend B.
Learn the reasoning, not the wording: the examiner will ask "why".
Code references point to the file and function to open if asked to show it.

## 1. Why can't you just delete the node from the graph?

Other nodes route through it. Its in-neighbours reach parts of the graph
*through* it, and some nodes may be reachable *only* through it (a bridge
between two clusters). Removing it without fixing those routes can leave
LIVE records that no search can reach, and recall drops. Also, removing it
from memory alone does not remove its bytes from the files; that is Friend
A's scrub and save. Show: `results/b6_bridge_repair.svg`.

## 2. Why copy in[x] and out[x] before changing them?

`graph_remove_edge` edits those same lists (it keeps the incoming lists
consistent with the outgoing ones). If we loop over `in[x]` while removing
edges, the list shrinks and shifts under the loop and we skip or misread
entries. So we take a copy first, then remove, then use the copy to know who
needs a new edge (`fdb_repair_delete`, step 0 in `src/core/repair.c`).

## 3. Why does rebuild give exactly the never-inserted graph, and repair may not?

Rebuild throws away every edge and re-links the LIVE nodes in insertion
order with the same deterministic construction step. At each step it sees
the same graph and entry point that a fresh build of only those records
would see, so it makes identical choices: `graph_equal = 1` in every
REBUILD trial. Repair only patches the neighbourhood: edges that other
nodes chose *because x existed* stay. That leftover is measured: repair's
results differ from the never-inserted index on 0% to 18.5% of queries
(median per configuration).

## 4. Why is "undo the insertion" wrong?

Records inserted after x chose their neighbours by searching a graph that
contained x, and x's insertion also added reverse edges and pruned other
nodes' lists. Removing x's own edges does not undo those later choices, so
the graph is not the one we would have without x. Only a rebuild (or
replaying all later insertions) gets there.

## 5. How does BFS prove every LIVE node is reachable? What is its cost?

Start at the entry point, put it in a queue, mark it seen; repeatedly take
a node from the queue and add each unseen neighbour (following outgoing
edges, as search does). When the queue is empty, the marked nodes are
exactly the nodes any search from the entry can possibly visit. Any LIVE
node left unmarked is unreachable. Each node enters the queue at most once
and each edge is looked at once, so the cost is **O(nodes + edges)**. Code:
`bfs_from` and `fdb_reachability` in `src/core/repair.c`.

## 6. When would you pick repair over rebuild?

Repair is 45 to 111 times cheaper per delete (about 30 ms vs 1.4 to 2.8 s at
10,000 records) and keeps recall within 2 points of rebuild for scattered
deletions. Rebuild is the right choice when deletions are large or
concentrated: with 30% of one region deleted (128-D), repair was 5.35
points worse, and with 30% of the best-connected records deleted (one seed)
10.6 points worse. Rebuild is also the choice when you need the graph to
carry **no** history of the deleted records. A sensible policy: repair
each delete, rebuild periodically or after big batches. The coordinator
already falls back to rebuild if repair fails.

## Follow-ups to expect

- **What are the three worlds?** H = build all, then delete; C = never
  inserted (survivors only, same order); E = exact search on the live set.
  E measures quality, C measures leftover history.
- **Why compare with C and not with "before the delete"?** Even exact search
  changes its answer when a returned record is deleted, and exact search
  has no history. Only C isolates the graph's memory of the deleted record.
- **Why is the benchmark's rebuild timing sampled?** 3,000 full rebuilds
  would take hours. Five real rebuild deletes are timed per trial; the rest
  of the batch reaches the same graph with one rebuild, which is valid
  because the rebuilt graph depends only on the live set; every row checks
  it (`graph_equal`).
- **Why can repair recall be higher than rebuild's?** Repair keeps the
  surviving nodes' edges (apart from a rare swap in the reachability
  fix-up) and adds new ones, so some nodes end up with extra
  useful routes. The differences are about one point or less.
- **What did the stress test show?** Deleting hubs first is the worst case
  for local repair (10.6 points below rebuild at 30%, 128-D, one seed).
- **Is the beam search inside repair the main cost?** Yes: each former
  in-neighbour runs a search with ef = 100. A smaller repair beam is an
  obvious experiment we did not run.
