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

## Diagnosing differences

Compare the exact Git commit and clean/dirty checkout status, image ID, `packages.tsv`, architecture, VR
configuration, and test output under `.ci-build/`. GitHub Actions publishes its environment, package list and test evidence
for seven days. The script preserves
configure/build/test logs and JUnit results; CTest also writes its own
Testing directory. The compiler cache under `.ccache/` is limited to 1 GiB.
The CI parallelism profile uses four build and four test jobs. Both profiles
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
