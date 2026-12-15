# Checks that `bone check` refuses to load a package, with a message that
# matches EXPECTED_MESSAGE (a regular expression), in both output formats.
execute_process(
    COMMAND "${BONE_EXECUTABLE}" check "${BONE_SOURCE}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
)
if(NOT result EQUAL 1)
    message(FATAL_ERROR "expected exit status 1, got ${result}: ${output}${error}")
endif()
if(NOT error MATCHES "^bone: ${EXPECTED_MESSAGE}")
    message(FATAL_ERROR "expected a load error matching '${EXPECTED_MESSAGE}', got: ${error}")
endif()

execute_process(
    COMMAND "${BONE_EXECUTABLE}" check --diagnostic-format=json "${BONE_SOURCE}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
)
if(NOT result EQUAL 1 OR NOT output MATCHES "\"schema\":\"bone.cli-error/1\",\"kind\":\"load\"")
    message(FATAL_ERROR "expected a bone.cli-error load object, got ${result}: ${output}${error}")
endif()
