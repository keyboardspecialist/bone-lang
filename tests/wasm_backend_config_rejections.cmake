# Configuring rejects a build without Wasmtime, a missing Wasmtime root and a
# wrong Wasmtime version. Each case configures the project against fake
# installation roots and expects configuration to fail with a specific message.
if(NOT DEFINED BONE_SOURCE_DIR OR NOT DEFINED BONE_CMAKE_GENERATOR
    OR NOT DEFINED BONE_SHARED_LIBRARY_PREFIX
    OR NOT DEFINED BONE_SHARED_LIBRARY_SUFFIX OR NOT DEFINED TEST_DIR)
    message(FATAL_ERROR "Wasm backend rejection test is missing its configured inputs")
endif()

function(write_wasmtime root major minor patch)
    file(MAKE_DIRECTORY "${root}/include" "${root}/lib")
    file(WRITE "${root}/include/wasmtime.h"
        "#define WASMTIME_VERSION \"${major}.${minor}.${patch}\"\n"
        "#define WASMTIME_VERSION_MAJOR ${major}\n"
        "#define WASMTIME_VERSION_MINOR ${minor}\n"
        "#define WASMTIME_VERSION_PATCH ${patch}\n")
    file(WRITE "${root}/include/wasm.h" "/* test fixture */\n")
    file(WRITE "${root}/lib/${BONE_SHARED_LIBRARY_PREFIX}wasmtime${BONE_SHARED_LIBRARY_SUFFIX}" "")
endfunction()

function(expect_rejection name wasmtime_root required_text)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -S "${BONE_SOURCE_DIR}" -B "${TEST_DIR}/${name}-build"
            -G "${BONE_CMAKE_GENERATOR}"
            -DBONE_WASMTIME_ROOT=${wasmtime_root}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE errors
    )
    if(result EQUAL 0)
        message(FATAL_ERROR "${name}: configuration unexpectedly succeeded")
    endif()
    string(FIND "${output}\n${errors}" "${required_text}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR
            "${name}: missing required diagnostic '${required_text}':\n${output}\n${errors}")
    endif()
endfunction()

file(REMOVE_RECURSE "${TEST_DIR}")
file(MAKE_DIRECTORY "${TEST_DIR}")

set(wasmtime_wrong "${TEST_DIR}/wasmtime-wrong")
write_wasmtime("${wasmtime_wrong}" 49 0 0)

expect_rejection(no_wasmtime "" "Bone needs Wasmtime 49.0.1: set BONE_WASMTIME_ROOT")
expect_rejection(missing_wasmtime "${TEST_DIR}/missing-wasmtime" "BONE_WASMTIME_ROOT")
expect_rejection(wrong_wasmtime "${wasmtime_wrong}" "requires Wasmtime 49.0.1")
