cmake_minimum_required(VERSION 3.17)

project(sol VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_EXTENSIONS OFF)

option(SOL_ENABLE_SANITIZERS "Enable address and undefined behavior sanitizers" OFF)
option(SOL_ENABLE_WERROR "Treat compiler warnings as errors" OFF)
option(SOL_BUILD_FUZZERS "Build Clang libFuzzer targets" OFF)
option(SOL_ENABLE_WASM_BACKEND "Enable the opt-in Binaryen/Wasmtime Wasm backend bootstrap" OFF)
set(SOL_BINARYEN_ROOT "" CACHE PATH
    "Absolute root of the exact Binaryen 129 installation (Wasm backend only)")
set(SOL_WASMTIME_ROOT "" CACHE PATH
    "Absolute root of the exact Wasmtime 49.0.1 installation (Wasm backend only)")

if(SOL_ENABLE_WASM_BACKEND)
    include(cmake/SolWasmDependencies.cmake)
endif()

if(SOL_ENABLE_WERROR)
    if(MSVC)
        add_compile_options(/WX)
    elseif(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        add_compile_options(-Werror)
    endif()
endif()

if(SOL_BUILD_FUZZERS)
    if(CMAKE_C_COMPILER_ID MATCHES "Clang" AND UNIX)
        include(CheckCSourceCompiles)
        set(SOL_SAVED_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS}")
        set(CMAKE_REQUIRED_FLAGS
            "${CMAKE_REQUIRED_FLAGS} -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer")
        check_c_source_compiles(
            "#include <stddef.h>\n#include <stdint.h>\nint LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) { (void)data; (void)size; return 0; }"
            SOL_HAS_LIBFUZZER
        )
        set(CMAKE_REQUIRED_FLAGS "${SOL_SAVED_REQUIRED_FLAGS}")
    endif()
    if(NOT SOL_HAS_LIBFUZZER)
        message(WARNING "SOL_BUILD_FUZZERS requires a usable Clang libFuzzer runtime; fuzz targets are disabled")
        set(SOL_BUILD_FUZZERS OFF)
    endif()
endif()

find_program(TYPST_EXECUTABLE typst)
if(TYPST_EXECUTABLE)
    add_custom_target(manual
        COMMAND ${TYPST_EXECUTABLE} compile
            ${CMAKE_CURRENT_SOURCE_DIR}/docs/specification.typ
            ${CMAKE_CURRENT_SOURCE_DIR}/Sol_Programming_Language_Design_Specification_v0.3.pdf
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/docs/specification.typ
        COMMENT "Building Sol Design Specification v0.3"
        VERBATIM
    )
else()
    add_custom_target(manual
        COMMAND ${CMAKE_COMMAND} -E echo
            "Typst was not found. Install Typst 0.15.1, reconfigure CMake, or run: typst compile docs/specification.typ Sol_Programming_Language_Design_Specification_v0.3.pdf"
        COMMAND ${CMAKE_COMMAND} -E false
        VERBATIM
    )
endif()

# Language standard, warnings, and optional sanitizers for one target.
# STRICT adds -Wshadow -Wconversion (the compiler library and newer tests).
function(sol_configure_target target)
    cmake_parse_arguments(PARSE_ARGV 1 arg "STRICT" "" "")
    if(MSVC)
        target_compile_options(${target} PRIVATE /std:c17 /W4)
    elseif(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(${target} PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        if(arg_STRICT)
            target_compile_options(${target} PRIVATE -Wshadow -Wconversion)
        endif()
        if(SOL_ENABLE_SANITIZERS)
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

set(SOL_COMPILER_SOURCES
    src/behavior.c
    src/compilation.c
    src/entry_arguments.c
    src/contract.c
    src/contract_diff.c
    src/contract_evidence.c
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
    src/interpreter.c
    src/interpreter_data.c
    src/lexer.c
    src/merge.c
    src/ownership.c
    src/package.c
    src/parser.c
    src/patch.c
    src/resource.c
    src/sha256.c
    src/source.c
    src/syntax.c
    src/typecheck.c
)

# The standard prelude is Sol source embedded in the compiler library.
set(SOL_PRELUDE_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/src/prelude.sol)
set(SOL_PRELUDE_GENERATED ${CMAKE_CURRENT_BINARY_DIR}/generated/sol_prelude_source.c)
add_custom_command(
    OUTPUT ${SOL_PRELUDE_GENERATED}
    COMMAND ${CMAKE_COMMAND}
        -DINPUT=${SOL_PRELUDE_SOURCE}
        -DOUTPUT=${SOL_PRELUDE_GENERATED}
        -DSYMBOL=sol_prelude_source
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/SolEmbedText.cmake
    DEPENDS ${SOL_PRELUDE_SOURCE} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/SolEmbedText.cmake
    COMMENT "Embedding the standard prelude"
    VERBATIM
)
list(APPEND SOL_COMPILER_SOURCES ${SOL_PRELUDE_GENERATED})

# The compiler library, linked by the `sol` binary and by the C tests.
add_library(sol_compiler STATIC ${SOL_COMPILER_SOURCES})
target_include_directories(sol_compiler PUBLIC include)
if(SOL_ENABLE_WASM_BACKEND)
    # Also linked into the emitter module below.
    set_target_properties(sol_compiler PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()
if(SOL_BUILD_FUZZERS)
    target_compile_options(sol_compiler PRIVATE
        -fsanitize=fuzzer-no-link,address,undefined
        -fno-omit-frame-pointer
    )
endif()
sol_configure_target(sol_compiler STRICT)

# `sol run` executes the interpreter on its own thread.
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

add_executable(sol src/main.c src/wasm_cli.c)
target_link_libraries(sol PRIVATE sol_compiler Threads::Threads)
if(SOL_ENABLE_WASM_BACKEND)
    # The emitter, which links Binaryen, is a module `sol` loads only when it
    # emits Wasm: loading Binaryen costs about 150 ms, which every other
    # command (check, run without --wasm, running a built module) then skips.
    # Running a module needs only Wasmtime, linked into `sol` itself.
    add_library(sol_wasm_emit MODULE
        src/wasm_emit.c
        src/wasm_emit_body.c
        src/wasm_emit_data.c
        src/wasm_emit_runtime.c
        src/wasm_emit_types.c
    )
    target_link_libraries(sol_wasm_emit PRIVATE sol_compiler sol_binaryen_dependency)
    sol_configure_target(sol_wasm_emit STRICT)
    # The compiler's identity, recorded in every module `sol build` writes.
    file(GLOB SOL_BUILD_ID_INPUTS CONFIGURE_DEPENDS
        src/*.c src/*.h src/*.sol include/sol/*.h)
    set(SOL_BUILD_ID_GENERATED ${CMAKE_CURRENT_BINARY_DIR}/generated/sol_build_id.c)
    add_custom_command(
        OUTPUT ${SOL_BUILD_ID_GENERATED}
        COMMAND ${CMAKE_COMMAND}
            -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DOUTPUT=${SOL_BUILD_ID_GENERATED}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/SolBuildId.cmake
        DEPENDS ${SOL_BUILD_ID_INPUTS} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/SolBuildId.cmake
        COMMENT "Computing the compiler's build identity"
        VERBATIM
    )
    target_sources(sol PRIVATE src/wasm_host.c src/wasm_emit_loader.c
        ${SOL_BUILD_ID_GENERATED})
    target_link_libraries(sol PRIVATE sol_wasmtime_dependency ${CMAKE_DL_LIBS})
    target_compile_definitions(sol PRIVATE SOL_CLI_HAS_WASM=1
        SOL_WASM_EMIT_MODULE="$<TARGET_FILE_NAME:sol_wasm_emit>")
    add_dependencies(sol sol_wasm_emit)
endif()
if(SOL_BUILD_FUZZERS)
    target_link_options(sol PRIVATE -fsanitize=address,undefined)
endif()
sol_configure_target(sol)
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    set_source_files_properties(src/wasm_cli.c src/wasm_host.c src/wasm_emit_loader.c PROPERTIES
        COMPILE_OPTIONS "-Wshadow;-Wconversion")
endif()

if(SOL_BUILD_FUZZERS)
    add_subdirectory(fuzz)
endif()

include(CTest)

if(BUILD_TESTING)
    # The program corpus runner (tests/programs/run.py) needs Python.
    find_package(Python3 COMPONENTS Interpreter REQUIRED)

    # Labels: `unit` (C tests of the library), `cli` (scripts driving `sol`),
    # `wasm` (needs the Wasm backend), plus `slow` for anything over about 10 s
    # in a Debug build. `ctest -LE slow` is the everyday run.
    # Timeouts are in seconds; sanitizer builds keep their historical allowance.
    if(SOL_ENABLE_SANITIZERS)
        set(SOL_TEST_TIMEOUT 180)
    else()
        set(SOL_TEST_TIMEOUT 120)
    endif()
    set(SOL_SLOW_TEST_TIMEOUT 1800)

    # sol_add_test(<name> LABELS <label>... COMMAND <command> [<arg>...])
    function(sol_add_test name)
        cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "LABELS;COMMAND")
        if(arg_UNPARSED_ARGUMENTS OR NOT arg_LABELS OR NOT arg_COMMAND)
            message(FATAL_ERROR "sol_add_test(${name}) requires LABELS and COMMAND")
        endif()
        add_test(NAME ${name} COMMAND ${arg_COMMAND})
        if("slow" IN_LIST arg_LABELS)
            set(timeout ${SOL_SLOW_TEST_TIMEOUT})
        else()
            set(timeout ${SOL_TEST_TIMEOUT})
        endif()
        set_tests_properties(${name} PROPERTIES LABELS "${arg_LABELS}" TIMEOUT ${timeout})
    endfunction()

    # sol_add_c_test(<name> LABELS <label>... [STEM <stem>] [STRICT])
    # Builds tests/<stem>_tests.c (stem defaults to the test name) as
    # sol_<stem>_tests against the compiler library and registers it.
    function(sol_add_c_test name)
        cmake_parse_arguments(PARSE_ARGV 1 arg "STRICT" "STEM" "LABELS")
        if(arg_UNPARSED_ARGUMENTS)
            message(FATAL_ERROR "sol_add_c_test(${name}): unexpected ${arg_UNPARSED_ARGUMENTS}")
        endif()
        if(NOT arg_STEM)
            set(arg_STEM ${name})
        endif()
        set(target sol_${arg_STEM}_tests)
        add_executable(${target} tests/${arg_STEM}_tests.c)
        target_link_libraries(${target} PRIVATE sol_compiler)
        target_compile_definitions(${target} PRIVATE
            SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        if(arg_STRICT)
            sol_configure_target(${target} STRICT)
        else()
            sol_configure_target(${target})
        endif()
        sol_add_test(${name} LABELS ${arg_LABELS} COMMAND ${target})
    endfunction()

    foreach(unit_test
        frontend compilation formatter sema typecheck effectcheck contract package
        ir interpreter inspection)
        sol_add_c_test(${unit_test} LABELS unit)
    endforeach()
    sol_add_c_test(test_declarations STEM test_declaration LABELS unit)
    sol_add_c_test(sha256 LABELS unit STRICT)

    if(SOL_ENABLE_WASM_BACKEND)
        if(UNIX)
            sol_add_test(wasm_backend_config_rejections LABELS wasm
                COMMAND ${CMAKE_COMMAND}
                    -DSOL_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                    -DSOL_CMAKE_GENERATOR=${CMAKE_GENERATOR}
                    -DSOL_SHARED_LIBRARY_PREFIX=${CMAKE_SHARED_LIBRARY_PREFIX}
                    -DSOL_SHARED_LIBRARY_SUFFIX=${CMAKE_SHARED_LIBRARY_SUFFIX}
                    -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/wasm_backend_config_rejections
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm_backend_config_rejections.cmake)
        endif()
        # A Wasm-enabled `sol` loads the two Wasm libraries on every launch,
        # which pushes run_cli (over a hundred launches) past 10 s.
        set(SOL_RUN_CLI_LABELS cli slow)
    else()
        set(SOL_RUN_CLI_LABELS cli)
    endif()

    if(UNIX)
        add_executable(sol_cli_io_helper tests/cli_io_helper.c)
        sol_configure_target(sol_cli_io_helper)
        set(SOL_CLI_IO_HELPER $<TARGET_FILE:sol_cli_io_helper>)
    else()
        set(SOL_CLI_IO_HELPER "")
    endif()

    set(SOL_TESTS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/tests)

    sol_add_test(cli_valid LABELS cli COMMAND sol check ${SOL_TESTS_DIR}/valid.sol)
    sol_add_test(cli_mutable LABELS cli COMMAND sol check ${SOL_TESTS_DIR}/mutable.sol)
    sol_add_test(cli_package_valid LABELS cli
        COMMAND sol check ${SOL_TESTS_DIR}/packages/valid)
    sol_add_test(cli_package_mutable LABELS cli
        COMMAND sol check ${SOL_TESTS_DIR}/packages/mutable)

    # sol_add_check_invalid_test(<name> <path under tests/> <expected diagnostic code>)
    function(sol_add_check_invalid_test name source expected_code)
        sol_add_test(${name} LABELS cli
            COMMAND ${CMAKE_COMMAND}
                -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
                -DSOL_SOURCE=${SOL_TESTS_DIR}/${source}
                -DEXPECTED_CODE=${expected_code}
                -P ${SOL_TESTS_DIR}/check_invalid.cmake)
    endfunction()
    sol_add_check_invalid_test(cli_package_private_import packages/private_import SOL-RESOLVE-010)
    sol_add_check_invalid_test(cli_package_missing_import packages/missing_import SOL-RESOLVE-008)
    sol_add_check_invalid_test(cli_package_duplicate packages/duplicate SOL-RESOLVE-001)
    # Path dependencies between packages: tests/packages/dependencies.
    sol_add_test(cli_dependency_transitive_build LABELS cli
        COMMAND sol check ${SOL_TESTS_DIR}/packages/dependencies/middle)
    sol_add_check_invalid_test(cli_dependency_private
        packages/dependencies/private SOL-RESOLVE-010)
    sol_add_check_invalid_test(cli_dependency_unknown_name
        packages/dependencies/unknown_name SOL-RESOLVE-008)
    sol_add_check_invalid_test(cli_dependency_not_transitive
        packages/dependencies/transitive SOL-RESOLVE-008)
    sol_add_check_invalid_test(cli_dependency_module_collision
        packages/dependencies/module_collision SOL-RESOLVE-015)
    sol_add_check_invalid_test(cli_dependency_coherence
        packages/dependencies/coherence SOL-TYPE-040)
    # sol_add_load_error_test(<name> <package under tests/packages/dependencies> <message regex>)
    function(sol_add_load_error_test name package expected_message)
        sol_add_test(${name} LABELS cli
            COMMAND ${CMAKE_COMMAND}
                -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
                -DSOL_SOURCE=${SOL_TESTS_DIR}/packages/dependencies/${package}
                "-DEXPECTED_MESSAGE=${expected_message}"
                -P ${SOL_TESTS_DIR}/packages/check_load_error.cmake)
    endfunction()
    sol_add_load_error_test(cli_dependency_missing missing
        "[^\n]*/missing/sol.package:1: cannot find dependency 'lib' at '[^']*/nowhere'")
    sol_add_load_error_test(cli_dependency_cycle cycle
        "[^\n]*/cycle_back/sol.package:1: dependency 'start' at '[^']*/cycle' forms a cycle")
    sol_add_load_error_test(cli_dependency_malformed malformed
        "[^\n]*/malformed/sol.package:2: expected 'dependency NAME = \"PATH\"'")
    sol_add_load_error_test(cli_dependency_duplicate_name duplicate_name
        "[^\n]*/duplicate_name/sol.package:2: dependency 'lib' is declared twice")
    sol_add_check_invalid_test(cli_invalid invalid.sol SOL-PARSE-004)
    sol_add_check_invalid_test(cli_unresolved unresolved.sol SOL-RESOLVE-002)
    sol_add_check_invalid_test(cli_type_error invalid_type.sol SOL-TYPE-002)
    sol_add_check_invalid_test(cli_effect_error invalid_effect.sol SOL-EFFECT-002)
    sol_add_check_invalid_test(cli_authority_error invalid_authority.sol SOL-EFFECT-010)
    sol_add_check_invalid_test(cli_ownership_error invalid_ownership.sol SOL-OWNERSHIP-001)
    sol_add_check_invalid_test(cli_borrow_error invalid_borrow.sol SOL-OWNERSHIP-002)
    sol_add_test(cli_diagnostic_limit LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DWASM_ENABLED=${SOL_ENABLE_WASM_BACKEND}
            -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/diagnostic_limit_cli
            -P ${SOL_TESTS_DIR}/diagnostic_limit_cli.cmake)

    foreach(formatter_cli_case stdout check commas rewrite malformed_directory symlink exclusive_options)
        sol_add_test(formatter_cli_${formatter_cli_case} LABELS cli
            COMMAND ${CMAKE_COMMAND}
                -DCASE=${formatter_cli_case}
                -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
                -DFIXTURE_DIR=${SOL_TESTS_DIR}/formatter_cli
                -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/formatter_cli/${formatter_cli_case}
                -P ${SOL_TESTS_DIR}/formatter_cli/test_formatter_cli.cmake)
    endforeach()
    sol_add_test(test_cli LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DFIXTURE_DIR=${SOL_TESTS_DIR}/test_cli
            -DRUN_FIXTURE=${SOL_TESTS_DIR}/run_cli/console.sol
            -DRUN_NONZERO_FIXTURE=${SOL_TESTS_DIR}/run_cli/exit_42.sol
            -DCLI_IO_HELPER=${SOL_CLI_IO_HELPER}
            -P ${SOL_TESTS_DIR}/test_cli/test_test_cli.cmake)
    if(SOL_ENABLE_WASM_BACKEND)
        sol_add_test(run_module_cli LABELS cli wasm
            COMMAND ${CMAKE_COMMAND}
                -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
                -DFIXTURE_DIR=${SOL_TESTS_DIR}/run_cli
                -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/run_module_cli
                -P ${SOL_TESTS_DIR}/run_cli/test_run_module.cmake)
    endif()
    sol_add_test(run_cli LABELS ${SOL_RUN_CLI_LABELS}
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DFIXTURE_DIR=${SOL_TESTS_DIR}/run_cli
            -P ${SOL_TESTS_DIR}/run_cli/test_run_cli.cmake)
    sol_add_test(contracts_cli LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DREPO_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DFIXTURE_DIR=${SOL_TESTS_DIR}/contracts_cli
            -P ${SOL_TESTS_DIR}/contracts_cli/test_contracts_cli.cmake)
    sol_add_test(diff_cli LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DREPO_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DFIXTURE_DIR=${SOL_TESTS_DIR}/diff_cli
            -P ${SOL_TESTS_DIR}/diff_cli/test_diff_cli.cmake)
    sol_add_test(patch_cli LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DFIXTURE_DIR=${SOL_TESTS_DIR}/patch_cli
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/patch_cli_work
            -P ${SOL_TESTS_DIR}/patch_cli/test_patch_cli.cmake)
    sol_add_test(merge_cli LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DFIXTURE_DIR=${SOL_TESTS_DIR}/merge_cli
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/merge_cli_work
            -P ${SOL_TESTS_DIR}/merge_cli/test_merge_cli.cmake)
    sol_add_test(merge_git LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DFIXTURE_DIR=${SOL_TESTS_DIR}/merge_cli
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/merge_git_work
            -P ${SOL_TESTS_DIR}/merge_cli/test_merge_git.cmake)
    sol_add_test(inspection_cli LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DSOURCE_FILE=${SOL_TESTS_DIR}/valid.sol
            -DINVALID_FILE=${SOL_TESTS_DIR}/invalid.sol
            -P ${SOL_TESTS_DIR}/inspection_cli/test_inspection_cli.cmake)
    sol_add_test(e6_conformance LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DPACKAGE_DIR=${SOL_TESTS_DIR}/conformance/e6
            -P ${SOL_TESTS_DIR}/conformance/test_e6_conformance.cmake)

    # The program corpus: language behavior, checked on both back ends. Each
    # corpus test runs `sol` in SOL_TEST_JOBS worker processes and tells CTest
    # so, so `ctest -j N` does not run it alongside N other tests. In a Wasm
    # build programs_wasm checks every interpreter run against its expected
    # output before comparing the module with it, so it replaces
    # programs_interpreter there.
    cmake_host_system_information(RESULT SOL_HOST_CORES QUERY NUMBER_OF_LOGICAL_CORES)
    set(SOL_TEST_JOBS ${SOL_HOST_CORES} CACHE STRING
        "Worker processes the program corpus tests use")
    if(SOL_ENABLE_WASM_BACKEND)
        set(SOL_CORPUS_TESTS programs_wasm programs_wasm_optimized)
        sol_add_test(programs_wasm LABELS cli wasm
            COMMAND "${Python3_EXECUTABLE}" ${SOL_TESTS_DIR}/programs/run.py
                --sol $<TARGET_FILE:sol> --jobs ${SOL_TEST_JOBS} --wasm)
        # The same comparison with Binaryen's optimizer (`-O`); slow, so the
        # everyday `ctest -LE slow` leaves it to the full Wasm suite.
        sol_add_test(programs_wasm_optimized LABELS cli wasm slow
            COMMAND "${Python3_EXECUTABLE}" ${SOL_TESTS_DIR}/programs/run.py
                --sol $<TARGET_FILE:sol> --jobs ${SOL_TEST_JOBS} --wasm-optimized)
    else()
        set(SOL_CORPUS_TESTS programs_interpreter)
        sol_add_test(programs_interpreter LABELS cli
            COMMAND "${Python3_EXECUTABLE}" ${SOL_TESTS_DIR}/programs/run.py
                --sol $<TARGET_FILE:sol> --jobs ${SOL_TEST_JOBS})
    endif()
    # Its time grows with every new case; give it room beyond the unit-test limit.
    set_tests_properties(${SOL_CORPUS_TESTS} PROPERTIES
        PROCESSORS ${SOL_TEST_JOBS} TIMEOUT 900)
endif()
