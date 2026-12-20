cmake_minimum_required(VERSION 3.17)

project(bone VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_EXTENSIONS OFF)

option(BONE_ENABLE_SANITIZERS "Enable address and undefined behavior sanitizers" OFF)
option(BONE_ENABLE_WERROR "Treat compiler warnings as errors" OFF)
option(BONE_BUILD_FUZZERS "Build Clang libFuzzer targets" OFF)
option(BONE_ENABLE_WASM_BACKEND
    "Build the Bone compiler from the seed and embed it, for bone build, run --wasm and test --wasm" OFF)
set(BONE_WASMTIME_ROOT "" CACHE PATH
    "Absolute root of the exact Wasmtime 49.0.1 installation (Wasm backend only)")

if(BONE_ENABLE_WASM_BACKEND)
    include(cmake/BoneWasmDependencies.cmake)
endif()

if(BONE_ENABLE_WERROR)
    if(MSVC)
        add_compile_options(/WX)
    elseif(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        add_compile_options(-Werror)
    endif()
endif()

if(BONE_BUILD_FUZZERS)
    if(CMAKE_C_COMPILER_ID MATCHES "Clang" AND UNIX)
        include(CheckCSourceCompiles)
        set(BONE_SAVED_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS}")
        set(CMAKE_REQUIRED_FLAGS
            "${CMAKE_REQUIRED_FLAGS} -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer")
        check_c_source_compiles(
            "#include <stddef.h>\n#include <stdint.h>\nint LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) { (void)data; (void)size; return 0; }"
            BONE_HAS_LIBFUZZER
        )
        set(CMAKE_REQUIRED_FLAGS "${BONE_SAVED_REQUIRED_FLAGS}")
    endif()
    if(NOT BONE_HAS_LIBFUZZER)
        message(WARNING "BONE_BUILD_FUZZERS requires a usable Clang libFuzzer runtime; fuzz targets are disabled")
        set(BONE_BUILD_FUZZERS OFF)
    endif()
endif()

find_program(TYPST_EXECUTABLE typst)
if(TYPST_EXECUTABLE)
    add_custom_target(manual
        COMMAND ${TYPST_EXECUTABLE} compile
            ${CMAKE_CURRENT_SOURCE_DIR}/docs/specification.typ
            ${CMAKE_CURRENT_SOURCE_DIR}/Bone_Programming_Language_Design_Specification_v0.1.pdf
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/docs/specification.typ
        COMMENT "Building Bone Design Specification v0.1"
        VERBATIM
    )
else()
    add_custom_target(manual
        COMMAND ${CMAKE_COMMAND} -E echo
            "Typst was not found. Install Typst 0.15.1, reconfigure CMake, or run: typst compile docs/specification.typ Bone_Programming_Language_Design_Specification_v0.1.pdf"
        COMMAND ${CMAKE_COMMAND} -E false
        VERBATIM
    )
endif()

# Language standard, warnings, and optional sanitizers for one target.
# STRICT adds -Wshadow -Wconversion (the compiler library and newer tests).
function(bone_configure_target target)
    cmake_parse_arguments(PARSE_ARGV 1 arg "STRICT" "" "")
    if(MSVC)
        target_compile_options(${target} PRIVATE /std:c17 /W4)
    elseif(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(${target} PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        if(arg_STRICT)
            target_compile_options(${target} PRIVATE -Wshadow -Wconversion)
        endif()
        if(BONE_ENABLE_SANITIZERS)
            target_compile_options(${target} PRIVATE
                -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(${target} PRIVATE -fsanitize=address,undefined)
        endif()
    else()
        set_target_properties(${target} PROPERTIES
            C_STANDARD 17
            C_STANDARD_REQUIRED ON
            C_EXTENSIONS OFF
        )
    endif()
endfunction()

set(BONE_COMPILER_SOURCES
    src/behavior.c
    src/boundary.c
    src/compilation.c
    src/entry_arguments.c
    src/contract.c
    src/contract_diff.c
    src/contract_evidence.c
    src/contract_vacuity.c
    src/contract_view.c
    src/declaration_index.c
    src/diagnostic.c
    src/effectcheck.c
    src/formatter.c
    src/hir.c
    src/inspection.c
    src/intrinsic.c
    src/ir.c
    src/ir_recursion.c
    src/ir_writes.c
    src/ir_text.c
    src/interpreter.c
    src/value_walk.c
    src/interpreter_data.c
    src/lexer.c
    src/merge.c
    src/ownership.c
    src/package.c
    src/parser.c
    src/patch.c
    src/program_description.c
    src/resource.c
    src/sha256.c
    src/source.c
    src/typecheck.c
)

# The standard prelude is Bone source embedded in the compiler library.
set(BONE_PRELUDE_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/src/prelude.bone)
set(BONE_PRELUDE_GENERATED ${CMAKE_CURRENT_BINARY_DIR}/generated/bone_prelude_source.c)
add_custom_command(
    OUTPUT ${BONE_PRELUDE_GENERATED}
    COMMAND ${CMAKE_COMMAND}
        -DINPUT=${BONE_PRELUDE_SOURCE}
        -DOUTPUT=${BONE_PRELUDE_GENERATED}
        -DSYMBOL=bone_prelude_source
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/BoneEmbedText.cmake
    DEPENDS ${BONE_PRELUDE_SOURCE} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/BoneEmbedText.cmake
    COMMENT "Embedding the standard prelude"
    VERBATIM
)
list(APPEND BONE_COMPILER_SOURCES ${BONE_PRELUDE_GENERATED})

# The compiler library, linked by the `bone` binary and by the C tests.
add_library(bone_compiler STATIC ${BONE_COMPILER_SOURCES})
target_include_directories(bone_compiler PUBLIC include)
if(BONE_BUILD_FUZZERS)
    target_compile_options(bone_compiler PRIVATE
        -fsanitize=fuzzer-no-link,address,undefined
        -fno-omit-frame-pointer
    )
endif()
bone_configure_target(bone_compiler STRICT)

# `bone run` executes the interpreter on its own thread.
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

# The command line, which `bone` and, in a Wasm build, the tools that build
# what it embeds share.
add_library(bone_cli OBJECT src/wasm_cli.c src/host_files.c)
target_link_libraries(bone_cli PUBLIC bone_compiler Threads::Threads)
if(BONE_ENABLE_WASM_BACKEND)
    # The Wasmtime host, which runs the seed, the compiler and the modules it builds.
    target_sources(bone_cli PRIVATE src/wasm_host.c)
    target_link_libraries(bone_cli PUBLIC bone_wasmtime_dependency)
    target_compile_definitions(bone_cli PUBLIC BONE_CLI_HAS_WASM=1)
endif()
bone_configure_target(bone_cli)
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    set_source_files_properties(src/wasm_cli.c src/wasm_host.c PROPERTIES
        COMPILE_OPTIONS "-Wshadow;-Wconversion")
endif()

add_executable(bone src/main.c)
target_link_libraries(bone PRIVATE bone_cli)
if(BONE_BUILD_FUZZERS)
    target_link_options(bone PRIVATE -fsanitize=address,undefined)
endif()
bone_configure_target(bone)

if(BONE_ENABLE_WASM_BACKEND)
    # The bootstrap (docs/design/bone-wasm-backend.md, sections 7 and 8): a
    # bone without a compiler module runs the seed on compiler/ to build A, A
    # builds B, and bone embeds B with Wasmtime's compilation of it.
    add_executable(bone_bootstrap src/main.c src/embedded_compiler.c)
    target_link_libraries(bone_bootstrap PRIVATE bone_cli)
    bone_configure_target(bone_bootstrap)
    add_executable(bone_serialize_compiler src/serialize_compiler.c src/embedded_compiler.c)
    target_link_libraries(bone_serialize_compiler PRIVATE bone_cli)
    bone_configure_target(bone_serialize_compiler)

    file(GLOB BONE_COMPILER_PACKAGE CONFIGURE_DEPENDS
        ${CMAKE_CURRENT_SOURCE_DIR}/compiler/*.bone
        ${CMAKE_CURRENT_SOURCE_DIR}/compiler/bone.package)
    set(BONE_SEED ${CMAKE_CURRENT_SOURCE_DIR}/seed/compiler.wasm)
    set(BONE_STAGES ${CMAKE_CURRENT_BINARY_DIR}/bootstrap)
    set(BONE_STAGE_A ${BONE_STAGES}/a.wasm)
    set(BONE_STAGE_B ${BONE_STAGES}/b.wasm)
    set(BONE_STAGE_B_COMPILED ${BONE_STAGES}/b.cwasm)
    foreach(stage A B)
        if(stage STREQUAL "A")
            set(stage_compiler ${BONE_SEED})
            set(stage_comment "Building compiler/ with the seed (A)")
        else()
            set(stage_compiler ${BONE_STAGE_A})
            set(stage_comment "Building compiler/ with A (B)")
        endif()
        add_custom_command(OUTPUT ${BONE_STAGE_${stage}}
            COMMAND ${CMAKE_COMMAND}
                -DBONE=$<TARGET_FILE:bone_bootstrap>
                -DCOMPILER=${stage_compiler}
                -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                -DOUTPUT=${BONE_STAGE_${stage}}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/BoneCompilerStage.cmake
            DEPENDS bone_bootstrap ${stage_compiler} ${BONE_COMPILER_PACKAGE}
                ${CMAKE_CURRENT_SOURCE_DIR}/src/prelude.bone
                ${CMAKE_CURRENT_SOURCE_DIR}/cmake/BoneCompilerStage.cmake
            COMMENT "${stage_comment}"
            VERBATIM)
    endforeach()
    add_custom_command(OUTPUT ${BONE_STAGE_B_COMPILED}
        COMMAND bone_serialize_compiler ${BONE_STAGE_B} ${BONE_STAGE_B_COMPILED}
        DEPENDS bone_serialize_compiler ${BONE_STAGE_B}
        COMMENT "Compiling B with Wasmtime"
        VERBATIM)
    set(BONE_EMBEDDED_SOURCE ${CMAKE_CURRENT_BINARY_DIR}/generated/bone_embedded_compiler.c)
    file(WRITE ${BONE_EMBEDDED_SOURCE}.in
        "#define BONE_EMBEDDED_COMPILER_MODULE \"${BONE_STAGE_B}\"\n"
        "#define BONE_EMBEDDED_COMPILER_SERIALIZED \"${BONE_STAGE_B_COMPILED}\"\n"
        "#include \"${CMAKE_CURRENT_SOURCE_DIR}/src/embedded_compiler.c\"\n")
    configure_file(${BONE_EMBEDDED_SOURCE}.in ${BONE_EMBEDDED_SOURCE} COPYONLY)
    set_source_files_properties(${BONE_EMBEDDED_SOURCE} PROPERTIES
        OBJECT_DEPENDS "${BONE_STAGE_B};${BONE_STAGE_B_COMPILED}")
    target_sources(bone PRIVATE ${BONE_EMBEDDED_SOURCE})
endif()

if(BONE_BUILD_FUZZERS)
    add_subdirectory(fuzz)
endif()

include(CTest)

if(BUILD_TESTING)
    # The program corpus runner (tests/programs/run.py) needs Python.
    find_package(Python3 COMPONENTS Interpreter REQUIRED)

    # Labels: `unit` (C tests of the library), `cli` (scripts driving `bone`),
    # `wasm` (needs the Wasm backend), plus `slow` for what takes minutes in a
    # Debug build: the scripts that run Bone programs many times, in a build
    # without the Wasm backend. `ctest -LE slow` is the everyday run; a Wasm
    # build has no `slow` tests.
    # Timeouts are in seconds; sanitizer builds keep their historical allowance.
    if(BONE_ENABLE_SANITIZERS)
        set(BONE_TEST_TIMEOUT 180)
    else()
        set(BONE_TEST_TIMEOUT 120)
    endif()
    set(BONE_SLOW_TEST_TIMEOUT 1800)

    # bone_add_test(<name> LABELS <label>... COMMAND <command> [<arg>...])
    function(bone_add_test name)
        cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "LABELS;COMMAND")
        if(arg_UNPARSED_ARGUMENTS OR NOT arg_LABELS OR NOT arg_COMMAND)
            message(FATAL_ERROR "bone_add_test(${name}) requires LABELS and COMMAND")
        endif()
        add_test(NAME ${name} COMMAND ${arg_COMMAND})
        if("slow" IN_LIST arg_LABELS)
            set(timeout ${BONE_SLOW_TEST_TIMEOUT})
        else()
            set(timeout ${BONE_TEST_TIMEOUT})
        endif()
        set_tests_properties(${name} PROPERTIES LABELS "${arg_LABELS}" TIMEOUT ${timeout})
    endfunction()

    # bone_add_c_test(<name> LABELS <label>... [STEM <stem>] [STRICT])
    # Builds tests/<stem>_tests.c (stem defaults to the test name) as
    # bone_<stem>_tests against the compiler library and registers it.
    function(bone_add_c_test name)
        cmake_parse_arguments(PARSE_ARGV 1 arg "STRICT" "STEM" "LABELS")
        if(arg_UNPARSED_ARGUMENTS)
            message(FATAL_ERROR "bone_add_c_test(${name}): unexpected ${arg_UNPARSED_ARGUMENTS}")
        endif()
        if(NOT arg_STEM)
            set(arg_STEM ${name})
        endif()
        set(target bone_${arg_STEM}_tests)
        add_executable(${target} tests/${arg_STEM}_tests.c)
        target_link_libraries(${target} PRIVATE bone_compiler)
        target_compile_definitions(${target} PRIVATE
            BONE_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        if(arg_STRICT)
            bone_configure_target(${target} STRICT)
        else()
            bone_configure_target(${target})
        endif()
        bone_add_test(${name} LABELS ${arg_LABELS} COMMAND ${target})
    endfunction()

    foreach(unit_test
        frontend compilation formatter sema typecheck effectcheck contract package
        ir interpreter inspection)
        bone_add_c_test(${unit_test} LABELS unit)
    endforeach()
    bone_add_c_test(test_declarations STEM test_declaration LABELS unit)
    bone_add_c_test(sha256 LABELS unit STRICT)

    if(BONE_ENABLE_WASM_BACKEND)
        if(UNIX)
            bone_add_test(wasm_backend_config_rejections LABELS wasm
                COMMAND ${CMAKE_COMMAND}
                    -DBONE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                    -DBONE_CMAKE_GENERATOR=${CMAKE_GENERATOR}
                    -DBONE_SHARED_LIBRARY_PREFIX=${CMAKE_SHARED_LIBRARY_PREFIX}
                    -DBONE_SHARED_LIBRARY_SUFFIX=${CMAKE_SHARED_LIBRARY_SUFFIX}
                    -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/wasm_backend_config_rejections
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm_backend_config_rejections.cmake)
        endif()
    endif()

    if(UNIX)
        add_executable(bone_cli_io_helper tests/cli_io_helper.c)
        bone_configure_target(bone_cli_io_helper)
        set(BONE_CLI_IO_HELPER $<TARGET_FILE:bone_cli_io_helper>)
    else()
        set(BONE_CLI_IO_HELPER "")
    endif()

    set(BONE_TESTS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/tests)

    bone_add_test(cli_valid LABELS cli COMMAND bone check ${BONE_TESTS_DIR}/valid.bone)
    bone_add_test(cli_mutable LABELS cli COMMAND bone check ${BONE_TESTS_DIR}/mutable.bone)
    bone_add_test(cli_package_valid LABELS cli
        COMMAND bone check ${BONE_TESTS_DIR}/packages/valid)
    bone_add_test(cli_package_mutable LABELS cli
        COMMAND bone check ${BONE_TESTS_DIR}/packages/mutable)

    # bone_add_check_invalid_test(<name> <path under tests/> <expected diagnostic code>)
    function(bone_add_check_invalid_test name source expected_code)
        bone_add_test(${name} LABELS cli
            COMMAND ${CMAKE_COMMAND}
                -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
                -DBONE_SOURCE=${BONE_TESTS_DIR}/${source}
                -DEXPECTED_CODE=${expected_code}
                -P ${BONE_TESTS_DIR}/check_invalid.cmake)
    endfunction()
    bone_add_check_invalid_test(cli_package_private_import packages/private_import BONE-RESOLVE-010)
    bone_add_check_invalid_test(cli_package_missing_import packages/missing_import BONE-RESOLVE-008)
    bone_add_check_invalid_test(cli_package_duplicate packages/duplicate BONE-RESOLVE-001)
    # Path dependencies between packages: tests/packages/dependencies.
    bone_add_test(cli_dependency_transitive_build LABELS cli
        COMMAND bone check ${BONE_TESTS_DIR}/packages/dependencies/middle)
    bone_add_check_invalid_test(cli_dependency_private
        packages/dependencies/private BONE-RESOLVE-010)
    bone_add_check_invalid_test(cli_dependency_unknown_name
        packages/dependencies/unknown_name BONE-RESOLVE-008)
    bone_add_check_invalid_test(cli_dependency_not_transitive
        packages/dependencies/transitive BONE-RESOLVE-008)
    bone_add_check_invalid_test(cli_dependency_module_collision
        packages/dependencies/module_collision BONE-RESOLVE-015)
    bone_add_check_invalid_test(cli_dependency_coherence
        packages/dependencies/coherence BONE-TYPE-040)
    # bone_add_load_error_test(<name> <package under tests/packages/dependencies> <message regex>)
    function(bone_add_load_error_test name package expected_message)
        bone_add_test(${name} LABELS cli
            COMMAND ${CMAKE_COMMAND}
                -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
                -DBONE_SOURCE=${BONE_TESTS_DIR}/packages/dependencies/${package}
                "-DEXPECTED_MESSAGE=${expected_message}"
                -P ${BONE_TESTS_DIR}/packages/check_load_error.cmake)
    endfunction()
    bone_add_load_error_test(cli_dependency_missing missing
        "[^\n]*/missing/bone.package:1: cannot find dependency 'lib' at '[^']*/nowhere'")
    bone_add_load_error_test(cli_dependency_cycle cycle
        "[^\n]*/cycle_back/bone.package:1: dependency 'start' at '[^']*/cycle' forms a cycle")
    bone_add_load_error_test(cli_dependency_malformed malformed
        "[^\n]*/malformed/bone.package:2: expected 'dependency NAME = \"PATH\"'")
    bone_add_load_error_test(cli_dependency_duplicate_name duplicate_name
        "[^\n]*/duplicate_name/bone.package:2: dependency 'lib' is declared twice")
    # Boundaries at the command line: tests/packages/boundaries.
    bone_add_test(cli_boundaries LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DFIXTURE_DIR=${BONE_TESTS_DIR}/packages/boundaries
            -DPROGRAMS_DIR=${BONE_TESTS_DIR}/programs
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/boundaries_cli_work
            -P ${BONE_TESTS_DIR}/packages/boundaries/test_boundaries_cli.cmake)
    bone_add_check_invalid_test(cli_invalid invalid.bone BONE-PARSE-004)
    bone_add_check_invalid_test(cli_unresolved unresolved.bone BONE-RESOLVE-002)
    bone_add_check_invalid_test(cli_type_error invalid_type.bone BONE-TYPE-002)
    bone_add_check_invalid_test(cli_effect_error invalid_effect.bone BONE-EFFECT-002)
    bone_add_check_invalid_test(cli_authority_error invalid_authority.bone BONE-EFFECT-010)
    bone_add_check_invalid_test(cli_ownership_error invalid_ownership.bone BONE-OWNERSHIP-001)
    bone_add_check_invalid_test(cli_borrow_error invalid_borrow.bone BONE-OWNERSHIP-002)
    bone_add_test(cli_diagnostic_limit LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DWASM_ENABLED=${BONE_ENABLE_WASM_BACKEND}
            -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/diagnostic_limit_cli
            -P ${BONE_TESTS_DIR}/diagnostic_limit_cli.cmake)

    foreach(formatter_cli_case stdout check commas rewrite malformed_directory symlink exclusive_options)
        bone_add_test(formatter_cli_${formatter_cli_case} LABELS cli
            COMMAND ${CMAKE_COMMAND}
                -DCASE=${formatter_cli_case}
                -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
                -DFIXTURE_DIR=${BONE_TESTS_DIR}/formatter_cli
                -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/formatter_cli/${formatter_cli_case}
                -P ${BONE_TESTS_DIR}/formatter_cli/test_formatter_cli.cmake)
    endforeach()
    # The examples, the prelude and the Bone compiler are in canonical form.
    bone_add_test(formatter_canonical_examples LABELS cli
        COMMAND $<TARGET_FILE:bone> fmt --check ${CMAKE_CURRENT_SOURCE_DIR}/examples)
    # examples/lexer has its own manifest, so checking examples/ stops at it.
    bone_add_test(formatter_canonical_lexer_example LABELS cli
        COMMAND $<TARGET_FILE:bone> fmt --check ${CMAKE_CURRENT_SOURCE_DIR}/examples/lexer)
    bone_add_test(formatter_canonical_compiler LABELS cli
        COMMAND $<TARGET_FILE:bone> fmt --check ${CMAKE_CURRENT_SOURCE_DIR}/compiler)
    bone_add_test(formatter_canonical_prelude LABELS cli
        COMMAND $<TARGET_FILE:bone> fmt --check ${CMAKE_CURRENT_SOURCE_DIR}/src/prelude.bone)
    bone_add_test(test_cli LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DFIXTURE_DIR=${BONE_TESTS_DIR}/test_cli
            -DRUN_FIXTURE=${BONE_TESTS_DIR}/run_cli/console.bone
            -DRUN_NONZERO_FIXTURE=${BONE_TESTS_DIR}/run_cli/exit_42.bone
            -DCLI_IO_HELPER=${BONE_CLI_IO_HELPER}
            -P ${BONE_TESTS_DIR}/test_cli/test_test_cli.cmake)
    if(BONE_ENABLE_WASM_BACKEND)
        bone_add_test(run_module_cli LABELS cli wasm
            COMMAND ${CMAKE_COMMAND}
                -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
                -DFIXTURE_DIR=${BONE_TESTS_DIR}/run_cli
                -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/run_module_cli
                -P ${BONE_TESTS_DIR}/run_cli/test_run_module.cmake)
    endif()
    bone_add_test(run_cli LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DFIXTURE_DIR=${BONE_TESTS_DIR}/run_cli
            -P ${BONE_TESTS_DIR}/run_cli/test_run_cli.cmake)
    bone_add_test(contracts_cli LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DREPO_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DFIXTURE_DIR=${BONE_TESTS_DIR}/contracts_cli
            -P ${BONE_TESTS_DIR}/contracts_cli/test_contracts_cli.cmake)
    bone_add_test(diff_cli LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DREPO_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DFIXTURE_DIR=${BONE_TESTS_DIR}/diff_cli
            -P ${BONE_TESTS_DIR}/diff_cli/test_diff_cli.cmake)
    bone_add_test(patch_cli LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DFIXTURE_DIR=${BONE_TESTS_DIR}/patch_cli
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/patch_cli_work
            -P ${BONE_TESTS_DIR}/patch_cli/test_patch_cli.cmake)
    bone_add_test(merge_cli LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DFIXTURE_DIR=${BONE_TESTS_DIR}/merge_cli
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/merge_cli_work
            -P ${BONE_TESTS_DIR}/merge_cli/test_merge_cli.cmake)
    bone_add_test(merge_git LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DFIXTURE_DIR=${BONE_TESTS_DIR}/merge_cli
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/merge_git_work
            -P ${BONE_TESTS_DIR}/merge_cli/test_merge_git.cmake)
    bone_add_test(inspection_cli LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DSOURCE_FILE=${BONE_TESTS_DIR}/valid.bone
            -DINVALID_FILE=${BONE_TESTS_DIR}/invalid.bone
            -P ${BONE_TESTS_DIR}/inspection_cli/test_inspection_cli.cmake)
    bone_add_test(e6_conformance LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DPACKAGE_DIR=${BONE_TESTS_DIR}/conformance/e6
            -P ${BONE_TESTS_DIR}/conformance/test_e6_conformance.cmake)

    # The program corpus: language behavior, checked on both back ends. Each
    # corpus test runs `bone` in BONE_TEST_JOBS worker processes and tells CTest
    # so, so `ctest -j N` does not run it alongside N other tests. In a Wasm
    # build programs_wasm checks every interpreter run against its expected
    # output before comparing the module the embedded compiler builds with
    # it, so it replaces programs_interpreter there.
    cmake_host_system_information(RESULT BONE_HOST_CORES QUERY NUMBER_OF_LOGICAL_CORES)
    set(BONE_TEST_JOBS ${BONE_HOST_CORES} CACHE STRING
        "Worker processes the program corpus tests use")
    if(BONE_ENABLE_WASM_BACKEND)
        set(BONE_CORPUS_TESTS programs_wasm)
        bone_add_test(programs_wasm LABELS cli wasm
            COMMAND "${Python3_EXECUTABLE}" ${BONE_TESTS_DIR}/programs/run.py
                --bone $<TARGET_FILE:bone> --jobs ${BONE_TEST_JOBS} --wasm)
        # The bootstrap's checks (docs/design/bone-wasm-backend.md, section 7):
        # the fixed point, B builds C and B = C; and the seed reproduces
        # itself, A = seed, when seed/source.sha256 matches the sources.
        bone_add_test(bootstrap_fixed_point LABELS cli wasm
            COMMAND ${CMAKE_COMMAND}
                -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
                -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                -DSTAGE_B=${BONE_STAGE_B}
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/bootstrap_fixed_point
                -P ${BONE_TESTS_DIR}/bootstrap/fixed_point.cmake)
        bone_add_test(bootstrap_seed LABELS cli wasm
            COMMAND ${CMAKE_COMMAND}
                -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                -DSTAGE_A=${BONE_STAGE_A}
                -P ${BONE_TESTS_DIR}/bootstrap/seed.cmake)
        set_tests_properties(bootstrap_seed PROPERTIES
            SKIP_REGULAR_EXPRESSION "the seed was built from other sources")
    else()
        set(BONE_CORPUS_TESTS programs_interpreter)
        bone_add_test(programs_interpreter LABELS cli
            COMMAND "${Python3_EXECUTABLE}" ${BONE_TESTS_DIR}/programs/run.py
                --bone $<TARGET_FILE:bone> --jobs ${BONE_TEST_JOBS})
    endif()
    # The JavaScript host (host/bone.mjs) runs some corpus programs' built modules
    # under Node, when Node is installed.
    find_program(BONE_NODE_EXECUTABLE node)
    if(BONE_ENABLE_WASM_BACKEND AND BONE_NODE_EXECUTABLE)
        bone_add_test(programs_js_host LABELS cli wasm
            COMMAND "${Python3_EXECUTABLE}" ${BONE_TESTS_DIR}/programs/js_host.py
                --bone $<TARGET_FILE:bone> --node ${BONE_NODE_EXECUTABLE})
    endif()
    # The scripts below run a Bone program many times: in a Wasm build they
    # build it once and run the module, with many inputs to a run and runs
    # in BONE_TEST_JOBS worker processes, as the corpus tests do. In a build
    # without the Wasm backend they interpret it and take minutes, so they
    # are `slow` there.
    if(BONE_ENABLE_WASM_BACKEND)
        set(BONE_EXAMPLE_WASM --wasm)
        set(BONE_EXAMPLE_LABELS cli)
        set(BONE_COMPILER_LABELS cli wasm)
        # B, the compiler bone embeds, runs the comparisons.
        set(BONE_COMPILER_MODULE --module ${BONE_STAGE_B})
    else()
        set(BONE_EXAMPLE_WASM "")
        set(BONE_EXAMPLE_LABELS cli slow)
    endif()
    # examples/lexer, which counts tokens with the Bone lexer of compiler/,
    # against the C lexer on every corpus file.
    add_executable(bone_lexer_counts tests/lexer_counts.c)
    target_link_libraries(bone_lexer_counts PRIVATE bone_compiler)
    bone_configure_target(bone_lexer_counts)
    bone_add_test(lexer_example_tests LABELS cli
        COMMAND bone test ${CMAKE_CURRENT_SOURCE_DIR}/examples/lexer)
    bone_add_test(lexer_example LABELS ${BONE_EXAMPLE_LABELS}
        COMMAND "${Python3_EXECUTABLE}" ${BONE_TESTS_DIR}/lexer_example.py
            --bone $<TARGET_FILE:bone> --counts $<TARGET_FILE:bone_lexer_counts>
            --jobs ${BONE_TEST_JOBS} ${BONE_EXAMPLE_WASM})
    # compiler/, the front end in Bone, against bone fmt and the C parser's
    # diagnostics on every corpus file.
    bone_add_test(compiler_tests LABELS cli
        COMMAND bone test ${CMAKE_CURRENT_SOURCE_DIR}/compiler)
    # The comparisons run compiler/ built as a module, never in the
    # interpreter, which takes minutes a run; they need the Wasm back end.
    if(BONE_ENABLE_WASM_BACKEND)
        bone_add_test(compiler_front_end LABELS ${BONE_COMPILER_LABELS}
            COMMAND "${Python3_EXECUTABLE}" ${BONE_TESTS_DIR}/compiler_front_end.py
                --bone $<TARGET_FILE:bone> --jobs ${BONE_TEST_JOBS} ${BONE_COMPILER_MODULE})
        # Its resolver and type checker against the C compiler's diagnostics
        # on every corpus file and package and altered copies, and against
        # the references and types `bone inspect` lists.
        bone_add_test(compiler_checks LABELS ${BONE_COMPILER_LABELS}
            COMMAND "${Python3_EXECUTABLE}" ${BONE_TESTS_DIR}/compiler_checks.py
                --bone $<TARGET_FILE:bone> --jobs ${BONE_TEST_JOBS} ${BONE_COMPILER_MODULE})
    endif()
    # examples/json, a JSON formatter in Bone, against Python's json module on
    # a 4 MB generated document.
    bone_add_test(json_example LABELS ${BONE_EXAMPLE_LABELS}
        COMMAND "${Python3_EXECUTABLE}" ${BONE_TESTS_DIR}/json_example.py
            --bone $<TARGET_FILE:bone> ${BONE_EXAMPLE_WASM})
    set_tests_properties(lexer_example PROPERTIES PROCESSORS ${BONE_TEST_JOBS})
    if(BONE_ENABLE_WASM_BACKEND)
        set_tests_properties(compiler_front_end compiler_checks PROPERTIES
            PROCESSORS ${BONE_TEST_JOBS})
        # Fast on an idle machine, but give a loaded one room.
        set_tests_properties(lexer_example compiler_front_end compiler_checks json_example
            PROPERTIES TIMEOUT 900)
    endif()
    # Its time grows with every new case; give it room beyond the unit-test limit.
    set_tests_properties(${BONE_CORPUS_TESTS} PROPERTIES
        PROCESSORS ${BONE_TEST_JOBS} TIMEOUT 900)
endif()
