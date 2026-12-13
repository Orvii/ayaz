#!/bin/bash
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'for f in "$tmp"/*; do [ ! -f "$f" ] || unlink "$f"; done; rmdir "$tmp"' EXIT
src=src/graphics/chrome_trace_writer.cc
git show "fec3a6ed4034:$src" > "$tmp/original.cc"
for version in original current; do
  input="$src"
  if [ "$version" = original ]; then input="$tmp/original.cc"; fi
  g++ -std=c++20 -O2 -pthread -Iinclude "$input" nightcap-perf/tests/trace_bench.cc -o "$tmp/$version"
done
for round in {1..7}; do
  for version in original current; do
    "$tmp/$version" "$tmp/$version.json" >> "$tmp/$version.ms"
  done
done
python3 - "$tmp" <<'PY'
from pathlib import Path
import json, statistics, sys
d=Path(sys.argv[1])
for variant in ('original','current'):
    data=json.loads((d/(variant+'.json')).read_text())
    assert len(data)==150001 and data[0]['name']=='quote"\\\n'
    assert sum(e['name']=='frame interval (ms)' for e in data)==50000
    print(variant,statistics.median(map(float,(d/(variant+'.ms')).read_text().split())), 'ms')
PY
cargo run --quiet --release --offline --manifest-path nightcap-perf/Cargo.toml -- frames "$tmp/current.json" | grep '50000 aralık • 100.0 FPS'
