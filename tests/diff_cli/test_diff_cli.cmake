# Drives `sol diff` over fixture packages and compares the report with the
# expected text files. Fixtures are only read.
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

function(expect_report name expected_file old new)
    run_sol(report diff ${ARGN} "${old}" "${new}")
    file(READ "${FIXTURE_DIR}/expected/${expected_file}" expected)
    if(NOT report_result EQUAL 0 OR NOT report_error STREQUAL "")
        message(FATAL_ERROR "${name}: exit ${report_result}\n${report_output}${report_error}")
    endif()
    if(NOT report_output STREQUAL expected)
        message(FATAL_ERROR "${name}: report differs from ${expected_file}:\n${report_output}")
    endif()
    run_sol(repeat diff ${ARGN} "${old}" "${new}")
    if(NOT repeat_output STREQUAL report_output)
        message(FATAL_ERROR "${name}: report is not deterministic")
    endif()
    set(last_report "${report_output}" PARENT_SCOPE)
endfunction()

set(old "${FIXTURE_DIR}/old")
set(new "${FIXTURE_DIR}/new")

# Every facet, each contract and failure classification, added and removed declarations,
# an implementation-only change, a rename that keeps its @stable token, and
# added, removed and changed tests.
expect_report(full full.txt "${old}" "${new}")
foreach(line
    "changed  function       diffs.api::new_name  \\(public\\)\n    name was:            diffs.api::old_name\n"
    "contract:            guarantees more / demands less \\(compatible for callers\\)"
    "contract:            guarantees less / demands more \\(may break callers\\)"
    "contract:            changed \\(unknown\\)"
    "changed  function       diffs.api::body_only  \\(public\\)\n    implementation:      changed \\(contract unchanged\\)\n"
    # The changed lines of a body, with unchanged lines around them and a long
    # unchanged run replaced by its length; the whole source of an addition.
    "    source:\n      /// Doubles a value.\n[^\n]*\n    -     return a \\+ a\n    \\+     return 2 \\* a\n      }\n"
    "          total \\+= 3\n      \\(3 unchanged lines\\)\n          total \\+= 7\n"
    "\nadded    function       diffs.api::added_function  \\(public\\)\n    source:\n    \\+ public function added_function"
    "  implementation:  changed in 7 declarations \\(2 with no contract change\\)\n"
    "\nadded    function       diffs.api::added_function  \\(public\\)\n"
    "\nremoved  function       diffs.api::removed_function  \\(public\\)\n"
    "\nadded    test           diffs.api::\"added test\"\n"
    # Failure: lines of a `fails` clause added, removed and changed, and the
    # two cases only ordered guards have.
    "diffs.failure::guard_added  \\(public\\)\n    fails added:[^\n]*\n    failure:             fails more \\(may break callers\\)"
    "diffs.failure::guard_removed  \\(public\\)\n    fails removed:[^\n]*\n    failure:             fails less \\(compatible for callers\\)"
    "diffs.failure::guard_changed  \\(public\\)\n    fails added:[^\n]*\n    fails removed:[^\n]*\n    failure:             changed \\(unknown\\)"
    "diffs.failure::guards_reordered  \\(public\\)\n    fails order:         guards reordered\n    failure:             changed \\(unknown\\)"
    "diffs.failure::guard_exposed  \\(public\\)\n    fails removed:[^\n]*\n    failure:             changed \\(unknown\\)")
    if(NOT last_report MATCHES "${line}")
        message(FATAL_ERROR "full report lacks: ${line}")
    endif()
endforeach()
string(FIND "${last_report}" "unchanged test" unchanged_test)
string(FIND "${last_report}" "diffs.types::Same" unchanged_record)
if(NOT unchanged_test EQUAL -1 OR NOT unchanged_record EQUAL -1)
    message(FATAL_ERROR "unchanged declarations are reported:\n${last_report}")
endif()

# Without source lines the report is the facet lines and the summary alone.
expect_report(no_source full_no_source.txt "${old}" "${new}" --no-source)
string(FIND "${last_report}" "source:" source_lines)
if(NOT source_lines EQUAL -1)
    message(FATAL_ERROR "--no-source prints source lines:\n${last_report}")
endif()

# Identical packages, and a package against itself.
expect_report(identical identical.txt "${old}" "${old}")
expect_report(example identical.txt
    "${REPO_DIR}/examples/expense_policy" "${REPO_DIR}/examples/expense_policy")

# A side that does not check is named and its diagnostics render like `sol check`.
set(valid "${REPO_DIR}/tests/valid.sol")
set(invalid "${REPO_DIR}/tests/invalid_type.sol")
run_sol(check check "${invalid}")
run_sol(old_failure diff "${invalid}" "${valid}")
if(NOT old_failure_result EQUAL 1 OR NOT old_failure_output STREQUAL ""
    OR NOT old_failure_error STREQUAL "sol: the old side '${invalid}' does not check\n${check_error}")
    message(FATAL_ERROR "old failure mismatch: ${old_failure_result}\n${old_failure_error}")
endif()
run_sol(new_failure diff "${valid}" "${invalid}")
if(NOT new_failure_result EQUAL 1 OR NOT new_failure_output STREQUAL ""
    OR NOT new_failure_error STREQUAL "sol: the new side '${invalid}' does not check\n${check_error}")
    message(FATAL_ERROR "new failure mismatch: ${new_failure_result}\n${new_failure_error}")
endif()
run_sol(missing_side diff "${valid}" "${valid}.missing")
if(NOT missing_side_result EQUAL 1
    OR NOT missing_side_error MATCHES "^sol: the new side '[^']*' does not check\nsol: cannot inspect")
    message(FATAL_ERROR "missing side mismatch: ${missing_side_result}\n${missing_side_error}")
endif()

# Usage errors.
run_sol(one diff "${old}")
run_sol(three diff "${old}" "${new}" "${new}")
run_sol(option diff --bogus "${old}")
run_sol(late_option diff "${old}" --no-source "${new}")
foreach(case one three option late_option)
    if(NOT ${case}_result EQUAL 2 OR NOT ${case}_output STREQUAL "")
        message(FATAL_ERROR "usage ${case} mismatch: ${${case}_result}\n${${case}_error}")
    endif()
endforeach()
