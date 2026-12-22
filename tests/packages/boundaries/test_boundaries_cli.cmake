# Boundaries (confine and deny lines in bone.package) at the command line:
# malformed lines stop the load, JSON gives the manifest line as a secondary
# location, `bone contracts` prints the lines as a header, and `bone patch`
# rejects a patch that breaks a boundary. The diagnostics of the check itself
# are covered by the corpus cases tests/programs/boundary_*.
# Required: BONE_EXECUTABLE, FIXTURE_DIR (this directory), PROGRAMS_DIR
# (tests/programs), WORK_DIR.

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

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

# ---- Malformed lines ------------------------------------------------------------

set(expected_form "expected 'dependency NAME = \"PATH\"', 'confine CAPABILITIES to PLACES' or 'deny CAPABILITIES in PLACES'")
set(malformed
    "confine Console"
    "confine to app"
    "confine Console to"
    "confine Console, to app"
    "confine Console to app,"
    "deny Console to app"
    "confine Console in app"
    "confine a.b to app"
    "confine ::Console to app"
    "confine Console to app.*.*"
    "confine Console to app extra"
    "deny Console in \"../outside\""
    "deny Console in \"/absolute\""
    "deny Console in \"a//b\""
    "deny Console in \"./a\""
    "deny Console in \"a/\""
    "deny Console in \"\""
    "deny Console in \"src")
set(index 0)
foreach(line IN LISTS malformed)
    math(EXPR index "${index} + 1")
    set(package "${WORK_DIR}/malformed_${index}")
    file(MAKE_DIRECTORY "${package}")
    file(WRITE "${package}/bone.package" "\n${line}\n")
    file(WRITE "${package}/main.bone" "module main\n\npublic function one() -> Int64 effects { pure } {\n    return 1\n}\n")
    run_bone(load check "${package}")
    if(NOT load_result EQUAL 1 OR NOT load_error MATCHES "^bone: [^\n]*/malformed_${index}/bone.package:2: ")
        message(FATAL_ERROR "'${line}': expected a load error at line 2, got ${load_result}: ${load_output}${load_error}")
    endif()
    string(FIND "${load_error}" "${expected_form}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "'${line}': the load error does not name the forms: ${load_error}")
    endif()
    run_bone(json check --diagnostic-format=json "${package}")
    if(NOT json_result EQUAL 1 OR NOT json_output MATCHES "\"schema\":\"bone.cli-error/1\",\"kind\":\"load\"")
        message(FATAL_ERROR "'${line}': expected a bone.cli-error load object, got ${json_result}: ${json_output}${json_error}")
    endif()
endforeach()

# Every well-formed line loads: spaces and tabs around tokens, blank lines,
# several capabilities and places, and the three kinds of place.
set(package "${WORK_DIR}/well_formed")
file(MAKE_DIRECTORY "${package}/src/ui")
file(WRITE "${package}/bone.package"
    "\n  confine\tConsole ,ErrorConsole\tto  app , ui.*  \n\ndeny Console in \"src/ui\"\n")
file(WRITE "${package}/src/app.bone" "module app\n\npublic function one() -> Int64 effects { pure } {\n    return 1\n}\n")
file(WRITE "${package}/src/ui/panel.bone" "module ui.panel\n\npublic function two() -> Int64 effects { pure } {\n    return 2\n}\n")
run_bone(well_formed check "${package}")
if(NOT well_formed_result EQUAL 0)
    message(FATAL_ERROR "well-formed lines: ${well_formed_result}: ${well_formed_output}${well_formed_error}")
endif()

# ---- The manifest line as a secondary location ----------------------------------

run_bone(located check --diagnostic-format=json "${PROGRAMS_DIR}/boundary_holding_rejected")
if(NOT located_result EQUAL 1 OR NOT located_output MATCHES
    "\"code\":\"BONE-BOUNDARY-001\",\"severity\":\"error\",\"message\":\"function ui.main::launch holds capability Console, which bone.package:2 denies in ui.\\*\",\"locations\":\\[{\"file\":\"[^\"]*/boundary_holding_rejected/src/main.bone\",\"start\":{\"line\":4,\"column\":24},\"end\":{\"line\":4,\"column\":31},\"role\":\"primary\"},{\"file\":\"[^\"]*/boundary_holding_rejected/bone.package\",\"start\":{\"line\":2,\"column\":1},\"end\":{\"line\":2,\"column\":21},\"role\":\"secondary\"}\\]}")
    message(FATAL_ERROR "JSON locations: ${located_result}: ${located_output}${located_error}")
endif()
# The manifest's own errors have the manifest as their only location.
run_bone(manifest_errors check --diagnostic-format=json "${PROGRAMS_DIR}/boundary_manifest_rejected")
if(NOT manifest_errors_result EQUAL 1 OR NOT manifest_errors_output MATCHES
    "^\\[{\"schema\":\"bone.diagnostic/1\",\"code\":\"BONE-BOUNDARY-003\",[^\n]*\"locations\":\\[{\"file\":\"[^\"]*/boundary_manifest_rejected/bone.package\",\"start\":{\"line\":2,\"column\":9},\"end\":{\"line\":2,\"column\":13},\"role\":\"primary\"}\\]}")
    message(FATAL_ERROR "manifest error locations: ${manifest_errors_output}${manifest_errors_error}")
endif()

# ---- bone contracts: the lines as a header --------------------------------------

run_bone(contracts contracts "${PROGRAMS_DIR}/boundary_allowed")
if(NOT contracts_result EQUAL 0 OR NOT contracts_output MATCHES
    "^// confine Console to app, tools\\.\\*\n// confine Console to counting\\.tally\n// deny Console in \"src/tools/quiet\"\n// confine vault::Key to app\n\nmodule ")
    message(FATAL_ERROR "contracts header: ${contracts_result}: ${contracts_output}${contracts_error}")
endif()
run_bone(no_header contracts "${PROGRAMS_DIR}/package_dependencies")
if(NOT no_header_result EQUAL 0 OR no_header_output MATCHES "^//")
    message(FATAL_ERROR "contracts without boundaries: ${no_header_output}${no_header_error}")
endif()

# ---- bone patch: a patch that breaks a boundary is rejected ----------------------

file(COPY "${FIXTURE_DIR}/patched" DESTINATION "${WORK_DIR}")
set(package "${WORK_DIR}/patched")
run_bone(patch patch "${package}" "${FIXTURE_DIR}/sneak.patch")
if(NOT patch_result EQUAL 1 OR NOT patch_error MATCHES
    "^bone: the patched package does not check; nothing was written\nbone: positions below refer to the patched text\n[^\n]*/ui.bone:7:23: error\\[BONE-BOUNDARY-001\\]: function shop.ui::sneak holds capability Console, which bone.package:1 denies in shop.ui\n[^\n]*/patched/bone.package:1:1: note: the line this breaks\n")
    message(FATAL_ERROR "patch: ${patch_result}: ${patch_output}${patch_error}")
endif()
foreach(name bone.package app.bone ui.bone)
    file(SHA256 "${package}/${name}" written)
    file(SHA256 "${FIXTURE_DIR}/patched/${name}" fixture)
    if(NOT written STREQUAL fixture)
        message(FATAL_ERROR "patch: ${name} was changed")
    endif()
endforeach()
