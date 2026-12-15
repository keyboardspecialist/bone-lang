set(BONE_FUZZ_TARGETS
    bone_parser_fuzzer
    bone_package_fuzzer
)

add_executable(bone_parser_fuzzer parser_fuzzer.c)
add_executable(bone_package_fuzzer package_fuzzer.c)

foreach(target IN LISTS BONE_FUZZ_TARGETS)
    target_link_libraries(${target} PRIVATE bone_compiler)
    target_compile_options(${target} PRIVATE
        -std=c17
        -Wall
        -Wextra
        -Wpedantic
        -fsanitize=fuzzer,address,undefined
        -fno-omit-frame-pointer
    )
    target_link_options(${target} PRIVATE -fsanitize=fuzzer,address,undefined)
endforeach()
