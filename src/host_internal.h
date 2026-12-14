#ifndef SOL_HOST_INTERNAL_H
#define SOL_HOST_INTERNAL_H

#include "sol/compilation.h"
#include "sol/interpreter.h"

#include "validated_ir_internal.h"

/* One entrypoint parameter: a capability root, or a data parameter and the
   value the program arguments bound it to. */
typedef struct {
    /* SOL_IR_NONE for a data parameter. */
    SolIrDefinitionId capability;
    bool bound;
    SolInterpreterValue input;
} SolHostRoot;

typedef struct {
    size_t parameter;
    SolIrCallableId callable;
    SolHostOperation callback;
    void *context;
} SolHostGrant;

struct SolHostRegistry {
    const SolValidatedIr *validated;
    SolHostRoot *roots;
    size_t root_count;
    SolHostGrant *grants;
    size_t grant_count;
    size_t grant_capacity;
    char error[512];
};

bool sol_host_operation_supported_internal(
    const SolIr *ir,
    SolIrCallableId callable
);

#endif
