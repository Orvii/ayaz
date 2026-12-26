#!/usr/bin/env bash
# Copyright 2026 Mocktail Project Authors
# SPDX-License-Identifier: Apache-2.0

set -euo pipefail

readonly APP_ID=io.github.Orvii.Ayaz
readonly MAX_DIMENSION=8192

usage() {
  printf '%s\n' \
    'Usage:' \
    '  ayaz-gamescope.sh --render WIDTHxHEIGHT --output WIDTHxHEIGHT --filter fsr|nis' \
    '    [--fullscreen] [--check] --native -- COMMAND [ARG ...]' \
    '  ayaz-gamescope.sh --render WIDTHxHEIGHT --output WIDTHxHEIGHT --filter fsr|nis' \
    '    [--fullscreen] [--check] --flatpak [-- ARG ...]' \
    '' \
    'Run from the Linux host. --check checks CLI support and the target without launching.'
}

fail() {
  printf 'ayaz-gamescope: %s\n' "$2" >&2
  exit "$1"
}

parse_resolution() {
  if [[ ! $1 =~ ^([123456789][0123456789]{0,3})x([123456789][0123456789]{0,3})$ ]]; then
    fail 2 "$2 must be WIDTHxHEIGHT with positive integers up to $MAX_DIMENSION (no leading zeroes)."
  fi
  width=${BASH_REMATCH[1]}
  height=${BASH_REMATCH[2]}
  if (( width > MAX_DIMENSION || height > MAX_DIMENSION )); then
    fail 2 "$2 dimensions must be at most $MAX_DIMENSION."
  fi
}

check_gamescope() {
  local help
  if ! help=$(LC_ALL=C "$gamescope" --help 2>&1); then
    fail 1 'Gamescope could not report its capabilities; run gamescope --help on the host to diagnose it.'
  fi

  local -a required=(--nested-width --nested-height --output-width --output-height
                    --filter --expose-wayland --force-windows-fullscreen)
  if [[ $fullscreen == yes ]]; then required+=(--fullscreen); fi

  local flag
  for flag in "${required[@]}"; do
    if [[ ! $help =~ (^|[[:space:],])$flag([[:space:],=]|$) ]]; then
      fail 1 "Installed Gamescope does not advertise $flag. Launch Ayaz normally or use a compatible host build."
    fi
  done
  # Match the filter list or the indented filter descriptions, not hotkeys.
  if ! LC_ALL=C awk -v filter="$filter" '
    /(^|[[:space:],])--filter([[:space:],=]|$)/ {
      list = $0
      sub(/^.*--filter/, "", list)
      count = split(list, words, /[^[:alnum:]_-]+/)
      for (i = 1; i <= count; i++) if (words[i] == filter) found = 1
    }
    $1 == filter && $2 == "=>" { found = 1 }
    END { exit !found }
  ' <<< "$help"; then
    fail 1 "Installed Gamescope does not advertise the $filter filter. Launch Ayaz normally or use a compatible host build."
  fi
}

render= output= filter= target= fullscreen= check=
if [[ $# == 1 && ( $1 == --help || $1 == -h ) ]]; then
  usage
  exit 0
fi
while (( $# )); do
  case $1 in
    --render|--output|--filter)
      (( $# >= 2 )) && [[ -n $2 && $2 != -* ]] || fail 2 "$1 requires a value."
      case $1 in
        --render) [[ -z $render ]] || fail 2 'Duplicate --render.'; render=$2 ;;
        --output) [[ -z $output ]] || fail 2 'Duplicate --output.'; output=$2 ;;
        --filter) [[ -z $filter ]] || fail 2 'Duplicate --filter.'; filter=$2 ;;
      esac
      shift 2 ;;
    --native|--flatpak)
      [[ -z $target ]] || fail 2 'Choose exactly one target: --native or --flatpak.'
      target=$1
      shift ;;
    --fullscreen) fullscreen=yes; shift ;;
    --check) check=yes; shift ;;
    --) shift; break ;;
    *) fail 2 'Unknown launcher option; see --help. Put child arguments after --.' ;;
  esac
done

[[ -n $target ]] || fail 2 'Choose --native or --flatpak; see --help.'
[[ $filter == fsr || $filter == nis ]] || fail 2 '--filter must be fsr or nis.'
parse_resolution "$render" --render
render_width=$width render_height=$height
parse_resolution "$output" --output
output_width=$width output_height=$height
(( render_width < output_width && render_height < output_height )) ||
  fail 2 '--output must be larger than --render on both axes.'

if [[ $target == --native ]]; then
  (( $# )) && [[ -n $1 && $1 != -* ]] || fail 2 'Specify a native executable after --.'
fi
if [[ -n ${FLATPAK_ID:-} || -e /.flatpak-info ]]; then
  fail 1 'Run this helper from the Linux host, not from inside a Flatpak sandbox.'
fi

gamescope=$(type -P gamescope) || fail 1 'Gamescope is not on the host PATH. Launch Ayaz normally or install a compatible host build separately.'
check_gamescope

if [[ $target == --native ]]; then
  if [[ $1 == */* ]]; then
    [[ -f $1 && -x $1 ]] || fail 1 'The requested native executable is not executable.'
    executable=$1
  else
    executable=$(type -P "$1") || fail 1 'The requested native executable is not on the host PATH.'
  fi
  shift
  child=("$executable" "$@")
else
  flatpak=$(type -P flatpak) || fail 1 'Flatpak is not on the host PATH. Use --native for a host executable.'
  "$flatpak" info "$APP_ID" >/dev/null 2>&1 || fail 1 "Flatpak cannot resolve installed app $APP_ID. Check flatpak info on the host."
  child=("$flatpak" run --env=AYAZ_TRANSIENT_WINDOW=1
         "--env=MOCKTAIL_WIN_WIDTH=$render_width" "--env=MOCKTAIL_WIN_HEIGHT=$render_height"
         "$APP_ID" "$@")
fi

if [[ $check == yes ]]; then
  printf 'Gamescope advertises %s and the required options; %s target found (no launch).\n' "$filter" "${target#--}"
  exit 0
fi

[[ -n ${WAYLAND_DISPLAY:-} || -n ${DISPLAY:-} ]] ||
  fail 1 'No desktop display was detected. Run from a Wayland or X11 desktop session.'

# A Wayland window's initial size is client-controlled. Request the nested
# mode on both sides, without replacing the regular desktop window state.
if [[ $target == --native ]]; then
  export AYAZ_TRANSIENT_WINDOW=1 MOCKTAIL_WIN_WIDTH="$render_width" MOCKTAIL_WIN_HEIGHT="$render_height"
fi
args=(--nested-width "$render_width" --nested-height "$render_height"
      --output-width "$output_width" --output-height "$output_height"
      --filter "$filter" --expose-wayland --force-windows-fullscreen)
if [[ $fullscreen == yes ]]; then args+=(--fullscreen); fi
exec "$gamescope" "${args[@]}" -- "${child[@]}"
