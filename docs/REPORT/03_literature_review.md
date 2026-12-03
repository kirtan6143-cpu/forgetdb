# 3. Literature review (draft; Friend B's section)

> Draft for the department's DSA_EL_Report_Pages.docx layout. Sources are
> the references already chosen in the project guide (PDF pages 5 to 8 and
> 42 to 44), numbered as there ([R1] to [R12]). The summaries below follow
> the reading recorded in that guide; **before final submission, open each
> paper and check every sentence that reports a finding.** Do not add
> numbers from a paper that you have not checked yourself.

## 3.1 Graph indexes for nearest-neighbour search

Approximate nearest-neighbour (ANN) search finds the stored vectors closest
to a query without comparing it with every stored vector. Graph-based
methods connect each vector to a few nearby vectors and answer a query by
walking the graph from an entry point towards closer and closer vectors.
The best-known method is the Hierarchical Navigable Small World graph
(HNSW) of Malkov and Yashunin [R7], which uses several layers of
proximity graphs with randomly assigned levels and a greedy, best-first
walk with a bounded candidate list.

ForgetDB uses only the bottom part of that idea: **one layer**, a
best-first beam search with two heaps, and the same kind of neighbour
selection rule. We call it a *single-layer proximity graph*, not HNSW,
because one layer without the level hierarchy is not the published
algorithm. This is a scope decision so that deletion and auditing could be
finished first; it is not an algorithmic contribution.

## 3.2 What "delete" means in existing systems

The widely used hnswlib library [R1] offers a deletion *flag*: a marked
item is left out of returned results, but it stays in the graph and in
memory. This is what we call a **soft delete**. Two different questions
follow from it, and the literature treats them separately:

- **What the system still stores and reads.** Chakraborttii et al. [R2]
  report that vectors can be recovered from soft-deleted index files, and
  propose rotating encryption keys per epoch. Culatana and Li [R4]
  distinguish *output safety* (the deleted item is not returned) from
  *traversal safety* (the search does not even read it); in their Faiss
  experiment, filtering the output did not stop the index from scoring
  deleted embeddings internally. They propose checking liveness before
  scoring, repairing the graph, and producing evidence that an outside
  party can check, under an "honest but buggy operator" trust model.
- **How well the index searches after updates.** Xiao et al. [R11] describe
  points becoming unreachable after repeated HNSW updates and propose a
  method (MN-RU) to limit that. Xu et al. [R5] (IP-DiskANN) process graph
  insertions and deletions in place instead of periodically rebuilding.
  Yamashita, Amagata and Matsui [R10] compare logical deletion, physical
  deletion and full rebuilding, and report a trade-off: logical deletion is
  the fastest to apply, rebuilding gives the best search quality afterwards.
  Their accuracy measure (1-Recall@10) is not the same as the mean top-10
  recall we report.

Mukkuzhi et al. [R3] study how retrieved context changes after a deletion
and propose a topology repair based on the state at insertion time. Their
main drift measure compares results before and after the delete. As the
project guide points out, removing a record that was among the results
changes those results even for exact search, which keeps no history at
all; so a before/after comparison cannot by itself show leftover influence
of the deleted record in the graph. Our experiments compare instead with an
index that never contained the record (section 8).

## 3.3 Storage and sanitisation

NIST SP 800-88 [R6] separates logical sanitisation (overwriting through the
normal interfaces) from media sanitisation (making data unrecoverable from
the physical device). Overwriting a file region from a program is the
former: it says nothing about copies kept by the operating system, by SSD
wear-levelling, by backups or by the original dataset. This is why the
ForgetDB auditor states its scope (the logical files of one database
folder) on every report.

## 3.4 The gap this project addresses

| Question | What the reviewed work shows | What ForgetDB does |
|---|---|---|
| Is deletion in graph indexes an unsolved problem? | No: update and repair methods exist [R5, R11]; their evaluation has been studied [R10] | Implements and measures a small, explicit policy: local repair with a canonical rebuild as fallback and reference |
| Are deletion audits new? | No: storage and traversal audits exist [R2, R4] | A separate, read-only checker with its own file parser and a declared scope |
| Is graph repair after deletion new? | No [R3, R5] | Compares local repair with rebuild and with a never-inserted index |
| So what is left? | An engineering question, not a proven gap in research | Building the four deletion promises together in one small C engine and testing them jointly |

The defensible statement is therefore: *this project studies how hard it is
to implement and test several deletion properties together in a small,
standalone C engine.* The claim that no equivalent combined system exists
has not been verified, and the report does not make it.

## References (as in the project guide)

- [R1] hnswlib, official repository and API documentation. https://github.com/nmslib/hnswlib
- [R2] C. Chakraborttii et al., "Ghost Vectors: Soft-Deleted Embeddings Remain Reconstructible in HNSW Vector Databases", 2026 preprint. https://arxiv.org/abs/2606.18497
- [R3] A. Mukkuzhi et al., "Ghost Echoes: Semantic Erasure Failure in Retrieval-Backed Applications", 2026 preprint. https://arxiv.org/html/2608.20352v1
- [R4] S. Culatana and K. Li, "Beyond Output Filtering: Externally Auditable Erasure for Inference-Time RAG Memory", 2026 preprint. https://arxiv.org/html/2609.19456v1
- [R5] H. Xu et al., "In-Place Updates of a Graph Index for Streaming Approximate Nearest Neighbor Search", 2025. https://arxiv.org/abs/2502.13826
- [R6] NIST SP 800-88 Rev. 2, "Guidelines for Media Sanitization", 2025. https://csrc.nist.gov/pubs/sp/800/88/r2/final
- [R7] Y. Malkov and D. Yashunin, "Efficient and robust approximate nearest neighbor search using Hierarchical Navigable Small World graphs", 2016. https://arxiv.org/abs/1603.09320
- [R8] NIST FIPS 180-4, "Secure Hash Standard". (Used only if the receipts stretch goal is built.)
- [R9] Faiss SIFT1M demo and vector-file input. (Not used: SIFT could not be obtained; our data is synthetic.)
- [R10] Yamashita, Amagata and Matsui, "How Should We Evaluate Data Deletion in Graph-Based ANN Indexes?", NeurIPS 2025 ML for Systems workshop.
- [R11] Xiao et al., "Enhancing HNSW Index for Real-Time Updates", 2024.
- [R12] Clang sanitizer documentation (AddressSanitizer, UndefinedBehaviorSanitizer), used for testing.

(Copy the full entries for [R8] to [R12] from the guide's reference pages 43 and 44 into the department's citation style.)
