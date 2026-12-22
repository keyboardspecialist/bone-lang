function(run_case name expected)
    execute_process(
        COMMAND "${BONE_EXECUTABLE}" run ${ARGN}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    if(NOT result EQUAL expected)
        message(FATAL_ERROR "${name}: exit ${result}, expected ${expected}\n${output}${error}")
    endif()
    set("${name}_output" "${output}" PARENT_SCOPE)
    set("${name}_error" "${error}" PARENT_SCOPE)
endfunction()

run_case(unit 0 "${FIXTURE_DIR}/unit.bone")
if(NOT unit_output STREQUAL "" OR NOT unit_error STREQUAL "")
    message(FATAL_ERROR "unit output mismatch: ${unit_output}${unit_error}")
endif()

run_case(exit_42 42 "${FIXTURE_DIR}/exit_42.bone")
run_case(exit_256 1 "${FIXTURE_DIR}/exit_256.bone")
if(NOT exit_256_error MATCHES "BONE-RUN-002")
    message(FATAL_ERROR "exit boundary mismatch: ${exit_256_output}${exit_256_error}")
endif()
run_case(exit_negative 1 "${FIXTURE_DIR}/exit_negative.bone")
if(NOT exit_negative_error MATCHES "BONE-RUN-002")
    message(FATAL_ERROR "negative exit boundary mismatch")
endif()

run_case(console 0 "${FIXTURE_DIR}/console.bone")
if(NOT console_output STREQUAL "hello world\n" OR NOT console_error STREQUAL "")
    message(FATAL_ERROR "console mismatch: ${console_output}${console_error}")
endif()

run_case(arguments 2 "${FIXTURE_DIR}/arguments.bone" -- first second)
run_case(arguments_empty 100 "${FIXTURE_DIR}/arguments.bone")
run_case(arguments_count 3 "${FIXTURE_DIR}/arguments_count.bone" -- one two three)
run_case(configuration 7 --config=mode=test "${FIXTURE_DIR}/configuration.bone")
run_case(configuration_missing 1 "${FIXTURE_DIR}/configuration.bone")
run_case(configuration_empty 1 --config=mode= "${FIXTURE_DIR}/configuration.bone")
run_case(dashed_argument 100 "${FIXTURE_DIR}/arguments.bone" -- --bad)

run_case(no_entry 1 "${FIXTURE_DIR}/no_entry.bone")
if(NOT no_entry_error MATCHES "BONE-RUN-001")
    message(FATAL_ERROR "missing entry mismatch: ${no_entry_output}${no_entry_error}")
endif()

run_case(panic 1 "${FIXTURE_DIR}/panic.bone")
if(NOT panic_error MATCHES "BONE-RUNTIME-PANIC" OR NOT panic_error MATCHES "boom")
    message(FATAL_ERROR "panic mismatch: ${panic_output}${panic_error}")
endif()

run_case(contract_failure 1 "${FIXTURE_DIR}/contract_failure.bone")
if(NOT contract_failure_error MATCHES "BONE-RUNTIME-REQUIRE-VIOLATION"
    OR NOT contract_failure_error MATCHES "requires contract was not satisfied")
    message(FATAL_ERROR "contract failure mismatch: ${contract_failure_output}${contract_failure_error}")
endif()

run_case(unsupported 1 "${FIXTURE_DIR}/unsupported.bone")
if(NOT unsupported_output STREQUAL "" OR NOT unsupported_error MATCHES "BONE-RUN-003")
    message(FATAL_ERROR "unsupported host mismatch: ${unsupported_output}${unsupported_error}")
endif()

run_case(package 9 "${FIXTURE_DIR}/package")

run_case(json_console 0 --diagnostic-format=json "${FIXTURE_DIR}/console.bone")
if(NOT json_console_output MATCHES "\"schema\":\"bone.run-result\""
    OR NOT json_console_output MATCHES "\"outcome\":\"returned\""
    OR NOT json_console_output MATCHES "\"data\":\"aGVsbG8gd29ybGQK\"")
    message(FATAL_ERROR "JSON console mismatch: ${json_console_output}${json_console_error}")
endif()

run_case(json_exit 42 --diagnostic-format=json "${FIXTURE_DIR}/exit_42.bone")
if(NOT json_exit_output MATCHES "\"outcome\":\"returned\""
    OR NOT json_exit_output MATCHES "\"exit_status\":42")
    message(FATAL_ERROR "JSON nonzero return mismatch: ${json_exit_output}${json_exit_error}")
endif()

run_case(json_one 0 --diagnostic-format=json "${FIXTURE_DIR}/console_one.bone")
if(NOT json_one_output MATCHES "\"data\":\"YQ==\"")
    message(FATAL_ERROR "one-byte base64 mismatch: ${json_one_output}")
endif()
run_case(json_two 0 --diagnostic-format=json "${FIXTURE_DIR}/console_two.bone")
if(NOT json_two_output MATCHES "\"data\":\"YWI=\"")
    message(FATAL_ERROR "two-byte base64 mismatch: ${json_two_output}")
endif()

run_case(json_panic 1 --diagnostic-format=json "${FIXTURE_DIR}/panic.bone")
if(NOT json_panic_output MATCHES "\"outcome\":\"runtime_error\""
    OR NOT json_panic_output MATCHES "BONE-RUNTIME-PANIC")
    message(FATAL_ERROR "JSON panic mismatch: ${json_panic_output}${json_panic_error}")
endif()

run_case(json_contract_failure 1 --diagnostic-format=json "${FIXTURE_DIR}/contract_failure.bone")
if(NOT json_contract_failure_output MATCHES "BONE-RUNTIME-REQUIRE-VIOLATION")
    message(FATAL_ERROR "JSON contract failure mismatch: ${json_contract_failure_output}${json_contract_failure_error}")
endif()

run_case(json_no_entry 1 --diagnostic-format=json "${FIXTURE_DIR}/no_entry.bone")
if(NOT json_no_entry_output MATCHES "application_boundary_error"
    OR NOT json_no_entry_output MATCHES "BONE-RUN-001")
    message(FATAL_ERROR "JSON missing entry mismatch: ${json_no_entry_output}${json_no_entry_error}")
endif()

run_case(compile_failure 1 "${FIXTURE_DIR}/compile_failure.bone")
if(NOT compile_failure_error MATCHES "BONE-TYPE-004")
    message(FATAL_ERROR "compile failure mismatch: ${compile_failure_output}${compile_failure_error}")
endif()

run_case(json_compile_failure 1 --diagnostic-format=json "${FIXTURE_DIR}/compile_failure.bone")
if(NOT json_compile_failure_output MATCHES "bone.diagnostic/1"
    OR json_compile_failure_output MATCHES "bone.run-result")
    message(FATAL_ERROR "JSON compile failure mismatch: ${json_compile_failure_output}${json_compile_failure_error}")
endif()

run_case(duplicate_config 2 --config=mode=a --config=mode=b "${FIXTURE_DIR}/unit.bone")
if(NOT duplicate_config_error MATCHES "duplicate")
    message(FATAL_ERROR "duplicate config usage mismatch")
endif()

run_case(unknown_option 2 --bad "${FIXTURE_DIR}/unit.bone")
if(NOT unknown_option_error MATCHES "unknown option")
    message(FATAL_ERROR "unknown option mismatch")
endif()
run_case(malformed_config 2 --config==value "${FIXTURE_DIR}/unit.bone")
if(NOT malformed_config_error MATCHES "non-empty KEY=VALUE")
    message(FATAL_ERROR "malformed config mismatch")
endif()
run_case(early_delimiter 2 -- "${FIXTURE_DIR}/unit.bone")
if(NOT early_delimiter_error MATCHES "requires a source path")
    message(FATAL_ERROR "early delimiter mismatch")
endif()
run_case(extra_operand 2 "${FIXTURE_DIR}/unit.bone" "${FIXTURE_DIR}/exit_42.bone")
if(NOT extra_operand_error MATCHES "accepts one source")
    message(FATAL_ERROR "extra operand mismatch")
endif()

run_case(missing_path 1 "${FIXTURE_DIR}/missing.bone")
if(NOT missing_path_error MATCHES "cannot inspect" OR NOT missing_path_output STREQUAL "")
    message(FATAL_ERROR "missing path mismatch: ${missing_path_output}${missing_path_error}")
endif()

# Runtime errors name file:line:column, and execution budgets are generous by
# default and explicit on request.
run_case(long_loop 0 "${FIXTURE_DIR}/long_loop.bone")
if(NOT long_loop_output STREQUAL "" OR NOT long_loop_error STREQUAL "")
    message(FATAL_ERROR "default step budget mismatch: ${long_loop_output}${long_loop_error}")
endif()
run_case(long_loop_limited 1 --max-steps=16000 "${FIXTURE_DIR}/long_loop.bone")
run_case(long_loop_limited_json 1 --diagnostic-format=json --max-steps=16000 "${FIXTURE_DIR}/long_loop.bone")
if(NOT long_loop_limited_output STREQUAL ""
    OR NOT long_loop_limited_error STREQUAL "bone: runtime error [BONE-RUNTIME-STEP-LIMIT] ${FIXTURE_DIR}/long_loop.bone:3:1: step limit exceeded\n"
    OR NOT long_loop_limited_json_error STREQUAL ""
    OR NOT long_loop_limited_json_output MATCHES "\"code\":\"BONE-RUNTIME-STEP-LIMIT\""
    OR NOT long_loop_limited_json_output MATCHES "\"offset\":[0-9]+}}\n$")
    message(FATAL_ERROR "step limit location mismatch: ${long_loop_limited_output}${long_loop_limited_error}${long_loop_limited_json_output}")
endif()
run_case(long_loop_exact 0 --max-steps=16000000 --max-depth=1 "${FIXTURE_DIR}/long_loop.bone")
run_case(deep_recursion 0 "${FIXTURE_DIR}/deep_recursion.bone")
if(NOT deep_recursion_output STREQUAL "" OR NOT deep_recursion_error STREQUAL "")
    message(FATAL_ERROR "default call depth mismatch: ${deep_recursion_output}${deep_recursion_error}")
endif()
run_case(deep_recursion_limited 1 --max-depth=100 "${FIXTURE_DIR}/deep_recursion.bone")
if(NOT deep_recursion_limited_error STREQUAL "bone: runtime error [BONE-RUNTIME-CALL-DEPTH-LIMIT] ${FIXTURE_DIR}/deep_recursion.bone:4:47: call depth limit exceeded\n")
    message(FATAL_ERROR "call depth limit mismatch: ${deep_recursion_limited_error}")
endif()
run_case(deep_recursion_raised 0 --max-depth=20000 "${FIXTURE_DIR}/deep_recursion.bone")
foreach(invalid IN ITEMS "--max-steps=" "--max-steps=0" "--max-steps=-1" "--max-steps=1x"
        "--max-steps=1_000" "--max-steps=99999999999999999999999"
        "--max-steps=9223372036854775808" "--max-steps=18446744073709551615" "--max-depth="
        "--max-depth=0" "--max-depth=1000001" "--max-depth=ten" "--max-memory="
        "--max-memory=0" "--max-memory=4097" "--max-memory=256MiB" "--max-memory=-1")
    run_case(invalid_limit 2 "${invalid}" "${FIXTURE_DIR}/long_loop.bone")
    if(NOT invalid_limit_output STREQUAL "" OR NOT invalid_limit_error MATCHES "^bone: --max-(steps|depth|memory) requires ")
        message(FATAL_ERROR "invalid limit accepted or wrong streams: '${invalid}' ${invalid_limit_output}${invalid_limit_error}")
    endif()
endforeach()
# The step limit is from 1 through 2^63 - 1.
run_case(largest_step_limit 0 --max-steps=9223372036854775807 "${FIXTURE_DIR}/long_loop.bone")
run_case(step_limit_too_large 2 --max-steps=9223372036854775808 "${FIXTURE_DIR}/long_loop.bone")
if(NOT step_limit_too_large_error STREQUAL
        "bone: --max-steps requires a decimal step count from 1 through 9223372036854775807\n")
    message(FATAL_ERROR "step limit too large: ${step_limit_too_large_error}")
endif()
run_case(limit_as_argument 3 "${FIXTURE_DIR}/arguments_count.bone" -- --max-steps=1 --max-depth=1 last)
function(test_case name expected)
    execute_process(COMMAND "${BONE_EXECUTABLE}" test ${ARGN}
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT result EQUAL expected)
        message(FATAL_ERROR "${name}: exit ${result}, expected ${expected}\n${output}${error}")
    endif()
    set("${name}_output" "${output}" PARENT_SCOPE)
endfunction()
test_case(test_depth_default 0 "${FIXTURE_DIR}/deep_recursion.bone")
test_case(test_depth_limited 1 --max-depth=100 "${FIXTURE_DIR}/deep_recursion.bone")
test_case(test_steps_limited 1 --max-steps=800 "${FIXTURE_DIR}/deep_recursion.bone")
test_case(test_limit_usage 2 --max-depth=0 "${FIXTURE_DIR}/deep_recursion.bone")
test_case(test_memory_usage 2 --max-memory=0 "${FIXTURE_DIR}/deep_recursion.bone")
if(NOT test_depth_default_output MATCHES "1 test, 1 passed, 0 failed"
    OR NOT test_depth_limited_output MATCHES "deep_recursion.bone:4:47: call depth limit exceeded"
    OR NOT test_steps_limited_output MATCHES "deep_recursion.bone:12:1: step limit exceeded")
    message(FATAL_ERROR "test limits mismatch: ${test_depth_default_output}${test_depth_limited_output}${test_steps_limited_output}")
endif()
foreach(command IN ITEMS check)
    execute_process(COMMAND "${BONE_EXECUTABLE}" "${command}" --max-steps=5 "${FIXTURE_DIR}/long_loop.bone"
        RESULT_VARIABLE limit_scope_result OUTPUT_VARIABLE limit_scope_out ERROR_VARIABLE limit_scope_err)
    if(NOT limit_scope_result EQUAL 2 OR NOT limit_scope_err MATCHES "unknown option")
        message(FATAL_ERROR "${command} accepted an execution limit: ${limit_scope_result} ${limit_scope_out}${limit_scope_err}")
    endif()
endforeach()

# A statement `if` needs no `else`; the formatter neither adds nor requires one.
run_case(if_statement 101 "${FIXTURE_DIR}/if_statement.bone")
file(READ "${FIXTURE_DIR}/if_statement.bone" if_statement_source)
execute_process(COMMAND "${BONE_EXECUTABLE}" fmt --stdout "${FIXTURE_DIR}/if_statement.bone"
    RESULT_VARIABLE if_format_result OUTPUT_VARIABLE if_format_out ERROR_VARIABLE if_format_err)
if(NOT if_format_result EQUAL 0 OR NOT if_format_err STREQUAL ""
    OR NOT if_format_out STREQUAL "${if_statement_source}")
    message(FATAL_ERROR "formatter changed a statement if: ${if_format_result} ${if_format_out}${if_format_err}")
endif()
get_filename_component(life_example "${CMAKE_CURRENT_LIST_DIR}/../../examples/game_of_life" ABSOLUTE)
run_case(game_of_life 0 "${life_example}")
if(NOT game_of_life_error STREQUAL "" OR NOT game_of_life_output STREQUAL
    ".#...\n..#..\n###..\n.....\n.....\n\n.....\n#.#..\n.##..\n.#...\n.....\n\n.....\n..#..\n#.#..\n.##..\n.....\n\n.....\n.#...\n..##.\n.##..\n.....\n\n.....\n..#..\n...#.\n.###.\n.....\n")
    message(FATAL_ERROR "game of life output mismatch: ${game_of_life_output}${game_of_life_error}")
endif()
file(READ "${life_example}/main.bone" life_source)
if(life_source MATCHES "else {[ \t\r\n]*\\(\\)[ \t\r\n]*}")
    message(FATAL_ERROR "game of life still spells out unit else branches")
endif()

# The ledger example: totals from arguments, a limit from configuration, and
# a recovered failure for input that is not name and amount pairs.
get_filename_component(ledger_example "${CMAKE_CURRENT_LIST_DIR}/../../examples/ledger" ABSOLUTE)
run_case(ledger 0 "--config=limit=1000" "${ledger_example}" -- alice 1250 bob -300 alice 400 carol 99)
if(NOT ledger_error STREQUAL "" OR NOT ledger_output STREQUAL
    "alice  16.50  over limit\nbob    -3.00\ncarol   0.99\ntotal 14.49 from 4 entries, 1 over the limit of 10.00\nalphabetical: alice bob carol\n")
    message(FATAL_ERROR "ledger output mismatch: ${ledger_output}${ledger_error}")
endif()
run_case(ledger_unpaired 2 "${ledger_example}" -- alice 1250 bob)
if(NOT ledger_unpaired_error STREQUAL "" OR NOT ledger_unpaired_output STREQUAL
    "error: expected name and amount pairs, but got 3 arguments\n")
    message(FATAL_ERROR "ledger unpaired output mismatch: ${ledger_unpaired_output}${ledger_unpaired_error}")
endif()

# A trait without an implementation is a valid program.
get_filename_component(interface_fixture "${CMAKE_CURRENT_LIST_DIR}/../packages/valid/interfaces/display.bone" ABSOLUTE)
execute_process(COMMAND "${BONE_EXECUTABLE}" check "${interface_fixture}"
    RESULT_VARIABLE trait_result OUTPUT_VARIABLE trait_out ERROR_VARIABLE trait_err)
if(NOT trait_result EQUAL 0 OR NOT trait_err STREQUAL "" OR NOT trait_out MATCHES ": 1 declaration\n$")
    message(FATAL_ERROR "trait without implementation mismatch: ${trait_result} ${trait_out}${trait_err}")
endif()

# Integer literals: separators evaluate, and range errors are source diagnostics.
set(literal_dir "${CMAKE_CURRENT_BINARY_DIR}/run_cli-literals")
file(MAKE_DIRECTORY "${literal_dir}")
file(WRITE "${literal_dir}/separator.bone"
    "module example.separator\n\n@entry\npublic function launch() -> Int64 effects { pure } {\n    return 1_000 - 9_5_8\n}\n")
file(WRITE "${literal_dir}/range.bone"
    "module example.range\n\n@entry\npublic function launch() -> Int64 effects { pure } {\n    return 9223372036854775808\n}\n")
run_case(literal_separator 42 "${literal_dir}/separator.bone")
run_case(literal_range 1 "${literal_dir}/range.bone")
if(NOT literal_range_output STREQUAL ""
    OR NOT literal_range_error STREQUAL "${literal_dir}/range.bone:5:12: error[BONE-TYPE-029]: integer literal is out of range for Int64\n")
    message(FATAL_ERROR "literal range mismatch: ${literal_range_output}${literal_range_error}")
endif()

# The embedded compiler, which `bone check`, `bone run` and `bone test` all
# run, reports a package nested too deep as one that cannot be loaded. It
# does not limit the number of diagnostics.
set(limit_dir "${CMAKE_CURRENT_BINARY_DIR}/run_cli-limits")
file(REMOVE_RECURSE "${limit_dir}")
set(deep_dir "${limit_dir}/deep")
foreach(level RANGE 1 70)
    string(APPEND deep_dir "/d")
endforeach()
file(MAKE_DIRECTORY "${deep_dir}")
file(WRITE "${deep_dir}/main.bone" "module example.deep\n")
string(REPEAT "@1\n" 300 many_errors)
file(WRITE "${limit_dir}/errors.bone" "module example.errors\n${many_errors}\n")
execute_process(COMMAND "${BONE_EXECUTABLE}" check "${limit_dir}/deep"
    RESULT_VARIABLE deep_result OUTPUT_VARIABLE deep_out ERROR_VARIABLE deep_err)
execute_process(COMMAND "${BONE_EXECUTABLE}" check --diagnostic-format=json "${limit_dir}/deep"
    RESULT_VARIABLE deep_json_result OUTPUT_VARIABLE deep_json_out ERROR_VARIABLE deep_json_err)
if(NOT deep_result EQUAL 1 OR NOT deep_out STREQUAL ""
    OR NOT deep_err MATCHES "^bone: package directory resource limit exceeded at '${limit_dir}/deep(/d)+'\n$"
    OR NOT deep_json_result EQUAL 1 OR NOT deep_json_err STREQUAL ""
    OR NOT deep_json_out MATCHES "^{\"schema\":\"bone.cli-error/1\",\"kind\":\"load\",\"message\":\"package directory resource limit exceeded at ")
    message(FATAL_ERROR "check of a package nested too deep mismatch: ${deep_result} ${deep_out}${deep_err} ${deep_json_out}${deep_json_err}")
endif()
foreach(command IN ITEMS run test)
    execute_process(COMMAND "${BONE_EXECUTABLE}" "${command}" "${limit_dir}/deep"
        RESULT_VARIABLE limit_result OUTPUT_VARIABLE limit_out ERROR_VARIABLE limit_err)
    execute_process(COMMAND "${BONE_EXECUTABLE}" "${command}" --diagnostic-format=json "${limit_dir}/deep"
        RESULT_VARIABLE limit_json_result OUTPUT_VARIABLE limit_json_out ERROR_VARIABLE limit_json_err)
    if(NOT limit_result EQUAL 1 OR NOT limit_out STREQUAL "" OR NOT limit_err STREQUAL deep_err
        OR NOT limit_json_result EQUAL 1 OR NOT limit_json_err STREQUAL ""
        OR NOT limit_json_out STREQUAL deep_json_out)
        message(FATAL_ERROR "${command} of a package nested too deep differs from check: ${limit_result} ${limit_out}${limit_err} ${limit_json_out}${limit_json_err}")
    endif()
endforeach()
foreach(command IN ITEMS check run test)
    execute_process(COMMAND "${BONE_EXECUTABLE}" "${command}" "${limit_dir}/errors.bone"
        RESULT_VARIABLE errors_result OUTPUT_VARIABLE errors_out ERROR_VARIABLE errors_err)
    string(REGEX MATCHALL "error\\[BONE-PARSE-001\\]" errors_found "${errors_err}")
    list(LENGTH errors_found errors_count)
    if(NOT errors_result EQUAL 1 OR NOT errors_out STREQUAL "" OR NOT errors_count EQUAL 300
        OR errors_err MATCHES "resource limit")
        message(FATAL_ERROR "${command} of 300 errors mismatch: ${errors_result} ${errors_count} ${errors_out}${errors_err}")
    endif()
endforeach()

# Directory roots: --dir=NAME=PATH binds the entry point's ReadDirectory or
# Directory parameter NAME; every mistake is a usage error before any Bone
# code runs.
set(files_dir "${CMAKE_CURRENT_BINARY_DIR}/run_cli-files")
file(REMOVE_RECURSE "${files_dir}")
file(MAKE_DIRECTORY "${files_dir}/source" "${files_dir}/out")
file(WRITE "${files_dir}/source/in.txt" "copied\n")
file(WRITE "${files_dir}/plain" "a file\n")
set(files "${FIXTURE_DIR}/files.bone")
run_case(files 0 "--dir=source=${files_dir}/source" "--dir=out=${files_dir}/out" "${files}")
file(READ "${files_dir}/out/out.txt" files_written)
if(NOT files_output STREQUAL "copied\n" OR NOT files_written STREQUAL "copied\n")
    message(FATAL_ERROR "files mismatch: ${files_output}${files_error}")
endif()
foreach(usage IN ITEMS
        "missing|no --dir for the parameter 'out: capability Directory'|--dir=source=${files_dir}/source"
        "repeated|--dir=source is given more than once|--dir=source=${files_dir}/source;--dir=source=${files_dir}/source;--dir=out=${files_dir}/out"
        "no_path|--dir requires a non-empty NAME=PATH|--dir=source;--dir=out=${files_dir}/out"
        "configuration|--dir=config names no Directory or ReadDirectory parameter of copy|--dir=source=${files_dir}/source;--dir=out=${files_dir}/out;--dir=config=${files_dir}/out"
        "file|--dir=source=${files_dir}/plain: not a directory|--dir=source=${files_dir}/plain;--dir=out=${files_dir}/out"
        "absent|--dir=out=${files_dir}/absent: no such directory|--dir=source=${files_dir}/source;--dir=out=${files_dir}/absent")
    string(REPLACE "|" ";" fields "${usage}")
    list(GET fields 0 usage_name)
    list(GET fields 1 usage_message)
    list(SUBLIST fields 2 -1 usage_options)
    run_case(files_${usage_name} 2 ${usage_options} "${files}")
    run_case(files_${usage_name}_json 2 --diagnostic-format=json ${usage_options} "${files}")
    string(FIND "${files_${usage_name}_error}" "bone: ${usage_message}\n" human_at)
    string(FIND "${files_${usage_name}_json_output}" "\"kind\":\"usage\",\"message\":\"${usage_message}\"" json_at)
    if(usage_name STREQUAL "no_path")
        # A malformed option is reported before the output format applies,
        # as for --config.
        string(FIND "${files_${usage_name}_json_error}" "bone: ${usage_message}\n" json_at)
    endif()
    if(NOT files_${usage_name}_output STREQUAL "" OR human_at EQUAL -1 OR json_at EQUAL -1)
        message(FATAL_ERROR "files ${usage_name} mismatch: ${files_${usage_name}_output}"
            "${files_${usage_name}_error}${files_${usage_name}_json_output}")
    endif()
endforeach()
# A file longer than 64 MiB is too_large before any of it is read.
if(UNIX)
    execute_process(COMMAND dd if=/dev/null "of=${files_dir}/source/large" bs=1 seek=67108865
        RESULT_VARIABLE large_result OUTPUT_QUIET ERROR_QUIET)
    if(NOT large_result EQUAL 0)
        message(FATAL_ERROR "cannot make a sparse file")
    endif()
    run_case(files_large 3 --config=name=large "--dir=source=${files_dir}/source"
        "--dir=out=${files_dir}/out" "${files}")
    if(NOT files_large_output STREQUAL "too_large(large)\n")
        message(FATAL_ERROR "too_large mismatch: ${files_large_output}${files_large_error}")
    endif()
endif()
