# Configuring the Wasm backend rejects a missing dependency root and a wrong
# Binaryen or Wasmtime version. Each case configures the project against fake
# installation roots and expects configuration to fail with a specific message.
if(NOT DEFINED BONE_SOURCE_DIR OR NOT DEFINED BONE_CMAKE_GENERATOR
    OR NOT DEFINED BONE_SHARED_LIBRARY_PREFIX
    OR NOT DEFINED BONE_SHARED_LIBRARY_SUFFIX OR NOT DEFINED TEST_DIR)
    message(FATAL_ERROR "Wasm backend rejection test is missing its configured inputs")
endif()

function(write_binaryen root version)
    file(MAKE_DIRECTORY "${root}/bin" "${root}/include" "${root}/lib")
    file(WRITE "${root}/include/binaryen-c.h" "/* test fixture */\n")
    file(WRITE "${root}/lib/${BONE_SHARED_LIBRARY_PREFIX}binaryen${BONE_SHARED_LIBRARY_SUFFIX}" "")
    file(WRITE "${root}/bin/wasm-opt"
        "#!/bin/sh\nprintf 'wasm-opt version ${version}\\n'\n")
    execute_process(COMMAND /bin/chmod 755 "${root}/bin/wasm-opt"
        RESULT_VARIABLE chmod_result)
    if(NOT chmod_result EQUAL 0)
        message(FATAL_ERROR "could not make the fake wasm-opt executable")
    endif()
endfunction()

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

function(expect_rejection name binaryen_root wasmtime_root required_text)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -S "${BONE_SOURCE_DIR}" -B "${TEST_DIR}/${name}-build"
            -G "${BONE_CMAKE_GENERATOR}"
            -DBONE_ENABLE_WASM_BACKEND=ON
            -DBONE_BINARYEN_ROOT=${binaryen_root}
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

set(binaryen_good "${TEST_DIR}/binaryen-good")
set(binaryen_wrong "${TEST_DIR}/binaryen-wrong")
set(wasmtime_good "${TEST_DIR}/wasmtime-good")
set(wasmtime_wrong "${TEST_DIR}/wasmtime-wrong")
write_binaryen("${binaryen_good}" 129)
write_binaryen("${binaryen_wrong}" 128)
write_wasmtime("${wasmtime_good}" 49 0 1)
write_wasmtime("${wasmtime_wrong}" 49 0 0)

expect_rejection(missing_binaryen "${TEST_DIR}/missing-binaryen" "${wasmtime_good}"
    "BONE_BINARYEN_ROOT")
expect_rejection(missing_wasmtime "${binaryen_good}" "${TEST_DIR}/missing-wasmtime"
    "BONE_WASMTIME_ROOT")
expect_rejection(wrong_binaryen "${binaryen_wrong}" "${wasmtime_good}"
    "requires Binaryen 129")
expect_rejection(wrong_wasmtime "${binaryen_good}" "${wasmtime_wrong}"
    "requires Wasmtime 49.0.1")
