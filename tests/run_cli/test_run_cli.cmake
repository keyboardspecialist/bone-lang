include("${CMAKE_CURRENT_LIST_DIR}/../support/test_progress.cmake")
function(run_case name expected)
    sol_test_phase("run:${name}:${ARGN}")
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
    sol_test_done("run-subcommand:${name}")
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
foreach(row IN ITEMS scalar_diverge scalar_panic_diverge)
    run_case(${row} 1 --diagnostic-format=json --i64=1000 --i64=4 "${scalar_admission_dir}/${row}.sol")
    if(NOT ${row}_error STREQUAL ""
        OR NOT ${row}_output MATCHES "\"schema\":\"sol.run-result\""
        OR NOT ${row}_output MATCHES "\"outcome\":\"application_boundary_error\""
        OR NOT ${row}_output MATCHES "\"code\":\"SOL-RUN-004\""
        OR ${row}_output MATCHES "\"value\"")
        message(FATAL_ERROR "${row} admission mismatch: ${${row}_output}${${row}_error}")
    endif()
endforeach()
run_case(scalar_panic_arity 1 --i64=1000 "${FIXTURE_DIR}/scalar_panic.sol")
if(NOT scalar_panic_arity_output STREQUAL "" OR NOT scalar_panic_arity_error MATCHES "SOL-RUN-004")
    message(FATAL_ERROR "scalar panic arity mismatch: ${scalar_panic_arity_output}${scalar_panic_arity_error}")
endif()
run_case(scalar_panic_unflagged 1 "${FIXTURE_DIR}/scalar_panic.sol")
if(NOT scalar_panic_unflagged_output STREQUAL "" OR NOT scalar_panic_unflagged_error MATCHES "SOL-ENTRY-003")
    message(FATAL_ERROR "unflagged scalar panic was admitted: ${scalar_panic_unflagged_output}${scalar_panic_unflagged_error}")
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
run_case(scalar_unflagged 1 "${FIXTURE_DIR}/scalar_invoice")
if(NOT scalar_unflagged_error MATCHES "SOL-ENTRY-003" OR NOT scalar_unflagged_output STREQUAL "")
    message(FATAL_ERROR "unflagged scalar was admitted: ${scalar_unflagged_error}")
endif()
execute_process(COMMAND "${SOL_EXECUTABLE}" check "${FIXTURE_DIR}/scalar_invoice"
    RESULT_VARIABLE scalar_check_result OUTPUT_VARIABLE scalar_check_out ERROR_VARIABLE scalar_check_err)
if(NOT scalar_check_result EQUAL 1 OR NOT scalar_check_out STREQUAL ""
    OR NOT scalar_check_err MATCHES "SOL-ENTRY-003")
    message(FATAL_ERROR "check admitted scalar entry: ${scalar_check_result} ${scalar_check_out} ${scalar_check_err}")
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
sol_test_done("run-cli")
