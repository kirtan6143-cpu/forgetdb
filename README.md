# ForgetDB

A small vector search engine in pure C17 where deleting a record is meant to
mean four checkable things: it never appears in results, no search reads its
vector, its bytes are zeroed in the engine's own files, and a separate
read-only program can confirm it.

**Status: Part 1 complete (foundation), package v6.** In-memory engine, safety layer,
soft-delete baseline and the verification package work and are tested.
Persistence, the audit scanner, release-mode deletion (repair and rebuild)
and the experiments are Part 2 and are still stubs. See
[`docs/HANDOFF.md`](docs/HANDOFF.md).

**Teammates start here:** [`docs/TEAM_SETUP.md`](docs/TEAM_SETUP.md) (set up WSL2 and run the check), then [`docs/PHASES.md`](docs/PHASES.md) (Part 2 in stops, with prompts for your AI assistant).

Latest changes: ChatGPT's v5 fixes ([`docs/PATCH_NOTES_V5.md`](docs/PATCH_NOTES_V5.md)), checked and re-run for v6 (STATUS block in [`docs/HANDOFF.md`](docs/HANDOFF.md)).

## Build and test (Linux, macOS, or WSL on Windows)

```sh
sudo apt update && sudo apt install -y build-essential   # Ubuntu / WSL, once
make verify-p1          # builds, then runs every Part 1 check, prints a PASS/FAIL table
build/rel/bin/fdb trace # 5-node walk-through of insert, search and soft delete
```

Other targets: `make all`, `make test` (every test under the sanitizers),
`make verify-a`, `make verify-b`, `make verify` (everything), `make clean`
(removes only `build/`).

## Layout

| Folder | What lives there |
|---|---|
| `include/fdb.h` | The frozen public API (the contract between the three of us) |
| `src/core/` | Vector store, heaps, hash map, graph, search, delete, stubs for repair and rebuild |
| `src/safety/` | `fdb_path` (the only code allowed to touch files) and `fdb_wipe` |
| `src/storage/` | Persistence (Part 2a; stub for now) |
| `src/cli/` | The `fdb` program |
| `tests/` | One test program per file, plus `support/` helpers |
| `scripts/` | Banned-call check, header freeze check, verify runner |
| `docs/` | `ARCHITECTURE.md` (single source of truth), `HANDOFF.md` |

## Scope and limits

- Single-layer proximity graph, **not HNSW**.
- Soft delete is the baseline: it hides a record but keeps its bytes, and
  searches still read them (the tests show this on purpose).
- Nothing here sanitises physical disks, backups or snapshots.
- Tests passing shows no failure was found in the tested runs; it does not
  prove the absence of bugs.
- Synthetic data only. Never put real personal data in this project.
