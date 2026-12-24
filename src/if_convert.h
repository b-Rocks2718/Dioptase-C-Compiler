#ifndef IF_CONVERT_H
#define IF_CONVERT_H

#include "asm_gen.h"

// Rewrite short branch shapes in every function of prog:
//
// - A conditional jump over an unconditional jump becomes one conditional
//   jump with the opposite condition.
// - A conditional jump over a single register-to-register copy
//   (`if (a < b) x = y;`) becomes a Cmov.
// - Two copies into the same variable on either side of a branch
//   (`x = a < b ? y : z;`) become a copy and a Cmov.
//
// A Cmov is only formed when it needs no instruction the branch did not: its
// source must already be a register value or zero. It never writes a variable
// that lives in memory (a static, an address-taken or volatile local), so it
// cannot add a store the source program did not ask for.
//
// Only a copy is ever made unconditional. A builtin under the condition is
// not a copy and keeps its branch: it writes memory or machine state, and it
// runs only when control reaches it (TAC.h, "Builtins as barriers").
//
// Must run after instruction selection and before register allocation: it
// matches Cmp/CondJump/Mov sequences of pseudos, and Cmov operands are
// allocated like any others.
void convert_ifs_to_cmov(struct AsmProg* prog);

#endif // IF_CONVERT_H
