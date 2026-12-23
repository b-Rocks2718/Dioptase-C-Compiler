#ifndef ASM_GEN_H
#define ASM_GEN_H

#include "slice_map.h"
#include "AST.h"
#include "analysis.h"
#include "typechecking.h"
#include "TAC.h"
#include "slice.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

extern struct AsmSymbolTable* asm_symbol_table;

// Classify scalar and aggregate ASM operand types.
enum AsmTypeType {
  BYTE = 1,
  DOUBLE,
  WORD,
  LONG_WORD,
  BYTE_ARRAY,
};

// Describe the size and alignment of an aggregate byte array.
struct ByteArray {
  size_t size;
  size_t alignment;
};

// Store an ASM type kind and optional aggregate byte metadata.
struct AsmType {
  enum AsmTypeType type;
  struct ByteArray byte_array;
};

// Store an ASM symbol's type, linkage, definition state, and value.
struct AsmSymbolEntry {
  struct Slice* key;
  struct AsmType* type; // for data
  bool is_static;  // for data
  bool is_defined; // for functions
  bool return_on_stack; // for functions
};

// Own the bucket array used for ASM symbol lookup.
// Iterate with slice_map_iter(&table->map); values are AsmSymbolEntry*.
struct AsmSymbolTable{
  struct SliceMap map;
};

// Own the linked list of top-level ASM declarations.
struct AsmProg {
  struct AsmTopLevel* head;
  struct AsmTopLevel* tail;
};

// Capture a stack-local debug entry for assembly emission.
struct DebugLocal {
  struct Slice* name;
  int offset;
  size_t size;
  struct DebugLocal* next;
};

// Classify ASM function and static-data top-level items.
enum AsmTopLevelType {
  ASM_FUNC,
  ASM_STATIC_VAR,
  ASM_STATIC_CONST,
  ASM_SECTION,
  ASM_ALIGN,
};

// Store an ASM function name, linkage, body, and debug locals.
struct AsmFunc {
  struct Slice* name;
  bool global;
  struct AsmInstr* body;
  struct DebugLocal* locals;
  size_t num_locals;
  // Frame bytes below BP reserved before any pseudo gets a slot: 4 when the
  // function returns through a caller buffer whose pointer is kept at BP-4,
  // plus a 4-byte slot per callee-saved register register allocation uses.
  size_t reserved_stack_bytes;
  // Total bytes below BP (stack slots plus reserved_stack_bytes). Set by
  // assign_stack_slots; codegen allocates them in the prologue.
  size_t frame_bytes;
  bool makes_calls;
  // Every Ret returns the value in R1..R(num_return_regs): 0 for void and
  // memory-returned results, else 1 or 2 (docs/abi.md).
  size_t num_return_regs;
  // Callee-saved registers (r20-r27, docs/abi.md) that register allocation
  // gave to pseudos, as a mask with bit r set for register r; Dioptase's 32
  // registers fit one 32-bit mask. The prologue must save each one, and every
  // epilogue (including a tail call's) restore it. Set by build_register_map.
  uint32_t callee_saved_regs;
  // The saved registers occupy 4-byte slots in ascending register order: the
  // k-th one (k = 0, 1, ...) is saved at BP - (callee_save_base + 4 * (k + 1)).
  // Set by register allocation, which reserves the slots in
  // reserved_stack_bytes so no pseudo is placed over them.
  size_t callee_save_base;
  // True if any final operand is addressed relative to BP (stack slots,
  // address-taken locals, incoming stack args, the return-buffer pointer).
  // Set by assign_stack_slots once pseudos are replaced.
  bool uses_bp;
};

// Store a file-scope static variable and its initializer.
struct AsmStaticVar {
  struct Slice* name;
  bool global;
  int alignment;
  struct InitList* init_values;
};

// Store a file-scope static constant and its initializer.
struct AsmStaticConst {
  struct Slice* name;
  bool global;
  int alignment;
  struct InitList* init_values;
};

// Store an assembler section directive name.
struct AsmSection {
  struct Slice* name;
};

// Store an assembler alignment directive.
struct AsmAlign {
  int alignment;
};

// Select the concrete ASM top-level payload identified by AsmTopLevelType.
union AsmTopLevelVariant {
  struct AsmFunc asm_func;
  struct AsmStaticVar asm_static_var;
  struct AsmStaticConst asm_static_const;
  struct AsmSection asm_section;
  struct AsmAlign asm_align;
};

// Link one ASM top-level item with its kind and list pointer.
struct AsmTopLevel {
  enum AsmTopLevelType type;
  union AsmTopLevelVariant top;
  struct AsmTopLevel* next;
};

// Classify the ASM intermediate instruction variants.
enum AsmInstrType {
  ASM_MOV,
  // Volatile reads and writes use the same operand shapes as moves, loads, and
  // stores. Codegen emits ordinary machine accesses; the distinct opcodes keep
  // later passes from treating them as ordinary copies.
  ASM_VOLATILE_READ,
  ASM_VOLATILE_WRITE,
  ASM_VOLATILE_LOAD,
  ASM_VOLATILE_STORE,
  ASM_UNARY,
  ASM_BINARY,
  ASM_CMP,
  ASM_PUSH,
  ASM_CALL,
  ASM_INDIRECT_CALL,
  ASM_TAIL_CALL,
  ASM_TAIL_CALL_INDIRECT,
  ASM_JUMP,
  ASM_COND_JUMP,
  ASM_LABEL,
  ASM_RET,
  ASM_GET_ADDRESS,
  ASM_LOAD,
  ASM_STORE,
  ASM_BOUNDARY,
  ASM_TRUNC,
  ASM_EXTEND,
  ASM_CMOV,
  ASM_BUILTIN,
};

// Store source and destination operands for a move.
struct AsmMov {
  struct Operand* dst;
  struct Operand* src;
};

// Store unary operation, destination, and source operands.
struct AsmUnary {
  enum UnOp op;
  struct Operand* dst;
  struct Operand* src;
};

// Store ALU operation and its destination/source operands.
struct AsmBinary {
  enum ALUOp alu_op;
  struct Operand* dst;
  struct Operand* src1;
  struct Operand* src2;
};

// Set the flags for src1 - src2, for the conditional jump that follows. A
// constant is cheapest as src1: the machine compares a register with an
// immediate only as `cmp rA, imm`, which computes imm - rA.
struct AsmCmp {
  struct Operand* src1;
  struct Operand* src2;
};

// Push src as one 4-byte stack slot. A char or short is pushed as a whole
// word too, never with a 1- or 2-byte push, so SP stays word-aligned and the
// slot holds the value read as an int.
struct AsmPush {
  struct Operand* src;
};

// Every call form records num_reg_args: the call reads R1..R(num_reg_args),
// which hold its register arguments (and, first, a return-buffer pointer when
// the callee returns in memory). Register allocation uses it to know which
// argument registers are live at the call.

// Direct tail call: tear down the current frame, then jump to label with the
// caller's return address still in place. Arguments are already in R1..R8.
struct AsmTailCall {
  struct Slice* label;
  size_t num_reg_args;
};

// Indirect tail call through src. src may be a BP-relative operand, so it must
// be read before the current frame is torn down.
struct AsmTailCallIndirect {
  struct Operand* src;
  size_t num_reg_args;
};

// Store a direct call target label.
struct AsmCall {
  struct Slice* label;
  size_t num_reg_args;
};

// Store an indirect call target operand.
struct AsmIndirectCall {
  struct Operand* src;
  size_t num_reg_args;
};

// Store an unconditional jump target label.
struct AsmJump {
  struct Slice* label;
};

// Store a branch condition and target label.
struct AsmCondJump {
  enum TACCondition cond;
  struct Slice* label;
};

// Store the label defined by this instruction.
struct AsmLabel {
  struct Slice* label;
};

// Store destination and source for an address calculation.
struct AsmGetAddress {
  struct Operand* dst;
  struct Operand* src;
};

// Load from src (a pointer) plus a constant byte offset into dst. Aggregate
// copies through a pointer emit one Load per chunk with that chunk's offset.
// `type` is the width of the load. It is recorded here rather than read from
// dst, because register allocation may give dst the name of a wider pseudo it
// was coalesced with (see "Narrow values" below).
struct AsmLoad {
  struct Operand* dst;
  struct Operand* src;
  int offset;
  struct AsmType* type;
};

// Store src to dst (a pointer) plus a constant byte offset, as for AsmLoad.
// `type` is the width of the store: that of the object stored to, which can be
// wider than src (an unsigned char stored into an int is read zero-extended
// and stored as a word).
struct AsmStore {
  struct Operand* dst;
  struct Operand* src;
  int offset;
  struct AsmType* type;
};

// Store the source location associated with a debug boundary.
struct AsmBoundary {
  const char* loc;
};

// Narrow values. A char or short pseudo (BYTE or DOUBLE) holds raw bits that
// every instruction reads zero-extended: TAC widens an unsigned char or short
// by simply using it where an int is expected, and sign extension is always an
// explicit Extend. A narrow stack slot gives that for free, since the store
// keeps only the slot's bytes and lb/ld clear the rest of the register. (The
// emulators and the Verilog zero-extend; docs/ISA.md does not say what lb and
// ld do to the upper bits.) A register does not, so wherever a narrow pseudo
// lives the same rule must hold:
//
//   the bits above the pseudo's width are zero.
//
// A Load, a Trunc to the pseudo's width, and a Mov from a slot or pseudo that
// is no wider keep the rule by themselves. Every other instruction that writes
// a narrow pseudo is followed by `Trunc p, p` (asm_narrow_fixup in asm_gen.c):
// arithmetic, a sign extension from char into short, a constant with higher
// bits set. A value arriving in an argument or return register is taken with
// a Trunc instead of a Mov, because docs/abi.md does not say what the bits
// above a char or short argument or result hold.
//
// Because the rule holds everywhere, a Mov from a narrow pseudo into a wider
// one is an ordinary register copy, and register allocation may coalesce the
// two. The set then goes by the wider pseudo's name (coalesce in regalloc.c):
// should it be left without a register, its slot is wide enough for every
// value in it, and each operand of the set is read and written at the slot's
// width. A Load is the one instruction whose width must not follow its
// destination then, which is why it carries its own.

// Keep the low `size` bytes (1 or 2) of src and clear the rest: tncb or tncd.
// When dst is a stack slot of exactly `size` bytes the narrow store does this
// by itself (see lower_trunc in codegen.c).
struct AsmTrunc {
  struct Operand* dst;
  struct Operand* src;
  size_t size;
};

// Describe widening conversion from src size to destination type.
struct AsmExtend {
  struct Operand* dst;
  struct Operand* src;
  size_t size;
};

// Compare and conditional move: if (cmp1 <cond> cmp2) dst = src; otherwise
// dst keeps its value, so dst is read as well as written. The compare is part
// of the instruction because the flags it sets must reach the cmov untouched,
// and a separate Cmp would let the loads of spilled operands come in between.
// Created by convert_ifs_to_cmov (if_convert.h), never by instruction
// selection. skip_label is a label that immediately follows this instruction
// (only line markers may sit between them); codegen branches to it when dst
// or src did not get a register and the move has to be an ordinary Mov.
struct AsmCmov {
  enum TACCondition cond;
  struct Operand* cmp1;
  struct Operand* cmp2;
  struct Operand* dst;
  struct Operand* src;
  struct Slice* skip_label;
};

// A builtin that becomes one machine instruction of its own, with the fields
// of struct TACBuiltin (TAC.h).
//
// An atomic exchange or fetch-add works on the word at addr plus a constant
// byte offset: dst receives what the word held, and the word receives value
// (TAC_ATOMIC_EXCHANGE) or its sum with value (TAC_ATOMIC_FETCH_ADD). The
// other two atomic builtins need no instruction type of their own: a load is
// a VolatileLoad and a store a VolatileStore of a word. Every privileged
// builtin is an AsmBuiltin.
//
// An operation that produces a value always has a dst. When the program does
// not use the result, dst is scratch register A, which register allocation
// does not hand out. addr and value are NULL where the operation has none.
//
// The barrier rule for builtins (TAC.h, struct TACBuiltin) asks nothing of the
// passes that work on this form, because none of them reasons about what
// memory holds. To register allocation this is at most one definition and
// two uses, and it clobbers nothing.
struct AsmBuiltin {
  enum TACBuiltinOp op;
  struct Operand* dst;
  struct Operand* addr;
  struct Operand* value;
  int offset;
  int number;
};

// Select the concrete ASM instruction payload identified by AsmInstrType.
union AsmInstrVariant {
  struct AsmMov asm_mov;
  // The volatile forms share the plain forms' operand layout; only their
  // opcode differs, so later passes cannot treat them as ordinary copies.
  struct AsmMov asm_volatile_read;
  struct AsmMov asm_volatile_write;
  struct AsmUnary asm_unary;
  struct AsmBinary asm_binary;
  struct AsmCmp asm_cmp;
  struct AsmPush asm_push;
  struct AsmCall asm_call;
  struct AsmIndirectCall asm_indirect_call;
  struct AsmTailCall asm_tail_call;
  struct AsmTailCallIndirect asm_tail_call_indirect;
  struct AsmJump asm_jump;
  struct AsmCondJump asm_cond_jump;
  struct AsmLabel asm_label;
  struct AsmGetAddress asm_get_address;
  struct AsmLoad asm_load;
  struct AsmLoad asm_volatile_load;
  struct AsmStore asm_store;
  struct AsmStore asm_volatile_store;
  struct AsmBoundary asm_boundary;
  struct AsmTrunc asm_trunc;
  struct AsmExtend asm_extend;
  struct AsmCmov asm_cmov;
  struct AsmBuiltin asm_builtin;
};

// Link one ASM instruction with the next instruction in its list.
struct AsmInstr {
  enum AsmInstrType type;
  union AsmInstrVariant instr;
  struct AsmInstr* next;
};

// Classify register, immediate, memory, and pseudo operands.
enum OperandType {
  OPERAND_LIT,
  OPERAND_REG,
  OPERAND_PSEUDO,
  OPERAND_PSEUDO_MEM,
  OPERAND_MEMORY,
  OPERAND_DATA
};

// Enumerate target architectural registers used by the compiler.
enum Reg {
  R0 = 0,
  R1,
  R2,
  R3,
  R4,
  R5,
  R6,
  R7,
  R8,
  R9,
  R10,
  R11,
  R12,
  R13,
  R14,
  R15,
  R16,
  R17,
  R18,
  R19,
  R20,
  R21,
  R22,
  R23,
  R24,
  R25,
  R26,
  R27,
  R28,
  R29,
  R30,
  R31
};

// Registers r0-r31 (docs/ISA.md); a uint32_t mask holds any set of them.
#define NUM_REGS 32

// A callee-saved register is saved in one full 32-bit word of the frame.
#define CALLEE_SAVE_SLOT_BYTES 4

static const enum Reg BP = R30; // base pointer register
static const enum Reg SP = R31; // stack pointer register
static const enum Reg RA = R29; // return address register

// Immediate integer operand.
struct OperandLit {
  int value;
};

// Direct architectural register operand.
struct OperandReg {
  enum Reg reg;
};

// Compiler pseudo-register identified by name.
struct OperandPseudo {
  struct Slice* name;
};

// Named object accessed at a byte offset (aggregates and stack slots).
struct OperandPseudoMem {
  struct Slice* name;
  int offset;
};

// Address formed from a base register and a displacement.
struct OperandMemory {
  enum Reg base;
  int offset;
};

// Address formed from a data label and an optional displacement.
struct OperandData {
  struct Slice* label;
  int offset;
};

// Select the concrete operand payload identified by OperandType.
union OperandVariant {
  struct OperandLit lit;
  struct OperandReg reg;
  struct OperandPseudo pseudo;
  struct OperandPseudoMem pseudo_mem;
  struct OperandMemory memory;
  struct OperandData data;
};

// Store an ASM operand kind, assembly type, and the payload for that kind.
struct Operand {
  enum OperandType type;
  struct AsmType* asm_type;
  union OperandVariant op;
};

// Map one pseudo-register name to its allocated location.
struct PseudoEntry {
  struct Operand* pseudo;
  struct Operand* mapped;
};

// Own the bucket array used for pseudo-register mappings.
// Keyed by the pseudo's name; values are PseudoEntry*. Heap-backed and
// destroyed per function by destroy_pseudo_map.
struct PseudoMap{
  struct SliceMap map;
};

// Classify variables for the purpose of register allocation according to the ABI.
// MEMORY_CLASS indicates that the variable should be passed in memory.
// INTEGER_CLASS indicates that the variable can be passed in integer registers.
enum VarClass {
  MEMORY_CLASS,
  INTEGER_CLASS,
};

// Link variable storage-class annotations.
struct VarClassList {
  enum VarClass var_class;
  struct VarClassList* next;
};

// Link instruction operands in source order.
struct OperandList {
  struct Operand* opr;
  struct OperandList* next;
};

// Use caller-saved registers that are not argument registers for codegen scratch work.
extern const enum Reg kScratchRegA;
extern const enum Reg kScratchRegB;

// Lower TAC into ASM, optionally emitting section directives. With
// zeros_in_bss, large static objects that hold only zeros are placed in a
// .bss section instead of .data; only a user program can take that.
// Returns the ASM program or exits on internal error.
struct AsmProg* prog_to_asm(struct TACProg* tac_prog, bool emit_sections, bool zeros_in_bss);

struct AsmTopLevel* top_level_to_asm(struct TopLevel* tac_top);

struct AsmInstr* instr_to_asm(struct Slice* func_name, struct TACInstr* tac_instr);

struct AsmInstr* set_up_params(struct Slice* func_name,
                               struct Slice** params,
                               size_t num_params,
                               bool return_in_memory);

struct Operand* tac_val_to_asm(struct Val* val);

struct Operand* make_pseudo(struct Slice* var_name, struct AsmType* asm_type);

struct Operand* make_pseudo_mem(struct Slice* var_name, struct AsmType* asm_type, int offset);

// How an instruction accesses one of its operand fields.
enum OperandRole {
  OPERAND_DEF,     // written
  OPERAND_USE,     // read
  OPERAND_ADDRESS, // only its address is taken (GetAddress source); its value
                   // is neither read nor written, but it must live in memory
};

// One operand field of an ASM instruction. `field` points into the
// instruction, so passes can read the operand or replace it in place.
struct OperandSlot {
  struct Operand** field;
  enum OperandRole role;
};

// Largest operand count of any ASM instruction (Cmov: dst as written, cmp1,
// cmp2, dst as read, src).
#define ASM_MAX_OPERAND_SLOTS 5

// Every operand field of one ASM instruction.
struct OperandSlots {
  struct OperandSlot slot[ASM_MAX_OPERAND_SLOTS];
  size_t count;
};

// The single description of each ASM instruction's operand fields; every pass
// that walks operands (stack-slot assignment, pseudo replacement, codegen,
// register allocation) derives from it. Order: the written operand first, then
// the others in evaluation order. Store and VolatileStore have no written
// operand: their `dst` is the address, a use listed after the stored value.
// Cmov lists its `dst` field twice, as written and as read; a pass that
// replaces operands through the slots must tolerate seeing a field again.
// Instructions without operands (labels, jumps, calls, ret) have count 0.
struct OperandSlots asm_operand_slots(struct AsmInstr* asm_instr);

// Build stack slot mappings for pseudo operands.
// Returns the total stack allocation in bytes (including reserved + padding).
// reserved_bytes preserves ABI-mandated slots (e.g., return pointer).
size_t create_maps(struct AsmInstr* asm_instr, size_t reserved_bytes);

// Place every pseudo left after register allocation (stack slot or data
// label), prepend the frame allocation, record debug locals, and replace the
// pseudos in place. Runs once, after allocate_registers.
void assign_stack_slots(struct AsmProg* prog);

void replace_pseudo(struct AsmInstr* asm_instr);

size_t type_alignment(struct Type* type, const struct Slice* symbol_name);

struct PseudoMap* create_pseudo_map(size_t numBuckets);

void pseudo_map_insert(struct PseudoMap* hmap, struct Operand* key, struct Operand* value);

struct Operand* pseudo_map_get(struct PseudoMap* hmap, struct Operand* key);

bool pseudo_map_contains(struct PseudoMap* hmap, struct Operand* key);

size_t asm_type_size(struct AsmType* type);

void print_pseudo_map(struct Slice* func, struct PseudoMap* hmap);

void destroy_pseudo_map(struct PseudoMap* hmap);

// Print a debugging representation of an ASM program.
// prog is the ASM program to print (may be NULL).
void print_asm_prog(const struct AsmProg* prog);

// Print a single ASM instruction, indented by tabs levels.
void print_asm_instr(const struct AsmInstr* instr, unsigned tabs);

void print_asm_symbols(const struct AsmSymbolTable* sym_table);

// Detect whether a pseudo operand maps to a static storage symbol.
// Returns true if the operand names a static symbol.
bool is_static_symbol_operand(const struct Operand* opr);

// Reserve space for a new stack slot in the current frame.
// Returns the negative offset from BP for the new slot.
int allocate_stack_slot(struct Operand* opr, size_t* stack_bytes);

// Calculate total stack size needed for arguments passed on the stack.
// Returns the total size in bytes needed for stack arguments.
size_t get_stack_size(struct Val* args, size_t num_args);

// Replace a pseudo operand field with its mapped location if present.
void replace_operand_if_pseudo(struct Operand** field);

// classify function parameters into register and stack arguments
void classify_params(struct Val* params, size_t num_params, bool return_in_memory,
                     struct OperandList** reg_args, struct OperandList** stack_args);

// classify function return value into operand list of reg or pseudo mem
void classify_return_val(struct Val* ret_val, struct OperandList** ret_var_list, bool* return_in_memory);

size_t asm_type_alignment(struct AsmType* type);

struct AsmSymbolTable* create_asm_symbol_table(size_t numBuckets);

void asm_symbol_table_insert(struct AsmSymbolTable* hmap, struct Slice* key, 
    struct AsmType* type, bool is_static, bool is_defined, bool return_on_stack);

struct AsmSymbolEntry* asm_symbol_table_get(struct AsmSymbolTable* hmap, struct Slice* key);

bool asm_symbol_table_contains(struct AsmSymbolTable* hmap, struct Slice* key);

void print_asm_symbol_table(struct AsmSymbolTable* hmap);

ANALYSIS_NORETURN void asm_gen_error(const char* operation,
                          const struct Slice* func_name,
                          const char* fmt,
                          ...);

#endif // ASM_GEN_H
