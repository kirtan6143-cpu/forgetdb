# ForgetDB Part 1 v5 — fixes and verification

7 November 2026. Based on the supplied v4 ZIP. This is a corrected Part 1
handoff, not an implementation of Part 2. The frozen public header, search
parameters, core graph code and Part 2 stub signatures are unchanged.

## Changes and their specification basis

1. **Confined test-helper writes.** ARCHITECTURE section 9, R3: the helper
   exception "may create and remove temp folders under build/tmp/ with the
   fixed prefix fdbt_". `tu_try_write_file` now opens every parent component
   without following symlinks, then checks the file is regular and has one
   hard link before truncating it. Its checked wrapper remains `tu_write_file`.
   Missing files use exclusive creation. Read/write failures close descriptors.
2. **Related mutation helpers.** The same R3 boundary now applies to directory
   and link creation. Tags/names and formatted path lengths are checked.
   Cleanup uses descriptor-relative operations, checks directory-read errors,
   never traverses links, and remains limited to one level of child folders.
   A trusted project working directory is required; concurrent relocation of
   open directories remains outside the documented threat model.
3. **Regression tests that actually exercise the bug.** ARCHITECTURE section 11:
   "Write the failing test first, then the fix." The defects were reproduced
   in the v4 review before this patch. The cleanup fixture now creates the
   actual child behind the symlink. The write tests attempt overwrite and
   creation through an ancestor symlink and overwrite through a hard link;
   they check the victim bytes and successful ordinary writes as controls.
4. **Bounded verifier probe.** ARCHITECTURE section 10: verification "returns
   nonzero if any check fails". The LeakSanitizer capability probe now uses
   the same 240-second timeout as the test runner when `timeout` is installed.
   A normal test failure is still tested and reported by the suite. On hosts
   without the timeout utility, the existing unbounded fallback still applies.
5. **Accurate handoff evidence.** ARCHITECTURE section 11: "Never claim an
   unmeasured result." The status block and current result table describe
   this run; old multi-compiler and Valgrind claims are labeled historical.

## Executed validation

- GCC 13.3.0, Ubuntu 24.04.3 LTS x86_64, Linux 6.18.57.
- `make verify-p1`: PASS; all 11 test programs passed with ASan and UBSan.
- Leak detection: explicitly SKIP because this runtime cannot run LeakSanitizer.
- Recall@10: 0.9945, zero fallback queries on the fixed recall fixture.
- `test_path_guard`: 184 checks, zero failures.
- Frozen header and banned-call checks: PASS.
- GCC `-fanalyzer` syntax/static check of the expanded path test: no diagnostics.
- Mutation check 1: restoring the old cleanup predicate makes the new test fail.
- Mutation check 2: restoring unsafe file writes makes the new test fail.
  The two disposable mutants lived under build/ and are not shipped.
- A clean extraction of the deliverable is rebuilt and verified before delivery.

Evidence: `results/p1_verify.txt`, `results/p1_verify_v5_full.log`, and
`results/v5_mutation_checks.txt`. The supplied old table is retained as
`results/p1_verify_v4.txt`. The local Git tag for this patch is `part1-v5`;
`part1-complete` is retained as a historical tag, not moved.

## What to do next

Unzip, enter `forgetdb`, run `make verify-p1`, then follow your Part 2 task card
in HANDOFF.md. Save/open, audit, release deletion, repair and rebuild remain
Part 2 work. `make verify-a` and `make verify-b` therefore still fail for missing
Part 2 tests, as intended. A passing finite test suite is not a proof of no bugs.
