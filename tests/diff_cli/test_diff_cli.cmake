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
# added, removed and changed tests. The comparison of behavior has a fixture
# of its own below.
expect_report(full full.txt "${old}" "${new}" --no-behavior)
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
    "diffs.failure::guard_exposed  \\(public\\)\n    fails removed:[^\n]*\n    failure:             changed \\(unknown\\)"
    # A capability's implements clause, added and removed.
    "diffs.types::FixedTimer  \\(public\\)\n    implements added:    Timer\n"
    "diffs.types::ZeroTimer  \\(public\\)\n    implements removed:  Timer\n")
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
string(FIND "${last_report}" "source:" source_lines)
if(NOT source_lines EQUAL -1)
    message(FATAL_ERROR "--no-source prints source lines:\n${last_report}")
endif()

# Contracts and behavior on generated inputs. A changed or added function is
# run in the new version against its contract, and functions both versions
# have are run in both. The verdicts are checked, and an example only where
# one input alone tells the versions apart.
set(behavior_old "${FIXTURE_DIR}/behavior/old")
set(behavior_new "${FIXTURE_DIR}/behavior/new")
run_bone(behavior diff --no-source "${behavior_old}" "${behavior_new}")
if(NOT behavior_result EQUAL 0 OR NOT behavior_error STREQUAL "")
    message(FATAL_ERROR "behavior: exit ${behavior_result}\n${behavior_output}${behavior_error}")
endif()
set(changed "  \\(public\\)\n    implementation:      changed \\(contract unchanged\\)\n")
# A function without an `ensures` is not said to honor anything.
set(entry "${changed}    contract check:      no ensures to check \\([^\n]*\\)\n    behavior:            ")
set(counted "[0-9]+ of [0-9]+ generated inputs\n")
set(unstated "      of these:          none against a contract: it states no ensures to tell the versions apart\n")
set(broken "stopped: ensures contract was not satisfied")
foreach(line
    # A boundary that moved, found with the one input that shows it, and the
    # unchanged function that calls it.
    "rules::overtime${entry}differs on ${counted}${unstated}      with:              hours = 40\n      was:               returned 0\n      now:               returned 40\n"
    # Which of its inputs also stop on an overflow depends on the rates drawn.
    "\naffected function       behavior.rules::overtime_pay  \\(public\\)\n    contract check:      no ensures to check \\([^\n]*\\)\n    behavior:            differs on ${counted}      of these:          [^\n]*\n      with:              hours = 40, rate = "
    # Rewrites that change nothing, one of them under a precondition.
    "rules::total${entry}same on [0-9]+ generated inputs[^\n]*\n"
    "rules::half${changed}    contract check:      no ensures to check \\(ran on [0-9]+ generated inputs\\)\n    behavior:            same on [0-9]+ generated inputs\n"
    # No parameters: the one call there is.
    "rules::limit${changed}    contract check:      no ensures to check \\(ran once; it takes no arguments\\)\n    behavior:            differs \\(it takes no arguments\\)\n${unstated}      was:               returned 10\n      now:               returned 12\n"
    # What an `inout` argument holds at the end is part of the outcome.
    "rules::take${entry}differs on ${counted}      of these:[^\n]*\n      with:              shelf = [^\n]*\n      was:               returned [0-9]+; shelf = Shelf [^\n]*\n      now:               returned [0-9]+; shelf = Shelf "
    # The error a call fails with.
    "rules::parse${entry}differs on ${counted}${unstated}      with:              text = \"\"\n      was:               failed with ParseError.not_a_number\\(\"\"\\)\n      now:               failed with ParseError.empty\n"
    # A refined parameter only takes values that satisfy its predicate.
    "rules::scale${entry}differs on ${counted}${unstated}      with:              share = Percent\\((100|[0-9][0-9]?)\\), amount = "
    # What cannot be run says why.
    "rules::announce${changed}    contract check:      not run \\(takes a capability\\)\n    behavior:            not compared \\(takes a capability\\)\n"
    "rules::particular${changed}    contract check:      not run \\(no generated input satisfied its requires\\)\n    behavior:            not compared \\(no generated input satisfied its requires\\)\n"
    # A changed signature is checked against its contract and not compared;
    # the boundary values of Int64 make the new sum overflow.
    "    implementation:      also changed\n    contract check:      no ensures to check \\(stopped on a defect on [0-9]+ of [0-9]+ generated inputs\\)\n      with:              amount = 9223372036854775807, extra = 1\n      result:            stopped: checked Int64 arithmetic overflow\n    behavior:            not compared \\(its signature changed\\)\n"
    # A rewrite that keeps its postcondition and its behavior.
    "rules::clamp${changed}    contract honored:    on [0-9]+ generated inputs\n    behavior:            same on [0-9]+ generated inputs\n"
    # A body that breaks its postcondition, and the unchanged caller it stops.
    "rules::discount${changed}    contract broken:     on ${counted}      with:              price = [0-9]+\n      result:            ${broken}\n    behavior:            differs on ${counted}      of these:          [0-9]+ break a contract\n"
    "\naffected function       behavior.rules::checkout  \\(public\\)\n    contract broken:     on ${counted}      with:              price = [0-9]+\n      result:            ${broken} \\(in discount\\)\n    behavior:            differs on "
    # A difference the postcondition allows: the contract does not tell the
    # versions apart.
    "rules::rounded${changed}    contract honored:    on [0-9]+ generated inputs\n    behavior:            differs on ${counted}      of these:          all allowed by the contract, which is silent on the difference\n"
    # A postcondition the old version broke on the same inputs.
    "rules::ratio${changed}    contract broken:     on [0-9]+ of [0-9]+ generated inputs, as before the change\n      with:              part = [0-9]+, whole = [0-9]+\n      result:            ${broken}\n    behavior:            same on [0-9]+ generated inputs, [0-9]+ of which returned\n"
    # Added functions have nothing to be compared with and a contract to keep.
    "\nadded    function       behavior.rules::bonus  \\(public\\)\n    contract honored:    on [0-9]+ generated inputs\n"
    "\nadded    function       behavior.rules::penalty  \\(public\\)\n    contract broken:     on ${counted}      with:              hours = [0-9]+\n      result:            ${broken}\n"
    "\n  honored:         3 functions honor their contracts on generated inputs, 3 break one, 1 breaks one as before, [0-9]+ state no ensures, [0-9]+ stop on a defect, 2 not checked\n  behavior:        9 functions differ \\(6 only where the contract is silent\\), 4 same on generated inputs, 3 not compared\n$")
    if(NOT behavior_output MATCHES "${line}")
        message(FATAL_ERROR "behavior report lacks: ${line}\n${behavior_output}")
    endif()
endforeach()
run_bone(behavior_again diff --no-source "${behavior_old}" "${behavior_new}")
if(NOT behavior_again_output STREQUAL behavior_output)
    message(FATAL_ERROR "the comparison of behavior is not deterministic")
endif()
run_bone(behavior_off diff --no-behavior --no-source "${behavior_old}" "${behavior_new}")
if(NOT behavior_off_result EQUAL 0 OR behavior_off_output MATCHES "\n    (behavior|contract [a-z]+):"
    OR behavior_off_output MATCHES "\n  honored:"
    OR NOT behavior_off_output MATCHES "\n  behavior:        unknown \\(not analyzed\\)\n$")
    message(FATAL_ERROR "--no-behavior still runs the functions:\n${behavior_off_output}")
endif()
# The calls a program's tests make are inputs too, and the values those calls
# hold are the well-formed values of a type no generated value satisfies: here
# a difference shows on an entry that the test of another function built.
run_bone(tested diff --no-source "${FIXTURE_DIR}/tested/old" "${FIXTURE_DIR}/tested/new")
if(NOT tested_result EQUAL 0 OR NOT tested_error STREQUAL "")
    message(FATAL_ERROR "tested: exit ${tested_result}\n${tested_output}${tested_error}")
endif()
foreach(line
    "ledger::before_tax${changed}    contract honored:    on 3 inputs \\(2 from the tests\\)\n    behavior:            same on 3 inputs \\(2 from the tests\\)\n"
    "ledger::tax_share${changed}    contract honored:    on 3 inputs \\(2 from the tests\\)\n    behavior:            differs on 1 of 3 inputs \\(2 from the tests\\)\n      of these:          allowed by the contract, which is silent on the difference\n      with:              entry = Posted\\(Entry { net = 60, tax = 4, total = 472 }\\)\n      was:               returned 11\n      now:               returned 12\n"
    "\n  honored:         2 functions honor their contracts on test and generated inputs, 0 break one, 0 not checked\n  behavior:        1 function differs \\(1 only where the contract is silent\\), 2 same on test and generated inputs, 0 not compared\n$")
    if(NOT tested_output MATCHES "${line}")
        message(FATAL_ERROR "tested report lacks: ${line}\n${tested_output}")
    endif()
endforeach()
# Source is shown where the evidence leaves a question: not for a changed body
# that was seen to behave as before without newly breaking a contract.
set(withheld "    source:              not shown: the behavior is the same and no contract newly broken \\(--source shows it\\)\n")
run_bone(needed diff "${behavior_old}" "${behavior_new}")
foreach(line
    "rules::clamp${changed}    contract honored:[^\n]*\n    behavior:            same[^\n]*\n${withheld}"
    "rules::ratio${changed}    contract broken:[^\n]*\n      with:[^\n]*\n      result:[^\n]*\n    behavior:            same[^\n]*\n${withheld}"
    "rules::discount${changed}    contract broken:[^\n]*\n      with:[^\n]*\n      result:[^\n]*\n    behavior:[^\n]*\n      of these:[^\n]*\n      with:[^\n]*\n      was:[^\n]*\n      now:[^\n]*\n    source:\n"
    "rules::rounded${changed}    contract honored:[^\n]*\n    behavior:            differs[^\n]*\n      of these:[^\n]*\n      with:[^\n]*\n      was:[^\n]*\n      now:[^\n]*\n    source:\n"
    "\nadded    function       behavior.rules::bonus  \\(public\\)\n    contract honored:[^\n]*\n    source:\n    \\+ ")
    if(NOT needed_result EQUAL 0 OR NOT needed_output MATCHES "${line}")
        message(FATAL_ERROR "report with source where needed lacks: ${line}\n${needed_output}")
    endif()
endforeach()
run_bone(all_source diff --source "${behavior_old}" "${behavior_new}")
if(NOT all_source_result EQUAL 0 OR all_source_output MATCHES "not shown"
    OR NOT all_source_output MATCHES "rules::clamp${changed}    contract honored:[^\n]*\n    behavior:            same[^\n]*\n    source:\n")
    message(FATAL_ERROR "--source leaves source out:\n${all_source_output}")
endif()
# The main fixture with everything on. One of its functions drops a `requires`
# and keeps an `ensures` its body only met under it: the versions do the same
# on every input the old one took, and the new contract is broken.
run_bone(everything diff "${old}" "${new}")
if(NOT everything_result EQUAL 0 OR NOT everything_error STREQUAL ""
    OR NOT everything_output MATCHES "\n    behavior:            [^\n]*\n    source:\n"
    OR NOT everything_output MATCHES "api::stronger  \\(public\\)\n    requires removed:    a > 0\n[^\n]*\n[^\n]*\n    contract broken:     on [0-9]+ of [0-9]+ generated inputs\n      with:              a = (0|-[0-9]+)\n      result:            ${broken}\n    behavior:            same on [0-9]+ generated inputs\n"
    OR NOT everything_output MATCHES "\n  behavior:        [0-9]+ functions? differs? ")
    message(FATAL_ERROR "full report with behavior: exit ${everything_result}\n${everything_output}${everything_error}")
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

# The input shown for a difference is shrunk to the smallest that still
# differs in the same way: here the boundary the change moved.
set(shrink_old "${FIXTURE_DIR}/shrink/old")
set(shrink_new "${FIXTURE_DIR}/shrink/new")
run_bone(shrink diff --no-source "${shrink_old}" "${shrink_new}")
if(NOT shrink_result EQUAL 0
    OR NOT shrink_output MATCHES "\n      with:              amount = 2500\n      was:               returned 250\n      now:               returned 251\n"
    OR shrink_output MATCHES "seed")
    message(FATAL_ERROR "shrink diff mismatch: ${shrink_result}\n${shrink_output}${shrink_error}")
endif()
# --seed draws other inputs and names the seed in the summary; the same seed
# gives the same report.
run_bone(seeded diff --no-source --seed 3 "${shrink_old}" "${shrink_new}")
run_bone(seeded_again diff --seed 3 --no-source "${shrink_old}" "${shrink_new}")
string(REPLACE "  seed:            3\n" "" seeded_rest "${seeded_output}")
if(NOT seeded_result EQUAL 0
    OR NOT seeded_output MATCHES "\n  behavior:        [^\n]*\n  seed:            3\n$"
    OR NOT seeded_again_output STREQUAL seeded_output
    OR seeded_rest STREQUAL shrink_output
    OR NOT seeded_output MATCHES "\n      with:              amount = 2500\n")
    message(FATAL_ERROR "seeded diff mismatch: ${seeded_result}\n${seeded_output}${seeded_error}")
endif()
run_bone(bad_seed diff --seed many "${shrink_old}" "${shrink_new}")
if(NOT bad_seed_result EQUAL 2 OR NOT bad_seed_output STREQUAL "")
    message(FATAL_ERROR "bad seed mismatch: ${bad_seed_result} ${bad_seed_error}")
endif()

# A changed recursion measure is reported, and counted in the summary.
run_bone(measure diff --no-behavior "${FIXTURE_DIR}/measure/old" "${FIXTURE_DIR}/measure/new")
if(NOT measure_result EQUAL 0
    OR NOT measure_output MATCHES "\n    decreases added: +n \\+ 1\n    decreases removed: +n\n"
    OR NOT measure_output MATCHES "\n  contracts: [^\n]*; 1 recursion measure changed\n")
    message(FATAL_ERROR "measure diff mismatch: ${measure_result}\n${measure_output}${measure_error}")
endif()
