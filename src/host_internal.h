#ifndef BONE_HOST_INTERNAL_H
#define BONE_HOST_INTERNAL_H

#include "bone/compilation.h"
#include "bone/interpreter.h"

#include "validated_ir_internal.h"

/* One entrypoint parameter: a capability root, or a data parameter and the
   value the program arguments bound it to. */
typedef struct {
    /* BONE_IR_NONE for a data parameter. */
    BoneIrDefinitionId capability;
    bool bound;
    BoneInterpreterValue input;
} BoneHostRoot;

/* The parameter of a grant for capabilities that host operations mint. */
#define BONE_HOST_MINTED SIZE_MAX

typedef struct {
    /* The root's parameter, or BONE_HOST_MINTED. */
    size_t parameter;
    BoneIrCallableId callable;
    BoneHostOperation callback;
    void *context;
} BoneHostGrant;

struct BoneHostRegistry {
    const BoneValidatedIr *validated;
    BoneHostRoot *roots;
    size_t root_count;
    BoneHostGrant *grants;
    size_t grant_count;
    size_t grant_capacity;
    char error[512];
};

bool bone_host_operation_supported_internal(
    const BoneIr *ir,
    BoneIrCallableId callable
);
/* The capability a host operation mints, or BONE_IR_NONE when it returns data. */
BoneIrDefinitionId bone_host_operation_mints(const BoneIr *ir, BoneIrCallableId callable);

#endif
