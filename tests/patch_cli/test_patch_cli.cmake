# Drives `bone show`, `bone contracts --targets` and `bone patch` on copies of the
# fixture package in the build directory; the fixtures themselves are only read.
# Required: BONE_EXECUTABLE, FIXTURE_DIR, WORK_DIR.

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

function(run_bone_stdin name input)
    execute_process(
        COMMAND "${BONE_EXECUTABLE}" ${ARGN}
        INPUT_FILE "${input}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    set("${name}_result" "${result}" PARENT_SCOPE)
    set("${name}_output" "${output}" PARENT_SCOPE)
    set("${name}_error" "${error}" PARENT_SCOPE)
endfunction()

set(fixture "${FIXTURE_DIR}/package")
set(files catalog.bone catalog_extra.bone main.bone)
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

# A fresh copy of the fixture package at ${WORK_DIR}/<name>/package.
function(fresh_copy name)
    file(REMOVE_RECURSE "${WORK_DIR}/${name}")
    file(MAKE_DIRECTORY "${WORK_DIR}/${name}")
    file(COPY "${fixture}" DESTINATION "${WORK_DIR}/${name}")
    set(package "${WORK_DIR}/${name}/package" PARENT_SCOPE)
endfunction()

function(expect_fixture_bytes name directory)
    foreach(file IN LISTS files)
        file(SHA256 "${fixture}/${file}" expected)
        file(SHA256 "${directory}/${file}" actual)
        if(NOT expected STREQUAL actual)
            file(READ "${directory}/${file}" text)
            message(FATAL_ERROR "${name}: ${file} changed:\n${text}")
        endif()
    endforeach()
    file(GLOB leftovers "${directory}/*")
    list(LENGTH leftovers count)
    list(LENGTH files expected_count)
    if(NOT count EQUAL expected_count)
        message(FATAL_ERROR "${name}: unexpected files: ${leftovers}")
    endif()
endfunction()

function(expect_file name actual expected_file)
    file(READ "${actual}" text)
    file(READ "${FIXTURE_DIR}/expected/${expected_file}" expected)
    if(NOT text STREQUAL expected)
        message(FATAL_ERROR "${name}: ${actual} differs from ${expected_file}:\n${text}")
    endif()
endfunction()

# A rejected patch: its report, recorded with the package as <package>, on
# standard output, and the rejection on standard error.
function(expect_rejected name expected_file rejection)
    string(REPLACE "${package}" "<package>" report "${${name}_output}")
    file(READ "${FIXTURE_DIR}/expected/${expected_file}" expected)
    if(NOT ${name}_result EQUAL 1 OR NOT report STREQUAL expected OR NOT ${name}_error STREQUAL rejection)
        message(FATAL_ERROR "${name}: expected the rejection and ${expected_file}, got exit ${${name}_result}\n"
            "${report}${${name}_error}")
    endif()
endfunction()

function(expect_success name)
    if(NOT ${name}_result EQUAL 0 OR NOT ${name}_error STREQUAL "")
        message(FATAL_ERROR "${name}: exit ${${name}_result}\n${${name}_output}${${name}_error}")
    endif()
endfunction()

function(expect_failure name code pattern)
    if(NOT ${name}_result EQUAL ${code} OR NOT ${name}_output STREQUAL ""
        OR NOT ${name}_error MATCHES "${pattern}")
        message(FATAL_ERROR "${name}: expected exit ${code} matching '${pattern}', got "
            "${${name}_result}\n${${name}_output}${${name}_error}")
    endif()
endfunction()

# Fingerprints and identities as `bone show` prints them.
function(target_header prefix target)
    run_bone(show show "${fixture}" "${target}")
    if(NOT show_result EQUAL 0
        OR NOT show_output MATCHES "^// [a-z]+ [^ ]+  sem:1:([0-9a-f]+)  base fp:([0-9a-f]+)\n")
        message(FATAL_ERROR "show ${target}: ${show_result}\n${show_output}${show_error}")
    endif()
    set(${prefix}_ID "${CMAKE_MATCH_1}" PARENT_SCOPE)
    set(${prefix}_FP "${CMAKE_MATCH_2}" PARENT_SCOPE)
endfunction()

target_header(PRICE_OF shop.catalog::price_of)
target_header(UNUSED shop.catalog::unused_helper)
target_header(DISCOUNT shop.catalog::discount)
target_header(TOTAL shop.main::total)

function(make_patch name)
    configure_file("${FIXTURE_DIR}/patches/${name}.patch" "${WORK_DIR}/${name}.patch" @ONLY)
endfunction()
foreach(patch append in after after_in remove multi stale unknown failing identity
    stable_identity duplicate broken_ensures holding affected added_broken defect unfinished minting)
    make_patch(${patch})
endforeach()

# ---- bone show and bone contracts --targets -----------------------------------

run_bone(show show "${fixture}" shop.catalog::price_of)
expect_success(show)
file(READ "${FIXTURE_DIR}/expected/show_price_of.txt" expected_show)
if(NOT show_output STREQUAL expected_show)
    message(FATAL_ERROR "show differs:\n${show_output}")
endif()
foreach(target "function shop.catalog::price_of" "sem:1:${PRICE_OF_ID}")
    run_bone(alias show "${fixture}" "${target}")
    if(NOT alias_result EQUAL 0 OR NOT alias_output STREQUAL show_output)
        message(FATAL_ERROR "show ${target} differs:\n${alias_output}${alias_error}")
    endif()
endforeach()
run_bone(stable_show show "${fixture}" stable:shop.discount.v1)
if(NOT stable_show_result EQUAL 0
    OR NOT stable_show_output MATCHES "^// function shop.catalog::discount  sem:1:${DISCOUNT_ID}  base fp:${DISCOUNT_FP}\n@stable")
    message(FATAL_ERROR "show by stable token: ${stable_show_output}${stable_show_error}")
endif()
run_bone(show_unknown show "${fixture}" shop.catalog::price)
expect_failure(show_unknown 1
    "^bone: no declaration matches target 'shop.catalog::price'\ncandidates:\n  record shop.catalog::Item  sem:1:")
run_bone(show_kind show "${fixture}" "record shop.catalog::price_of")
expect_failure(show_kind 1 "no declaration matches target 'record shop.catalog::price_of'\ncandidates:\n  function shop.catalog::price_of  sem:1:${PRICE_OF_ID}\n")
run_bone(show_usage show "${fixture}")
expect_failure(show_usage 2 "^bone: show accepts")

run_bone(targets contracts --targets "${fixture}")
expect_success(targets)
file(READ "${FIXTURE_DIR}/expected/targets.txt" expected_targets)
if(NOT targets_output STREQUAL expected_targets)
    message(FATAL_ERROR "contracts --targets differs:\n${targets_output}")
endif()
run_bone(plain contracts "${fixture}")
string(REGEX REPLACE "// [a-z]+ [^\n]*  base fp:[0-9a-f]+\n" "" stripped "${targets_output}")
if(NOT plain_output STREQUAL stripped OR plain_output MATCHES "base fp:")
    message(FATAL_ERROR "contracts without --targets changed:\n${plain_output}")
endif()
string(FIND "${targets_output}" "// function shop.catalog::price_of  sem:1:${PRICE_OF_ID}  base fp:${PRICE_OF_FP}\n/// The price" header_at)
if(header_at EQUAL -1)
    message(FATAL_ERROR "contracts --targets lacks the show header:\n${targets_output}")
endif()

# ---- Round trip: a fingerprint printed by show is accepted by patch ----------

fresh_copy(round_trip)
string(REPLACE "ensures { result >= 0 }" "ensures {\n    result >= 0\n    result == item.price\n}"
    shown "${show_output}")
file(WRITE "${WORK_DIR}/round_trip.patch"
    "bone-patch 1\n\nreplace shop.catalog::price_of\nbase fp:${PRICE_OF_FP}\n<<<\n${shown}>>>\n")
# By default the report also runs the replaced function: a postcondition its
# body keeps is honored, and the function behaves as before.
run_bone(round_trip_default patch --dry-run "${package}" "${WORK_DIR}/round_trip.patch")
expect_success(round_trip_default)
if(NOT round_trip_default_output MATCHES "\n  ensures added: result == item.price\n  contract: [^\n]*\n  contract honored: on [0-9]+ inputs \\(1 from the tests\\)\n  behavior: same on [0-9]+ inputs"
    OR NOT round_trip_default_output MATCHES "\n  honored: 1 function honors its contract\n  behavior: 0 functions differ, "
    OR round_trip_default_output MATCHES "seed")
    message(FATAL_ERROR "round trip report: ${round_trip_default_output}")
endif()
# --seed draws other generated inputs and names the seed in the summary, as
# `bone diff --seed` does.
run_bone(round_trip_seeded patch --dry-run --seed 5 "${package}" "${WORK_DIR}/round_trip.patch")
expect_success(round_trip_seeded)
if(NOT round_trip_seeded_output MATCHES "\n  behavior: 0 functions differ, [^\n]*\n  seed: 5\n$")
    message(FATAL_ERROR "seeded round trip report: ${round_trip_seeded_output}")
endif()
# --no-behavior leaves the runs out: the report is the contract delta alone.
run_bone(round_trip_quiet patch --dry-run --no-behavior --seed 5 "${package}" "${WORK_DIR}/round_trip.patch")
expect_success(round_trip_quiet)
if(round_trip_quiet_output MATCHES "contract (honored|broken)|\n  behavior: [sd]|seed"
    OR NOT round_trip_quiet_output MATCHES "\n  behavior: unknown \\(not analyzed\\)\n$")
    message(FATAL_ERROR "--no-behavior round trip report: ${round_trip_quiet_output}")
endif()
expect_fixture_bytes(round_trip_default "${package}")
run_bone(round_trip patch --no-behavior "${package}" "${WORK_DIR}/round_trip.patch")
expect_success(round_trip)
string(REPLACE "${package}" "<package>" round_trip_report "${round_trip_output}")
file(READ "${FIXTURE_DIR}/expected/round_trip.txt" expected_round_trip)
if(NOT round_trip_report STREQUAL expected_round_trip)
    message(FATAL_ERROR "round trip report differs:\n${round_trip_report}")
endif()
expect_file(round_trip "${package}/catalog.bone" catalog_replaced.bone)
run_bone(round_trip_check check "${package}")
expect_success(round_trip_check)
# The old fingerprint is now stale.
run_bone(round_trip_again patch "${package}" "${WORK_DIR}/round_trip.patch")
expect_failure(round_trip_again 1
    "stale target 'shop.catalog::price_of': the patch expects base fp:${PRICE_OF_FP}, the package has fp:[0-9a-f]+\nbone: patch rejected; nothing was written\n$")

# ---- A postcondition the body does not keep -----------------------------------

# A patch that newly breaks a contract is rejected: the report is printed in
# full, with the input, then the rejection, and nothing is written, also in a
# dry run. The report is recorded, so the Linux and the macOS job print it alike.
set(broken_rejection "bone: patch rejected: it breaks the contract of shop.catalog::discount (--accept-broken writes it anyway); nothing was written\n")
fresh_copy(broken_ensures)
foreach(mode "" --dry-run)
    run_bone(broken_ensures patch ${mode} "${package}" "${WORK_DIR}/broken_ensures.patch")
    expect_rejected(broken_ensures broken_ensures_rejected.txt "${broken_rejection}")
    expect_fixture_bytes(broken_ensures "${package}")
endforeach()

# --accept-broken writes it anyway, with the same report; in a dry run it
# writes nothing.
run_bone(accept_dry patch --dry-run --accept-broken "${package}" "${WORK_DIR}/broken_ensures.patch")
expect_success(accept_dry)
expect_fixture_bytes(accept_dry "${package}")
file(READ "${FIXTURE_DIR}/expected/broken_ensures_rejected.txt" broken_report)
string(REGEX REPLACE "^([^\n]*\n)\n" "\\1dry run, would write <package>/catalog.bone\n\n" accept_dry_report
    "${broken_report}")
string(REPLACE "${package}" "<package>" accept_dry_output "${accept_dry_output}")
if(NOT accept_dry_output STREQUAL accept_dry_report)
    message(FATAL_ERROR "--dry-run --accept-broken report: ${accept_dry_output}")
endif()
run_bone(accept_broken patch --accept-broken "${package}" "${WORK_DIR}/broken_ensures.patch")
expect_success(accept_broken)
file(READ "${package}/catalog.bone" broken_text)
string(REPLACE "dry run, would write" "wrote" accept_report "${accept_dry_report}")
string(REPLACE "${package}" "<package>" accept_broken_output "${accept_broken_output}")
if(NOT accept_broken_output STREQUAL accept_report OR NOT broken_text MATCHES "ensures { result \\* 10 == amount }")
    message(FATAL_ERROR "--accept-broken: ${accept_broken_output}\n${broken_text}")
endif()

# With --seed the runs are those of `bone diff --no-source --seed` from the
# package as it was to the package as patched, and the report names the seed.
fresh_copy(seeded)
file(COPY "${package}/" DESTINATION "${WORK_DIR}/seeded_before")
run_bone(seeded patch --accept-broken --seed 7 "${package}" "${WORK_DIR}/broken_ensures.patch")
expect_success(seeded)
run_bone(seeded_diff diff --no-source --seed 7 "${WORK_DIR}/seeded_before" "${package}")
string(FIND "${seeded_output}" "\n\n${seeded_diff_output}" seeded_at)
if(NOT seeded_diff_result EQUAL 0 OR seeded_at EQUAL -1 OR NOT seeded_output MATCHES "\n  seed: 7\n$")
    message(FATAL_ERROR "seeded: the delta is not that of bone diff --seed 7:\n${seeded_output}${seeded_diff_output}")
endif()

# A contract the old version already broke on the same inputs does not reject.
run_bone(broken_show show "${package}" shop.catalog::discount)
if(NOT broken_show_output MATCHES "^// [^\n]*  base fp:([0-9a-f]+)\n")
    message(FATAL_ERROR "show after --accept-broken: ${broken_show_output}${broken_show_error}")
endif()
set(BROKEN_DISCOUNT_FP "${CMAKE_MATCH_1}")
string(REGEX REPLACE "^// [^\n]*\n" "" broken_source "${broken_show_output}")
string(REPLACE "    return amount / 10\n" "    let tenth = amount / 10\n    return tenth\n"
    broken_source "${broken_source}")
file(WRITE "${WORK_DIR}/already_broken.patch"
    "bone-patch 1\n\nreplace shop.catalog::discount\nbase fp:${BROKEN_DISCOUNT_FP}\n<<<\n${broken_source}>>>\n")
run_bone(already_broken patch "${package}" "${WORK_DIR}/already_broken.patch")
expect_success(already_broken)
file(READ "${package}/catalog.bone" already_text)
if(NOT already_broken_output MATCHES "\n  contract broken: on [0-9]+ of [0-9]+ generated inputs, as before the change\n  behavior: same on "
    OR NOT already_broken_output MATCHES "\n  honored: 0 functions honor their contracts, 1 breaks one as before\n"
    OR NOT already_text MATCHES "let tenth = amount / 10")
    message(FATAL_ERROR "already broken: ${already_broken_output}\n${already_text}")
endif()

# Without the runs nothing is rejected for a contract.
fresh_copy(broken_ensures_quiet)
run_bone(broken_ensures_quiet patch --no-behavior "${package}" "${WORK_DIR}/broken_ensures.patch")
expect_success(broken_ensures_quiet)
file(READ "${package}/catalog.bone" quiet_text)
if(broken_ensures_quiet_output MATCHES "contract broken|contract honored|\n  behavior: [sd]"
    OR NOT broken_ensures_quiet_output MATCHES "\n  behavior: unknown \\(not analyzed\\)\n$"
    OR NOT quiet_text MATCHES "ensures { result \\* 10 == amount }")
    message(FATAL_ERROR "--no-behavior report: ${broken_ensures_quiet_output}")
endif()

# A function the patch adds that breaks its contract rejects it.
fresh_copy(added_broken)
run_bone(added_broken patch "${package}" "${WORK_DIR}/added_broken.patch")
if(NOT added_broken_result EQUAL 1
    OR NOT added_broken_output MATCHES "\nadded public function shop.catalog::half\n  contract broken: on [0-9]+ of [0-9]+ generated inputs\n    with: amount = 1\n    result: stopped: ensures contract was not satisfied\n"
    OR NOT added_broken_error STREQUAL "bone: patch rejected: it breaks the contract of shop.catalog::half (--accept-broken writes it anyway); nothing was written\n")
    message(FATAL_ERROR "added broken: exit ${added_broken_result}\n${added_broken_output}${added_broken_error}")
endif()
expect_fixture_bytes(added_broken "${package}")

# So does an unchanged function the patch affects, here one that calls the
# replaced function with an input its new requires refuses. The replaced one
# honors its contract and is not named. Recorded, as the first.
fresh_copy(affected)
run_bone(affected patch "${package}" "${WORK_DIR}/affected.patch")
expect_rejected(affected affected_rejected.txt
    "bone: patch rejected: it breaks the contract of shop.main::total (--accept-broken writes it anyway); nothing was written\n")
expect_fixture_bytes(affected "${package}")

# And so does an unchanged function that takes a type the patch widens, here
# a refined type whose predicate admits larger quantities, which overflow the
# function's result on inputs the old type refused. Its own package. Recorded.
file(REMOVE_RECURSE "${WORK_DIR}/widened")
file(MAKE_DIRECTORY "${WORK_DIR}/widened")
file(COPY "${FIXTURE_DIR}/stock" DESTINATION "${WORK_DIR}/widened")
run_bone(show_quantity show "${WORK_DIR}/widened/stock" stock.main::Quantity)
if(NOT show_quantity_output MATCHES "^// [^\n]*  base fp:([0-9a-f]+)\n")
    message(FATAL_ERROR "show Quantity: ${show_quantity_output}${show_quantity_error}")
endif()
set(QUANTITY_FP "${CMAKE_MATCH_1}")
make_patch(widened)
foreach(mode "" --dry-run)
    set(package "${WORK_DIR}/widened/stock")
    run_bone(widened patch ${mode} "${package}" "${WORK_DIR}/widened.patch")
    expect_rejected(widened widened_rejected.txt
        "bone: patch rejected: it breaks the contract of stock.main::extended (--accept-broken writes it anyway); nothing was written\n")
    file(SHA256 "${FIXTURE_DIR}/stock/stock.bone" expected_stock)
    file(SHA256 "${package}/stock.bone" actual_stock)
    if(NOT expected_stock STREQUAL actual_stock)
        message(FATAL_ERROR "widened: stock.bone was written")
    endif()
endforeach()

# A defect, and a function that does not finish where the old one did, are
# reported and do not reject the patch.
foreach(case defect unfinished)
    fresh_copy(${case})
    run_bone(${case} patch "${package}" "${WORK_DIR}/${case}.patch")
    expect_success(${case})
    file(READ "${package}/catalog.bone" ${case}_text)
    if(${case}_text STREQUAL "")
        message(FATAL_ERROR "${case}: nothing written")
    endif()
endforeach()
if(NOT defect_output MATCHES "\n  stopped on a defect: on [0-9]+ of [0-9]+ generated inputs\n  behavior: differs on [0-9]+ of [0-9]+ generated inputs; [0-9]+ stop on a defect\n"
    OR NOT defect_text MATCHES "return amount \\* 10 / 100")
    message(FATAL_ERROR "defect: ${defect_output}\n${defect_text}")
endif()
if(NOT unfinished_output MATCHES "\n  did not finish: the new version on [0-9]+ inputs the old one finished on\n"
    OR NOT unfinished_text MATCHES "while left >= 10")
    message(FATAL_ERROR "unfinished: ${unfinished_output}\n${unfinished_text}")
endif()

# ---- add, with and without in/after -----------------------------------------

fresh_copy(append)
run_bone(append patch "${package}" "${WORK_DIR}/append.patch")
expect_success(append)
if(NOT append_output MATCHES "^added    function shop.catalog::double_price  in catalog.bone  new fp:[0-9a-f]+\nwrote [^\n]*/catalog.bone\n\nadded public function shop.catalog::double_price\n")
    message(FATAL_ERROR "append report: ${append_output}")
endif()
file(READ "${package}/catalog.bone" appended)
if(NOT appended MATCHES "    return amount / 10\n}\n\n/// Twice the price of one item.\npublic function double_price\\(item: Item\\) -> Int64 effects { pure } { return 2 \\* item.price }\n$")
    message(FATAL_ERROR "append result:\n${appended}")
endif()

fresh_copy(in)
run_bone(in patch "${package}" "${WORK_DIR}/in.patch")
expect_success(in)
file(READ "${package}/catalog_extra.bone" extra)
if(NOT in_output MATCHES "in catalog_extra.bone" OR NOT extra MATCHES "}\n\nfunction extra_helper\\(\\)")
    message(FATAL_ERROR "in result:\n${in_output}\n${extra}")
endif()

fresh_copy(after)
run_bone(after patch "${package}" "${WORK_DIR}/after.patch")
expect_success(after)
file(READ "${package}/catalog.bone" after_text)
if(NOT after_text MATCHES "    return item.price\n}\n\npublic function free_item\\(\\) -> Item effects { pure } {\n    return Item { price = 0, quantity = 1 }\n}\n\nfunction unused_helper")
    message(FATAL_ERROR "after result:\n${after_text}")
endif()

fresh_copy(after_in)
run_bone(after_in patch "${package}" "${WORK_DIR}/after_in.patch")
expect_success(after_in)
expect_file(after_in "${package}/catalog_extra.bone" catalog_extra_after_in.bone)
if(NOT after_in_output MATCHES "added    function shop.catalog::first_extra  in catalog_extra.bone  new fp:[0-9a-f]+\nadded    function shop.catalog::second_extra  in catalog_extra.bone")
    message(FATAL_ERROR "after/in report: ${after_in_output}")
endif()

# ---- remove ------------------------------------------------------------------

fresh_copy(remove)
run_bone(remove patch "${package}" "${WORK_DIR}/remove.patch")
expect_success(remove)
expect_file(remove "${package}/catalog.bone" catalog_removed.bone)
if(NOT remove_output MATCHES "^removed  function shop.catalog::unused_helper  base fp:${UNUSED_FP}\nwrote [^\n]*/catalog.bone\n\nremoved function shop.catalog::unused_helper\n")
    message(FATAL_ERROR "remove report: ${remove_output}")
endif()

# ---- Held capabilities -------------------------------------------------------

# The delta is that of `bone diff --no-source`, with what the declarations hold:
# one changed to hold a capability and one added that holds one, then the
# patch that takes both back.
foreach(step holding holding_undo)
    if(step STREQUAL "holding")
        fresh_copy(holding)
    else()
        string(REGEX MATCH "replaced [^\n]*  new fp:([0-9a-f]+)\nadded [^\n]*  new fp:([0-9a-f]+)\n" ignored "${holding_output}")
        set(HOLDING_FP "${CMAKE_MATCH_1}")
        set(ANNOUNCE_FP "${CMAKE_MATCH_2}")
        make_patch(holding_undo)
    endif()
    file(REMOVE_RECURSE "${WORK_DIR}/holding_before")
    file(COPY "${package}/" DESTINATION "${WORK_DIR}/holding_before")
    run_bone(${step} patch "${package}" "${WORK_DIR}/${step}.patch")
    expect_success(${step})
    string(REPLACE "${package}" "<package>" holding_report "${${step}_output}")
    file(READ "${FIXTURE_DIR}/expected/${step}.txt" expected_holding)
    if(NOT holding_report STREQUAL expected_holding)
        message(FATAL_ERROR "${step} report differs:\n${holding_report}")
    endif()
    run_bone(holding_diff diff --no-source "${WORK_DIR}/holding_before" "${package}")
    string(FIND "${${step}_output}" "\n\n${holding_diff_output}" holding_diff_at)
    if(NOT holding_diff_result EQUAL 0 OR holding_diff_at EQUAL -1)
        message(FATAL_ERROR "${step}: the delta is not that of bone diff:\n${${step}_output}${holding_diff_output}")
    endif()
endforeach()

# An added function that mints says so, as in bone diff, and the summary
# counts it.
fresh_copy(minting)
run_bone(minting patch --no-behavior "${package}" "${WORK_DIR}/minting.patch")
expect_success(minting)
if(NOT minting_output MATCHES "\nadded public function shop.catalog::issue\n  holds: shop.catalog::Pass\n  authority: mints shop.catalog::Pass from nothing\n"
    OR NOT minting_output MATCHES "\n  authority: changed in 1 declaration \\(0 capability parameters added, 0 removed; 1 minting added\\)\n")
    message(FATAL_ERROR "minting report:\n${minting_output}")
endif()

# ---- A multi-operation patch, read from stdin, and its dry run ---------------

fresh_copy(dry_run)
run_bone(dry_run patch --no-behavior --dry-run "${package}" "${WORK_DIR}/multi.patch")
expect_success(dry_run)
expect_fixture_bytes(dry_run "${package}")

fresh_copy(multi)
run_bone_stdin(multi "${WORK_DIR}/multi.patch" patch --no-behavior "${package}" -)
expect_success(multi)
string(REPLACE "${package}" "<package>" multi_report "${multi_output}")
file(READ "${FIXTURE_DIR}/expected/multi.txt" expected_multi)
if(NOT multi_report STREQUAL expected_multi)
    message(FATAL_ERROR "multi report differs:\n${multi_report}")
endif()
string(REPLACE "wrote <package>" "dry run, would write <package>" expected_dry_run
    "${expected_multi}")
string(REPLACE "${WORK_DIR}/dry_run/package" "<package>" dry_run_report "${dry_run_output}")
if(NOT dry_run_report STREQUAL expected_dry_run)
    message(FATAL_ERROR "dry run report differs:\n${dry_run_report}")
endif()
run_bone(multi_test test "${package}")
if(NOT multi_test_result EQUAL 0 OR NOT multi_test_output MATCHES "2 tests, 2 passed, 0 failed")
    message(FATAL_ERROR "patched package tests: ${multi_test_output}${multi_test_error}")
endif()

# ---- Rejections leave the package byte-identical ----------------------------

fresh_copy(rejected)
run_bone(stale patch "${package}" "${WORK_DIR}/stale.patch")
expect_failure(stale 1
    "^bone: [^\n]*stale.patch:6: stale target 'shop.catalog::price_of': the patch expects base fp:0123456789abcdef, the package has fp:${PRICE_OF_FP}\nbone: patch rejected; nothing was written\n$")
run_bone(unknown patch "${package}" "${WORK_DIR}/unknown.patch")
expect_failure(unknown 1
    "^bone: [^\n]*unknown.patch:3: no declaration matches target 'shop.catalog::missing'\ncandidates:\n  record shop.catalog::Item  sem:1:[0-9a-f]+\n")
run_bone(failing patch "${package}" "${WORK_DIR}/failing.patch")
expect_failure(failing 1
    "^bone: the patched package does not check; nothing was written\nbone: positions below refer to the patched text\n[^\n]*/catalog.bone:[0-9]+:[0-9]+: error\\[BONE-TYPE-")
run_bone(identity patch "${package}" "${WORK_DIR}/identity.patch")
expect_failure(identity 1
    "replace would change the identity of 'shop.catalog::price_of' \\(to function shop.catalog::cost_of\\); use remove and add, or keep its kind and name\n")
run_bone(stable_identity patch "${package}" "${WORK_DIR}/stable_identity.patch")
expect_failure(stable_identity 1 "use remove and add, or keep its @stable token\n")
run_bone(duplicate patch "${package}" "${WORK_DIR}/duplicate.patch")
expect_failure(duplicate 1 "operations at lines 3 and 6 both target 'sem:1:${UNUSED_ID}'\n")
expect_fixture_bytes(rejections "${package}")

# A package that does not check is reported like `bone check` and not patched.
file(WRITE "${package}/main.bone" "module shop.main\n\npublic function broken() -> Int64 effects { pure } { return true }\n")
run_bone(not_checking patch "${package}" "${WORK_DIR}/remove.patch")
expect_failure(not_checking 1
    "^bone: '[^']*' does not check; the patch was not applied\n[^\n]*main.bone:3:[0-9]+: error\\[BONE-TYPE-")

# ---- Patch syntax errors (exit 2) -------------------------------------------

set(syntax_cases
    "no_header|replace x::y\n|:1: expected the header line 'bone-patch 1'"
    "no_operations|bone-patch 1\n\n|:2: patch contains no operations"
    "bad_operation|bone-patch 1\n\nrename x::y\n|:3: expected an operation"
    "no_base|bone-patch 1\n\nreplace x::y\n<<<\nfunction y() -> Int64 effects { pure } { return 1 }\n>>>\n|:3: replace requires a 'base fp:<16 hex digits>' line"
    "bad_base|bone-patch 1\n\nremove x::y\nbase fp:12345\n|:4: expected 'base fp:' followed by 16 hex digits"
    "unclosed|bone-patch 1\n\nadd shop.catalog\n<<<\nfunction y() -> Int64 effects { pure } { return 1 }\n|:4: text block opened here is not closed by a '>>>' line"
    "empty_block|bone-patch 1\n\nadd shop.catalog\n<<<\n\n>>>\n|:4: text block is empty"
    "no_block|bone-patch 1\n\nadd shop.catalog\n|:3: add requires a text block"
    "remove_block|bone-patch 1\n\nremove x::y\nbase fp:0123456789abcdef\n<<<\n|:5: remove does not take a text block"
    "stray_line|bone-patch 1\n\nadd shop.catalog\nbefore x::y\n|:4: unexpected line in add operation")
foreach(case IN LISTS syntax_cases)
    string(REPLACE "|" ";" parts "${case}")
    list(GET parts 0 name)
    list(GET parts 1 text)
    list(GET parts 2 message)
    file(WRITE "${WORK_DIR}/${name}.patch" "${text}")
    run_bone_stdin(syntax "${WORK_DIR}/${name}.patch" patch "${package}" -)
    string(FIND "${syntax_error}" "bone: patch syntax error at <stdin>${message}" at)
    if(NOT syntax_result EQUAL 2 OR NOT syntax_output STREQUAL "" OR NOT at EQUAL 0)
        message(FATAL_ERROR "syntax ${name}: ${syntax_result}\n${syntax_output}${syntax_error}")
    endif()
endforeach()

# ---- Usage errors -------------------------------------------------------------

run_bone(usage_one patch "${package}")
run_bone(usage_option patch --force "${package}" "${WORK_DIR}/remove.patch")
foreach(case usage_one usage_option)
    expect_failure(${case} 2 "^bone: patch accepts")
endforeach()
run_bone(missing_patch patch "${package}" "${WORK_DIR}/missing.patch")
expect_failure(missing_patch 1 "^bone: cannot open patch")
