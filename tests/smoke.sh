#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
OUTPUT_FILE="$(mktemp)"
VISUAL_FILE="$ROOT_DIR/leakcheck-demo.html"
ATEEXIT_VISUAL_FILE="$(mktemp)"
trap 'rm -f "$OUTPUT_FILE" "$VISUAL_FILE" "$ATEEXIT_VISUAL_FILE"' EXIT

cd "$ROOT_DIR"

rm -f "$VISUAL_FILE"
./demo >"$OUTPUT_FILE" 2>&1

grep -q "LeakCheck Report" "$OUTPUT_FILE"
grep -q "Leak summary" "$OUTPUT_FILE"
grep -q "active allocations before exit: 1" "$OUTPUT_FILE"
grep -q "visual report written to leakcheck-demo.html" "$OUTPUT_FILE"
test -f "$VISUAL_FILE"
grep -q "Memory Lifetime Atlas" "$VISUAL_FILE"
grep -q "Module attribution" "$VISUAL_FILE"
grep -q "Leak ownership graph" "$VISUAL_FILE"

LEAKCHECK_AUTO_REPORT=0 LEAKCHECK_VISUAL_REPORT_PATH="$ATEEXIT_VISUAL_FILE" ./demo >"$OUTPUT_FILE" 2>&1
test -f "$ATEEXIT_VISUAL_FILE"
grep -q "Memory Lifetime Atlas" "$ATEEXIT_VISUAL_FILE"

LEAKCHECK_AUTO_REPORT=0 LEAKCHECK_DEMO_VISUAL_PATH=/dev/full ./demo >"$OUTPUT_FILE" 2>&1
grep -q "failed to write visual report: /dev/full" "$OUTPUT_FILE"
if grep -q "visual report written to /dev/full" "$OUTPUT_FILE"; then
    printf 'unexpected success message for /dev/full\n' >&2
    exit 1
fi

printf 'smoke test passed\n'
