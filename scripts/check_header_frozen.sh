#!/usr/bin/env bash
# check_header_frozen.sh - include/fdb.h must match the recorded hash (K).
# To change the header: all three agree, edit it, then run
#   bash scripts/check_header_frozen.sh --record
# and commit fdb.h and scripts/header.sha256 together.
set -u
cd "$(dirname "$0")/.." || exit 2

hash_of() {
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$1" | cut -d' ' -f1
  else
    shasum -a 256 "$1" | cut -d' ' -f1
  fi
}

now=$(hash_of include/fdb.h)
if [ "${1:-}" = "--record" ]; then
  echo "$now  include/fdb.h" > scripts/header.sha256
  echo "recorded $now"
  exit 0
fi
want=$(cut -d' ' -f1 scripts/header.sha256 2>/dev/null)
if [ "$now" = "$want" ]; then
  echo "check_header_frozen: PASS ($now)"
  exit 0
fi
echo "check_header_frozen: FAIL include/fdb.h changed"
echo "  recorded: ${want:-<missing>}"
echo "  current:  $now"
echo "  If all three agreed to the change, run: bash scripts/check_header_frozen.sh --record"
exit 1
