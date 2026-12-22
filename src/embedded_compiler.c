#include "embedded_compiler.h"

/*
 * Built with BONE_EMBEDDED_COMPILER_MODULE and BONE_EMBEDDED_COMPILER_SERIALIZED
 * defined as the paths of E and of its compilation, which the assembler
 * includes byte for byte; without them, as the `bone` that builds E, it
 * embeds nothing.
 */
#if defined(BONE_EMBEDDED_COMPILER_MODULE) && defined(BONE_EMBEDDED_COMPILER_SERIALIZED)

#if defined(__APPLE__)
#define BONE_SECTION ".section __TEXT,__const"
#define BONE_SYMBOL(name) "_" name
#else
#define BONE_SECTION ".section .rodata"
#define BONE_SYMBOL(name) name
#endif

#define BONE_INCLUDE(name, path) \
    BONE_SECTION "\n" \
    ".balign 16\n" \
    ".globl " BONE_SYMBOL(name) "\n" \
    BONE_SYMBOL(name) ":\n" \
    ".incbin \"" path "\"\n" \
    ".globl " BONE_SYMBOL(name "_end") "\n" \
    BONE_SYMBOL(name "_end") ":\n" \
    ".byte 0\n"

__asm__(
    BONE_INCLUDE("bone_embedded_module", BONE_EMBEDDED_COMPILER_MODULE)
    BONE_INCLUDE("bone_embedded_serialized", BONE_EMBEDDED_COMPILER_SERIALIZED)
    ".text\n");

extern const uint8_t bone_embedded_module[];
extern const uint8_t bone_embedded_module_end[];
extern const uint8_t bone_embedded_serialized[];
extern const uint8_t bone_embedded_serialized_end[];

bool bone_embedded_compiler(const uint8_t **module, size_t *module_length,
    const uint8_t **serialized, size_t *serialized_length) {
    *module = bone_embedded_module;
    *module_length = (size_t)(bone_embedded_module_end - bone_embedded_module);
    *serialized = bone_embedded_serialized;
    *serialized_length = (size_t)(bone_embedded_serialized_end - bone_embedded_serialized);
    return true;
}

#else

bool bone_embedded_compiler(const uint8_t **module, size_t *module_length,
    const uint8_t **serialized, size_t *serialized_length) {
    *module = NULL;
    *module_length = 0;
    *serialized = NULL;
    *serialized_length = 0;
    return false;
}

#endif
