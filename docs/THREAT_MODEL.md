# ForgetDB threat model and audit scope (Friend A, task A1)

This file says exactly what a passing `fdb-audit` scan establishes and what
it does not. The demo must show the one-line scope (section 5) on screen.

## 1. Setting

- One process, one writer, no network service. Searches are paused for the
  whole release-mode delete (v1 is single-threaded, so this holds by
  construction).
- The engine is assumed **honest but possibly buggy**: it does not try to
  hide copies, but it may have bugs that leave them. The scanner exists to
  catch those bugs independently of the engine's own success status.
- A malicious operator who edits files, keeps copies elsewhere or replaces
  the whole folder is **out of scope**.

## 2. What `fdb-audit scan DIR` covers

Only the files of **one database folder**:

| Check | What it looks at | Finding if |
|---|---|---|
| Scope | every entry in the folder (read with `opendir`, never opened unless its name is allowlisted) | an entry that is not `FDB_MARKER`, `meta.bin`, `vectors.bin`, `nodes.bin`, `edges.bin`, `events.bin`; a leftover `*.tmp`; a sub-folder; `pending.bin` (interrupted delete) |
| Structure | its own parser of FORMAT.md | wrong magic, version, flags or checksum; a length that does not match; generations that differ |
| Revoked slots | `nodes.bin` states + `vectors.bin` | a REVOKED record (soft delete: vector still stored); a ZEROED record whose slot is not all zero bytes |
| Graph | `edges.bin` | an edge to or from a ZEROED record; a target out of range |
| Pattern (optional, `--fixture FILE`) | raw bytes of every allowlisted file in the folder, in chunks with `len - 1` bytes of overlap | the target vector's bytes appear anywhere except a LIVE record's own slot |

A pattern match inside the slot of a **LIVE** record is reported as an
*authorised duplicate* (two IDs may hold identical vectors; deleting one must
not touch the other). It does not fail the scan, but it is listed.

Exit status: `0` PASS, `1` FAIL (at least one finding, each with file and
byte offset), `2` INCOMPLETE (a file could not be read, bad arguments).
INCOMPLETE is never shown as PASS.

## 3. What a passing scan does NOT establish

- **Copies outside the folder**: OS page cache, swap, core dumps, editor
  backups, file-system snapshots, old backups, replicas, the terminal
  scroll-back, anything a client already saw in search results.
- **Physical media**: SSD wear levelling and remapping, journaling file
  systems and freed blocks can keep old bytes. An application-level
  overwrite is not media sanitisation (NIST SP 800-88).
- **The source dataset**: the `.fvecs` file the database was built from,
  and the fixture used for the pattern scan, live in `data/` or `results/`,
  outside the database folder. Keeping them means the vector has not left
  the machine. The demo says so.
- **Transformed copies**: the pattern scan looks for the exact little-endian
  float32 bytes. A copy that is compressed, encrypted, reordered, rounded or
  stored as text is not detected. v1 forbids such encodings in its own
  files, so the structured checks cover them; other programs are out of
  scope.
- **Retained metadata**: a ZEROED record's opaque ID, insertion sequence and
  state stay in `nodes.bin` as a tombstone (FORMAT.md 2.3). The fact that a
  record with that ID once existed is not erased.
- **History in the graph**: a local repair can leave edges that were chosen
  because the deleted record once existed. That is measured by the
  counterfactual comparison (`fdb-compare`, EXPERIMENT_PROTOCOL.md), not by
  the scan. A canonical rebuild removes it by construction.
- **Process memory after close**: `fdb_close` and buffer growth wipe the
  engine's own buffers, but the OS may still hold freed pages.
- **Crash-proof erasure**: `fsync` on files and folders is requested and its
  result checked, but power-loss behaviour depends on the OS and disk and
  was not tested. The claim is "successful-operation deletion".

## 4. The deletion log (`events.bin`)

Each committed release delete appends an event with counts and FNV-1a 64
digests of the files it wrote (FORMAT.md 2.6). This lets a reviewer see
that a given folder state was produced by a logged delete and notice
accidental changes. It is **not** tamper evidence: FNV-1a is not a
cryptographic hash and the log is not anchored anywhere outside the
folder, so anyone can rewrite the whole log consistently. Hash-chained
SHA-256 receipts against a separately kept head are the A7 stretch goal,
and even those would only authenticate a statement, not prove that no
other copy exists.

## 5. Scope line for the demo screen

> Audit covers engine-owned logical files in this directory. The synthetic
> source fixture remains outside the scope. No physical-device erasure claim.

Safe wording for results: *"The checker found no unauthorised copy in these
enumerated logical files, under this format and scan procedure."* Do not say
"all data is provably gone" or "search cannot reveal that a deletion
happened".
