#!/usr/bin/env bash
# Modified by vii from komaruworld/mocktail. See README "About this fork".
# Copyright 2026 Mocktail Project Authors
# SPDX-License-Identifier: Apache-2.0

set -Eeuo pipefail

readonly ROOT="${1:?source root is required}"
readonly CMAKE_FILE="${ROOT}/CMakeLists.txt"
readonly PKGBUILD="${ROOT}/packaging/arch/PKGBUILD"
readonly README="${ROOT}/README.md"
readonly STUB_CMAKE="${ROOT}/stubs/CMakeLists.txt"

Fail() {
  printf 'Native packaging test failed: %s\n' "$*" >&2
  exit 1
}

bash -n "${PKGBUILD}"

grep -Fq 'include(CPack)' "${CMAKE_FILE}" ||
  Fail 'CMake does not enable CPack'
grep -Fq 'CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON' "${CMAKE_FILE}" ||
  Fail 'DEB packages do not derive shared-library dependencies'
grep -Fq 'CPACK_RPM_PACKAGE_AUTOREQPROV ON' "${CMAKE_FILE}" ||
  Fail 'RPM packages do not derive runtime requirements'
grep -Fq 'CPACK_DEBIAN_PACKAGE_DEPENDS "libavcodec${MOCKTAIL_LIBAVCODEC_MAJOR}' \
    "${CMAKE_FILE}" ||
  Fail 'DEB packages do not depend on the libavcodec video opens at runtime'
grep -Fq 'CPACK_RPM_PACKAGE_REQUIRES "libavcodec.so.${MOCKTAIL_LIBAVCODEC_MAJOR}' \
    "${CMAKE_FILE}" ||
  Fail 'RPM packages do not require the libavcodec video opens at runtime'
grep -Fq 'set(MOCKTAIL_PACKAGE_VERSION' "${CMAKE_FILE}" ||
  Fail 'native package version cannot be set from the release tag'
grep -Fq 'https://github.com/CoderDayton/nightcap' "${CMAKE_FILE}" ||
  Fail 'native packages point at the upstream project page'
grep -Fq 'pkgname=nightcap' "${PKGBUILD}" ||
  Fail 'Arch package name is not stable'
grep -Fq "provides=('mocktail')" "${PKGBUILD}" ||
  Fail 'Arch package does not provide the upstream package name'
grep -Fq "conflicts=('mocktail')" "${PKGBUILD}" ||
  Fail 'Arch package can be installed beside upstream Mocktail'
grep -Fq "'sdl3>=3.4'" "${PKGBUILD}" ||
  Fail 'Arch package does not enforce the SDL minimum'
grep -Fq "'libplacebo'" "${PKGBUILD}" ||
  Fail 'Arch package does not declare the graphics composition dependency'
grep -Fq "'libplacebo.so'" "${PKGBUILD}" ||
  Fail 'Arch package does not pin the libplacebo soname it was built with'
grep -Fq "'ffmpeg'" "${PKGBUILD}" ||
  Fail 'Arch package does not declare the video decoding dependency'
# Every package ships VR; ON fails the build instead of dropping it.
for recipe in "${PKGBUILD}"; do
  grep -Fq -- '-DMOCKTAIL_ENABLE_VR=ON' "${recipe}" ||
    Fail "package can build without VR: ${recipe}"
done
GATE_SCRIPT="$(realpath -- "${ROOT}/scripts/check_release_tag.sh")"
readonly GATE_SCRIPT
cmake_version="$(cd "${ROOT}" && bash "${GATE_SCRIPT}" --version)" ||
  Fail 'release gate cannot read the CMake project VERSION'
for pkgbuild in "${PKGBUILD}"; do
  grep -Fqx "pkgver=${cmake_version}" "${pkgbuild}" ||
    Fail "package version does not match the release being prepared: ${pkgbuild}"
done

grep -Fq 'LINKER:--no-as-needed' "${STUB_CMAKE}" ||
  Fail 'system shims can lose their host libc dependencies'

VERSION_SCRIPT="$(realpath -- "${ROOT}/scripts/package_version.sh")"
readonly VERSION_SCRIPT
# shellcheck disable=SC2046
unset $(git rev-parse --local-env-vars)
version_repo="$(mktemp -d)"
trap 'rm -rf -- "${version_repo}"' EXIT
VersionGit() {
  git -C "${version_repo}" -c user.name=test -c user.email=test@example.com \
    -c commit.gpgsign=false -c tag.gpgsign=false "$@"
}
VersionIn() {
  (cd "${version_repo}" && GITHUB_REF_NAME= bash "${VERSION_SCRIPT}" "$@")
}
VersionGit init --quiet
VersionGit commit --quiet --allow-empty -m first
[[ "$(VersionIn --nightly)" == "0.0.0+r1.g$(VersionGit rev-parse --short=7 HEAD)" ]] ||
  Fail 'nightly version without a release tag does not count from 0.0.0'
VersionGit tag v0.3.4
VersionGit commit --quiet --allow-empty -m second
VersionGit commit --quiet --allow-empty -m third
VersionGit tag continuous
[[ "$(VersionIn --nightly)" == "0.3.4+r2.g$(VersionGit rev-parse --short=7 HEAD)" ]] ||
  Fail 'nightly version does not sort between the last release and the next'
[[ "$(VersionIn v0.4.0)" == 0.4.0 ]] ||
  Fail 'release tag does not give its own version'
[[ "$(VersionIn main)" == 0.0.0 ]] ||
  Fail 'a branch does not give the placeholder version'

GateIn() {
  (cd "${version_repo}" && bash "${GATE_SCRIPT}" "$@") >/dev/null 2>&1
}
printf 'project(Nightcap\n  VERSION 0.4.0\n  LANGUAGES CXX\n)\n' \
  >"${version_repo}/CMakeLists.txt"
VersionGit add CMakeLists.txt
VersionGit commit --quiet -m bump
VersionGit update-ref refs/heads/released HEAD
GateIn v0.4.0 released ||
  Fail 'release gate refuses a tag that matches the CMake VERSION on main'
! GateIn v0.4.1 released ||
  Fail 'release gate accepts a tag that does not match the CMake VERSION'
VersionGit commit --quiet --allow-empty -m unmerged
! GateIn v0.4.0 released ||
  Fail 'release gate accepts a commit that is not on main'
grep -Fq 'Ubuntu 26.04+' "${README}" ||
  Fail 'README has no Ubuntu source dependency guide'
grep -Fq 'Arch Linux' "${README}" ||
  Fail 'README has no Arch source dependency guide'
grep -Fq 'Fedora 44+' "${README}" ||
  Fail 'README has no Fedora source dependency guide'

# QuickJS-ng is vendored as its release amalgamation: every package builds
# the same checked-in copy and none fetches or depends on it.
readonly QUICKJS_DIR="${ROOT}/third_party/quickjs-ng"
[[ -f "${QUICKJS_DIR}/SHA256SUMS" ]] ||
  Fail 'third_party/quickjs-ng has no SHA256SUMS'
(cd "${QUICKJS_DIR}" && sha256sum --quiet --strict -c SHA256SUMS) ||
  Fail 'third_party/quickjs-ng does not match its SHA256SUMS'
for vendored in quickjs-amalgam.c quickjs.h LICENSE; do
  grep -Eq "^[0-9a-f]{64}  ${vendored}\$" "${QUICKJS_DIR}/SHA256SUMS" ||
    Fail "third_party/quickjs-ng/SHA256SUMS does not cover ${vendored}"
done
printf 'Native packaging contract test passed\n'
