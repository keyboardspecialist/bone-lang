# Drives `sol contracts` and compares the view with the expected text files.
# Required: SOL_EXECUTABLE, REPO_DIR, FIXTURE_DIR.

function(run_sol name)
    execute_process(
        COMMAND "${SOL_EXECUTABLE}" ${ARGN}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    set("${name}_result" "${result}" PARENT_SCOPE)
    set("${name}_output" "${output}" PARENT_SCOPE)
    set("${name}_error" "${error}" PARENT_SCOPE)
endfunction()

function(expect_view name expected_file)
    run_sol(view contracts ${ARGN})
    file(READ "${FIXTURE_DIR}/expected/${expected_file}" expected)
    if(NOT view_result EQUAL 0 OR NOT view_error STREQUAL "")
        message(FATAL_ERROR "${name}: exit ${view_result}\n${view_output}${view_error}")
    endif()
    if(NOT view_output STREQUAL expected)
        message(FATAL_ERROR "${name}: view differs from ${expected_file}:\n${view_output}")
    endif()
    run_sol(repeat contracts ${ARGN})
    if(NOT repeat_output STREQUAL view_output)
        message(FATAL_ERROR "${name}: view is not deterministic")
    endif()
endfunction()

set(package "${FIXTURE_DIR}/package")
expect_view(expense_policy expense_policy.txt "${REPO_DIR}/examples/expense_policy")
expect_view(expense_policy_all expense_policy_all.txt --all "${REPO_DIR}/examples/expense_policy")
expect_view(e6 e6.txt "${REPO_DIR}/tests/conformance/e6")
expect_view(package package.txt "${package}")
expect_view(package_all package_all.txt "${package}" --all)
expect_view(package_human package.txt --diagnostic-format=human "${package}")

# --stats leaves stdout unchanged and reports on stderr.
run_sol(stats contracts --stats "${package}")
file(READ "${FIXTURE_DIR}/expected/package.txt" expected_package)
string(LENGTH "${expected_package}" view_bytes)
if(NOT stats_result EQUAL 0 OR NOT stats_output STREQUAL expected_package
    OR NOT stats_error MATCHES "^contracts: source [0-9]+ bytes, view ${view_bytes} bytes \\([0-9]+\\.[0-9]%\\)\n"
    OR NOT stats_error MATCHES "\ncontracts: 4 public functions, 1 with requires, 2 with ensures, 0 with fails\n$")
    message(FATAL_ERROR "stats mismatch: ${stats_result}\n${stats_output}${stats_error}")
endif()

# --evidence puts one line above each function that states a contract, saying
# whether running it, with its contract checked, broke the contract; the rest
# of the view is what it is without the flag.
set(evidence "${FIXTURE_DIR}/evidence")
run_sol(evidence contracts --evidence --stats "${evidence}")
run_sol(plain contracts "${evidence}")
string(REGEX REPLACE "// evidence: [^\n]*\n" "" evidence_stripped "${evidence_output}")
if(NOT evidence_result EQUAL 0 OR NOT evidence_stripped STREQUAL plain_output
    OR NOT evidence_output MATCHES "// evidence: runtime-checked; held on 1 test call and [0-9]+ generated inputs\n/// The larger"
    OR NOT evidence_output MATCHES "// evidence: runtime-checked; broken on [0-9]+ inputs?, tried on [0-9]+ generated inputs; no test calls it; with value = 0: stopped: ensures contract was not satisfied\n/// Claims"
    OR evidence_output MATCHES "evidence:[^\n]*\n/// No contract"
    OR NOT evidence_error MATCHES "\ncontracts: 2 functions with a contract: 1 held \\(0 without ensures\\), 1 broken, 0 stopped on a defect, 0 not run; 1 not called by a test\n$")
    message(FATAL_ERROR "evidence mismatch: ${evidence_result}\n${evidence_output}${evidence_error}")
endif()

# A package that does not check prints exactly what `sol check` prints, and no view.
set(invalid "${REPO_DIR}/tests/invalid_type.sol")
foreach(format human json)
    run_sol(check check --diagnostic-format=${format} "${invalid}")
    run_sol(failure contracts --stats --diagnostic-format=${format} "${invalid}")
    if(NOT failure_result EQUAL check_result OR NOT failure_result EQUAL 1
        OR NOT failure_output STREQUAL check_output
        OR NOT failure_error STREQUAL check_error)
        message(FATAL_ERROR "${format} failure differs from sol check: ${failure_result}\n"
            "${failure_output}${failure_error}")
    endif()
endforeach()
if(NOT failure_output MATCHES "\"code\":\"SOL-TYPE-002\"")
    message(FATAL_ERROR "json failure lacks the type diagnostic: ${failure_output}")
endif()
run_sol(load_failure contracts --diagnostic-format=json "${invalid}.missing")
if(NOT load_failure_result EQUAL 1
    OR NOT load_failure_output MATCHES "\"schema\":\"sol.cli-error/1\""
    OR NOT load_failure_output MATCHES "\"kind\":\"load\"")
    message(FATAL_ERROR "load failure mismatch: ${load_failure_output}")
endif()

# Usage errors.
run_sol(missing contracts --all)
if(NOT missing_result EQUAL 2 OR NOT missing_error MATCHES "sol contracts \\[--all\\] \\[--stats\\]")
    message(FATAL_ERROR "missing operand mismatch: ${missing_result} ${missing_error}")
endif()
run_sol(unknown contracts --bogus "${package}")
if(NOT unknown_result EQUAL 2 OR NOT unknown_error STREQUAL "sol: unknown option '--bogus'\n"
    OR NOT unknown_output STREQUAL "")
    message(FATAL_ERROR "unknown option mismatch: ${unknown_result} ${unknown_error}")
endif()
run_sol(two contracts "${package}" "${invalid}")
if(NOT two_result EQUAL 2
    OR NOT two_error STREQUAL "sol: contracts accepts one source file or package directory\n")
    message(FATAL_ERROR "two operands mismatch: ${two_result} ${two_error}")
endif()
