#!/bin/bash
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'for f in "$tmp"/*; do [ ! -f "$f" ] || unlink "$f"; done; rmdir "$tmp"' EXIT
g++ -std=c++17 -pthread -Iinclude src/graphics/chrome_trace_writer.cc nightcap-perf/tests/trace_mode.cc -o "$tmp/mode"
unset MOCKTAIL_PROFILE_TRACE MOCKTAIL_FRAMES_ONLY
"$tmp/mode" off
MOCKTAIL_PROFILE_TRACE="$tmp/full" "$tmp/mode" full
MOCKTAIL_PROFILE_TRACE="$tmp/frames" MOCKTAIL_FRAMES_ONLY=1 "$tmp/mode" frames
python3 - "$tmp" <<'PY'
from pathlib import Path
import json,sys
d=Path(sys.argv[1])
frames=json.loads((d/'frames').read_text())
full=json.loads((d/'full').read_text())
assert len(frames)==100 and all(row['name']=='frame interval (ms)' for row in frames)
assert len(full)==101 and full[0]['name']=='render'
PY
cargo run --quiet --release --offline --manifest-path nightcap-perf/Cargo.toml -- frames "$tmp/frames" | grep '100 aralık • 100.0 FPS'
