# One stage of the bootstrap (docs/design/bone-wasm-backend.md, section 7):
# BONE runs the compiler module COMPILER on compiler/ below SOURCE_DIR, as
# scripts/update-seed.sh does, and the module it builds is written to OUTPUT.
foreach(input BONE COMPILER SOURCE_DIR OUTPUT)
    if(NOT DEFINED ${input})
        message(FATAL_ERROR "BoneCompilerStage.cmake needs ${input}")
    endif()
endforeach()
set(work "${OUTPUT}.out")
file(REMOVE_RECURSE "${work}")
file(MAKE_DIRECTORY "${work}")
execute_process(
    COMMAND "${BONE}" run "${COMPILER}" --dir=source=. --dir=prelude=prelude "--dir=out=${work}"
        -- --build compiler
    WORKING_DIRECTORY "${SOURCE_DIR}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE errors)
set(size "")
if(EXISTS "${work}/compiler.wasm")
    file(SIZE "${work}/compiler.wasm" size)
endif()
if(NOT result EQUAL 0 OR NOT output STREQUAL "@@ compiler built ${size}\n")
    message(FATAL_ERROR "${COMPILER} did not build compiler/ (exit ${result}):\n${output}${errors}")
endif()
file(RENAME "${work}/compiler.wasm" "${OUTPUT}")
file(REMOVE_RECURSE "${work}")
