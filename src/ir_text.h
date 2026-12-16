#ifndef BONE_IR_TEXT_H
#define BONE_IR_TEXT_H

#include "bone/hir.h"
#include "bone/ir.h"

#include <stdbool.h>
#include <stdio.h>

/*
 * Writes the IR as text (see ir_text.c), the form compiler/ prints its own
 * IR in, so that the two can be compared. With with_prelude false, the
 * records of what the prelude declares are left out.
 */
bool bone_ir_text_render(FILE *out, const BoneIr *ir, const BoneSyntaxTree *syntax,
    const BoneHirModule *hir, bool with_prelude);

#endif
