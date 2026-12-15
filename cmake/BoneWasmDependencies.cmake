# The Wasm backend is deliberately opt-in.  Do not add fallback search paths:
# a configured backend must be the exact pair selected by its roots.
if(CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR
        "BONE_ENABLE_WASM_BACKEND=ON does not support CMAKE_CROSSCOMPILING; "
        "the Binaryen/Wasmtime compatibility probe must run at configure time.")
endif()

foreach(bone_wasm_root BONE_BINARYEN_ROOT BONE_WASMTIME_ROOT)
    if(NOT ${bone_wasm_root} OR NOT IS_ABSOLUTE "${${bone_wasm_root}}"
        OR NOT IS_DIRECTORY "${${bone_wasm_root}}")
        message(FATAL_ERROR
            "BONE_ENABLE_WASM_BACKEND=ON requires ${bone_wasm_root} to name an "
            "existing absolute installation root (selected value: '${${bone_wasm_root}}').")
    endif()
endforeach()

# These discovery names are intentionally not user-configurable cache inputs.
# Clear them on every configure so a prior configure cannot mix dependency
# roots. A selected root may itself be a symlink, but every discovered item is
# checked below after resolving symlinks and must remain within that root.
foreach(bone_wasm_discovery
    BONE_BINARYEN_INCLUDE_DIR BONE_BINARYEN_LIBRARY BONE_BINARYEN_WASM_OPT
    BONE_WASMTIME_INCLUDE_DIR BONE_WASMTIME_LIBRARY)
    unset(${bone_wasm_discovery} CACHE)
    unset(${bone_wasm_discovery})
endforeach()
get_filename_component(BONE_BINARYEN_ROOT_REAL "${BONE_BINARYEN_ROOT}" REALPATH)
get_filename_component(BONE_WASMTIME_ROOT_REAL "${BONE_WASMTIME_ROOT}" REALPATH)

find_path(BONE_BINARYEN_INCLUDE_DIR binaryen-c.h
    PATHS "${BONE_BINARYEN_ROOT}/include" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
find_library(BONE_BINARYEN_LIBRARY NAMES binaryen
    PATHS "${BONE_BINARYEN_ROOT}/lib" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
find_program(BONE_BINARYEN_WASM_OPT NAMES wasm-opt
    PATHS "${BONE_BINARYEN_ROOT}/bin" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
find_path(BONE_WASMTIME_INCLUDE_DIR wasmtime.h
    PATHS "${BONE_WASMTIME_ROOT}/include" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
find_library(BONE_WASMTIME_LIBRARY NAMES wasmtime
    PATHS "${BONE_WASMTIME_ROOT}/lib" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)

foreach(bone_wasm_required
    BONE_BINARYEN_INCLUDE_DIR BONE_BINARYEN_LIBRARY BONE_BINARYEN_WASM_OPT
    BONE_WASMTIME_INCLUDE_DIR BONE_WASMTIME_LIBRARY)
    if(NOT ${bone_wasm_required})
        message(FATAL_ERROR
            "BONE_ENABLE_WASM_BACKEND=ON could not find ${bone_wasm_required} "
            "under the selected roots: Binaryen='${BONE_BINARYEN_ROOT}', "
            "Wasmtime='${BONE_WASMTIME_ROOT}'. Searches use NO_DEFAULT_PATH.")
    endif()
endforeach()
if(NOT EXISTS "${BONE_WASMTIME_INCLUDE_DIR}/wasm.h")
    message(FATAL_ERROR
        "BONE_ENABLE_WASM_BACKEND=ON requires Wasmtime's wasm.h under the "
        "selected include root '${BONE_WASMTIME_INCLUDE_DIR}'.")
endif()

function(bone_wasm_require_within_root item root label)
    get_filename_component(item_real "${item}" REALPATH)
    file(RELATIVE_PATH item_relative "${root}" "${item_real}")
    if(IS_ABSOLUTE "${item_relative}" OR item_relative MATCHES "^\\.\\.(/|$)")
        message(FATAL_ERROR
            "BONE_ENABLE_WASM_BACKEND=ON rejected ${label}: selected path "
            "'${item}' resolves to '${item_real}', outside selected root "
            "'${root}'. Symlinked roots/items are accepted only when their "
            "resolved paths remain within the selected root.")
    endif()
endfunction()

bone_wasm_require_within_root("${BONE_BINARYEN_INCLUDE_DIR}"
    "${BONE_BINARYEN_ROOT_REAL}" "Binaryen include directory")
bone_wasm_require_within_root("${BONE_BINARYEN_INCLUDE_DIR}/binaryen-c.h"
    "${BONE_BINARYEN_ROOT_REAL}" "Binaryen header")
bone_wasm_require_within_root("${BONE_BINARYEN_LIBRARY}"
    "${BONE_BINARYEN_ROOT_REAL}" "Binaryen library")
bone_wasm_require_within_root("${BONE_BINARYEN_WASM_OPT}"
    "${BONE_BINARYEN_ROOT_REAL}" "Binaryen wasm-opt")
bone_wasm_require_within_root("${BONE_WASMTIME_INCLUDE_DIR}"
    "${BONE_WASMTIME_ROOT_REAL}" "Wasmtime include directory")
bone_wasm_require_within_root("${BONE_WASMTIME_INCLUDE_DIR}/wasmtime.h"
    "${BONE_WASMTIME_ROOT_REAL}" "Wasmtime header")
bone_wasm_require_within_root("${BONE_WASMTIME_INCLUDE_DIR}/wasm.h"
    "${BONE_WASMTIME_ROOT_REAL}" "Wasmtime wasm.h header")
bone_wasm_require_within_root("${BONE_WASMTIME_LIBRARY}"
    "${BONE_WASMTIME_ROOT_REAL}" "Wasmtime library")

execute_process(
    COMMAND "${BONE_BINARYEN_WASM_OPT}" --version
    RESULT_VARIABLE BONE_BINARYEN_WASM_OPT_STATUS
    OUTPUT_VARIABLE BONE_BINARYEN_WASM_OPT_VERSION
    ERROR_VARIABLE BONE_BINARYEN_WASM_OPT_ERROR
)
string(REGEX REPLACE "[\r\n]+$" "" BONE_BINARYEN_WASM_OPT_VERSION
    "${BONE_BINARYEN_WASM_OPT_VERSION}")
if(NOT BONE_BINARYEN_WASM_OPT_STATUS EQUAL 0
    OR (NOT BONE_BINARYEN_WASM_OPT_VERSION STREQUAL "wasm-opt version 129"
        AND NOT BONE_BINARYEN_WASM_OPT_VERSION STREQUAL
            "wasm-opt version 129 (version_129)"))
    message(FATAL_ERROR
        "BONE_ENABLE_WASM_BACKEND=ON requires Binaryen 129. Selected wasm-opt "
        "'${BONE_BINARYEN_WASM_OPT}' returned '${BONE_BINARYEN_WASM_OPT_VERSION}' "
        "(status ${BONE_BINARYEN_WASM_OPT_STATUS}; stderr: ${BONE_BINARYEN_WASM_OPT_ERROR}).")
endif()

file(READ "${BONE_WASMTIME_INCLUDE_DIR}/wasmtime.h" BONE_WASMTIME_HEADER)
string(REGEX MATCH "#define[ \t]+WASMTIME_VERSION[ \t]+\\\"([^\\\"]+)\\\""
    BONE_WASMTIME_VERSION_MATCH "${BONE_WASMTIME_HEADER}")
set(BONE_WASMTIME_HEADER_VERSION "${CMAKE_MATCH_1}")
string(REGEX MATCH "#define[ \t]+WASMTIME_VERSION_MAJOR[ \t]+([0-9]+)"
    BONE_WASMTIME_MAJOR_MATCH "${BONE_WASMTIME_HEADER}")
set(BONE_WASMTIME_HEADER_MAJOR "${CMAKE_MATCH_1}")
string(REGEX MATCH "#define[ \t]+WASMTIME_VERSION_MINOR[ \t]+([0-9]+)"
    BONE_WASMTIME_MINOR_MATCH "${BONE_WASMTIME_HEADER}")
set(BONE_WASMTIME_HEADER_MINOR "${CMAKE_MATCH_1}")
string(REGEX MATCH "#define[ \t]+WASMTIME_VERSION_PATCH[ \t]+([0-9]+)"
    BONE_WASMTIME_PATCH_MATCH "${BONE_WASMTIME_HEADER}")
set(BONE_WASMTIME_HEADER_PATCH "${CMAKE_MATCH_1}")
if(NOT BONE_WASMTIME_HEADER_VERSION STREQUAL "49.0.1"
    OR NOT BONE_WASMTIME_HEADER_MAJOR STREQUAL "49"
    OR NOT BONE_WASMTIME_HEADER_MINOR STREQUAL "0"
    OR NOT BONE_WASMTIME_HEADER_PATCH STREQUAL "1")
    message(FATAL_ERROR
        "BONE_ENABLE_WASM_BACKEND=ON requires Wasmtime 49.0.1. Authoritative "
        "macros in '${BONE_WASMTIME_INCLUDE_DIR}/wasmtime.h' report "
        "version='${BONE_WASMTIME_HEADER_VERSION}', "
        "major='${BONE_WASMTIME_HEADER_MAJOR}', "
        "minor='${BONE_WASMTIME_HEADER_MINOR}', patch='${BONE_WASMTIME_HEADER_PATCH}'.")
endif()

get_filename_component(BONE_BINARYEN_LIBRARY_DIR "${BONE_BINARYEN_LIBRARY}" DIRECTORY)
get_filename_component(BONE_WASMTIME_LIBRARY_DIR "${BONE_WASMTIME_LIBRARY}" DIRECTORY)
set(BONE_WASM_PROBE_LINKER_FLAGS "")
if(APPLE OR UNIX)
    set(BONE_WASM_PROBE_LINKER_FLAGS
        "-Wl,-rpath,${BONE_BINARYEN_LIBRARY_DIR} -Wl,-rpath,${BONE_WASMTIME_LIBRARY_DIR}")
endif()
try_run(BONE_WASM_PROBE_RUN_RESULT BONE_WASM_PROBE_COMPILE_RESULT
    "${CMAKE_BINARY_DIR}/CMakeFiles/bone_wasm_dependency_probe"
    "${CMAKE_CURRENT_LIST_DIR}/BoneWasmDependencyProbe.c"
    CMAKE_FLAGS
        "-DCMAKE_C_STANDARD=17"
        "-DCMAKE_EXE_LINKER_FLAGS:STRING=${BONE_WASM_PROBE_LINKER_FLAGS}"
    COMPILE_DEFINITIONS
        "-I${BONE_BINARYEN_INCLUDE_DIR}"
        "-I${BONE_WASMTIME_INCLUDE_DIR}"
    LINK_LIBRARIES "${BONE_BINARYEN_LIBRARY}" "${BONE_WASMTIME_LIBRARY}"
    COMPILE_OUTPUT_VARIABLE BONE_WASM_PROBE_COMPILE_OUTPUT
    RUN_OUTPUT_VARIABLE BONE_WASM_PROBE_RUN_OUTPUT
)
if(NOT BONE_WASM_PROBE_COMPILE_RESULT)
    message(FATAL_ERROR
        "BONE_ENABLE_WASM_BACKEND=ON compatibility probe could not compile/link "
        "against Binaryen '${BONE_BINARYEN_LIBRARY}' and Wasmtime "
        "'${BONE_WASMTIME_LIBRARY}'. Compiler output:\n${BONE_WASM_PROBE_COMPILE_OUTPUT}")
endif()
if(NOT BONE_WASM_PROBE_RUN_RESULT EQUAL 0)
    message(FATAL_ERROR
        "BONE_ENABLE_WASM_BACKEND=ON compatibility probe failed while running "
        "the Binaryen serialize + Wasmtime validate/instantiate/call phase "
        "(exit '${BONE_WASM_PROBE_RUN_RESULT}'). Selected libraries: Binaryen "
        "'${BONE_BINARYEN_LIBRARY}', Wasmtime '${BONE_WASMTIME_LIBRARY}'. "
        "Probe output:\n${BONE_WASM_PROBE_RUN_OUTPUT}")
endif()

add_library(bone_binaryen_dependency UNKNOWN IMPORTED GLOBAL)
set_target_properties(bone_binaryen_dependency PROPERTIES
    IMPORTED_LOCATION "${BONE_BINARYEN_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES "${BONE_BINARYEN_INCLUDE_DIR}")
add_library(bone_wasmtime_dependency UNKNOWN IMPORTED GLOBAL)
set_target_properties(bone_wasmtime_dependency PROPERTIES
    IMPORTED_LOCATION "${BONE_WASMTIME_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES "${BONE_WASMTIME_INCLUDE_DIR}")
