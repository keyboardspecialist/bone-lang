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

add_library(sol_compiler STATIC
    src/compilation.c
    src/contract.c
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
    src/mir_render.c
    src/ownership.c
    src/package.c
    src/parser.c
    src/resource.c
    src/source.c
    src/syntax.c
    src/typecheck.c
    $<$<BOOL:${SOL_ENABLE_WASM_BACKEND}>:src/wasm_backend.c>
    $<$<BOOL:${SOL_ENABLE_WASM_BACKEND}>:src/wasm_checked_i64.c>
    $<$<BOOL:${SOL_ENABLE_WASM_BACKEND}>:src/wasm_scalar.c>
    $<$<BOOL:${SOL_ENABLE_WASM_BACKEND}>:src/wasm_represented.c>
    $<$<BOOL:${SOL_ENABLE_WASM_BACKEND}>:src/wasm_emit.c>
    $<$<BOOL:${SOL_ENABLE_WASM_BACKEND}>:src/wasm_emit_body.c>
    $<$<BOOL:${SOL_ENABLE_WASM_BACKEND}>:src/wasm_emit_runtime.c>
    $<$<BOOL:${SOL_ENABLE_WASM_BACKEND}>:src/wasm_emit_types.c>
    $<$<BOOL:${SOL_ENABLE_WASM_BACKEND}>:src/wasm_host.c>
)

target_include_directories(sol_compiler PUBLIC include)

if(SOL_ENABLE_WASM_BACKEND)
    target_link_libraries(sol_compiler PRIVATE
        sol_binaryen_dependency sol_wasmtime_dependency)
endif()

if(SOL_BUILD_FUZZERS)
    target_compile_options(sol_compiler PRIVATE
        -fsanitize=fuzzer-no-link,address,undefined
        -fno-omit-frame-pointer
    )
endif()

add_executable(sol src/main.c src/wasm_cli.c)
target_link_libraries(sol PRIVATE sol_compiler)
if(SOL_ENABLE_WASM_BACKEND)
    target_sources(sol PRIVATE src/emit_wasm_cli.c)
    target_compile_definitions(sol PRIVATE SOL_CLI_HAS_WASM=1)
endif()

if(SOL_BUILD_FUZZERS)
    target_link_options(sol PRIVATE -fsanitize=address,undefined)
endif()

if(MSVC)
    target_compile_options(sol_compiler PRIVATE /std:c17 /W4)
    target_compile_options(sol PRIVATE /std:c17 /W4)
elseif(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(sol_compiler PRIVATE
        -std=c17
        -Wall
        -Wextra
        -Wpedantic
        -Wshadow
        -Wconversion
    )
    target_compile_options(sol PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
    set_source_files_properties(src/wasm_cli.c PROPERTIES
        COMPILE_OPTIONS "-Wshadow;-Wconversion")
else()
    set_target_properties(sol_compiler sol PROPERTIES
        C_STANDARD 17
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
    )
endif()

if(SOL_ENABLE_SANITIZERS AND CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(sol_compiler PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(sol_compiler PRIVATE -fsanitize=address,undefined)
    target_compile_options(sol PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(sol PRIVATE -fsanitize=address,undefined)
endif()

if(SOL_BUILD_FUZZERS)
    add_subdirectory(fuzz)
endif()

include(CTest)
enable_testing()

if(BUILD_TESTING)
    target_compile_definitions(sol_compiler PRIVATE SOL_MIR_PLAN_TEST_HOOKS)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    include(cmake/SolTestSupport.cmake)
    add_library(sol_test_progress STATIC tests/support/test_progress.c)
    target_include_directories(sol_test_progress PUBLIC tests/support)
    add_executable(sol_progress_child tests/support/progress_child.c)
    target_link_libraries(sol_progress_child PRIVATE sol_test_progress)
    set_target_properties(sol_test_progress sol_progress_child PROPERTIES
        C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
    foreach(progress_target sol_test_progress sol_progress_child)
        if(MSVC)
            target_compile_options(${progress_target} PRIVATE /W4)
        elseif(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
            target_compile_options(${progress_target} PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
            if(SOL_ENABLE_SANITIZERS)
                target_compile_options(${progress_target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
                target_link_options(${progress_target} PRIVATE -fsanitize=address,undefined)
            endif()
        endif()
    endforeach()
    add_executable(sol_frontend_tests tests/frontend_tests.c)
    target_link_libraries(sol_frontend_tests PRIVATE sol_compiler)
    add_executable(sol_compilation_tests tests/compilation_tests.c)
    target_link_libraries(sol_compilation_tests PRIVATE sol_compiler)
    target_compile_definitions(sol_compilation_tests PRIVATE
        SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(sol_formatter_tests tests/formatter_tests.c)
    target_link_libraries(sol_formatter_tests PRIVATE sol_compiler)
    add_executable(sol_sema_tests tests/sema_tests.c)
    target_link_libraries(sol_sema_tests PRIVATE sol_compiler)
    add_executable(sol_typecheck_tests tests/typecheck_tests.c)
    target_link_libraries(sol_typecheck_tests PRIVATE sol_compiler)
    add_executable(sol_effectcheck_tests tests/effectcheck_tests.c)
    target_link_libraries(sol_effectcheck_tests PRIVATE sol_compiler)
    add_executable(sol_contract_tests tests/contract_tests.c)
    target_link_libraries(sol_contract_tests PRIVATE sol_compiler)
    add_executable(sol_package_tests tests/package_tests.c)
    target_link_libraries(sol_package_tests PRIVATE sol_compiler)
    target_compile_definitions(sol_package_tests PRIVATE
        SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(sol_ir_tests tests/ir_tests.c)
    target_link_libraries(sol_ir_tests PRIVATE sol_compiler)
    add_executable(sol_mir_tests tests/mir_tests.c)
    target_link_libraries(sol_mir_tests PRIVATE sol_compiler)
    add_executable(sol_mir_eval_tests tests/mir_eval_tests.c)
    target_link_libraries(sol_mir_eval_tests PRIVATE sol_compiler)
    add_executable(sol_mir_program_tests tests/mir_program_tests.c)
    target_link_libraries(sol_mir_program_tests PRIVATE sol_compiler)
    target_compile_definitions(sol_mir_program_tests PRIVATE
        SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(sol_mir_plan_tests tests/mir_plan_tests.c)
    target_link_libraries(sol_mir_plan_tests PRIVATE sol_compiler)
    target_compile_definitions(sol_mir_plan_tests PRIVATE
        SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(sol_mir_materialize_tests tests/mir_materialize_tests.c)
    target_link_libraries(sol_mir_materialize_tests PRIVATE sol_compiler)
    target_compile_definitions(sol_mir_materialize_tests PRIVATE
        SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(sol_mir_representation_tests tests/mir_representation_tests.c)
    target_link_libraries(sol_mir_representation_tests PRIVATE sol_compiler)
    target_compile_definitions(sol_mir_tests PRIVATE
        SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    target_compile_definitions(sol_mir_representation_tests PRIVATE
        SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(sol_mir_layout_tests tests/mir_layout_tests.c)
    target_link_libraries(sol_mir_layout_tests PRIVATE sol_compiler)
    target_compile_definitions(sol_mir_layout_tests PRIVATE
        SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(sol_mir_operations_tests tests/mir_operations_tests.c)
    target_link_libraries(sol_mir_operations_tests PRIVATE sol_compiler)
    target_compile_definitions(sol_mir_operations_tests PRIVATE
        SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(sol_mir_linkage_tests tests/mir_linkage_tests.c)
    target_link_libraries(sol_mir_linkage_tests PRIVATE sol_compiler)
    target_compile_definitions(sol_mir_linkage_tests PRIVATE
        SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(sol_mir_concrete_tests tests/mir_concrete_tests.c)
    target_link_libraries(sol_mir_concrete_tests PRIVATE sol_compiler)
    target_compile_definitions(sol_mir_concrete_tests PRIVATE
        SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(sol_mir_runtime_conventions_tests
        tests/mir_runtime_conventions_tests.c)
    target_link_libraries(sol_mir_runtime_conventions_tests PRIVATE sol_compiler)
    target_compile_definitions(sol_mir_runtime_conventions_tests PRIVATE
        SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(sol_mir_runtime_values_tests
        tests/mir_runtime_values_tests.c)
    target_link_libraries(sol_mir_runtime_values_tests PRIVATE sol_compiler)
    target_compile_definitions(sol_mir_runtime_values_tests PRIVATE
        SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(sol_mir_runtime_cleanup_tests tests/mir_runtime_cleanup_tests.c)
    target_link_libraries(sol_mir_runtime_cleanup_tests PRIVATE sol_compiler)
    target_compile_definitions(sol_mir_runtime_cleanup_tests PRIVATE
        SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(sol_mir_runtime_host_abi_tests tests/mir_runtime_host_abi_tests.c)
    target_link_libraries(sol_mir_runtime_host_abi_tests PRIVATE sol_compiler)
    target_compile_definitions(sol_mir_runtime_host_abi_tests PRIVATE
        SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(sol_mir_runtime_handler_abi_tests tests/mir_runtime_handler_abi_tests.c)
    target_link_libraries(sol_mir_runtime_handler_abi_tests PRIVATE sol_compiler)
    target_compile_definitions(sol_mir_runtime_handler_abi_tests PRIVATE
        SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(sol_mir_runtime_lowered_program_tests tests/mir_runtime_lowered_program_tests.c)
    target_link_libraries(sol_mir_runtime_lowered_program_tests PRIVATE sol_compiler)
    target_compile_definitions(sol_mir_runtime_lowered_program_tests PRIVATE
        SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_executable(sol_interpreter_tests tests/interpreter_tests.c)
    target_link_libraries(sol_interpreter_tests PRIVATE sol_compiler)
    add_executable(sol_inspection_tests tests/inspection_tests.c)
    target_link_libraries(sol_inspection_tests PRIVATE sol_compiler)
    add_executable(sol_test_declaration_tests tests/test_declaration_tests.c)
    target_link_libraries(sol_test_declaration_tests PRIVATE sol_compiler)
    if(SOL_ENABLE_WASM_BACKEND)
        add_executable(sol_wasm_backend_tests tests/wasm_backend_tests.c)
        target_link_libraries(sol_wasm_backend_tests PRIVATE sol_compiler)
        target_include_directories(sol_wasm_backend_tests PRIVATE src)
        add_executable(sol_wasm_scalar_tests tests/wasm_scalar_tests.c)
        target_link_libraries(sol_wasm_scalar_tests PRIVATE sol_compiler sol_wasmtime_dependency)
        target_include_directories(sol_wasm_scalar_tests PRIVATE src)
        target_compile_definitions(sol_wasm_scalar_tests PRIVATE
            SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
            SOL_TEST_BINARY_DIR="${CMAKE_CURRENT_BINARY_DIR}/p42_scalar_test_artifacts"
            SOL_MIR_PLAN_TEST_HOOKS)
        add_executable(sol_wasm_represented_tests tests/wasm_represented_tests.c)
        target_link_libraries(sol_wasm_represented_tests PRIVATE sol_compiler sol_binaryen_dependency sol_wasmtime_dependency)
        target_include_directories(sol_wasm_represented_tests PRIVATE src)
        target_compile_definitions(sol_wasm_represented_tests PRIVATE
            SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
            SOL_TEST_BINARY_DIR="${CMAKE_CURRENT_BINARY_DIR}/p43_represented_test_artifacts"
            SOL_MIR_PLAN_TEST_HOOKS)
    endif()
    if(UNIX)
        add_executable(sol_cli_io_helper tests/cli_io_helper.c)
        target_link_libraries(sol_cli_io_helper PRIVATE sol_test_progress)
        set(SOL_CLI_IO_HELPER $<TARGET_FILE:sol_cli_io_helper>)
    else()
        set(SOL_CLI_IO_HELPER "")
    endif()
    target_compile_definitions(sol_interpreter_tests PRIVATE
        SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    target_compile_definitions(sol_ir_tests PRIVATE
        SOL_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    get_property(sol_test_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
    foreach(test_target IN LISTS sol_test_targets)
        if(test_target MATCHES "^sol_.*_tests$")
            target_link_libraries(${test_target} PRIVATE sol_test_progress)
        endif()
    endforeach()
    if(MSVC)
        target_compile_options(sol_frontend_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_compilation_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_formatter_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_sema_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_typecheck_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_effectcheck_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_contract_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_package_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_ir_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_mir_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_mir_eval_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_mir_program_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_mir_plan_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_mir_materialize_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_mir_representation_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_mir_layout_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_mir_operations_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_mir_linkage_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_mir_concrete_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_mir_runtime_conventions_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_mir_runtime_values_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_mir_runtime_cleanup_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_mir_runtime_host_abi_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_mir_runtime_handler_abi_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_mir_runtime_lowered_program_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_interpreter_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_inspection_tests PRIVATE /std:c17 /W4)
        target_compile_options(sol_test_declaration_tests PRIVATE /std:c17 /W4)
        if(SOL_ENABLE_WASM_BACKEND)
            target_compile_options(sol_wasm_backend_tests PRIVATE /std:c17 /W4)
            target_compile_options(sol_wasm_scalar_tests PRIVATE /std:c17 /W4)
            target_compile_options(sol_wasm_represented_tests PRIVATE /std:c17 /W4)
        endif()
        if(UNIX)
            target_compile_options(sol_cli_io_helper PRIVATE /std:c17 /W4)
        endif()
    elseif(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(sol_frontend_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_compilation_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_formatter_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_sema_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_typecheck_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_effectcheck_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_contract_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_package_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_ir_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_mir_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_mir_eval_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_mir_program_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_mir_plan_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_mir_materialize_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_mir_representation_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_mir_layout_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_mir_operations_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_mir_linkage_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_mir_concrete_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_mir_runtime_conventions_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_mir_runtime_values_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_mir_runtime_cleanup_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_mir_runtime_host_abi_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_mir_runtime_handler_abi_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_mir_runtime_lowered_program_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_interpreter_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_inspection_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        target_compile_options(sol_test_declaration_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        if(SOL_ENABLE_WASM_BACKEND)
            target_compile_options(sol_wasm_backend_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
            target_compile_options(sol_wasm_scalar_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
            target_compile_options(sol_wasm_represented_tests PRIVATE -std=c17 -Wall -Wextra -Wpedantic -Wshadow -Wconversion)
        endif()
        if(UNIX)
            target_compile_options(sol_cli_io_helper PRIVATE -std=c17 -Wall -Wextra -Wpedantic)
        endif()
    else()
        set_target_properties(sol_frontend_tests sol_compilation_tests sol_formatter_tests sol_sema_tests sol_typecheck_tests sol_effectcheck_tests sol_contract_tests sol_package_tests sol_ir_tests sol_mir_tests sol_mir_eval_tests sol_mir_program_tests sol_mir_plan_tests sol_mir_materialize_tests sol_mir_representation_tests sol_mir_layout_tests sol_mir_operations_tests sol_mir_linkage_tests sol_mir_concrete_tests sol_mir_runtime_conventions_tests sol_mir_runtime_values_tests sol_mir_runtime_cleanup_tests sol_mir_runtime_host_abi_tests sol_mir_runtime_handler_abi_tests sol_mir_runtime_lowered_program_tests sol_interpreter_tests sol_inspection_tests sol_test_declaration_tests PROPERTIES
            C_STANDARD 17
            C_STANDARD_REQUIRED ON
            C_EXTENSIONS OFF
        )
        if(SOL_ENABLE_WASM_BACKEND)
            set_target_properties(sol_wasm_backend_tests sol_wasm_scalar_tests PROPERTIES
                C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
            set_target_properties(sol_wasm_represented_tests PROPERTIES
                C_STANDARD 17 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)
        endif()
    endif()

    if(SOL_ENABLE_SANITIZERS AND CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(sol_frontend_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_frontend_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_compilation_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_compilation_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_formatter_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_formatter_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_sema_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_sema_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_typecheck_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_typecheck_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_effectcheck_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_effectcheck_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_contract_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_contract_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_package_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_package_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_ir_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_ir_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_mir_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_mir_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_mir_eval_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_mir_eval_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_mir_program_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_mir_program_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_mir_plan_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_mir_plan_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_mir_materialize_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_mir_materialize_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_mir_representation_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_mir_representation_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_mir_layout_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_mir_layout_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_mir_operations_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_mir_operations_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_mir_linkage_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_mir_linkage_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_mir_concrete_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_mir_concrete_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_mir_runtime_conventions_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_mir_runtime_conventions_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_mir_runtime_values_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_mir_runtime_values_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_mir_runtime_cleanup_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_mir_runtime_cleanup_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_mir_runtime_host_abi_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_mir_runtime_host_abi_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_mir_runtime_handler_abi_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_mir_runtime_handler_abi_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_mir_runtime_lowered_program_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_mir_runtime_lowered_program_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_interpreter_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_interpreter_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_inspection_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_inspection_tests PRIVATE -fsanitize=address,undefined)
        target_compile_options(sol_test_declaration_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(sol_test_declaration_tests PRIVATE -fsanitize=address,undefined)
        if(TARGET sol_cli_io_helper)
            target_compile_options(sol_cli_io_helper PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(sol_cli_io_helper PRIVATE -fsanitize=address,undefined)
        endif()
        if(SOL_ENABLE_WASM_BACKEND)
            target_compile_options(sol_wasm_backend_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(sol_wasm_backend_tests PRIVATE -fsanitize=address,undefined)
            target_compile_options(sol_wasm_scalar_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(sol_wasm_scalar_tests PRIVATE -fsanitize=address,undefined)
            target_compile_options(sol_wasm_represented_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(sol_wasm_represented_tests PRIVATE -fsanitize=address,undefined)
        endif()
    endif()

    sol_add_test(NAME progress_support COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/support/test_progress_support.py"
        --child "$<TARGET_FILE:sol_progress_child>" --cmake "${CMAKE_COMMAND}")
    sol_add_test(NAME progress_integration COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/support/test_progress_integration.py"
        --cmake "${CMAKE_COMMAND}")
    sol_add_test(NAME frontend COMMAND sol_frontend_tests)
    sol_add_test(NAME compilation COMMAND sol_compilation_tests)
    sol_add_test(NAME formatter COMMAND sol_formatter_tests)
    sol_add_test(NAME sema COMMAND sol_sema_tests)
    sol_add_test(NAME typecheck COMMAND sol_typecheck_tests)
    sol_add_test(NAME effectcheck COMMAND sol_effectcheck_tests)
    sol_add_test(NAME contract COMMAND sol_contract_tests)
    sol_add_test(NAME package COMMAND sol_package_tests)
    sol_add_test(NAME ir COMMAND sol_ir_tests)
    sol_add_test(NAME mir COMMAND sol_mir_tests)
    sol_add_test(NAME mir_eval COMMAND sol_mir_eval_tests)
    sol_add_test(NAME mir_program COMMAND sol_mir_program_tests)
    sol_add_test(NAME mir_plan COMMAND sol_mir_plan_tests)
    sol_add_test(NAME mir_materialize COMMAND sol_mir_materialize_tests)
    sol_add_test(NAME mir_representation COMMAND sol_mir_representation_tests)
    sol_add_test(NAME mir_layout COMMAND sol_mir_layout_tests)
    sol_add_test(NAME mir_operations COMMAND sol_mir_operations_tests)
    sol_add_test(NAME mir_linkage COMMAND sol_mir_linkage_tests)
    sol_add_test(NAME mir_concrete COMMAND sol_mir_concrete_tests)
    sol_add_test(NAME mir_runtime_conventions COMMAND sol_mir_runtime_conventions_tests)
    sol_add_test(NAME mir_runtime_values COMMAND sol_mir_runtime_values_tests)
    sol_add_test(NAME mir_runtime_cleanup COMMAND sol_mir_runtime_cleanup_tests)
    sol_add_test(NAME mir_runtime_host_abi COMMAND sol_mir_runtime_host_abi_tests)
    sol_add_test(NAME mir_runtime_handler_abi COMMAND sol_mir_runtime_handler_abi_tests)
    sol_add_test(NAME mir_runtime_lowered_program COMMAND sol_mir_runtime_lowered_program_tests)
    sol_add_test(NAME interpreter COMMAND sol_interpreter_tests)
    sol_add_test(NAME inspection COMMAND sol_inspection_tests)
    sol_add_test(NAME test_declarations COMMAND sol_test_declaration_tests)
    if(SOL_ENABLE_WASM_BACKEND)
        sol_add_test(NAME wasm_backend COMMAND sol_wasm_backend_tests)
        sol_add_test(NAME wasm_scalar COMMAND sol_wasm_scalar_tests)
        sol_add_test(NAME wasm_represented COMMAND sol_wasm_represented_tests)
        if(UNIX)
            sol_add_test(NAME wasm_backend_config_rejections
                COMMAND ${CMAKE_COMMAND}
                    -DSOL_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                    -DSOL_CMAKE_GENERATOR=${CMAKE_GENERATOR}
                    -DSOL_SHARED_LIBRARY_PREFIX=${CMAKE_SHARED_LIBRARY_PREFIX}
                    -DSOL_SHARED_LIBRARY_SUFFIX=${CMAKE_SHARED_LIBRARY_SUFFIX}
                    -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/wasm_backend_config_rejections
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm_backend_config_rejections.cmake)
        endif()
    endif()
    sol_add_test(NAME cli_valid COMMAND sol check ${CMAKE_CURRENT_SOURCE_DIR}/tests/valid.sol)
    sol_add_test(NAME cli_mutable COMMAND sol check ${CMAKE_CURRENT_SOURCE_DIR}/tests/mutable.sol)
    sol_add_test(
        NAME cli_package_valid
        COMMAND sol check ${CMAKE_CURRENT_SOURCE_DIR}/tests/packages/valid
    )
    sol_add_test(
        NAME cli_package_mutable
        COMMAND sol check ${CMAKE_CURRENT_SOURCE_DIR}/tests/packages/mutable
    )
    sol_add_test(
        NAME cli_package_private_import
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DSOL_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/packages/private_import
            -DEXPECTED_CODE=SOL-RESOLVE-010
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_invalid.cmake
    )
    sol_add_test(
        NAME cli_package_missing_import
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DSOL_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/packages/missing_import
            -DEXPECTED_CODE=SOL-RESOLVE-008
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_invalid.cmake
    )
    sol_add_test(
        NAME cli_package_duplicate
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DSOL_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/packages/duplicate
            -DEXPECTED_CODE=SOL-RESOLVE-001
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_invalid.cmake
    )
    sol_add_test(
        NAME cli_invalid
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DSOL_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/invalid.sol
            -DEXPECTED_CODE=SOL-PARSE-004
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_invalid.cmake
    )
    sol_add_test(
        NAME cli_unresolved
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DSOL_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/unresolved.sol
            -DEXPECTED_CODE=SOL-RESOLVE-002
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_invalid.cmake
    )
    sol_add_test(
        NAME cli_type_error
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DSOL_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/invalid_type.sol
            -DEXPECTED_CODE=SOL-TYPE-002
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_invalid.cmake
    )
    sol_add_test(
        NAME cli_effect_error
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DSOL_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/invalid_effect.sol
            -DEXPECTED_CODE=SOL-EFFECT-002
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_invalid.cmake
    )
    sol_add_test(
        NAME cli_authority_error
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DSOL_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/invalid_authority.sol
            -DEXPECTED_CODE=SOL-EFFECT-010
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_invalid.cmake
    )
    sol_add_test(
        NAME cli_ownership_error
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DSOL_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/invalid_ownership.sol
            -DEXPECTED_CODE=SOL-OWNERSHIP-001
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_invalid.cmake
    )
    sol_add_test(
        NAME cli_borrow_error
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DSOL_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/invalid_borrow.sol
            -DEXPECTED_CODE=SOL-OWNERSHIP-002
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_invalid.cmake
    )
    sol_add_test(
        NAME cli_region_error
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DSOL_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/invalid_region.sol
            -DEXPECTED_CODE=SOL-REGION-001
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_invalid.cmake
    )

    foreach(formatter_cli_case stdout check rewrite malformed_directory symlink exclusive_options)
        sol_add_test(
            NAME formatter_cli_${formatter_cli_case}
            COMMAND ${CMAKE_COMMAND}
                -DCASE=${formatter_cli_case}
                -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
                -DFIXTURE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/formatter_cli
                -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/formatter_cli/${formatter_cli_case}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/formatter_cli/test_formatter_cli.cmake
        )
        set_tests_properties(formatter_cli_${formatter_cli_case} PROPERTIES LABELS formatter_cli)
    endforeach()
    sol_add_test(
        NAME test_cli
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DFIXTURE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli
            -DRUN_FIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/tests/run_cli/console.sol
            -DRUN_NONZERO_FIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/tests/run_cli/exit_42.sol
            -DCLI_IO_HELPER=${SOL_CLI_IO_HELPER}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli/test_test_cli.cmake
    )
    set_tests_properties(test_cli PROPERTIES LABELS test_cli)
    sol_add_test(
        NAME run_cli
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DFIXTURE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/run_cli
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_cli/test_run_cli.cmake
    )
    set_tests_properties(run_cli PROPERTIES LABELS run_cli)
    sol_add_test(
        NAME emit_wasm_cli
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DWASM_ENABLED=${SOL_ENABLE_WASM_BACKEND}
            -DFIXTURE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/conformance
            -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/emit_wasm_cli
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/emit_wasm_cli/test_emit_wasm_cli.cmake
    )
    sol_add_test(
        NAME represented_emit_cli
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DWASM_ENABLED=${SOL_ENABLE_WASM_BACKEND}
            -DFIXTURE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/conformance
            -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/represented_emit_cli
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/represented_emit_cli/test_represented_emit_cli.cmake
    )
    sol_add_test(
        NAME effects_cli
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DSOURCE_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/valid.sol
            -DPACKAGE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/packages/valid
            -DSUBSTITUTION_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/effects_cli/substitution.sol
            -DINVALID_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/invalid.sol
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/effects_cli/test_effects_cli.cmake
    )
    sol_add_test(
        NAME inspection_cli
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DSOURCE_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/valid.sol
            -DPACKAGE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/packages/valid
            -DGENERIC_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/inspection_cli/generic.sol
            -DTUPLE_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/inspection_cli/tuple.sol
            -DMUTABLE_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/mutable.sol
            -DINVALID_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/invalid.sol
            -DCLI_IO_HELPER=${SOL_CLI_IO_HELPER}
            -DPYTHON_EXECUTABLE=${Python3_EXECUTABLE}
            -DSCHEMA_FILE=${CMAKE_CURRENT_SOURCE_DIR}/schemas/sol-inspection-3.schema.json
            -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/inspection_cli
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/inspection_cli/test_inspection_cli.cmake
    )
    set_tests_properties(inspection_cli PROPERTIES LABELS inspection_cli)
    sol_add_test(
        NAME e6_conformance
        COMMAND ${CMAKE_COMMAND}
            -DSOL_EXECUTABLE=$<TARGET_FILE:sol>
            -DPACKAGE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/conformance/e6
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/conformance/test_e6_conformance.cmake
    )
    set_tests_properties(e6_conformance PROPERTIES LABELS conformance)

    # The program corpus: language behaviour, checked on both back ends.
    add_test(NAME programs_interpreter
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/programs/run.py"
            --sol "$<TARGET_FILE:sol>")
    set_tests_properties(programs_interpreter PROPERTIES LABELS programs TIMEOUT 600)
    if(SOL_ENABLE_WASM_BACKEND)
        add_test(NAME programs_wasm
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/programs/run.py"
                --sol "$<TARGET_FILE:sol>" --wasm)
        set_tests_properties(programs_wasm PROPERTIES LABELS programs TIMEOUT 600)
    endif()
endif()
