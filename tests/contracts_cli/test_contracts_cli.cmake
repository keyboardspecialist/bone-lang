# Drives `bone contracts` and compares the view with the expected text files.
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

function(expect_view name expected_file)
    run_bone(view contracts ${ARGN})
    file(READ "${FIXTURE_DIR}/expected/${expected_file}" expected)
    if(NOT view_result EQUAL 0 OR NOT view_error STREQUAL "")
        message(FATAL_ERROR "${name}: exit ${view_result}\n${view_output}${view_error}")
    endif()
    if(NOT view_output STREQUAL expected)
        message(FATAL_ERROR "${name}: view differs from ${expected_file}:\n${view_output}")
    endif()
    run_bone(repeat contracts ${ARGN})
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
run_bone(stats contracts --stats "${package}")
file(READ "${FIXTURE_DIR}/expected/package.txt" expected_package)
string(LENGTH "${expected_package}" view_bytes)
if(NOT stats_result EQUAL 0 OR NOT stats_output STREQUAL expected_package
    OR NOT stats_error MATCHES "^contracts: source [0-9]+ bytes, view ${view_bytes} bytes \\([0-9]+\\.[0-9]%\\)\n"
    OR NOT stats_error MATCHES "\ncontracts: 5 public functions, 2 with requires, 2 with ensures, 0 with fails\n"
    OR NOT stats_error MATCHES "\ncontracts: no postcondition: contracts.main::launch, contracts.orders::total, contracts.orders::settle\n$")
    message(FATAL_ERROR "stats mismatch: ${stats_result}\n${stats_output}${stats_error}")
endif()

# --stats names the public functions with no postcondition and each condition
# that says nothing; a meaningful contract is not named, and a function that
# returns () and changes no argument needs no postcondition.
set(vacuity "${FIXTURE_DIR}/vacuity")
run_bone(vacuity contracts --stats "${vacuity}")
run_bone(vacuity_plain contracts "${vacuity}")
string(REGEX REPLACE "^contracts: source [^\n]*\n" "" vacuity_report "${vacuity_error}")
set(vacuity_expected [=[
contracts: 9 public functions, 5 with requires, 5 with ensures, 1 with fails
contracts: no postcondition: vacuity.main::unchecked, vacuity.main::checked, vacuity.main::bump
contracts: says nothing: vacuity.main::constant requires 1 + 1 == 2: it mentions no parameter
contracts: says nothing: vacuity.main::constant ensures true: it mentions neither result nor a parameter
contracts: says nothing: vacuity.main::restated requires count.value > 0 && count.value <= 1000: the type Count states it
contracts: says nothing: vacuity.main::restated ensures result.value > 0: the type Count states it
contracts: says nothing: vacuity.main::bounds requires count.value >= -5: the type Count states it
contracts: says nothing: vacuity.main::bounds ensures result.value != 0 && result.value < 5000: the type Count states it
]=])
string(REGEX REPLACE "^\n" "" vacuity_expected "${vacuity_expected}")
if(NOT vacuity_result EQUAL 0 OR NOT vacuity_output STREQUAL vacuity_plain_output
    OR NOT vacuity_report STREQUAL vacuity_expected)
    message(FATAL_ERROR "vacuity report mismatch: ${vacuity_result}\n${vacuity_error}")
endif()
# --all reports on the private functions it shows too.
run_bone(vacuity_all contracts --stats --all "${vacuity}")
if(NOT vacuity_all_error MATCHES "\ncontracts: says nothing: vacuity.main::hidden ensures true: it mentions neither result nor a parameter\n$")
    message(FATAL_ERROR "vacuity --all mismatch: ${vacuity_all_error}")
endif()

# --evidence puts one line above each function that states a contract, saying
# whether running it, with its contract checked, broke the contract; the rest
# of the view is what it is without the flag.
set(evidence "${FIXTURE_DIR}/evidence")
run_bone(evidence contracts --evidence --stats "${evidence}")
run_bone(plain contracts "${evidence}")
string(REGEX REPLACE "// evidence: [^\n]*\n" "" evidence_stripped "${evidence_output}")
if(NOT evidence_result EQUAL 0 OR NOT evidence_stripped STREQUAL plain_output
    OR NOT evidence_output MATCHES "// evidence: runtime-checked; held on 1 test call and [0-9]+ generated inputs\n/// The larger"
    OR NOT evidence_output MATCHES "// evidence: runtime-checked; broken on [0-9]+ inputs?, tried on [0-9]+ generated inputs; no test calls it; with value = 0: stopped: ensures contract was not satisfied\n/// Claims"
    OR evidence_output MATCHES "evidence:[^\n]*\n/// No contract"
    OR NOT evidence_error MATCHES "\ncontracts: 2 functions with a contract: 1 held \\(0 without ensures\\), 1 broken, 0 stopped on a defect, 0 not run; 1 not called by a test\n$")
    message(FATAL_ERROR "evidence mismatch: ${evidence_result}\n${evidence_output}${evidence_error}")
endif()

# Generated inputs start with boundary values, among them those at and next
# to the bounds a refinement states, and the input shown for a broken
# contract is shrunk to the smallest that still breaks it.
set(generated "${FIXTURE_DIR}/generated")
run_bone(generated contracts --evidence "${generated}")
if(NOT generated_result EQUAL 0
    OR NOT generated_output MATCHES "// evidence: runtime-checked; broken on 1 input, tried on [0-9]+ generated inputs; no test calls it; with name = Name\\(\"aaaaaaaaaaaa\"\\): stopped: ensures contract was not satisfied\n/// Claims"
    OR NOT generated_output MATCHES "; with x = 500: stopped: ensures contract was not satisfied\n/// Breaks"
    OR generated_output MATCHES "seed")
    message(FATAL_ERROR "generated inputs mismatch: ${generated_result}\n${generated_output}${generated_error}")
endif()

# --seed draws other inputs and says so; the same seed gives the same report.
run_bone(seeded contracts --evidence --seed 7 "${generated}")
run_bone(seeded_again contracts --evidence --seed 7 "${generated}")
string(REPLACE "// evidence: generated inputs from seed 7\n\n" "" seeded_view "${seeded_output}")
if(NOT seeded_result EQUAL 0
    OR NOT seeded_output MATCHES "^// evidence: generated inputs from seed 7\n\nmodule generated.main\n"
    OR NOT seeded_again_output STREQUAL seeded_output
    OR seeded_view STREQUAL generated_output
    OR NOT seeded_output MATCHES "; with x = 500: stopped")
    message(FATAL_ERROR "seeded evidence mismatch: ${seeded_result}\n${seeded_output}${seeded_error}")
endif()
run_bone(seed_zero contracts --evidence --seed 0 "${generated}")
if(NOT seed_zero_output STREQUAL generated_output)
    message(FATAL_ERROR "seed 0 is not the default: ${seed_zero_output}")
endif()
run_bone(bad_seed contracts --evidence --seed -1 "${generated}")
if(NOT bad_seed_result EQUAL 2
    OR NOT bad_seed_error STREQUAL "bone: --seed takes a whole number from 0 to 18446744073709551615\n")
    message(FATAL_ERROR "bad seed mismatch: ${bad_seed_result} ${bad_seed_error}")
endif()

# A package that does not check prints exactly what `bone check` prints, and no view.
set(invalid "${REPO_DIR}/tests/invalid_type.bone")
foreach(format human json)
    run_bone(check check --diagnostic-format=${format} "${invalid}")
    run_bone(failure contracts --stats --diagnostic-format=${format} "${invalid}")
    if(NOT failure_result EQUAL check_result OR NOT failure_result EQUAL 1
        OR NOT failure_output STREQUAL check_output
        OR NOT failure_error STREQUAL check_error)
        message(FATAL_ERROR "${format} failure differs from bone check: ${failure_result}\n"
            "${failure_output}${failure_error}")
    endif()
endforeach()
if(NOT failure_output MATCHES "\"code\":\"BONE-TYPE-002\"")
    message(FATAL_ERROR "json failure lacks the type diagnostic: ${failure_output}")
endif()
run_bone(load_failure contracts --diagnostic-format=json "${invalid}.missing")
if(NOT load_failure_result EQUAL 1
    OR NOT load_failure_output MATCHES "\"schema\":\"bone.cli-error/1\""
    OR NOT load_failure_output MATCHES "\"kind\":\"load\"")
    message(FATAL_ERROR "load failure mismatch: ${load_failure_output}")
endif()

# Usage errors.
run_bone(missing contracts --all)
if(NOT missing_result EQUAL 2 OR NOT missing_error MATCHES "bone contracts \\[--all\\] \\[--stats\\]")
    message(FATAL_ERROR "missing operand mismatch: ${missing_result} ${missing_error}")
endif()
run_bone(unknown contracts --bogus "${package}")
if(NOT unknown_result EQUAL 2 OR NOT unknown_error STREQUAL "bone: unknown option '--bogus'\n"
    OR NOT unknown_output STREQUAL "")
    message(FATAL_ERROR "unknown option mismatch: ${unknown_result} ${unknown_error}")
endif()

# Targets after the package select declarations, as `bone show` names them:
# the view shows them and the contracts of what they depend on, never a body.
# A function brings the types in its signature, transitively through their
# definitions, and the functions its contracts call.
set(selection "${FIXTURE_DIR}/selection")
expect_view(selection_withdraw selection_withdraw.txt "${selection}" selection.main::withdraw)
# A refined type reached through a parameter keeps its predicate.
expect_view(selection_double selection_double.txt "${selection}" selection.main::double)
expect_view(selection_stable selection_double.txt "${selection}" stable:selection.double.v1)
# --calls adds the contracts of what the targets' bodies call, one level.
expect_view(selection_calls selection_calls.txt --calls "${selection}" selection.main::withdraw)

# A semantic ID from --targets selects the same declaration; several targets
# give one view, in source order like the full view.
run_bone(headers contracts --targets "${selection}" selection.main::double)
string(REGEX MATCH "function selection.main::double  (sem:1:[0-9a-f]+)" ignored "${headers_output}")
expect_view(selection_id selection_double.txt "${selection}" "${CMAKE_MATCH_1}")
run_bone(both contracts "${selection}" selection.main::double selection.main::withdraw)
run_bone(withdraw_only contracts "${selection}" selection.main::withdraw)
if(NOT both_result EQUAL 0 OR NOT both_output MATCHES "public function withdraw"
    OR NOT both_output MATCHES "public function double[^\n]*\n\nmodule selection.types\n"
    OR NOT withdraw_only_output MATCHES "^module selection.main\n")
    message(FATAL_ERROR "two targets mismatch: ${both_result}\n${both_output}${both_error}")
endif()

# --evidence and --stats describe the selected view.
run_bone(selected_evidence contracts --evidence --stats "${selection}" selection.main::withdraw)
string(LENGTH "${selected_evidence_output}" selected_bytes)
if(NOT selected_evidence_result EQUAL 0
    OR NOT selected_evidence_output MATCHES "// evidence: runtime-checked; held on [0-9]+ generated inputs; no test calls it\n/// Takes"
    OR NOT selected_evidence_error MATCHES "view ${selected_bytes} bytes"
    OR NOT selected_evidence_error MATCHES "\ncontracts: 1 function with a contract: 1 held")
    message(FATAL_ERROR "selected evidence mismatch: ${selected_evidence_result}\n"
        "${selected_evidence_output}${selected_evidence_error}")
endif()

# The default view follows the same rule from the public declarations, so it
# shows a private helper that a public contract calls, and no private body.
run_bone(selection_public contracts "${selection}")
if(NOT selection_public_output MATCHES "\nfunction balance_of\\(account: Account\\) -> Int64 effects { pure }\n"
    OR selection_public_output MATCHES "floor")
    message(FATAL_ERROR "default view mismatch:\n${selection_public_output}")
endif()

# A target that names no declaration fails as `bone show` does, with no view.
run_bone(show_missing show "${selection}" selection.main::nothing)
run_bone(missing_target contracts "${selection}" selection.main::withdraw selection.main::nothing)
if(NOT missing_target_result EQUAL 1 OR NOT missing_target_output STREQUAL ""
    OR NOT missing_target_error STREQUAL show_missing_error
    OR NOT missing_target_error MATCHES "^bone: no declaration matches target 'selection.main::nothing'\ncandidates:\n")
    message(FATAL_ERROR "unknown target mismatch: ${missing_target_result}\n"
        "${missing_target_output}${missing_target_error}")
endif()
run_bone(all_targets contracts --all "${selection}" selection.main::double)
if(NOT all_targets_result EQUAL 2
    OR NOT all_targets_error STREQUAL "bone: contracts --all shows every declaration; it takes no targets\n")
    message(FATAL_ERROR "--all with a target mismatch: ${all_targets_result} ${all_targets_error}")
endif()
run_bone(calls_alone contracts --calls "${selection}")
if(NOT calls_alone_result EQUAL 2
    OR NOT calls_alone_error STREQUAL "bone: contracts --calls needs a target\n")
    message(FATAL_ERROR "--calls without a target mismatch: ${calls_alone_result} ${calls_alone_error}")
endif()
