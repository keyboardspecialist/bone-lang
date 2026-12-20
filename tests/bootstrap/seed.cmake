# The seed reproduces itself (docs/design/bone-wasm-backend.md, section 7):
# when seed/source.sha256 is the digest of the current sources
# (scripts/source-digest.sh), A, which the seed builds from them, must equal
# the seed byte for byte. Otherwise the test is skipped.
foreach(input SOURCE_DIR STAGE_A)
    if(NOT DEFINED ${input})
        message(FATAL_ERROR "seed.cmake needs ${input}")
    endif()
endforeach()
execute_process(
    COMMAND bash "${SOURCE_DIR}/scripts/source-digest.sh"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE digest
    ERROR_VARIABLE errors
    OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "scripts/source-digest.sh failed (exit ${result}):\n${errors}")
endif()
file(READ "${SOURCE_DIR}/seed/source.sha256" recorded)
string(STRIP "${recorded}" recorded)
if(NOT digest STREQUAL recorded)
    message(STATUS "the seed was built from other sources (${recorded}, now ${digest})")
    return()
endif()
file(SHA256 "${SOURCE_DIR}/seed/compiler.wasm" seed)
file(SHA256 "${STAGE_A}" a)
if(NOT seed STREQUAL a)
    message(FATAL_ERROR "A differs from the seed, which was built from the same sources: "
        "the seed does not reproduce itself (A is ${STAGE_A})")
endif()
message(STATUS "A = seed")
