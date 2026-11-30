# ForgetDB on-disk format, version 1 (Friend A, task A1)

Status: implemented by `src/storage/format.c` and `src/storage/persist.c`
(writer and engine reader) and, independently, by `tools/fdb_audit.c`
(read-only scanner with its own parser). If this file and the code
disagree, the tests win for what the code does today; fix this file.

## 1. General rules

- A database is one folder holding `FDB_MARKER` (database kind, written by
  `fdb_path_create_dir` / `fdb_path_mark_empty_dir`) plus the files below.
  Nothing else is ever opened (allowlist in `src/safety/fdb_path.c`).
- Every integer is **little-endian**, unsigned, fixed width (`u8`, `u32`,
  `u64`). Every coordinate is **IEEE-754 binary32, little-endian**, written
  only through `vs_encode_slot_le`. No C struct is ever written with
  `fwrite`: every field is encoded byte by byte.
- Every file is written as `<name>.tmp`, flushed and `fsync`ed, then renamed
  over `<name>` (`fdb_path_replace_db_file`), then the folder is synced.
- Every length and offset is checked against the real file length before
  anything is allocated. A file that is too short, too long, has the wrong
  magic, version or checksum is refused with `FDB_ERR_BAD_FORMAT`.

### 1.1 Common header (24 bytes) and trailer (8 bytes)

| Offset | Size | Field | Value |
|---|---|---|---|
| 0 | 8 | magic | ASCII, one per file (table in 1.2) |
| 8 | 4 | `format_version` | `1` |
| 12 | 4 | `flags` | `0` (any other value is refused) |
| 16 | 8 | `generation` | see section 3 |
| end-8 | 8 | `checksum` | FNV-1a 64 over every byte before the trailer |

The checksum detects accidental corruption (a flipped or truncated byte).
It is **not** a security hash: anyone can recompute it. SHA-256 receipts
are the A7 stretch goal.

### 1.2 Files

| File | Magic | Written by | Holds coordinates? |
|---|---|---|---|
| `meta.bin` | `FDB-META` | `fdb_save` | no |
| `vectors.bin` | `FDB-VECS` | `fdb_save` | **yes: the only file that does** |
| `nodes.bin` | `FDB-NODE` | `fdb_save` | no (IDs, sequence numbers, states) |
| `edges.bin` | `FDB-EDGE` | `fdb_save` | no (node indices only) |
| `pending.bin` | `FDB-PEND` | `fdb_delete_in_folder` (release delete) | no (revocation intent) |
| `events.bin` | `FDB-EVNT` | `fdb_delete_in_folder`, recovery | no (counts and checksums) |
| `payloads.bin` | - | **not used in v1** | - |

`payloads.bin` is on the allowlist for a later version with text labels.
v1 never writes it; `fdb-audit` reports it as unexpected if it appears.

## 2. Layouts (offsets are from the start of the file)

### 2.1 `meta.bin` (always 96 bytes)

| Offset | Size | Field |
|---|---|---|
| 0 | 24 | header |
| 24 | 4 | `dim` (1..65536) |
| 28 | 4 | `M` (2..1024) |
| 32 | 4 | `ef_construction` (>= 1) |
| 36 | 4 | `ef_search` (>= 1) |
| 40 | 8 | `seed` (reserved, stored as given) |
| 48 | 4 | `n_nodes` |
| 52 | 4 | reserved, `0` |
| 56 | 8 | `next_seq` |
| 64 | 8 | `live_count` |
| 72 | 8 | `revoked_count` |
| 80 | 8 | `zeroed_count` |
| 88 | 8 | trailer |

`live + revoked + zeroed` must equal `n_nodes`; on open the restored
counts must equal the stored ones.

### 2.2 `vectors.bin` (40 + n_slots * dim * 4 bytes)

| Offset | Size | Field |
|---|---|---|
| 0 | 24 | header |
| 24 | 4 | `dim` (must equal `meta.dim`) |
| 28 | 4 | `n_slots` (must equal `meta.n_nodes`) |
| 32 | `n_slots * dim * 4` | slot `i` at offset `32 + i * dim * 4` |
| end-8 | 8 | trailer |

Exact length: `40 + n_slots * dim * 4`. Slot `i` belongs to node `i`
(v1 rule: slots are never reused, so there are no free slots and no tail).

- LIVE slot: the vector.
- REVOKED slot (soft delete, baseline only): **the vector is still here.**
  This is the "ghost" that `fdb-audit` reports.
- ZEROED slot (release-mode delete): `dim * 4` zero bytes.

### 2.3 `nodes.bin` (40 + 24 * n_nodes bytes)

| Offset | Size | Field |
|---|---|---|
| 0 | 24 | header |
| 24 | 4 | `n_nodes` (must equal `meta.n_nodes`) |
| 28 | 4 | reserved, `0` |
| 32 + 24*i | 24 | node record `i` |
| end-8 | 8 | trailer |

Node record (24 bytes):

| Offset | Size | Field |
|---|---|---|
| 0 | 8 | `id` (the caller's record ID) |
| 8 | 8 | `insertion_seq` (strictly increasing from record to record) |
| 16 | 4 | `slot` (must equal `i`) |
| 20 | 1 | `state`: 0 = LIVE, 1 = REVOKED, 2 = ZEROED |
| 21 | 3 | reserved, `0` |

**Retained metadata (tombstones).** A ZEROED record keeps its node record:
its `id`, `insertion_seq` and state stay in `nodes.bin` so that the ID stays
reserved (inserting it again returns `FDB_ERR_DUP_ID`) and node `i` still
owns slot `i`. The ID is an opaque number chosen by the caller; it is
retained metadata, not vector bytes. The threat model (THREAT_MODEL.md 3)
lists it as something a release delete does **not** remove.

### 2.4 `edges.bin` (40 + 4 * n_nodes + 4 * total_edges bytes)

| Offset | Size | Field |
|---|---|---|
| 0 | 24 | header |
| 24 | 4 | `n_nodes` (must equal `meta.n_nodes`) |
| 28 | 4 | `total_edges` (sum of all `out_len`) |
| 32 | ... | for each node `i` in order: `u32 out_len`, then `out_len` x `u32 target` |
| end-8 | 8 | trailer |

Only outgoing lists are stored, in their in-memory order. Incoming lists
are rebuilt on open by `graph_add_edge`, which keeps I1 by construction.
Rules checked on open: `out_len <= M`, `target < n_nodes`, no self-loop, no
duplicate, no edge touching a ZEROED node (`graph_add_edge` refuses those).

### 2.5 `pending.bin` (64 bytes) - revocation intent

| Offset | Size | Field |
|---|---|---|
| 0 | 24 | header (`generation` = the generation being written) |
| 24 | 8 | `target_id` |
| 32 | 4 | `target_slot` |
| 36 | 4 | `mode`: 1 = REPAIR, 2 = REBUILD (values of `FdbDeleteMode`) |
| 40 | 8 | `base_generation` (generation on disk when the intent was written) |
| 48 | 8 | reserved, `0` |
| 56 | 8 | trailer |

Written (atomically) by `fdb_delete_in_folder` **before** anything is changed and
removed only after the new state has been written, checked and logged. While
it exists `fdb_open` refuses with `FDB_ERR_DIRTY_STATE` and `fdb_save`
refuses to overwrite the folder. Recovery: section 6.

It holds the target's opaque ID and slot number, never coordinates.

### 2.6 `events.bin` (32 + 92 * n_events + 8 bytes) - deletion log

| Offset | Size | Field |
|---|---|---|
| 0 | 24 | header (`generation` = generation of the last event) |
| 24 | 4 | `n_events` |
| 28 | 4 | reserved, `0` |
| 32 + 92*j | 92 | event `j` |
| end-8 | 8 | trailer |

Event (92 bytes; the leading length makes later versions extendable):

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | `event_len` = 88 |
| 4 | 8 | `sequence` (0, 1, 2, ... no gaps) |
| 12 | 8 | `generation` written by this event |
| 20 | 4 | `mode` (1 REPAIR, 2 REBUILD, 3 = recovery) |
| 24 | 4 | `outcome`: 0 = committed, 1 = committed with rebuild fallback |
| 28 | 8 | `live_before` |
| 36 | 8 | `live_after` |
| 44 | 8 | `zeroed_after` |
| 52 | 8 | `scrubbed_bytes` (bytes of the target slot that were wiped) |
| 60 | 8 | `vectors.bin`'s checksum field as written (FNV-1a 64 of its content) |
| 68 | 8 | `nodes.bin`'s checksum field as written (FNV-1a 64 of its content) |
| 76 | 8 | `edges.bin`'s checksum field as written (FNV-1a 64 of its content) |
| 84 | 8 | `meta.bin`'s checksum field as written (FNV-1a 64 of its content) |

No record ID, no vector and no hash of a vector is stored in an event (a
vector hash would let someone test a guessed vector). The digests are of
whole files after the delete; they bind the event to that generation but
are not cryptographic (see THREAT_MODEL.md 4).

## 3. Generations

Every successful `fdb_save` (and every committed release delete, which
saves) writes all four main files with `generation = previous + 1`, in the
order `vectors.bin`, `nodes.bin`, `edges.bin`, then `meta.bin` last.
`fdb_open` requires the four generations to be equal. A crash between two
renames therefore leaves a mixed folder that is **refused**
(`FDB_ERR_BAD_FORMAT`, message names the files), never silently loaded.

## 4. Who writes the files during a release delete (team guide, stop A5)

The engine handle does **not** remember a folder (`struct Fdb` is
unchanged from Part 1). So, as the Part 2 Team Guide asks, the folder steps
of a release delete happen around the in-memory coordinator, in the order
of ARCHITECTURE 4.4:

| Step | Done by |
|---|---|
| check the record exists and is not erased (nothing written otherwise) | `fdb_delete_in_folder` |
| 2. write `pending.bin` (atomic replace + folder sync) | `fdb_delete_in_folder` |
| 3. hide (LIVE -> REVOKED), repair or rebuild; 4. wipe the slot; 6. validate | `fdb_delete` -> `delete_release` (src/core/delete.c), in memory |
| 5. write a new generation of the four main files | `fdb_delete_in_folder` |
| 7. re-read and check what was written (`persist_verify`) | `fdb_delete_in_folder` |
| 8. append to `events.bin`, then remove `pending.bin` | `fdb_delete_in_folder` |

`fdb_delete_in_folder(db, dir, id, mode, &trace)` lives in
`src/storage/durable.c`; the `fdb delete DIR --id N --mode repair|rebuild`
command opens the folder and calls it, so the CLI, `fdb-bench` and the tests
run the same sequence. The independent check is a separate run of
`fdb-audit scan DIR`. A soft delete is `fdb_delete` + `fdb_save`.

Generations always come from the folder: the next one is meta.bin's
generation + 1 (1 for a new folder).

## 5. Why this layout differs from the guide's suggested one

The team guide's section 6 table (`FDBMETA1` magics, `8 + nodes x dim x 4`
bytes for vectors.bin, a DIRTY bit in meta.bin) is marked as a suggestion
("Can we change the file format? Yes ... write your final choice in
FORMAT.md"). This file is that final choice. The differences, and why:

- a common 24-byte header in every file (magic, version, flags, generation)
  plus an 8-byte checksum trailer, so a mix of files from two saves, or a
  flipped byte, is refused instead of loaded;
- record counts are repeated inside nodes.bin, vectors.bin and edges.bin
  and must agree with meta.bin, so the exact length of every file is still
  known in advance (any other length = `FDB_ERR_BAD_FORMAT`, as the guide
  requires);
- no DIRTY bit: the existence of `pending.bin` is the only "dirty" signal
  (one source of truth, and it names the record being deleted);
- `events.bin`, the deletion log.

## 6. Recovery after an interrupted release delete (`fdb recover DIR`)

If `pending.bin` exists, `fdb_open` returns `FDB_ERR_DIRTY_STATE`.
`fdb_recover` (src/storage/recovery.c) then:

1. reads `pending.bin` (refuses if it is corrupt: the folder stays blocked);
2. reads `meta.bin`, `nodes.bin` and `vectors.bin`, each checked on its own
   (checksums, lengths). Generations may differ, because the crash may have
   happened between renames, but `n_nodes` and `dim` must agree;
3. restores every node, **forcing the target to ZEROED** (its slot is
   restored as zeros whatever `vectors.bin` holds) and does not load
   `edges.bin` at all;
4. rebuilds the graph from LIVE records (canonical rebuild, B2);
5. writes a new generation (higher than any found), checks it, appends an
   event with `mode = 3`, and only then removes `pending.bin`.

If any step fails, `pending.bin` stays and the message says which file and
check failed. Recovery never reports success for a state it did not write
and re-check.

## 7. Worked size example

`dim = 2`, three records, the second soft-deleted, one edge each way
between records 0 and 2:

- `meta.bin`: 96 bytes.
- `vectors.bin`: 40 + 3 * 2 * 4 = 64 bytes; record 1's coordinates are still
  at offsets 40..47 (REVOKED: the ghost).
- `nodes.bin`: 40 + 3 * 24 = 112 bytes.
- `edges.bin`: 40 + 3 * 4 + 2 * 4 = 60 bytes.
