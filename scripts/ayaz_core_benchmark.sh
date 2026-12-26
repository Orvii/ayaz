#!/usr/bin/env bash
# Compare host-only texture and JNI work without launching the Roblox payload.
set -euo pipefail
repo=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
base=${1:-5ca081c}
out=${2:-"$repo/build-perf/core-comparison"}
mkdir -p "$out"
out=$(realpath "$out")
git -C "$repo" cat-file -e "$base^{commit}"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
git -C "$repo" archive "$base" src/jnivm include third_party/jni \
  src/graphics | tar -x -C "$work"
cxx=${CXX:-g++}
common=(-std=c++17 -O3 -DNDEBUG -pthread)
for name in before after; do
  tree="$repo"
  if [[ "$name" == before ]]; then tree="$work"; fi
  "$cxx" "${common[@]}" -I"$tree/include" \
    "$tree/src/graphics/etc2_decoder.cc" \
    "$repo/nightcap-perf/tests/decoder_bench.cc" -o "$out/decoder-$name"
  "$cxx" "${common[@]}" -I"$tree/include" \
    "$tree/src/graphics/etc2_decoder.cc" \
    "$repo/tests/perf/etc2_differential.cc" -o "$out/diff-$name"
  "$cxx" "${common[@]}" -I"$tree/include" \
    "$tree/src/graphics/etc2_decoder.cc" \
    "$repo/tests/perf/etc2_format_benchmark.cc" -o "$out/format-$name"
  "$cxx" "${common[@]}" -fno-exceptions -I"$tree/include" \
    -I"$tree/third_party/jni/include" \
    "$tree/src/jnivm/jnivm.cc" "$tree/src/jnivm/jni_references.cc" \
    "$tree/src/jnivm/jni_fields.cc" "$tree/src/jnivm/jni_strings.cc" \
    "$tree/src/jnivm/jni_method_names.cc" \
    "$repo/tests/perf/jnivm_session_benchmark.cc" -o "$out/jni-$name"
done
"$out/diff-before" | sha256sum > "$out/hash-before"
"$out/diff-after" | sha256sum > "$out/hash-after"
AYAZ_ETC2_BASELINE_RGB=1 AYAZ_ETC2_SCALAR_ALPHA=1 "$out/diff-after" | sha256sum > "$out/hash-fallback"
cmp "$out/hash-before" "$out/hash-after"
cmp "$out/hash-before" "$out/hash-fallback"
for i in 0 1 2 3 4; do
  order=(before after)
  if ((i % 2)); then order=(after before); fi
  for name in "${order[@]}"; do
    "$out/decoder-$name" > "$out/decoder-$name-$i.csv"
    "$out/format-$name" > "$out/format-$name-$i.csv"
    if ((i < 3)); then
      "$out/jni-$name" --profile ingame --frames 20000 --repeat 5 \
        --json "$out/jni-$name-$i.json" > "$out/jni-$name-$i.txt"
    fi
  done
done
printf 'Byte-exact differential check passed. Results: %s\n' "$out"
