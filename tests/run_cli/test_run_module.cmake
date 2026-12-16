# `bone build` writes a module that `bone run` runs as built: the same exit
# status, output and diagnostics as `bone run --wasm` on its program, without
# the program's source.
# Required: BONE_EXECUTABLE, FIXTURE_DIR, TEST_DIR.

file(REMOVE_RECURSE "${TEST_DIR}")
file(MAKE_DIRECTORY "${TEST_DIR}")

function(bone name)
    execute_process(COMMAND "${BONE_EXECUTABLE}" ${ARGN}
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    set("${name}_result" "${result}" PARENT_SCOPE)
    set("${name}_output" "${output}" PARENT_SCOPE)
    set("${name}_error" "${error}" PARENT_SCOPE)
endfunction()

function(expect_same name program module)
    bone(source run --wasm ${ARGN} "${program}")
    bone(built run ${ARGN} "${module}")
    if(NOT source_result STREQUAL built_result OR NOT source_output STREQUAL built_output
        OR NOT source_error STREQUAL built_error)
        message(FATAL_ERROR "${name}: the module differs from its program:\n"
            "${source_result} ${source_output}${source_error}\n"
            "${built_result} ${built_output}${built_error}")
    endif()
    set(built_result "${built_result}" PARENT_SCOPE)
    set(built_output "${built_output}" PARENT_SCOPE)
endfunction()

foreach(fixture console.bone exit_42.bone exit_256.bone panic.bone package)
    set(module "${TEST_DIR}/${fixture}.wasm")
    bone(build build "${FIXTURE_DIR}/${fixture}" -o "${module}")
    if(NOT build_result EQUAL 0)
        message(FATAL_ERROR "build ${fixture}: ${build_output}${build_error}")
    endif()
    expect_same(${fixture} "${FIXTURE_DIR}/${fixture}" "${module}")
    expect_same(${fixture}_json "${FIXTURE_DIR}/${fixture}" "${module}"
        --diagnostic-format=json)
endforeach()

# Arguments and limits apply to a built module as to its program.
set(module "${TEST_DIR}/arguments.wasm")
bone(build build "${FIXTURE_DIR}/arguments.bone" -o "${module}")
foreach(arguments "first;second;third" "other")
    bone(source run --wasm "${FIXTURE_DIR}/arguments.bone" -- ${arguments})
    bone(built run "${module}" -- ${arguments})
    if(NOT source_result STREQUAL built_result OR NOT source_output STREQUAL built_output)
        message(FATAL_ERROR "arguments '${arguments}': ${source_result} ${built_result}")
    endif()
endforeach()
set(module "${TEST_DIR}/deep_recursion.wasm")
bone(build build "${FIXTURE_DIR}/deep_recursion.bone" -o "${module}")
expect_same(depth_limit "${FIXTURE_DIR}/deep_recursion.bone" "${module}" --max-depth=50)

# Directory roots are bound to a module's entry point by parameter name.
set(module "${TEST_DIR}/files.wasm")
bone(build build "${FIXTURE_DIR}/files.bone" -o "${module}")
file(MAKE_DIRECTORY "${TEST_DIR}/files/source" "${TEST_DIR}/files/out")
file(WRITE "${TEST_DIR}/files/source/in.txt" "copied\n")
set(roots "--dir=out=${TEST_DIR}/files/out" "--dir=source=${TEST_DIR}/files/source")
expect_same(files "${FIXTURE_DIR}/files.bone" "${module}" ${roots})
file(READ "${TEST_DIR}/files/out/out.txt" written)
if(NOT build_result EQUAL 0 OR NOT built_output STREQUAL "copied\n"
    OR NOT written STREQUAL "copied\n")
    message(FATAL_ERROR "files module: ${build_error}${built_output}${built_error}")
endif()
expect_same(files_missing "${FIXTURE_DIR}/files.bone" "${module}"
    "--dir=source=${TEST_DIR}/files/source")
expect_same(files_missing_json "${FIXTURE_DIR}/files.bone" "${module}"
    --diagnostic-format=json "--dir=source=${TEST_DIR}/files/source")
if(NOT built_result EQUAL 2 OR NOT built_output MATCHES "no --dir for the parameter 'out")
    message(FATAL_ERROR "files module without a root: ${built_result} ${built_output}")
endif()
if(UNIX)
    execute_process(COMMAND dd if=/dev/null "of=${TEST_DIR}/files/source/large" bs=1
        seek=67108865 OUTPUT_QUIET ERROR_QUIET)
    expect_same(files_large "${FIXTURE_DIR}/files.bone" "${module}" ${roots}
        --config=name=large)
    if(NOT built_result EQUAL 3 OR NOT built_output STREQUAL "too_large(large)\n")
        message(FATAL_ERROR "files module too_large: ${built_result} ${built_output}")
    endif()
endif()

# The module describes itself: it runs, and locates its failures, after its
# program's source is gone, and it does not carry that source.
file(COPY "${FIXTURE_DIR}/panic.bone" DESTINATION "${TEST_DIR}/gone")
bone(source run --wasm "${TEST_DIR}/gone/panic.bone")
set(module "${TEST_DIR}/gone.wasm")
bone(build build "${TEST_DIR}/gone/panic.bone" -o "${module}")
file(REMOVE_RECURSE "${TEST_DIR}/gone")
bone(built run "${module}")
if(NOT build_result EQUAL 0 OR NOT source_result STREQUAL built_result
    OR NOT source_error STREQUAL built_error OR NOT built_error MATCHES "panic.bone:[0-9]+:[0-9]+")
    message(FATAL_ERROR "module without its source: ${build_error}\n"
        "${source_result} ${source_error}\n${built_result} ${built_error}")
endif()
file(READ "${module}" module_hex HEX)
file(READ "${FIXTURE_DIR}/panic.bone" source_hex HEX)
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
bone(build build "${package}" -o "${module}")
bone(sum_source run --wasm "${package}" -- 150 250)
bone(overflow_source run --wasm "${package}" -- 9223372036854775807 1)
file(REMOVE_RECURSE "${TEST_DIR}/gone")
bone(sum_built run "${module}" -- 150 250)
bone(overflow_built run "${module}" -- 9223372036854775807 1)
if(NOT build_result EQUAL 0 OR NOT sum_source_result EQUAL 0
    OR NOT sum_source_output STREQUAL sum_built_output
    OR NOT sum_source_result STREQUAL sum_built_result
    OR NOT overflow_source_error STREQUAL overflow_built_error
    OR NOT overflow_built_error MATCHES "money/coin.bone:[0-9]+:[0-9]+")
    message(FATAL_ERROR "package module without its sources: ${build_error}\n"
        "${sum_source_result} ${sum_source_output}${overflow_source_error}\n"
        "${sum_built_result} ${sum_built_output}${overflow_built_error}")
endif()

# An entry point that takes a capability no host supplies does not build.
bone(unsupported build "${FIXTURE_DIR}/unsupported.bone" -o "${TEST_DIR}/unsupported.wasm")
if(NOT unsupported_result EQUAL 1 OR EXISTS "${TEST_DIR}/unsupported.wasm"
    OR NOT unsupported_error MATCHES
        "the host supplies only the capabilities Console, ErrorConsole, Configuration, ReadDirectory and Directory")
    message(FATAL_ERROR "unsupported capability: ${unsupported_result} ${unsupported_error}")
endif()

# A file that is not a module `bone build` wrote is refused before anything runs.
file(WRITE "${TEST_DIR}/text.wasm" "not a module\n")
bone(text run "${TEST_DIR}/text.wasm")
if(NOT text_result EQUAL 1
    OR NOT text_error MATCHES "text.wasm: the file is not a WebAssembly module")
    message(FATAL_ERROR "non-module: ${text_result} ${text_output}${text_error}")
endif()
bone(text_json run --diagnostic-format=json "${TEST_DIR}/text.wasm")
if(NOT text_json_result EQUAL 1 OR NOT text_json_output MATCHES "\"kind\":\"load\"")
    message(FATAL_ERROR "non-module json: ${text_json_output}${text_json_error}")
endif()
bone(missing run "${TEST_DIR}/missing.wasm")
if(NOT missing_result EQUAL 1 OR NOT missing_error MATCHES "cannot read the module")
    message(FATAL_ERROR "missing module: ${missing_result} ${missing_error}")
endif()

# `bone test --wasm` runs every test in one instance: a test that exhausts
# memory leaves the next test a fresh heap, and churn does not accumulate.
bone(reset test --wasm --max-memory=256 "${FIXTURE_DIR}/memory_reset.bone")
if(NOT reset_result EQUAL 1
    OR NOT reset_output MATCHES "FAIL \"hoard\"[^\n]*memory limit"
    OR NOT reset_output MATCHES "PASS \"churn after\""
    OR NOT reset_output MATCHES "3 tests, 2 passed, 1 failed")
    message(FATAL_ERROR "memory reset: ${reset_result} ${reset_output} ${reset_error}")
endif()
