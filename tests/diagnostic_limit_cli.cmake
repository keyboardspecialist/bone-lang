# A compilation that reaches the diagnostic limit (256) reports the
# diagnostics it collected, then names the limit. Covers parse errors in one
# file and across the files of a package (each diagnostic counts once), and
# type errors.

set(limit_message "bone: compilation stopped at a compiler resource limit: diagnostic limit exceeded")
file(REMOVE_RECURSE "${TEST_DIR}")
file(MAKE_DIRECTORY "${TEST_DIR}/package")

function(write_functions path module first count body)
    set(text "module ${module}\n\n")
    math(EXPR last "${first} + ${count} - 1")
    foreach(index RANGE ${first} ${last})
        string(APPEND text "function f${index}() -> Int64 effects { pure } {\n    ${body}\n}\n\n")
    endforeach()
    file(WRITE "${path}" "${text}")
endfunction()

write_functions("${TEST_DIR}/parse.bone" limit.parse 0 300 "return 1 +")
write_functions("${TEST_DIR}/type.bone" limit.typing 0 300 "return true")
write_functions("${TEST_DIR}/package/a.bone" limit.package 0 150 "return 1 +")
write_functions("${TEST_DIR}/package/b.bone" limit.package 150 150 "return 1 +")
# 200 parse errors stay under the limit and are all reported.
write_functions("${TEST_DIR}/under.bone" limit.under 0 200 "return 1 +")

function(expect_limit name expected_code)
    execute_process(
        COMMAND "${BONE_EXECUTABLE}" ${ARGN}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    if(NOT result EQUAL 1)
        message(FATAL_ERROR "${name}: expected exit status 1, got ${result}: ${error}")
    endif()
    string(REGEX MATCHALL "error\\[${expected_code}\\]" diagnostics "${error}")
    list(LENGTH diagnostics count)
    if(NOT count EQUAL 256)
        message(FATAL_ERROR "${name}: expected 256 ${expected_code} diagnostics, got ${count}:\n${error}")
    endif()
    string(FIND "${error}" "${limit_message}\n" position)
    string(LENGTH "${error}" length)
    string(LENGTH "${limit_message}\n" message_length)
    math(EXPR expected_position "${length} - ${message_length}")
    if(NOT position EQUAL expected_position)
        message(FATAL_ERROR "${name}: expected the limit message last, got:\n${error}")
    endif()
endfunction()

expect_limit(check_parse BONE-PARSE-011 check "${TEST_DIR}/parse.bone")
expect_limit(run_parse BONE-PARSE-011 run "${TEST_DIR}/parse.bone")
expect_limit(check_package BONE-PARSE-011 check "${TEST_DIR}/package")
expect_limit(check_type BONE-TYPE-004 check "${TEST_DIR}/type.bone")
if(WASM_ENABLED)
    expect_limit(run_wasm_parse BONE-PARSE-011 run --wasm "${TEST_DIR}/parse.bone")
    expect_limit(build_parse BONE-PARSE-011 build "${TEST_DIR}/parse.bone" -o "${TEST_DIR}/parse.wasm")
    expect_limit(build_type BONE-TYPE-004 build "${TEST_DIR}/type.bone" -o "${TEST_DIR}/type.wasm")
endif()

execute_process(
    COMMAND "${BONE_EXECUTABLE}" check "${TEST_DIR}/under.bone"
    RESULT_VARIABLE result
    ERROR_VARIABLE error
)
string(REGEX MATCHALL "error\\[BONE-PARSE-011\\]" diagnostics "${error}")
list(LENGTH diagnostics count)
if(NOT result EQUAL 1 OR NOT count EQUAL 200 OR error MATCHES "resource limit")
    message(FATAL_ERROR "under: expected all 200 diagnostics and no limit, got ${result}:\n${error}")
endif()

# JSON: the diagnostics array, then the limit as a CLI error object.
execute_process(
    COMMAND "${BONE_EXECUTABLE}" check --diagnostic-format=json "${TEST_DIR}/parse.bone"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
)
string(REGEX MATCHALL "\"code\":\"BONE-PARSE-011\"" diagnostics "${output}")
list(LENGTH diagnostics count)
if(NOT result EQUAL 1 OR NOT error STREQUAL "" OR NOT count EQUAL 256
    OR NOT output MATCHES "^\\[.*\\]\n{\"schema\":\"bone.cli-error/1\",\"kind\":\"infrastructure\",\"message\":\"compilation stopped at a compiler resource limit: diagnostic limit exceeded\",[^\n]*}\n$")
    message(FATAL_ERROR "json: expected 256 diagnostics then the limit, got ${result} (${count}):\n${output}${error}")
endif()
