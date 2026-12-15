# Writes OUTPUT, a C source defining `const char SYMBOL[]` with the bytes of
# INPUT followed by a NUL, and `const size_t SYMBOL_length`.
#   cmake -DINPUT=<file> -DOUTPUT=<file.c> -DSYMBOL=<identifier> -P BoneEmbedText.cmake
if(NOT INPUT OR NOT OUTPUT OR NOT SYMBOL)
    message(FATAL_ERROR "BoneEmbedText.cmake requires INPUT, OUTPUT and SYMBOL")
endif()
file(READ "${INPUT}" content HEX)
string(LENGTH "${content}" hex_length)
math(EXPR byte_count "${hex_length} / 2")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${content}")
string(REGEX REPLACE "((0x[0-9a-f][0-9a-f],)(0x[0-9a-f][0-9a-f],)?(0x[0-9a-f][0-9a-f],)?(0x[0-9a-f][0-9a-f],)?(0x[0-9a-f][0-9a-f],)?(0x[0-9a-f][0-9a-f],)?(0x[0-9a-f][0-9a-f],)?(0x[0-9a-f][0-9a-f],)?(0x[0-9a-f][0-9a-f],)?(0x[0-9a-f][0-9a-f],)?(0x[0-9a-f][0-9a-f],)?(0x[0-9a-f][0-9a-f],)?)"
    "    \\1\n" bytes "${bytes}")
file(WRITE "${OUTPUT}"
"/* Generated from ${INPUT} by cmake/BoneEmbedText.cmake; do not edit. */
#include <stddef.h>

extern const char ${SYMBOL}[];
extern const size_t ${SYMBOL}_length;

const char ${SYMBOL}[] = {
${bytes}    0x00
};
const size_t ${SYMBOL}_length = ${byte_count};
")
