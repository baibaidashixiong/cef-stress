#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WINE="${WINE:-$HOME/tools/wine/wine-10.14-amd64-wow64/bin/wine}"
DEMO_EXE="${DEMO_EXE:-$ROOT/dist/cef-renderer-stress.exe}"
MODE="${MODE:-per-context-loop}"
RSS_MB="${RSS_MB:-640}"
OBJECTS="${OBJECTS:-1000}"
CONTEXTS="${CONTEXTS:-3}"
PAD="${PAD:-0}"
DURATION="${DURATION:-75}"
NAVIGATION_MS="${NAVIGATION_MS:-30000}"
JS_FLAGS="${JS_FLAGS:---expose-gc --minor-mc --stress-compaction-random --concurrent-minor-mc-marking --concurrent-minor-mc-sweeping}"

if [[ ! -x "$WINE" ]]; then
  echo "Wine not found: $WINE" >&2
  exit 1
fi
if [[ ! -f "$DEMO_EXE" ]]; then
  echo "Demo executable not found: $DEMO_EXE" >&2
  exit 1
fi

exec env \
  CEF_CODE_PAGE_CHURN="${CEF_CODE_PAGE_CHURN:-1}" \
  CEF_CODE_PAGE_CHURN_DELAY_MS="${CEF_CODE_PAGE_CHURN_DELAY_MS:-15000}" \
  CEF_CODE_PAGE_CHURN_INTERVAL_MS="${CEF_CODE_PAGE_CHURN_INTERVAL_MS:-1}" \
  "$WINE" "$DEMO_EXE" \
    --mode="$MODE" \
    --rss-mb="$RSS_MB" \
    --objects="$OBJECTS" \
    --contexts="$CONTEXTS" \
    --pad="$PAD" \
    --duration="$DURATION" \
    --navigation-ms="$NAVIGATION_MS" \
    --js-flags="$JS_FLAGS" \
    "$@"
