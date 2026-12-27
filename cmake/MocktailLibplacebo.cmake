# The overlay and its tests must use the same libplacebo release.
include_guard(GLOBAL)

set(MOCKTAIL_LIBPLACEBO_VERSION "7.387.0")
set(MOCKTAIL_LIBPLACEBO_SHA256
    "f9e62d3774a9c4cfd198ec3abaa88294aaade2e31c04d5ab02bcf4abc98b1df5")
set(MOCKTAIL_LIBPLACEBO_ARCHIVE "" CACHE FILEPATH
    "Offline libplacebo source archive (must match the pinned SHA256)")
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBPLACEBO QUIET IMPORTED_TARGET GLOBAL
  "libplacebo=${MOCKTAIL_LIBPLACEBO_VERSION}")

if(LIBPLACEBO_FOUND AND NOT MOCKTAIL_LIBPLACEBO_ARCHIVE)
  add_library(Mocktail::Libplacebo INTERFACE IMPORTED GLOBAL)
  target_link_libraries(Mocktail::Libplacebo INTERFACE PkgConfig::LIBPLACEBO)
  message(STATUS "libplacebo: pinned system release ${LIBPLACEBO_VERSION}")
  return()
endif()

# Do not modify the host's packages. Use a private build when the exact
# release is unavailable; package builders may provide the same archive.
if(CMAKE_CROSSCOMPILING)
  message(FATAL_ERROR "Provide libplacebo ${MOCKTAIL_LIBPLACEBO_VERSION} in the cross sysroot")
endif()
include(ExternalProject)
find_program(MOCKTAIL_MESON_EXECUTABLE meson REQUIRED)
pkg_check_modules(MOCKTAIL_LIBPLACEBO_SHADERC REQUIRED shaderc)
pkg_check_modules(MOCKTAIL_LIBPLACEBO_VULKAN REQUIRED vulkan)

file(READ "${PROJECT_SOURCE_DIR}/config/upstream_dependencies.json" _upstream)
string(JSON _headers_commit GET "${_upstream}" dependencies Vulkan-Headers commit)
string(SUBSTRING "${_headers_commit}" 0 12 _headers_revision)
set(_root "${CMAKE_BINARY_DIR}/_deps/libplacebo-${MOCKTAIL_LIBPLACEBO_VERSION}-${_headers_revision}")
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
set(MOCKTAIL_LIBPLACEBO_PRIVATE TRUE)
message(STATUS "libplacebo: private pinned source release ${MOCKTAIL_LIBPLACEBO_VERSION}")
