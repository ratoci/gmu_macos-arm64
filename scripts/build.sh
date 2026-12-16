#!/bin/sh
# Configure and build all externals in source/ as universal Release binaries.
# Output: externals/<name>.mxo
set -e
cd "$(dirname "$0")/.."
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
for m in externals/*.mxo; do
  n=$(basename "$m" .mxo)
  lipo -info "$m/Contents/MacOS/$n"
  codesign --verify --strict "$m" && echo "$m: signature OK"
done
