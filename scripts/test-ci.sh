#!/usr/bin/env bash
# Run the same test entry point locally and in GitHub Actions.
set -Eeuo pipefail

usage() {
  cat <<'EOF'
Usage: scripts/test-ci.sh [options]
  --suite contracts|native|hardware   Default: native (all CTest tests)
  --backend docker|host              Default: docker; hardware requires host
  --profile low|ci                   Low: build 2/test 1; ci: build 4/test 4
  --thin-lto                         Clang/LLD Ninja Release (native only)
  --build-only                       Configure and build native targets, without CTest
  --vr ON|OFF                        Default: OFF
  --jobs N                           Override build parallelism
  --test-jobs N                      Override CTest parallelism
  --timeout N                        Per-test timeout in seconds (default: 120)
  --filter REGEX                     Diagnostic CTest subset (not a full run)
  --image IMAGE                      Use an existing CI image (Docker only)
  --help
EOF
}
die() { printf 'Ayaz CI: %s\n' "$*" >&2; exit 2; }
need_value() { [[ $# -ge 2 && -n $2 && $2 != --* ]] || die "missing value for $1"; }

suite=native backend=docker profile=low vr=OFF jobs= test_jobs= test_timeout=120 filter= image= thin_lto=OFF build_only=OFF
while (($#)); do
  case "$1" in
    --help|-h) usage; exit 0 ;;
    --suite) need_value "$@"; suite=$2; shift 2 ;;
    --backend) need_value "$@"; backend=$2; shift 2 ;;
    --profile) need_value "$@"; profile=$2; shift 2 ;;
    --thin-lto) thin_lto=ON; shift ;;
    --build-only) build_only=ON; shift ;;
    --vr) need_value "$@"; vr=$2; shift 2 ;;
    --jobs) need_value "$@"; jobs=$2; shift 2 ;;
    --test-jobs) need_value "$@"; test_jobs=$2; shift 2 ;;
    --timeout) need_value "$@"; test_timeout=$2; shift 2 ;;
    --filter) need_value "$@"; filter=$2; shift 2 ;;
    --image) need_value "$@"; image=$2; shift 2 ;;
    *) die "unknown argument: $1" ;;
  esac
done
case "$suite" in contracts|native|hardware) ;; *) die "invalid suite: $suite";; esac
case "$backend" in docker|host) ;; *) die "invalid backend: $backend";; esac
case "$profile" in
  low) jobs=${jobs:-2}; test_jobs=${test_jobs:-1} ;;
  ci) jobs=${jobs:-4}; test_jobs=${test_jobs:-4} ;;
  *) die "invalid profile: $profile" ;;
esac
[[ $vr == ON || $vr == OFF ]] || die "VR must be ON or OFF"
[[ $jobs =~ ^[1-9][0-9]*$ && $test_jobs =~ ^[1-9][0-9]*$ && $test_timeout =~ ^[1-9][0-9]*$ ]] || die "parallelism and timeout must be positive integers"
[[ $suite != hardware || $backend == host ]] || die "hardware suite requires --backend host"
[[ $thin_lto == OFF || $suite == native ]] || die "--thin-lto is for native builds"
[[ $build_only == OFF || ( $suite == native && -z $filter ) ]] ||
  die "--build-only requires an unfiltered native suite"
[[ $suite == native || -z $filter ]] || die "--filter is for native CTest diagnostics"
[[ $backend == docker || -z $image ]] || die "--image requires Docker"

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)
cd "$root"
if [[ $backend == docker ]]; then
  command -v docker >/dev/null || die "Docker not found; install it or explicitly use --backend host (not container parity)"
  docker info >/dev/null || die "Docker daemon is unavailable"
  target=native
  [[ $suite != contracts ]] || target=contracts
  tmp=$(mktemp -d)
  trap 'rm -rf -- "$tmp"' EXIT
  if [[ -z $image ]]; then
    docker build --target "$target" --iidfile "$tmp/image-id" -f "$root/Dockerfile.ci" "$root"
    image=$(cat "$tmp/image-id")
  fi
  image_id=$(docker image inspect --format '{{.Id}}' "$image")
  # Preserve absolute source paths so linked worktrees and CMake caches work.
  mounts=(--volume "$root:$root")
  common=$(git rev-parse --path-format=absolute --git-common-dir)
  case "$common/" in "$root/"*) ;; *) mounts+=(--volume "$common:$common:ro") ;; esac
  args=(--backend host --suite "$suite" --vr "$vr" --profile "$profile"
        --jobs "$jobs" --test-jobs "$test_jobs" --timeout "$test_timeout")
  [[ $thin_lto == OFF ]] || args+=(--thin-lto)
  [[ $build_only == OFF ]] || args+=(--build-only)
  [[ -z $filter ]] || args+=(--filter "$filter")
  printf 'CI image: %s\n' "$image_id"
  if [[ ${GITHUB_ACTIONS:-} == true ]]; then
    mounts+=(--env AYAZ_CI_EPHEMERAL=1)
  fi
  # No host home, display socket, credentials, Docker socket or /dev/dri mount.
  # Source and out-of-tree build/cache files are owned by the invoking user.
  docker run --rm --init --user "$(id -u):$(id -g)" "${mounts[@]}" \
    --workdir "$root" --env "AYAZ_CI_IMAGE_ID=$image_id" \
    "$image_id" bash scripts/test-ci.sh "${args[@]}"
  exit
fi

# An isolated HOME/XDG tree is also used in host mode: no live game settings.
sandbox=$(mktemp -d)
trap 'rm -rf -- "$sandbox"' EXIT
export HOME="$sandbox/home" XDG_CONFIG_HOME="$sandbox/config"
export XDG_DATA_HOME="$sandbox/data" XDG_CACHE_HOME="$sandbox/cache"
export XDG_STATE_HOME="$sandbox/state" XDG_RUNTIME_DIR="$sandbox/runtime"
mkdir -p "$HOME" "$XDG_CONFIG_HOME" "$XDG_DATA_HOME" "$XDG_CACHE_HOME" \
  "$XDG_STATE_HOME" "$XDG_RUNTIME_DIR"
chmod 700 "$XDG_RUNTIME_DIR"
export LANG=C.UTF-8 LC_ALL=C.UTF-8 LANGUAGE=C TZ=UTC CI=true
export PYTHONDONTWRITEBYTECODE=1
# Distinguish host builds from container builds and avoid mixing toolchains.
platform=host
if [[ -n ${AYAZ_CI_IMAGE_ID:-} ]]; then
  platform="container-${AYAZ_CI_IMAGE_ID#sha256:}"
  # GitHub-hosted jobs start with a fresh workspace. Stable paths avoid
  # embedding a changing image ID in generated includes and debug paths.
  if [[ ${AYAZ_CI_EPHEMERAL:-} == 1 ]]; then platform=container-ci; fi
fi
arch=$(uname -m)
out="$root/.ci-build/$platform/$arch"
if [[ $suite != contracts ]]; then out="$out/vr-$vr"; else out="$out/contracts"; fi
if [[ $thin_lto == ON ]]; then
  out="$out/clang-thinlto"
  command -v clang >/dev/null && command -v clang++ >/dev/null &&
    command -v ld.lld >/dev/null || die "ThinLTO requires clang, clang++ and ld.lld"
fi
mkdir -p "$out"
commit=$(git rev-parse HEAD)
worktree=clean
[[ -z $(git status --porcelain --untracked-files=normal) ]] || worktree=dirty
{
  printf 'commit=%s\nworktree=%s\nsuite=%s\nimage=%s\narch=%s\nvr=%s\nbuild_jobs=%s\ntest_jobs=%s\ntimeout=%s\nfilter=%s\n' \
    "$commit" "$worktree" "$suite" "${AYAZ_CI_IMAGE_ID:-host (not container parity)}" \
    "$arch" "$vr" "$jobs" "$test_jobs" "$test_timeout" "$filter"
  printf 'thin_lto_requested=%s\navailable_cpus=%s\n' "$thin_lto" "$(nproc)"
  uname -sr
  cat /etc/os-release
  python3 --version
  if command -v cmake >/dev/null; then cmake --version; fi
  if [[ $thin_lto == ON ]]; then
    clang++ --version
    ld.lld --version
  elif command -v c++ >/dev/null; then c++ --version; fi
  if command -v ccache >/dev/null; then ccache --version; fi
  if command -v dpkg-query >/dev/null; then
    dpkg-query -W -f='${Package}\t${Version}\n' > "$out/packages.tsv"
  fi
} | tee "$out/environment.txt"

if [[ $suite == contracts ]]; then
  find scripts tests -type f -name '*.sh' -print0 | xargs -0 -r -n1 bash -n
  find config packaging/flatpak -type f -name '*.json' -print0 |
    xargs -0 -r -n1 python3 -m json.tool >/dev/null
  python3 -m unittest discover -s tests -p '*_test.py' -v 2>&1 | tee "$out/python-tests.log"
  python3 -B -m unittest discover -s tests/benchmarks -p 'test_host_allocator_ab.py' -v 2>&1 | tee "$out/allocator-tests.log"
  for test in managed_payload_build_contract flatpak_packaging anylinux_dependencies shared_data_schema ayaz_gamescope; do
    bash "tests/${test}_test.sh" . || exit $?
  done 2>&1 | tee "$out/contracts.log"
  exit
fi

# Retain the original complete native build and CTest suite. In hardware mode
# build the GPU test targets only; it is an additional check, not a release gate.
if [[ $suite == hardware ]]; then
  command -v vulkaninfo >/dev/null || die "install vulkaninfo for the hardware check"
  unset LIBGL_ALWAYS_SOFTWARE GALLIUM_DRIVER
  vulkaninfo --summary 2>&1 | tee "$out/hardware-vulkan.txt"
  grep -Eq 'deviceType[[:space:]]*=[[:space:]]*PHYSICAL_DEVICE_TYPE_(INTEGRATED|DISCRETE)_GPU' \
    "$out/hardware-vulkan.txt" || die "no physical integrated/discrete Vulkan GPU reported"
else
  export SDL_AUDIODRIVER=dummy SDL_VIDEODRIVER=x11 LIBGL_ALWAYS_SOFTWARE=1
  # Mesa's software Vulkan driver is required in the portable suite.
  unset VK_ICD_FILENAMES VK_DRIVER_FILES VK_ADD_DRIVER_FILES
  mapfile -t icds < <(find /usr/share/vulkan/icd.d -maxdepth 1 -type f -name '*lvp*.json' | sort)
  (("${#icds[@]}" > 0)) || die "Mesa lavapipe ICD not installed"
  export VK_DRIVER_FILES="${icds[0]}"
  printf 'Software Vulkan ICD: %s\n' "$VK_DRIVER_FILES" | tee -a "$out/environment.txt"
  command -v xvfb-run >/dev/null || die "xvfb-run is required for native tests"
fi

# Fail early instead of silently building an incomplete source checkout.
submodules=$(git submodule status --recursive)
if grep -Eq '^[-+U]' <<<"$submodules"; then
  die "submodules are missing or at different commits; run git submodule update --init --recursive"
fi
export CCACHE_DIR="$root/.ccache" CCACHE_BASEDIR="$root"
export CCACHE_COMPILERCHECK=content CCACHE_MAXSIZE=1G
cmake_args=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON "-DMOCKTAIL_ENABLE_VR=$vr" "-DMOCKTAIL_NINJA_THINLTO=$thin_lto")
if [[ $thin_lto == ON ]]; then
  cmake_args+=(-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++)
fi
if command -v ccache >/dev/null; then
  export CCACHE_STATSLOG="$out/ccache-stats.log"
  : > "$CCACHE_STATSLOG"
  # Save per-run statistics even if configuration, compilation or tests fail.
  trap 'ccache --show-log-stats > "$out/ccache-stats.txt" 2>&1 || true; rm -rf -- "$sandbox"' EXIT
  cmake_args+=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
fi
cmake -S . -B "$out/build" "${cmake_args[@]}" 2>&1 | tee "$out/configure.log"
grep -Fx 'CMAKE_GENERATOR:INTERNAL=Ninja' "$out/build/CMakeCache.txt"
grep '^MOCKTAIL_NINJA_THINLTO_ACTIVE:INTERNAL=' "$out/build/CMakeCache.txt" |
  tee -a "$out/environment.txt"
if [[ $thin_lto == ON ]]; then
  cpu_count=$(sed -n 's/^MOCKTAIL_NINJA_THINLTO_CPUS:INTERNAL=//p' "$out/build/CMakeCache.txt")
  [[ $cpu_count =~ ^[0-9]+$ ]] || die "missing ThinLTO CPU detection result"
  printf 'thin_lto_detected_cpus=%s\n' "$cpu_count" | tee -a "$out/environment.txt"
  if (( cpu_count >= 4 )); then
    grep -Fx 'MOCKTAIL_NINJA_THINLTO_ACTIVE:INTERNAL=ON' "$out/build/CMakeCache.txt" ||
      die "ThinLTO must be active with at least four available logical CPUs"
  else
    grep -Fx 'MOCKTAIL_NINJA_THINLTO_ACTIVE:INTERNAL=OFF' "$out/build/CMakeCache.txt" ||
      die "ThinLTO must be disabled below four available logical CPUs"
    printf 'Testing Clang O3 fallback (ThinLTO disabled)\n'
  fi
fi
ninja --version
build_args=()
if [[ $suite == hardware ]]; then
  build_args=(--target etc2_gpu_decoder_test etc2_gpu_transcode_test vulkan_etc2_gpu_emulation_test)
fi
cmake --build "$out/build" --parallel "$jobs" "${build_args[@]}" 2>&1 | tee "$out/build.log"
if command -v ccache >/dev/null; then ccache --show-stats; fi
[[ $build_only == OFF ]] || exit 0
ctest_args=(--test-dir "$out/build" --output-on-failure --parallel "$test_jobs"
            --timeout "$test_timeout" --no-tests=error --output-junit "$out/$suite-junit.xml")
if [[ $suite == hardware ]]; then
  ctest_args+=(-R '^(Etc2GpuDecoderTest|Etc2GpuTranscodeTest|Etc2GpuTranscodeSizeTest|VulkanEtc2GpuEmulationTest)\.')
  ctest "${ctest_args[@]}" 2>&1 | tee "$out/hardware-ctest.log"
else
  test -x "$out/build/mocktail_settings"
  "$out/build/mocktail" --help
  "$out/build/mocktail_updater" status
  [[ -z $filter ]] || ctest_args+=(-R "$filter")
  xvfb-run -a ctest "${ctest_args[@]}" 2>&1 | tee "$out/native-ctest.log"
fi
