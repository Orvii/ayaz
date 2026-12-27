# Copyright 2026 Mocktail Project Authors
# SPDX-License-Identifier: Apache-2.0

# Keep the release amalgamation byte-for-byte intact. The sandboxed build
# replaces only the OS entropy fallback with a narrow host callback.
set(_qjs_source "${CMAKE_CURRENT_SOURCE_DIR}/third_party/quickjs-ng/quickjs-amalgam.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_qjs_source}")
file(SHA256 "${_qjs_source}" _qjs_hash)
if(NOT _qjs_hash STREQUAL "8cbdc99a56bf4443fa5ce62e28b1ab6c1b91f8747d78af288286cfc83c305531")
  message(FATAL_ERROR "QuickJS source changed; review the entropy adapter before updating its pin")
endif()
file(READ "${_qjs_source}" _qjs_text)
string(FIND "${_qjs_text}" "static inline int js__random_bytes(void *buf, size_t len) {" _qjs_start)
string(FIND "${_qjs_text}" "\n#if defined(_WIN32)\nstatic inline int js_exepath(" _qjs_end)
if(_qjs_start LESS 0 OR _qjs_end LESS_EQUAL _qjs_start)
  message(FATAL_ERROR "QuickJS entropy fallback no longer matches the reviewed source")
endif()
string(SUBSTRING "${_qjs_text}" 0 ${_qjs_start} _qjs_before)
string(SUBSTRING "${_qjs_text}" ${_qjs_end} -1 _qjs_after)
set(_qjs_adapter [=[
extern int mocktail_quickjs_entropy(void *, uint8_t *, size_t);
static inline int js__random_bytes(void *buf, size_t len) {
    return mocktail_quickjs_entropy(NULL, buf, len);
}
]=])
set(_qjs_generated "${CMAKE_CURRENT_BINARY_DIR}/generated/quickjs/quickjs-amalgam.c")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated/quickjs")
set(_qjs_content "${_qjs_before}${_qjs_adapter}${_qjs_after}")
# Avoid invalidating the engine object on every no-op configure.
set(_qjs_write TRUE)
if(EXISTS "${_qjs_generated}")
  file(SHA256 "${_qjs_generated}" _qjs_existing_hash)
  string(SHA256 _qjs_generated_hash "${_qjs_content}")
  if(_qjs_existing_hash STREQUAL _qjs_generated_hash)
    set(_qjs_write FALSE)
  endif()
endif()
if(_qjs_write)
  file(WRITE "${_qjs_generated}" "${_qjs_content}")
endif()
unset(_qjs_text)
unset(_qjs_before)
unset(_qjs_after)
unset(_qjs_content)

add_library(mocktail_quickjs_entropy STATIC src/plugins/helper/quickjs_entropy.c)
set_target_properties(mocktail_quickjs_entropy PROPERTIES C_STANDARD 11 C_EXTENSIONS ON)
add_library(qjs STATIC "${_qjs_generated}")
target_link_libraries(qjs PUBLIC mocktail_quickjs_entropy)
