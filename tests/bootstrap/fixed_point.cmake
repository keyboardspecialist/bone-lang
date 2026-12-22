# The fixed point (docs/design/bone-wasm-backend.md, section 7): the
# compiler `bone` embeds, E, builds compiler/ into C with `bone build`, from
# the source directory as each stage reads it, and C must equal B, which A
# builds, byte for byte.
foreach(input BONE_EXECUTABLE SOURCE_DIR STAGE_B WORK_DIR)
    if(NOT DEFINED ${input})
        message(FATAL_ERROR "fixed_point.cmake needs ${input}")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
execute_process(
    COMMAND "${BONE_EXECUTABLE}" build compiler -o "${WORK_DIR}/c.wasm"
    WORKING_DIRECTORY "${SOURCE_DIR}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE errors)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "bone build compiler failed (exit ${result}):\n${output}${errors}")
endif()
file(SHA256 "${STAGE_B}" b)
file(SHA256 "${WORK_DIR}/c.wasm" c)
file(SIZE "${STAGE_B}" b_size)
file(SIZE "${WORK_DIR}/c.wasm" c_size)
if(NOT b STREQUAL c)
    message(FATAL_ERROR "B (${b_size} bytes) and C (${c_size} bytes) differ, so the compiler "
        "is not at a fixed point: B is ${STAGE_B}, C is ${WORK_DIR}/c.wasm")
endif()
message(STATUS "B = C: ${b_size} bytes")
file(REMOVE_RECURSE "${WORK_DIR}")
