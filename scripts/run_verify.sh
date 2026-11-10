#!/usr/bin/env bash
# run_verify.sh - run every check, print a PASS/FAIL table, exit nonzero on
# any failure (K). Usage: bash scripts/run_verify.sh p1|a|b|all|tests
#
#   p1    Part 1 checks V1 to V10 (Kirtan)
#   a     Friend A's checks (V2 for A's tests, V11, V12)
#   b     Friend B's checks (V2 for B's tests, V13)
#   all   p1 + a + b
#   tests every test program that exists, under the sanitizers
#
# The full log goes to build/verify/<mode>.log; the table is also written
# to build/verify/<mode>_table.txt.
set -u
cd "$(dirname "$0")/.." || exit 2
MODE="${1:-p1}"
case "$MODE" in p1|a|b|all|tests) ;; *) echo "usage: $0 p1|a|b|all|tests"; exit 2 ;; esac

mkdir -p build/verify build/tmp
LOG="build/verify/${MODE}.log"
TABLE="build/verify/${MODE}_table.txt"
: > "$LOG"
: > "$TABLE"
FAILS=0
BUILD_OK=0

# LeakSanitizer does not work on WSL1 (its kernel reports "Microsoft" with a
# capital M; WSL2 says "microsoft-standard"). There, leak checks are turned
# off and the table says so; every other sanitizer check still runs.
LEAKS=1
if grep -q "Microsoft" /proc/version 2>/dev/null; then LEAKS=0; fi
export ASAN_OPTIONS="detect_leaks=${LEAKS}:abort_on_error=0:halt_on_error=1"
export UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1"

row() { # row CHECK RESULT DETAIL
  printf "%-6s %-26s %-5s %s\n" "$1" "$2" "$3" "$4" | tee -a "$TABLE"
  [ "$3" = "FAIL" ] && FAILS=$((FAILS + 1))
  return 0
}

run_logged() { # run_logged NAME CMD... ; returns the command's exit code
  local name="$1"; shift
  echo "===== $name: $* =====" >> "$LOG"
  if command -v timeout >/dev/null 2>&1; then
    timeout 240 "$@" >> "$LOG" 2>&1   # a hung test fails after 4 minutes
  else
    "$@" >> "$LOG" 2>&1
  fi
}

run_test() { # run_test CHECK-ID TEST-NAME [required=1]
  local id="$1" t="$2" required="${3:-1}"
  local bin="build/san/tests/$t"
  if [ ! -f "tests/$t.c" ]; then
    if [ "$required" = 1 ]; then row "$id" "$t" FAIL "tests/$t.c not written yet"
    else row "$id" "$t" SKIP "optional, not written"; fi
    return
  fi
  if [ "$BUILD_OK" != 1 ]; then row "$id" "$t" FAIL "not run: the build failed (V1)"; return; fi
  if [ ! -x "$bin" ]; then row "$id" "$t" FAIL "did not build (see $LOG)"; return; fi
  if run_logged "$t" "$bin"; then
    row "$id" "$t" PASS "$(grep -E "^$t:" "$LOG" | tail -1 | sed "s/^$t: //")"
  else
    row "$id" "$t" FAIL "see $LOG"
  fi
}

header() {
  echo "" | tee -a "$TABLE"
  echo "== $1 ==" | tee -a "$TABLE"
  printf "%-6s %-26s %-5s %s\n" "Check" "Item" "Result" "Detail" | tee -a "$TABLE"
}

# ---------------- V1: build (always first) ----------------
header "Build ($MODE)"
if run_logged build make --no-print-directory all; then
  BUILD_OK=1
  row V1 "make all (-Werror)" PASS "$(${CC:-cc} --version 2>/dev/null | head -1)"
else
  BUILD_OK=0   # never run test programs left over from an earlier build
  row V1 "make all (-Werror)" FAIL "build failed, see $LOG"
fi
# Some machines (WSL1, and sandboxes that block /proc or ptrace) cannot run
# LeakSanitizer at all; then EVERY test would fail for a reason that has
# nothing to do with the code. Probe once with the smallest test: if the
# leak checker itself reports a fatal error, switch only leak detection off
# and say so in the table. Real leaks still fail when the checker works.
if [ "$LEAKS" = 1 ] && [ "$BUILD_OK" = 1 ] && [ -x build/san/tests/test_heap ]; then
  # Apply the same timeout as normal test runs; the probe must not hang verification.
  if command -v timeout >/dev/null 2>&1; then
    probe=$(timeout 240 build/san/tests/test_heap 2>&1)
  else
    probe=$(build/san/tests/test_heap 2>&1)
  fi
  if printf '%s\n' "$probe" | grep -qE 'LeakSanitizer has encountered a fatal error|LeakSanitizer does not work under ptrace'; then
    LEAKS=0
    export ASAN_OPTIONS="detect_leaks=0:abort_on_error=0:halt_on_error=1"
    row NOTE "leak detection" SKIP "LeakSanitizer cannot run on this machine (sandbox or WSL1); other checks still run"
  fi
fi
if [ "$LEAKS" = 0 ] && ! grep -q "leak detection" "$TABLE"; then
  row NOTE "leak detection" SKIP "WSL1 detected: LeakSanitizer cannot run here (use WSL2 for full checks)"
fi

# Suite canary (G5): files placed beside the test database folders before the
# tests run must be byte-identical afterwards.
CANARY_A="build/tmp/CANARY_suite.txt"
CANARY_B="build/CANARY_suite.txt"
canary_put() {
  printf 'ForgetDB suite canary %s. Nothing may change this file.\n' "$(date +%s)" > "$CANARY_A"
  cp "$CANARY_A" "$CANARY_B"
  CANARY_SUM="$(cksum < "$CANARY_A")"
}
canary_check() {
  if [ -f "$CANARY_A" ] && [ -f "$CANARY_B" ] && [ "$(cksum < "$CANARY_A")" = "$CANARY_SUM" ] \
     && [ "$(cksum < "$CANARY_B")" = "$CANARY_SUM" ]; then
    row V5 "suite canary files" PASS "unchanged after all tests"
  else
    row V5 "suite canary files" FAIL "a canary file changed or vanished"
  fi
}

p1_checks() {
  header "Part 1 (Kirtan)"
  if run_logged check_banned bash scripts/check_banned.sh; then
    row V3 "check_banned.sh" PASS "$(grep '^check_banned' "$LOG" | tail -1 | sed 's/check_banned: //')"
  else
    row V3 "check_banned.sh" FAIL "$(grep 'BANNED' "$LOG" | head -1)"
  fi
  if run_logged header bash scripts/check_header_frozen.sh; then
    row V4 "check_header_frozen.sh" PASS "fdb.h matches scripts/header.sha256"
  else
    row V4 "check_header_frozen.sh" FAIL "fdb.h changed; see $LOG"
  fi
  canary_put
  run_test V2 test_heap
  run_test V2 test_hashmap
  run_test V2 test_vector_store
  run_test V2 test_graph_invariants
  run_test V2 test_path_guard
  run_test V5 test_canary
  run_test V6 test_ops_fuzz
  run_test V7 test_search_recall
  recall_check
  run_test V8 test_determinism
  run_test V9 test_soft_delete
  run_test V10 test_stubs
  if [ "$BUILD_OK" = 1 ] && [ -x build/rel/bin/fdb ] && run_logged selftest build/rel/bin/fdb selftest; then
    row V2 "fdb selftest (release)" PASS "$(grep '^selftest: [0-9]' "$LOG" | tail -1 | sed 's/selftest: //')"
  else
    row V2 "fdb selftest (release)" FAIL "see $LOG"
  fi
  canary_check
}

# V7: recall must be >= 0.90 and not more than 0.02 below the recorded value.
recall_check() {
  local got rec
  got=$(grep -E '^RECALL@10 ' "$LOG" | tail -1 | awk '{print $2}')
  rec=$(grep -vE '^\s*#' scripts/recall_recorded.txt 2>/dev/null | head -1 | awk '{print $1}')
  if [ -z "$got" ]; then row V7 "recall vs recorded" FAIL "no RECALL@10 line printed"; return; fi
  if [ -z "$rec" ]; then row V7 "recall vs recorded" FAIL "scripts/recall_recorded.txt missing"; return; fi
  # both must be plain numbers between 0 and 1 (awk would compare words as text)
  if ! printf '%s\n' "$got" | grep -qE '^(0(\.[0-9]+)?|1(\.0+)?)$'; then
    row V7 "recall vs recorded" FAIL "measured value is not a number in [0,1]: $got"; return
  fi
  if ! printf '%s\n' "$rec" | grep -qE '^(0(\.[0-9]+)?|1(\.0+)?)$'; then
    row V7 "recall vs recorded" FAIL "recorded value is not a number in [0,1]: $rec"; return
  fi
  if awk -v g="$got" -v r="$rec" 'BEGIN { exit !(g >= 0.90 && g >= r - 0.02) }'; then
    row V7 "recall vs recorded" PASS "measured $got, recorded $rec, target >= 0.90"
  else
    row V7 "recall vs recorded" FAIL "measured $got, recorded $rec (needs >= 0.90 and >= recorded-0.02)"
  fi
}

a_checks() {
  header "Part 2a (Friend A)"
  run_test V11 test_persist
  run_test V12 test_audit_faults
  run_test V2 test_receipts 0
}

b_checks() {
  header "Part 2b (Friend B)"
  run_test V13 test_rebuild
  run_test V13 test_repair
  run_test V2 test_counterfactual
}

all_tests() {
  header "All test programs (sanitizers)"
  canary_put
  local f t
  for f in tests/test_*.c; do
    t=$(basename "$f" .c)
    run_test V2 "$t"
  done
  canary_check
}

case "$MODE" in
  p1) p1_checks ;;
  a) a_checks ;;
  b) b_checks ;;
  all) p1_checks; a_checks; b_checks ;;
  tests) all_tests ;;
esac

echo "" | tee -a "$TABLE"
if [ "$FAILS" -eq 0 ]; then
  echo "RESULT: PASS (verify $MODE). Log: $LOG" | tee -a "$TABLE"
  exit 0
fi
echo "RESULT: FAIL ($FAILS failing rows, verify $MODE). Log: $LOG" | tee -a "$TABLE"
exit 1
