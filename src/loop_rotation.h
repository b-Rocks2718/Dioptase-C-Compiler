#ifndef LOOP_ROTATION_H
#define LOOP_ROTATION_H

#include "TAC.h"

// Loop rotation. A `while` or `for` loop is lowered with its test at the top
// and a jump back to the test at the bottom, so every trip runs that jump and
// then the test's own branch. Where the test is short, replace the jump back
// with a copy of the test that branches straight to the loop body:
//
//     Label top                     Label top
//       <test>                        <test>
//       CondJump c, exit              CondJump c, exit
//       <body>                      Label body
//       Jump top             =>       <body>
//     Label exit                      <test>
//                                     CondJump !c, body
//                                   Label exit
//
// The copy does exactly what the jump led to: run the test, then go on either
// at the instruction after the test or at `exit`, which follows the copy
// directly. Nothing else is assumed about the loop, so jumps to `top` from
// elsewhere (a `continue`) keep working. Only a straight-line test of a few
// instructions is copied; any other loop is left as it is.
//
// body is rewritten in place; func_name names the new labels. The new
// instructions and label names are allocated from the current arena, and the
// copies share their operands with the instructions they were copied from.
void rotate_loops(struct TACInstr* body, struct Slice* func_name);

#endif // LOOP_ROTATION_H
