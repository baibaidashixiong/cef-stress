#!/usr/bin/env bash
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CYCLES="${CYCLES:-6}"
CYCLE_DURATION="${CYCLE_DURATION:-${DURATION:-20}}"
STOP_ON_FAILURE="${STOP_ON_FAILURE:-0}"

if [[ ! $CYCLES =~ ^[1-9][0-9]*$ ]]; then
  echo "CYCLES must be a positive integer" >&2
  exit 2
fi

failed=0
for ((cycle = 1; cycle <= CYCLES; cycle += 1)); do
  printf 'stress cycle %d/%d start %s\n' "$cycle" "$CYCLES" "$(date '+%F %T')"
  DURATION="$CYCLE_DURATION" "$ROOT/scripts/run-stress.sh" "$@"
  status=$?
  printf 'stress cycle %d/%d status=%d end %s\n' \
    "$cycle" "$CYCLES" "$status" "$(date '+%F %T')"
  if ((status != 0)); then
    failed=$status
    if [[ $STOP_ON_FAILURE == 1 ]]; then
      break
    fi
  fi
done

exit "$failed"
