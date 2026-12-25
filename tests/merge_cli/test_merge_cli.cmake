# Drives `bone merge` and `bone merge-file` on copies of the fixtures in the build
# directory; the fixtures themselves are only read.
#
# Each case under cases/<case>/ holds the files ours and theirs change relative
# to base/, .bone files and bone.package (and an optional <side>.remove listing
# files that side deletes).
# Expected reports name the work directory as <work>.
# Required: BONE_EXECUTABLE, FIXTURE_DIR, WORK_DIR.

function(run_bone name)
    execute_process(
        COMMAND "${BONE_EXECUTABLE}" ${ARGN}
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
    file(GLOB base_files "${FIXTURE_DIR}/base/*.bone")
    file(COPY ${base_files} DESTINATION "${directory}")
    if(case STREQUAL "")
        return()
    endif()
    if(IS_DIRECTORY "${FIXTURE_DIR}/cases/${case}/${side}")
        # file(COPY) skips a destination with the same timestamp as its source,
        # which every file has after a fresh checkout, so overwrite explicitly.
        file(GLOB overlay "${FIXTURE_DIR}/cases/${case}/${side}/*.bone"
            "${FIXTURE_DIR}/cases/${case}/${side}/bone.package")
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
    make_side("${directory}/base" "${case}" base)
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
run_bone(clean merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_merged(clean)
expect_text(clean "${clean_output}" clean.txt)
expect_file(clean "${dir}/merged/catalog.bone" clean_catalog.bone)
expect_file(clean "${dir}/merged/main.bone" clean_main.bone)
expect_same_file(clean "${dir}/merged/extra.bone" "${FIXTURE_DIR}/base/extra.bone")
file(GLOB leftovers "${dir}/*")
list(LENGTH leftovers leftover_count)
if(NOT leftover_count EQUAL 4)
    message(FATAL_ERROR "clean: unexpected files next to the output: ${leftovers}")
endif()
run_bone(clean_test test "${dir}/merged")
if(NOT clean_test_result EQUAL 0 OR NOT clean_test_output MATCHES "2 tests, 2 passed, 0 failed")
    message(FATAL_ERROR "clean: merged tests: ${clean_test_output}${clean_test_error}")
endif()

# --dry-run reports the same and writes nothing.
prepare(dry_run clean)
run_bone(dry_run merge --dry-run "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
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
run_bone(in_place merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/ours")
expect_merged(in_place)
if(NOT in_place_output MATCHES "\nwrote <work>/in_place/ours/catalog.bone\nwrote <work>/in_place/ours/main.bone\n\nchanged"
    OR in_place_output MATCHES "extra.bone")
    message(FATAL_ERROR "in place report:\n${in_place_output}")
endif()
expect_file(in_place "${dir}/ours/catalog.bone" clean_catalog.bone)
expect_file(in_place "${dir}/ours/main.bone" clean_main.bone)
file(GLOB in_place_files "${dir}/ours/*")
list(LENGTH in_place_files in_place_count)
if(NOT in_place_count EQUAL 3)
    message(FATAL_ERROR "in place: unexpected files: ${in_place_files}")
endif()

# Both sides make the same change.
prepare(identical identical)
run_bone(identical merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_merged(identical)
expect_text(identical "${identical_output}" identical.txt)
expect_same_file(identical "${dir}/merged/catalog.bone" "${dir}/ours/catalog.bone")

# A removal on one side and an unrelated change on the other.
prepare(removal removal)
run_bone(removal merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_merged(removal)
expect_text(removal "${removal_output}" removal.txt)
expect_file(removal "${dir}/merged/catalog.bone" removal_catalog.bone)

# Additions on both sides, one of them identical.
prepare(additions additions)
run_bone(additions merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_merged(additions)
expect_text(additions "${additions_output}" additions.txt)
expect_file(additions "${dir}/merged/catalog.bone" additions_catalog.bone)

# Theirs moves a declaration to another file (deleting the old one); ours
# changes it. The change follows the move.
prepare(moved moved)
run_bone(moved merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_merged(moved)
expect_text(moved "${moved_output}" moved.txt)
expect_file(moved "${dir}/merged/catalog.bone" moved_catalog.bone)
expect_nothing_written(moved "${dir}/merged/extra.bone")

# ---- Package mode: conflicts --------------------------------------------------

# Changed differently on both sides, removed versus changed, added on both
# sides with different text.
prepare(conflicts conflicts)
run_bone(conflicts merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_result(conflicts 1)
expect_text(conflicts "${conflicts_output}" conflicts.txt)
if(NOT conflicts_error STREQUAL "")
    message(FATAL_ERROR "conflicts: unexpected stderr:\n${conflicts_error}")
endif()
expect_nothing_written(conflicts "${dir}/merged")

# Module lines that disagree.
prepare(module module)
run_bone(module merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_result(module 1)
expect_text(module "${module_output}" module.txt)
expect_nothing_written(module "${dir}/merged")

# Ours changes a signature; theirs adds a caller of the old one. Each side
# checks, the text merge is clean, and the merged package does not check.
prepare(semantic semantic)
run_bone(semantic_ours check "${dir}/ours")
run_bone(semantic_theirs check "${dir}/theirs")
expect_result(semantic_ours 0)
expect_result(semantic_theirs 0)
run_bone(semantic merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_result(semantic 1)
if(NOT semantic_output STREQUAL "")
    message(FATAL_ERROR "semantic: unexpected stdout:\n${semantic_output}")
endif()
expect_text(semantic "${semantic_error}" semantic.txt)
expect_nothing_written(semantic "${dir}/merged")

# An input that does not check is named, with its diagnostics.
prepare(broken broken)
run_bone(broken merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_result(broken 1)
if(NOT broken_output STREQUAL ""
    OR NOT broken_error MATCHES "^bone: theirs '<work>/broken/theirs' does not check; nothing was merged\n<work>/broken/theirs/main.bone:7:[0-9]+: error\\[BONE-")
    message(FATAL_ERROR "broken:\n${broken_output}${broken_error}")
endif()
expect_nothing_written(broken "${dir}/merged")

# ---- Package mode: boundaries ---------------------------------------------------

# Theirs adds a manifest line that ours does not: the manifest is not merged,
# so the change is a conflict.
prepare(boundary_conflict boundary_conflict)
run_bone(boundary_conflict merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_result(boundary_conflict 1)
expect_text(boundary_conflict "${boundary_conflict_output}" boundary_conflict.txt)
expect_nothing_written(boundary_conflict "${dir}/merged")

# Both add the same line: the merge reports the change, and a merge written to
# a new directory does not copy the manifest.
prepare(boundary_shared boundary_shared)
run_bone(boundary_shared merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_merged(boundary_shared)
expect_text(boundary_shared "${boundary_shared_output}" boundary_shared.txt)
expect_nothing_written(boundary_shared "${dir}/merged/bone.package")

# Ours denies Console in shop.main; theirs adds a function there that holds
# one. Each side checks; the merged package, checked with ours' manifest, does
# not.
prepare(boundary_semantic boundary_semantic)
run_bone(boundary_semantic_ours check "${dir}/ours")
run_bone(boundary_semantic_theirs check "${dir}/theirs")
expect_result(boundary_semantic_ours 0)
expect_result(boundary_semantic_theirs 0)
run_bone(boundary_semantic merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_result(boundary_semantic 1)
if(NOT boundary_semantic_error MATCHES "error\\[BONE-BOUNDARY-001\\]: function shop.main::show holds capability Console, which bone.package:1 denies in shop.main\n")
    message(FATAL_ERROR "boundary_semantic:\n${boundary_semantic_output}${boundary_semantic_error}")
endif()
expect_nothing_written(boundary_semantic "${dir}/merged")

# ---- Package mode: held capabilities --------------------------------------------

# Each side's contract delta in a conflict says how what the declaration
# holds changed: against base, and for a declaration both sides added, theirs
# against ours. An added declaration is listed with all it holds.
prepare(holding holding)
run_bone(holding merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_result(holding 1)
expect_text(holding "${holding_output}" holding.txt)
expect_nothing_written(holding "${dir}/merged")

# A declaration one side removed is listed with what it held in base, and one
# that held nothing without such a line.
prepare(holding_removed holding_removed)
run_bone(holding_removed merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_result(holding_removed 1)
expect_text(holding_removed "${holding_removed_output}" holding_removed.txt)
expect_nothing_written(holding_removed "${dir}/merged")

# So do the deltas of a semantic conflict: theirs' function comes to hold a
# Console, which ours denies there.
prepare(holding_semantic holding_semantic)
run_bone(holding_semantic merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_result(holding_semantic 1)
if(NOT holding_semantic_error MATCHES "\n      authority added: console: borrow capability Console\n      holds added: Console\n      changed: body\n")
    message(FATAL_ERROR "holding_semantic:\n${holding_semantic_output}${holding_semantic_error}")
endif()

# An added declaration is listed with what it mints or narrows, and a
# declaration both sides added says, theirs against ours, how that changed.
prepare(minting minting)
run_bone(minting merge "${dir}/base" "${dir}/ours" "${dir}/theirs" -o "${dir}/merged")
expect_result(minting 1)
expect_text(minting "${minting_output}" minting.txt)
expect_nothing_written(minting "${dir}/merged")

# ---- Package mode: usage --------------------------------------------------------

run_bone(no_output merge "${WORK_DIR}/clean/base" "${WORK_DIR}/clean/ours" "${WORK_DIR}/clean/theirs")
expect_result(no_output 2)
run_bone(two_inputs merge "${WORK_DIR}/clean/base" "${WORK_DIR}/clean/ours" -o "${WORK_DIR}/x")
expect_result(two_inputs 2)
run_bone(not_empty merge "${WORK_DIR}/clean/base" "${WORK_DIR}/clean/ours"
    "${WORK_DIR}/clean/theirs" -o "${WORK_DIR}/clean/base")
expect_result(not_empty 2)
if(NOT not_empty_error MATCHES "is not empty")
    message(FATAL_ERROR "not_empty: ${not_empty_error}")
endif()
run_bone(mixed merge "${WORK_DIR}/clean/base" "${WORK_DIR}/clean/ours/main.bone"
    "${WORK_DIR}/clean/theirs" -o "${WORK_DIR}/mixed")
expect_result(mixed 2)

# ---- File mode ------------------------------------------------------------------

set(files "${WORK_DIR}/files")
file(MAKE_DIRECTORY "${files}")
foreach(name catalog main)
    file(COPY_FILE "${FIXTURE_DIR}/cases/clean/ours/${name}.bone" "${files}/${name}_ours.bone")
    run_bone(file_${name} merge-file "${FIXTURE_DIR}/base/${name}.bone" "${files}/${name}_ours.bone"
        "${FIXTURE_DIR}/cases/clean/theirs/${name}.bone" "${name}.bone")
    expect_merged(file_${name})
    if(NOT file_${name}_output STREQUAL "")
        message(FATAL_ERROR "file mode ${name}: unexpected stdout:\n${file_${name}_output}")
    endif()
    # The same result as package mode.
    expect_file(file_${name} "${files}/${name}_ours.bone" clean_${name}.bone)
endforeach()

file(COPY_FILE "${FIXTURE_DIR}/cases/conflicts/ours/catalog.bone" "${files}/conflict_ours.bone")
run_bone(file_conflict merge-file "${FIXTURE_DIR}/base/catalog.bone" "${files}/conflict_ours.bone"
    "${FIXTURE_DIR}/cases/conflicts/theirs/catalog.bone" "shop/catalog.bone")
expect_result(file_conflict 1)
expect_text(file_conflict "${file_conflict_error}" conflicts_file.txt)
expect_file(file_conflict "${files}/conflict_ours.bone" conflicts_markers.bone)

file(COPY_FILE "${FIXTURE_DIR}/cases/clean/ours/catalog.bone" "${files}/unparsable_ours.bone")
file(WRITE "${files}/unparsable_theirs.bone" "module shop.catalog\n\npublic function (\n")
run_bone(file_unparsable merge-file "${FIXTURE_DIR}/base/catalog.bone"
    "${files}/unparsable_ours.bone" "${files}/unparsable_theirs.bone" "catalog.bone")
expect_result(file_unparsable 2)
if(NOT file_unparsable_error MATCHES "^bone: merge-file catalog.bone: the theirs version does not parse; leaving the file for git to report as conflicted\n")
    message(FATAL_ERROR "file_unparsable: ${file_unparsable_error}")
endif()
expect_same_file(file_unparsable "${files}/unparsable_ours.bone"
    "${FIXTURE_DIR}/cases/clean/ours/catalog.bone")
file(GLOB file_leftovers "${files}/*")
list(LENGTH file_leftovers file_count)
if(NOT file_count EQUAL 5)
    message(FATAL_ERROR "file mode left files behind: ${file_leftovers}")
endif()

run_bone(file_usage merge-file "${FIXTURE_DIR}/base/catalog.bone" "${files}/catalog_ours.bone")
expect_result(file_usage 2)

# Imports merge as a set of names: ours' group loses the name theirs removed and
# gains the one theirs added for its module; a name for a module ours does not
# group gets a line of its own.
set(grouped "${WORK_DIR}/grouped")
file(MAKE_DIRECTORY "${grouped}")
file(COPY_FILE "${FIXTURE_DIR}/grouped/ours.bone" "${grouped}/main_ours.bone")
run_bone(file_grouped merge-file "${FIXTURE_DIR}/grouped/base.bone" "${grouped}/main_ours.bone"
    "${FIXTURE_DIR}/grouped/theirs.bone" "main.bone")
expect_merged(file_grouped)
expect_file(file_grouped "${grouped}/main_ours.bone" grouped_main.bone)
