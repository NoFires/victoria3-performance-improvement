#!/bin/sh
# Builds dist-mac/libv3perf.dylib and runs the offline tests in parallel.
set -eu
cd "$(dirname "$0")/.."
out=dist-mac; tmp=.local/build-mac
mkdir -p "$out" "$tmp"
flags="-arch arm64 -mmacosx-version-min=13.4 -std=c++20 -O2 -Wall -Wextra -fvisibility=hidden"
pids= objects=
for src in mac/src/*.cpp; do
  object="$tmp/$(basename "$src" .cpp).o"; objects="$objects $object"
  c++ $flags -c "$src" -o "$object" & pids="$pids $!"
done
for test in mac/tests/*_test.cpp; do
  [ -e "$test" ] || continue
  name=$(basename "$test" .cpp)
  { c++ $flags -UNDEBUG "$test" -o "$tmp/$name" && "$tmp/$name"; } & pids="$pids $!"
done
for pid in $pids; do wait "$pid"; done
c++ $flags -dynamiclib $objects -framework ApplicationServices -o "$out/libv3perf.dylib"
echo "built $out/libv3perf.dylib"
