# Drives `bone diff` over fixture packages and compares the report with the
# expected text files. Fixtures are only read.
# Required: BONE_EXECUTABLE, REPO_DIR, FIXTURE_DIR.

function(run_bone name)
    execute_process(
        COMMAND "${BONE_EXECUTABLE}" ${ARGN}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    set("${name}_result" "${result}" PARENT_SCOPE)
    set("${name}_output" "${output}" PARENT_SCOPE)
    set("${name}_error" "${error}" PARENT_SCOPE)
endfunction()

function(expect_report name expected_file old new)
    run_bone(report diff ${ARGN} "${old}" "${new}")
    file(READ "${FIXTURE_DIR}/expected/${expected_file}" expected)
    if(NOT report_result EQUAL 0 OR NOT report_error STREQUAL "")
        message(FATAL_ERROR "${name}: exit ${report_result}\n${report_output}${report_error}")
    endif()
    if(NOT report_output STREQUAL expected)
        message(FATAL_ERROR "${name}: report differs from ${expected_file}:\n${report_output}")
    endif()
    run_bone(repeat diff ${ARGN} "${old}" "${new}")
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
expect_report(full full.txt "${old}" "${new}" --no-behavior)
foreach(line
    "\nchanged public function diffs.api::new_name\n  name was: diffs.api::old_name\n"
    "contract: guarantees more / demands less \\(compatible for callers\\)"
    "contract: guarantees less / demands more \\(may break callers\\)"
    "contract: changed \\(unknown\\)"
    # The changed lines of a body, with unchanged lines around them and a long
    # unchanged run replaced by its length; the whole source of an addition.
    "\nchanged public function diffs.api::body_only \\(body\\)\n /// Doubles a value.\n[^\n]*\n-    return a \\+ a\n\\+    return 2 \\* a\n }\n"
    "\n     total \\+= 3\n  \\(3 unchanged lines\\)\n     total \\+= 7\n"
    "\nchanged public function diffs.api::documented \\(documentation\\)\n-/// Halves a value.\n"
    "\nadded public function diffs.api::added_function\n\\+public function added_function"
    "\nadded function diffs.api::added_helper\n"
    # The summary counts how the facets callers depend on changed.
    "\nsummary\n  public API: 2 added, 1 removed, 15 changed in signature or shape\n  effects: changed in 2 declarations \\(2 added, 2 removed\\)\n"
    "\nremoved public function diffs.api::removed_function\n"
    "\nadded test diffs.api::\"added test\"\n"
    "\nchanged public function diffs.api::was_private\n  visibility was: private\n"
    # Failure: lines of a `fails` clause added, removed and changed, and the
    # two cases only ordered guards have.
    "diffs.failure::guard_added\n  fails added:[^\n]*\n  failure: fails more \\(may break callers\\)"
    "diffs.failure::guard_removed\n  fails removed:[^\n]*\n  failure: fails less \\(compatible for callers\\)"
    "diffs.failure::guard_changed\n  fails added:[^\n]*\n  fails removed:[^\n]*\n  failure: changed \\(unknown\\)"
    "diffs.failure::guards_reordered\n  fails order: guards reordered\n  failure: changed \\(unknown\\)"
    "diffs.failure::guard_exposed\n  fails removed:[^\n]*\n  failure: changed \\(unknown\\)"
    # A capability's implements clause, added and removed.
    "diffs.types::FixedTimer\n  implements added: Timer\n"
    "diffs.types::ZeroTimer\n  implements removed: Timer\n")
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
expect_report(no_source full_no_source.txt "${old}" "${new}" --no-behavior --no-source)
if(last_report MATCHES "\n([-+]| [^ ])")
    message(FATAL_ERROR "--no-source prints source lines:\n${last_report}")
endif()

# How the versions behave is not analyzed yet. The report lists what changed,
# shows the source of each changed body, and says so in the summary; the
# options about the runs, --no-behavior and --seed, change nothing.
set(behavior_old "${FIXTURE_DIR}/behavior/old")
set(behavior_new "${FIXTURE_DIR}/behavior/new")
run_bone(behavior diff --no-source "${behavior_old}" "${behavior_new}")
if(NOT behavior_result EQUAL 0 OR NOT behavior_error STREQUAL ""
    OR NOT behavior_output MATCHES "\nchanged public function behavior.rules::clamp \\(body\\)\nchanged public function"
    OR behavior_output MATCHES "\n  (behavior: [sd]|contract [a-z]+:|not run:|not compared:|stopped on a defect:|honored:|seed:)"
    OR NOT behavior_output MATCHES "\n  behavior: unknown \\(not analyzed\\)\n$")
    message(FATAL_ERROR "behavior: exit ${behavior_result}\n${behavior_output}${behavior_error}")
endif()
run_bone(behavior_off diff --no-behavior --no-source "${behavior_old}" "${behavior_new}")
run_bone(seeded diff --seed 3 --no-source "${behavior_old}" "${behavior_new}")
if(NOT behavior_off_result EQUAL 0 OR NOT behavior_off_output STREQUAL behavior_output
    OR NOT seeded_result EQUAL 0 OR NOT seeded_output STREQUAL behavior_output)
    message(FATAL_ERROR "an option about the runs changed the report:\n${behavior_off_output}${seeded_output}")
endif()
run_bone(bad_seed diff --seed many "${behavior_old}" "${behavior_new}")
if(NOT bad_seed_result EQUAL 2 OR NOT bad_seed_output STREQUAL "")
    message(FATAL_ERROR "bad seed mismatch: ${bad_seed_result} ${bad_seed_error}")
endif()
run_bone(documented diff "${FIXTURE_DIR}/documented/old" "${FIXTURE_DIR}/documented/new")
if(NOT documented_result EQUAL 0
    OR NOT documented_output MATCHES "^changed public function documented.main::half \\(body, documentation\\)\n-/// Halves a value.\n\\+/// Halves a value, rounding toward zero.\n public function half[^\n]*\n effects { pure }\n {\n-    return value / 2\n")
    message(FATAL_ERROR "documented diff mismatch: ${documented_result}\n${documented_output}${documented_error}")
endif()
run_bone(everything diff "${old}" "${new}")
run_bone(everything_off diff --no-behavior "${old}" "${new}")
if(NOT everything_result EQUAL 0 OR NOT everything_error STREQUAL ""
    OR NOT everything_output STREQUAL everything_off_output)
    message(FATAL_ERROR "full report: exit ${everything_result}\n${everything_output}${everything_error}")
endif()

# Identical packages, and a package against itself.
expect_report(identical identical.txt "${old}" "${old}")
expect_report(example identical.txt
    "${REPO_DIR}/examples/expense_policy" "${REPO_DIR}/examples/expense_policy")

# A side that does not check is named and its diagnostics render like `bone check`.
set(valid "${REPO_DIR}/tests/valid.bone")
set(invalid "${REPO_DIR}/tests/invalid_type.bone")
run_bone(check check "${invalid}")
run_bone(old_failure diff "${invalid}" "${valid}")
if(NOT old_failure_result EQUAL 1 OR NOT old_failure_output STREQUAL ""
    OR NOT old_failure_error STREQUAL "bone: the old side '${invalid}' does not check\n${check_error}")
    message(FATAL_ERROR "old failure mismatch: ${old_failure_result}\n${old_failure_error}")
endif()
run_bone(new_failure diff "${valid}" "${invalid}")
if(NOT new_failure_result EQUAL 1 OR NOT new_failure_output STREQUAL ""
    OR NOT new_failure_error STREQUAL "bone: the new side '${invalid}' does not check\n${check_error}")
    message(FATAL_ERROR "new failure mismatch: ${new_failure_result}\n${new_failure_error}")
endif()
run_bone(missing_side diff "${valid}" "${valid}.missing")
if(NOT missing_side_result EQUAL 1
    OR NOT missing_side_error MATCHES "^bone: the new side '[^']*' does not check\nbone: cannot inspect")
    message(FATAL_ERROR "missing side mismatch: ${missing_side_result}\n${missing_side_error}")
endif()

# Usage errors.
run_bone(one diff "${old}")
run_bone(three diff "${old}" "${new}" "${new}")
run_bone(option diff --bogus "${old}")
run_bone(late_option diff "${old}" --no-source "${new}")
foreach(case one three option late_option)
    if(NOT ${case}_result EQUAL 2 OR NOT ${case}_output STREQUAL "")
        message(FATAL_ERROR "usage ${case} mismatch: ${${case}_result}\n${${case}_error}")
    endif()
endforeach()

# A changed recursion measure is reported, and counted in the summary.
run_bone(measure diff --no-behavior "${FIXTURE_DIR}/measure/old" "${FIXTURE_DIR}/measure/new")
if(NOT measure_result EQUAL 0
    OR NOT measure_output MATCHES "\n  decreases added: n \\+ 1\n  decreases removed: n\n"
    OR NOT measure_output MATCHES "\n  contracts: [^\n]*; 1 recursion measure changed\n")
    message(FATAL_ERROR "measure diff mismatch: ${measure_result}\n${measure_output}${measure_error}")
endif()

# A clause that ends in a parenthesized operand is printed whole.
run_bone(parens diff --no-behavior "${FIXTURE_DIR}/parens/old" "${FIXTURE_DIR}/parens/new")
if(NOT parens_output MATCHES "\n  ensures added: result == \\(days == 0\\)\n  ensures removed: \\(result == true\\) == \\(days == 0\\)\n")
    message(FATAL_ERROR "parenthesized clause mismatch: ${parens_result}\n${parens_output}${parens_error}")
endif()

# Boundaries: the manifest entry with the lines added and removed and what
# they widen and narrow, a declaration that now holds a capability, a renamed
# one that holds one, and the summary line. Lines reordered, with a blank line
# between them, mean the same and report nothing.
expect_report(boundaries boundaries.txt
    "${FIXTURE_DIR}/boundaries/old" "${FIXTURE_DIR}/boundaries/new" --no-behavior)
expect_report(boundaries_reordered identical.txt
    "${FIXTURE_DIR}/boundaries/old" "${FIXTURE_DIR}/boundaries/reordered" --no-behavior)

# An added and a removed declaration list all the capabilities they hold, in
# the new version and in the old one, under the header line; one that holds
# none has no such line. --no-source keeps the line, as it keeps every facet.
expect_report(holding holding.txt "${FIXTURE_DIR}/holding/old" "${FIXTURE_DIR}/holding/new")
run_bone(holding_no_source diff --no-source "${FIXTURE_DIR}/holding/old" "${FIXTURE_DIR}/holding/new")
if(NOT holding_no_source_result EQUAL 0
    OR NOT holding_no_source_output MATCHES "\nremoved public function tools::copy_setting\n  holds: Configuration, Console\nadded public function tools::log_twice\n  holds: Console, tools::Log\nadded public function tools::thrice\nremoved public function tools::twice\n")
    message(FATAL_ERROR "holding without source mismatch: ${holding_no_source_result}\n${holding_no_source_output}${holding_no_source_error}")
endif()
