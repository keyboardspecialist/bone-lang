# `bone inspect` is an unversioned debugging aid: this only checks that it
# prints one well-formed JSON object with the expected lists, that a name, a
# type and an effect row of the program are among them, and that it reports
# diagnostics for a program that does not check.
execute_process(
    COMMAND "${BONE_EXECUTABLE}" inspect "${SOURCE_FILE}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
)
if(NOT result EQUAL 0 OR NOT error STREQUAL "")
    message(FATAL_ERROR "inspect failed: ${result}\n${output}${error}")
endif()
foreach(list IN ITEMS files declarations locals references expressions)
    string(JSON length ERROR_VARIABLE json_error LENGTH "${output}" "${list}")
    if(json_error OR length EQUAL 0)
        message(FATAL_ERROR "inspect output lacks ${list}: ${json_error}\n${output}")
    endif()
endforeach()
foreach(expected IN ITEMS
    "\"kind\":\"function\",\"name\":\"timestamp\",\"public\":false,\"effects\":{\"inferred\":false,\"row\":[\"clock.read<clock>\"]}"
    "\"kind\":\"binding\",\"name\":\"restricted\",\"mode\":\"owned\",\"mutable\":false,\"type\":\"TimestampClock\""
    "\"role\":\"expression\",\"to\":{\"declaration\":\"invoke\""
    "\"type\":\"Either<Text, GreetError>\"")
    string(FIND "${output}" "${expected}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "inspect did not print ${expected}\n${output}")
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
