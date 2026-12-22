cmake_minimum_required(VERSION 3.17)

project(bone VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_EXTENSIONS OFF)

option(BONE_ENABLE_SANITIZERS "Enable address and undefined behavior sanitizers" OFF)
option(BONE_ENABLE_WERROR "Treat compiler warnings as errors" OFF)
set(BONE_WASMTIME_ROOT "" CACHE PATH
    "Absolute root of the exact Wasmtime 49.0.1 installation, which every build needs")

# Every build runs the seed and the compiler modules in Wasmtime, so a
# build without it is a configuration error.
include(cmake/BoneWasmDependencies.cmake)

if(BONE_ENABLE_WERROR)
    if(MSVC)
        add_compile_options(/WX)
    elseif(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        add_compile_options(-Werror)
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
function(bone_configure_target target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /std:c17 /W4)
    elseif(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(${target} PRIVATE -std=c17 -Wall -Wextra -Wpedantic
            -Wshadow -Wconversion)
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

# The standard prelude is Bone source embedded in every binary.
set(BONE_PRELUDE_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/prelude/prelude.bone)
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
# The Wasmtime host runs each call on a thread of its own.
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

# The host, which `bone` and the tools that build what it embeds share: it
# runs the seed, the compiler and the modules it builds in Wasmtime.
add_library(bone_cli OBJECT src/wasm_cli.c src/host.c src/host_files.c src/wasm_host.c
    src/entry_arguments.c src/program_description.c ${BONE_PRELUDE_GENERATED})
target_link_libraries(bone_cli PUBLIC Threads::Threads bone_wasmtime_dependency)
bone_configure_target(bone_cli)

add_executable(bone src/main.c)
target_link_libraries(bone PRIVATE bone_cli)
bone_configure_target(bone)

# The bootstrap (docs/design/bone-wasm-backend.md, sections 7 and 8): a
# bone without a compiler module runs the seed on compiler/ to build A, A
# builds E from compiler/embedded/, and bone embeds E with Wasmtime's
# compilation of it. A also builds B from compiler/, for the tests.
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
set(BONE_STAGE_E ${BONE_STAGES}/e.wasm)
# bone_compiler_stage(<module> <compiler> <mode> <package> [<source>...]):
# the compiler module builds the package, of compiler/ and the sources.
function(bone_compiler_stage module compiler mode package)
    get_filename_component(name ${module} NAME)
    add_custom_command(OUTPUT ${module}
        COMMAND ${CMAKE_COMMAND}
            -DBONE=$<TARGET_FILE:bone_bootstrap>
            -DCOMPILER=${compiler}
            -DMODE=${mode}
            -DPACKAGE=${package}
            -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DOUTPUT=${module}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/BoneCompilerStage.cmake
        DEPENDS bone_bootstrap ${compiler} ${BONE_COMPILER_PACKAGE} ${ARGN}
            ${CMAKE_CURRENT_SOURCE_DIR}/prelude/prelude.bone
            ${CMAKE_CURRENT_SOURCE_DIR}/cmake/BoneCompilerStage.cmake
        COMMENT "Building ${package}/ (${name})"
        VERBATIM)
endfunction()
bone_compiler_stage(${BONE_STAGE_A} ${BONE_SEED} --build compiler)
bone_compiler_stage(${BONE_STAGE_B} ${BONE_STAGE_A} --build compiler)
bone_compiler_stage(${BONE_STAGE_E} ${BONE_STAGE_A} --build-embedded compiler/embedded
    ${CMAKE_CURRENT_SOURCE_DIR}/compiler/embedded/main.bone
    ${CMAKE_CURRENT_SOURCE_DIR}/compiler/embedded/bone.package)
# Both bone and bone_compiler_module need A: a target of its own keeps a
# parallel make from building it twice.
add_custom_target(bone_stage_a DEPENDS ${BONE_STAGE_A})
add_custom_target(bone_compiler_module DEPENDS ${BONE_STAGE_B})
add_dependencies(bone_compiler_module bone_stage_a)
add_dependencies(bone bone_stage_a)
# bone_embed_compiler(<target> <module>): <target> embeds the compiler module
# and Wasmtime's compilation of it, made beside the stages.
function(bone_embed_compiler target module)
    set(compiled ${BONE_STAGES}/${target}.cwasm)
    add_custom_command(OUTPUT ${compiled}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${BONE_STAGES}
        COMMAND bone_serialize_compiler ${module} ${compiled}
        DEPENDS bone_serialize_compiler ${module}
        COMMENT "Compiling the compiler of ${target} with Wasmtime"
        VERBATIM)
    set(source ${CMAKE_CURRENT_BINARY_DIR}/generated/${target}_embedded_compiler.c)
    file(WRITE ${source}.in
        "#define BONE_EMBEDDED_COMPILER_MODULE \"${module}\"\n"
        "#define BONE_EMBEDDED_COMPILER_SERIALIZED \"${compiled}\"\n"
        "#include \"${CMAKE_CURRENT_SOURCE_DIR}/src/embedded_compiler.c\"\n")
    configure_file(${source}.in ${source} COPYONLY)
    set_source_files_properties(${source} PROPERTIES OBJECT_DEPENDS "${module};${compiled}")
    target_sources(${target} PRIVATE ${source})
endfunction()
bone_embed_compiler(bone ${BONE_STAGE_E})

include(CTest)

if(BUILD_TESTING)
    # The tests run B, the compiler as a program.
    add_custom_target(bone_test_modules ALL)
    add_dependencies(bone_test_modules bone_compiler_module)
    # The program corpus runner (tests/programs/run.py) needs Python.
    find_package(Python3 COMPONENTS Interpreter REQUIRED)

    # Timeouts are in seconds; sanitizer builds keep their historical allowance.
    if(BONE_ENABLE_SANITIZERS)
        set(BONE_TEST_TIMEOUT 180)
    else()
        set(BONE_TEST_TIMEOUT 120)
    endif()

    # bone_add_test(<name> COMMAND <command> [<arg>...])
    function(bone_add_test name)
        cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "COMMAND")
        if(arg_UNPARSED_ARGUMENTS OR NOT arg_COMMAND)
            message(FATAL_ERROR "bone_add_test(${name}) requires COMMAND")
        endif()
        add_test(NAME ${name} COMMAND ${arg_COMMAND})
        set_tests_properties(${name} PROPERTIES TIMEOUT ${BONE_TEST_TIMEOUT})
    endfunction()

    if(UNIX)
        bone_add_test(wasm_backend_config_rejections
            COMMAND ${CMAKE_COMMAND}
                -DBONE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                -DBONE_CMAKE_GENERATOR=${CMAKE_GENERATOR}
                -DBONE_SHARED_LIBRARY_PREFIX=${CMAKE_SHARED_LIBRARY_PREFIX}
                -DBONE_SHARED_LIBRARY_SUFFIX=${CMAKE_SHARED_LIBRARY_SUFFIX}
                -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/wasm_backend_config_rejections
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/wasm_backend_config_rejections.cmake)
    endif()

    if(UNIX)
        add_executable(bone_cli_io_helper tests/cli_io_helper.c)
        bone_configure_target(bone_cli_io_helper)
        set(BONE_CLI_IO_HELPER $<TARGET_FILE:bone_cli_io_helper>)
    else()
        set(BONE_CLI_IO_HELPER "")
    endif()

    set(BONE_TESTS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/tests)

    bone_add_test(cli_valid COMMAND bone check ${BONE_TESTS_DIR}/valid.bone)
    bone_add_test(cli_mutable COMMAND bone check ${BONE_TESTS_DIR}/mutable.bone)
    bone_add_test(cli_package_valid
        COMMAND bone check ${BONE_TESTS_DIR}/packages/valid)
    bone_add_test(cli_package_mutable
        COMMAND bone check ${BONE_TESTS_DIR}/packages/mutable)

    # bone_add_check_invalid_test(<name> <path under tests/> <expected diagnostic code>)
    function(bone_add_check_invalid_test name source expected_code)
        bone_add_test(${name}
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
    bone_add_test(cli_dependency_transitive_build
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
        bone_add_test(${name}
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
    # Package paths through symbolic links and `..`.
    bone_add_test(cli_package_symbolic_links
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/package_symbolic_links
            -P ${BONE_TESTS_DIR}/packages/test_symbolic_links.cmake)
    # Boundaries at the command line: tests/packages/boundaries.
    bone_add_test(cli_boundaries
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

    foreach(formatter_cli_case stdout check commas rewrite malformed_directory symlink exclusive_options)
        bone_add_test(formatter_cli_${formatter_cli_case}
            COMMAND ${CMAKE_COMMAND}
                -DCASE=${formatter_cli_case}
                -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
                -DFIXTURE_DIR=${BONE_TESTS_DIR}/formatter_cli
                -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/formatter_cli/${formatter_cli_case}
                -P ${BONE_TESTS_DIR}/formatter_cli/test_formatter_cli.cmake)
    endforeach()
    # The examples, the prelude and the Bone compiler are in canonical form.
    bone_add_test(formatter_canonical_examples
        COMMAND $<TARGET_FILE:bone> fmt --check ${CMAKE_CURRENT_SOURCE_DIR}/examples)
    # examples/lexer has its own manifest, so checking examples/ stops at it.
    bone_add_test(formatter_canonical_lexer_example
        COMMAND $<TARGET_FILE:bone> fmt --check ${CMAKE_CURRENT_SOURCE_DIR}/examples/lexer)
    bone_add_test(formatter_canonical_compiler
        COMMAND $<TARGET_FILE:bone> fmt --check ${CMAKE_CURRENT_SOURCE_DIR}/compiler)
    bone_add_test(formatter_canonical_embedded
        COMMAND $<TARGET_FILE:bone> fmt --check ${CMAKE_CURRENT_SOURCE_DIR}/compiler/embedded)
    bone_add_test(formatter_canonical_prelude
        COMMAND $<TARGET_FILE:bone> fmt --check ${CMAKE_CURRENT_SOURCE_DIR}/prelude/prelude.bone)
    bone_add_test(test_cli
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DFIXTURE_DIR=${BONE_TESTS_DIR}/test_cli
            -DRUN_FIXTURE=${BONE_TESTS_DIR}/run_cli/console.bone
            -DRUN_NONZERO_FIXTURE=${BONE_TESTS_DIR}/run_cli/exit_42.bone
            -DCLI_IO_HELPER=${BONE_CLI_IO_HELPER}
            -P ${BONE_TESTS_DIR}/test_cli/test_test_cli.cmake)
    bone_add_test(run_module_cli
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DFIXTURE_DIR=${BONE_TESTS_DIR}/run_cli
            -DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/run_module_cli
            -P ${BONE_TESTS_DIR}/run_cli/test_run_module.cmake)
    bone_add_test(run_cli
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DFIXTURE_DIR=${BONE_TESTS_DIR}/run_cli
            -P ${BONE_TESTS_DIR}/run_cli/test_run_cli.cmake)
    bone_add_test(contracts_cli
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DREPO_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DFIXTURE_DIR=${BONE_TESTS_DIR}/contracts_cli
            -P ${BONE_TESTS_DIR}/contracts_cli/test_contracts_cli.cmake)
    bone_add_test(diff_cli
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DREPO_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DFIXTURE_DIR=${BONE_TESTS_DIR}/diff_cli
            -P ${BONE_TESTS_DIR}/diff_cli/test_diff_cli.cmake)
    bone_add_test(patch_cli
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DFIXTURE_DIR=${BONE_TESTS_DIR}/patch_cli
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/patch_cli_work
            -P ${BONE_TESTS_DIR}/patch_cli/test_patch_cli.cmake)
    bone_add_test(merge_cli
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DFIXTURE_DIR=${BONE_TESTS_DIR}/merge_cli
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/merge_cli_work
            -P ${BONE_TESTS_DIR}/merge_cli/test_merge_cli.cmake)
    bone_add_test(merge_git
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DFIXTURE_DIR=${BONE_TESTS_DIR}/merge_cli
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/merge_git_work
            -P ${BONE_TESTS_DIR}/merge_cli/test_merge_git.cmake)
    bone_add_test(inspection_cli
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DSOURCE_FILE=${BONE_TESTS_DIR}/valid.bone
            -DINVALID_FILE=${BONE_TESTS_DIR}/invalid.bone
            -P ${BONE_TESTS_DIR}/inspection_cli/test_inspection_cli.cmake)
    bone_add_test(e6_conformance
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DPACKAGE_DIR=${BONE_TESTS_DIR}/conformance/e6
            -P ${BONE_TESTS_DIR}/conformance/test_e6_conformance.cmake)

    # The program corpus: language behavior. programs_wasm checks every run
    # against its expected output: each program is built once by the
    # embedded compiler and its module run. Each corpus test runs `bone` in
    # BONE_TEST_JOBS worker processes and tells CTest so, so `ctest -j N` does
    # not run it alongside N other tests.
    cmake_host_system_information(RESULT BONE_HOST_CORES QUERY NUMBER_OF_LOGICAL_CORES)
    set(BONE_TEST_JOBS ${BONE_HOST_CORES} CACHE STRING
        "Worker processes the program corpus tests use")
    bone_add_test(programs_wasm
        COMMAND "${Python3_EXECUTABLE}" ${BONE_TESTS_DIR}/programs/run.py
            --bone $<TARGET_FILE:bone> --jobs ${BONE_TEST_JOBS})
    # The seed is a second opinion (tests/seed_differs.py): bone_seed is bone
    # with the seed embedded instead of E. programs_seed holds its runs of the
    # corpus to the same expected outputs, and seed_diagnostics compares what
    # the two say of compiler/, but for the differences
    # tests/seed-differs.txt lists.
    add_executable(bone_seed src/main.c)
    target_link_libraries(bone_seed PRIVATE bone_cli)
    bone_configure_target(bone_seed)
    bone_embed_compiler(bone_seed ${BONE_SEED})
    bone_add_test(programs_seed
        COMMAND "${Python3_EXECUTABLE}" ${BONE_TESTS_DIR}/programs/run.py
            --bone $<TARGET_FILE:bone_seed> --seed --jobs ${BONE_TEST_JOBS})
    bone_add_test(seed_diagnostics
        COMMAND "${Python3_EXECUTABLE}" ${BONE_TESTS_DIR}/seed_diagnostics.py
            --bone $<TARGET_FILE:bone> --seed $<TARGET_FILE:bone_seed> --jobs ${BONE_TEST_JOBS})
    # B, the compiler as a program, runs the comparisons of compiler/.
    set(BONE_COMPILER_MODULE --module ${BONE_STAGE_B})
    # The bootstrap's checks (docs/design/bone-wasm-backend.md, section 7):
    # the fixed point, B = C, which bone builds from compiler/; and the seed reproduces
    # itself, A = seed, when seed/source.sha256 matches the sources.
    bone_add_test(bootstrap_fixed_point
        COMMAND ${CMAKE_COMMAND}
            -DBONE_EXECUTABLE=$<TARGET_FILE:bone>
            -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DSTAGE_B=${BONE_STAGE_B}
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/tests/bootstrap_fixed_point
            -P ${BONE_TESTS_DIR}/bootstrap/fixed_point.cmake)
    # Nobody but the embedded module gets PackagePaths and ProbeModules from
    # the host.
    bone_add_test(host_capabilities
        COMMAND "${Python3_EXECUTABLE}" ${BONE_TESTS_DIR}/bootstrap/host_capabilities.py
            --bone $<TARGET_FILE:bone> ${BONE_COMPILER_MODULE} --embedded ${BONE_STAGE_E})
    # Functions of a fixture package called on given inputs. The module it is
    # given shows that the compiler as a program runs none.
    bone_add_test(probes
        COMMAND "${Python3_EXECUTABLE}" ${BONE_TESTS_DIR}/probes/probes.py
            --bone $<TARGET_FILE:bone> ${BONE_COMPILER_MODULE})
    bone_add_test(bootstrap_seed
        COMMAND ${CMAKE_COMMAND}
            -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DSTAGE_A=${BONE_STAGE_A}
            -P ${BONE_TESTS_DIR}/bootstrap/seed.cmake)
    set_tests_properties(bootstrap_seed PROPERTIES
        SKIP_REGULAR_EXPRESSION "the seed was built from other sources")
    # The JavaScript host (host/bone.mjs) runs some corpus programs' built modules
    # under Node, when Node is installed.
    find_program(BONE_NODE_EXECUTABLE node)
    if(BONE_NODE_EXECUTABLE)
        bone_add_test(programs_js_host
            COMMAND "${Python3_EXECUTABLE}" ${BONE_TESTS_DIR}/programs/js_host.py
                --bone $<TARGET_FILE:bone> --node ${BONE_NODE_EXECUTABLE})
    endif()
    # The scripts below run a Bone program many times: they build it once and
    # run the module, with many inputs to a run and runs in BONE_TEST_JOBS
    # worker processes, as the corpus tests do.
    # examples/lexer, which counts tokens with the lexer of compiler/, on a
    # 1 MB input.
    bone_add_test(lexer_example_tests
        COMMAND bone test ${CMAKE_CURRENT_SOURCE_DIR}/examples/lexer)
    bone_add_test(lexer_example
        COMMAND "${Python3_EXECUTABLE}" ${BONE_TESTS_DIR}/lexer_example.py
            --bone $<TARGET_FILE:bone>)
    bone_add_test(compiler_embedded
        COMMAND bone check ${CMAKE_CURRENT_SOURCE_DIR}/compiler/embedded)
    bone_add_test(compiler_tests
        COMMAND bone test ${CMAKE_CURRENT_SOURCE_DIR}/compiler)
    # The recorded verdicts (tests/recorded.py): what the parser and the
    # formatter (compiler_front_end) and every check (compiler_checks) must
    # say of the corpus and of altered copies of it. The C front end recorded
    # them, and tests/amend_verdicts.py amends them; no test writes one.
    bone_add_test(compiler_front_end
        COMMAND "${Python3_EXECUTABLE}" ${BONE_TESTS_DIR}/compiler_front_end.py
            --bone $<TARGET_FILE:bone> --jobs ${BONE_TEST_JOBS} ${BONE_COMPILER_MODULE})
    bone_add_test(compiler_checks
        COMMAND "${Python3_EXECUTABLE}" ${BONE_TESTS_DIR}/compiler_checks.py
            --bone $<TARGET_FILE:bone> --jobs ${BONE_TEST_JOBS} ${BONE_COMPILER_MODULE})
    # Broken programs, which the compiler must reject or build
    # (tests/fuzz_compiler.py); CI runs more of them.
    bone_add_test(compiler_fuzz
        COMMAND "${Python3_EXECUTABLE}" ${BONE_TESTS_DIR}/fuzz_compiler.py
            --bone $<TARGET_FILE:bone> --jobs ${BONE_TEST_JOBS} ${BONE_COMPILER_MODULE}
            --runs 500 --failures ${CMAKE_CURRENT_BINARY_DIR}/fuzz-failures)
    # examples/json, a JSON formatter in Bone, against Python's json module on
    # a 4 MB generated document.
    bone_add_test(json_example
        COMMAND "${Python3_EXECUTABLE}" ${BONE_TESTS_DIR}/json_example.py
            --bone $<TARGET_FILE:bone>)
    # They run in BONE_TEST_JOBS processes; fast on an idle machine, but give
    # a loaded one room.
    set_tests_properties(programs_wasm programs_seed seed_diagnostics
        compiler_front_end compiler_checks compiler_fuzz PROPERTIES PROCESSORS ${BONE_TEST_JOBS})
    set_tests_properties(programs_wasm programs_seed seed_diagnostics host_capabilities lexer_example
        compiler_front_end compiler_checks compiler_fuzz json_example PROPERTIES TIMEOUT 900)
endif()
