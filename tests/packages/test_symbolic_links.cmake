# Package paths through symbolic links (the Packages section of the
# specification): a package is the directory its path resolves to, after
# symbolic links, with each `..` taken as the operating system takes it, and
# is loaded once however it is reached. Each case is checked by `bone check`
# (the embedded compiler, in both output formats) and by `bone inspect
# --diagnostics` (the C front end), which must agree. Paths are relative to
# WORK_DIR, so that the names the diagnostics give can be checked as typed.

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

function(write path text)
    file(WRITE "${WORK_DIR}/${path}" "${text}")
endfunction()

function(link target name)
    get_filename_component(parent "${WORK_DIR}/${name}" DIRECTORY)
    file(MAKE_DIRECTORY "${parent}")
    file(CREATE_LINK "${target}" "${WORK_DIR}/${name}" SYMBOLIC RESULT made)
    if(NOT made EQUAL 0)
        message(FATAL_ERROR "cannot link ${name} to ${target}: ${made}")
    endif()
endfunction()

function(run_bone)
    execute_process(COMMAND "${BONE_EXECUTABLE}" ${ARGN} WORKING_DIRECTORY "${WORK_DIR}"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    set(result "${result}" PARENT_SCOPE)
    set(output "${output}${error}" PARENT_SCOPE)
endfunction()

# The package at path checks, in both front ends.
function(expect_accepted path)
    run_bone(check "${path}")
    if(NOT result EQUAL 0 OR NOT output MATCHES "^checked ${path}: ")
        message(FATAL_ERROR "bone check ${path}: expected it to check, got ${result}: ${output}")
    endif()
    run_bone(check --diagnostic-format=json "${path}")
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "bone check --diagnostic-format=json ${path}: got ${result}: ${output}")
    endif()
    run_bone(inspect --diagnostics "${path}")
    if(NOT result EQUAL 0 OR NOT output STREQUAL "[]\n")
        message(FATAL_ERROR "bone inspect --diagnostics ${path}: expected [], got ${result}: ${output}")
    endif()
endfunction()

# The package at path has one diagnostic, code, in the file named file.
function(expect_diagnostic path code file)
    run_bone(check "${path}")
    if(NOT result EQUAL 1 OR NOT output MATCHES "^${file}:[0-9]+:[0-9]+: error\\[${code}\\]")
        message(FATAL_ERROR "bone check ${path}: expected ${code} in ${file}, got ${result}: ${output}")
    endif()
    set(located "\"code\":\"${code}\"[^\n]*\"file\":\"${file}\"")
    run_bone(check --diagnostic-format=json "${path}")
    if(NOT result EQUAL 1 OR NOT output MATCHES "${located}")
        message(FATAL_ERROR "bone check --diagnostic-format=json ${path}: expected ${code} in ${file}, "
            "got ${result}: ${output}")
    endif()
    run_bone(inspect --diagnostics "${path}")
    if(NOT result EQUAL 1 OR NOT output MATCHES "${located}")
        message(FATAL_ERROR "bone inspect --diagnostics ${path}: expected ${code} in ${file}, got ${result}: ${output}")
    endif()
endfunction()

set(core "module lib.core

public record Thing { n: Int64 }

public function make() -> Thing effects { pure } {
    return Thing { n = 7 }
}
")

# One package reached by two symbolic links: its types are the same type.
write(core/real/lib.bone "${core}")
link(real core/one)
link(real core/two)
write(twice/bone.package "dependency a = \"../core/one\"\ndependency b = \"../core/two\"\n")
write(twice/main.bone "module main

use a.lib.core.Thing
use b.lib.core.make

@entry
public function main() -> Int64 effects { pure } {
    let thing: Thing = make()
    return thing.n
}
")
expect_accepted(twice)
run_bone(run --wasm twice)
if(NOT result EQUAL 7)
    message(FATAL_ERROR "bone run --wasm twice: expected exit status 7, got ${result}: ${output}")
endif()

# `link/..` is the parent of the link's target, not the directory the link
# is in. The directories `..` would name if it cancelled `link` hold a
# package that does not check and a library without Thing.
file(MAKE_DIRECTORY "${WORK_DIR}/top/stage")
link(../../top/stage deep/inner/up)
write(top/target/main.bone "module main

@entry
public function main() -> Int64 effects { pure } {
    return 0
}
")
write(deep/inner/target/main.bone "module main

@entry
public function main() -> Int64 effects { pure } {
    return \"not a number\"
}
")
expect_accepted(deep/inner/up/../target)
write(top/broken/main.bone "module main

@entry
public function main() -> Int64 effects { pure } {
    return \"not a number\"
}
")
expect_diagnostic(deep/inner/up/../broken BONE-TYPE-004 "deep/inner/up/\\.\\./broken/main\\.bone")
write(top/lib/core.bone "${core}")
write(deep/inner/lib/core.bone "module lib.core

public record Other { n: Int64 }
")
write(parent/bone.package "dependency lib = \"../deep/inner/up/../lib\"\n")
write(parent/main.bone "module main

use lib.lib.core.Thing

@entry
public function main() -> Int64 effects { pure } {
    let thing = Thing { n = 1 }
    return thing.n
}
")
expect_accepted(parent)

# A dependency whose path is a symbolic link, and a root that is one. The
# link below the package is not followed when its files are found.
link(../../core/real vendored/vendor/core)
write(vendored/bone.package "dependency core = \"vendor/core\"\n")
write(vendored/main.bone "module main

use core.lib.core.make

@entry
public function main() -> Int64 effects { pure } {
    return make().n
}
")
expect_accepted(vendored)
link(vendored vendored_link)
expect_accepted(vendored_link)
