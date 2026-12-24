#ifndef TAC_H
#define TAC_H

#include "AST.h"
#include "typechecking.h"
#include "copy_prop.h"

#include <stdint.h>

// Own the TAC top-level list and file-scope static values.
struct TACProg {
  struct TopLevel* head;    // Function top-levels in source order.
  struct TopLevel* tail;    // Tail of the function list for append operations.
  struct TopLevel* statics; // Static variable entries collected from symbols.
};

// Classify function, global, and static TAC top-level items.
enum TopLevelType {
  FUNC,
  STATIC_VAR,
  STATIC_CONST,
};

// Own a TAC instruction list with O(1) append via an explicit tail pointer.
// Empty lists have head == last == NULL. Non-empty lists have last as the
// final node of the head-linked chain (last->next == NULL).
struct TACInstrList {
  struct TACInstr* head;
  struct TACInstr* last;
};

// Store function name, linkage, parameters, and TAC body.
struct TACFunc {
  struct Slice* name;
  bool global;
  struct TACInstrList body;
  struct Slice** params;
  size_t num_params;
};

// Store a file-scope static variable and its initializer.
struct TACStaticVar {
  struct Slice* name;
  bool global;
  struct Type* var_type;
  struct InitList* init_values;
};

// Store a file-scope static constant and its initializer.
struct TACStaticConst {
  struct Slice* name;
  bool global;
  struct Type* var_type;
  struct InitList* init_values;
};

// Select the concrete TAC top-level payload identified by TopLevelType.
union TopLevelVariant {
  struct TACFunc tac_func;
  struct TACStaticVar tac_static_var;
  struct TACStaticConst tac_static_const;
};

// Link one TAC top-level item with its kind and list pointer.
struct TopLevel {
  enum TopLevelType type;
  union TopLevelVariant top;
  struct TopLevel* next;
};

// Distinguish constant and variable TAC operands.
enum ValType {
  CONSTANT,
  VARIABLE
};

// Select constant or variable-name payload for a TAC value.
union ValVariant {
  uint64_t const_value; // stores raw constant bits for 32/64-bit integers
  struct Slice* var_name;
};

// Store TAC value kind, payload, and static type.
struct Val {
  enum ValType val_type;
  union ValVariant val;
  struct Type* type;
};

// Classify the TAC instruction variants.
enum TACInstrType {
  TACRETURN,
  TACUNARY,
  TACBINARY,
  TACCOND_JUMP,
  TACJUMP,
  TACLABEL,
  TACCOPY,
  // Volatile accesses are side effects. They reuse the copy, load, store, and
  // offset-copy payloads, and optimization passes must not delete or forward them.
  TACVOLATILE_READ,
  TACVOLATILE_WRITE,
  TACVOLATILE_LOAD,
  TACVOLATILE_STORE,
  TACVOLATILE_COPY_TO_OFFSET,
  TACVOLATILE_COPY_FROM_OFFSET,
  TACCALL,
  TACCALL_INDIRECT,
  TACTAIL_CALL,
  TACTAIL_CALL_INDIRECT,
  TACGET_ADDRESS,
  TACLOAD,
  TACSTORE,
  TACCOPY_TO_OFFSET,
  TACCOPY_FROM_OFFSET,
  TACBOUNDARY,
  TACTRUNC,
  TACEXTEND,
  // A compiler builtin that does more than compute a value (builtins.h). It
  // stands for the call it replaced: see "Builtins as barriers" at
  // struct TACBuiltin for what a pass must and may do with one.
  TACBUILTIN,
};

// Enumerate conditions used by TAC conditional jumps.
enum TACCondition {
  CondE,
  CondNE,
  CondG,
  CondGE,
  CondL,
  CondLE,
  CondA,
  CondAE,
  CondB,
  CondBE
};

// Return the condition that holds exactly when condition does not.
enum TACCondition invert_tac_condition(enum TACCondition condition);

// Return the condition that holds for (b, a) exactly when condition holds for
// (a, b): the same comparison with its operands exchanged.
enum TACCondition mirror_tac_condition(enum TACCondition condition);

// Store the optional return operand.
struct TACReturn {
  struct Val* src;
};

// Store unary operation, destination, and source operands.
struct TACUnary {
  enum UnOp op;
  struct Val* dst;
  struct Val* src;
};

// Enumerate arithmetic and bitwise TAC ALU operations.
enum ALUOp {
  ALU_ADD,
  ALU_SUB,
  ALU_SMUL,
  ALU_SDIV,
  ALU_SMOD,
  ALU_UMUL,
  ALU_UDIV,
  ALU_UMOD,
  ALU_AND,
  ALU_OR,
  ALU_XOR,
  ALU_LSL,
  ALU_LSR,
  ALU_ASL,
  ALU_ASR,
  ALU_MOV, // ignore first arg, copy second arg to dst
  // Comparisons as values: dst = (src1 <cond> src2) ? 1 : 0. There is one op
  // per TACCondition, in the same order (see alu_set_op), so the signedness
  // of the comparison is part of the op, as it is for a conditional jump.
  ALU_SET_E,
  ALU_SET_NE,
  ALU_SET_G,
  ALU_SET_GE,
  ALU_SET_L,
  ALU_SET_LE,
  ALU_SET_A,
  ALU_SET_AE,
  ALU_SET_B,
  ALU_SET_BE,
  // Reached only through compiler builtins (builtins.h). The multiplies
  // return the high 32 bits of the signed or unsigned 64-bit product; the
  // bit counts ignore their first arg, like ALU_MOV.
  ALU_MULH,
  ALU_MULHU,
  ALU_CLZ,
  ALU_CTZ,
  ALU_POPCOUNT,
};

// Return whether op is one of the ALU_SET_* comparison ops.
bool alu_op_is_set(enum ALUOp op);

// The comparison op that yields 1 exactly when a conditional jump on cond
// would be taken.
enum ALUOp alu_set_op(enum TACCondition cond);

// The condition an ALU_SET_* op tests. op must satisfy alu_op_is_set.
enum TACCondition alu_set_condition(enum ALUOp op);

// Store ALU operation and its destination/source operands.
struct TACBinary {
  enum ALUOp alu_op;
  struct Val* dst;
  struct Val* src1;
  struct Val* src2;
};

// Store a branch condition and target label.
struct TACCondJump {
  struct Val* src1;
  struct Val* src2;
  enum TACCondition condition;
  struct Slice* label;
};

// Store the unconditional jump target label.
struct TACJump {
  struct Slice* label;
};

// Store the label defined by this TAC instruction.
struct TACLabel {
  struct Slice* label;
};

// Store source and destination operands for a copy.
struct TACCopy {
  struct Val* dst;
  struct Val* src;
};

// Store direct call target, result destination, and arguments.
struct TACCall {
  struct Slice* func_name;
  struct Val* dst;
  struct Val* args;
  size_t num_args;
};

// Store indirect call target, result destination, and arguments.
struct TACCallIndirect {
  struct Val* func;
  struct Val* dst;
  struct Val* args;
  size_t num_args;
};

// Store tail call target, result destination, and arguments.
struct TACTailCall {
  struct Slice* func_name;
  struct Val* dst;
  struct Val* args;
  size_t num_args;
};

// Store indirect tail call target, result destination, and arguments.
struct TACTailCallIndirect {
  struct Val* func;
  struct Val* dst;
  struct Val* args;
  size_t num_args;
};

// Store source object and destination pointer for address calculation.
struct TACGetAddress {
  struct Val* dst;
  struct Val* src;
};

// Load dst from the address src_ptr + offset, where offset is a constant byte
// displacement (e.g. a member offset folded in by p->field or p[k]).
struct TACLoad {
  struct Val* dst;
  struct Val* src_ptr;
  int offset;
};

// Store src to the address dst_ptr + offset, where offset is a constant byte
// displacement as in TACLoad. dst_type is the type of the object stored to and
// gives the width of the store. src can be narrower: an unsigned char or short
// used where a wider type is expected is not converted, only read wider.
struct TACStore {
  struct Val* dst_ptr;
  struct Val* src;
  int offset;
  struct Type* dst_type;
};

// Describe an aggregate copy into a destination byte offset.
struct TACCopyToOffset {
  struct Slice* dst;
  struct Val* src;
  int offset;
  struct Type* dst_type;
};

// Describe an aggregate copy from a source byte offset.
struct TACCopyFromOffset {
  struct Val* dst;
  struct Slice* src;
  int offset;
};

// Store the source location associated with a debug boundary.
struct TACBoundary {
  const char* loc; // start of the statement for debug line markers
};

// Describe narrowing conversion from src to target_size.
struct TACTrunc {
  struct Val* dst;
  struct Val* src;
  size_t target_size; // in bytes
};

// Describe widening conversion from src_size to destination type.
struct TACExtend {
  struct Val* dst;
  struct Val* src;
  size_t src_size; // in bytes
};

// What a TACBUILTIN does.
enum TACBuiltinOp {
  // Atomic accesses to the 32-bit word at addr + offset (docs/ISA.md,
  // "Atomics" for the first two, "Memory" for the word load and store).
  TAC_ATOMIC_EXCHANGE,  // dst = word; word = value          swpa
  TAC_ATOMIC_FETCH_ADD, // dst = word; word = word + value   fada
  TAC_ATOMIC_LOAD,      // dst = word                        lwa
  TAC_ATOMIC_STORE,     // word = value                      swa
  // Privileged instructions (docs/ISA.md, "Privileged Instructions"). The
  // type checker admits their builtins only with -kernel.
  TAC_CR_READ,        // dst = control register `number`       crmv rA, crN
  TAC_CR_WRITE,       // control register `number` = value     crmv crN, rB
  TAC_R31_READ,       // dst = r31, not the kernel's alias     crmv rA, r31
  TAC_R31_WRITE,      // r31, not the kernel's alias, = value  crmv r31, rB
  TAC_TLB_READ,       // dst = TLB entry for addr, 0 if none   tlbr rA, rB
  TAC_TLB_WRITE,      // TLB entry for addr = value            tlbw rA, rB
  TAC_TLB_INVALIDATE, // drop the TLB entry for addr           tlbi rB
  TAC_TLB_CLEAR,      // drop every TLB entry                  tlbc
  TAC_IPI,            // interrupt core `number`               ipi n
  TAC_MODE_SLEEP,     // sleep until an interrupt              mode sleep
  TAC_MODE_HALT,      // halt until reset                      mode halt
};

// A compiler builtin that does more than compute a value from its operands
// (those that only compute are Binary instructions).
//
// Builtins as barriers. Such a builtin replaces a call to an assembly
// routine, and code is written around it as it is around a call:
// `spin_lock_acquire(lock); x = shared;` needs the lock taken before shared is
// read, and another core reads and writes memory in the meantime. So to every
// pass a TACBUILTIN is the call it replaced, except that it leaves the
// caller-saved registers alone:
//
// - It may read and write everything a called function could: every static
//   object and every variable whose address is taken (the "aliased"
//   variables). What a pass knows about such an object before the builtin
//   does not hold after it, and a store to one before the builtin must have
//   been made by the time the builtin runs, even when nothing in this
//   function reads it again.
// - It runs exactly once each time control reaches it, where it stands. A
//   pass never removes it, merges it with another one, or moves it past
//   another instruction. A pass may copy it together with the code around it
//   when every path still runs one copy for each time the original ran
//   (inlining a function, copying a loop test to the bottom of the loop).
// - Its operands are ordinary uses and dst is an ordinary definition.
//
// Variables that only their own assignments change, the locals and
// temporaries whose address is never taken, keep everything known about them
// across a builtin. That is the gain over the call.
//
// One exception to "never removes it": a builtin that only reads a control
// register, r31 or a TLB entry (tac_builtin_is_pure_read) changes nothing, so
// a pass may remove one whose result nothing uses. It is a barrier like the
// others while it is there, and two of them are never merged: what they read
// can change between them without this function doing anything. Two reads
// of the core ID differ when the thread has moved to another core.
struct TACBuiltin {
  enum TACBuiltinOp op;
  // The value read: what the word, control register, r31 or TLB entry held.
  // NULL for an operation that reads nothing, and for an exchange or
  // fetch-add whose result the program does not use.
  struct Val* dst;
  // Atomics: the address of the word, before offset is added. TLB
  // operations: the virtual address. NULL for the others.
  struct Val* addr;
  // The value written or added, for TAC_TLB_WRITE the entry. NULL for an
  // operation that writes nothing.
  struct Val* value;
  // Atomics: constant byte displacement added to addr, as in TACLoad.
  int offset;
  // TAC_CR_READ and TAC_CR_WRITE: the control register. TAC_IPI: the core.
  // The instruction encodes both, so they are constants and not values.
  int number;
};

// Select the concrete TAC instruction payload identified by TacInstrType.
union TACInstrVariant {
  struct TACReturn tac_return;
  struct TACUnary tac_unary;
  struct TACBinary tac_binary;
  struct TACCondJump tac_cond_jump;
  struct TACJump tac_jump;
  struct TACLabel tac_label;
  struct TACCopy tac_copy;
  struct TACCall tac_call;
  struct TACCallIndirect tac_call_indirect;
  struct TACTailCall tac_tail_call;
  struct TACTailCallIndirect tac_tail_call_indirect;
  struct TACGetAddress tac_get_address;
  struct TACLoad tac_load;
  struct TACStore tac_store;
  struct TACCopyToOffset tac_copy_to_offset;
  struct TACCopyFromOffset tac_copy_from_offset;
  struct TACBoundary tac_boundary; // used for statement/declaration debug line markers
  struct TACTrunc tac_trunc;
  struct TACExtend tac_extend;
  struct TACBuiltin tac_builtin;
};

// Link one TAC instruction with the next instruction in its list.
// Optimizer analyses keep their per-instruction facts in pass-local arrays,
// so an instruction carries no analysis annotations.
struct TACInstr {
  enum TACInstrType type;
  union TACInstrVariant instr;
  struct TACInstr* next;
};

// Classify whether an expression result is a value or aggregate location.
enum ExprResultType {
  PLAIN_OPERAND,
  DEREFERENCED_POINTER,
  SUB_OBJECT,
};

// Describe where an expression's value lives. PLAIN_OPERAND: in val.
// DEREFERENCED_POINTER: in memory at val (a pointer) + offset bytes.
// SUB_OBJECT: at offset bytes into the named variable base.
struct ExprResult {
  enum ExprResultType type;
  struct Val* val;    // for PLAIN_OPERAND and DEREFERENCED_POINTER
  struct Slice* base; // for SUB_OBJECT
  int offset;         // for SUB_OBJECT and DEREFERENCED_POINTER
};

// ----- Main TAC conversion functions -----

// Lower a full program into TAC, optionally emitting debug boundaries and tail calls.
// Returns a TAC program with top-level lists or NULL on failure.
struct TACProg* prog_to_TAC(struct Program* program, bool emit_debug_info, bool enable_tail_calls);

struct TopLevel* file_scope_dclr_to_TAC(struct Declaration* declaration);

struct TopLevel* symbol_to_TAC(struct SymbolEntry* symbol);

struct TopLevel* func_to_TAC(struct FunctionDclr* declaration);

struct TACInstrList block_to_TAC(struct Slice* func_name, struct Block* block);

struct TACInstrList local_dclr_to_TAC(struct Slice* func_name, struct Declaration* dclr);

struct TACInstrList var_dclr_to_TAC(struct Slice* func_name, struct Declaration* dclr);

struct TACInstrList stmt_to_TAC(struct Slice* func_name, struct Statement* stmt);

struct TACInstrList expr_to_TAC_convert(struct Slice* func_name, struct Expr* expr, struct Val* out_val);

struct TACInstrList expr_to_TAC(struct Slice* func_name, struct Expr* expr, struct ExprResult* result);

struct TACInstrList if_to_TAC(struct Slice* func_name, struct Expr* condition, struct Statement* if_stmt);

struct TACInstrList if_else_to_TAC(struct Slice* func_name, struct Expr* condition, struct Statement* if_stmt, struct Statement* else_stmt);

struct TACInstrList cases_to_TAC(struct Slice* func_name, struct Slice* label, struct CaseList* cases, struct Val* rslt);

struct TACInstrList relational_to_TAC(struct Slice* func_name,
                                          struct Expr* expr,
                                          enum BinOp op,
                                          struct Expr* left,
                                          struct Expr* right,
                                          struct ExprResult* result);

struct TACInstrList args_to_TAC(struct Slice* func_name,
                                    struct ArgList* args,
                                    struct Val** out_args,
                                    size_t* out_count);

struct TACInstrList for_init_to_TAC(struct Slice* func_name, struct ForInit* init_);

struct TACInstrList while_to_TAC(struct Slice* func_name,
                                     struct Expr* condition,
                                     struct Statement* body,
                                     struct Slice* label);

struct TACInstrList do_while_to_TAC(struct Slice* func_name,
                                        struct Statement* body,
                                        struct Expr* condition,
                                        struct Slice* label);

struct TACInstrList for_to_TAC(struct Slice* func_name,
                                   struct ForInit* init_,
                                   struct Expr* condition,
                                   struct Expr* end,
                                   struct Statement* body,
                                   struct Slice* label,
                                   struct IdentMap* idents);

// Lower a truth value into a branch; invert selects the false case.
struct TACInstrList cond_to_TAC(struct Slice* func_name, struct Expr* condition,
    struct Slice* target, bool invert);

// Lower a function call into TAC. If is_tail_call is true, generate a tail call.
struct TACInstrList call_to_TAC(struct Slice* func_name, struct Expr* expr, struct ExprResult* result, bool is_tail_call);

// ----- Utility functions -----

// Build a one-element list, or an empty list if instr is NULL.
struct TACInstrList tac_instr_list(struct TACInstr* instr);

// Allocate a shallow copy of instr with a detached next link.
// Operand and other payload pointers remain shared with instr.
struct TACInstr* copy_instr(const struct TACInstr* instr);

// Allocate a shallow copy of every instruction in instrs.
// The returned list has independent links but shares instruction payload pointers.
struct TACInstrList copy_instr_list(struct TACInstrList instrs);

// Append src onto dst. Empty src is a no-op; empty dst becomes src.
void concat_TAC_instrs(struct TACInstrList* dst, struct TACInstrList src);

struct Val* make_temp(struct Slice* func_name, struct Type* type);

// Return true if name refers to a variable with static storage duration.
// Temps, function symbols, static constants, and missing symbol-table
// entries are not static variables.
bool is_static_var(struct Slice* name);

// returns true for signed long, int, char
// returns false for unsigned long, int, char, and pointer types
bool tac_signedness(struct Type* type);

void print_static_init(const struct InitList* init);

bool compare_bodies(struct TACInstr* body1, struct TACInstr* body2);

// Copy src into a new list in reverse order.
// Operand pointers are shared with src. Analysis annotations start empty.
struct TACInstrList reverse_instr_list(struct TACInstrList src);

// Print one TAC instruction to stdout with the requested indentation.
void print_tac_instr(const struct TACInstr* instr, unsigned tabs);

// Print a linked list of TAC instructions.
void print_tac_instrs(const struct TACInstr* instrs, unsigned tabs);

void print_tac_prog(struct TACProg* prog);

// Build a unique TAC label under the current function name.
// Returns a new Slice for the label name.
// Uses a monotonically increasing counter.
struct Slice* tac_make_label(struct Slice* func_name, const char* suffix);

// Copy the value from src to dst.
// Both dst and src must be valid pointers to struct Val.
void tac_copy_val(struct Val* dst, const struct Val* src);

// Allocate a shallow copy of src in the active arena, or return NULL for NULL.
// The returned value shares its type and variable-name pointers with src.
struct Val* copy_val(const struct Val* src);

// Allocate a variable TAC value referencing an existing name.
struct Val* tac_make_var(struct Slice* name, struct Type* type);

struct TACInstr* tac_instr_create(enum TACInstrType type);

// How an instruction accesses one of its operands.
enum TACOperandRole {
  TAC_DEF,         // the whole value is overwritten
  TAC_USE,         // the value is read
  TAC_PARTIAL_DEF, // part of a named aggregate is written (CopyToOffset base);
                   // the rest of the object keeps its value
  TAC_ADDRESS,     // only the address is taken (GetAddress source)
};

// How an operand is stored in the instruction.
enum TACOperandKind {
  TAC_OPERAND_VAL,  // a `struct Val*` field (the Val may be NULL, e.g. a void call's dst)
  TAC_OPERAND_ARGS, // a call's argument array of `num_args` inline Vals
  TAC_OPERAND_NAME, // a variable named directly (offset copies name their aggregate)
};

// One operand of a TAC instruction. The pointers address fields inside the
// instruction, so passes can read operands or replace them in place.
struct TACOperand {
  enum TACOperandKind kind;
  enum TACOperandRole role;
  struct Val** val;     // TAC_OPERAND_VAL
  struct Val** args;    // TAC_OPERAND_ARGS: field holding the array
  size_t num_args;      // TAC_OPERAND_ARGS
  struct Slice** name;  // TAC_OPERAND_NAME
};

// Largest operand count of any TAC instruction (Binary; CallIndirect).
#define TAC_MAX_OPERANDS 3

// Every operand of one TAC instruction.
struct TACOperands {
  struct TACOperand op[TAC_MAX_OPERANDS];
  size_t count;
};

// The single description of each TAC instruction's operands. Optimizer passes
// derive variable collection, liveness, copy propagation, and renaming from it
// instead of keeping their own per-opcode lists. Labels are not operands.
// A tail call's dst is never set and is not reported.
struct TACOperands tac_instr_operands(struct TACInstr* instr);

// The name of a builtin operation in the TAC and ASM listings.
const char* tac_builtin_op_name(enum TACBuiltinOp op);

// Whether op produces a value, the dst of struct TACBuiltin.
bool tac_builtin_has_result(enum TACBuiltinOp op);

// Whether op only reads machine state that it does not change. These are the
// builtins a pass may remove when their result is unused (struct TACBuiltin,
// "Builtins as barriers").
bool tac_builtin_is_pure_read(enum TACBuiltinOp op);

struct Val* tac_make_const(uint64_t value, struct Type* type);


// ----- TAC interpreter -----

// Execute a TAC program and return the integer result of main().
int tac_interpret_prog(const struct TACProg* prog);

#endif // TAC_H
