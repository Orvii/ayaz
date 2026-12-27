# Shared developer and CI tests

Use the same test entry point on every machine and in GitHub Actions.
The Docker build context contains only the CI Dockerfile, not the source
tree or local credentials. The test container runs as the invoking UID/GID,
with a fresh HOME/XDG tree, a fixed C.UTF-8 locale and UTC time zone. It does
not mount the host display, GPU devices, Docker socket or home directory.
The source checkout and its Git metadata are mounted for builds.

## Quick start

Install Docker using the instructions for your distribution. From an
ordinary user account with access to the Docker daemon:

```sh
git submodule update --init --recursive
./scripts/test-ci.sh --suite contracts
./scripts/test-ci.sh --suite native
```

The default low-resource profile builds with two jobs and runs one test at
a time. For a dual-core, 8 GiB system this is a reasonable starting point;
use `--jobs 1` if compilation runs out of memory. If a slow machine hits
the standard 120-second per-test timeout, try `--timeout 300` as a
diagnostic and record the different timeout; do not mask assertion failures. The first build needs
network access to the Ubuntu repositories and CMake dependencies and
enough disk space for the image, build files and compiler cache. Repeated
runs reuse cached images and build output. There is no fixed time guarantee.

| Purpose | Command |
| --- | --- |
| Repository contracts and Python tests | `./scripts/test-ci.sh --suite contracts` |
| Complete native CTest suite (VR OFF) | `./scripts/test-ci.sh --suite native` |
| Complete native CTest suite (VR ON) | `./scripts/test-ci.sh --suite native --vr ON` |
| CI parallelism | `./scripts/test-ci.sh --suite native --profile ci` |
| Single failure diagnosis | `./scripts/test-ci.sh --filter 'SettingsModelTest'` |
| Real Vulkan GPU checks on the host | `./scripts/test-ci.sh --suite hardware --backend host` |

The native suite runs all registered CTest tests, including unit and
integration tests, in Release mode with Ninja, Xvfb, dummy audio and Mesa
software OpenGL/Vulkan. The hardware suite builds the selected GPU
decoder/transcode/emulation tests and requires a Vulkan hardware device
reported by vulkaninfo. It does not launch Roblox, replace user files,
or prove VR/gameplay compatibility. Inspect skipped tests; a successful
software run is not a hardware benchmark. The existing disabled tests
remain disabled; no existing assertions are changed by this CI setup.

The default container is Ubuntu 24.04 for contracts and Ubuntu 26.04 for
native builds. GitHub Actions uses the same entry point and image definitions
on its existing x86_64/ARM64 and VR ON/OFF matrix. A host-only run is possible
with `--backend host` if all dependencies are installed, but is explicitly
not container parity.

## Ninja Release with ThinLTO

GitHub Actions uses Clang Release for all three existing native matrix
entries. Local builds and package builds retain their existing defaults.
The Linux Clang/LLD profile uses O3 and
[ThinLTO](https://clang.llvm.org/docs/ThinLTO.html) at compile and link time.
ThinLTO automatically turns off below four available logical CPUs (or if
CPU detection fails). O3 remains enabled. At four or more CPUs Ninja and
LLD retain their normal parallelism; the local linker cache has a 1 GiB
size limit. Debug, ordinary GCC and packaging defaults
are unchanged. Use a separate build directory when changing toolchains.

```sh
./scripts/test-ci.sh --suite native --thin-lto --vr OFF
cmake -S . -B .ci-build/local-thinlto -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=OFF -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DMOCKTAIL_ENABLE_VR=OFF -DMOCKTAIL_NINJA_THINLTO=ON
cmake --build .ci-build/local-thinlto --parallel 2
```

The existing x86_64 VR ON/OFF and aarch64 VR ON native CI jobs all run the
complete existing suite with this profile. No extra job or compiler matrix
dimension is added. Cache keys use architecture, VR configuration, the
Clang ThinLTO profile and Dockerfile hash. Restore prefixes search the same
Clang/VR profile across Dockerfile revisions; old GCC caches cannot satisfy
Clang compilation. ccache still validates compiler contents and inputs.
CI uses stable build paths on fresh hosted runners and records the actual
image ID and effective ThinLTO state. Below four available CPUs the suite
runs the O3 fallback and reports it as such, not as ThinLTO coverage.

A separate reusable CI workflow prepares the complete dependency image
once per target and architecture. It checks an exact archive cache key
(Dockerfile, Docker ignore file, architecture, target and UTC week) without
downloading the image. On a hit it does not invoke Docker build or Buildx.
On a miss it builds and exports the image with
[Docker layer caching](https://docs.docker.com/build/cache/backends/gha/)
and saves a compressed archive before dependent test jobs start.
The native x86_64 VR ON/OFF jobs use the same prepared archive. Test jobs
load the image with `docker image load` and use the existing `--image`
interface; they only build locally if the exact archive is unavailable
(for example, cache eviction or a read-only cache token). The image key
changes weekly to refresh packages, or when the image definition changes.
Base-image updates are picked up at the next rebuild, not checked on
every cache hit. Only dependency images, not project source or credentials,
are cached. See [cache lookup semantics](https://github.com/actions/cache)
and [Docker image load](https://docs.docker.com/reference/cli/docker/image/load/).
Image archive transfer, storage, cache eviction and preparation-job
scheduling costs still apply; measure these against the old path. The CI
workflow passes available logical CPU count to build and test parallelism,
while the local low-resource defaults remain.
[ccache](https://ccache.dev/manual/latest.html) per-run statistics are
published even on failed builds; its cache remains limited to 1 GiB.
The workflow saves ccache immediately after a successful build, before
running CTest, so later test failures do not discard useful compiler work.

The complete Ninja build directory is also cached using an exact key:
source commit, actual container image ID, architecture, VR, CPU count and
absolute workspace identity. There is no cross-commit restore prefix for
compiled executables. Only fresh, clean GitHub Actions checkouts normalize
tracked source timestamps to the commit time (including submodules).
Local developer trees are not changed. This prevents an unchanged source
file from appearing newer than its restored object. The normal CMake
configure and Ninja build still run; all existing tests run regardless
of cache hits. Cache saving occurs before tests can mutate build outputs.
Compiler cache reuse remains the path for different commits. A cold
compiler migration, cancelled build, evicted cache, or changed image/commit
can still require recompilation. Full build caches consume extra storage
and may be evicted; measure download/save overhead and actual no-op behavior.
The workflow discards any non-exact restore before configure. See
[GitHub cache matching](https://docs.github.com/en/actions/reference/workflows-and-actions/dependency-caching).

Local archive-restore probe, 27 December 2026: Pentium G3260, Arch Linux,
Clang 23.1.7, Ninja 1.13.2, CMake 4.5.2, Release, two jobs. A temporary
Git fixture with one C++ executable, a tracked symlink and a submodule
header was built once and archived using POSIX tar. For each of three
alternating trials, the same build archive was restored into the same
directory, source/header/CMake input timestamps refreshed, and CMake
rerun. Without normalization Ninja compiled and linked again (0.4212,
0.2475, 0.4469 s; median 0.4212 s). With normalization it reported no work
(0.0582, 0.0397, 0.0370 s; median 0.0397 s). Timings cover the build
command only, not cache transfer, configure or normalization. The fastest
observed no-op was 0.0370 s, leaving process and dependency-graph checking
overhead; not a hardware lower bound. The executable passed in all six
trials; dirty-source normalization was refused. This is a small behavior
probe, not an Ayaz full-build or CI speedup measurement.
ThinLTO's linker cache is local to the build directory, not uploaded to
GitHub's compiler cache. No overall CI speedup is claimed before measuring
real runs.

### Initial matched probe (27 December 2026)

Pentium G3260, Arch Linux, Clang/LLD 23.1.7, ccache 4.14.1,
Ninja 1.13.2, CMake 4.5.2, Release, VR OFF, two build jobs.
This historical measurement predates the four-CPU gate and used the
previous two-thread ThinLTO backend limit. Both profiles built the same
`jnivm_session_benchmark` target from the same source (base `f1bd4f08` plus this build configuration), using Clang
and LLD. The baseline already uses O3. Build timings exclude configuration.

| Metric | O3 | O3 + ThinLTO |
| --- | ---: | ---: |
| Cold target build (s) | 12.744 | 13.033 |
| Cached target rebuild (s) | 0.207 | 0.192 |
| No-op target build (s) | 0.033 | 0.029 |
| Median frame CPU time (ns) | 5418 | 5212 |
| Median session wall time (us) | 87510 | 92760 |
| Binary bytes (including debug info) | 5071904 | 4775208 |

Both cold builds recorded six misses; both cached builds recorded six direct
hits. The fastest observed ThinLTO no-op build was 0.029 s; the fastest
cached clean target rebuild was 0.192 s. Ninja graph checking and process
startup remain on the no-op path; archive and link work plus cache reads
remain on a cached rebuild. These are observed floors, not proven hardware
limits. The lowest sampled ThinLTO frame CPU median was 5207 ns; no decoder,
scheduler or JNI code was changed to establish a lower bound.

To reproduce the historical small probe exactly, use commit
`0a6b1503` and fresh build directories and distinct empty ccache directories.
On the current profile, a machine with fewer than four available CPUs
will instead exercise the O3 fallback. Run the following for `mode=OFF` and `mode=ON`.
Keep the compiler, machine, Release settings and job count fixed.

```sh
mode=OFF
b="$PWD/.ci-build/probe-$mode"
export CCACHE_DIR="$PWD/.ci-build/probe-ccache-$mode"
export CCACHE_COMPILERCHECK=content CCACHE_MAXSIZE=1G
cmake -S . -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=OFF -DMOCKTAIL_ENABLE_VR=OFF \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld \
  -DMOCKTAIL_NINJA_THINLTO="$mode"
time cmake --build "$b" --parallel 2 --target jnivm_session_benchmark
ninja -C "$b" -t clean jnivm_session_benchmark
time cmake --build "$b" --parallel 2 --target jnivm_session_benchmark
time cmake --build "$b" --parallel 2 --target jnivm_session_benchmark
ccache --show-stats
"$b/jnivm_session_benchmark" --profile ingame --frames 20000 --repeat 3
```

The measurements used one cold, cached and no-op build per profile and
three benchmark invocations each, in alternating OFF/ON, ON/OFF, OFF/ON
order. Each invocation reports the median of three internal repetitions.
The CPU metric improved about 3.8%, binary size about 5.9%, but the
session wall-time median increased about 6.0%. This small simulation
does not establish a gameplay or complete build performance improvement.
No GPU was exercised. The CI compiler change still requires full matrix
validation and independent review; release defaults remain unchanged.

## Diagnosing differences

Compare the exact Git commit and clean/dirty checkout status, image ID, `packages.tsv`, architecture, VR
configuration, and test output under `.ci-build/`. GitHub Actions publishes its environment, package list and test evidence
for seven days. The script preserves
configure/build/test logs and JUnit results; CTest also writes its own
Testing directory. The compiler cache under `.ccache/` is limited to 1 GiB.
The local CI parallelism profile defaults to four build and four test jobs;
GitHub Actions explicitly passes its available CPU count. Both profiles
run the same test set; resource limits do not disable tests.

Ubuntu tags and unpinned apt package versions change. This is a shared
environment definition, not a fully immutable package snapshot. To compare
machines exactly, share the already-built image (e.g. Docker save/load)
and pass the same image ID to `--image IMAGE`. The script records the image
ID and installed packages; never infer equivalence from the tag alone.
Do not use a different architecture image for a native performance claim.

If a test fails in CI but passes locally, compare its output in the shared
environment before modifying expectations. Check stable setting identifiers
separately from translated text, keep UI string/locale tests explicit,
and diagnose packaging contracts independently from GPU tests. Fix
the implementation or intentional contract mismatch; do not skip failures
to make the job green.
