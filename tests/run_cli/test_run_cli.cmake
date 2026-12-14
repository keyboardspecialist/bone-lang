function(run_case name expected)
    execute_process(
        COMMAND "${SOL_EXECUTABLE}" run ${ARGN}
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

run_case(unit 0 "${FIXTURE_DIR}/unit.sol")
if(NOT unit_output STREQUAL "" OR NOT unit_error STREQUAL "")
    message(FATAL_ERROR "unit output mismatch: ${unit_output}${unit_error}")
endif()

run_case(exit_42 42 "${FIXTURE_DIR}/exit_42.sol")
run_case(exit_256 1 "${FIXTURE_DIR}/exit_256.sol")
if(NOT exit_256_error MATCHES "SOL-RUN-002")
    message(FATAL_ERROR "exit boundary mismatch: ${exit_256_output}${exit_256_error}")
endif()
run_case(exit_negative 1 "${FIXTURE_DIR}/exit_negative.sol")
if(NOT exit_negative_error MATCHES "SOL-RUN-002")
    message(FATAL_ERROR "negative exit boundary mismatch")
endif()

run_case(console 0 "${FIXTURE_DIR}/console.sol")
if(NOT console_output STREQUAL "hello world\n" OR NOT console_error STREQUAL "")
    message(FATAL_ERROR "console mismatch: ${console_output}${console_error}")
endif()

run_case(arguments 2 "${FIXTURE_DIR}/arguments.sol" -- first second)
run_case(arguments_empty 100 "${FIXTURE_DIR}/arguments.sol")
run_case(arguments_count 3 "${FIXTURE_DIR}/arguments_count.sol" -- one two three)
run_case(configuration 7 --config=mode=test "${FIXTURE_DIR}/configuration.sol")
run_case(configuration_missing 1 "${FIXTURE_DIR}/configuration.sol")
run_case(configuration_empty 1 --config=mode= "${FIXTURE_DIR}/configuration.sol")
run_case(dashed_argument 100 "${FIXTURE_DIR}/arguments.sol" -- --bad)
run_case(i64_argument 1 "${FIXTURE_DIR}/arguments_count.sol" -- --i64=42)

run_case(no_entry 1 "${FIXTURE_DIR}/no_entry.sol")
if(NOT no_entry_error MATCHES "SOL-RUN-001")
    message(FATAL_ERROR "missing entry mismatch: ${no_entry_output}${no_entry_error}")
endif()

run_case(panic 1 "${FIXTURE_DIR}/panic.sol")
if(NOT panic_error MATCHES "SOL-RUNTIME-PANIC" OR NOT panic_error MATCHES "boom")
    message(FATAL_ERROR "panic mismatch: ${panic_output}${panic_error}")
endif()

run_case(contract_failure 1 "${FIXTURE_DIR}/contract_failure.sol")
if(NOT contract_failure_error MATCHES "SOL-RUNTIME-REQUIRE-VIOLATION"
    OR NOT contract_failure_error MATCHES "requires contract was not satisfied")
    message(FATAL_ERROR "contract failure mismatch: ${contract_failure_output}${contract_failure_error}")
endif()

run_case(unsupported 1 "${FIXTURE_DIR}/unsupported.sol")
if(NOT unsupported_output STREQUAL "" OR NOT unsupported_error MATCHES "SOL-RUN-003")
    message(FATAL_ERROR "unsupported host mismatch: ${unsupported_output}${unsupported_error}")
endif()

run_case(lookalike_console 1 "${FIXTURE_DIR}/lookalike_console.sol")
if(NOT lookalike_console_output STREQUAL ""
    OR NOT lookalike_console_error MATCHES "SOL-RUN-003")
    message(FATAL_ERROR "lookalike console escaped preflight: ${lookalike_console_output}${lookalike_console_error}")
endif()

run_case(package 9 "${FIXTURE_DIR}/package")

run_case(json_console 0 --diagnostic-format=json "${FIXTURE_DIR}/console.sol")
if(NOT json_console_output MATCHES "\"schema\":\"sol.run-result\""
    OR NOT json_console_output MATCHES "\"outcome\":\"returned\""
    OR NOT json_console_output MATCHES "\"data\":\"aGVsbG8gd29ybGQK\"")
    message(FATAL_ERROR "JSON console mismatch: ${json_console_output}${json_console_error}")
endif()

run_case(json_exit 42 --diagnostic-format=json "${FIXTURE_DIR}/exit_42.sol")
if(NOT json_exit_output MATCHES "\"outcome\":\"returned\""
    OR NOT json_exit_output MATCHES "\"exit_status\":42")
    message(FATAL_ERROR "JSON nonzero return mismatch: ${json_exit_output}${json_exit_error}")
endif()

run_case(json_one 0 --diagnostic-format=json "${FIXTURE_DIR}/console_one.sol")
if(NOT json_one_output MATCHES "\"data\":\"YQ==\"")
    message(FATAL_ERROR "one-byte base64 mismatch: ${json_one_output}")
endif()
run_case(json_two 0 --diagnostic-format=json "${FIXTURE_DIR}/console_two.sol")
if(NOT json_two_output MATCHES "\"data\":\"YWI=\"")
    message(FATAL_ERROR "two-byte base64 mismatch: ${json_two_output}")
endif()

run_case(json_panic 1 --diagnostic-format=json "${FIXTURE_DIR}/panic.sol")
if(NOT json_panic_output MATCHES "\"outcome\":\"runtime_error\""
    OR NOT json_panic_output MATCHES "SOL-RUNTIME-PANIC")
    message(FATAL_ERROR "JSON panic mismatch: ${json_panic_output}${json_panic_error}")
endif()

run_case(json_contract_failure 1 --diagnostic-format=json "${FIXTURE_DIR}/contract_failure.sol")
if(NOT json_contract_failure_output MATCHES "SOL-RUNTIME-REQUIRE-VIOLATION")
    message(FATAL_ERROR "JSON contract failure mismatch: ${json_contract_failure_output}${json_contract_failure_error}")
endif()

run_case(json_no_entry 1 --diagnostic-format=json "${FIXTURE_DIR}/no_entry.sol")
if(NOT json_no_entry_output MATCHES "application_boundary_error"
    OR NOT json_no_entry_output MATCHES "SOL-RUN-001")
    message(FATAL_ERROR "JSON missing entry mismatch: ${json_no_entry_output}${json_no_entry_error}")
endif()

run_case(compile_failure 1 "${FIXTURE_DIR}/compile_failure.sol")
if(NOT compile_failure_error MATCHES "SOL-TYPE-004")
    message(FATAL_ERROR "compile failure mismatch: ${compile_failure_output}${compile_failure_error}")
endif()

run_case(json_compile_failure 1 --diagnostic-format=json "${FIXTURE_DIR}/compile_failure.sol")
if(NOT json_compile_failure_output MATCHES "sol.diagnostic/1"
    OR json_compile_failure_output MATCHES "sol.run-result")
    message(FATAL_ERROR "JSON compile failure mismatch: ${json_compile_failure_output}${json_compile_failure_error}")
endif()

run_case(duplicate_config 2 --config=mode=a --config=mode=b "${FIXTURE_DIR}/unit.sol")
if(NOT duplicate_config_error MATCHES "duplicate")
    message(FATAL_ERROR "duplicate config usage mismatch")
endif()

run_case(unknown_option 2 --bad "${FIXTURE_DIR}/unit.sol")
if(NOT unknown_option_error MATCHES "unknown option")
    message(FATAL_ERROR "unknown option mismatch")
endif()
run_case(malformed_config 2 --config==value "${FIXTURE_DIR}/unit.sol")
if(NOT malformed_config_error MATCHES "non-empty KEY=VALUE")
    message(FATAL_ERROR "malformed config mismatch")
endif()
run_case(early_delimiter 2 -- "${FIXTURE_DIR}/unit.sol")
if(NOT early_delimiter_error MATCHES "requires a source path")
    message(FATAL_ERROR "early delimiter mismatch")
endif()
run_case(extra_operand 2 "${FIXTURE_DIR}/unit.sol" "${FIXTURE_DIR}/exit_42.sol")
if(NOT extra_operand_error MATCHES "accepts one source")
    message(FATAL_ERROR "extra operand mismatch")
endif()

run_case(missing_path 1 "${FIXTURE_DIR}/missing.sol")
if(NOT missing_path_error MATCHES "cannot inspect" OR NOT missing_path_output STREQUAL "")
    message(FATAL_ERROR "missing path mismatch: ${missing_path_output}${missing_path_error}")
endif()

run_case(invoice_one 0 --i64=7200 --i64=500 "${FIXTURE_DIR}/scalar_invoice")
run_case(invoice_two 0 --i64=5600 --i64=200 "${FIXTURE_DIR}/scalar_invoice")
if(NOT invoice_one_output STREQUAL "6700\n" OR NOT invoice_two_output STREQUAL "5400\n"
    OR NOT invoice_one_error STREQUAL "" OR NOT invoice_two_error STREQUAL "")
    message(FATAL_ERROR "native invoice mismatch: ${invoice_one_output}${invoice_one_error} ${invoice_two_output}${invoice_two_error}")
endif()
message(STATUS "native invoice outputs: ${invoice_one_output}${invoice_two_output}")
run_case(scalar_panic_return 0 --i64=1000 --i64=4 "${FIXTURE_DIR}/scalar_panic.sol")
run_case(scalar_panic_return_json 0 --diagnostic-format=json --i64=1000 --i64=4 "${FIXTURE_DIR}/scalar_panic.sol")
if(NOT scalar_panic_return_output STREQUAL "250\n" OR NOT scalar_panic_return_error STREQUAL ""
    OR NOT scalar_panic_return_json_error STREQUAL ""
    OR NOT scalar_panic_return_json_output STREQUAL "{\"schema\":\"sol.run-result\",\"version\":1,\"outcome\":\"returned\",\"console\":{\"encoding\":\"base64\",\"data\":\"\"},\"exit_status\":0,\"value\":\"250\",\"diagnostic\":null}\n")
    message(FATAL_ERROR "scalar panic return mismatch: ${scalar_panic_return_output}${scalar_panic_return_error} ${scalar_panic_return_json_output}${scalar_panic_return_json_error}")
endif()

run_case(scalar_panic_failure 1 --i64=1000 --i64=0 "${FIXTURE_DIR}/scalar_panic.sol")
run_case(scalar_panic_failure_json 1 --diagnostic-format=json --i64=1000 --i64=0 "${FIXTURE_DIR}/scalar_panic.sol")
set(scalar_panic_path "${FIXTURE_DIR}/scalar_panic.sol")
string(REPLACE "\\" "\\\\" scalar_panic_json_path "${scalar_panic_path}")
string(REPLACE "\"" "\\\"" scalar_panic_json_path "${scalar_panic_json_path}")
if(NOT scalar_panic_failure_output STREQUAL ""
    OR NOT scalar_panic_failure_error STREQUAL "sol: runtime error [SOL-RUNTIME-PANIC] ${scalar_panic_path}:5:30: units must be positive\n"
    OR NOT scalar_panic_failure_json_error STREQUAL ""
    OR NOT scalar_panic_failure_json_output STREQUAL "{\"schema\":\"sol.run-result\",\"version\":1,\"outcome\":\"runtime_error\",\"console\":{\"encoding\":\"base64\",\"data\":\"\"},\"exit_status\":null,\"diagnostic\":{\"code\":\"SOL-RUNTIME-PANIC\",\"message\":\"units must be positive\",\"path\":\"${scalar_panic_json_path}\",\"offset\":149}}\n")
    message(FATAL_ERROR "scalar panic failure mismatch: ${scalar_panic_failure_output}${scalar_panic_failure_error} ${scalar_panic_failure_json_output}${scalar_panic_failure_json_error}")
endif()

get_filename_component(recovery_example "${CMAKE_CURRENT_LIST_DIR}/../../examples/unit_price_recovery" ABSOLUTE)
function(check_recovery_quote name units value)
    run_case(recovery_human 0 --i64=1000 "--i64=${units}" "${recovery_example}")
    run_case(recovery_json 0 --diagnostic-format=json --i64=1000 "--i64=${units}" "${recovery_example}")
    if(NOT recovery_human_output STREQUAL "${value}\n" OR NOT recovery_human_error STREQUAL ""
        OR NOT recovery_json_error STREQUAL ""
        OR NOT recovery_json_output STREQUAL "{\"schema\":\"sol.run-result\",\"version\":1,\"outcome\":\"returned\",\"console\":{\"encoding\":\"base64\",\"data\":\"\"},\"exit_status\":0,\"value\":\"${value}\",\"diagnostic\":null}\n")
        message(FATAL_ERROR "${name} recovery mismatch: ${recovery_human_output}${recovery_human_error} ${recovery_json_output}${recovery_json_error}")
    endif()
endfunction()
check_recovery_quote(recovery_positive 4 250)
check_recovery_quote(recovery_zero 0 100)
check_recovery_quote(recovery_negative -2 100)

set(scalar_admission_dir "${CMAKE_CURRENT_BINARY_DIR}/run_cli-scalar-admission")
file(MAKE_DIRECTORY "${scalar_admission_dir}")
file(WRITE "${scalar_admission_dir}/scalar_diverge.sol"
    "module example.scalar_diverge\n\n@entry\npublic function launch(total: Int64, units: Int64) -> Int64 effects { diverge } { return total }\n")
file(READ "${FIXTURE_DIR}/scalar_panic.sol" scalar_panic_source)
string(REPLACE "effects { panic }" "effects { panic, diverge }" scalar_mixed_source "${scalar_panic_source}")
file(WRITE "${scalar_admission_dir}/scalar_panic_diverge.sol" "${scalar_mixed_source}")
# `diverge`, like `panic`, needs no capability: a scalar entry may declare it.
foreach(row IN ITEMS scalar_diverge scalar_panic_diverge)
    run_case(${row} 0 --diagnostic-format=json --i64=1000 --i64=4 "${scalar_admission_dir}/${row}.sol")
    if(NOT ${row}_error STREQUAL ""
        OR NOT ${row}_output MATCHES "\"schema\":\"sol.run-result\""
        OR NOT ${row}_output MATCHES "\"outcome\":\"returned\""
        OR NOT ${row}_output MATCHES "\"value\"")
        message(FATAL_ERROR "${row} admission mismatch: ${${row}_output}${${row}_error}")
    endif()
endforeach()
run_case(scalar_panic_arity 1 --i64=1000 "${FIXTURE_DIR}/scalar_panic.sol")
if(NOT scalar_panic_arity_output STREQUAL "" OR NOT scalar_panic_arity_error MATCHES "SOL-RUN-004")
    message(FATAL_ERROR "scalar panic arity mismatch: ${scalar_panic_arity_output}${scalar_panic_arity_error}")
endif()
run_case(scalar_panic_unflagged 2 "${FIXTURE_DIR}/scalar_panic.sol")
if(NOT scalar_panic_unflagged_output STREQUAL ""
    OR NOT scalar_panic_unflagged_error STREQUAL "sol: entrypoint 'launch' takes 2 Int64 arguments; pass each as --i64=VALUE\n")
    message(FATAL_ERROR "unflagged scalar panic usage mismatch: ${scalar_panic_unflagged_output}${scalar_panic_unflagged_error}")
endif()

run_case(scalar_min 0 --i64=-9223372036854775808 "${FIXTURE_DIR}/scalar_echo.sol")
run_case(scalar_max 0 --i64=9223372036854775807 "${FIXTURE_DIR}/scalar_echo.sol")
run_case(scalar_json 0 --diagnostic-format=json --i64=-9223372036854775808 "${FIXTURE_DIR}/scalar_echo.sol")
if(NOT scalar_min_output STREQUAL "-9223372036854775808\n"
    OR NOT scalar_max_output STREQUAL "9223372036854775807\n"
    OR NOT scalar_json_output MATCHES "\"value\":\"-9223372036854775808\""
    OR NOT scalar_json_output MATCHES "\"exit_status\":0"
    OR NOT scalar_min_error STREQUAL "" OR NOT scalar_max_error STREQUAL ""
    OR NOT scalar_json_error STREQUAL "")
    message(FATAL_ERROR "scalar extremes mismatch: ${scalar_min_output} ${scalar_max_output} ${scalar_json_output}")
endif()
run_case(invoice_require 1 --i64=-1 --i64=0 "${FIXTURE_DIR}/scalar_invoice")
run_case(invoice_ensure 1 --i64=100 --i64=125 "${FIXTURE_DIR}/scalar_invoice")
if(NOT invoice_require_output STREQUAL "" OR NOT invoice_ensure_output STREQUAL ""
    OR NOT invoice_require_error MATCHES "SOL-RUNTIME-REQUIRE-VIOLATION"
    OR NOT invoice_ensure_error MATCHES "SOL-RUNTIME-ENSURE-VIOLATION")
    message(FATAL_ERROR "scalar contracts mismatch: ${invoice_require_error} ${invoice_ensure_error}")
endif()
run_case(scalar_failure_json 1 --diagnostic-format=json --i64=100 --i64=125 "${FIXTURE_DIR}/scalar_invoice")
if(NOT scalar_failure_json_output MATCHES "SOL-RUNTIME-ENSURE-VIOLATION"
    OR scalar_failure_json_output MATCHES "\"value\"")
    message(FATAL_ERROR "scalar JSON failure mismatch: ${scalar_failure_json_output}")
endif()
run_case(scalar_arity 1 --i64=1 "${FIXTURE_DIR}/scalar_invoice")
run_case(scalar_capability 1 --i64=1 "${FIXTURE_DIR}/arguments_count.sol")
run_case(scalar_no_entry 1 --i64=1 "${FIXTURE_DIR}/no_entry.sol")
if(NOT scalar_arity_error MATCHES "SOL-RUN-004"
    OR NOT scalar_capability_error MATCHES "SOL-RUN-004"
    OR NOT scalar_no_entry_error MATCHES "SOL-RUN-001"
    OR NOT scalar_arity_output STREQUAL "" OR NOT scalar_capability_output STREQUAL "")
    message(FATAL_ERROR "scalar boundary mismatch: ${scalar_arity_error} ${scalar_capability_error} ${scalar_no_entry_error}")
endif()
# Entry typing is the same for every subcommand: a scalar entry type-checks, and
# launching it without matching --i64 values is a usage error, not a type error.
run_case(scalar_unflagged 2 "${FIXTURE_DIR}/scalar_invoice")
run_case(scalar_unflagged_json 2 --diagnostic-format=json "${FIXTURE_DIR}/scalar_invoice")
run_case(scalar_echo_unflagged 2 "${FIXTURE_DIR}/scalar_echo.sol")
run_case(scalar_with_config 2 --config=mode=test "${FIXTURE_DIR}/scalar_invoice")
run_case(scalar_with_arguments 2 "${FIXTURE_DIR}/scalar_invoice" -- 7200 500)
run_case(scalar_with_delimiter 2 "${FIXTURE_DIR}/scalar_invoice" --)
foreach(case IN ITEMS scalar_unflagged scalar_unflagged_json scalar_with_config
        scalar_with_arguments scalar_with_delimiter)
    if(NOT ${case}_output STREQUAL ""
        OR NOT ${case}_error MATCHES "^sol: entrypoint 'launch' takes 2 Int64 arguments; pass each as --i64=VALUE"
        OR ${case}_error MATCHES "SOL-ENTRY-003")
        message(FATAL_ERROR "${case} usage mismatch: ${${case}_output}${${case}_error}")
    endif()
endforeach()
if(NOT scalar_echo_unflagged_error STREQUAL "sol: entrypoint 'launch' takes 1 Int64 argument; pass each as --i64=VALUE\n"
    OR NOT scalar_unflagged_error STREQUAL "sol: entrypoint 'launch' takes 2 Int64 arguments; pass each as --i64=VALUE\n"
    OR NOT scalar_with_config_error MATCHES "--config and '--' arguments apply only to capability entrypoints"
    OR NOT scalar_with_arguments_error MATCHES "--config and '--' arguments apply only to capability entrypoints"
    OR NOT scalar_with_delimiter_error MATCHES "--config and '--' arguments apply only to capability entrypoints")
    message(FATAL_ERROR "scalar usage text mismatch: ${scalar_echo_unflagged_error}${scalar_unflagged_error}${scalar_with_config_error}${scalar_with_arguments_error}${scalar_with_delimiter_error}")
endif()
foreach(command IN ITEMS check test)
    execute_process(COMMAND "${SOL_EXECUTABLE}" "${command}" "${FIXTURE_DIR}/scalar_invoice"
        RESULT_VARIABLE scalar_check_result OUTPUT_VARIABLE scalar_check_out ERROR_VARIABLE scalar_check_err)
    if(NOT scalar_check_result EQUAL 0 OR scalar_check_out STREQUAL ""
        OR NOT scalar_check_err STREQUAL "")
        message(FATAL_ERROR "${command} rejected scalar entry: ${scalar_check_result} ${scalar_check_out} ${scalar_check_err}")
    endif()
endforeach()
execute_process(COMMAND "${SOL_EXECUTABLE}" check "${recovery_example}"
    RESULT_VARIABLE recovery_check_result OUTPUT_VARIABLE recovery_check_out ERROR_VARIABLE recovery_check_err)
if(NOT recovery_check_result EQUAL 0 OR NOT recovery_check_err STREQUAL ""
    OR NOT recovery_check_out MATCHES "^checked .*unit_price_recovery: 2 files, 9 declarations\n$")
    message(FATAL_ERROR "check rejected the recovery example: ${recovery_check_result} ${recovery_check_out} ${recovery_check_err}")
endif()
foreach(invalid IN ITEMS "" "-" "+1" " 1" "1 " "0x1" "1x" "9223372036854775808" "-9223372036854775809" "00000000000000000000")
    run_case(invalid_scalar 2 "--i64=${invalid}" "${FIXTURE_DIR}/scalar_echo.sol")
    if(NOT invalid_scalar_output STREQUAL "" OR invalid_scalar_error STREQUAL "")
        message(FATAL_ERROR "invalid scalar accepted or wrong streams: '${invalid}' ${invalid_scalar_output}${invalid_scalar_error}")
    endif()
endforeach()
run_case(excess_scalar 2 --i64=1 --i64=2 --i64=3 "${FIXTURE_DIR}/scalar_invoice")
run_case(mixed_config_first 2 --config=x=y --i64=1 "${FIXTURE_DIR}/scalar_echo.sol")
run_case(mixed_scalar_first 2 --i64=1 --config=x=y "${FIXTURE_DIR}/scalar_echo.sol")
run_case(mixed_delimiter 2 --i64=1 "${FIXTURE_DIR}/scalar_echo.sol" --)
foreach(case IN ITEMS excess_scalar mixed_config_first mixed_scalar_first mixed_delimiter)
    if(NOT ${case}_output STREQUAL "" OR ${case}_error STREQUAL "")
        message(FATAL_ERROR "${case} usage streams mismatch")
    endif()
endforeach()

# Runtime errors name file:line:column, and execution budgets are generous by
# default and explicit on request.
run_case(long_loop 0 "${FIXTURE_DIR}/long_loop.sol")
if(NOT long_loop_output STREQUAL "" OR NOT long_loop_error STREQUAL "")
    message(FATAL_ERROR "default step budget mismatch: ${long_loop_output}${long_loop_error}")
endif()
run_case(long_loop_limited 1 --max-steps=1000 "${FIXTURE_DIR}/long_loop.sol")
run_case(long_loop_limited_json 1 --diagnostic-format=json --max-steps=1000 "${FIXTURE_DIR}/long_loop.sol")
if(NOT long_loop_limited_output STREQUAL ""
    OR NOT long_loop_limited_error STREQUAL "sol: runtime error [SOL-RUNTIME-STEP-LIMIT] ${FIXTURE_DIR}/long_loop.sol:8:18: step limit exceeded\n"
    OR NOT long_loop_limited_json_error STREQUAL ""
    OR NOT long_loop_limited_json_output MATCHES "\"code\":\"SOL-RUNTIME-STEP-LIMIT\""
    OR NOT long_loop_limited_json_output MATCHES "\"offset\":[0-9]+}}\n$")
    message(FATAL_ERROR "step limit location mismatch: ${long_loop_limited_output}${long_loop_limited_error}${long_loop_limited_json_output}")
endif()
run_case(long_loop_exact 0 --max-steps=1000000 --max-depth=1 "${FIXTURE_DIR}/long_loop.sol")
run_case(deep_recursion 0 "${FIXTURE_DIR}/deep_recursion.sol")
if(NOT deep_recursion_output STREQUAL "" OR NOT deep_recursion_error STREQUAL "")
    message(FATAL_ERROR "default call depth mismatch: ${deep_recursion_output}${deep_recursion_error}")
endif()
run_case(deep_recursion_limited 1 --max-depth=100 "${FIXTURE_DIR}/deep_recursion.sol")
if(NOT deep_recursion_limited_error STREQUAL "sol: runtime error [SOL-RUNTIME-CALL-DEPTH-LIMIT] ${FIXTURE_DIR}/deep_recursion.sol:4:47: call depth limit exceeded\n")
    message(FATAL_ERROR "call depth limit mismatch: ${deep_recursion_limited_error}")
endif()
run_case(deep_recursion_raised 0 --max-depth=20000 "${FIXTURE_DIR}/deep_recursion.sol")
foreach(invalid IN ITEMS "--max-steps=" "--max-steps=0" "--max-steps=-1" "--max-steps=1x"
        "--max-steps=1_000" "--max-steps=99999999999999999999999" "--max-depth="
        "--max-depth=0" "--max-depth=1000001" "--max-depth=ten")
    run_case(invalid_limit 2 "${invalid}" "${FIXTURE_DIR}/long_loop.sol")
    if(NOT invalid_limit_output STREQUAL "" OR NOT invalid_limit_error MATCHES "^sol: --max-(steps|depth) requires ")
        message(FATAL_ERROR "invalid limit accepted or wrong streams: '${invalid}' ${invalid_limit_output}${invalid_limit_error}")
    endif()
endforeach()
run_case(limit_as_argument 3 "${FIXTURE_DIR}/arguments_count.sol" -- --max-steps=1 --max-depth=1 last)
function(test_case name expected)
    execute_process(COMMAND "${SOL_EXECUTABLE}" test ${ARGN}
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT result EQUAL expected)
        message(FATAL_ERROR "${name}: exit ${result}, expected ${expected}\n${output}${error}")
    endif()
    set("${name}_output" "${output}" PARENT_SCOPE)
endfunction()
test_case(test_depth_default 0 "${FIXTURE_DIR}/deep_recursion.sol")
test_case(test_depth_limited 1 --max-depth=100 "${FIXTURE_DIR}/deep_recursion.sol")
test_case(test_steps_limited 1 --max-steps=50 "${FIXTURE_DIR}/deep_recursion.sol")
test_case(test_limit_usage 2 --max-depth=0 "${FIXTURE_DIR}/deep_recursion.sol")
if(NOT test_depth_default_output MATCHES "1 test, 1 passed, 0 failed"
    OR NOT test_depth_limited_output MATCHES "deep_recursion.sol:4:47: call depth limit exceeded"
    OR NOT test_steps_limited_output MATCHES "deep_recursion.sol:4:[0-9]+: step limit exceeded")
    message(FATAL_ERROR "test limits mismatch: ${test_depth_default_output}${test_depth_limited_output}${test_steps_limited_output}")
endif()
foreach(command IN ITEMS check)
    execute_process(COMMAND "${SOL_EXECUTABLE}" "${command}" --max-steps=5 "${FIXTURE_DIR}/long_loop.sol"
        RESULT_VARIABLE limit_scope_result OUTPUT_VARIABLE limit_scope_out ERROR_VARIABLE limit_scope_err)
    if(NOT limit_scope_result EQUAL 2 OR NOT limit_scope_err MATCHES "unknown option")
        message(FATAL_ERROR "${command} accepted an execution limit: ${limit_scope_result} ${limit_scope_out}${limit_scope_err}")
    endif()
endforeach()

# A statement `if` needs no `else`; the formatter neither adds nor requires one.
run_case(if_statement 101 "${FIXTURE_DIR}/if_statement.sol")
file(READ "${FIXTURE_DIR}/if_statement.sol" if_statement_source)
execute_process(COMMAND "${SOL_EXECUTABLE}" fmt --stdout "${FIXTURE_DIR}/if_statement.sol"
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
file(READ "${life_example}/main.sol" life_source)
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
get_filename_component(interface_fixture "${CMAKE_CURRENT_LIST_DIR}/../packages/valid/interfaces/display.sol" ABSOLUTE)
execute_process(COMMAND "${SOL_EXECUTABLE}" check "${interface_fixture}"
    RESULT_VARIABLE trait_result OUTPUT_VARIABLE trait_out ERROR_VARIABLE trait_err)
if(NOT trait_result EQUAL 0 OR NOT trait_err STREQUAL "" OR NOT trait_out MATCHES ": 1 declaration\n$")
    message(FATAL_ERROR "trait without implementation mismatch: ${trait_result} ${trait_out}${trait_err}")
endif()

# Integer literals: separators evaluate, and range errors are source diagnostics.
set(literal_dir "${CMAKE_CURRENT_BINARY_DIR}/run_cli-literals")
file(MAKE_DIRECTORY "${literal_dir}")
file(WRITE "${literal_dir}/separator.sol"
    "module example.separator\n\n@entry\npublic function launch() -> Int64 effects { pure } {\n    return 1_000 - 9_5_8\n}\n")
file(WRITE "${literal_dir}/range.sol"
    "module example.range\n\n@entry\npublic function launch() -> Int64 effects { pure } {\n    return 9223372036854775808\n}\n")
run_case(literal_separator 42 "${literal_dir}/separator.sol")
run_case(literal_range 1 "${literal_dir}/range.sol")
if(NOT literal_range_output STREQUAL ""
    OR NOT literal_range_error STREQUAL "${literal_dir}/range.sol:5:12: error[SOL-TYPE-029]: integer literal is out of range for Int64\n")
    message(FATAL_ERROR "literal range mismatch: ${literal_range_output}${literal_range_error}")
endif()

# An exhausted compiler resource limit is reported by name on every surface.
set(limit_dir "${CMAKE_CURRENT_BINARY_DIR}/run_cli-limits")
file(REMOVE_RECURSE "${limit_dir}")
set(deep_dir "${limit_dir}/deep")
foreach(level RANGE 1 70)
    string(APPEND deep_dir "/d")
endforeach()
file(MAKE_DIRECTORY "${deep_dir}")
file(WRITE "${deep_dir}/main.sol" "module example.deep\n")
string(REPEAT "@ " 300 many_errors)
file(WRITE "${limit_dir}/errors.sol" "module example.errors\n${many_errors}\n")
foreach(command IN ITEMS check run test)
    foreach(operand IN ITEMS "${limit_dir}/deep" "${limit_dir}/errors.sol")
        execute_process(COMMAND "${SOL_EXECUTABLE}" "${command}" "${operand}"
            RESULT_VARIABLE limit_result OUTPUT_VARIABLE limit_out ERROR_VARIABLE limit_err)
        execute_process(COMMAND "${SOL_EXECUTABLE}" "${command}" --diagnostic-format=json "${operand}"
            RESULT_VARIABLE limit_json_result OUTPUT_VARIABLE limit_json_out ERROR_VARIABLE limit_json_err)
        if(NOT limit_result EQUAL 1 OR NOT limit_out STREQUAL ""
            OR NOT limit_err MATCHES "sol: compilation stopped at a compiler resource limit: (directory depth|diagnostic) limit exceeded\n$"
            OR limit_err MATCHES "SOL-INTERNAL" OR limit_err MATCHES "out of memory"
            OR NOT limit_json_result EQUAL 1 OR NOT limit_json_err STREQUAL ""
            OR limit_json_out MATCHES "SOL-INTERNAL" OR limit_json_out MATCHES "out of memory"
            OR NOT limit_json_out MATCHES "compilation stopped at a compiler resource limit: (directory depth|diagnostic) limit exceeded")
            message(FATAL_ERROR "${command} resource limit mismatch for ${operand}: ${limit_result} ${limit_out}${limit_err} ${limit_json_out}${limit_json_err}")
        endif()
    endforeach()
endforeach()
