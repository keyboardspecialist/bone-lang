# Uses `bone merge-file` as a git merge driver in a temporary repository under
# WORK_DIR. Passes without doing anything when git is not on PATH. Git runs
# with HOME set to the work directory and without system or global
# configuration, so neither the user's settings nor this source repository are
# read or changed.
# Required: BONE_EXECUTABLE, FIXTURE_DIR, WORK_DIR.

find_program(GIT_EXECUTABLE git)
if(NOT GIT_EXECUTABLE)
    message(STATUS "git is not on PATH; skipping the merge driver test")
    return()
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(ENV{HOME} "${WORK_DIR}")
set(ENV{GIT_CONFIG_NOSYSTEM} "1")
set(ENV{GIT_CONFIG_GLOBAL} "${WORK_DIR}/no-global-config")
foreach(variable GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE GIT_OBJECT_DIRECTORY GIT_CONFIG
    GIT_CONFIG_PARAMETERS GIT_CEILING_DIRECTORIES)
    unset(ENV{${variable}})
endforeach()
set(ENV{GIT_CEILING_DIRECTORIES} "${WORK_DIR}")

set(git_identity -c user.name=Bone -c user.email=bone@example.invalid
    -c init.defaultBranch=main -c commit.gpgsign=false -c core.autocrlf=false)

# Runs git in the repository <repo>.
function(git name repo)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" ${git_identity} -C "${repo}" ${ARGN}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    set("${name}_result" "${result}" PARENT_SCOPE)
    set("${name}_output" "${output}" PARENT_SCOPE)
    set("${name}_error" "${error}" PARENT_SCOPE)
endfunction()

function(git_ok repo)
    git(step "${repo}" ${ARGN})
    if(NOT step_result EQUAL 0)
        message(FATAL_ERROR "git ${ARGN} failed (${step_result}):\n${step_output}${step_error}")
    endif()
endfunction()

function(edit path from to)
    file(READ "${path}" text)
    string(FIND "${text}" "${from}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "edit: '${from}' not found in ${path}")
    endif()
    string(REPLACE "${from}" "${to}" text "${text}")
    file(WRITE "${path}" "${text}")
endfunction()

set(base_text [=[module app.core

/// Adds one.
public function first(value: Int64) -> Int64
effects { pure }
{
    return value + 1
}

/// Adds two.
public function second(value: Int64) -> Int64
effects { pure }
{
    return value + 2
}

test "first adds one" first(1) == 2
test "second adds two" second(1) == 3
]=])

# A repository whose main branch (ours) and theirs branch start from base_text.
function(make_repository repo)
    file(MAKE_DIRECTORY "${repo}")
    git_ok("${repo}" init -q)
    file(WRITE "${repo}/core.bone" "${base_text}")
    file(WRITE "${repo}/.gitattributes" "*.bone merge=bone\n")
    git_ok("${repo}" add core.bone .gitattributes)
    git_ok("${repo}" commit -q -m base)
    git_ok("${repo}" branch theirs)
endfunction()

function(commit_on repo branch message)
    git_ok("${repo}" checkout -q "${branch}")
    git_ok("${repo}" commit -q -a -m "${message}")
endfunction()

function(use_driver repo)
    git_ok("${repo}" config merge.bone.name "Bone declaration-level merge")
    git_ok("${repo}" config merge.bone.driver "'${BONE_EXECUTABLE}' merge-file %O %A %B %P")
endfunction()

# ---- (a) Adjacent declarations: git's line merge conflicts, the driver does not

set(repo "${WORK_DIR}/adjacent")
make_repository("${repo}")
# Each branch changes one function and its test; the tests are on adjacent lines.
edit("${repo}/core.bone" "    return value + 1\n" "    return value + 10\n")
edit("${repo}/core.bone" "first(1) == 2" "first(1) == 11")
commit_on("${repo}" main ours)
git_ok("${repo}" checkout -q theirs)
edit("${repo}/core.bone" "    return value + 2\n" "    return value + 20\n")
edit("${repo}/core.bone" "second(1) == 3" "second(1) == 21")
commit_on("${repo}" theirs theirs)
git_ok("${repo}" checkout -q main)

# Without the driver configured, git falls back to its line merge.
git(line_merge "${repo}" merge --no-edit theirs)
message(STATUS "git merge without the driver (exit ${line_merge_result}):\n${line_merge_output}${line_merge_error}")
if(line_merge_result EQUAL 0 OR NOT line_merge_output MATCHES "CONFLICT \\(content\\): Merge conflict in core.bone")
    message(FATAL_ERROR "expected git's line merge to conflict:\n${line_merge_output}${line_merge_error}")
endif()
git_ok("${repo}" merge --abort)

use_driver("${repo}")
git(driver_merge "${repo}" merge --no-edit theirs)
message(STATUS "git merge with the driver (exit ${driver_merge_result}):\n${driver_merge_output}${driver_merge_error}")
if(NOT driver_merge_result EQUAL 0)
    message(FATAL_ERROR "the driver merge failed:\n${driver_merge_output}${driver_merge_error}")
endif()
file(READ "${repo}/core.bone" merged)
set(expected [=[module app.core

/// Adds one.
public function first(value: Int64) -> Int64
effects { pure }
{
    return value + 10
}

/// Adds two.
public function second(value: Int64) -> Int64
effects { pure }
{
    return value + 20
}

test "first adds one" first(1) == 11
test "second adds two" second(1) == 21
]=])
if(NOT merged STREQUAL expected)
    message(FATAL_ERROR "driver merge result differs:\n${merged}")
endif()
git(status "${repo}" status --porcelain)
if(NOT status_output STREQUAL "")
    message(FATAL_ERROR "the driver merge left changes behind:\n${status_output}")
endif()
execute_process(COMMAND "${BONE_EXECUTABLE}" test "${repo}/core.bone"
    RESULT_VARIABLE check_result OUTPUT_VARIABLE check_output ERROR_VARIABLE check_error)
if(NOT check_result EQUAL 0)
    message(FATAL_ERROR "merged file does not pass its tests:\n${check_output}${check_error}")
endif()

# ---- (b) The same declaration changed on both sides: declaration-level markers

set(repo "${WORK_DIR}/same")
make_repository("${repo}")
use_driver("${repo}")
edit("${repo}/core.bone" "    return value + 2" "    return value + 2 + 0")
edit("${repo}/core.bone" "    return value + 1" "    return 1 + value")
commit_on("${repo}" main ours)
git_ok("${repo}" checkout -q theirs)
edit("${repo}/core.bone" "    return value + 2" "    return value + 1 + 1")
commit_on("${repo}" theirs theirs)
git_ok("${repo}" checkout -q main)
git(conflict_merge "${repo}" merge --no-edit theirs)
message(STATUS "git merge of one declaration changed on both sides (exit ${conflict_merge_result}):\n${conflict_merge_output}${conflict_merge_error}")
if(conflict_merge_result EQUAL 0
    OR NOT conflict_merge_output MATCHES "CONFLICT \\(content\\): Merge conflict in core.bone"
    OR NOT conflict_merge_error MATCHES "bone: merge-file core.bone: conflict: function app.core::second changed differently on both sides\n")
    message(FATAL_ERROR "expected a declaration conflict:\n${conflict_merge_output}${conflict_merge_error}")
endif()
file(READ "${repo}/core.bone" conflicted)
set(expected [=[module app.core

/// Adds one.
public function first(value: Int64) -> Int64
effects { pure }
{
    return 1 + value
}

<<<<<<< ours
/// Adds two.
public function second(value: Int64) -> Int64
effects { pure }
{
    return value + 2 + 0
}
=======
/// Adds two.
public function second(value: Int64) -> Int64
effects { pure }
{
    return value + 1 + 1
}
>>>>>>> theirs

test "first adds one" first(1) == 2
test "second adds two" second(1) == 3
]=])
if(NOT conflicted STREQUAL expected)
    message(FATAL_ERROR "conflicted file differs:\n${conflicted}")
endif()
git(unmerged "${repo}" diff --name-only --diff-filter=U)
if(NOT unmerged_output STREQUAL "core.bone\n")
    message(FATAL_ERROR "git does not report core.bone as conflicted: ${unmerged_output}")
endif()
