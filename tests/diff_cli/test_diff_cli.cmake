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

# Contracts and behavior on generated inputs. A changed or added function is
# run in the new version against its contract, and functions both versions
# have are run in both. The report is recorded, and both CI jobs compare it
# byte for byte; the lines below say what each part of it shows.
set(behavior_old "${FIXTURE_DIR}/behavior/old")
set(behavior_new "${FIXTURE_DIR}/behavior/new")
expect_report(behavior behavior.txt "${behavior_old}" "${behavior_new}" --no-source)
set(behavior_output "${last_report}")
# A function without an `ensures` that ran without stopping gets no line
# about its contract: nothing about its result was promised.
set(entry " \\(body\\)\n  behavior: ")
set(counted "[0-9]+ of [0-9]+ generated inputs")
set(unstated "; no ensures to tell them apart\n")
set(broken "stopped: ensures contract was not satisfied")
foreach(line
    # A boundary that moved, found with the one input that shows it, and the
    # unchanged function that calls it.
    "rules::overtime${entry}differs on ${counted}${unstated}    with: hours = 40\n    was: returned 0\n    now: returned 40\n"
    "\naffected public function behavior.rules::overtime_pay\n(  stopped on a defect: [^\n]*\n)?  behavior: differs on ${counted}[^\n]*\n    with: hours = 40, rate = "
    # No parameters: the one call there is.
    "rules::limit${entry}differs \\(it takes no arguments\\)${unstated}    was: returned 10\n    now: returned 12\n"
    # What an `inout` argument holds at the end is part of the outcome; of
    # two long outcomes, what both start with is left out.
    "rules::take${entry}differs on ${counted}[^\n]*\n    with: shelf = [^\n]*\n    was: [^\n]*taken = 1 }\n    now: [^\n]*taken = 2 }\n"
    # The error a call fails with.
    "rules::parse${entry}differs on ${counted}${unstated}    with: text = \"\"\n    was: failed with ParseError.not_a_number\\(\"\"\\)\n    now: failed with ParseError.empty\n"
    # A refined parameter only takes values that satisfy its predicate.
    "rules::scale${entry}differs on ${counted}${unstated}    with: share = Percent\\((100|[0-9][0-9]?)\\), amount = "
    # What cannot be run says why, once.
    "rules::announce \\(body\\)\n  not run: takes a capability\n[a-z]"
    "rules::particular \\(body\\)\n  not run: no generated input satisfied its requires\n[a-z]"
    # A changed signature is checked against its contract and not compared;
    # the boundary values of Int64 make the new sum overflow.
    "\n  stopped on a defect: on [0-9]+ of [0-9]+ generated inputs\n    with: amount = [0-9]+, extra = [0-9]+\n    result: stopped: checked Int64 arithmetic overflow\n  not compared: its signature changed\n"
    # A body that breaks its postcondition, and the unchanged caller it stops.
    # The input of the difference shows the broken contract, so the check
    # shows none of its own.
    "rules::discount \\(body\\)\n  contract broken: on ${counted}\n  behavior: differs on ${counted}; [0-9]+ break a contract\n    with: price = [0-9]+\n    was: returned [0-9]+\n    now: ${broken}\n"
    "\naffected public function behavior.rules::checkout\n  contract broken: on ${counted}\n  behavior: differs on ${counted}; [0-9]+ break a contract\n    with: price = [0-9]+\n    was: returned [0-9]+\n    now: ${broken} \\(in discount\\)\n"
    # A difference the postcondition allows: the contract does not tell the
    # versions apart.
    "rules::rounded \\(body\\)\n  contract honored: on [0-9]+ generated inputs\n  behavior: differs on ${counted}; all allowed by the contract\n"
    # A postcondition the old version broke on the same inputs: a hole the
    # package had, shown without an input.
    "rules::ratio \\(body\\)\n  contract broken: on [0-9]+ of [0-9]+ generated inputs, as before the change\n  behavior: same on [0-9]+ generated inputs, [0-9]+ of which returned\n"
    # Added functions have nothing to be compared with and a contract to keep.
    "\nadded public function behavior.rules::bonus\n  contract honored: on [0-9]+ generated inputs\n"
    "\nadded public function behavior.rules::penalty\n  contract broken: on ${counted}\n    with: hours = [0-9]+\n    result: ${broken}\n"
    # Rewrites that kept their contract and did the same on every input, one
    # of them under a precondition and one stopping on the defects the old
    # body stopped on, are named in the summary only.
    "\n  honored: 3 functions honor their contracts, 3 break one, 1 breaks one as before, [0-9]+ state no ensures, [0-9]+ stop on a defect, 2 not checked\n  behavior: 9 functions differ \\([0-9]+ only where the contract is silent\\), 4 same, 3 not compared\n  same behavior, contract kept, not listed: behavior.rules::clamp, behavior.rules::half, behavior.rules::total\n$")
    if(NOT behavior_output MATCHES "${line}")
        message(FATAL_ERROR "behavior report lacks: ${line}\n${behavior_output}")
    endif()
endforeach()
if(behavior_output MATCHES "function behavior.rules::(clamp|half|total)")
    message(FATAL_ERROR "a settled rewrite has an entry:\n${behavior_output}")
endif()
run_bone(behavior_off diff --no-behavior --no-source "${behavior_old}" "${behavior_new}")
if(NOT behavior_off_result EQUAL 0
    OR behavior_off_output MATCHES "\n  (behavior: [sd]|contract [a-z]+:|not run:|not compared:|stopped on a defect:)"
    OR behavior_off_output MATCHES "\n  honored:"
    OR NOT behavior_off_output MATCHES "function behavior.rules::clamp \\(body\\)\n"
    OR NOT behavior_off_output MATCHES "\n  behavior: unknown \\(not analyzed\\)\n$")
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
    "^changed public function tested.ledger::tax_share \\(body\\)\n  contract honored: on 3 inputs \\(2 from the tests\\)\n  behavior: differs on 1 of 3 inputs \\(2 from the tests\\); allowed by the contract\n    with: entry = Posted\\(Entry { net = 60, tax = 4, total = 472 }\\)\n    was: returned 11\n    now: returned 12\n"
    "\n  honored: 2 functions honor their contracts\n  behavior: 1 function differs \\(1 only where the contract is silent\\), 2 same\n  same behavior, contract kept, not listed: tested.ledger::before_tax\n$")
    if(NOT tested_output MATCHES "${line}")
        message(FATAL_ERROR "tested report lacks: ${line}\n${tested_output}")
    endif()
endforeach()
# Source is shown where the evidence leaves a question: not for a changed body
# that was seen to behave as before without newly breaking a contract.
run_bone(needed diff "${behavior_old}" "${behavior_new}")
foreach(line
    "rules::ratio \\(body\\)\n  contract broken:[^\n]*\n  behavior: same[^\n]*\n[a-z]"
    "rules::discount \\(body\\)\n  contract broken:[^\n]*\n  behavior:[^\n]*\n    with:[^\n]*\n    was:[^\n]*\n    now:[^\n]*\n  \\(3 unchanged lines\\)\n"
    "rules::rounded \\(body\\)\n  contract honored:[^\n]*\n  behavior: differs[^\n]*\n    with:[^\n]*\n    was:[^\n]*\n    now:[^\n]*\n  \\(3 unchanged lines\\)\n"
    "\nadded public function behavior.rules::bonus\n  contract honored:[^\n]*\n\\+/// New")
    if(NOT needed_result EQUAL 0 OR NOT needed_output MATCHES "${line}")
        message(FATAL_ERROR "report with source where needed lacks: ${line}\n${needed_output}")
    endif()
endforeach()
run_bone(all_source diff --source "${behavior_old}" "${behavior_new}")
if(NOT all_source_result EQUAL 0 OR all_source_output MATCHES "not listed"
    OR NOT all_source_output MATCHES "rules::clamp \\(body\\)\n  contract honored:[^\n]*\n  behavior: same[^\n]*\n  \\([0-9] unchanged lines\\)\n")
    message(FATAL_ERROR "--source leaves source out:\n${all_source_output}")
endif()
# Documentation is read, not run: a settled body whose documentation changed
# keeps its entry and shows the changed documentation lines alone.
run_bone(documented diff "${FIXTURE_DIR}/documented/old" "${FIXTURE_DIR}/documented/new")
if(NOT documented_result EQUAL 0
    OR NOT documented_output MATCHES "^changed public function documented.main::half \\(body, documentation\\)\n  behavior: same on [0-9]+ generated inputs\n-/// Halves a value.\n\\+/// Halves a value, rounding toward zero.\n\nsummary\n")
    message(FATAL_ERROR "documented diff mismatch: ${documented_result}\n${documented_output}${documented_error}")
endif()
# The main fixture with everything on. One of its functions drops a `requires`
# and keeps an `ensures` its body only met under it: the versions do the same
# on every input the old one took, and the new contract is broken.
run_bone(everything diff "${old}" "${new}")
if(NOT everything_result EQUAL 0 OR NOT everything_error STREQUAL ""
    OR NOT everything_output MATCHES "api::stronger\n  requires removed: a > 0\n[^\n]*\n[^\n]*\n  contract broken: on [0-9]+ of [0-9]+ generated inputs\n    with: a = (0|-[0-9]+)\n    result: ${broken}\n  behavior: same on [0-9]+ generated inputs\n"
    OR NOT everything_output MATCHES "\n  behavior: [0-9]+ functions? differs? ")
    message(FATAL_ERROR "full report with behavior: exit ${everything_result}\n${everything_output}${everything_error}")
endif()

# The input shown for a difference is shrunk to the smallest that still
# differs in the same way: here the boundary the change moved.
set(shrink_old "${FIXTURE_DIR}/shrink/old")
set(shrink_new "${FIXTURE_DIR}/shrink/new")
run_bone(shrink diff --no-source "${shrink_old}" "${shrink_new}")
if(NOT shrink_result EQUAL 0
    OR NOT shrink_output MATCHES "\n    with: amount = 2500\n    was: returned 250\n    now: returned 251\n"
    OR shrink_output MATCHES "seed")
    message(FATAL_ERROR "shrink diff mismatch: ${shrink_result}\n${shrink_output}${shrink_error}")
endif()
# --seed draws other inputs and names the seed in the summary; the same seed
# gives the same report.
run_bone(seeded diff --no-source --seed 3 "${shrink_old}" "${shrink_new}")
run_bone(seeded_again diff --seed 3 --no-source "${shrink_old}" "${shrink_new}")
string(REPLACE "  seed: 3\n" "" seeded_rest "${seeded_output}")
if(NOT seeded_result EQUAL 0
    OR NOT seeded_output MATCHES "\n  behavior: [^\n]*\n  seed: 3\n$"
    OR NOT seeded_again_output STREQUAL seeded_output
    OR seeded_rest STREQUAL shrink_output
    OR NOT seeded_output MATCHES "\n    with: amount = 2500\n")
    message(FATAL_ERROR "seeded diff mismatch: ${seeded_result}\n${seeded_output}${seeded_error}")
endif()
run_bone(bad_seed diff --seed many "${shrink_old}" "${shrink_new}")
if(NOT bad_seed_result EQUAL 2 OR NOT bad_seed_output STREQUAL "")
    message(FATAL_ERROR "bad seed mismatch: ${bad_seed_result} ${bad_seed_error}")
endif()

# Each way a run can fall short has a line or a count (the table of honest
# reporting in docs/design/probes.md, section 8). Recorded.
expect_report(runs runs.txt "${FIXTURE_DIR}/runs/old" "${FIXTURE_DIR}/runs/new" --no-source)
foreach(line
    "runs.main::rings \\(body\\)\n  not run: takes a capability\n[a-z]"
    "runs.main::refused \\(body\\)\n  not run: no generated input satisfied its requires\n[a-z]"
    "runs.main::odd \\(body\\)\n  not run: no value of Odd could be generated\n[a-z]"
    # Not finished on any input: the reason is given once.
    "runs.main::slow \\(body\\)\n  not run: it did not finish on any input\n\n?[a-z]"
    # As many inputs as there are.
    "runs.main::next \\(body\\)\n  contract honored: on 6 generated inputs\n  behavior: differs on 1 of 6 generated inputs; "
    "runs.main::heavy \\(body\\)\n  behavior: differs on [0-9]+ generated inputs \\(stopped at its step limit\\); "
    "runs.main::count_up \\(body\\)\n  contract honored: on [0-9]+ generated inputs\n  behavior: same on [0-9]+ generated inputs\n  did not finish: on [0-9]+ more inputs\n[a-z]"
    "runs.main::count_down \\(body\\)\n  behavior: same on [0-9]+ generated inputs\n  did not finish: the new version on [0-9]+ inputs the old one finished on\n    with: count = [0-9]+\n[a-z]"
    "runs.main::area \\(body\\)\n(  [^\n]*\n)*  not compared: the types of its parameters changed \\(Box\\)\n"
    "runs.main::boxed \\(body\\)\n  not compared: the type of its result changed \\(Box\\)\n"
    "runs.main::find \\(body\\)\n  not compared: the type of its error changed \\(Fault\\)\n"
    "runs.main::adder \\(body\\)\n  not compared: its result holds a function\n"
    # Checked, and not compared, as no input of the old version was admitted.
    "runs.main::opened\n(  [^\n]*\n)*  contract honored: on [0-9]+ generated inputs\n  not compared: no generated input satisfied its requires\n"
    # An input a test makes is marked so.
    "runs.main::scaled \\(body\\)\n  contract broken: on 1 of [0-9]+ inputs \\(1 from the tests\\)\n  behavior: differs on 1 of [0-9]+ inputs \\(1 from the tests\\); 1 break a contract\n    with \\(from a test\\): x = 77\n"
    # A function that finished on fewer inputs is not counted as the same, and
    # a test counted once, though both versions have it.
    ", 1 finishes on fewer inputs, 9 not compared\n  recording the calls of 1 test did not finish; calls it would have made are not among the inputs\n$")
    if(NOT last_report MATCHES "${line}")
        message(FATAL_ERROR "runs report lacks: ${line}\n${last_report}")
    endif()
endforeach()
# More than 100 functions: those past the limit, in the order of the report,
# are not run.
run_bone(limit diff --no-source "${FIXTURE_DIR}/limit/old" "${FIXTURE_DIR}/limit/new")
if(NOT limit_result EQUAL 0
    OR NOT limit_output MATCHES "\nchanged public function limit.main::caller_099 \\(body\\)\n  stopped on a defect:"
    OR NOT limit_output MATCHES "\nchanged public function limit.main::caller_100 \\(body\\)\n  not run: past the limit of 100 functions\nchanged public function limit.main::caller_101 \\(body\\)\n  not run: past the limit of 100 functions\n"
    OR NOT limit_output MATCHES "\n  honored: 0 functions honor their contracts, 100 stop on a defect, 4 not checked\n  behavior: 100 functions differ \\(99 only where the contract is silent\\), 0 same, 4 not run\n$")
    message(FATAL_ERROR "limit mismatch: ${limit_result}\n${limit_output}${limit_error}")
endif()
# What a change reaches: through a refined type, a function that stands for a
# constant, a trait's implementation called as a method and through a bound,
# an interface, a function value, a lambda, an `inout` parameter, a function
# of another package and a name another `use` line gives. Each is run, and
# the report is the same with every function run (--every-function, which no
# help names). Recorded.
set(reach_old "${FIXTURE_DIR}/reach/old/app")
set(reach_new "${FIXTURE_DIR}/reach/new/app")
expect_report(reach reach.txt "${reach_old}" "${reach_new}" --no-source)
set(reach_output "${last_report}")
foreach(name bumped capped clocked doubled in_lambda measured_square rounded small square_area stepped)
    if(NOT reach_output MATCHES "(^|\n)affected public function reach.main::${name}\n(  contract broken:[^\n]*\n)?  behavior: differs ")
        message(FATAL_ERROR "reach report lacks ${name}:\n${reach_output}")
    endif()
endforeach()
run_bone(every diff --no-source --every-function "${reach_old}" "${reach_new}")
if(NOT every_result EQUAL 0 OR NOT every_output STREQUAL reach_output)
    message(FATAL_ERROR "the report with every function run differs:\n${every_output}${every_error}")
endif()

# An unchanged function that takes a type that accepts more values in the new
# version is checked against its contract on inputs of the new types, and
# listed when the check finds a contract broken: billing's change c02 in small
# (a predicate that admits larger quantities, which overflow the result), an
# enum with a variant added, and the wider type inside a record and a list.
# One that keeps its contract is counted and not listed; one that takes a type
# whose predicate was narrowed shows the old inputs the new type refuses, as
# the comparison did before; one that takes a type that is the same is the
# same without a run. Recorded, and the same with every function run.
set(widened_old "${FIXTURE_DIR}/widened/old")
set(widened_new "${FIXTURE_DIR}/widened/new")
expect_report(widened widened.txt "${widened_old}" "${widened_new}" --no-source)
set(widened_output "${last_report}")
foreach(line
    "\naffected public function widened.main::extended\n  contract broken: on [0-9]+ of [0-9]+ generated inputs\n    with: price = Price\\([0-9]+\\), quantity = Quantity\\([0-9]+\\)\n    result: stopped: refined type predicate was not satisfied\n  behavior: same on [0-9]+ generated inputs\n"
    "\naffected public function widened.main::cents\n  contract broken: on 1 of 4 generated inputs\n    with: coin = Coin.quarter\n"
    "\naffected public function widened.main::line_cost\n  contract broken: [^\n]*\n    with: line = Line { sku = \"\", quantity = Quantity\\([0-9]+\\) }"
    "\naffected public function widened.main::first_cost\n  contract broken: [^\n]*\n    with: quantities = \\[Quantity\\([0-9]+\\)\\]"
    "\naffected public function widened.main::share\n  contract honored: [^\n]*\n  behavior: differs on [0-9]+ of [0-9]+ generated inputs; [0-9]+ refused by the new version\n"
    "\n  honored: 2 functions honor their contracts, 4 break one\n  behavior: 1 function differs, 6 same\n$")
    if(NOT widened_output MATCHES "${line}")
        message(FATAL_ERROR "widened report lacks: ${line}\n${widened_output}")
    endif()
endforeach()
if(widened_output MATCHES "function widened.main::(units|doubled)")
    message(FATAL_ERROR "a function with nothing to report has an entry:\n${widened_output}")
endif()
run_bone(widened_every diff --no-source --every-function "${widened_old}" "${widened_new}")
if(NOT widened_every_result EQUAL 0 OR NOT widened_every_output STREQUAL widened_output)
    message(FATAL_ERROR "the widened report with every function run differs:\n${widened_every_output}${widened_every_error}")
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

# Authority: a function that takes one takes a capability, so it is not run,
# and an Authority parameter added is authority added and held; a test that
# takes one shows it in its source.
expect_report(authority authority.txt "${FIXTURE_DIR}/authority/old" "${FIXTURE_DIR}/authority/new")

# `ensures nothing` is an ensures clause with no condition: replacing it with
# a block adds conditions, replacing a block with it removes them, and adding
# or removing it alone is a facet line that classifies nothing. Write set
# paths removed guarantee more and added guarantee less; a path replaced by
# one inside it writes less (@bone-diff).
expect_report(nothing nothing.txt "${FIXTURE_DIR}/nothing/old" "${FIXTURE_DIR}/nothing/new" --no-source --no-behavior)

# A version that declares no writes clause is compared by its inferred write
# set when the other declares one: a first clause that states it reports
# nothing (first), or nothing but the body (edited); one that covers more
# guarantees less (wider); and taking a clause away for a narrower inferred
# set guarantees more (dropped). `writes nothing` is a clause with no path:
# first on a body that writes nothing it reports nothing (quiet), in place of
# paths it removes them (stilled), and taken away for a body that writes it
# adds them (woken). An inout parameter of another type than a record or a
# tuple is covered by its mode, named or not (moded, unnamed), until it
# takes a record type (retyped) (@write-sets, @bone-diff).
expect_report(writes writes.txt "${FIXTURE_DIR}/writes/old" "${FIXTURE_DIR}/writes/new" --no-source --no-behavior)
if(last_report MATCHES "writes.a::(first|quiet|moded|unnamed)")
    message(FATAL_ERROR "a first writes clause that states the inferred set has an entry:\n${last_report}")
endif()

# A capability's data fields are type shape, as a record's are: added,
# removed and retyped (@bone-diff).
expect_report(fields fields.txt "${FIXTURE_DIR}/fields/old" "${FIXTURE_DIR}/fields/new" --no-behavior)

# A narrowing or a minting whose requires or ensures lost a clause, or had one
# reworded, guarantees less (@bone-diff), whatever its contract line says: a
# reworded ensures of an operation, a lost requires of an interface's
# operation and of a function, a lost ensures condition of a minting, a narrowing of a
# capability imported by its bare name. One that only states more, one whose
# contract stays, an implementation's whose body changes and a function that
# gives out no capability get no such line; the summary counts the
# declarations.
expect_report(narrowing narrowing.txt "${FIXTURE_DIR}/narrowing/old" "${FIXTURE_DIR}/narrowing/new" --no-behavior)

# A function or operation that mints or narrows and did not, an added one
# included, gets an authority line, and one that no longer does, a removed one
# included, a line that says so (@bone-diff): an added operation that narrows,
# a removed minting, a narrowing turned into a minting, whose changed
# authority clause is a facet of its own, a minting from nothing, and a
# narrowing of a dependency's capability, named as the manifest names it. The
# summary counts the declarations that newly mint and narrow.
expect_report(minting minting.txt "${FIXTURE_DIR}/minting/old" "${FIXTURE_DIR}/minting/new" --no-behavior)

# An added and a removed declaration list all the capabilities they hold, in
# the new version and in the old one, under the header line; one that holds
# none has no such line. A capability holds itself only where an operation
# uses Self. --no-source keeps the line, as it keeps every facet.
expect_report(holding holding.txt "${FIXTURE_DIR}/holding/old" "${FIXTURE_DIR}/holding/new" --no-behavior)
run_bone(holding_no_source diff --no-behavior --no-source "${FIXTURE_DIR}/holding/old" "${FIXTURE_DIR}/holding/new")
if(NOT holding_no_source_result EQUAL 0
    OR NOT holding_no_source_output MATCHES "\nremoved public function tools::copy_setting\n  holds: Configuration, Console\nadded public function tools::log_twice\n  holds: Console, tools::Log\nadded public function tools::thrice\nremoved public function tools::twice\n")
    message(FATAL_ERROR "holding without source mismatch: ${holding_no_source_result}\n${holding_no_source_output}${holding_no_source_error}")
endif()
