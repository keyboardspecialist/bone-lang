#ifndef SOL_PRELUDE_H
#define SOL_PRELUDE_H

#include <stddef.h>

/*
 * The standard prelude: Sol source that ships inside the compiler and is
 * compiled with every package. It is the text of src/prelude.sol, embedded at
 * build time. Its public declarations are visible in every module without
 * `use`; a module's own declarations and imports take precedence over them.
 */
#define SOL_PRELUDE_PATH "<prelude>"

extern const char sol_prelude_source[];
extern const size_t sol_prelude_source_length;

#endif
