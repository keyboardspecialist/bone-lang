#ifndef BONE_PRELUDE_H
#define BONE_PRELUDE_H

#include <stddef.h>

/*
 * The standard prelude: Bone source that ships inside the compiler and is
 * compiled with every package. It is the text of src/prelude.bone, embedded at
 * build time. Its public declarations are visible in every module without
 * `use`; a module's own declarations and imports take precedence over them.
 */
#define BONE_PRELUDE_PATH "<prelude>"

extern const char bone_prelude_source[];
extern const size_t bone_prelude_source_length;

#endif
