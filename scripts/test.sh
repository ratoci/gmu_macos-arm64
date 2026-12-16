#!/bin/sh
# Run each external's stub test (no Max needed) under AddressSanitizer/UBSan.
# Needs a configured build (scripts/build.sh) for the max-sdk-base headers.
set -e
cd "$(dirname "$0")/.."
B="$PWD/build/_deps/max-sdk-base-src/c74support"
[ -d "$B" ] || { echo "run scripts/build.sh first"; exit 1; }
for t in tests/*/; do
  name=$(basename "$t")
  echo "== $name"
  (cd "$t" && clang -g -w -O1 -fsanitize=address,undefined \
     -I"$B" -I"$B/max-includes" -I"$B/msp-includes" \
     test.c stubs.c -lm -o sgtest && ./sgtest | tail -1 && rm -f sgtest)
done
