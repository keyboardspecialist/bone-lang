#ifndef BONE_OWNERSHIP_H
#define BONE_OWNERSHIP_H

#include "bone/ir.h"

/* Compiler-internal ownership metadata over a completed typed BoneIr. */
bool bone_ir_analyze_ownership(BoneIr *ir, BoneDiagnostics *diagnostics);

#endif
