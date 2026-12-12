#ifndef SOL_TYPECHECK_INTERNAL_H
#define SOL_TYPECHECK_INTERNAL_H

#include "sol/typecheck.h"

bool sol_type_check_internal(const SolSource *source, const SolSyntaxTree *syntax,
    const SolHirModule *hir, SolTypeTable *types, SolDiagnostics *diagnostics,
    bool allow_wasm_i64_entry);

#endif
