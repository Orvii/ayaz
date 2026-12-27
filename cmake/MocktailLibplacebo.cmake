# The overlay and its tests must use the same libplacebo release.
include_guard(GLOBAL)

set(MOCKTAIL_LIBPLACEBO_VERSION "7.387.0")
set(MOCKTAIL_LIBPLACEBO_SHA256
    "f9e62d3774a9c4cfd198ec3abaa88294aaade2e31c04d5ab02bcf4abc98b1df5")
set(MOCKTAIL_LIBPLACEBO_ARCHIVE "" CACHE FILEPATH
    "Offline libplacebo source archive (must match the pinned SHA256)")
option(MOCKTAIL_LIBPLACEBO_USE_PATCHED_SYSTEM
  "Use a system libplacebo 7.387.0 known to include upstream 3e24c508" OFF)
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBPLACEBO QUIET IMPORTED_TARGET GLOBAL
  "libplacebo=${MOCKTAIL_LIBPLACEBO_VERSION}")

if(MOCKTAIL_LIBPLACEBO_USE_PATCHED_SYSTEM)
  if(NOT LIBPLACEBO_FOUND OR MOCKTAIL_LIBPLACEBO_ARCHIVE)
    message(FATAL_ERROR "Patched system libplacebo requires the exact release and no archive override")
  endif()
  add_library(Mocktail::Libplacebo INTERFACE IMPORTED GLOBAL)
  target_link_libraries(Mocktail::Libplacebo INTERFACE PkgConfig::LIBPLACEBO)
  message(STATUS "libplacebo: packager-verified patched system release ${LIBPLACEBO_VERSION}")
  return()
endif()

# The release has an upstream-confirmed invalid legacy Vulkan barrier path.
# Build the exact release with the backport even if an unverified system
# library has the same version. Do not modify the host's packages.
if(CMAKE_CROSSCOMPILING)
  message(FATAL_ERROR "Provide patched libplacebo ${MOCKTAIL_LIBPLACEBO_VERSION} in the cross sysroot and set MOCKTAIL_LIBPLACEBO_USE_PATCHED_SYSTEM=ON")
endif()
include(ExternalProject)
find_program(MOCKTAIL_MESON_EXECUTABLE meson REQUIRED)
find_program(MOCKTAIL_PATCH_EXECUTABLE patch REQUIRED)
pkg_check_modules(MOCKTAIL_LIBPLACEBO_SHADERC REQUIRED shaderc)
pkg_check_modules(MOCKTAIL_LIBPLACEBO_VULKAN REQUIRED vulkan)

file(READ "${PROJECT_SOURCE_DIR}/config/upstream_dependencies.json" _upstream)
string(JSON _headers_commit GET "${_upstream}" dependencies Vulkan-Headers commit)
string(SUBSTRING "${_headers_commit}" 0 12 _headers_revision)
set(_patch "${PROJECT_SOURCE_DIR}/third_party/patches/libplacebo-legacy-stage-mask.patch")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_patch}")
file(SHA256 "${_patch}" _patch_hash)
string(SUBSTRING "${_patch_hash}" 0 12 _patch_revision)
set(_root "${CMAKE_BINARY_DIR}/_deps/libplacebo-${MOCKTAIL_LIBPLACEBO_VERSION}-${_headers_revision}-${_patch_revision}")
set(_prefix "${_root}/install")
set(_archive_name "libplacebo-${MOCKTAIL_LIBPLACEBO_VERSION}.tar.gz")
set(_archive "${MOCKTAIL_LIBPLACEBO_ARCHIVE}")
if(NOT _archive)
  set(_archive "https://github.com/haasn/libplacebo/archive/refs/tags/v${MOCKTAIL_LIBPLACEBO_VERSION}.tar.gz")
  set(_source_archive "${_root}/download/${_archive_name}")
else()
  if(NOT IS_ABSOLUTE "${_archive}" OR NOT EXISTS "${_archive}")
    message(FATAL_ERROR "MOCKTAIL_LIBPLACEBO_ARCHIVE must name an existing absolute path")
  endif()
  set(_source_archive "${_archive}")
endif()
file(MAKE_DIRECTORY "${_prefix}/include")
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()
ExternalProject_Add(mocktail_libplacebo_build
  PREFIX "${_root}"
  URL "${_archive}"
  URL_HASH "SHA256=${MOCKTAIL_LIBPLACEBO_SHA256}"
  TLS_VERIFY TRUE
  DOWNLOAD_DIR "${_root}/download"
  DOWNLOAD_NAME "${_archive_name}"
  INSTALL_DIR "${_prefix}"
  PATCH_COMMAND "${CMAKE_COMMAND}" -E copy_directory
    "${PROJECT_SOURCE_DIR}/third_party/Vulkan-Headers/include"
    "<SOURCE_DIR>/3rdparty/Vulkan-Headers/include"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
    "${PROJECT_SOURCE_DIR}/third_party/Vulkan-Headers/registry"
    "<SOURCE_DIR>/3rdparty/Vulkan-Headers/registry"
    COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=<SOURCE_DIR>"
    "-DPATCH_FILE=${_patch}" "-DPATCH_EXECUTABLE=${MOCKTAIL_PATCH_EXECUTABLE}"
    -P "${PROJECT_SOURCE_DIR}/cmake/ApplyLibplaceboPatch.cmake"
  CONFIGURE_COMMAND "${CMAKE_COMMAND}" -E env
    "CC=${CMAKE_C_COMPILER}" "CXX=${CMAKE_CXX_COMPILER}"
    "${MOCKTAIL_MESON_EXECUTABLE}" setup
    "<BINARY_DIR>" "<SOURCE_DIR>" "--prefix=<INSTALL_DIR>" --libdir=lib
    --buildtype=release --wrap-mode=nodownload
    -Ddefault_library=shared -Dvulkan=enabled -Dvk-proc-addr=enabled
    -Dshaderc=enabled -Dglslang=disabled -Dopengl=disabled -Dd3d11=disabled
    -Dlcms=disabled -Ddovi=disabled -Dlibdovi=disabled
    -Ddemos=false -Dtests=false -Dbench=false -Dfuzz=false
    -Dunwind=disabled -Dxxhash=disabled
  BUILD_COMMAND "${MOCKTAIL_MESON_EXECUTABLE}" compile -C "<BINARY_DIR>" -j 2
    COMMAND "${MOCKTAIL_MESON_EXECUTABLE}" install -C "<BINARY_DIR>" --no-rebuild
  BUILD_BYPRODUCTS "${_prefix}/lib/libplacebo.so"
  INSTALL_COMMAND ""
)
add_library(Mocktail::Libplacebo SHARED IMPORTED GLOBAL)
set_target_properties(Mocktail::Libplacebo PROPERTIES
  IMPORTED_LOCATION "${_prefix}/lib/libplacebo.so"
  INTERFACE_INCLUDE_DIRECTORIES "${_prefix}/include")
add_dependencies(Mocktail::Libplacebo mocktail_libplacebo_build)

# Keep the private shared library beside the adapter. Supply its exact
# upstream source and license with installs that redistribute this build.
install(DIRECTORY "${_prefix}/lib/"
  DESTINATION "${CMAKE_INSTALL_LIBDIR}/mocktail"
  FILES_MATCHING PATTERN "libplacebo.so*")
ExternalProject_Get_Property(mocktail_libplacebo_build SOURCE_DIR)
install(FILES "${SOURCE_DIR}/LICENSE"
  DESTINATION "${CMAKE_INSTALL_DATADIR}/mocktail/licenses"
  RENAME libplacebo.txt)
install(FILES "${_source_archive}"
  DESTINATION "${CMAKE_INSTALL_DATADIR}/mocktail/sources"
  RENAME "${_archive_name}")
install(FILES "${_patch}"
  DESTINATION "${CMAKE_INSTALL_DATADIR}/mocktail/sources")
set(MOCKTAIL_LIBPLACEBO_PRIVATE TRUE)
message(STATUS "libplacebo: private patched release ${MOCKTAIL_LIBPLACEBO_VERSION}")
