# Backport upstream 3e24c508 to the verified v7.387.0 source.
# Verify the exact input and output, including on repeated patch steps.
set(_command "${SOURCE_DIR}/src/vulkan/command.c")
file(SHA256 "${_command}" _actual)
set(_before "38b8b065872834921c1e9ce6bc926feb5e46ac9dcd13c604ebae2d22b11d3915")
set(_after "0b8b5e663b5bead9f79bf336123e5e5ce4af23f246d28dc683cd7857eb826ee8")
if(_actual STREQUAL _after)
  return()
endif()
if(NOT _actual STREQUAL _before)
  message(FATAL_ERROR "Unexpected libplacebo command.c; review the backport")
endif()
execute_process(
  COMMAND "${PATCH_EXECUTABLE}" --batch --forward --fuzz=0 -p1
  INPUT_FILE "${PATCH_FILE}"
  WORKING_DIRECTORY "${SOURCE_DIR}"
  RESULT_VARIABLE _status
)
if(NOT _status STREQUAL "0")
  message(FATAL_ERROR "libplacebo stage-mask backport failed: ${_status}")
endif()
file(SHA256 "${_command}" _actual)
if(NOT _actual STREQUAL _after)
  message(FATAL_ERROR "libplacebo backport output hash mismatch")
endif()
