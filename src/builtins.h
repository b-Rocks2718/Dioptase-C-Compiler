#ifndef BUILTINS_H
#define BUILTINS_H

#include "TAC.h"
#include "slice.h"

#include <stdbool.h>
#include <stddef.h>

// Compiler builtins: functions the compiler knows without a declaration and
// lowers to an instruction in place instead of a call. A builtin can only be
// called. A program that declares a function with one of these names gets its
// own function instead.
//
// Arithmetic no operator maps to (docs/ISA.md, "3 Register ALU Instructions"):
//
//   int      __builtin_mulh(int a, int b);            high 32 bits of the signed 64-bit product
//   unsigned __builtin_mulhu(unsigned a, unsigned b); high 32 bits of the unsigned 64-bit product
//   int      __builtin_clz(unsigned x);               leading zero bits; 32 when x is 0
//   int      __builtin_ctz(unsigned x);               trailing zero bits; 32 when x is 0
//   int      __builtin_popcount(unsigned x);          number of 1 bits
//
// The names and signatures of the last three match GCC's, except that a zero
// argument is defined here.
//
// Atomic accesses to one 32-bit word (docs/ISA.md, "Atomics"). T is int,
// unsigned int, an enum type or a pointer type, the types one word holds;
// __atomic_fetch_add takes the integer types only:
//
//   T    __atomic_exchange_n(T* p, T v);  *p = v, returns what *p held before     swpa
//   T    __atomic_fetch_add(T* p, T v);   *p += v, returns what *p held before    fada
//   T    __atomic_load_n(T* p);           returns *p                              lwa
//   void __atomic_store_n(T* p, T v);     *p = v                                  swa
//
// These are GCC's names without GCC's last argument, the memory order:
// docs/ISA.md has one kind of atomic access, and AGENTS.md makes the memory
// model sequentially consistent.
//
// Privileged instructions (docs/ISA.md, "Privileged Instructions"), which
// raise an exception in user mode and are accepted only with -kernel, and not
// with -interp, because the TAC interpreter cannot run them. cr and
// core are integer constant expressions, because the instruction encodes
// them; every other argument and result is an unsigned int:
//
//   unsigned __builtin_crmv_read(cr);          control register cr                  crmv rA, crN
//   unsigned __builtin_crmv_write(cr, value);  cr = value, returns what cr held     crmv crN, rB
//   unsigned __builtin_crmv_read_r31(void);    r31 itself, see below                crmv rA, r31
//   void     __builtin_crmv_write_r31(value);  r31 itself = value                   crmv r31, rB
//   unsigned __builtin_tlbr(vaddr);            the TLB entry for vaddr, 0 if none   tlbr rA, rB
//   void     __builtin_tlbw(entry, vaddr);     map vaddr to entry                   tlbw rA, rB
//   void     __builtin_tlbi(vaddr);            drop the TLB entry for vaddr         tlbi rB
//   void     __builtin_tlbc(void);             drop every TLB entry                 tlbc
//   void     __builtin_ipi(core);              interrupt core                       ipi n
//   void     __builtin_mode_sleep(void);       sleep until an interrupt             mode sleep
//   void     __builtin_mode_halt(void);        halt until reset                     mode halt
//
// __builtin_crmv_write is `crmv rA, crN` followed by `crmv crN, rB`, and the
// second alone where the call's value is not used. Its value argument is
// complete before the first of the two, as an argument is before a call.
//
// In kernel mode r31 is another name for cr8, the kernel stack pointer; crmv
// is the one instruction that reaches the register itself, which holds the
// stack pointer of the code that was interrupted.

// How a call to a builtin is checked and what it is lowered to.
enum BuiltinKind {
  // int or unsigned int arguments and result. One Binary instruction, which
  // the optimizer handles like any other arithmetic.
  BUILTIN_ALU,
  // A pointer to a word and, for all but the load, a value of the word's
  // type. One TACBUILTIN instruction, which the optimizer treats as the call
  // it replaces (TAC.h, "Builtins as barriers").
  BUILTIN_ATOMIC,
  // A privileged instruction: a constant register or core number where the
  // instruction encodes one, unsigned int otherwise. TACBUILTIN instructions
  // like the atomics.
  BUILTIN_PRIVILEGED,
};

// One row of the builtin table.
struct Builtin {
  const char* name;
  size_t num_args;
  enum BuiltinKind kind;
  // BUILTIN_ALU: the Binary op the call lowers to. Ops with one argument take
  // it as src2 and ignore src1, like ALU_MOV.
  enum ALUOp alu_op;
  // BUILTIN_ALU: arguments are converted to unsigned int when set, to int
  // otherwise.
  bool unsigned_args;
  // The call's type is unsigned int when set. Otherwise it is int for
  // BUILTIN_ALU and void for BUILTIN_PRIVILEGED.
  bool unsigned_result;
  // BUILTIN_ATOMIC and BUILTIN_PRIVILEGED: the operation of the TACBUILTIN
  // the call lowers to.
  enum TACBuiltinOp op;
};

// The builtin called name, or NULL if name is not one.
const struct Builtin* builtin_lookup(const struct Slice* name);

#endif // BUILTINS_H
