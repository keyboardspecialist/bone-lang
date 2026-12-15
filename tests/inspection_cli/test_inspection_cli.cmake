# `bone inspect` is an unversioned debugging aid: this only checks that it
# runs, prints one well-formed JSON object with the expected sections, and
# reports diagnostics for a program that does not check.
execute_process(
    COMMAND "${BONE_EXECUTABLE}" inspect "${SOURCE_FILE}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
)
if(NOT result EQUAL 0 OR NOT error STREQUAL "")
    message(FATAL_ERROR "inspect failed: ${result}\n${output}${error}")
endif()
string(JSON type ERROR_VARIABLE json_error TYPE "${output}")
if(json_error OR NOT type STREQUAL "OBJECT")
    message(FATAL_ERROR "inspect did not print one JSON object: ${json_error}\n${output}")
endif()
foreach(section IN ITEMS syntax hir types effects contracts diagnostics)
    string(JSON type ERROR_VARIABLE json_error TYPE "${output}" artifacts "${section}")
    if(json_error OR NOT type STREQUAL "OBJECT")
        message(FATAL_ERROR "inspect output lacks the ${section} section: ${json_error}")
    endif()
endforeach()

execute_process(
    COMMAND "${BONE_EXECUTABLE}" inspect "${INVALID_FILE}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
)
if(NOT result EQUAL 1 OR NOT output MATCHES "\"schema\":\"bone.diagnostic/1\",\"code\":\"BONE-")
    message(FATAL_ERROR "inspect did not report diagnostics: ${result}\n${output}${error}")
endif()
