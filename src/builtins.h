#ifndef BUILTINS_H
#define BUILTINS_H

#include "TAC.h"
#include "slice.h"

#include <stdbool.h>
#include <stddef.h>

// Compiler builtins: functions the compiler knows without a declaration and
// lowers to a single instruction instead of a call. They give C access to
// instructions no operator maps to (docs/ISA.md, "3 Register ALU
// Instructions"):
//
//   int      __builtin_mulh(int a, int b);            high 32 bits of the signed 64-bit product
//   unsigned __builtin_mulhu(unsigned a, unsigned b); high 32 bits of the unsigned 64-bit product
//   int      __builtin_clz(unsigned x);               leading zero bits; 32 when x is 0
//   int      __builtin_ctz(unsigned x);               trailing zero bits; 32 when x is 0
//   int      __builtin_popcount(unsigned x);          number of 1 bits
//
// The names and signatures of the last three match GCC's, except that a zero
// argument is defined here. A builtin can only be called. A program that
// declares a function with one of these names gets its own function instead.
struct Builtin {
  const char* name;
  // The Binary op the call lowers to. Ops with one argument take it as src2
  // and ignore src1, like ALU_MOV.
  enum ALUOp op;
  size_t num_args;
  // Arguments are converted to unsigned int when set, to int otherwise.
  bool unsigned_args;
  // The call's type is unsigned int when set, int otherwise.
  bool unsigned_result;
};

// The builtin called name, or NULL if name is not one.
const struct Builtin* builtin_lookup(const struct Slice* name);

#endif // BUILTINS_H
