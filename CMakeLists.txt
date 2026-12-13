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
            ${CMAKE_CURRENT_SOURCE_DIR}/Sol_Programming_Language_Design_Specification_v0.2.pdf
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/docs/specification.typ
        COMMENT "Building Sol Design Specification v0.2"
        VERBATIM
    )
else()
    add_custom_target(manual
        COMMAND ${CMAKE_COMMAND} -E echo
            "Typst was not found. Install Typst 0.15.1, reconfigure CMake, or run: typst compile docs/specification.typ Sol_Programming_Language_Design_Specification_v0.2.pdf"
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
    src/compilation.c
    src/contract.c
    src/contract_diff.c
    src/contract_view.c
    src/declaration_index.c
    src/diagnostic.c
    src/effectcheck.c
    src/effects.c
    src/formatter.c
    src/hir.c
    src/inspection.c
    src/ir.c
    src/interpreter.c
    src/lexer.c
    src/mir.c
    src/mir_concrete.c
    src/mir_concrete_validate.c
    src/mir_eval.c
    src/mir_layout.c
    src/mir_layout_validate.c
    src/mir_linkage.c
    src/mir_linkage_digest.c
    src/mir_linkage_validate.c
    src/mir_materialize.c
    src/mir_materialize_validate.c
    src/mir_operations.c
    src/mir_operations_validate.c
    src/mir_plan.c
    src/mir_program.c
    src/mir_representation.c
    src/mir_representation_validate.c
    src/mir_runtime_conventions.c
    src/mir_runtime_conventions_validate.c
    src/mir_runtime_values.c
    src/mir_runtime_values_validate.c
    src/mir_runtime_cleanup.c
    src/mir_runtime_cleanup_validate.c
    src/mir_runtime_host_abi.c
    src/mir_runtime_host_abi_validate.c
    src/mir_runtime_handler_abi.c
    src/mir_runtime_handler_abi_validate.c
    src/mir_runtime_lowered_program.c
    src/mir_runtime_lowered_program_validate.c
    src/merge.c
    src/mir_render.c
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
if(SOL_ENABLE_WASM_BACKEND)
    list(APPEND SOL_COMPILER_SOURCES
        src/wasm_backend.c
        src/wasm_checked_i64.c
        src/wasm_scalar.c
        src/wasm_represented.c
        src/wasm_emit.c
        src/wasm_emit_body.c
        src/wasm_emit_runtime.c
        src/wasm_emit_types.c
        src/wasm_host.c
    )
endif()

# The compiler is built as a static library twice: `sol_compiler` is what the
# `sol` binary ships, and `sol_compiler_testhooks` (tests only) is the same
# sources with the fault-injection and observation hooks compiled in.
function(sol_add_compiler_library target)
    add_library(${target} STATIC ${SOL_COMPILER_SOURCES})
    target_include_directories(${target} PUBLIC include)
    if(SOL_ENABLE_WASM_BACKEND)
        target_link_libraries(${target} PRIVATE
            sol_binaryen_dependency sol_wasmtime_dependency)
    endif()
    if(SOL_BUILD_FUZZERS)
        target_compile_options(${target} PRIVATE
            -fsanitize=fuzzer-no-link,address,undefined
            -fno-omit-frame-pointer
        )
    endif()
    sol_configure_target(${target} STRICT)
endfunction()

sol_add_compiler_library(sol_compiler)

# `sol run` executes the interpreter on its own thread.
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

add_executable(sol src/main.c src/wasm_cli.c)
target_link_libraries(sol PRIVATE sol_compiler Threads::Threads)
if(SOL_ENABLE_WASM_BACKEND)
    target_sources(sol PRIVATE src/emit_wasm_cli.c)
    target_compile_definitions(sol PRIVATE SOL_CLI_HAS_WASM=1)
endif()
if(SOL_BUILD_FUZZERS)
    target_link_options(sol PRIVATE -fsanitize=address,undefined)
endif()
sol_configure_target(sol)
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    set_source_files_properties(src/wasm_cli.c PROPERTIES
        COMPILE_OPTIONS "-Wshadow;-Wconversion")
endif()

if(SOL_BUILD_FUZZERS)
    add_subdirectory(fuzz)
endif()

include(CTest)

if(BUILD_TESTING)
    # Only the inspection CLI test needs Python (JSON schema validation).
    find_package(Python3 COMPONENTS Interpreter REQUIRED)

    sol_add_compiler_library(sol_compiler_testhooks)
    target_compile_definitions(sol_compiler_testhooks PRIVATE SOL_MIR_PLAN_TEST_HOOKS)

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

    # sol_add_c_test(<name> LABELS <label>... [STEM <stem>] [STRICT]
    #                [LIBS <target>...] [DEFINITIONS <definition>...])
    # Builds tests/<stem>_tests.c (stem defaults to the test name) as
    # sol_<stem>_tests against the hook-enabled library and registers it.
    function(sol_add_c_test name)
        cmake_parse_arguments(PARSE_ARGV 1 arg "STRICT" "STEM" "LABELS;LIBS;DEFINITIONS")
        if(arg_UNPARSED_ARGUMENTS)
            message(FATAL_ERROR "sol_add_c_test(${name}): unexpected ${arg_UNPARSED_ARGUMENTS}")
        endif()
        if(NOT arg_STEM)
            set(arg_STEM ${name})
        endif()
        set(target sol_${arg_STEM}_tests)
        add_executable(${target} tests/${arg_STEM}_tests.c)
        target_link_libraries(${target} PRIVATE sol_compiler_testhooks ${arg_LIBS})
        target_compile_definitions(${target} PRIVATE
            SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
            ${arg_DEFINITIONS}
        )
        if(arg_STRICT)
            sol_configure_target(${target} STRICT)
        else()
            sol_configure_target(${target})
        endif()
        sol_add_test(${name} LABELS ${arg_LABELS} COMMAND ${target})
    endfunction()

    foreach(unit_test
        frontend compilation formatter sema typecheck effectcheck contract package
        ir mir mir_eval mir_program mir_plan mir_materialize mir_representation
        mir_layout mir_operations mir_linkage mir_concrete interpreter inspection)
        sol_add_c_test(${unit_test} LABELS unit)
    endforeach()
    sol_add_c_test(test_declarations STEM test_declaration LABELS unit)
    sol_add_c_test(sha256 LABELS unit STRICT)

    foreach(slow_unit_test
        mir_runtime_conventions mir_runtime_values mir_runtime_cleanup
        mir_runtime_host_abi mir_runtime_handler_abi mir_runtime_lowered_program)
        sol_add_c_test(${slow_unit_test} LABELS unit slow)
    endforeach()

    if(SOL_ENABLE_WASM_BACKEND)
        sol_add_c_test(wasm_backend LABELS wasm)
        sol_add_c_test(wasm_scalar LABELS wasm slow STRICT
            LIBS sol_wasmtime_dependency
            DEFINITIONS
                SOL_TEST_BINARY_DIR="${CMAKE_CURRENT_BINARY_DIR}/p42_scalar_test_artifacts"
                SOL_MIR_PLAN_TEST_HOOKS)
        sol_add_c_test(wasm_represented LABELS wasm slow STRICT
            LIBS sol_binaryen_dependency sol_wasmtime_dependency
            DEFINITIONS
                SOL_TEST_BINARY_DIR="${CMAKE_CURRENT_BINARY_DIR}/p43_represented_test_artifacts"
                SOL_MIR_PLAN_TEST_HOOKS)
        foreach(wasm_test_target
            sol_wasm_backend_tests sol_wasm_scalar_tests sol_wasm_represented_tests)
            target_include_directories(${wasm_test_target} PRIVATE src)
        endforeach()
        if(UNIX)
            sol_add_test(wasm_backend_config_rejections LABELS wasm slow
                COMMAND ${CMAKE_COMMAND}
                    -DSOL_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                    -DSOL_CMAKE_GENERATOR=${CMAKE_GENERATOR}
                    -DSOL_SHARED_LIBRARY_PREFIX=${CMAKE_SHARED_LIBRARY_PREFIX}
                    -DSOL_SHARED_LIBRARY_SUFFIX=${CMAKE_SHARED_LIBRARY_SUFFIX}
                    -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/wasm_backend_config_rejections
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm_backend_config_rejections.cmake)
        endif()
        # The two emission CLI tests only emit real modules in a Wasm build,
        # where emit_wasm_cli takes over 30 s. A Wasm-enabled `sol` also loads
        # the two Wasm libraries on every launch, which pushes run_cli (over a
        # hundred launches) past 10 s.
        set(SOL_EMIT_WASM_CLI_LABELS cli wasm slow)
        set(SOL_REPRESENTED_EMIT_CLI_LABELS cli wasm)
        set(SOL_RUN_CLI_LABELS cli slow)
    else()
        set(SOL_EMIT_WASM_CLI_LABELS cli)
        set(SOL_REPRESENTED_EMIT_CLI_LABELS cli)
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
    sol_add_check_invalid_test(cli_invalid invalid.sol SOL-PARSE-004)
    sol_add_check_invalid_test(cli_unresolved unresolved.sol SOL-RESOLVE-002)
    sol_add_check_invalid_test(cli_type_error invalid_type.sol SOL-TYPE-002)
    sol_add_check_invalid_test(cli_effect_error invalid_effect.sol SOL-EFFECT-002)
    sol_add_check_invalid_test(cli_authority_error invalid_authority.sol SOL-EFFECT-010)
    sol_add_check_invalid_test(cli_ownership_error invalid_ownership.sol SOL-OWNERSHIP-001)
    sol_add_check_invalid_test(cli_borrow_error invalid_borrow.sol SOL-OWNERSHIP-002)
    sol_add_check_invalid_test(cli_region_error invalid_region.sol SOL-REGION-001)
    sol_add_test(cli_diagnostic_limit LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DWASM_ENABLED=${SOL_ENABLE_WASM_BACKEND}
            -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/diagnostic_limit_cli
            -P ${SOL_TESTS_DIR}/diagnostic_limit_cli.cmake)

    foreach(formatter_cli_case stdout check rewrite malformed_directory symlink exclusive_options)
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
    sol_add_test(run_cli LABELS ${SOL_RUN_CLI_LABELS}
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DFIXTURE_DIR=${SOL_TESTS_DIR}/run_cli
            -P ${SOL_TESTS_DIR}/run_cli/test_run_cli.cmake)
    sol_add_test(emit_wasm_cli LABELS ${SOL_EMIT_WASM_CLI_LABELS}
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DWASM_ENABLED=${SOL_ENABLE_WASM_BACKEND}
            -DFIXTURE_DIR=${SOL_TESTS_DIR}/conformance
            -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/emit_wasm_cli
            -P ${SOL_TESTS_DIR}/emit_wasm_cli/test_emit_wasm_cli.cmake)
    sol_add_test(represented_emit_cli LABELS ${SOL_REPRESENTED_EMIT_CLI_LABELS}
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DWASM_ENABLED=${SOL_ENABLE_WASM_BACKEND}
            -DFIXTURE_DIR=${SOL_TESTS_DIR}/conformance
            -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/represented_emit_cli
            -P ${SOL_TESTS_DIR}/represented_emit_cli/test_represented_emit_cli.cmake)
    sol_add_test(effects_cli LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DSOURCE_FILE=${SOL_TESTS_DIR}/valid.sol
            -DPACKAGE_DIR=${SOL_TESTS_DIR}/packages/valid
            -DSUBSTITUTION_FILE=${SOL_TESTS_DIR}/effects_cli/substitution.sol
            -DINVALID_FILE=${SOL_TESTS_DIR}/invalid.sol
            -P ${SOL_TESTS_DIR}/effects_cli/test_effects_cli.cmake)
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
            -DPACKAGE_DIR=${SOL_TESTS_DIR}/packages/valid
            -DGENERIC_FILE=${SOL_TESTS_DIR}/inspection_cli/generic.sol
            -DTUPLE_FILE=${SOL_TESTS_DIR}/inspection_cli/tuple.sol
            -DMUTABLE_FILE=${SOL_TESTS_DIR}/mutable.sol
            -DINVALID_FILE=${SOL_TESTS_DIR}/invalid.sol
            -DCLI_IO_HELPER=${SOL_CLI_IO_HELPER}
            -DPYTHON_EXECUTABLE=${Python3_EXECUTABLE}
            -DSCHEMA_FILE=${CMAKE_CURRENT_SOURCE_DIR}/schemas/sol-inspection-3.schema.json
            -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/inspection_cli
            -P ${SOL_TESTS_DIR}/inspection_cli/test_inspection_cli.cmake)
    sol_add_test(e6_conformance LABELS cli
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DPACKAGE_DIR=${SOL_TESTS_DIR}/conformance/e6
            -P ${SOL_TESTS_DIR}/conformance/test_e6_conformance.cmake)

    # The program corpus: language behavior, checked on both back ends.
    sol_add_test(programs_interpreter LABELS cli
        COMMAND "${Python3_EXECUTABLE}" ${SOL_TESTS_DIR}/programs/run.py
            --sol $<TARGET_FILE:sol>)
    if(SOL_ENABLE_WASM_BACKEND)
        sol_add_test(programs_wasm LABELS cli wasm
            COMMAND "${Python3_EXECUTABLE}" ${SOL_TESTS_DIR}/programs/run.py
                --sol $<TARGET_FILE:sol> --wasm)
    endif()
endif()
