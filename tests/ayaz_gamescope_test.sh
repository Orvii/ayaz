#!/usr/bin/env bash
# Copyright 2026 Mocktail Project Authors
# SPDX-License-Identifier: Apache-2.0

set -euo pipefail

readonly ROOT="${1:-.}"
readonly WRAPPER="$ROOT/scripts/ayaz-gamescope.sh"
TEMP_DIR=$(mktemp -d)
readonly TEMP_DIR ORIGINAL_PATH="$PATH"
trap 'PATH="$ORIGINAL_PATH" rm -rf -- "$TEMP_DIR"' EXIT
mkdir "$TEMP_DIR/bin" "$TEMP_DIR/with spaces"

readonly BASH_BIN="$BASH"
AWK_BIN=$(type -P awk)
ln -s "$AWK_BIN" "$TEMP_DIR/bin/awk"
export PATH="$TEMP_DIR/bin"
export MOCK_CAPTURE="$TEMP_DIR/captured" MOCK_FLATPAK="$TEMP_DIR/flatpak-captured"
export MOCK_ENV="$TEMP_DIR/launch-env"
export WAYLAND_DISPLAY=wayland-test DISPLAY=
unset FLATPAK_ID AYAZ_TRANSIENT_WINDOW MOCKTAIL_WIN_WIDTH MOCKTAIL_WIN_HEIGHT
readonly MESSAGE="$TEMP_DIR/message"

# Use the original shell even with a deliberately restricted PATH.
printf '#!%s\n' "$BASH_BIN" > "$TEMP_DIR/bin/gamescope"
printf '%s\n' '
if [[ $1 == --help ]]; then
  case ${MOCK_HELP:-modern} in
    failed) exit 17 ;;
    legacy) printf "%s\n" "  -U enable FSR" "  -Y enable NIS"; exit ;;
  esac
  printf "%s\n" "  -w, --nested-width width" "  -h, --nested-height height" \
    "  -W, --output-width width" "  -H, --output-height height" \
    "  --expose-wayland xdg-shell" "  --force-windows-fullscreen fit"
  if [[ ${MOCK_HELP:-} != no-fullscreen ]]; then
    printf "%s\n" "  -f, --fullscreen window"
  fi
  if [[ ${MOCK_HELP:-} == fsr-only ]]; then
    printf "%s\n" "  -F, --filter options (linear, fsr)" "  Super + Y toggle NIS"
  else
    printf "%s\n" "  -F, --filter options (linear, fsr, nis)"
  fi
  exit
fi
printf "%s\0" "$@" > "$MOCK_CAPTURE"
printf "%s\0" "${AYAZ_TRANSIENT_WINDOW:-}" "${MOCKTAIL_WIN_WIDTH:-}" "${MOCKTAIL_WIN_HEIGHT:-}" > "$MOCK_ENV"
exit "${MOCK_GAMESCOPE_EXIT:-0}"
' >> "$TEMP_DIR/bin/gamescope"
printf '#!%s\n' "$BASH_BIN" > "$TEMP_DIR/bin/flatpak"
printf '%s\n' '
printf "%s\0" "$@" > "$MOCK_FLATPAK"
[[ $# == 2 && $1 == info && $2 == io.github.Orvii.Ayaz && ${MOCK_APP:-} != missing ]]
' >> "$TEMP_DIR/bin/flatpak"
printf '#!%s\nexit 99\n' "$BASH_BIN" > "$TEMP_DIR/with spaces/mocktail"

# Resolve setup tools independently of the restricted test PATH.
PATH="$ORIGINAL_PATH" chmod +x "$TEMP_DIR/bin/"{gamescope,flatpak} "$TEMP_DIR/with spaces/mocktail"

fail() { printf 'ayaz_gamescope_test: %s\n' "$*" >&2; exit 1; }
run() { "$BASH_BIN" "$WRAPPER" "$@"; }

expect_status() {
  local expected=$1 message=$2 actual=0
  shift 2
  run "$@" > "$MESSAGE" 2>&1 || actual=$?
  [[ $actual == "$expected" ]] || fail "expected status $expected, got $actual $(<"$MESSAGE")"
  [[ $(<"$MESSAGE") == *"$message"* ]] || fail "missing diagnostic '$message': $(<"$MESSAGE")"
}

expect_args() {
  local capture=$1
  shift
  local -a actual=()
  mapfile -d '' -t actual < "$capture"
  (( ${#actual[@]} == $# )) || fail "expected $# captured arguments, got ${#actual[@]}"
  local i=0
  for value; do
    [[ ${actual[i]} == "$value" ]] || fail "argument $i did not survive: ${actual[i]}"
    i=$((i + 1))
  done
}

readonly -a SCALE=(--render 1280x720 --output 1920x1080)
readonly -a FORWARDED=(--nested-width 1280 --nested-height 720 --output-width 1920 --output-height 1080)
readonly -a WAYLAND=(--expose-wayland --force-windows-fullscreen)
readonly NATIVE="$TEMP_DIR/with spaces/mocktail"

expect_status 0 'Usage:' --help
expect_status 2 'Choose --native or --flatpak' "${SCALE[@]}" --filter fsr
expect_status 2 'requires a value' --render --filter fsr
expect_status 2 'Duplicate --render' "${SCALE[@]}" --render 960x540
expect_status 2 'Choose exactly one target' "${SCALE[@]}" --filter fsr --flatpak --native
expect_status 2 'native executable after --' "${SCALE[@]}" --filter fsr --native
expect_status 2 'Unknown launcher option' "${SCALE[@]}" --filter fsr --flatpak --play
expect_status 2 'must be fsr or nis' "${SCALE[@]}" --filter linear --flatpak
for size in 0x720 0128x720 1920X1080 '1+1x1' '1x$(touch not-allowed)' 99999x720; do
  expect_status 2 'positive integers' --render "$size" --output 1920x1080 --filter fsr --flatpak
done
expect_status 2 'at most 8192' --render 1280x720 --output 8193x1080 --filter fsr --flatpak
expect_status 2 'larger than --render' --render 1280x720 --output 1280x1080 --filter fsr --flatpak
expect_status 2 'larger than --render' --render 1280x720 --output 1279x1080 --filter fsr --flatpak
[[ ! -e $MOCK_CAPTURE && ! -e $MOCK_FLATPAK ]] || fail 'invalid requests invoked a target'

FLATPAK_ID=io.example.Sandbox expect_status 1 'not from inside a Flatpak' "${SCALE[@]}" --filter fsr --flatpak
PATH="$TEMP_DIR/with spaces" expect_status 1 'Gamescope is not on the host PATH' "${SCALE[@]}" --filter fsr --flatpak
MOCK_HELP=failed expect_status 1 'could not report its capabilities' "${SCALE[@]}" --filter fsr --flatpak
MOCK_HELP=legacy expect_status 1 'does not advertise --nested-width' "${SCALE[@]}" --filter fsr --flatpak
MOCK_HELP=fsr-only expect_status 1 'does not advertise the nis filter' "${SCALE[@]}" --filter nis --flatpak
MOCK_HELP=no-fullscreen expect_status 1 'does not advertise --fullscreen' "${SCALE[@]}" --filter fsr --fullscreen --flatpak
expect_status 1 'not on the host PATH' "${SCALE[@]}" --filter fsr --native -- nonexistent-ayaz
expect_status 1 'not executable' "${SCALE[@]}" --filter fsr --native -- "$TEMP_DIR/not-executable"
WAYLAND_DISPLAY= DISPLAY= expect_status 1 'No desktop display' "${SCALE[@]}" --filter fsr --native -- "$NATIVE"

expect_status 0 'native target found (no launch)' "${SCALE[@]}" --filter fsr --check --native -- "$NATIVE"
[[ ! -e $MOCK_CAPTURE ]] || fail '--check launched Gamescope'
MOCK_APP=missing expect_status 1 'cannot resolve installed app' "${SCALE[@]}" --filter nis --flatpak
expect_args "$MOCK_FLATPAK" info io.github.Orvii.Ayaz
expect_status 0 'flatpak target found (no launch)' "${SCALE[@]}" --filter nis --check --flatpak
expect_args "$MOCK_FLATPAK" info io.github.Orvii.Ayaz
[[ ! -e $MOCK_CAPTURE ]] || fail '--check launched Gamescope'

run "${SCALE[@]}" --filter fsr --fullscreen --native -- "$NATIVE" '--play' '' 'two words' '"literal"; $(exit 100)'
expect_args "$MOCK_CAPTURE" "${FORWARDED[@]}" --filter fsr "${WAYLAND[@]}" --fullscreen -- \
  "$NATIVE" '--play' '' 'two words' '"literal"; $(exit 100)'
expect_args "$MOCK_ENV" 1 1280 720
PATH="$TEMP_DIR/bin:$TEMP_DIR/with spaces" MOCK_GAMESCOPE_EXIT=23 \
  expect_status 23 '' "${SCALE[@]}" --filter fsr --native -- mocktail 'extra arg'
expect_args "$MOCK_CAPTURE" "${FORWARDED[@]}" --filter fsr "${WAYLAND[@]}" -- "$NATIVE" 'extra arg'
run "${SCALE[@]}" --filter nis --flatpak -- --play '--runtime-option' 'another argument' ''
expect_args "$MOCK_CAPTURE" "${FORWARDED[@]}" --filter nis "${WAYLAND[@]}" -- \
  "$TEMP_DIR/bin/flatpak" run --env=AYAZ_TRANSIENT_WINDOW=1 --env=MOCKTAIL_WIN_WIDTH=1280 \
  --env=MOCKTAIL_WIN_HEIGHT=720 io.github.Orvii.Ayaz --play '--runtime-option' 'another argument' ''
expect_args "$MOCK_ENV" '' '' ''
expect_args "$MOCK_FLATPAK" info io.github.Orvii.Ayaz
printf '%s\n' 'ayaz_gamescope_test: passed'
