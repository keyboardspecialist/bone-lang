# `sol build` writes a module that `sol run` runs as built: the same exit
# status, output and diagnostics as `sol run --wasm` on its program.
# Required: SOL_EXECUTABLE, FIXTURE_DIR, TEST_DIR.

file(REMOVE_RECURSE "${TEST_DIR}")
file(MAKE_DIRECTORY "${TEST_DIR}")

function(sol name)
    execute_process(COMMAND "${SOL_EXECUTABLE}" ${ARGN}
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    set("${name}_result" "${result}" PARENT_SCOPE)
    set("${name}_output" "${output}" PARENT_SCOPE)
    set("${name}_error" "${error}" PARENT_SCOPE)
endfunction()

function(expect_same name program module)
    sol(source run --wasm ${ARGN} "${program}")
    sol(built run ${ARGN} "${module}")
    if(NOT source_result STREQUAL built_result OR NOT source_output STREQUAL built_output
        OR NOT source_error STREQUAL built_error)
        message(FATAL_ERROR "${name}: the module differs from its program:\n"
            "${source_result} ${source_output}${source_error}\n"
            "${built_result} ${built_output}${built_error}")
    endif()
endfunction()

foreach(fixture console.sol exit_42.sol exit_256.sol panic.sol package)
    set(module "${TEST_DIR}/${fixture}.wasm")
    sol(build build "${FIXTURE_DIR}/${fixture}" -o "${module}")
    if(NOT build_result EQUAL 0)
        message(FATAL_ERROR "build ${fixture}: ${build_output}${build_error}")
    endif()
    expect_same(${fixture} "${FIXTURE_DIR}/${fixture}" "${module}")
    expect_same(${fixture}_json "${FIXTURE_DIR}/${fixture}" "${module}"
        --diagnostic-format=json)
endforeach()

# Arguments and limits apply to a built module as to its program.
set(module "${TEST_DIR}/arguments.wasm")
sol(build build "${FIXTURE_DIR}/arguments.sol" -o "${module}")
foreach(arguments "first;second;third" "other")
    sol(source run --wasm "${FIXTURE_DIR}/arguments.sol" -- ${arguments})
    sol(built run "${module}" -- ${arguments})
    if(NOT source_result STREQUAL built_result OR NOT source_output STREQUAL built_output)
        message(FATAL_ERROR "arguments '${arguments}': ${source_result} ${built_result}")
    endif()
endforeach()
set(module "${TEST_DIR}/deep_recursion.wasm")
sol(build build "${FIXTURE_DIR}/deep_recursion.sol" -o "${module}")
expect_same(depth_limit "${FIXTURE_DIR}/deep_recursion.sol" "${module}" --max-depth=50)

# A file that is not a module `sol build` wrote is refused before anything runs.
file(WRITE "${TEST_DIR}/text.wasm" "not a module\n")
sol(text run "${TEST_DIR}/text.wasm")
if(NOT text_result EQUAL 1
    OR NOT text_error MATCHES "text.wasm: the file is not a WebAssembly module")
    message(FATAL_ERROR "non-module: ${text_result} ${text_output}${text_error}")
endif()
sol(text_json run --diagnostic-format=json "${TEST_DIR}/text.wasm")
if(NOT text_json_result EQUAL 1 OR NOT text_json_output MATCHES "\"kind\":\"load\"")
    message(FATAL_ERROR "non-module json: ${text_json_output}${text_json_error}")
endif()
sol(missing run "${TEST_DIR}/missing.wasm")
if(NOT missing_result EQUAL 1 OR NOT missing_error MATCHES "cannot read the module")
    message(FATAL_ERROR "missing module: ${missing_result} ${missing_error}")
endif()
