#include "codegen.h"
#include "exit_codes.h"
#include "asm_gen.h"
#include "arena.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <limits.h>
#include <stdarg.h>
#include <string.h>

// Codegen lowers the ASM IR, after pseudo replacement, into Dioptase machine
// instructions. Every operand reaching this pass is Reg, Lit, Memory, or Data.
//
// Most instructions go through one fixed scratch template (lower_via_scratch):
// sources are loaded into kScratchRegA/kScratchRegB, the operation computes
// into kScratchRegA, and kScratchRegA is written back to the destination. Mov
// and GetAddress have direct lowerings that skip the template where the operand
// shapes allow it. The scratch registers r9-r10 are caller-saved and are not
// argument registers (docs/abi.md), so clobbering them never disturbs argument
// setup for a pending call.

// Accumulates machine instructions in emission order, plus the context that
// diagnostics report.
struct Emitter {
  struct MachineInstr* head;
  struct MachineInstr* tail;
  // Function being lowered, or NULL while emitting data and directives.
  const struct AsmFunc* func;
  // ASM instruction being lowered, or NULL outside instruction lowering.
  const struct AsmInstr* cur;
  // Whether a call by name takes the two-instruction form (lower_call).
  bool near_calls;
  // Whether a Data operand is reached through its address (load_operand).
  bool far_data;
};

// Addressing form of a load or store: [base, imm], or a PC-relative data label.
enum MemForm {
  MEM_BASE_OFFSET,
  MEM_LABEL,
};

static struct Slice kFunctionEpilogueLabel = {"Function Epilogue", 17};
static struct Slice kFunctionPrologueLabel = {"Function Prologue", 17};
static struct Slice kFunctionBodyLabel = {"Function Body", 13};

// Immediate field widths from docs/ISA.md. All are sign-extended except the
// shift amount and the bitwise byte.
static const unsigned kAluArithImmBits = 12;   // add/addc/sub/subb, "Arithmetic"
static const unsigned kAbsMemImmBits = 12;     // swa/lwa/..., "Absolute Addressing"
static const unsigned kAbsMemMaxScaleShift = 3; // the zz field: imm scaled by 2^0..2^3
static const unsigned kPcRelMemImmBits = 16;   // sw/lw/... with a base, "PC-Relative Addressing"
static const unsigned kAtomicImmBits = 12;     // swpa/fada, "Atomics"; in bytes, not scaled
static const unsigned kBranchImmBits = 22;     // "Immediate Branches", counted in instructions
static const int kBranchImmScale = 4;          // the assembler takes byte offsets: imm = 4 * i

// Every instruction is one 32-bit word (docs/ISA.md).
static const int kInstrBytes = 4;

// Largest amount the 5-bit shift immediate can hold (docs/ISA.md, "Shifts").
static const int kShiftImmMax = 31;

// Bitwise immediates are one byte placed at byte lane 0-3 (docs/ISA.md,
// "Bitwise logic").
static const uint32_t kBitwiseImmByteMask = 0xFF;
static const int kBitwiseImmLanes = 4;

// Low 10 bits that lui cannot set; its 22-bit field supplies bits 10-31.
static const uint32_t kLuiLowMask = 0x3FF;

// Report a codegen error with the current function and ASM opcode, then exit.
ANALYSIS_NORETURN static void codegen_errorf(const struct Emitter* e,
                                             const char* fmt,
                                             ...) {
  fprintf(stderr, "Compiler Error: codegen: ");
  va_list args;
  va_start(args, fmt);
  vfprintf(stderr, fmt, args);
  va_end(args);
  if (e->func != NULL && e->cur != NULL) {
    fprintf(stderr, " (asm=%d, func=%.*s)\n", (int)e->cur->type,
            (int)e->func->name->len, e->func->name->start);
  } else if (e->func != NULL) {
    fprintf(stderr, " (func=%.*s)\n", (int)e->func->name->len, e->func->name->start);
  } else {
    fprintf(stderr, "\n");
  }
  exit(BCC_EXIT_INTERNAL);
}

// ---------------------------------------------------------------------------
// Instruction builders
// ---------------------------------------------------------------------------

// Return true if value fits a sign-extended field of the given width.
static bool fits_signed_bits(int64_t value, unsigned bits) {
  int64_t min = -((int64_t)1 << (bits - 1));
  int64_t max = ((int64_t)1 << (bits - 1)) - 1;
  return value >= min && value <= max;
}

// Return true if `type` can carry imm in its immediate field, following the
// encodings in docs/ISA.md and the assembler macros in
// Dioptase-Assembler/docs/syntax.md. Instructions with no immediate form
// (register-only ops, register branches, extends) and non-instructions
// (directives, labels, comments) return false. Bitwise immediates must also be
// nonnegative, because the printer writes imm as a signed decimal and the
// assembler rejects negative bitwise immediates.
static bool is_encodable_imm(enum MachineInstrType type, int imm) {
  switch (type) {
    // Arithmetic: 12-bit signed. Immediate sub/subb compute `imm - rB`.
    case MACHINE_ADD:
    case MACHINE_ADDC:
    case MACHINE_SUB:
    case MACHINE_SUBB:
    // `cmp rA, imm` is a sub with the arithmetic immediate.
    case MACHINE_CMPI:
    // `mul` is the only multiply/divide op with an immediate form.
    case MACHINE_MUL:
      return fits_signed_bits(imm, kAluArithImmBits);

    // Bitwise: one byte at any of the four byte lanes.
    case MACHINE_AND:
    case MACHINE_NAND:
    case MACHINE_OR:
    case MACHINE_NOR:
    case MACHINE_XOR:
    case MACHINE_XNOR:
    case MACHINE_NOT:
      if (imm < 0) {
        return false;
      }
      for (int lane = 0; lane < kBitwiseImmLanes; lane++) {
        uint32_t lane_mask = kBitwiseImmByteMask << (8 * lane);
        if (((uint32_t)imm & ~lane_mask) == 0) {
          return true;
        }
      }
      return false;

    // Shifts and rotates: 5-bit unsigned amount.
    case MACHINE_LSL:
    case MACHINE_LSR:
    case MACHINE_ASR:
    case MACHINE_ROTL:
    case MACHINE_ROTR:
    case MACHINE_LSLC:
    case MACHINE_LSRC:
      return imm >= 0 && imm <= kShiftImmMax;

    case MACHINE_LUI:
      return ((uint32_t)imm & kLuiLowMask) == 0;

    // Absolute addressing: a 12-bit signed field scaled by 2^z, z in 0..3. The
    // assembler picks the smallest z that represents imm exactly.
    case MACHINE_SWA:
    case MACHINE_LWA:
    case MACHINE_SDA:
    case MACHINE_LDA:
    case MACHINE_SBA:
    case MACHINE_LBA:
      for (unsigned shift = 0; shift <= kAbsMemMaxScaleShift; shift++) {
        int64_t scale = (int64_t)1 << shift;
        if (imm % scale == 0 && fits_signed_bits(imm / scale, kAbsMemImmBits)) {
          return true;
        }
      }
      return false;

    // PC-relative with a base register: 16-bit signed. (The base-less form has
    // a 21-bit field, but codegen always prints a base when imm is numeric.)
    case MACHINE_SW:
    case MACHINE_LW:
    case MACHINE_SD:
    case MACHINE_LD:
    case MACHINE_SB:
    case MACHINE_LB:
      return fits_signed_bits(imm, kPcRelMemImmBits);

    // Atomics with a base register: 12-bit signed, with no scale field.
    case MACHINE_SWPA:
    case MACHINE_FADA:
      return fits_signed_bits(imm, kAtomicImmBits);

    // Immediate branches and `jmp imm` (an alias for `br imm`): a byte offset
    // that is a multiple of 4 and fits the 22-bit instruction count.
    case MACHINE_BR:
    case MACHINE_BZ:
    case MACHINE_BNZ:
    case MACHINE_BS:
    case MACHINE_BNS:
    case MACHINE_BC:
    case MACHINE_BNC:
    case MACHINE_BO:
    case MACHINE_BNO:
    case MACHINE_BPS:
    case MACHINE_BNPS:
    case MACHINE_BG:
    case MACHINE_BGE:
    case MACHINE_BL:
    case MACHINE_BLE:
    case MACHINE_BA:
    case MACHINE_BAE:
    case MACHINE_BB:
    case MACHINE_BBE:
    case MACHINE_JMP:
      return imm % kBranchImmScale == 0 && fits_signed_bits(imm / kBranchImmScale, kBranchImmBits);

    // Macros that materialize a full 32-bit value (movi: lui + addi; call:
    // movu + movl).
    case MACHINE_MOVI:
    case MACHINE_CALL:
      return true;

    default:
      return false;
  }
}

// Append a zeroed instruction of the given kind; the caller fills its payload.
static struct MachineInstr* emit(struct Emitter* e, enum MachineInstrType type) {
  struct MachineInstr* instr = arena_alloc(sizeof(struct MachineInstr));
  memset(instr, 0, sizeof(*instr));
  instr->type = type;
  if (e->head == NULL) {
    e->head = instr;
  } else {
    e->tail->next = instr;
  }
  e->tail = instr;
  return instr;
}

// Three-register ALU form: `op ra, rb, rc`.
static void emit_alu_rrr(struct Emitter* e, enum MachineInstrType type,
                         enum Reg ra, enum Reg rb, enum Reg rc) {
  struct MachineInstr* instr = emit(e, type);
  instr->instr.alu.ra = ra;
  instr->instr.alu.rb = rb;
  instr->instr.alu.rc = rc;
}

// ALU immediate form: `op ra, rb, imm`. An imm of 0 prints as the register
// form with rc = r0, which computes the same result.
static void emit_alu_rri(struct Emitter* e, enum MachineInstrType type,
                         enum Reg ra, enum Reg rb, int imm) {
  struct MachineInstr* instr = emit(e, type);
  instr->instr.alu.ra = ra;
  instr->instr.alu.rb = rb;
  instr->instr.alu.imm = imm;
}

// Load upper immediate: `lui ra, imm`.
static void emit_lui(struct Emitter* e, enum Reg ra, int imm) {
  struct MachineInstr* instr = emit(e, MACHINE_LUI);
  instr->instr.movi.ra = ra;
  instr->instr.movi.imm = imm;
}

// Two-register form shared by mov, not, cmp, truncate/sign-extend, and register branches.
static void emit_reg2(struct Emitter* e, enum MachineInstrType type, enum Reg ra, enum Reg rb) {
  struct MachineInstr* instr = emit(e, type);
  instr->instr.reg2.ra = ra;
  instr->instr.reg2.rb = rb;
}

// Single-register form used by push and pop.
static void emit_reg1(struct Emitter* e, enum MachineInstrType type, enum Reg ra) {
  emit(e, type)->instr.reg.ra = ra;
}

// Load or store addressing [base, imm].
static void emit_mem_base(struct Emitter* e, enum MachineInstrType type,
                          enum Reg ra, enum Reg base, int imm) {
  struct MachineInstr* instr = emit(e, type);
  instr->instr.mem.ra = ra;
  instr->instr.mem.rb = base;
  instr->instr.mem.imm = imm;
}

// PC-relative load or store of label + imm, printed as `[label + imm]`. This
// is the base-less form, whose 21-bit offset reaches +-1 MiB from the
// instruction (docs/ISA.md, "PC-Relative Addressing (immediate)"); the
// assembler resolves label + imm (README, "Address reach limits").
static void emit_mem_label(struct Emitter* e, enum MachineInstrType type,
                           enum Reg ra, struct Slice* label, int imm) {
  struct MachineInstr* instr = emit(e, type);
  instr->instr.mem.ra = ra;
  instr->instr.mem.label = label;
  instr->instr.mem.imm = imm;
}

// Load an immediate. Values that fit the 12-bit add immediate use a single
// `add ra, r0, imm`; anything else uses movi, which the assembler always
// expands to two instructions (lui + addi).
static void emit_movi_imm(struct Emitter* e, enum Reg ra, int imm) {
  if (is_encodable_imm(MACHINE_ADD, imm)) {
    emit_alu_rri(e, MACHINE_ADD, ra, R0, imm);
    return;
  }

  if (is_encodable_imm(MACHINE_LUI, imm)) {
    emit_lui(e, ra, imm);
    return;
  }

  struct MachineInstr* instr = emit(e, MACHINE_MOVI);
  instr->instr.movi.ra = ra;
  instr->instr.movi.imm = imm;
}

// Materialize the absolute address label + offset into addr_reg with
// `adpc rA, label + offset` (rA = pc + 4 + imm). The 22-bit signed immediate
// reaches +-2 MiB from the instruction (docs/ISA.md, "adpc").
static void emit_label_address(struct Emitter* e,
                               enum Reg addr_reg,
                               struct Slice* label,
                               int offset) {
  struct MachineInstr* instr = emit(e, MACHINE_ADPC);
  instr->instr.movi.ra = addr_reg;
  instr->instr.movi.label = label;
  instr->instr.movi.imm = offset;
}

// Label-or-immediate payload shared by calls, jumps, branches, and directives.
static void emit_target(struct Emitter* e, enum MachineInstrType type,
                        struct Slice* label, int imm) {
  struct MachineInstr* instr = emit(e, type);
  instr->instr.target.label = label;
  instr->instr.target.imm = imm;
}

// Assembler comment line; text is not copied and must outlive the machine program.
static void emit_comment(struct Emitter* e, struct Slice* text) {
  emit(e, MACHINE_COMMENT)->instr.comment.text = text;
}

// Label definition at the current position.
static void emit_label(struct Emitter* e, struct Slice* name) {
  emit(e, MACHINE_LABEL)->instr.label.name = name;
}

// Source-line marker consumed by the assembler's debug-info output.
static void emit_debug_loc(struct Emitter* e, const char* loc) {
  emit(e, MACHINE_DEBUG_LOC)->instr.debug_loc.loc = loc;
}

// ---------------------------------------------------------------------------
// Opcode selection
// ---------------------------------------------------------------------------

// Select the load opcode for an access of the given width and addressing form.
static enum MachineInstrType load_op(const struct Emitter* e,
                                     const struct AsmType* type,
                                     enum MemForm form) {
  bool label = form == MEM_LABEL;
  switch (type->type) {
    case BYTE:
      return label ? MACHINE_LB : MACHINE_LBA;
    case DOUBLE:
      return label ? MACHINE_LD : MACHINE_LDA;
    case WORD:
      return label ? MACHINE_LW : MACHINE_LWA;
    default:
      codegen_errorf(e, "unsupported asm type %d for load; expected BYTE, DOUBLE, or WORD",
                     (int)type->type);
  }
  return MACHINE_LWA;
}

// Select the store opcode for an access of the given width and addressing form.
static enum MachineInstrType store_op(const struct Emitter* e,
                                      const struct AsmType* type,
                                      enum MemForm form) {
  bool label = form == MEM_LABEL;
  switch (type->type) {
    case BYTE:
      return label ? MACHINE_SB : MACHINE_SBA;
    case DOUBLE:
      return label ? MACHINE_SD : MACHINE_SDA;
    case WORD:
      return label ? MACHINE_SW : MACHINE_SWA;
    default:
      codegen_errorf(e, "unsupported asm type %d for store; expected BYTE, DOUBLE, or WORD",
                     (int)type->type);
  }
  return MACHINE_SWA;
}

// Select the short conditional branch that tests flags set by a preceding cmp.
static enum MachineInstrType cond_branch_op(const struct Emitter* e, enum TACCondition cond) {
  switch (cond) {
    case CondE:  return MACHINE_BZ;
    case CondNE: return MACHINE_BNZ;
    case CondG:  return MACHINE_BG;
    case CondGE: return MACHINE_BGE;
    case CondL:  return MACHINE_BL;
    case CondLE: return MACHINE_BLE;
    case CondA:  return MACHINE_BA;
    case CondAE: return MACHINE_BAE;
    case CondB:  return MACHINE_BB;
    case CondBE: return MACHINE_BBE;
  }
  codegen_errorf(e, "unknown condition %d; expected TAC CondE..CondBE", (int)cond);
  return MACHINE_BR;
}

// Select the set<cc> that writes 1 when a preceding cmp satisfies cond.
static enum MachineInstrType cond_set_op(const struct Emitter* e, enum TACCondition cond) {
  switch (cond) {
    case CondE:  return MACHINE_SETZ;
    case CondNE: return MACHINE_SETNZ;
    case CondG:  return MACHINE_SETG;
    case CondGE: return MACHINE_SETGE;
    case CondL:  return MACHINE_SETL;
    case CondLE: return MACHINE_SETLE;
    case CondA:  return MACHINE_SETA;
    case CondAE: return MACHINE_SETAE;
    case CondB:  return MACHINE_SETB;
    case CondBE: return MACHINE_SETBE;
  }
  codegen_errorf(e, "unknown condition %d; expected TAC CondE..CondBE", (int)cond);
  return MACHINE_SETZ;
}

// Select the cmov<cc> that moves when a preceding cmp satisfies cond.
static enum MachineInstrType cond_cmov_op(const struct Emitter* e, enum TACCondition cond) {
  switch (cond) {
    case CondE:  return MACHINE_CMOVZ;
    case CondNE: return MACHINE_CMOVNZ;
    case CondG:  return MACHINE_CMOVG;
    case CondGE: return MACHINE_CMOVGE;
    case CondL:  return MACHINE_CMOVL;
    case CondLE: return MACHINE_CMOVLE;
    case CondA:  return MACHINE_CMOVA;
    case CondAE: return MACHINE_CMOVAE;
    case CondB:  return MACHINE_CMOVB;
    case CondBE: return MACHINE_CMOVBE;
  }
  codegen_errorf(e, "unknown condition %d; expected TAC CondE..CondBE", (int)cond);
  return MACHINE_CMOVZ;
}

// ---------------------------------------------------------------------------
// Operand access
// ---------------------------------------------------------------------------

// Per docs/abi.md, r20-r27 are the callee-saved general registers. r28-r31
// (TLS base, return address, base pointer, stack pointer) have dedicated roles
// handled by the prologue/epilogue and are never allocated, so they report false.
bool is_callee_saved(enum Reg reg) {
  return reg >= R20 && reg <= R27;
}

// The scratch register other than keep_reg: scratch A unless keep_reg is A.
// Pass R0 (or any non-scratch register) when no scratch value is live
static enum Reg pick_scratch_reg(enum Reg keep_reg) {
  return keep_reg == kScratchRegA ? kScratchRegB : kScratchRegA;
}

// Report a Memory operand whose base is a scratch register. Lowerings borrow
// the scratch registers as address temporaries, so such an operand could be
// overwritten before it is used; asm_gen must never produce one.
static void check_memory_base(const struct Emitter* e, const struct Operand* opr) {
  enum Reg base = opr->op.memory.base;
  if (base == kScratchRegA || base == kScratchRegB) {
    codegen_errorf(e, "Memory operand uses scratch register r%d as its base (offset %d); "
                   "scratch registers are reserved for codegen temporaries",
                   (int)base, opr->op.memory.offset);
  }
}

// Load [base, offset] into dst_reg. Frame and aggregate offsets can exceed the
// scaled 12-bit absolute-addressing field; those first form base + offset in
// the scratch register other than keep_reg, which may be dst_reg itself.
// keep_reg is the scratch register holding a value that must survive, R0 if
// none; when base is a scratch register, it must be keep_reg.
static void emit_load_base(struct Emitter* e, enum MachineInstrType type, enum Reg dst_reg,
                           enum Reg base, int offset, enum Reg keep_reg) {
  if (is_encodable_imm(type, offset)) {
    emit_mem_base(e, type, dst_reg, base, offset);
    return;
  }
  enum Reg addr_reg = pick_scratch_reg(keep_reg);
  emit_movi_imm(e, addr_reg, offset);
  emit_alu_rrr(e, MACHINE_ADD, addr_reg, base, addr_reg);
  emit_mem_base(e, type, dst_reg, addr_reg, 0);
}

// Store value_reg to [base, offset]. Offsets the absolute-addressing field
// cannot hold go through the scratch register other than value_reg, so base
// must not be a scratch register and no other scratch value may be live.
static void emit_store_base(struct Emitter* e, enum MachineInstrType type, enum Reg value_reg,
                            enum Reg base, int offset) {
  if (is_encodable_imm(type, offset)) {
    emit_mem_base(e, type, value_reg, base, offset);
    return;
  }
  enum Reg addr_reg = pick_scratch_reg(value_reg);
  emit_movi_imm(e, addr_reg, offset);
  emit_alu_rrr(e, MACHINE_ADD, addr_reg, base, addr_reg);
  emit_mem_base(e, type, value_reg, addr_reg, 0);
}

// Make opr's value available in a register and return that register. A Reg
// operand already is one: its own register is returned and nothing is
// emitted, so callers that need the value in dst_reg specifically must move
// it themselves. A literal zero is likewise read from r0, which is hardwired
// to zero. Every other operand is loaded into dst_reg. keep_reg names a
// scratch register holding a live value that must survive (R0 if none); a
// Memory operand with a far offset needs an address temporary, the scratch
// register other than keep_reg. A Data operand uses no temporary: it is a
// single PC-relative load, or with far_data an adpc and a load, where dst_reg
// holds the address until it receives the value.
static enum Reg load_operand(struct Emitter* e, const struct Operand* opr,
                             enum Reg dst_reg, enum Reg keep_reg) {
  switch (opr->type) {
    case OPERAND_REG:
      return opr->op.reg.reg;
    case OPERAND_LIT:
      if (opr->op.lit.value == 0) {
        return R0;
      }
      emit_movi_imm(e, dst_reg, opr->op.lit.value);
      return dst_reg;
    case OPERAND_MEMORY:
      check_memory_base(e, opr);
      emit_load_base(e, load_op(e, opr->asm_type, MEM_BASE_OFFSET), dst_reg,
                     opr->op.memory.base, opr->op.memory.offset, keep_reg);
      return dst_reg;
    case OPERAND_DATA:
      if (e->far_data) {
        emit_label_address(e, dst_reg, opr->op.data.label, opr->op.data.offset);
        emit_mem_base(e, load_op(e, opr->asm_type, MEM_BASE_OFFSET), dst_reg, dst_reg, 0);
        return dst_reg;
      }
      emit_mem_label(e, load_op(e, opr->asm_type, MEM_LABEL), dst_reg, opr->op.data.label, opr->op.data.offset);
      return dst_reg;
    default:
      codegen_errorf(e, "invalid source operand type %d; expected Reg, Lit, Memory, or Data",
                     (int)opr->type);
      return R0;
  }
}

// Store value_reg to a Data operand with a single PC-relative store, which
// clobbers no scratch register. With far_data the address goes through the
// scratch register other than value_reg, so no other scratch value may be
// live, as for a far offset in emit_store_base.
static void store_to_data(struct Emitter* e, const struct Operand* dst, enum Reg value_reg) {
  if (e->far_data) {
    enum Reg addr_reg = pick_scratch_reg(value_reg);
    emit_label_address(e, addr_reg, dst->op.data.label, dst->op.data.offset);
    emit_mem_base(e, store_op(e, dst->asm_type, MEM_BASE_OFFSET), value_reg, addr_reg, 0);
    return;
  }
  emit_mem_label(e, store_op(e, dst->asm_type, MEM_LABEL), value_reg, dst->op.data.label, dst->op.data.offset);
}

// Write value_reg to a destination operand. A Reg destination that already
// is value_reg (the result was computed in place) needs no instruction.
static void store_operand(struct Emitter* e, const struct Operand* dst, enum Reg value_reg) {
  switch (dst->type) {
    case OPERAND_REG:
      if (dst->op.reg.reg != value_reg) {
        emit_reg2(e, MACHINE_MOV, dst->op.reg.reg, value_reg);
      }
      return;
    case OPERAND_MEMORY:
      check_memory_base(e, dst);
      emit_store_base(e, store_op(e, dst->asm_type, MEM_BASE_OFFSET), value_reg,
                      dst->op.memory.base, dst->op.memory.offset);
      return;
    case OPERAND_DATA:
      store_to_data(e, dst, value_reg);
      return;
    default:
      codegen_errorf(e, "invalid destination operand type %d; expected Reg, Memory, or Data",
                     (int)dst->type);
  }
}

// ---------------------------------------------------------------------------
// Control-flow sequences
// ---------------------------------------------------------------------------

// A leaf function that never touches bp can skip the frame entirely: ra is
// never overwritten and nothing is addressed relative to bp. Saving
// callee-saved registers needs the frame (their slots are bp-relative).
static bool function_needs_prologue(const struct AsmFunc* func) {
  return func->makes_calls || func->uses_bp || func->callee_saved_regs != 0;
}

// Store (MACHINE_SWA) or load (MACHINE_LWA) every register in
// func->callee_saved_regs at its frame slot, the k-th register in ascending
// order at bp - (callee_save_base + 4 * (k + 1)) (see AsmFunc). The offsets are
// a few dozen bytes, always within the immediate field, so no scratch register
// is used; the indirect tail-call epilogue relies on that, because its target
// is still in scratch A.
static void emit_callee_saves(struct Emitter* e, enum MachineInstrType type) {
  size_t k = 0;
  for (unsigned r = 0; r < NUM_REGS; r++) {
    if (((e->func->callee_saved_regs >> r) & 1u) == 0) {
      continue;
    }
    k++;
    size_t offset = e->func->callee_save_base + CALLEE_SAVE_SLOT_BYTES * k;
    if (offset > INT_MAX || !is_encodable_imm(type, -(int)offset)) {
      codegen_errorf(e, "callee-save slot for r%u at bp-%zu is outside the immediate field",
                     r, offset);
    }
    emit_mem_base(e, type, (enum Reg)r, BP, -(int)offset);
  }
}

// Tear down the current frame, leaving the machine as it was just before the
// caller's `call`: callee-saved registers hold the caller's values again, sp
// points at our incoming stack args, bp is the caller's bp, and ra holds the
// caller's return address. Only those registers are written, so
// argument/return registers (r1-r8) and the scratch registers survive. The caller of this helper emits
// the final control transfer (ret, or a jump for a tail call). Emits nothing
// for a frameless function, which is already in that state.
static void emit_function_epilogue(struct Emitter* e) {
  if (!function_needs_prologue(e->func)) {
    return;
  }

  emit_comment(e, &kFunctionEpilogueLabel);
  emit_callee_saves(e, MACHINE_LWA);
  emit_reg2(e, MACHINE_MOV, SP, BP);
  emit_reg1(e, MACHINE_POP, BP);
  emit_reg1(e, MACHINE_POP, RA);
}

// Build the frame: push ra, push bp, point bp at the saved bp, allocate
// func->frame_bytes below bp, then save the callee-saved registers register
// allocation used into their reserved slots. So [bp] holds the caller's bp and
// [bp + 4] the return address; emit_function_epilogue undoes this in reverse.
static void emit_function_prologue(struct Emitter* e) {
  if (!function_needs_prologue(e->func)) {
    return;
  }

  emit_comment(e, &kFunctionPrologueLabel);
  emit_reg1(e, MACHINE_PUSH, RA);
  emit_reg1(e, MACHINE_PUSH, BP);
  emit_reg2(e, MACHINE_MOV, BP, SP);

  // use immediate `add` when possible, 
  // otherwise fall back to register sub
  if (e->func->frame_bytes > 0) {
    if (e->func->frame_bytes <= INT_MAX && is_encodable_imm(MACHINE_ADD, -(int)e->func->frame_bytes)) {
      emit_alu_rri(e, MACHINE_ADD, SP, SP, -(int)e->func->frame_bytes);
    } else {
      emit_movi_imm(e, kScratchRegB, (int)e->func->frame_bytes);
      emit_alu_rrr(e, MACHINE_SUB, SP, SP, kScratchRegB);
    }
  }
  emit_callee_saves(e, MACHINE_SWA);

  // Stack layout comments for user-visible locals (present only with debug info).
  for (struct DebugLocal* local = e->func->locals; local != NULL; local = local->next) {
    struct MachineInstr* instr = emit(e, MACHINE_DEBUG_LOCAL);
    instr->instr.debug_local.name = local->name;
    instr->instr.debug_local.offset = local->offset;
    instr->instr.debug_local.size = local->size;
  }

  emit_comment(e, &kFunctionBodyLabel);
}

// ---------------------------------------------------------------------------
// Instruction lowering
// ---------------------------------------------------------------------------

// Lower a move directly, without staging through scratch registers when either
// side is a register.
static void lower_mov(struct Emitter* e, const struct AsmMov* mov) {
  const struct Operand* dst = mov->dst;
  const struct Operand* src = mov->src;
  if (dst == NULL || src == NULL) {
    codegen_errorf(e, "Mov has a NULL %s operand; asm_gen must set both dst and src",
                   dst == NULL ? "dst" : "src");
  }

  if (dst->type == OPERAND_REG) {
    store_operand(e, dst, load_operand(e, src, dst->op.reg.reg, R0));
    return;
  }
  if (src->type == OPERAND_REG) {
    store_operand(e, dst, src->op.reg.reg);
    return;
  }

  // Neither side is a register: stage the value through scratch A (a literal
  // zero is stored straight from r0). Address bases are never scratch
  // registers, so loading the value cannot clobber the destination's base,
  // and storing it borrows scratch B if needed.
  store_operand(e, dst, load_operand(e, src, kScratchRegA, R0));
}

// Compute the address of a Memory or Data operand into a register or a word slot.
static void lower_get_address(struct Emitter* e, const struct AsmGetAddress* ga) {
  const struct Operand* dst = ga->dst;
  const struct Operand* src = ga->src;
  if (dst == NULL || src == NULL ||
      (dst->type != OPERAND_REG && dst->type != OPERAND_MEMORY) ||
      (src->type != OPERAND_MEMORY && src->type != OPERAND_DATA)) {
    codegen_errorf(e, "unsupported GetAddress operands (dst=%d, src=%d); "
                   "expected dst=Reg or Memory and src=Memory or Data",
                   dst == NULL ? -1 : (int)dst->type, src == NULL ? -1 : (int)src->type);
  }

  if (src->type == OPERAND_MEMORY) {
    check_memory_base(e, src);
  }
  if (dst->type == OPERAND_MEMORY) {
    check_memory_base(e, dst);
  }

  enum Reg addr_reg = dst->type == OPERAND_REG ? dst->op.reg.reg : kScratchRegB;
  if (src->type == OPERAND_MEMORY) {
    // Unlike loads and stores, `add` does not scale its immediate, so frame
    // offsets beyond 2048 bytes need the offset materialized in a register.
    int offset = src->op.memory.offset;
    enum Reg base = src->op.memory.base;
    if (is_encodable_imm(MACHINE_ADD, offset)) {
      emit_alu_rri(e, MACHINE_ADD, addr_reg, base, offset);
    } else {
      enum Reg offset_reg = pick_scratch_reg(addr_reg);
      emit_movi_imm(e, offset_reg, offset);
      emit_alu_rrr(e, MACHINE_ADD, addr_reg, base, offset_reg);
    }
  } else {
    emit_label_address(e, addr_reg, src->op.data.label, src->op.data.offset);
  }
  if (dst->type == OPERAND_MEMORY) {
    emit_store_base(e, MACHINE_SWA, addr_reg, dst->op.memory.base, dst->op.memory.offset);
  }
}

// Emit the compare that sets the flags for a - b. A constant a that fits the
// arithmetic immediate needs no register: `cmp rB, imm` computes imm - rB
// (docs/ISA.md, "Arithmetic"; Dioptase-Assembler/docs/syntax.md, `cmp rA, i`),
// which is why instruction selection puts a constant on the left (TACCOND_JUMP
// in asm_gen.c). Any other operand that is not in a register is loaded into
// scratch A, then B.
static void emit_compare(struct Emitter* e, const struct Operand* a, const struct Operand* b) {
  if (a->type == OPERAND_LIT && a->op.lit.value != 0 &&
      is_encodable_imm(MACHINE_CMPI, a->op.lit.value)) {
    enum Reg reg_b = load_operand(e, b, kScratchRegA, R0);
    struct MachineInstr* instr = emit(e, MACHINE_CMPI);
    instr->instr.movi.ra = reg_b;
    instr->instr.movi.imm = a->op.lit.value;
    return;
  }
  enum Reg reg_a = load_operand(e, a, kScratchRegA, R0);
  enum Reg reg_b = load_operand(e, b, kScratchRegB, reg_a);
  emit_reg2(e, MACHINE_CMP, reg_a, reg_b);
}

// Lower a conditional jump to a single immediate branch. Jump targets are
// labels in the same function, and the 22-bit instruction-count offset reaches
// +-8 MiB (docs/ISA.md, "Immediate Branches"); a function too large for that
// fails to assemble (see README, "Address reach limits").
static void lower_cond_jump(struct Emitter* e, const struct AsmCondJump* jump) {
  emit_target(e, cond_branch_op(e, jump->cond), jump->label, 0);
}

// Lower `if (cmp1 <cond> cmp2) dst = src`. When dst is in a register and src
// is a register or zero, this is `cmp` + `cmov<cc>`: the compare operands are
// loaded first, so nothing comes between the two and the flags survive.
// Otherwise dst or src was spilled, and reaching a far frame slot would need
// arithmetic that clobbers the flags, so the move is an ordinary Mov with a
// branch around it to skip_label, which follows this instruction.
static void lower_cmov(struct Emitter* e, const struct AsmCmov* cmov) {
  const struct Operand* dst = cmov->dst;
  const struct Operand* src = cmov->src;
  if (dst == NULL || src == NULL || cmov->cmp1 == NULL || cmov->cmp2 == NULL ||
      cmov->skip_label == NULL) {
    codegen_errorf(e, "Cmov is missing an operand or its skip label; "
                   "if-conversion must set cmp1, cmp2, dst, src, and skip_label");
  }
  emit_compare(e, cmov->cmp1, cmov->cmp2);

  bool src_in_reg = src->type == OPERAND_REG ||
                    (src->type == OPERAND_LIT && src->op.lit.value == 0);
  if (dst->type == OPERAND_REG && src_in_reg) {
    enum Reg src_reg = src->type == OPERAND_REG ? src->op.reg.reg : R0;
    emit_reg2(e, cond_cmov_op(e, cmov->cond), dst->op.reg.reg, src_reg);
    return;
  }
  emit_target(e, cond_branch_op(e, invert_tac_condition(cmov->cond)), cmov->skip_label, 0);
  struct AsmMov mov = { .dst = cmov->dst, .src = cmov->src };
  lower_mov(e, &mov);
}

// Emit an ALU operation on src_reg_a and src_reg_b with the result in dst_reg.
// dst_reg may equal either source. Every op is one machine instruction. The
// low 32 bits of a product do not depend on signedness, so both multiplies
// are `mul`; divide and modulo pick the signed or unsigned instruction, whose
// results for a zero divisor are defined by docs/ISA.md ("Divide").
static void emit_binary_reg_op(struct Emitter* e, enum ALUOp op, enum Reg dst_reg, enum Reg src_reg_a, enum Reg src_reg_b) {
  switch (op) {
    case ALU_ADD:
      emit_alu_rrr(e, MACHINE_ADD, dst_reg, src_reg_a, src_reg_b);
      return;
    case ALU_SUB:
      emit_alu_rrr(e, MACHINE_SUB, dst_reg, src_reg_a, src_reg_b);
      return;
    case ALU_AND:
      emit_alu_rrr(e, MACHINE_AND, dst_reg, src_reg_a, src_reg_b);
      return;
    case ALU_OR:
      emit_alu_rrr(e, MACHINE_OR, dst_reg, src_reg_a, src_reg_b);
      return;
    case ALU_XOR:
      emit_alu_rrr(e, MACHINE_XOR, dst_reg, src_reg_a, src_reg_b);
      return;
    case ALU_MOV:
      emit_reg2(e, MACHINE_MOV, dst_reg, src_reg_b);
      return;
    case ALU_SMUL:
    case ALU_UMUL:
      emit_alu_rrr(e, MACHINE_MUL, dst_reg, src_reg_a, src_reg_b);
      return;
    case ALU_SDIV:
      emit_alu_rrr(e, MACHINE_DIV, dst_reg, src_reg_a, src_reg_b);
      return;
    case ALU_UDIV:
      emit_alu_rrr(e, MACHINE_DIVU, dst_reg, src_reg_a, src_reg_b);
      return;
    case ALU_SMOD:
      emit_alu_rrr(e, MACHINE_MOD, dst_reg, src_reg_a, src_reg_b);
      return;
    case ALU_UMOD:
      emit_alu_rrr(e, MACHINE_MODU, dst_reg, src_reg_a, src_reg_b);
      return;
    case ALU_LSL:
    case ALU_ASL:
      emit_alu_rrr(e, MACHINE_LSL, dst_reg, src_reg_a, src_reg_b);
      return;
    case ALU_LSR:
      emit_alu_rrr(e, MACHINE_LSR, dst_reg, src_reg_a, src_reg_b);
      return;
    case ALU_ASR:
      emit_alu_rrr(e, MACHINE_ASR, dst_reg, src_reg_a, src_reg_b);
      return;
    case ALU_SET_E:
    case ALU_SET_NE:
    case ALU_SET_G:
    case ALU_SET_GE:
    case ALU_SET_L:
    case ALU_SET_LE:
    case ALU_SET_A:
    case ALU_SET_AE:
    case ALU_SET_B:
    case ALU_SET_BE:
      // set<cc> does not read its register, so dst_reg may be a source.
      emit_reg2(e, MACHINE_CMP, src_reg_a, src_reg_b);
      emit_reg1(e, cond_set_op(e, alu_set_condition(op)), dst_reg);
      return;
    case ALU_MULH:
      emit_alu_rrr(e, MACHINE_MULH, dst_reg, src_reg_a, src_reg_b);
      return;
    case ALU_MULHU:
      emit_alu_rrr(e, MACHINE_MULHU, dst_reg, src_reg_a, src_reg_b);
      return;
    // The bit counts read only their second operand.
    case ALU_CLZ:
      emit_reg2(e, MACHINE_CLZ, dst_reg, src_reg_b);
      return;
    case ALU_CTZ:
      emit_reg2(e, MACHINE_CTZ, dst_reg, src_reg_b);
      return;
    case ALU_POPCOUNT:
      emit_reg2(e, MACHINE_POPC, dst_reg, src_reg_b);
      return;
    default:
      codegen_errorf(e, "unknown ALU op %d; expected a defined ALU_* variant", (int)op);
  }
}

// Choose the machine instruction and immediate that compute `x <op> imm` in
// one instruction. Returns false if op has no immediate form (divide and
// modulo take registers only; ALU_MOV lowers to movi instead) or if imm does
// not fit the chosen instruction's encoding.
static bool binary_imm_form(enum ALUOp op, int imm, enum MachineInstrType* type, int* encoded_imm) {
  *encoded_imm = imm;
  switch (op) {
    case ALU_ADD: *type = MACHINE_ADD; break;
    case ALU_SUB:
      // Immediate `sub` computes `imm - rB` (docs/ISA.md), so subtract by
      // adding the negation, which INT_MIN does not have.
      if (imm == INT_MIN) {
        return false;
      }
      *type = MACHINE_ADD;
      *encoded_imm = -imm;
      break;
    case ALU_AND: *type = MACHINE_AND; break;
    case ALU_OR: *type = MACHINE_OR; break;
    case ALU_XOR: *type = MACHINE_XOR; break;
    // C left shifts are the same bit operation for signed and unsigned values.
    case ALU_LSL:
    case ALU_ASL: *type = MACHINE_LSL; break;
    case ALU_LSR: *type = MACHINE_LSR; break;
    case ALU_ASR: *type = MACHINE_ASR; break;
    case ALU_SMUL:
    case ALU_UMUL: *type = MACHINE_MUL; break;
    case ALU_MOV:
    case ALU_SDIV:
    case ALU_SMOD:
    case ALU_UDIV:
    case ALU_UMOD:
    // `cmp rA, imm` computes imm - rA, the reverse of the comparison, so the
    // comparison ops take their right operand in a register.
    case ALU_SET_E:
    case ALU_SET_NE:
    case ALU_SET_G:
    case ALU_SET_GE:
    case ALU_SET_L:
    case ALU_SET_LE:
    case ALU_SET_A:
    case ALU_SET_AE:
    case ALU_SET_B:
    case ALU_SET_BE:
    // The builtin ops have register forms only.
    case ALU_MULH:
    case ALU_MULHU:
    case ALU_CLZ:
    case ALU_CTZ:
    case ALU_POPCOUNT:
      return false;
  }
  return is_encodable_imm(*type, *encoded_imm);
}

// Return true if `x <op> imm` can be lowered without loading imm into a
// register: through binary_imm_form, or as movi for ALU_MOV.
static bool binary_op_takes_imm(enum ALUOp op, int imm) {
  enum MachineInstrType type;
  int encoded_imm;
  return op == ALU_MOV || binary_imm_form(op, imm, &type, &encoded_imm);
}

// Emit an ALU operation on src_reg_a and imm with the result in dst_reg.
// The caller must have checked binary_op_takes_imm.
static void emit_binary_imm_op(struct Emitter* e, enum ALUOp op, enum Reg dst_reg, enum Reg src_reg_a, int imm) {
  if (op == ALU_MOV) {
    emit_movi_imm(e, dst_reg, imm);
    return;
  }
  enum MachineInstrType type;
  int encoded_imm;
  if (!binary_imm_form(op, imm, &type, &encoded_imm)) {
    codegen_errorf(e, "ALU op %d has no immediate form that encodes %d; "
                   "expected the operand to be loaded into a register", (int)op, imm);
  }
  emit_alu_rri(e, type, dst_reg, src_reg_a, encoded_imm);
}

// Emit the operation step of the scratch template: the sources are in
// src_reg_a (and src_reg_b), which are their own registers or scratch A/B, and
// the result must be left in dst_reg, which is the destination's register or
// scratch A. dst_reg may equal a source register.
static void emit_scratch_op(struct Emitter* e, const struct AsmInstr* cur,
    enum Reg dst_reg, enum Reg src_reg_a, enum Reg src_reg_b) {
  switch (cur->type) {
    case ASM_VOLATILE_READ:
    case ASM_VOLATILE_WRITE:
      // A plain copy; the opcode stays distinct only so earlier passes keep the access.
      if (dst_reg != src_reg_a) {
        emit_reg2(e, MACHINE_MOV, dst_reg, src_reg_a);
      }
      return;
    case ASM_UNARY:
      switch (cur->instr.asm_unary.op) {
        case COMPLEMENT:
          emit_reg2(e, MACHINE_NOT, dst_reg, src_reg_a);
          return;
        case NEGATE:
          emit_alu_rrr(e, MACHINE_SUB, dst_reg, R0, src_reg_a);
          return;
        case UNARY_PLUS:
          if (dst_reg != src_reg_a) {
            emit_reg2(e, MACHINE_MOV, dst_reg, src_reg_a);
          }
          return;
        default:
          codegen_errorf(e, "unsupported unary op %d; expected COMPLEMENT, NEGATE, or UNARY_PLUS",
                         (int)cur->instr.asm_unary.op);
      }
      return;
    case ASM_BINARY:
      emit_binary_reg_op(e, cur->instr.asm_binary.alu_op, dst_reg, src_reg_a, src_reg_b);
      return;
    case ASM_PUSH:
      // Always a whole word: a Push fills one stack slot (see AsmPush).
      emit_reg1(e, MACHINE_PUSH, src_reg_a);
      return;
    case ASM_INDIRECT_CALL:
      emit_reg2(e, MACHINE_BRA, RA, src_reg_a);
      return;
    case ASM_TAIL_CALL_INDIRECT:
      // The target must sit in scratch A while the frame is torn down: a
      // BP-relative source was already loaded there, and a target allocated
      // to a callee-saved register would be overwritten when the epilogue
      // restores the caller's value. The epilogue leaves scratch A alone.
      if (src_reg_a != kScratchRegA) {
        emit_reg2(e, MACHINE_MOV, kScratchRegA, src_reg_a);
      }
      emit_function_epilogue(e);
      emit_reg2(e, MACHINE_BRA, R0, kScratchRegA);
      return;
    case ASM_TRUNC:
      if (cur->instr.asm_trunc.size == 1) {
        emit_reg2(e, MACHINE_TNCB, dst_reg, src_reg_a);
      } else if (cur->instr.asm_trunc.size == 2) {
        emit_reg2(e, MACHINE_TNCD, dst_reg, src_reg_a);
      } else {
        codegen_errorf(e, "unsupported truncation size %d; expected 1 or 2",
                       (int)cur->instr.asm_trunc.size);
      }
      return;
    case ASM_EXTEND:
      if (cur->instr.asm_extend.size == 1) {
        emit_reg2(e, MACHINE_SXTB, dst_reg, src_reg_a);
      } else if (cur->instr.asm_extend.size == 2) {
        emit_reg2(e, MACHINE_SXTD, dst_reg, src_reg_a);
      } else {
        codegen_errorf(e, "unsupported extend size %d; expected 1 or 2",
                       (int)cur->instr.asm_extend.size);
      }
      return;
    case ASM_LOAD:
    case ASM_VOLATILE_LOAD: {
      const struct AsmLoad* load = cur->type == ASM_VOLATILE_LOAD
          ? &cur->instr.asm_volatile_load
          : &cur->instr.asm_load;
      // Load through the pointer in src_reg_a into dst_reg. The pointer must
      // survive until the address is formed, so it is the register to keep
      // (when it is an allocated register, keeping it is a no-op).
      emit_load_base(e, load_op(e, load->type, MEM_BASE_OFFSET), dst_reg, src_reg_a,
                     load->offset, src_reg_a);
      return;
    }
    case ASM_STORE:
    case ASM_VOLATILE_STORE: {
      // The slot order puts the value first (src_reg_a) and the pointer second (src_reg_b).
      const struct AsmStore* store = cur->type == ASM_VOLATILE_STORE
          ? &cur->instr.asm_volatile_store
          : &cur->instr.asm_store;
      // lower_store sends only offsets the immediate field holds here, so
      // the store never needs an address temporary.
      emit_mem_base(e, store_op(e, store->type, MEM_BASE_OFFSET), src_reg_a, src_reg_b, store->offset);
      return;
    }
    default:
      codegen_errorf(e, "ASM instruction type %d has no scratch-template lowering", (int)cur->type);
  }
}

// Lower an instruction through the scratch template: put each operand it reads
// in a register (a Reg operand is used where it is; others are loaded into
// scratch A, then B), compute into the destination's register when it is one
// (else scratch A), then write that register to the destination if needed.
static void lower_via_scratch(struct Emitter* e, struct AsmInstr* cur) {
  struct OperandSlots slots = asm_operand_slots(cur);
  struct Operand* dst = NULL;
  size_t loaded = 0;

  bool use_imm = false;
  int imm = 0;

  enum Reg dst_reg = kScratchRegA;
  enum Reg src_reg_a = kScratchRegA;
  enum Reg src_reg_b = kScratchRegB;

  for (size_t i = 0; i < slots.count; i++) {
    struct Operand* opr = *slots.slot[i].field;
    if (slots.slot[i].role == OPERAND_DEF) {
      dst = opr;
      if (opr->type == OPERAND_REG) {
        dst_reg = opr->op.reg.reg;
      }
    } else if (
      i == 2 && 
      slots.slot[i].role == OPERAND_USE &&
      cur->type == ASM_BINARY &&
      opr->type == OPERAND_LIT &&
      binary_op_takes_imm(cur->instr.asm_binary.alu_op, opr->op.lit.value)) {
      // skip loading, and let the immediate be used directly in the instruction
      use_imm = true;
      imm = opr->op.lit.value;
    } else if (loaded == 0) {
      src_reg_a = load_operand(e, opr, kScratchRegA, R0);
      loaded++;
    } else {
      src_reg_b = load_operand(e, opr, kScratchRegB, src_reg_a);
      loaded++;
    }
  }

  if (use_imm) {
    emit_binary_imm_op(e, cur->instr.asm_binary.alu_op, dst_reg, src_reg_a, imm);
  } else {
    emit_scratch_op(e, cur, dst_reg, src_reg_a, src_reg_b);
  }

  if (dst != NULL) {
    store_operand(e, dst, dst_reg);
  }
}

// Lower a Store or VolatileStore. An offset the absolute-addressing field can
// hold uses the scratch template. A far offset would leave the value, the
// pointer, and the materialized offset live at once, so this path instead
// folds the offset into the pointer before the value is loaded:
//   A = ptr + offset (via B); B = value; store B -> [A, 0]
// which needs only the two scratch registers. A pointer or value already in a
// register is read where it is instead of being copied into A or B.
static void lower_store(struct Emitter* e, struct AsmInstr* cur) {
  const struct AsmStore* store = cur->type == ASM_VOLATILE_STORE
      ? &cur->instr.asm_volatile_store
      : &cur->instr.asm_store;
  enum MachineInstrType type = store_op(e, store->type, MEM_BASE_OFFSET);
  if (is_encodable_imm(type, store->offset)) {
    lower_via_scratch(e, cur);
    return;
  }
  // The address is formed in scratch A rather than in the pointer's own
  // register, which may be an allocated register that stays live.
  enum Reg ptr_reg = load_operand(e, store->dst, kScratchRegA, R0);
  emit_movi_imm(e, kScratchRegB, store->offset);
  emit_alu_rrr(e, MACHINE_ADD, kScratchRegA, ptr_reg, kScratchRegB);
  enum Reg value_reg = load_operand(e, store->src, kScratchRegB, kScratchRegA);
  emit_mem_base(e, type, value_reg, kScratchRegA, 0);
}

// Lower an atomic exchange or fetch-add to its instruction (docs/ISA.md,
// "Atomics"):
//   swpa rA, rC, [rB, i]    rA = word at rB + i, then word = rC
//   fada rA, rC, [rB, i]    rA = word at rB + i, then word = word + rC
// An operand that has a register is used where it is; the others go through
// the scratch registers: the address in A, the value in B, and the result in
// A when the destination is in memory. An offset the 12-bit field cannot hold
// is added to the address first, as in lower_store.
//
// rA may be the same register as rB or rC. Register allocation gives the
// result the register of an operand that is not used afterwards, as in
// `old = __atomic_exchange_n(&word, old)`, and here the result and the address
// can both be scratch A. That is right only if the instruction reads rB and rC
// before it writes rA. docs/ISA.md does not say so. Both emulators and the
// Verilog pipeline do, and the pipeline has tests for it (atomic_swap_alias.s
// and atomic_fadd_alias.s in Dioptase-Pipe-Full).
//
// rA is never r0. An unused result goes to scratch A instead (builtin_to_asm
// in asm_gen.c), because docs/ISA.md does not say either what an atomic
// instruction does when rA is r0.
static void lower_atomic(struct Emitter* e, const struct AsmBuiltin* builtin) {
  enum MachineInstrType type =
      builtin->op == TAC_ATOMIC_EXCHANGE ? MACHINE_SWPA : MACHINE_FADA;
  enum Reg addr_reg = load_operand(e, builtin->addr, kScratchRegA, R0);
  int offset = builtin->offset;
  if (!is_encodable_imm(type, offset)) {
    emit_movi_imm(e, kScratchRegB, offset);
    emit_alu_rrr(e, MACHINE_ADD, kScratchRegA, addr_reg, kScratchRegB);
    addr_reg = kScratchRegA;
    offset = 0;
  }
  enum Reg value_reg = load_operand(e, builtin->value, kScratchRegB, addr_reg);
  enum Reg dst_reg =
      builtin->dst->type == OPERAND_REG ? builtin->dst->op.reg.reg : kScratchRegA;

  struct MachineInstr* instr = emit(e, type);
  instr->instr.atomic.ra = dst_reg;
  instr->instr.atomic.rc = value_reg;
  instr->instr.atomic.rb = addr_reg;
  instr->instr.atomic.imm = offset;

  store_operand(e, builtin->dst, dst_reg);
}

// `crmv rA, crN` or `crmv crN, rB`, by type.
static void emit_control(struct Emitter* e, enum MachineInstrType type, enum Reg reg, int cr) {
  struct MachineInstr* instr = emit(e, type);
  instr->instr.control.reg = reg;
  instr->instr.control.cr = cr;
}

// Lower a builtin to its instruction. For the privileged ones (docs/ISA.md,
// "Privileged Instructions") an operand that has a register is used where it
// is and the others go through the scratch registers: an address or a lone
// value in A, the entry of a tlbw in B, and a result in A when the
// destination is in memory. A zero is read from r0, so `crmv cr3, r0` turns
// the interrupts off.
//
// `tlbr rA, rB` may name one register twice, as the assembly routine this
// replaces did (`tlbr r1, r1`).
//
// In `crmv rA, r31` and `crmv r31, rB`, r31 is the register itself. Everywhere
// else in kernel code the name stands for cr8, the kernel's stack pointer, so
// these two do not touch the stack this function runs on (docs/ISA.md: "The
// crmv instruction always accesses the architectural r31").
static void lower_builtin(struct Emitter* e, const struct AsmBuiltin* builtin) {
  // The register a result is produced in before store_operand moves it home.
  enum Reg dst_reg = builtin->dst != NULL && builtin->dst->type == OPERAND_REG
                         ? builtin->dst->op.reg.reg
                         : kScratchRegA;
  switch (builtin->op) {
    case TAC_ATOMIC_EXCHANGE:
    case TAC_ATOMIC_FETCH_ADD:
      lower_atomic(e, builtin);
      return;
    case TAC_CR_READ:
      emit_control(e, MACHINE_CRMV_FROM_CR, dst_reg, builtin->number);
      store_operand(e, builtin->dst, dst_reg);
      return;
    case TAC_CR_WRITE:
      emit_control(e, MACHINE_CRMV_TO_CR, load_operand(e, builtin->value, kScratchRegA, R0),
                   builtin->number);
      return;
    case TAC_R31_READ:
      emit_reg2(e, MACHINE_CRMV, dst_reg, R31);
      store_operand(e, builtin->dst, dst_reg);
      return;
    case TAC_R31_WRITE:
      emit_reg2(e, MACHINE_CRMV, R31, load_operand(e, builtin->value, kScratchRegA, R0));
      return;
    case TAC_TLB_READ:
      emit_reg2(e, MACHINE_TLBR, dst_reg, load_operand(e, builtin->addr, kScratchRegA, R0));
      store_operand(e, builtin->dst, dst_reg);
      return;
    case TAC_TLB_WRITE: {
      enum Reg addr_reg = load_operand(e, builtin->addr, kScratchRegA, R0);
      enum Reg entry_reg = load_operand(e, builtin->value, kScratchRegB, addr_reg);
      emit_reg2(e, MACHINE_TLBW, entry_reg, addr_reg);
      return;
    }
    case TAC_TLB_INVALIDATE:
      emit_reg1(e, MACHINE_TLBI, load_operand(e, builtin->addr, kScratchRegA, R0));
      return;
    case TAC_TLB_CLEAR:
      emit(e, MACHINE_TLBC);
      return;
    case TAC_IPI:
      emit_target(e, MACHINE_IPI, NULL, builtin->number);
      return;
    case TAC_MODE_SLEEP:
      emit(e, MACHINE_MODE_SLEEP);
      return;
    case TAC_MODE_HALT:
      emit(e, MACHINE_MODE_HALT);
      return;
    case TAC_ATOMIC_LOAD:
    case TAC_ATOMIC_STORE:
      // A volatile load or store by now (builtin_to_asm in asm_gen.c).
      break;
  }
  codegen_errorf(e, "builtin operation %d (%s) has no machine instruction of its own; "
                 "instruction selection should have chosen a load or store for it",
                 (int)builtin->op, tac_builtin_op_name(builtin->op));
}

// Return whether a and b are the same frame slot or the same static location.
static bool same_memory(const struct Operand* a, const struct Operand* b) {
  if (a->type == OPERAND_MEMORY && b->type == OPERAND_MEMORY) {
    return a->op.memory.base == b->op.memory.base && a->op.memory.offset == b->op.memory.offset;
  }
  if (a->type == OPERAND_DATA && b->type == OPERAND_DATA) {
    return a->op.data.offset == b->op.data.offset &&
           compare_slice_to_slice(a->op.data.label, b->op.data.label);
  }
  return false;
}

// Lower a truncation to `size` bytes. Into a register it is one tncb or tncd.
// A destination in memory that is exactly `size` bytes wide needs neither:
// the narrow store keeps only those bytes, and lb/ld read them back
// zero-extended. So a register source is stored as it is, and truncating
// such a slot onto itself emits nothing. That second case is the fixup
// instruction selection appends after writing a char or short pseudo
// (asm_gen.h, "Narrow values") when the pseudo has no register. Every other
// shape goes through the scratch template.
static void lower_trunc(struct Emitter* e, struct AsmInstr* cur) {
  const struct AsmTrunc* trunc = &cur->instr.asm_trunc;
  const struct Operand* dst = trunc->dst;
  const struct Operand* src = trunc->src;
  bool dst_in_memory = dst->type == OPERAND_MEMORY || dst->type == OPERAND_DATA;
  if (dst_in_memory && asm_type_size(dst->asm_type) == trunc->size) {
    if (same_memory(dst, src)) {
      return;
    }
    if (src->type == OPERAND_REG) {
      store_operand(e, dst, src->op.reg.reg);
      return;
    }
  }
  lower_via_scratch(e, cur);
}

// Call the function at a label, leaving the return address in ra.
//
// The assembler's `call` is three instructions and reaches any address
// (Dioptase-Assembler/docs/syntax.md, `call`). A near call is two:
//   adpc ra, 4    ra = the address of this instruction + 4 + 4, which is the
//                 instruction after the jump (docs/ISA.md, "adpc")
//   jmp target    an immediate branch (docs/ISA.md, "Immediate Branches")
// The jump reaches +-8 MiB, like every other jump and tail call emitted here,
// and the assembler rejects a target that is farther away. No register holds
// the target, so nothing depends on what a register branch does when its link
// and target registers are the same, which docs/ISA.md does not say.
static void lower_call(struct Emitter* e, struct Slice* target) {
  if (!e->near_calls) {
    emit_target(e, MACHINE_CALL, target, 0);
    return;
  }
  struct MachineInstr* link = emit(e, MACHINE_ADPC);
  link->instr.movi.ra = RA;
  link->instr.movi.imm = kInstrBytes;
  emit_target(e, MACHINE_JMP, target, 0);
}

// Lower one ASM instruction to machine instructions.
static void lower_instr(struct Emitter* e, struct AsmInstr* cur) {
  e->cur = cur;
  switch (cur->type) {
    case ASM_MOV:
      lower_mov(e, &cur->instr.asm_mov);
      break;
    case ASM_GET_ADDRESS:
      lower_get_address(e, &cur->instr.asm_get_address);
      break;
    case ASM_LABEL:
      emit_label(e, cur->instr.asm_label.label);
      break;
    case ASM_JUMP:
      // Same +-8 MiB reach as lower_cond_jump.
      emit_target(e, MACHINE_JMP, cur->instr.asm_jump.label, 0);
      break;
    case ASM_COND_JUMP:
      lower_cond_jump(e, &cur->instr.asm_cond_jump);
      break;
    case ASM_CALL:
      lower_call(e, cur->instr.asm_call.label);
      break;
    case ASM_TAIL_CALL:
      emit_function_epilogue(e);
      emit_target(e, MACHINE_JMP, cur->instr.asm_tail_call.label, 0);
      break;
    case ASM_RET:
      emit_function_epilogue(e);
      emit(e, MACHINE_RET);
      break;
    case ASM_BOUNDARY:
      if (cur->instr.asm_boundary.loc != NULL) {
        emit_debug_loc(e, cur->instr.asm_boundary.loc);
      }
      break;
    case ASM_STORE:
    case ASM_VOLATILE_STORE:
      lower_store(e, cur);
      break;
    case ASM_CMOV:
      lower_cmov(e, &cur->instr.asm_cmov);
      break;
    case ASM_CMP:
      emit_compare(e, cur->instr.asm_cmp.src1, cur->instr.asm_cmp.src2);
      break;
    case ASM_TRUNC:
      lower_trunc(e, cur);
      break;
    case ASM_BUILTIN:
      lower_builtin(e, &cur->instr.asm_builtin);
      break;
    case ASM_VOLATILE_READ:
    case ASM_VOLATILE_WRITE:
    case ASM_VOLATILE_LOAD:
    case ASM_UNARY:
    case ASM_BINARY:
    case ASM_PUSH:
    case ASM_INDIRECT_CALL:
    case ASM_TAIL_CALL_INDIRECT:
    case ASM_LOAD:
    case ASM_EXTEND:
      lower_via_scratch(e, cur);
      break;
    default:
      codegen_errorf(e, "unknown ASM instruction type %d", (int)cur->type);
  }
  e->cur = NULL;
}

// ---------------------------------------------------------------------------
// Top-level lowering
// ---------------------------------------------------------------------------

// Find the first source location marker in a function body, or NULL if none.
static const char* find_function_entry_loc(const struct AsmInstr* instrs) {
  for (const struct AsmInstr* cur = instrs; cur != NULL; cur = cur->next) {
    if (cur->type == ASM_BOUNDARY) {
      return cur->instr.asm_boundary.loc;
    }
  }
  return NULL;
}

// Emit a function: optional .global, label, entry line marker, prologue, then the body.
static void lower_function(struct Emitter* e, const struct AsmFunc* func) {
  e->func = func;

  emit(e, MACHINE_NEWLINE);
  if (func->global) {
    emit_target(e, MACHINE_GLOBAL, func->name, 0);
  }
  emit_label(e, func->name);

  // A line marker at the label keeps debugger locations valid at function entry.
  const char* entry_loc = find_function_entry_loc(func->body);
  if (entry_loc != NULL) {
    emit_debug_loc(e, entry_loc);
  }

  emit_function_prologue(e);
  for (struct AsmInstr* cur = func->body; cur != NULL; cur = cur->next) {
    lower_instr(e, cur);
  }

  e->func = NULL;
}

// Emit data directives for a static initializer list. A NULL list is a
// tentative definition and becomes zero-filled storage of the full symbol size.
static void emit_static_data(struct Emitter* e, const struct InitList* init, struct AsmType* type) {
  if (init == NULL) {
    emit_target(e, MACHINE_SPACE, NULL, (int)asm_type_size(type));
    return;
  }

  for (const struct InitList* cur = init; cur != NULL; cur = cur->next) {
    const struct StaticInit* value = cur->value;
    switch (value->int_type) {
      case CHAR_INIT:
      case UCHAR_INIT:
        emit_target(e, MACHINE_FILB, NULL, (int)value->value.num);
        break;
      case SHORT_INIT:
      case USHORT_INIT:
        emit_target(e, MACHINE_FILD, NULL, (int)value->value.num);
        break;
      case INT_INIT:
      case UINT_INIT:
        emit_target(e, MACHINE_FILL, NULL, (int)value->value.num);
        break;
      case POINTER_INIT: {
        // A NULL label is a null pointer constant; emit its numeric value instead.
        struct Slice* label = value->value.pointer;
        emit_target(e, MACHINE_FILL, label, label == NULL ? (int)value->value.num : 0);
        break;
      }
      case LONG_INIT:
      case ULONG_INIT: {
        // 64-bit values are two words, low word first (little-endian).
        uint64_t raw = value->value.num;
        emit_target(e, MACHINE_FILL, NULL, (int32_t)(uint32_t)(raw & 0xFFFFFFFFu));
        emit_target(e, MACHINE_FILL, NULL, (int32_t)(uint32_t)((raw >> 32) & 0xFFFFFFFFu));
        break;
      }
      case ZERO_INIT:
        emit_target(e, MACHINE_SPACE, NULL, (int)value->value.num);
        break;
      case STRING_INIT:
        // One byte per character; padding and the terminator come from ZERO_INIT entries.
        for (size_t i = 0; i < value->value.string->len; i++) {
          emit_target(e, MACHINE_FILB, NULL, (int)(unsigned char)value->value.string->start[i]);
        }
        break;
      default:
        codegen_errorf(e, "unsupported static initializer type %d", (int)value->int_type);
    }
  }
}

// Emit an aligned, labeled static object. Alignment and size come from the ASM
// symbol table entry, which asm_gen must have created for every static object.
static void lower_static_object(struct Emitter* e, struct Slice* name, bool global,
                                const struct InitList* init) {
  struct AsmSymbolEntry* sym_entry = asm_symbol_table_get(asm_symbol_table, name);
  if (sym_entry == NULL) {
    codegen_errorf(e, "static object '%.*s' is missing from the ASM symbol table",
                   (int)name->len, name->start);
  }

  emit_target(e, MACHINE_ALIGN, NULL, (int)asm_type_alignment(sym_entry->type));
  if (global) {
    emit_target(e, MACHINE_GLOBAL, name, 0);
  }
  emit_label(e, name);
  emit_static_data(e, init, sym_entry->type);
}

// Lower one ASM top-level item (function, static object, or directive).
static void lower_top_level(struct Emitter* e, const struct AsmTopLevel* top) {
  switch (top->type) {
    case ASM_FUNC:
      lower_function(e, &top->top.asm_func);
      return;
    case ASM_STATIC_VAR:
      lower_static_object(e, top->top.asm_static_var.name, top->top.asm_static_var.global,
                          top->top.asm_static_var.init_values);
      return;
    case ASM_STATIC_CONST:
      lower_static_object(e, top->top.asm_static_const.name, top->top.asm_static_const.global,
                          top->top.asm_static_const.init_values);
      return;
    case ASM_SECTION:
      emit_target(e, MACHINE_SECTION, top->top.asm_section.name, 0);
      return;
    case ASM_ALIGN:
      emit_target(e, MACHINE_ALIGN, NULL, top->top.asm_align.alignment);
      return;
  }
  codegen_errorf(e, "unknown ASM top-level type %d", (int)top->type);
}

struct MachineProg* prog_to_machine(struct AsmProg* asm_prog, bool near_calls, bool far_data) {
  struct Emitter e = {0};
  e.near_calls = near_calls;
  e.far_data = far_data;
  for (struct AsmTopLevel* top = asm_prog->head; top != NULL; top = top->next) {
    lower_top_level(&e, top);
  }

  struct MachineProg* machine_prog = arena_alloc(sizeof(struct MachineProg));
  machine_prog->head = e.head;
  machine_prog->tail = e.tail;
  return machine_prog;
}
