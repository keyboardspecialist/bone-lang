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
    OR NOT stats_error MATCHES "\ncontracts: 5 public functions, 2 with requires, 2 with ensures, 0 with ensures nothing, 0 with fails, 0 with writes\n"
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
contracts: 9 public functions, 5 with requires, 5 with ensures, 0 with ensures nothing, 1 with fails, 0 with writes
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

# --stats names a narrowing or a minting whose result is a capability with
# data fields and that states no `ensures`, once (@empty-contracts): the
# operations of each capability shown, a narrowing of a capability imported by
# its bare name, a minting from nothing. An interface's narrowing and its
# implementation's give out the interface, which has no data fields, and a
# minting of a capability without data fields stays under no postcondition.
set(narrowing "${FIXTURE_DIR}/narrowing")
run_bone(narrowing contracts --stats "${narrowing}")
run_bone(narrowing_plain contracts "${narrowing}")
string(REGEX REPLACE "^contracts: source [^\n]*\n" "" narrowing_report "${narrowing_error}")
set(narrowing_expected [=[
contracts: 7 public functions, 1 with requires, 2 with ensures, 0 with ensures nothing, 0 with fails, 0 with writes
contracts: no postcondition: narrowing.approval::gate
contracts: narrowing states nothing: narrowing.approval::Approver.narrow, narrowing.approval::cap, narrowing.desk::delegate
contracts: minting states nothing: narrowing.approval::appoint, narrowing.approval::tally
]=])
if(NOT narrowing_result EQUAL 0 OR NOT narrowing_output STREQUAL narrowing_plain_output
    OR NOT narrowing_report STREQUAL narrowing_expected)
    message(FATAL_ERROR "narrowing report mismatch: ${narrowing_result}\n${narrowing_error}")
endif()
# --all names the private ones too.
run_bone(narrowing_all contracts --stats --all "${narrowing}")
if(NOT narrowing_all_error MATCHES "\ncontracts: narrowing states nothing: narrowing.approval::Approver.narrow, narrowing.approval::cap, narrowing.approval::quietly, narrowing.desk::delegate\n")
    message(FATAL_ERROR "narrowing --all mismatch: ${narrowing_all_error}")
endif()
# A target shows its capability, whose operations are examined.
run_bone(narrowing_target contracts --stats "${narrowing}" narrowing.desk::delegate)
if(NOT narrowing_target_error MATCHES "\ncontracts: narrowing states nothing: narrowing.approval::Approver.narrow, narrowing.desk::delegate\n$")
    message(FATAL_ERROR "narrowing target mismatch: ${narrowing_target_error}")
endif()

# --authority lists, per capability a declaration of the program declares or
# holds, the prelude's among them, where it is declared and what it is built
# on, the lines of every manifest that name it, the modules that hold it, its
# wrappers, and what mints and narrows it (@contracts-authority): a wrapper of
# a host capability that implements an interface, an interface no line names,
# logical permissions from an Authority and from nothing, and a dependency's
# capability, which the dependency's manifest confines too.
set(shop "${FIXTURE_DIR}/shop")
expect_view(authority_shop authority_shop.txt --authority "${shop}")
# Names narrow the output, each entry once, in byte order of the names.
expect_view(authority_named authority_named.txt --authority "${shop}" notes::Journal billing.approval::Approver Console
    notes::Journal)
# The example of the specification.
run_bone(authority_example contracts --authority "${shop}" billing.approval::Approver)
set(authority_example_expected [=[
capability billing.approval::Approver
  declared in: billing.approval
  source: capability Authority
  data: limit: Int64
  boundary: bone.package:2: confine billing.approval::Approver to app, billing.invoices
  held in: app (1), billing.approval (4), billing.invoices (1)
  minted by:
    public function billing.approval::appoint(root: borrow capability Authority, limit: Int64) -> capability Approver
    authority { result derives_from root }
    effects { pure }
    ensures { result.limit == limit }
  narrowed by:
    function billing.approval::Approver.narrow(at_most: Int64) -> capability Approver
    authority { result derives_from Self }
    effects { pure }
    ensures { result.limit <= limit }
]=])
string(REGEX REPLACE "^\n" "" authority_example_expected "${authority_example_expected}")
if(NOT authority_example_result EQUAL 0 OR NOT authority_example_output STREQUAL authority_example_expected)
    message(FATAL_ERROR "authority example mismatch: ${authority_example_result}\n${authority_example_output}${authority_example_error}")
endif()
# A capability of the prelude that nothing holds is listed when it is named.
run_bone(authority_unheld contracts --authority "${shop}" Configuration)
if(NOT authority_unheld_result EQUAL 0
    OR NOT authority_unheld_output STREQUAL "capability Configuration\n  declared in: the prelude\n  boundary: none\n")
    message(FATAL_ERROR "authority unheld mismatch: ${authority_unheld_result}\n${authority_unheld_output}${authority_unheld_error}")
endif()
# A name that names no capability is reported, with candidates, status 1 and
# no entries; a declaration that is not a capability names none.
run_bone(authority_unknown contracts --authority "${shop}" Console billing.invoices::approve Approver)
if(NOT authority_unknown_result EQUAL 1 OR NOT authority_unknown_output STREQUAL ""
    OR NOT authority_unknown_error STREQUAL "bone: no capability matches 'billing.invoices::approve'\nbone: no capability matches 'Approver'\ncandidates:\n  capability billing.approval::Approver\n")
    message(FATAL_ERROR "authority unknown mismatch: ${authority_unknown_result}\n${authority_unknown_output}${authority_unknown_error}")
endif()
# --authority takes none of the other options but the default
# --diagnostic-format=human, which changes nothing.
expect_view(authority_human authority_shop.txt --diagnostic-format=human --authority "${shop}")
foreach(other --all --stats --targets --evidence --diagnostic-format=json)
    run_bone(authority_other contracts --authority ${other} "${shop}")
    if(NOT authority_other_result EQUAL 2 OR NOT authority_other_output STREQUAL ""
        OR NOT authority_other_error STREQUAL "bone: contracts --authority takes no other option but --diagnostic-format=human\n")
        message(FATAL_ERROR "authority with ${other}: ${authority_other_result}\n${authority_other_error}")
    endif()
endforeach()
run_bone(authority_seed contracts "${shop}" --seed 3 --authority)
if(NOT authority_seed_result EQUAL 2)
    message(FATAL_ERROR "authority with --seed: ${authority_seed_result}\n${authority_seed_error}")
endif()

# --evidence puts one line above each function that states a contract, saying
# whether running it, with its contract checked, broke the contract; the rest
# of the view is what it is without the flag. --seed alone changes nothing.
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
# A function that takes an Authority takes a capability, so it is not run; a
# test that takes one is run by the module of probes, which records its calls.
set(authority "${FIXTURE_DIR}/authority")
expect_view(authority authority.txt "${authority}")
# A capability is shown with its source, its data fields and its operations
# (@bone-contracts).
expect_view(fields fields.txt "${FIXTURE_DIR}/fields")
# A name a declaration declares is not a call, and `x.name(` calls a member:
# neither brings a private function of that name into the default view, and
# --stats reports on the same declarations (@contracts-selection).
set(own_name "${FIXTURE_DIR}/own_name")
expect_view(own_name own_name.txt "${own_name}")
run_bone(own_name_stats contracts --stats "${own_name}")
if(NOT own_name_stats_result EQUAL 0 OR own_name_stats_output MATCHES "\nfunction (go|check)\\("
    OR NOT own_name_stats_error MATCHES "\ncontracts: 3 public functions, 2 with requires, 1 with ensures, 0 with ensures nothing, 0 with fails, 0 with writes\n")
    message(FATAL_ERROR "own name stats mismatch: ${own_name_stats_result}\n${own_name_stats_output}${own_name_stats_error}")
endif()
run_bone(authority_evidence contracts --evidence --stats "${authority}")
if(NOT authority_evidence_result EQUAL 0
    OR NOT authority_evidence_output MATCHES "// evidence: runtime-checked; not run \\(takes a capability\\)\npublic function approve"
    OR NOT authority_evidence_output MATCHES "// evidence: runtime-checked; held on 1 test call and [0-9]+ generated inputs\npublic function double"
    OR NOT authority_evidence_error MATCHES "\ncontracts: 2 functions with a contract: 1 held \\(0 without ensures\\), 0 broken, 0 stopped on a defect, 1 not run; 0 not called by a test\n$")
    message(FATAL_ERROR "authority evidence mismatch: ${authority_evidence_result}\n${authority_evidence_output}${authority_evidence_error}")
endif()

# `ensures nothing` and `writes` are shown as written and counted by
# --stats; --evidence runs a function that ensures nothing, which finds the
# defects its requires lets in, and its line says that it ensures nothing.
set(nothing "${FIXTURE_DIR}/nothing")
expect_view(nothing nothing.txt "${nothing}")
expect_view(nothing_evidence nothing_evidence.txt --evidence "${nothing}")
run_bone(nothing_stats contracts --evidence --stats "${nothing}")
if(NOT nothing_stats_result EQUAL 0
    OR NOT nothing_stats_error MATCHES "\ncontracts: 4 public functions, 2 with requires, 1 with ensures, 3 with ensures nothing, 0 with fails, 2 with writes\n"
    OR NOT nothing_stats_error MATCHES "\ncontracts: 4 functions with a contract: 3 held \\(2 without ensures\\), 0 broken, 1 stopped on a defect, 0 not run; 0 not called by a test\n$")
    message(FATAL_ERROR "ensures nothing stats mismatch: ${nothing_stats_result}\n${nothing_stats_error}")
endif()

# A function shown with an inout parameter and no writes clause is preceded
# by its inferred write set, a private one under --all: direct writes, the
# set of a function called, in the place passed, a parameter of a generic
# type whole, and nothing.
set(writes "${FIXTURE_DIR}/writes")
expect_view(writes writes.txt "${writes}")
expect_view(writes_all writes_all.txt --all "${writes}")

run_bone(seeded contracts --seed 7 "${evidence}")
if(NOT seeded_result EQUAL 0 OR NOT seeded_output STREQUAL plain_output)
    message(FATAL_ERROR "seed changed the view: ${seeded_result}\n${seeded_output}${seeded_error}")
endif()

# Generated inputs start with boundary values, among them those at and next
# to the bounds a refinement states, and the input shown for a broken
# contract is shrunk to the smallest that still breaks it.
set(generated "${FIXTURE_DIR}/generated")
run_bone(generated contracts --evidence "${generated}")
if(NOT generated_result EQUAL 0
    OR NOT generated_output MATCHES "// evidence: runtime-checked; broken on [0-9]+ inputs?, tried on [0-9]+ generated inputs; no test calls it; with name = Name\\(\"aaaaaaaaaaaa\"\\): stopped: ensures contract was not satisfied\n/// Claims"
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

# Two reports, recorded byte for byte: every machine must print them, and the
# Linux and the macOS job of CI both run this test. runs/ has a function for
# each thing a line can say; examples/json has functions of many types, none
# of which is not run. After a change to what is generated, record them again,
# from the root of the repository, and read the difference:
#   bone contracts --evidence tests/contracts_cli/runs > tests/contracts_cli/expected/runs.txt
#   bone contracts --evidence --all examples/json > tests/contracts_cli/expected/json_evidence.txt
expect_view(runs runs.txt --evidence "${FIXTURE_DIR}/runs")
expect_view(json_evidence json_evidence.txt --evidence --all "${REPO_DIR}/examples/json")
if(view_output MATCHES "not run")
    message(FATAL_ERROR "a function of examples/json is not run:\n${view_output}")
endif()

# A function whose inputs take too many steps together is left with those it
# has, and a test that does not finish while its calls are recorded is told of
# on standard error, without blaming the test. Steps depend on the code the
# compiler emits, so the counts are left open.
run_bone(limits contracts --evidence "${FIXTURE_DIR}/limits")
if(NOT limits_result EQUAL 0
    OR NOT limits_output MATCHES "held on 1 test call and [0-9]+ generated inputs \\(stopped at its step limit\\)\n/// Each call"
    OR NOT limits_output MATCHES "held on [0-9]+ generated inputs; did not finish on [0-9]+ more inputs; no test calls it\n/// Finishes"
    OR NOT limits_error STREQUAL "bone: recording the calls of 1 test did not finish; calls it would have made are not among the inputs\n")
    message(FATAL_ERROR "limits mismatch: ${limits_result}\n${limits_output}${limits_error}")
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

# --stats describes the declarations shown, those --calls adds too, and
# measures them against the whole package's source.
set(selection_source 0)
foreach(file main types)
    file(SIZE "${selection}/${file}.bone" file_bytes)
    math(EXPR selection_source "${selection_source} + ${file_bytes}")
endforeach()
function(expect_selected_stats name expected)
    run_bone(selected contracts --stats ${ARGN})
    run_bone(plain contracts ${ARGN})
    string(LENGTH "${selected_output}" selected_bytes)
    string(REGEX REPLACE "^contracts: source ${selection_source} bytes, view ${selected_bytes} bytes \\([0-9]+\\.[0-9]%\\)\n" ""
        counts "${selected_error}")
    if(NOT selected_result EQUAL 0 OR NOT selected_output STREQUAL plain_output OR NOT counts STREQUAL expected)
        message(FATAL_ERROR "${name}: stats mismatch: ${selected_result}\n${selected_output}${selected_error}")
    endif()
endfunction()
expect_selected_stats(stats_withdraw
    "contracts: 1 public function, 1 with requires, 1 with ensures, 0 with ensures nothing, 0 with fails, 0 with writes\n"
    "${selection}" selection.main::withdraw)
expect_selected_stats(stats_double
    "contracts: 1 public function, 0 with requires, 0 with ensures, 0 with ensures nothing, 0 with fails, 0 with writes\ncontracts: no postcondition: selection.main::double\n"
    "${selection}" selection.main::double)
expect_selected_stats(stats_type
    "contracts: 0 public functions, 0 with requires, 0 with ensures, 0 with ensures nothing, 0 with fails, 0 with writes\n"
    "${selection}" selection.types::Account)
set(clamp_says_nothing
    "contracts: says nothing: selection.main::clamp ensures result.value >= 0: the type Cents states it\n")
expect_selected_stats(stats_calls
    "contracts: 2 public functions, 1 with requires, 2 with ensures, 0 with ensures nothing, 0 with fails, 0 with writes\n${clamp_says_nothing}"
    --calls "${selection}" selection.main::withdraw)
expect_selected_stats(stats_all
    "contracts: 4 public functions, 1 with requires, 2 with ensures, 0 with ensures nothing, 0 with fails, 0 with writes\ncontracts: no postcondition: selection.main::double, selection.main::count\n${clamp_says_nothing}"
    --all "${selection}")

# --evidence and --stats describe the selected view; a line of evidence
# follows the target line --targets writes.
run_bone(selected_evidence contracts --evidence --stats --targets "${selection}" selection.main::withdraw)
string(LENGTH "${selected_evidence_output}" selected_bytes)
if(NOT selected_evidence_result EQUAL 0
    OR NOT selected_evidence_output MATCHES "\n// function selection.main::withdraw  sem:1:[0-9a-f]+[^\n]*\n// evidence: runtime-checked; held on [0-9]+ generated inputs; no test calls it\n/// Takes"
    OR NOT selected_evidence_error MATCHES "view ${selected_bytes} bytes"
    OR NOT selected_evidence_error MATCHES "\ncontracts: 1 function with a contract: 1 held [^\n]*; 1 not called by a test\n$")
    message(FATAL_ERROR "selected evidence mismatch: ${selected_evidence_result}\n"
        "${selected_evidence_output}${selected_evidence_error}")
endif()
# With --calls, the function that withdraw calls is shown, run and counted too.
run_bone(calls_evidence contracts --evidence --stats --calls "${selection}" selection.main::withdraw)
if(NOT calls_evidence_result EQUAL 0
    OR NOT calls_evidence_error MATCHES "\ncontracts: 2 functions with a contract: ")
    message(FATAL_ERROR "--calls evidence mismatch: ${calls_evidence_result}\n"
        "${calls_evidence_output}${calls_evidence_error}")
endif()
# A view without a contract runs nothing.
run_bone(none_evidence contracts --evidence --stats "${selection}" selection.types::Account)
if(NOT none_evidence_result EQUAL 0 OR none_evidence_output MATCHES "evidence"
    OR NOT none_evidence_error MATCHES "\ncontracts: 0 functions with a contract: 0 held ")
    message(FATAL_ERROR "evidence of no function mismatch: ${none_evidence_result}\n"
        "${none_evidence_output}${none_evidence_error}")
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
