#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
OUTPUT_FILE="$(mktemp)"
trap 'rm -f "$OUTPUT_FILE"' EXIT

cd "$ROOT_DIR"

./demo >"$OUTPUT_FILE" 2>&1

grep -q "LeakCheck Report" "$OUTPUT_FILE"
grep -q "Leak summary" "$OUTPUT_FILE"
grep -q "active allocations before exit: 1" "$OUTPUT_FILE"

printf 'smoke test passed\n'
