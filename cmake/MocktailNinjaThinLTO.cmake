# Explicit development/CI profile; do not change packaging or Debug defaults.
option(MOCKTAIL_NINJA_THINLTO "Enable Clang ThinLTO + O3 for Ninja Release" OFF)
set(MOCKTAIL_NINJA_THINLTO_ACTIVE OFF CACHE INTERNAL "Effective ThinLTO state" FORCE)
if(NOT MOCKTAIL_NINJA_THINLTO)
  return()
endif()

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR
   NOT CMAKE_GENERATOR STREQUAL "Ninja" OR
   NOT CMAKE_BUILD_TYPE STREQUAL "Release" OR
   NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
  message(FATAL_ERROR "MOCKTAIL_NINJA_THINLTO requires Linux, Ninja, Release and Clang")
endif()

# Some bundled dependencies enable C after the top-level CXX project.
enable_language(C)
if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
  message(FATAL_ERROR "MOCKTAIL_NINJA_THINLTO also requires a Clang C compiler")
endif()
include(ProcessorCount)
ProcessorCount(mocktail_available_cpus)
set(MOCKTAIL_NINJA_THINLTO_CPUS "${mocktail_available_cpus}" CACHE INTERNAL "Available logical CPUs at configure time" FORCE)
if(mocktail_available_cpus LESS 4)
  message(STATUS "ThinLTO disabled: ${mocktail_available_cpus} available logical CPUs (requires 4)")
  add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:-O3>")
  return()
endif()

include(CheckCXXSourceCompiles)
include(CMakePushCheckState)
cmake_push_check_state(RESET)
set(CMAKE_REQUIRED_FLAGS "-O3 -flto=thin")
set(CMAKE_REQUIRED_LINK_OPTIONS "-flto=thin;-fuse-ld=lld")
check_cxx_source_compiles("int main() { return 0; }" MOCKTAIL_THINLTO_LINKS)
cmake_pop_check_state()
if(NOT MOCKTAIL_THINLTO_LINKS)
  message(FATAL_ERROR "Clang/LLD ThinLTO compile/link probe failed")
endif()

add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:-O3;-flto=thin>")
add_link_options(-O3 -flto=thin -fuse-ld=lld
  "LINKER:--thinlto-cache-dir=${CMAKE_BINARY_DIR}/thinlto-cache"
  "LINKER:--thinlto-cache-policy=cache_size_bytes=1g")
set(MOCKTAIL_NINJA_THINLTO_ACTIVE ON CACHE INTERNAL "Effective ThinLTO state" FORCE)
message(STATUS "Ninja Release profile: Clang -O3 ThinLTO, LLD")
