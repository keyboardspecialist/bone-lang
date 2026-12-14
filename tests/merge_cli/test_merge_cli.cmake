# Drives `sol merge` and `sol merge-file` on copies of the fixtures in the build
# directory; the fixtures themselves are only read.
#
# Each case under cases/<case>/ holds the files ours and theirs change relative
# to base/ (and an optional <side>.remove listing files that side deletes).
# Expected reports name the work directory as <work>.
# Required: SOL_EXECUTABLE, FIXTURE_DIR, WORK_DIR.

function(run_sol name)
    execute_process(
        COMMAND "${SOL_EXECUTABLE}" ${ARGN}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    string(REPLACE "${WORK_DIR}" "<work>" output "${output}")
    string(REPLACE "${WORK_DIR}" "<work>" error "${error}")
    set("${name}_result" "${result}" PARENT_SCOPE)
    set("${name}_output" "${output}" PARENT_SCOPE)
    set("${name}_error" "${error}" PARENT_SCOPE)
endfunction()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

# Builds directory from base/ and, unless case is empty, the case's overlay for side.
function(make_side directory case side)
    file(MAKE_DIRECTORY "${directory}")
    file(GLOB base_files "${FIXTURE_DIR}/base/*.sol")
    file(COPY ${base_files} DESTINATION "${directory}")
    if(case STREQUAL "")
        return()
    endif()
    if(IS_DIRECTORY "${FIXTURE_DIR}/cases/${case}/${side}")
        # file(COPY) skips a destination with the same timestamp as its source,
        # which every file has after a fresh checkout, so overwrite explicitly.
        file(GLOB overlay "${FIXTURE_DIR}/cases/${case}/${side}/*.sol")
        foreach(source IN LISTS overlay)
            get_filename_component(name "${source}" NAME)
            configure_file("${source}" "${directory}/${name}" COPYONLY)
        endforeach()
    endif()
    if(EXISTS "${FIXTURE_DIR}/cases/${case}/${side}.remove")
        file(STRINGS "${FIXTURE_DIR}/cases/${case}/${side}.remove" removed)
        foreach(name IN LISTS removed)
            file(REMOVE "${directory}/${name}")
        endforeach()
    endif()
endfunction()

# Prepares <work>/<name>/{base,ours,theirs} from fixture case <case>.
function(prepare name case)
    set(directory "${WORK_DIR}/${name}")
    file(REMOVE_RECURSE "${directory}")
    make_side("${directory}/base" "" base)
    make_side("${directory}/ours" "${case}" ours)
    make_side("${directory}/theirs" "${case}" theirs)
    set(dir "${directory}" PARENT_SCOPE)
endfunction()

function(expect_text name actual expected_file)
    file(READ "${FIXTURE_DIR}/expected/${expected_file}" expected)
    if(NOT actual STREQUAL expected)
        message(FATAL_ERROR "${name}: differs from expected/${expected_file}:\n${actual}")
    endif()
endfunction()

function(expect_file name actual_path expected_file)
    if(NOT EXISTS "${actual_path}")
        message(FATAL_ERROR "${name}: ${actual_path} was not written")
    endif()
    file(READ "${actual_path}" actual)
    expect_text("${name}" "${actual}" "${expected_file}")
endfunction()

function(expect_result name code)
    if(NOT ${name}_result EQUAL ${code})
        message(FATAL_ERROR "${name}: expected exit ${code}, got ${${name}_result}\n"
            "${${name}_output}${${name}_error}")
    endif()
endfunction()

function(expect_merged name)
    expect_result(${name} 0)
    if(NOT ${name}_error STREQUAL "")
        message(FATAL_ERROR "${name}: unexpected stderr:\n${${name}_error}")
    endif()
endfunction()

function(expect_nothing_written name path)
    if(EXISTS "${path}")
        message(FATAL_ERROR "${name}: ${path} was written")
    endif()
endfunction()

function(expect_same_file name left right)
    file(SHA256 "${left}" left_hash)
    file(SHA256 "${right}" right_hash)
    if(NOT left_hash STREQUAL right_hash)
        file(READ "${left}" text)
        message(FATAL_ERROR "${name}: ${left} differs from ${right}:\n${text}")
    endif()
endfunction()

# ---- Package mode: clean merges ---------------------------------------------

# Changes to different declarations, additions on both sides, `use` lines added
# by both sides, a changed doc comment and a changed free comment.
prepare(clean clean)
run_sol(clean merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_merged(clean)
expect_text(clean "${clean_output}" clean.txt)
expect_file(clean "${dir}/merged/catalog.sol" clean_catalog.sol)
expect_file(clean "${dir}/merged/main.sol" clean_main.sol)
expect_same_file(clean "${dir}/merged/extra.sol" "${FIXTURE_DIR}/base/extra.sol")
file(GLOB leftovers "${dir}/*")
list(LENGTH leftovers leftover_count)
if(NOT leftover_count EQUAL 4)
    message(FATAL_ERROR "clean: unexpected files next to the output: ${leftovers}")
endif()
run_sol(clean_test test "${dir}/merged")
if(NOT clean_test_result EQUAL 0 OR NOT clean_test_output MATCHES "2 tests, 2 passed, 0 failed")
    message(FATAL_ERROR "clean: merged tests: ${clean_test_output}${clean_test_error}")
endif()

# --dry-run reports the same and writes nothing.
prepare(dry_run clean)
run_sol(dry_run merge --dry-run "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_merged(dry_run)
file(READ "${FIXTURE_DIR}/expected/clean.txt" expected_dry_run)
string(REPLACE "wrote <work>/clean/" "dry run, would write <work>/dry_run/"
    expected_dry_run "${expected_dry_run}")
if(NOT dry_run_output STREQUAL expected_dry_run)
    message(FATAL_ERROR "dry run report differs:\n${dry_run_output}")
endif()
expect_nothing_written(dry_run "${dir}/merged")

# Merging into ours' own directory rewrites only the files that change.
prepare(in_place clean)
run_sol(in_place merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/ours")
expect_merged(in_place)
if(NOT in_place_output MATCHES "\nwrote <work>/in_place/ours/catalog.sol\nwrote <work>/in_place/ours/main.sol\n\nchanged"
    OR in_place_output MATCHES "extra.sol")
    message(FATAL_ERROR "in place report:\n${in_place_output}")
endif()
expect_file(in_place "${dir}/ours/catalog.sol" clean_catalog.sol)
expect_file(in_place "${dir}/ours/main.sol" clean_main.sol)
file(GLOB in_place_files "${dir}/ours/*")
list(LENGTH in_place_files in_place_count)
if(NOT in_place_count EQUAL 3)
    message(FATAL_ERROR "in place: unexpected files: ${in_place_files}")
endif()

# Both sides make the same change.
prepare(identical identical)
run_sol(identical merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_merged(identical)
expect_text(identical "${identical_output}" identical.txt)
expect_same_file(identical "${dir}/merged/catalog.sol" "${dir}/ours/catalog.sol")

# A removal on one side and an unrelated change on the other.
prepare(removal removal)
run_sol(removal merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_merged(removal)
expect_text(removal "${removal_output}" removal.txt)
expect_file(removal "${dir}/merged/catalog.sol" removal_catalog.sol)

# Additions on both sides, one of them identical.
prepare(additions additions)
run_sol(additions merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_merged(additions)
expect_text(additions "${additions_output}" additions.txt)
expect_file(additions "${dir}/merged/catalog.sol" additions_catalog.sol)

# Theirs moves a declaration to another file (deleting the old one); ours
# changes it. The change follows the move.
prepare(moved moved)
run_sol(moved merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_merged(moved)
expect_text(moved "${moved_output}" moved.txt)
expect_file(moved "${dir}/merged/catalog.sol" moved_catalog.sol)
expect_nothing_written(moved "${dir}/merged/extra.sol")

# ---- Package mode: conflicts --------------------------------------------------

# Changed differently on both sides, removed versus changed, added on both
# sides with different text.
prepare(conflicts conflicts)
run_sol(conflicts merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_result(conflicts 1)
expect_text(conflicts "${conflicts_output}" conflicts.txt)
if(NOT conflicts_error STREQUAL "")
    message(FATAL_ERROR "conflicts: unexpected stderr:\n${conflicts_error}")
endif()
expect_nothing_written(conflicts "${dir}/merged")

# Module lines that disagree.
prepare(module module)
run_sol(module merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_result(module 1)
expect_text(module "${module_output}" module.txt)
expect_nothing_written(module "${dir}/merged")

# Ours changes a signature; theirs adds a caller of the old one. Each side
# checks, the text merge is clean, and the merged package does not check.
prepare(semantic semantic)
run_sol(semantic_ours check "${dir}/ours")
run_sol(semantic_theirs check "${dir}/theirs")
expect_result(semantic_ours 0)
expect_result(semantic_theirs 0)
run_sol(semantic merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_result(semantic 1)
if(NOT semantic_output STREQUAL "")
    message(FATAL_ERROR "semantic: unexpected stdout:\n${semantic_output}")
endif()
expect_text(semantic "${semantic_error}" semantic.txt)
expect_nothing_written(semantic "${dir}/merged")

# An input that does not check is named, with its diagnostics.
prepare(broken broken)
run_sol(broken merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_result(broken 1)
if(NOT broken_output STREQUAL ""
    OR NOT broken_error MATCHES "^sol: theirs '<work>/broken/theirs' does not check; nothing was merged\n<work>/broken/theirs/main.sol:7:[0-9]+: error\\[SOL-")
    message(FATAL_ERROR "broken:\n${broken_output}${broken_error}")
endif()
expect_nothing_written(broken "${dir}/merged")

# ---- Package mode: usage --------------------------------------------------------

run_sol(no_output merge "${WORK_DIR}/clean/base" "${WORK_DIR}/clean/ours" "${WORK_DIR}/clean/theirs")
expect_result(no_output 2)
run_sol(two_inputs merge "${WORK_DIR}/clean/base" "${WORK_DIR}/clean/ours" -o "${WORK_DIR}/x")
expect_result(two_inputs 2)
run_sol(not_empty merge "${WORK_DIR}/clean/base" "${WORK_DIR}/clean/ours"
    "${WORK_DIR}/clean/theirs" -o "${WORK_DIR}/clean/base")
expect_result(not_empty 2)
if(NOT not_empty_error MATCHES "is not empty")
    message(FATAL_ERROR "not_empty: ${not_empty_error}")
endif()
run_sol(mixed merge "${WORK_DIR}/clean/base" "${WORK_DIR}/clean/ours/main.sol"
    "${WORK_DIR}/clean/theirs" -o "${WORK_DIR}/mixed")
expect_result(mixed 2)

# ---- File mode ------------------------------------------------------------------

set(files "${WORK_DIR}/files")
file(MAKE_DIRECTORY "${files}")
foreach(name catalog main)
    file(COPY_FILE "${FIXTURE_DIR}/cases/clean/ours/${name}.sol" "${files}/${name}_ours.sol")
    run_sol(file_${name} merge-file "${FIXTURE_DIR}/base/${name}.sol" "${files}/${name}_ours.sol"
        "${FIXTURE_DIR}/cases/clean/theirs/${name}.sol" "${name}.sol")
    expect_merged(file_${name})
    if(NOT file_${name}_output STREQUAL "")
        message(FATAL_ERROR "file mode ${name}: unexpected stdout:\n${file_${name}_output}")
    endif()
    # The same result as package mode.
    expect_file(file_${name} "${files}/${name}_ours.sol" clean_${name}.sol)
endforeach()

file(COPY_FILE "${FIXTURE_DIR}/cases/conflicts/ours/catalog.sol" "${files}/conflict_ours.sol")
run_sol(file_conflict merge-file "${FIXTURE_DIR}/base/catalog.sol" "${files}/conflict_ours.sol"
    "${FIXTURE_DIR}/cases/conflicts/theirs/catalog.sol" "shop/catalog.sol")
expect_result(file_conflict 1)
expect_text(file_conflict "${file_conflict_error}" conflicts_file.txt)
expect_file(file_conflict "${files}/conflict_ours.sol" conflicts_markers.sol)

file(COPY_FILE "${FIXTURE_DIR}/cases/clean/ours/catalog.sol" "${files}/unparsable_ours.sol")
file(WRITE "${files}/unparsable_theirs.sol" "module shop.catalog\n\npublic function (\n")
run_sol(file_unparsable merge-file "${FIXTURE_DIR}/base/catalog.sol"
    "${files}/unparsable_ours.sol" "${files}/unparsable_theirs.sol" "catalog.sol")
expect_result(file_unparsable 2)
if(NOT file_unparsable_error MATCHES "^sol: merge-file catalog.sol: the theirs version does not parse; leaving the file for git to report as conflicted\n")
    message(FATAL_ERROR "file_unparsable: ${file_unparsable_error}")
endif()
expect_same_file(file_unparsable "${files}/unparsable_ours.sol"
    "${FIXTURE_DIR}/cases/clean/ours/catalog.sol")
file(GLOB file_leftovers "${files}/*")
list(LENGTH file_leftovers file_count)
if(NOT file_count EQUAL 5)
    message(FATAL_ERROR "file mode left files behind: ${file_leftovers}")
endif()

run_sol(file_usage merge-file "${FIXTURE_DIR}/base/catalog.sol" "${files}/catalog_ours.sol")
expect_result(file_usage 2)

# Imports merge as a set of names: ours' group loses the name theirs removed and
# gains the one theirs added for its module; a name for a module ours does not
# group gets a line of its own.
set(grouped "${WORK_DIR}/grouped")
file(MAKE_DIRECTORY "${grouped}")
file(COPY_FILE "${FIXTURE_DIR}/grouped/ours.sol" "${grouped}/main_ours.sol")
run_sol(file_grouped merge-file "${FIXTURE_DIR}/grouped/base.sol" "${grouped}/main_ours.sol"
    "${FIXTURE_DIR}/grouped/theirs.sol" "main.sol")
expect_merged(file_grouped)
expect_file(file_grouped "${grouped}/main_ours.sol" grouped_main.sol)
