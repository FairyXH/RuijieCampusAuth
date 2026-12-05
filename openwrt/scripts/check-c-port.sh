#!/bin/sh
set -eu

# Regenerate the golden corpus from the frozen Go reference and assert the C
# implementation reproduces every byte.
#
#   sh scripts/check-c-port.sh
#
# Requires Go (for the reference) and a host C compiler. The corpus is
# committed, so ./ruijie-auth-c/build/vectorcheck vectors.txt works without Go.

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
OUT=${OUT_DIR:-"$ROOT/build"}
GEN="$OUT/vectorgen"
VECTORS="$ROOT/ruijie-auth-c/vectors.txt"

mkdir -p "$OUT"

echo "== reference: building vectorgen"
( cd "$ROOT/ruijie-auth" && go build -trimpath -o "$GEN" ./cmd/vectorgen )
"$GEN" >"$VECTORS"
echo "== corpus: $(wc -l <"$VECTORS") records"

echo "== c port: build + differential"
( cd "$ROOT/ruijie-auth-c" && make clean >/dev/null 2>&1 && make )
"$ROOT/ruijie-auth-c/build/vectorcheck" "$VECTORS"

echo "== c port: size"
ls -l "$ROOT/ruijie-auth-c/build/vectorcheck" | awk '{print $5" bytes (unstripped)"}'
