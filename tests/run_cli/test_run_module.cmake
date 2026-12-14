# `sol build` writes a module that `sol run` runs as built: the same exit
# status, output and diagnostics as `sol run --wasm` on its program, without
# the program's source.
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

# The module describes itself: it runs, and locates its failures, after its
# program's source is gone, and it does not carry that source.
file(COPY "${FIXTURE_DIR}/panic.sol" DESTINATION "${TEST_DIR}/gone")
sol(source run --wasm "${TEST_DIR}/gone/panic.sol")
set(module "${TEST_DIR}/gone.wasm")
sol(build build "${TEST_DIR}/gone/panic.sol" -o "${module}")
file(REMOVE_RECURSE "${TEST_DIR}/gone")
sol(built run "${module}")
if(NOT build_result EQUAL 0 OR NOT source_result STREQUAL built_result
    OR NOT source_error STREQUAL built_error OR NOT built_error MATCHES "panic.sol:[0-9]+:[0-9]+")
    message(FATAL_ERROR "module without its source: ${build_error}\n"
        "${source_result} ${source_error}\n${built_result} ${built_error}")
endif()
file(READ "${module}" module_hex HEX)
file(READ "${FIXTURE_DIR}/panic.sol" source_hex HEX)
string(SUBSTRING "${source_hex}" 0 80 source_start)
string(FIND "${module_hex}" "${source_start}" found)
if(NOT found EQUAL -1)
    message(FATAL_ERROR "the module carries its program's source")
endif()

# The same for a package with dependencies: neither the root's nor a
# dependency's source is read when the module runs, and a failure in a
# dependency is still located in its file.
file(COPY "${FIXTURE_DIR}/../programs/package_dependencies" DESTINATION "${TEST_DIR}/gone")
set(package "${TEST_DIR}/gone/package_dependencies")
set(module "${TEST_DIR}/dependencies.wasm")
sol(build build "${package}" -o "${module}")
sol(sum_source run --wasm "${package}" -- 150 250)
sol(overflow_source run --wasm "${package}" -- 9223372036854775807 1)
file(REMOVE_RECURSE "${TEST_DIR}/gone")
sol(sum_built run "${module}" -- 150 250)
sol(overflow_built run "${module}" -- 9223372036854775807 1)
if(NOT build_result EQUAL 0 OR NOT sum_source_result EQUAL 0
    OR NOT sum_source_output STREQUAL sum_built_output
    OR NOT sum_source_result STREQUAL sum_built_result
    OR NOT overflow_source_error STREQUAL overflow_built_error
    OR NOT overflow_built_error MATCHES "money/coin.sol:[0-9]+:[0-9]+")
    message(FATAL_ERROR "package module without its sources: ${build_error}\n"
        "${sum_source_result} ${sum_source_output}${overflow_source_error}\n"
        "${sum_built_result} ${sum_built_output}${overflow_built_error}")
endif()

# An entry point that takes a capability no host supplies does not build.
sol(unsupported build "${FIXTURE_DIR}/unsupported.sol" -o "${TEST_DIR}/unsupported.wasm")
if(NOT unsupported_result EQUAL 1 OR EXISTS "${TEST_DIR}/unsupported.wasm"
    OR NOT unsupported_error MATCHES
        "the host supplies only the capabilities Console and Configuration")
    message(FATAL_ERROR "unsupported capability: ${unsupported_result} ${unsupported_error}")
endif()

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
