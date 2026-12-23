#include "builtins.h"
#include "TAC.h"
#include "const_eval.h"
#include "analysis.h"
#include "exit_codes.h"
#include "arena.h"
#include "label_resolution.h"
#include "source_location.h"
#include "unique_name.h"
#include "math.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>

// Defined with call_to_TAC; stmt_to_TAC needs it first to keep builtins out of
// tail-call lowering.
static const struct Builtin* call_builtin(const struct Expr* call);

// Defined with call_to_TAC; statements and `for` loops need it first.
static struct TACInstrList discarded_expr_to_TAC(struct Slice* func_name, struct Expr* expr);

static int tac_temp_counter = 0;
static int tac_label_counter = 0;

static bool debug_info_enabled = 0;
static bool tail_calls_enabled = false;
static size_t active_cleanup_count = 0;

// Count cleanup handlers whose declarations have been lowered in the current scope.
static void note_cleanup_declaration(const struct VariableDclr* declaration) {
  if (declaration != NULL && declaration->attributes.cleanup_func != NULL) {
    active_cleanup_count++;
  }
}

struct IdentAttr kLocalAttrs = {LOCAL_ATTR, true, NONE, {NO_INIT, NULL}};

// Lower a compound array initializer into TAC CopyToOffset instructions.
// Returns TAC instructions for array initialization.
static struct TACInstrList array_init_to_TAC(struct Slice* func_name, struct Slice* var_name,
    struct InitializerList* inits, struct Type* type, size_t offset);
static struct TACInstrList string_init_to_TAC(struct Slice* func_name, struct Slice* var_name,
    struct StringExpr* str_expr, struct Type* type, size_t offset);
static struct TACInstrList struct_init_to_TAC(struct Slice* func_name, struct Slice* base,
    struct InitializerList* inits, struct Type* type, size_t offset);
static int init_offset_to_int(size_t offset, const char* loc);

// Choose a source location pointer for a declaration.
// dclr is the declaration to describe (may be NULL).
// Returns a source pointer suitable for debug line markers.
static const char* declaration_loc(const struct Declaration* dclr) {
  if (dclr == NULL) {
    return NULL;
  }
  if (dclr->type == VAR_DCLR) {
    const struct VariableDclr* var_dclr = &dclr->dclr.var_dclr;
    if (var_dclr->init != NULL && var_dclr->init->loc != NULL) {
      return var_dclr->init->loc;
    }
    if (var_dclr->source_name != NULL && var_dclr->source_name->start != NULL) {
      return var_dclr->source_name->start;
    }
  }
  return NULL;
}

// Print a TAC error with optional source location context and exit.
// loc may be NULL; fmt is a printf-style format.
// Source context must be initialized for locations.
ANALYSIS_NORETURN static void tac_error_at(const char* loc, const char* fmt, ...) {
  struct SourceLocation where = source_location_from_ptr(loc);
  const char* filename = source_filename_for_ptr(loc);
  if (where.line == 0) {
    printf("TAC Error: ");
  } else {
    printf("TAC Error at %s:%zu:%zu: ", filename, where.line, where.column);
  }
  va_list args;
  va_start(args, fmt);
  vprintf(fmt, args);
  va_end(args);
  printf("\n");
  exit(BCC_EXIT_INTERNAL);
}

// Allocate a zeroed, unlinked TAC instruction node of the given kind.
// Callers fill the variant fields; the arena does not zero memory itself.
struct TACInstr* tac_instr_create(enum TACInstrType type) {
  struct TACInstr* instr = (struct TACInstr*)arena_alloc(sizeof(struct TACInstr));
  memset(instr, 0, sizeof(*instr));
  instr->type = type;
  return instr;
}

// Append a Val-field operand to an operand list.
static void add_val_operand(struct TACOperands* ops, struct Val** field, enum TACOperandRole role) {
  struct TACOperand* op = &ops->op[ops->count++];
  memset(op, 0, sizeof(*op));
  op->kind = TAC_OPERAND_VAL;
  op->role = role;
  op->val = field;
}

// Append a call's argument array (always read) to an operand list.
static void add_args_operand(struct TACOperands* ops, struct Val** field, size_t num_args) {
  struct TACOperand* op = &ops->op[ops->count++];
  memset(op, 0, sizeof(*op));
  op->kind = TAC_OPERAND_ARGS;
  op->role = TAC_USE;
  op->args = field;
  op->num_args = num_args;
}

// Append a directly named variable to an operand list.
static void add_name_operand(struct TACOperands* ops, struct Slice** field, enum TACOperandRole role) {
  struct TACOperand* op = &ops->op[ops->count++];
  memset(op, 0, sizeof(*op));
  op->kind = TAC_OPERAND_NAME;
  op->role = role;
  op->name = field;
}

struct TACOperands tac_instr_operands(struct TACInstr* instr) {
  struct TACOperands ops = { .count = 0 };
  union TACInstrVariant* in = &instr->instr;
  switch (instr->type) {
    case TACRETURN:
      add_val_operand(&ops, &in->tac_return.src, TAC_USE);
      break;
    case TACUNARY:
      add_val_operand(&ops, &in->tac_unary.dst, TAC_DEF);
      add_val_operand(&ops, &in->tac_unary.src, TAC_USE);
      break;
    case TACBINARY:
      add_val_operand(&ops, &in->tac_binary.dst, TAC_DEF);
      add_val_operand(&ops, &in->tac_binary.src1, TAC_USE);
      add_val_operand(&ops, &in->tac_binary.src2, TAC_USE);
      break;
    case TACCOND_JUMP:
      add_val_operand(&ops, &in->tac_cond_jump.src1, TAC_USE);
      add_val_operand(&ops, &in->tac_cond_jump.src2, TAC_USE);
      break;
    case TACCOPY:
    case TACVOLATILE_READ:
    case TACVOLATILE_WRITE:
      add_val_operand(&ops, &in->tac_copy.dst, TAC_DEF);
      add_val_operand(&ops, &in->tac_copy.src, TAC_USE);
      break;
    case TACCALL:
      add_val_operand(&ops, &in->tac_call.dst, TAC_DEF);
      add_args_operand(&ops, &in->tac_call.args, in->tac_call.num_args);
      break;
    case TACCALL_INDIRECT:
      add_val_operand(&ops, &in->tac_call_indirect.func, TAC_USE);
      add_val_operand(&ops, &in->tac_call_indirect.dst, TAC_DEF);
      add_args_operand(&ops, &in->tac_call_indirect.args, in->tac_call_indirect.num_args);
      break;
    case TACTAIL_CALL:
      add_args_operand(&ops, &in->tac_tail_call.args, in->tac_tail_call.num_args);
      break;
    case TACTAIL_CALL_INDIRECT:
      add_val_operand(&ops, &in->tac_tail_call_indirect.func, TAC_USE);
      add_args_operand(&ops, &in->tac_tail_call_indirect.args, in->tac_tail_call_indirect.num_args);
      break;
    case TACGET_ADDRESS:
      add_val_operand(&ops, &in->tac_get_address.dst, TAC_DEF);
      add_val_operand(&ops, &in->tac_get_address.src, TAC_ADDRESS);
      break;
    case TACLOAD:
    case TACVOLATILE_LOAD:
      add_val_operand(&ops, &in->tac_load.dst, TAC_DEF);
      add_val_operand(&ops, &in->tac_load.src_ptr, TAC_USE);
      break;
    case TACSTORE:
    case TACVOLATILE_STORE:
      add_val_operand(&ops, &in->tac_store.dst_ptr, TAC_USE);
      add_val_operand(&ops, &in->tac_store.src, TAC_USE);
      break;
    case TACCOPY_TO_OFFSET:
    case TACVOLATILE_COPY_TO_OFFSET:
      add_name_operand(&ops, &in->tac_copy_to_offset.dst, TAC_PARTIAL_DEF);
      add_val_operand(&ops, &in->tac_copy_to_offset.src, TAC_USE);
      break;
    case TACCOPY_FROM_OFFSET:
    case TACVOLATILE_COPY_FROM_OFFSET:
      add_val_operand(&ops, &in->tac_copy_from_offset.dst, TAC_DEF);
      add_name_operand(&ops, &in->tac_copy_from_offset.src, TAC_USE);
      break;
    case TACTRUNC:
      add_val_operand(&ops, &in->tac_trunc.dst, TAC_DEF);
      add_val_operand(&ops, &in->tac_trunc.src, TAC_USE);
      break;
    case TACEXTEND:
      add_val_operand(&ops, &in->tac_extend.dst, TAC_DEF);
      add_val_operand(&ops, &in->tac_extend.src, TAC_USE);
      break;
    case TACBUILTIN:
      // dst and value may be NULL (struct TACBuiltin).
      add_val_operand(&ops, &in->tac_builtin.dst, TAC_DEF);
      add_val_operand(&ops, &in->tac_builtin.addr, TAC_USE);
      add_val_operand(&ops, &in->tac_builtin.value, TAC_USE);
      break;
    case TACJUMP:
    case TACLABEL:
    case TACBOUNDARY:
      break;
  }
  return ops;
}

const char* tac_builtin_op_name(enum TACBuiltinOp op) {
  switch (op) {
    case TAC_ATOMIC_EXCHANGE:
      return "AtomicExchange";
    case TAC_ATOMIC_FETCH_ADD:
      return "AtomicFetchAdd";
    case TAC_ATOMIC_LOAD:
      return "AtomicLoad";
    case TAC_ATOMIC_STORE:
      return "AtomicStore";
    case TAC_CR_READ:
      return "CrRead";
    case TAC_CR_WRITE:
      return "CrWrite";
    case TAC_R31_READ:
      return "R31Read";
    case TAC_R31_WRITE:
      return "R31Write";
    case TAC_TLB_READ:
      return "TlbRead";
    case TAC_TLB_WRITE:
      return "TlbWrite";
    case TAC_TLB_INVALIDATE:
      return "TlbInvalidate";
    case TAC_TLB_CLEAR:
      return "TlbClear";
    case TAC_IPI:
      return "Ipi";
    case TAC_MODE_SLEEP:
      return "ModeSleep";
    case TAC_MODE_HALT:
      return "ModeHalt";
  }
  return "Builtin?";
}

bool tac_builtin_has_result(enum TACBuiltinOp op) {
  switch (op) {
    case TAC_ATOMIC_EXCHANGE:
    case TAC_ATOMIC_FETCH_ADD:
    case TAC_ATOMIC_LOAD:
    case TAC_CR_READ:
    case TAC_R31_READ:
    case TAC_TLB_READ:
      return true;
    case TAC_ATOMIC_STORE:
    case TAC_CR_WRITE:
    case TAC_R31_WRITE:
    case TAC_TLB_WRITE:
    case TAC_TLB_INVALIDATE:
    case TAC_TLB_CLEAR:
    case TAC_IPI:
    case TAC_MODE_SLEEP:
    case TAC_MODE_HALT:
      return false;
  }
  return false;
}

bool tac_builtin_is_pure_read(enum TACBuiltinOp op) {
  switch (op) {
    case TAC_CR_READ:
    case TAC_R31_READ:
    case TAC_TLB_READ:
      return true;
    // An atomic load is not in this list: it stands for an access the
    // program asked for by name, like a volatile read, and it stays.
    case TAC_ATOMIC_LOAD:
    case TAC_ATOMIC_EXCHANGE:
    case TAC_ATOMIC_FETCH_ADD:
    case TAC_ATOMIC_STORE:
    case TAC_CR_WRITE:
    case TAC_R31_WRITE:
    case TAC_TLB_WRITE:
    case TAC_TLB_INVALIDATE:
    case TAC_TLB_CLEAR:
    case TAC_IPI:
    case TAC_MODE_SLEEP:
    case TAC_MODE_HALT:
      return false;
  }
  return false;
}

// Build a one-element list, or an empty list if instr is NULL.
struct TACInstrList tac_instr_list(struct TACInstr* instr) {
  struct TACInstrList list;
  list.head = instr;
  list.last = instr;
  return list;
}

// Allocate a shallow copy of an instruction without retaining its list link.
// Operand and other payload pointers remain shared with the source instruction.
struct TACInstr* copy_instr(const struct TACInstr* instr) {
  struct TACInstr* copy = (struct TACInstr*)arena_alloc(sizeof(struct TACInstr));
  *copy = *instr;
  copy->next = NULL;
  return copy;
}

// Copy a TAC instruction list while giving the result independent list links.
// Instruction payload pointers remain shared with the source list.
struct TACInstrList copy_instr_list(struct TACInstrList instrs) {
  struct TACInstrList copy = tac_instr_list(NULL);
  for (const struct TACInstr* instr = instrs.head;
       instr != NULL;
       instr = instr->next) {
    concat_TAC_instrs(&copy, tac_instr_list(copy_instr(instr)));
  }
  return copy;
}

// Provide canonical scalar types for TAC constants.
// Returns a stable Type pointer for the requested kind.
static struct Type* tac_builtin_type(enum TypeType kind) {
  static struct Type char_type = {CHAR_TYPE};
  static struct Type short_type = {SHORT_TYPE};
  static struct Type ushort_type = {USHORT_TYPE};
  static struct Type int_type = {INT_TYPE};
  static struct Type uint_type = {UINT_TYPE};
  static struct Type long_type = {LONG_TYPE};
  static struct Type ulong_type = {ULONG_TYPE};
  static struct Type pointer_type = {POINTER_TYPE};

  switch (kind) {
    case CHAR_TYPE:
      return &char_type;
    case SHORT_TYPE:
      return &short_type;
    case USHORT_TYPE:
      return &ushort_type;
    case INT_TYPE:
      return &int_type;
    case POINTER_TYPE:
      return &pointer_type;
    case UINT_TYPE:
      return &uint_type;
    case LONG_TYPE:
      return &long_type;
    case ULONG_TYPE:
      return &ulong_type;
    default:
      tac_error_at(NULL, "unsupported builtin type kind in tac_builtin_type");
      exit(BCC_EXIT_INTERNAL);
  }
}

// Allocate a constant TAC value.
// Returns a Val tagged as CONSTANT.
struct Val* tac_make_const(uint64_t value, struct Type* type) {
  struct Val* val = (struct Val*)arena_alloc(sizeof(struct Val));
  val->val_type = CONSTANT;
  val->val.const_value = value;
  val->type = type;
  return val;
}

// Return true when type carries a volatile qualifier.
static bool type_is_volatile(const struct Type* type) {
  return type != NULL && type->is_volatile;
}

// Return type with volatile applied. Qualifiers on an array apply to its elements.
static struct Type* type_with_volatile(struct Type* type) {
  if (type == NULL) {
    return NULL;
  }
  if (type->type == ARRAY_TYPE) {
    struct Type* element = type_with_volatile(type->type_data.array_type.element_type);
    if (element == type->type_data.array_type.element_type) {
      return type;
    }
    struct Type* copy = alloc_type(ARRAY_TYPE);
    copy->type_data.array_type.size = type->type_data.array_type.size;
    copy->type_data.array_type.element_type = element;
    return copy;
  }
  if (type->is_volatile) {
    return type;
  }
  struct Type* copy = alloc_type(type->type);
  *copy = *type;
  copy->is_volatile = true;
  return copy;
}

// Return true when val names a declared volatile object, not a temporary.
static bool val_is_volatile_var(const struct Val* val) {
  if (val == NULL || val->val_type != VARIABLE || val->val.var_name == NULL ||
      !type_is_volatile(val->type) || global_symbol_table == NULL) {
    return false;
  }
  struct SymbolEntry* entry = symbol_table_get(global_symbol_table, val->val.var_name);
  return entry != NULL && entry->type != NULL && entry->type->is_volatile;
}

// ---------------------------------------------------------------------------
// TAC instruction builders
// ---------------------------------------------------------------------------

// Append one instruction to a list under construction.
static void tac_emit(struct TACInstrList* list, struct TACInstr* instr) {
  concat_TAC_instrs(list, tac_instr_list(instr));
}

// Copy-shaped instruction: TACCOPY, TACVOLATILE_READ, or TACVOLATILE_WRITE,
// which all use the tac_copy payload.
static struct TACInstr* tac_copy_of(enum TACInstrType kind, struct Val* dst, struct Val* src) {
  struct TACInstr* instr = tac_instr_create(kind);
  instr->instr.tac_copy.dst = dst;
  instr->instr.tac_copy.src = src;
  return instr;
}

bool alu_op_is_set(enum ALUOp op) {
  return op >= ALU_SET_E && op <= ALU_SET_BE;
}

enum ALUOp alu_set_op(enum TACCondition cond) {
  return (enum ALUOp)(ALU_SET_E + (cond - CondE));
}

enum TACCondition alu_set_condition(enum ALUOp op) {
  return (enum TACCondition)(CondE + (op - ALU_SET_E));
}

static struct TACInstr* tac_binary_of(enum ALUOp op, struct Val* dst,
                                      struct Val* src1, struct Val* src2) {
  struct TACInstr* instr = tac_instr_create(TACBINARY);
  instr->instr.tac_binary.alu_op = op;
  instr->instr.tac_binary.dst = dst;
  instr->instr.tac_binary.src1 = src1;
  instr->instr.tac_binary.src2 = src2;
  return instr;
}

static struct TACInstr* tac_unary_of(enum UnOp op, struct Val* dst, struct Val* src) {
  struct TACInstr* instr = tac_instr_create(TACUNARY);
  instr->instr.tac_unary.op = op;
  instr->instr.tac_unary.dst = dst;
  instr->instr.tac_unary.src = src;
  return instr;
}

// Jump to label when `src1 <cond> src2` holds.
static struct TACInstr* tac_cond_jump_of(enum TACCondition cond, struct Val* src1,
                                         struct Val* src2, struct Slice* label) {
  struct TACInstr* instr = tac_instr_create(TACCOND_JUMP);
  instr->instr.tac_cond_jump.condition = cond;
  instr->instr.tac_cond_jump.src1 = src1;
  instr->instr.tac_cond_jump.src2 = src2;
  instr->instr.tac_cond_jump.label = label;
  return instr;
}

static struct TACInstr* tac_jump_to(struct Slice* label) {
  struct TACInstr* instr = tac_instr_create(TACJUMP);
  instr->instr.tac_jump.label = label;
  return instr;
}

static struct TACInstr* tac_label_at(struct Slice* label) {
  struct TACInstr* instr = tac_instr_create(TACLABEL);
  instr->instr.tac_label.label = label;
  return instr;
}

// Allocate a variable TAC value referencing an existing name.
// name is a Slice that must outlive the TAC; type is the variable type.
// Returns a Val tagged as VARIABLE.
// The Slice points to stable memory (arena or source).
struct Val* tac_make_var(struct Slice* name, struct Type* type) {
  struct Val* val = (struct Val*)arena_alloc(sizeof(struct Val));
  val->val_type = VARIABLE;
  val->val.var_name = name;
  val->type = type;
  return val;
}

// Copy a Val payload into a pre-allocated destination.
// dst must be non-NULL; src must be non-NULL.
// dst receives a shallow copy of src.
void tac_copy_val(struct Val* dst, const struct Val* src) {
  if (dst == NULL || src == NULL) {
    return;
  }
  *dst = *src;
}

// Allocate a shallow copy of a TAC value in the active arena.
// The type and variable-name pointers remain shared with src.
struct Val* copy_val(const struct Val* src) {
  if (src == NULL) {
    return NULL;
  }
  struct Val* copy = (struct Val*)arena_alloc(sizeof(struct Val));
  tac_copy_val(copy, src);
  return copy;
}

// Build a unique TAC label under the current function name.
// Returns a new Slice for the label name.
// Uses a monotonically increasing counter.
struct Slice* tac_make_label(struct Slice* func_name, const char* suffix) {
  size_t suffix_len = 0;
  while (suffix[suffix_len] != '\0') {
    suffix_len++;
  }
  unsigned id_len = counter_len(tac_label_counter);
  size_t new_len = func_name->len + 1 + suffix_len + 1 + id_len;

  char* new_str = (char*)arena_alloc(new_len);
  for (size_t i = 0; i < func_name->len; i++) {
    new_str[i] = func_name->start[i];
  }
  new_str[func_name->len] = '.';
  for (size_t i = 0; i < suffix_len; i++) {
    new_str[func_name->len + 1 + i] = suffix[i];
  }
  new_str[func_name->len + 1 + suffix_len] = '.';

  int id = tac_label_counter;
  for (unsigned i = 0; i < id_len; i++) {
    new_str[new_len - 1 - i] = '0' + (id % 10);
    id /= 10;
  }

  tac_label_counter++;

  struct Slice* unique_label = (struct Slice*)arena_alloc(sizeof(struct Slice));
  unique_label->start = new_str;
  unique_label->len = new_len;

  return unique_label;
}

// Identify relational binary operators that yield boolean results.
// Returns true if op is a relational comparison.
static bool is_relational_op(enum BinOp op) {
  switch (op) {
    case BOOL_EQ:
    case BOOL_NEQ:
    case BOOL_LE:
    case BOOL_LEQ:
    case BOOL_GE:
    case BOOL_GEQ:
      return true;
    default:
      return false;
  }
}

// Identify compound-assignment operators.
// Returns true for +=, -=, etc.
static bool is_compound_op(enum BinOp op) {
  switch (op) {
    case PLUS_EQ_OP:
    case MINUS_EQ_OP:
    case MUL_EQ_OP:
    case DIV_EQ_OP:
    case MOD_EQ_OP:
    case AND_EQ_OP:
    case OR_EQ_OP:
    case XOR_EQ_OP:
    case SHL_EQ_OP:
    case SHR_EQ_OP:
      return true;
    default:
      return false;
  }
}

// Map a compound-assignment operator to its binary operator.
// op must satisfy is_compound_op(op).
// Returns the underlying arithmetic/bitwise operator.
// Caller must validate op.
static enum BinOp compound_to_binop(enum BinOp op) {
  switch (op) {
    case PLUS_EQ_OP:
      return ADD_OP;
    case MINUS_EQ_OP:
      return SUB_OP;
    case MUL_EQ_OP:
      return MUL_OP;
    case DIV_EQ_OP:
      return DIV_OP;
    case MOD_EQ_OP:
      return MOD_OP;
    case AND_EQ_OP:
      return BIT_AND;
    case OR_EQ_OP:
      return BIT_OR;
    case XOR_EQ_OP:
      return BIT_XOR;
    case SHL_EQ_OP:
      return BIT_SHL;
    case SHR_EQ_OP:
      return BIT_SHR;
    default:
      return op;
  }
}

// Map a relational operator to a TAC condition, using signedness.
// op must be relational; anything else is an internal error.
static enum TACCondition relation_to_cond(enum BinOp op, struct Type* type) {
  enum TACCondition cond;
  if (!binop_condition(op, type, &cond)) {
    tac_error_at(NULL, "invalid relational operator in relation_to_cond");
  }
  return cond;
}

// Map an arithmetic/bitwise operator to an ALU op, using signedness.
// op must have an ALU equivalent; anything else is an internal error.
static enum ALUOp binop_to_aluop(enum BinOp op, struct Type* type) {
  enum ALUOp alu_op;
  if (!binop_alu_op(op, type, &alu_op)) {
    tac_error_at(NULL, "invalid binary operator in binop_to_aluop");
  }
  return alu_op;
}

// Emit TAC for signed division/modulo when the LHS is a narrower unsigned type.
// Returns a TAC instruction list that computes dst from lhs and rhs.
static struct TACInstrList emit_unsigned_lhs_signed_divmod(struct Slice* func_name,
                                                        struct Val* dst,
                                                        struct Val* lhs,
                                                        struct Val* rhs,
                                                        struct Type* rhs_type,
                                                        bool is_mod) {
  struct TACInstrList instrs = tac_instr_list(NULL);
  struct Val* rhs_abs = rhs;
  struct Val* rhs_neg = NULL;

  if (is_signed_type(rhs_type)) {
    rhs_abs = make_temp(func_name, rhs_type);
    rhs_neg = make_temp(func_name, tac_builtin_type(INT_TYPE));

    struct Slice* rhs_nonneg = tac_make_label(func_name, "rhs_nonneg");
    struct Slice* rhs_done = tac_make_label(func_name, "rhs_done");

    struct TACInstr* jump_rhs_nonneg = tac_cond_jump_of(CondGE, rhs, tac_make_const(0, rhs_type), rhs_nonneg);
    tac_emit(&instrs, jump_rhs_nonneg);

    struct TACInstr* negate_rhs = tac_unary_of(NEGATE, rhs_abs, rhs);
    tac_emit(&instrs, negate_rhs);

    struct TACInstr* rhs_neg_true = tac_copy_of(TACCOPY, rhs_neg, tac_make_const(1, rhs_neg->type));
    tac_emit(&instrs, rhs_neg_true);

    struct TACInstr* jump_rhs_done = tac_jump_to(rhs_done);
    tac_emit(&instrs, jump_rhs_done);

    struct TACInstr* rhs_nonneg_label = tac_label_at(rhs_nonneg);
    tac_emit(&instrs, rhs_nonneg_label);

    struct TACInstr* rhs_copy = tac_copy_of(TACCOPY, rhs_abs, rhs);
    tac_emit(&instrs, rhs_copy);

    struct TACInstr* rhs_neg_false = tac_copy_of(TACCOPY, rhs_neg, tac_make_const(0, rhs_neg->type));
    tac_emit(&instrs, rhs_neg_false);

    struct TACInstr* rhs_done_label = tac_label_at(rhs_done);
    tac_emit(&instrs, rhs_done_label);
  }

  struct TACInstr* bin_instr = tac_binary_of(is_mod ? ALU_UMOD : ALU_UDIV, dst, lhs, rhs_abs);
  tac_emit(&instrs, bin_instr);

  if (!is_mod && rhs_neg != NULL) {
    struct Slice* div_done = tac_make_label(func_name, "div_done");

    struct TACInstr* jump_done = tac_cond_jump_of(CondE, rhs_neg, tac_make_const(0, rhs_neg->type), div_done);
    tac_emit(&instrs, jump_done);

    struct TACInstr* negate_dst = tac_unary_of(NEGATE, dst, dst);
    tac_emit(&instrs, negate_dst);

    struct TACInstr* div_done_label = tac_label_at(div_done);
    tac_emit(&instrs, div_done_label);
  }

  return instrs;
}

// Return true if name refers to a variable with static storage duration.
// Looks the name up in global_symbol_table and checks for STATIC_ATTR.
bool is_static_var(struct Slice* name) {
  if (name == NULL || global_symbol_table == NULL) {
    return false;
  }
  struct SymbolEntry* entry = symbol_table_get(global_symbol_table, name);
  if (entry == NULL || entry->attrs == NULL) {
    return false;
  }
  return entry->attrs->attr_type == STATIC_ATTR;
}

// Allocate a new temporary variable for TAC lowering.
// Returns a Val naming the temporary.
// The temp counter is global and monotonically increasing.
struct Val* make_temp(struct Slice* func_name, struct Type* type) {
  if (type->type == VOID_TYPE) {
    // no destination for void type
    return NULL;
  }

  unsigned id_len = counter_len(tac_temp_counter);
  size_t new_len = func_name->len + 5 + id_len; // len(".tmp.") == 5

  char* new_str = (char*)arena_alloc(new_len);
  for (size_t i = 0; i < func_name->len; i++) {
    new_str[i] = func_name->start[i];
  }
  new_str[func_name->len] = '.';
  new_str[func_name->len + 1] = 't';
  new_str[func_name->len + 2] = 'm';
  new_str[func_name->len + 3] = 'p';
  new_str[func_name->len + 4] = '.';

  // append unique id
  int id = tac_temp_counter;
  for (unsigned i = 0; i < id_len; i++) {
    new_str[new_len - 1 - i] = '0' + (id % 10);
    id /= 10;
  }

  tac_temp_counter++;

  struct Slice* unique_label = (struct Slice*)arena_alloc(sizeof(struct Slice));
  unique_label->start = new_str;
  unique_label->len = new_len;

  struct Val* val = (struct Val*)arena_alloc(sizeof(struct Val));
  val->val_type = VARIABLE;
  val->val.var_name = unique_label;
  val->type = type;

  // add entry to symbol table
  symbol_table_insert(global_symbol_table, unique_label, type, &kLocalAttrs);

  return val;
}

// Create a unique label for string-literal data emitted by the current function.
struct Val* make_str_label(struct StringExpr* str_expr){
  struct Slice name_slice = {"string.label", 12};
  struct Slice* string_label = make_unique(&name_slice, NULL);

  struct Val* val = (struct Val*)arena_alloc(sizeof(struct Val));
  val->val_type = VARIABLE;
  val->val.var_name = string_label;
  val->type = alloc_type(POINTER_TYPE);
  val->type->type_data.pointer_type.referenced_type = tac_builtin_type(CHAR_TYPE);
  return val;
}

// Lower a full program into a TAC program containing top-level items.
// Returns a TAC program with a linked list of TopLevel entries.
struct TACProg* prog_to_TAC(struct Program* program, bool emit_debug_info, bool enable_tail_calls) {
  debug_info_enabled = emit_debug_info;
  tail_calls_enabled = enable_tail_calls;

  struct TACProg* tac_prog = (struct TACProg*)arena_alloc(sizeof(struct TACProg));
  tac_prog->head = NULL;
  tac_prog->tail = NULL;
  tac_prog->statics = NULL;

  for (struct DeclarationList* decl = program->dclrs; decl != NULL; decl = decl->next) {
    struct TopLevel* top_level = file_scope_dclr_to_TAC(&decl->dclr);

    // append TopLevel to TACProg
    if (top_level != NULL) {
      if (tac_prog->head == NULL) {
        tac_prog->head = top_level;
        tac_prog->tail = top_level;
      } else {
        tac_prog->tail->next = top_level;
        tac_prog->tail = top_level;
      }
    }
  }

  // Collect static storage entries from the symbol table for visibility.
  struct TopLevel* statics_head = NULL;
  struct TopLevel* statics_tail = NULL;
  struct SliceMapIter symbols = slice_map_iter(&global_symbol_table->map);
  for (struct SymbolEntry* entry = slice_map_next_value(&symbols); entry != NULL;
       entry = slice_map_next_value(&symbols)) {
    struct TopLevel* top_level = symbol_to_TAC(entry);
    if (top_level != NULL) {
      if (statics_head == NULL) {
        statics_head = top_level;
        statics_tail = top_level;
      } else {
        statics_tail->next = top_level;
        statics_tail = top_level;
      }
    }
  }
  tac_prog->statics = statics_head;

  return tac_prog;
}

// Lower a file-scope declaration into a TopLevel TAC node.
// Returns a TopLevel node or NULL if no TAC is generated.
struct TopLevel* file_scope_dclr_to_TAC(struct Declaration* declaration) {
  switch (declaration->type) {
    case FUN_DCLR:
      return func_to_TAC(&declaration->dclr.fun_dclr);
    case VAR_DCLR:
    case STRUCT_DCLR:
    case UNION_DCLR:
    case ENUM_DCLR:
      // TAC for static variables is generated from the symbol table later.
      // struct/union/enum declarations do not produce TAC.
      return NULL;
    default:
      tac_error_at(NULL, "invalid declaration type in file scope");
      return NULL;
  }
}

// Lower a symbol table entry into a TopLevel static variable node.
// Returns a TopLevel node or NULL if not a static variable.
struct TopLevel* symbol_to_TAC(struct SymbolEntry* symbol) {
  switch (symbol->attrs->attr_type) {
    case FUN_ATTR:
      return NULL;
    case STATIC_ATTR: {
      if (symbol->attrs->storage == EXTERN &&
          symbol->attrs->init.init_type == NO_INIT) {
        // Pure extern declaration; no TAC generated.
        return NULL;
      }

      struct TopLevel* top_level = (struct TopLevel*)arena_alloc(sizeof(struct TopLevel));
      top_level->type = STATIC_VAR;
      top_level->top.tac_static_var.name = symbol->key;
      top_level->top.tac_static_var.global = symbol->attrs->storage != STATIC;
      top_level->top.tac_static_var.var_type = symbol->type;
      top_level->top.tac_static_var.init_values = symbol->attrs->init.init_list;
      top_level->next = NULL;
      return top_level;
    }
    case LOCAL_ATTR:
      // local variables do not produce file-scope TAC
      return NULL;
    case CONST_ATTR:
      struct TopLevel* top_level = (struct TopLevel*)arena_alloc(sizeof(struct TopLevel));
      top_level->type = STATIC_CONST;
      top_level->top.tac_static_const.name = symbol->key;
      top_level->top.tac_static_const.global = false;
      top_level->top.tac_static_const.var_type = symbol->type;
      top_level->top.tac_static_const.init_values = symbol->attrs->init.init_list;
      top_level->next = NULL;
      return top_level;
    default:
      tac_error_at(NULL, "invalid symbol attribute type in file scope");
      return NULL;
  }
}

// Lower a function definition into a TopLevel TAC node.
// Returns a TopLevel node or NULL for declarations without a body.
// The symbol table entry must already exist.
struct TopLevel* func_to_TAC(struct FunctionDclr* declaration) {
  if (declaration->body == NULL) {
    // function declaration without body; return NULL
    return NULL;
  }

  active_cleanup_count = 0;
  struct TACInstrList body = block_to_TAC(declaration->name, declaration->body);
  struct SymbolEntry* symbol = symbol_table_get(global_symbol_table, declaration->name);
  if (symbol == NULL || symbol->attrs->attr_type != FUN_ATTR) {
    tac_error_at(declaration->name ? declaration->name->start : NULL,
                 "missing or invalid symbol table entry for function");
    return NULL;
  }

  struct TopLevel* top_level = (struct TopLevel*)arena_alloc(sizeof(struct TopLevel));
  top_level->type = FUNC;
  top_level->top.tac_func.name = declaration->name;
  top_level->top.tac_func.global = symbol->attrs->storage != STATIC;

  // collect parameter names
  size_t num_params = 0;
  for (struct ParamList* param = declaration->params; param != NULL; param = param->next) {
    num_params++;
  }
  top_level->top.tac_func.num_params = num_params;
  top_level->top.tac_func.params = (struct Slice**)arena_alloc(sizeof(struct Slice*) * num_params);
  size_t i = 0;
  for (struct ParamList* param = declaration->params; param != NULL; param = param->next, i++) {
    top_level->top.tac_func.params[i] = param->param.name;
  }
  top_level->next = NULL;

  // append return instruction in case function does not end with return
  // AST:
  // (implicit return at function end)
  // TAC:
  // Return Const(0)
  struct TACInstr* ret_instr = tac_instr_create(TACRETURN);
  ret_instr->instr.tac_return.src = tac_make_const(0, tac_builtin_type(INT_TYPE)); // default return 0

  tac_emit(&body, ret_instr);
  top_level->top.tac_func.body = body;

  return top_level;
}

// At the end of a scope, call the cleanup handler of every variable declared
// in it that has one (`__attribute__((cleanup(f)))`), passing the variable's
// address. Visits the scope's identifiers in map order.
static void emit_scope_cleanups(struct Slice* func_name, struct TACInstrList* instrs,
                                struct IdentMap* idents) {
  struct SliceMapIter it = slice_map_iter(&idents->map);
  void* value;
  while (slice_map_next(&it, NULL, &value)) {
    struct IdentMapEntry* ident_entry = value;
    struct SymbolEntry* symbol_entry = symbol_table_get(global_symbol_table, ident_entry->entry_name);
    if (symbol_entry == NULL || symbol_entry->attrs == NULL ||
        symbol_entry->attrs->attr_type != LOCAL_ATTR ||
        symbol_entry->attrs->cleanup_handler == NULL) {
      continue;
    }
    struct Val* var = tac_make_var(ident_entry->entry_name, symbol_entry->type);
    struct Val* addr = make_temp(func_name, tac_builtin_type(UINT_TYPE));
    struct TACInstr* addr_instr = tac_instr_create(TACGET_ADDRESS);
    addr_instr->instr.tac_get_address.dst = addr;
    addr_instr->instr.tac_get_address.src = var;
    tac_emit(instrs, addr_instr);
    struct TACInstr* cleanup_instr = tac_instr_create(TACCALL);
    cleanup_instr->instr.tac_call.func_name = symbol_entry->attrs->cleanup_handler;
    cleanup_instr->instr.tac_call.args = addr;
    cleanup_instr->instr.tac_call.dst = NULL;
    cleanup_instr->instr.tac_call.num_args = 1;
    tac_emit(instrs, cleanup_instr);
  }
}

// Lower a block of statements/declarations into a TAC instruction list.
// Returns an empty list if the block produces no instructions.
struct TACInstrList block_to_TAC(struct Slice* func_name, struct Block* block) {
  struct TACInstrList head = tac_instr_list(NULL);
  size_t enclosing_cleanup_count = active_cleanup_count;

  for (struct Block* cur = block; cur != NULL; cur = cur->next) {
    struct TACInstrList item_instrs = tac_instr_list(NULL);
    switch (cur->item->type) {
      case STMT_ITEM:
        if (debug_info_enabled) {
          struct TACInstr* boundary_before = tac_instr_create(TACBOUNDARY);
          boundary_before->instr.tac_boundary.loc = cur->item->item.stmt->loc;
          tac_emit(&item_instrs, boundary_before);
        }
        concat_TAC_instrs(&item_instrs, stmt_to_TAC(func_name, cur->item->item.stmt));
        break;
      case DCLR_ITEM:
        item_instrs = local_dclr_to_TAC(func_name, cur->item->item.dclr);
        if (cur->item->item.dclr->type == VAR_DCLR) {
          note_cleanup_declaration(&cur->item->item.dclr->dclr.var_dclr);
        }
        if (debug_info_enabled) {
          const char* loc = declaration_loc(cur->item->item.dclr);
          if (loc != NULL) {
            struct TACInstr* boundary_dclr = tac_instr_create(TACBOUNDARY);
            boundary_dclr->instr.tac_boundary.loc = loc;
            struct TACInstrList boundary_dclr_list = tac_instr_list(boundary_dclr);
            concat_TAC_instrs(&boundary_dclr_list, item_instrs);
            item_instrs = boundary_dclr_list;
          }
        }
        break;
      default:
        tac_error_at(NULL, "invalid block item type");
        return tac_instr_list(NULL);
    }

    concat_TAC_instrs(&head, item_instrs);
  }

  // call all cleanup handlers for variables going out of scope
  if (block == NULL || block->idents == NULL) {
    active_cleanup_count = enclosing_cleanup_count;
    return head;
  }
  emit_scope_cleanups(func_name, &head, block->idents);
  active_cleanup_count = enclosing_cleanup_count;
  return head;
}

// Lower a local declaration into TAC instructions.
// Returns an empty list if the declaration produces no code.
struct TACInstrList local_dclr_to_TAC(struct Slice* func_name, struct Declaration* dclr) {
  switch (dclr->type) {
    case VAR_DCLR:
      return var_dclr_to_TAC(func_name, dclr);
    case FUN_DCLR:
      if (dclr->dclr.fun_dclr.body == NULL) {
        // function declaration without body is okay; emit no instructions
        return tac_instr_list(NULL);
      }
      // local function definitions should have been caught by now
      tac_error_at(NULL, "local function definition reached TAC lowering");
      return tac_instr_list(NULL);
    case STRUCT_DCLR:
    case UNION_DCLR:
    case ENUM_DCLR:
      // Local tag declarations only affect the type namespace.
      return tac_instr_list(NULL);
    default:
      tac_error_at(NULL, "invalid declaration type in local scope");
      return tac_instr_list(NULL);
  }
}

// Dispatch aggregate initialization to the array or struct/union TAC lowering path.
struct TACInstrList compound_init_to_TAC(struct Slice* func_name,
                                      struct Slice* base_var,
                                      struct InitializerList* inits,
                                      struct Type* type,
                                      size_t offset) {
  if (type->type == ARRAY_TYPE) {
    return array_init_to_TAC(func_name, base_var, inits,
                           type, offset);
  } else if (type->type == STRUCT_TYPE ||
             type->type == UNION_TYPE) {
    return struct_init_to_TAC(func_name, base_var, inits, type, offset);
  } else {
    tac_error_at(inits->init->loc,
                 "compound initializer for non-aggregate local variable");
    return tac_instr_list(NULL);
  }
}

// Lower a single initializer for a scalar or aggregate element.
// Returns TAC instructions that perform the initialization.
struct TACInstrList single_init_to_TAC(struct Slice* func_name,
                                    struct Slice* base_var,
                                    struct Expr* init,
                                    struct Type* type,
                                    size_t offset) {
  if (type != NULL && type->type == ARRAY_TYPE && init->type == STRING) {
    return string_init_to_TAC(func_name, base_var,
                              &init->expr.string_expr,
                              type, offset);
  }

  bool use_offset_store = offset != 0;
  struct SymbolEntry* base_entry = symbol_table_get(global_symbol_table, base_var);
  if (base_entry != NULL && base_entry->type != NULL) {
    enum TypeType base_kind = base_entry->type->type;
    if (base_kind == ARRAY_TYPE || base_kind == STRUCT_TYPE || base_kind == UNION_TYPE) {
      // was an aggregate type; must use offset store
      use_offset_store = true;
    }
  }
  if (use_offset_store) {
    struct Val* src = (struct Val*)arena_alloc(sizeof(struct Val));
    struct TACInstrList expr_instrs = expr_to_TAC_convert(func_name, init, src);
    struct TACInstr* store_instr = tac_instr_create(
        type_is_volatile(type) ? TACVOLATILE_COPY_TO_OFFSET : TACCOPY_TO_OFFSET);
    store_instr->instr.tac_copy_to_offset.dst = base_var;
    store_instr->instr.tac_copy_to_offset.src = src;
    store_instr->instr.tac_copy_to_offset.offset =
        init_offset_to_int(offset, init->loc);
    store_instr->instr.tac_copy_to_offset.dst_type = type;
    tac_emit(&expr_instrs, store_instr);
    return expr_instrs;
  }

  // was not an aggregate type; use direct assignment

  struct Expr assign_expr;
  assign_expr.type = ASSIGN;
  assign_expr.loc = init->loc;
  assign_expr.value_type = type;

  struct Expr var_expr;
  var_expr.type = VAR;
  var_expr.loc = init->loc;
  var_expr.value_type = type;
  var_expr.expr.var_expr.name = base_var;

  assign_expr.expr.assign_expr.left = &var_expr;
  assign_expr.expr.assign_expr.right = init;

  return expr_to_TAC_convert(func_name, &assign_expr, NULL);
}

// Lower either a scalar or compound initializer at the requested object offset.
struct TACInstrList init_to_TAC(struct Slice* func_name,
                                 struct Slice* base_var,
                                 struct Initializer* init,
                                 struct Type* type,
                                 size_t offset) {
  switch (init->init_type) {
    case SINGLE_INIT: {
      return single_init_to_TAC(func_name, base_var,
                                init->init.single_init,
                                type, offset);
    }
    case COMPOUND_INIT: {
      return compound_init_to_TAC(func_name, base_var,
                                 init->init.compound_init,
                                 type, offset);
    }
    default:
      tac_error_at(init->loc, "invalid initializer type in init_to_TAC");
      return tac_instr_list(NULL);
  }
}

// Lower a local variable declaration initializer into TAC.
// Returns TAC instructions for the initializer, or NULL if none.
struct TACInstrList var_dclr_to_TAC(struct Slice* func_name, struct Declaration* dclr) {
  struct VariableDclr* var_dclr = &dclr->dclr.var_dclr;
  if (var_dclr->init == NULL) {
    // no initialization; return NULL
    return tac_instr_list(NULL);
  }

  switch (var_dclr->storage) {
    case STATIC:
      // static variable initialization is handled in the TopLevel generation
      return tac_instr_list(NULL);
    case NONE: {
      // local variable initialization

      // create assignment statement and convert to TAC
      return init_to_TAC(func_name, var_dclr->name,
                         var_dclr->init,
                         var_dclr->type,
                         0);
    }
    default:
      tac_error_at(var_dclr->source_name ? var_dclr->source_name->start : NULL,
                   "invalid storage class for local variable declaration");
      return tac_instr_list(NULL);
  }
}

// Normalize initializer offsets to the TAC int field width.
// Returns the offset as an int for TAC encodings.
// Offsets must fit in int for the TAC representation.
static int init_offset_to_int(size_t offset, const char* loc) {
  if (offset > (size_t)INT_MAX) {
    tac_error_at(loc, "initializer offset too large");
  }
  return (int)offset;
}

// Lower a string literal initializer for a local char array into TAC stores.
// Returns TAC instructions that write the string bytes into the array storage.
static struct TACInstrList string_init_to_TAC(struct Slice* func_name, struct Slice* var_name,
                                           struct StringExpr* str_expr, struct Type* type, size_t offset) {
  if (type == NULL || type->type != ARRAY_TYPE) {
    tac_error_at(var_name ? var_name->start : NULL, "string init requires array type");
    return tac_instr_list(NULL);
  }

  if (type == NULL || type->type != ARRAY_TYPE) {
    tac_error_at(NULL, "string init requires array type");
    return tac_instr_list(NULL);
  }
  if (str_expr == NULL || str_expr->string == NULL) {
    tac_error_at(NULL, "missing string literal in array init");
    return tac_instr_list(NULL);
  }

  struct Type* element_type = type->type_data.array_type.element_type;
  if (!is_char_type(element_type)) {
    tac_error_at(NULL, "string init requires char array element type");
    return tac_instr_list(NULL);
  }

  size_t array_len = type->type_data.array_type.size;
  size_t str_len = str_expr->string->len;
  if (str_len > array_len) {
    tac_error_at(NULL, "string initializer too long for array");
    return tac_instr_list(NULL);
  }

  struct TACInstrList instrs = tac_instr_list(NULL);
  size_t element_size = get_type_size(element_type);
  for (size_t i = 0; i < array_len; i++) {
    uint64_t byte = 0;
    if (i < str_len) {
      byte = (uint64_t)(unsigned char)str_expr->string->start[i];
    }

    struct Val* src = tac_make_const(byte, element_type);
    size_t byte_offset = offset + (i * element_size);
    struct TACInstr* store_instr = tac_instr_create(
        type_is_volatile(element_type) ? TACVOLATILE_COPY_TO_OFFSET : TACCOPY_TO_OFFSET);
    store_instr->instr.tac_copy_to_offset.dst = var_name;
    store_instr->instr.tac_copy_to_offset.src = src;
    store_instr->instr.tac_copy_to_offset.offset =
        init_offset_to_int(byte_offset, str_expr->string->start);
    store_instr->instr.tac_copy_to_offset.dst_type = element_type;
    tac_emit(&instrs, store_instr);
  }

  return instrs;
}

// Lower member initializers to offset stores using the checked aggregate layout.
static struct TACInstrList struct_init_to_TAC(struct Slice* func_name, struct Slice* base,
                                           struct InitializerList* inits,
                                           struct Type* type,
                                           size_t offset){
  if (inits == NULL) {
    return tac_instr_list(NULL);
  }
  if (type == NULL || (type->type != STRUCT_TYPE && type->type != UNION_TYPE)) {
    tac_error_at(base ? base->start : NULL, "struct init requires struct/union type");
    return tac_instr_list(NULL);  
  }
  struct TACInstrList instrs = tac_instr_list(NULL);
  struct TypeEntry* type_entry = type_table_get(global_type_table, type->type_data.struct_type.name);
  struct MemberEntry* members = type_entry->data.struct_entry->members;
  struct InitializerList* cur_init = inits;

  for (struct MemberEntry* cur_member = members; cur_member != NULL && cur_init != NULL; cur_member = cur_member->next, cur_init = cur_init->next) {
    size_t mem_offset = offset + cur_member->offset;
    // A volatile aggregate qualifies every member, including ones not declared volatile.
    struct Type* stored_type = type_is_volatile(type)
                                   ? type_with_volatile(cur_member->type)
                                   : cur_member->type;
    concat_TAC_instrs(&instrs, init_to_TAC(func_name, base, cur_init->init, stored_type, mem_offset));
  }
  return instrs;
}

// Lower a compound array initializer into TAC CopyToOffset instructions.
// Returns TAC instructions for array initialization.
static struct TACInstrList array_init_to_TAC(struct Slice* func_name, struct Slice* var_name,
    struct InitializerList* inits, struct Type* type, size_t offset) {
  if (inits == NULL) {
    return tac_instr_list(NULL);
  }
  if (type == NULL || type->type != ARRAY_TYPE) {
    tac_error_at(var_name ? var_name->start : NULL, "array init requires array type");
    return tac_instr_list(NULL);
  }

  if (inits == NULL) {
    return tac_instr_list(NULL);
  }
  if (type == NULL || type->type != ARRAY_TYPE) {
    tac_error_at(NULL, "array init requires array type");
    return tac_instr_list(NULL);
  }

  struct Type* element_type = type->type_data.array_type.element_type;
  size_t element_size = get_type_size(element_type);
  size_t cur_offset = offset;
  struct TACInstrList instrs = tac_instr_list(NULL);

  for (struct InitializerList* cur = inits; cur != NULL; cur = cur->next) {
    if (cur->init == NULL) {
      tac_error_at(NULL, "missing initializer in array init");
      return instrs;
    }

    concat_TAC_instrs(&instrs, init_to_TAC(func_name, var_name, cur->init, element_type, cur_offset));

    cur_offset += element_size;
  }

  return instrs;
}

// Lower a statement into a TAC instruction list.
// Returns an empty list for empty statements.
struct TACInstrList stmt_to_TAC(struct Slice* func_name, struct Statement* stmt) {
  switch (stmt->type) {
    case RETURN_STMT: {
      // AST:
      // return expr
      // TAC:
      // <expr>
      // Return dst
      struct Val* dst = NULL;
      struct TACInstrList expr_instrs = tac_instr_list(NULL);
      
      if (stmt->statement.ret_stmt.expr != NULL){
        // A tail jump cannot bypass cleanup handlers for active locals.
        if (tail_calls_enabled && active_cleanup_count == 0 &&
            stmt->statement.ret_stmt.expr->type == FUNCTION_CALL &&
            call_builtin(stmt->statement.ret_stmt.expr) == NULL) {
          return call_to_TAC(func_name, stmt->statement.ret_stmt.expr, NULL, true);
        }

        dst = (struct Val*)arena_alloc(sizeof(struct Val));
        expr_instrs = expr_to_TAC_convert(func_name, stmt->statement.ret_stmt.expr, dst);
      }

      struct TACInstr* ret_instr = tac_instr_create(TACRETURN);
      ret_instr->instr.tac_return.src = dst;
      
      tac_emit(&expr_instrs, ret_instr);
      return expr_instrs;
    }
    case EXPR_STMT:
      return discarded_expr_to_TAC(func_name, stmt->statement.expr_stmt.expr);
    case IF_STMT: {
      if (stmt->statement.if_stmt.else_stmt != NULL) {
        // if-else statement
        return if_else_to_TAC(func_name, stmt->statement.if_stmt.condition,
                              stmt->statement.if_stmt.if_stmt,
                              stmt->statement.if_stmt.else_stmt);
      } else {
        // if statement without else
        return if_to_TAC(func_name, stmt->statement.if_stmt.condition, stmt->statement.if_stmt.if_stmt);
      }
    }
    case GOTO_STMT: {
      // AST:
      // goto label
      // TAC:
      // Jump label
      struct TACInstr* jump_instr = tac_jump_to(stmt->statement.goto_stmt.label);

      return tac_instr_list(jump_instr);
    }
    case LABELED_STMT: {
      // AST:
      // label: stmt
      // TAC:
      // Label label
      // <stmt>
      struct TACInstrList stmt_instrs = stmt_to_TAC(func_name, stmt->statement.labeled_stmt.stmt);

      struct TACInstr* label_instr = tac_label_at(stmt->statement.labeled_stmt.label);

      struct TACInstrList label_instr_list = tac_instr_list(label_instr);
      concat_TAC_instrs(&label_instr_list, stmt_instrs);
      return label_instr_list;
    }
    case COMPOUND_STMT: {
      return block_to_TAC(func_name, stmt->statement.compound_stmt.block);
    }
    case BREAK_STMT: {
      // AST:
      // break
      // TAC:
      // Jump label.break
      struct TACInstr* jump_instr = tac_jump_to(slice_concat(stmt->statement.break_stmt.label, ".break"));

      return tac_instr_list(jump_instr);
    }
    case CONTINUE_STMT: {
      // AST:
      // continue
      // TAC:
      // Jump label.continue
      struct TACInstr* jump_instr = tac_jump_to(slice_concat(stmt->statement.continue_stmt.label, ".continue"));

      return tac_instr_list(jump_instr);
    }
    case WHILE_STMT: {
      return while_to_TAC(func_name, stmt->statement.while_stmt.condition,
                          stmt->statement.while_stmt.statement,
                          stmt->statement.while_stmt.label);
    }
    case DO_WHILE_STMT: { 
      return do_while_to_TAC(func_name, stmt->statement.do_while_stmt.statement,
                             stmt->statement.do_while_stmt.condition,
                             stmt->statement.do_while_stmt.label);

    }
    case FOR_STMT: {
      return for_to_TAC(func_name,
                        stmt->statement.for_stmt.init,
                        stmt->statement.for_stmt.condition,
                        stmt->statement.for_stmt.end,
                        stmt->statement.for_stmt.statement,
                        stmt->statement.for_stmt.label,
                        stmt->statement.for_stmt.init_idents);
    }
    case SWITCH_STMT: {
      // AST:
      // switch (cond) { cases... }
      // TAC:
      // <cond>
      // <case dispatch>
      // <body>
      // Label label.break
      struct Val* dst = (struct Val*)arena_alloc(sizeof(struct Val));
      struct TACInstrList expr_instrs = expr_to_TAC_convert(func_name, stmt->statement.switch_stmt.condition, dst);

      struct TACInstrList cases_instrs = cases_to_TAC(func_name,
                                                   stmt->statement.switch_stmt.label,
                                                   stmt->statement.switch_stmt.cases,
                                                   dst);
      struct TACInstrList stmt_instrs = stmt_to_TAC(func_name, stmt->statement.switch_stmt.statement);

      struct TACInstr* break_label_instr = tac_label_at(slice_concat(stmt->statement.switch_stmt.label, ".break"));

      concat_TAC_instrs(&expr_instrs, cases_instrs);
      concat_TAC_instrs(&expr_instrs, stmt_instrs);
      tac_emit(&expr_instrs, break_label_instr);

      return expr_instrs;
    }
    case CASE_STMT: {
      // AST:
      // case value: stmt
      // TAC:
      // Label case_label
      // <stmt>
      struct TACInstrList stmt_instrs = stmt_to_TAC(func_name, stmt->statement.case_stmt.statement);

      struct TACInstr* label_instr = tac_label_at(stmt->statement.case_stmt.label);

      struct TACInstrList label_instr_list = tac_instr_list(label_instr);
      concat_TAC_instrs(&label_instr_list, stmt_instrs);
      return label_instr_list;
    }
    case DEFAULT_STMT: {
      // AST:
      // default: stmt
      // TAC:
      // Label default_label
      // <stmt>
      struct TACInstrList stmt_instrs = stmt_to_TAC(func_name, stmt->statement.default_stmt.statement);

      struct TACInstr* label_instr = tac_label_at(stmt->statement.default_stmt.label);

      struct TACInstrList label_instr_list = tac_instr_list(label_instr);
      concat_TAC_instrs(&label_instr_list, stmt_instrs);
      return label_instr_list;
    }
    case NULL_STMT: {
      return tac_instr_list(NULL);
    }
    default:
      tac_error_at(stmt->loc, "statement type not implemented yet");
      return tac_instr_list(NULL);
  }
}

// Widen a char or short switch value to int. Case labels are compared at that width.
// Signed values are sign-extended. Unsigned values are masked so the high bit stays zero.
static struct Val* promote_switch_val(struct Slice* func_name, struct Val* value, struct TACInstrList* instrs) {
  if (value == NULL || value->type == NULL) {
    return value;
  }

  bool sign_extend = value->type->type == CHAR_TYPE ||
                     value->type->type == SCHAR_TYPE ||
                     value->type->type == SHORT_TYPE;
  bool zero_extend = value->type->type == UCHAR_TYPE ||
                     value->type->type == USHORT_TYPE;
  if (!sign_extend && !zero_extend) {
    return value;
  }

  struct Type* int_type = tac_builtin_type(INT_TYPE);
  struct Val* promoted = make_temp(func_name, int_type);
  if (sign_extend) {
    struct TACInstr* extend_instr = tac_instr_create(TACEXTEND);
    extend_instr->instr.tac_extend.dst = promoted;
    extend_instr->instr.tac_extend.src = value;
    extend_instr->instr.tac_extend.src_size = get_type_size(value->type);
    concat_TAC_instrs(instrs, tac_instr_list(extend_instr));
    return promoted;
  }

  size_t src_bits = get_type_size(value->type) * CHAR_BIT;
  uint64_t mask = (UINT64_C(1) << src_bits) - UINT64_C(1);
  struct TACInstr* mask_instr = tac_binary_of(ALU_AND, promoted, value, tac_make_const(mask, int_type));
  concat_TAC_instrs(instrs, tac_instr_list(mask_instr));
  return promoted;
}

// Emit TAC comparisons and jumps for a switch case list.
// Returns a TAC list that dispatches to case/default or break.
// Narrow switch values are integer-promoted before the comparisons.
struct TACInstrList cases_to_TAC(struct Slice* func_name, struct Slice* label, struct CaseList* cases, struct Val* rslt) {
  struct TACInstrList case_instrs = tac_instr_list(NULL);
  struct Slice* default_label = NULL;
  struct Val* switch_val = promote_switch_val(func_name, rslt, &case_instrs);

  for (struct CaseList* case_item = cases; case_item != NULL; case_item = case_item->next) {
    switch (case_item->case_label.type) {
      case INT_CASE: {
        // AST:
        // case <const>:
        // TAC:
        // CondJump CondE switch_val, const, case_label

        struct TACInstr* cond_jump_instr = tac_cond_jump_of(CondE, switch_val, tac_make_const((uint64_t)case_item->case_label.data, switch_val->type), make_case_label(label, case_item->case_label.data));

        tac_emit(&case_instrs, cond_jump_instr);
        break;
      }
      case DEFAULT_CASE:
        default_label = slice_concat(label, ".default");
        break;
      default:
        tac_error_at(NULL, "invalid case label type");
        return tac_instr_list(NULL);
    }
  }

  struct Slice* fallthrough_label = default_label;
  if (fallthrough_label == NULL) {
    fallthrough_label = slice_concat(label, ".break");
  }

  // AST:
  // (no case matched)
  // TAC:
  // Jump default_label or break_label
  struct TACInstr* jump_instr = tac_jump_to(fallthrough_label);
  tac_emit(&case_instrs, jump_instr);

  return case_instrs;
}

// Lower a for-loop initializer into TAC instructions.
// func_name is the owning function; init_ may be a declaration or expression.
// Returns an empty list if the initializer is missing.
struct TACInstrList for_init_to_TAC(struct Slice* func_name, struct ForInit* init_) {
  if (init_ == NULL) {
    return tac_instr_list(NULL);
  }

  switch (init_->type) {
    case DCLR_INIT: {
      if (init_->init.dclr_init == NULL) {
        tac_error_at(NULL, "for-init declaration is missing");
        return tac_instr_list(NULL);
      }
      struct TACInstrList instrs = tac_instr_list(NULL);
      for (struct VarDclrList* var = init_->init.dclr_init; var != NULL; var = var->next) {
        struct Declaration tmp;
        tmp.type = VAR_DCLR;
        tmp.dclr.var_dclr = var->dclr;
        concat_TAC_instrs(&instrs, var_dclr_to_TAC(func_name, &tmp));
      }
      return instrs;
    }
    case EXPR_INIT: {
      if (init_->init.expr_init == NULL) {
        return tac_instr_list(NULL);
      }
      // Evaluated as a void expression, like an expression statement: an
      // object that is only named is read, which matters when it is volatile.
      return discarded_expr_to_TAC(func_name, init_->init.expr_init);
    }
    default:
      tac_error_at(NULL, "invalid for-init type");
      return tac_instr_list(NULL);
  }
}

// Lower a while loop into TAC control-flow instructions.
// Returns a TAC list implementing the loop.
// label must be non-NULL after loop labeling.
struct TACInstrList while_to_TAC(struct Slice* func_name,
                                     struct Expr* condition,
                                     struct Statement* body,
                                     struct Slice* label) {
  if (label == NULL) {
    tac_error_at(condition ? condition->loc : NULL, "while loop label missing");
    return tac_instr_list(NULL);
  }

  struct Slice* continue_label = slice_concat(label, ".continue");
  struct Slice* break_label = slice_concat(label, ".break");

  struct TACInstrList body_instrs = stmt_to_TAC(func_name, body);

  struct TACInstrList instrs = tac_instr_list(NULL);

  // AST:
  // while (cond) { body }
  // TAC:
  // Label continue
  // <cond>
  // <condition branches to break when false>
  // <body>
  // Jump continue
  // Label break
  struct TACInstr* continue_label_instr = tac_label_at(continue_label);
  tac_emit(&instrs, continue_label_instr);

  struct TACInstrList cond_instrs = cond_to_TAC(func_name, condition, break_label, true);
  concat_TAC_instrs(&instrs, cond_instrs);

  concat_TAC_instrs(&instrs, body_instrs);

  struct TACInstr* jump_back = tac_jump_to(continue_label);
  tac_emit(&instrs, jump_back);

  struct TACInstr* break_label_instr = tac_label_at(break_label);
  tac_emit(&instrs, break_label_instr);

  return instrs;
}

// Lower a do-while loop into TAC control-flow instructions.
// Returns a TAC list implementing the loop.
// label must be non-NULL after loop labeling.
struct TACInstrList do_while_to_TAC(struct Slice* func_name,
                                        struct Statement* body,
                                        struct Expr* condition,
                                        struct Slice* label) {
  if (label == NULL) {
    tac_error_at(condition ? condition->loc : NULL, "do-while loop label missing");
    return tac_instr_list(NULL);
  }

  struct Slice* start_label = slice_concat(label, ".start");
  struct Slice* continue_label = slice_concat(label, ".continue");
  struct Slice* break_label = slice_concat(label, ".break");

  struct TACInstrList body_instrs = stmt_to_TAC(func_name, body);
  struct TACInstrList cond_instrs = cond_to_TAC(func_name, condition, start_label, false);

  struct TACInstrList instrs = tac_instr_list(NULL);

  // AST:
  // do { body } while (cond)
  // TAC:
  // Label start
  // <body>
  // Label continue
  // <cond>
  // Branch to start when cond is true
  // Label break
  struct TACInstr* start_label_instr = tac_label_at(start_label);
  tac_emit(&instrs, start_label_instr);

  concat_TAC_instrs(&instrs, body_instrs);

  struct TACInstr* continue_label_instr = tac_label_at(continue_label);
  tac_emit(&instrs, continue_label_instr);

  concat_TAC_instrs(&instrs, cond_instrs);

  struct TACInstr* break_label_instr = tac_label_at(break_label);
  tac_emit(&instrs, break_label_instr);

  return instrs;
}

// Lower a for loop into TAC control-flow instructions.
// Returns a TAC list implementing the loop.
// label must be non-NULL after loop labeling.
struct TACInstrList for_to_TAC(struct Slice* func_name,
                                   struct ForInit* init_,
                                   struct Expr* condition,
                                   struct Expr* end,
                                   struct Statement* body,
                                   struct Slice* label,
                                   struct IdentMap* idents) {
  if (label == NULL) {
    tac_error_at(condition ? condition->loc : NULL, "for loop label missing");
    return tac_instr_list(NULL);
  }

  // AST:
  // for (init; cond; end) { body }
  // TAC:
  // <init>
  // Label start
  // <cond>
  // <condition branches to break when false>
  // <body>
  // Label continue
  // <end>
  // Jump start
  // Label break

  struct Slice* start_label = slice_concat(label, ".start");
  struct Slice* continue_label = slice_concat(label, ".continue");
  struct Slice* break_label = slice_concat(label, ".break");

  size_t enclosing_cleanup_count = active_cleanup_count;
  struct TACInstrList init_instrs = for_init_to_TAC(func_name, init_);
  if (init_ != NULL && init_->type == DCLR_INIT) {
    for (struct VarDclrList* var = init_->init.dclr_init; var != NULL; var = var->next) {
      note_cleanup_declaration(&var->dclr);
    }
  }
  struct TACInstrList body_instrs = stmt_to_TAC(func_name, body);

  struct TACInstrList condition_instrs = tac_instr_list(NULL);
  if (condition != NULL) {
    concat_TAC_instrs(&condition_instrs, cond_to_TAC(func_name, condition, break_label, true));
  }

  struct TACInstrList end_instrs = tac_instr_list(NULL);
  if (end != NULL) {
    // A void expression like the first clause.
    end_instrs = discarded_expr_to_TAC(func_name, end);
  }

  struct TACInstrList instrs = tac_instr_list(NULL);
  concat_TAC_instrs(&instrs, init_instrs);

  struct TACInstr* start_label_instr = tac_label_at(start_label);
  tac_emit(&instrs, start_label_instr);

  concat_TAC_instrs(&instrs, condition_instrs);
  concat_TAC_instrs(&instrs, body_instrs);

  struct TACInstr* continue_label_instr = tac_label_at(continue_label);
  tac_emit(&instrs, continue_label_instr);

  concat_TAC_instrs(&instrs, end_instrs);

  struct TACInstr* jump_back = tac_jump_to(start_label);
  tac_emit(&instrs, jump_back);

  struct TACInstr* break_label_instr = tac_label_at(break_label);
  tac_emit(&instrs, break_label_instr);

  // call all cleanup functions for variables going out of scope here
  if (idents == NULL) {
    active_cleanup_count = enclosing_cleanup_count;
    return instrs;
  }
  emit_scope_cleanups(func_name, &instrs, idents);
  active_cleanup_count = enclosing_cleanup_count;
  return instrs;
}

// Lower an if statement without an else into TAC control flow.
// Returns a TAC list implementing the conditional.
struct TACInstrList if_to_TAC(struct Slice* func_name, struct Expr* condition, struct Statement* if_stmt) {
  // AST:
  // if (cond) { body }
  // TAC:
  // <cond>
  // <condition branches to end when false>
  // <body>
  // Label end

  struct TACInstrList body_instrs = stmt_to_TAC(func_name, if_stmt);

  struct Slice* end_label = tac_make_label(func_name, "end");
  struct TACInstr* end_label_instr = tac_label_at(end_label);

  struct TACInstrList cond_instrs = cond_to_TAC(func_name, condition, end_label, true);

  struct TACInstrList instrs = tac_instr_list(NULL);
  concat_TAC_instrs(&instrs, cond_instrs);
  concat_TAC_instrs(&instrs, body_instrs);
  tac_emit(&instrs, end_label_instr);

  return instrs;
}

// Lower an if/else statement into TAC control flow.
// Returns a TAC list implementing the conditional.
struct TACInstrList if_else_to_TAC(struct Slice* func_name,
                                struct Expr* condition,
                                struct Statement* if_stmt,
                                struct Statement* else_stmt) {
  struct TACInstrList if_instrs = stmt_to_TAC(func_name, if_stmt);
  struct TACInstrList else_instrs = stmt_to_TAC(func_name, else_stmt);
  struct Slice* else_label = tac_make_label(func_name, "else");
  struct Slice* end_label = tac_make_label(func_name, "end");

  // AST:
  // if (cond) { if_body } else { else_body }
  // TAC:
  // <cond>
  // <condition branches to else when false>
  // <if_body>
  // Jump end
  // Label else
  // <else_body>
  // Label end
  struct TACInstrList cond_instrs = cond_to_TAC(func_name, condition, else_label, true);

  struct TACInstr* jump_end_instr = tac_jump_to(end_label);

  struct TACInstr* else_label_instr = tac_label_at(else_label);

  struct TACInstr* end_label_instr = tac_label_at(end_label);

  struct TACInstrList instrs = tac_instr_list(NULL);
  concat_TAC_instrs(&instrs, cond_instrs);
  concat_TAC_instrs(&instrs, if_instrs);
  tac_emit(&instrs, jump_end_instr);
  tac_emit(&instrs, else_label_instr);
  concat_TAC_instrs(&instrs, else_instrs);
  tac_emit(&instrs, end_label_instr);

  return instrs;
}

// Lower a function call argument list into TAC and collect argument values.
// Returns TAC instructions for argument evaluation and fills out_args/count.
struct TACInstrList args_to_TAC(struct Slice* func_name,
                                    struct ArgList* args,
                                    struct Val** out_args,
                                    size_t* out_count) {
  size_t count = 0;
  for (struct ArgList* cur = args; cur != NULL; cur = cur->next) {
    count++;
  }

  *out_count = count;
  if (count == 0) {
    *out_args = NULL;
    return tac_instr_list(NULL);
  }

  struct Val* vals = (struct Val*)arena_alloc(sizeof(struct Val) * count);
  struct TACInstrList instrs = tac_instr_list(NULL);

  size_t idx = 0;
  for (struct ArgList* cur = args; cur != NULL; cur = cur->next) {
    struct TACInstrList arg_instrs = expr_to_TAC_convert(func_name, cur->arg, &vals[idx]);
    concat_TAC_instrs(&instrs, arg_instrs);
    idx++;
  }

  *out_args = vals;
  return instrs;
}

// Lower a relational expression into TAC that yields a boolean int.
// Returns a TAC list and sets result to the boolean value.
struct TACInstrList relational_to_TAC(struct Slice* func_name,
                                          struct Expr* expr,
                                          enum BinOp op,
                                          struct Expr* left,
                                          struct Expr* right,
                                          struct ExprResult* result) {
  struct Val* left_val = (struct Val*)arena_alloc(sizeof(struct Val));
  struct Val* right_val = (struct Val*)arena_alloc(sizeof(struct Val));
  struct TACInstrList left_instrs = expr_to_TAC_convert(func_name, left, left_val);
  struct TACInstrList right_instrs = expr_to_TAC_convert(func_name, right, right_val);

  struct Val* dst = make_temp(func_name, expr->value_type);

  struct TACInstrList instrs = tac_instr_list(NULL);

  // AST:
  // (left op right) relational
  // TAC:
  // <left>
  // <right>
  // Binary Set<cond> dst, left, right
  concat_TAC_instrs(&instrs, left_instrs);
  concat_TAC_instrs(&instrs, right_instrs);

  enum TACCondition cond = relation_to_cond(op, left->value_type);
  tac_emit(&instrs, tac_binary_of(alu_set_op(cond), dst, left_val, right_val));

  result->type = PLAIN_OPERAND;
  result->val = dst;

  return instrs;
}

// The compiler builtin a call expression invokes, or NULL for an ordinary
// call. A builtin's name has no symbol table entry; a function the program
// declared under the same name does, and is called normally.
static const struct Builtin* call_builtin(const struct Expr* call) {
  const struct Expr* callee = call->expr.fun_call_expr.func;
  if (callee->type != VAR ||
      symbol_table_get(global_symbol_table, callee->expr.var_expr.name) != NULL) {
    return NULL;
  }
  return builtin_lookup(callee->expr.var_expr.name);
}

// Lower a void expression, one whose value is not wanted, for its effects
// only: an expression statement, the first and the third expression of a
// `for`, the left side of a comma, the operand of a cast to void, and the
// right side of a comma that is itself one of these.
//
// For most expressions that is lowering without a destination. A builtin is
// told that nothing takes its value (result NULL in call_to_TAC) and is then
// lowered without a place for one: `__atomic_fetch_add(&n, 1);` leaves every
// register it could have taken to the code around it, also when the
// optimizer is off. A cast to void needs no case here: lower_cast_expr comes
// back with its operand.
static struct TACInstrList discarded_expr_to_TAC(struct Slice* func_name, struct Expr* expr) {
  if (expr->type == BINARY && expr->expr.bin_expr.op == COMMA_OP) {
    struct TACInstrList instrs = discarded_expr_to_TAC(func_name, expr->expr.bin_expr.left);
    concat_TAC_instrs(&instrs, discarded_expr_to_TAC(func_name, expr->expr.bin_expr.right));
    return instrs;
  }
  if (expr->type == FUNCTION_CALL && call_builtin(expr) != NULL) {
    return call_to_TAC(func_name, expr, NULL, false);
  }
  return expr_to_TAC_convert(func_name, expr, NULL);
}

// Lower the pointer argument of an atomic builtin to a base value plus a
// constant byte offset, which is how the instructions address memory
// (`[rB, i]` in docs/ISA.md). The address of a member or of an element with a
// constant index then needs no instruction of its own: for `&lock->owner` the
// base is `lock` and the offset that of `owner`. Any other pointer is
// evaluated as an ordinary expression and gets offset 0.
static struct TACInstrList atomic_address_to_TAC(struct Slice* func_name, struct Expr* pointer,
                                                 struct Val** out_base, int* out_offset) {
  // A cast from one pointer type to another does not change the address:
  // `(int*)&lock->owner`.
  while (pointer->type == CAST && is_pointer_type(pointer->expr.cast_expr.target) &&
         is_pointer_type(pointer->expr.cast_expr.expr->value_type)) {
    pointer = pointer->expr.cast_expr.expr;
  }

  if (pointer->type != ADDR_OF) {
    *out_base = (struct Val*)arena_alloc(sizeof(struct Val));
    *out_offset = 0;
    return expr_to_TAC_convert(func_name, pointer, *out_base);
  }

  struct ExprResult object;
  struct TACInstrList instrs = expr_to_TAC(func_name, pointer->expr.addr_of_expr.expr, &object);
  switch (object.type) {
    case DEREFERENCED_POINTER:
      // &p->member, &p[3], &*p: the pointer is already a value.
      *out_base = object.val;
      *out_offset = object.offset;
      return instrs;
    case PLAIN_OPERAND:
    case SUB_OBJECT: {
      // &variable, &variable.member, &array[3]: the variable's address is the
      // base. GetAddress also tells the optimizer that the variable lives in
      // memory.
      bool is_whole = object.type == PLAIN_OPERAND;
      struct Val* base = make_temp(func_name, pointer->value_type);
      struct TACInstr* addr_instr = tac_instr_create(TACGET_ADDRESS);
      addr_instr->instr.tac_get_address.dst = base;
      addr_instr->instr.tac_get_address.src =
          is_whole ? object.val : tac_make_var(object.base, tac_builtin_type(UINT_TYPE));
      tac_emit(&instrs, addr_instr);
      *out_base = base;
      *out_offset = is_whole ? 0 : object.offset;
      return instrs;
    }
  }
  tac_error_at(pointer->loc, "address-of operand has ExprResult type %d, which names no object",
               (int)object.type);
  return tac_instr_list(NULL);
}

// Lower a call to an atomic builtin (builtins.h) into one TACBUILTIN. result
// is NULL when the caller throws the value away; the instruction then has no
// destination.
static struct TACInstrList atomic_call_to_TAC(struct Slice* func_name, struct Expr* expr,
                                              const struct Builtin* builtin,
                                              struct ExprResult* result) {
  // AST:
  // __atomic_op(pointer[, value])
  // TAC:
  // <pointer>            (down to its base, see atomic_address_to_TAC)
  // <value>
  // Builtin op dst, [base + offset], value
  //
  // Typechecking has checked the argument count, so args and, for every
  // operation but the load, args->next exist.
  struct ArgList* args = expr->expr.fun_call_expr.args;
  struct TACInstr* instr = tac_instr_create(TACBUILTIN);
  struct TACBuiltin* atomic = &instr->instr.tac_builtin;
  atomic->op = builtin->op;
  struct TACInstrList instrs =
      atomic_address_to_TAC(func_name, args->arg, &atomic->addr, &atomic->offset);
  if (builtin->op != TAC_ATOMIC_LOAD) {
    atomic->value = (struct Val*)arena_alloc(sizeof(struct Val));
    concat_TAC_instrs(&instrs, expr_to_TAC_convert(func_name, args->next->arg, atomic->value));
  }
  if (builtin->op != TAC_ATOMIC_STORE && result != NULL) {
    atomic->dst = make_temp(func_name, expr->value_type);
  }
  tac_emit(&instrs, instr);

  if (result != NULL) {
    result->type = PLAIN_OPERAND;
    result->val = atomic->dst;
  }
  return instrs;
}

// Lower the next argument of a builtin call to a value and step to the one
// after it. Typechecking has compared the argument count with the builtin
// table, so running out of arguments here is a compiler bug.
static struct Val* builtin_arg_to_TAC(struct Slice* func_name, const struct Expr* call,
                                      struct ArgList** arg, struct TACInstrList* instrs) {
  if (*arg == NULL) {
    tac_error_at(call->loc,
                 "a builtin call reached TAC lowering with fewer arguments than its "
                 "operation reads; typechecking checks the count against the builtin table");
  }
  struct Val* val = (struct Val*)arena_alloc(sizeof(struct Val));
  concat_TAC_instrs(instrs, expr_to_TAC_convert(func_name, (*arg)->arg, val));
  *arg = (*arg)->next;
  return val;
}

// Lower a call to a privileged builtin (builtins.h). result is NULL when the
// caller throws the value away.
static struct TACInstrList privileged_call_to_TAC(struct Slice* func_name, struct Expr* expr,
                                                  const struct Builtin* builtin,
                                                  struct ExprResult* result) {
  // AST:
  // __builtin_op([number, ][operand, ...])
  // TAC:
  // <operands>, from left to right
  // Builtin op dst, operands
  //
  // __builtin_crmv_write gives the register's old value, so it is two
  // instructions, in the order of the assembly routines it replaces
  // (`mov r1, imr; mov imr, r0`):
  // <value>
  // Copy tmp, value       (not for a constant)
  // CrRead dst, crN
  // CrWrite crN, tmp
  //
  // What a read produces is only wanted when the caller takes it. With no
  // place for the value, a read is not emitted at all, which leaves a
  // discarded __builtin_crmv_write as the write alone, also when the
  // optimizer is off.
  struct ArgList* arg = expr->expr.fun_call_expr.args;
  struct TACInstr* instr = tac_instr_create(TACBUILTIN);
  struct TACBuiltin* priv = &instr->instr.tac_builtin;
  priv->op = builtin->op;
  struct TACInstrList instrs = tac_instr_list(NULL);

  if (priv->op == TAC_CR_READ || priv->op == TAC_CR_WRITE || priv->op == TAC_IPI) {
    // The register or core number. Typechecking has checked that it is a
    // constant and in range, so the conversion to int keeps its value.
    uint64_t number = 0;
    if (arg == NULL || !eval_const(arg->arg, &number)) {
      tac_error_at(expr->loc,
                   "%s reached TAC lowering without a constant first argument; "
                   "typechecking requires an integer constant expression there",
                   builtin->name);
    }
    priv->number = (int)number;
    arg = arg->next;
  }
  switch (priv->op) {
    case TAC_CR_WRITE:
    case TAC_R31_WRITE:
      priv->value = builtin_arg_to_TAC(func_name, expr, &arg, &instrs);
      break;
    case TAC_TLB_READ:
    case TAC_TLB_INVALIDATE:
      priv->addr = builtin_arg_to_TAC(func_name, expr, &arg, &instrs);
      break;
    case TAC_TLB_WRITE:
      // __builtin_tlbw(entry, vaddr), the operand order of `tlbw rA, rB`.
      priv->value = builtin_arg_to_TAC(func_name, expr, &arg, &instrs);
      priv->addr = builtin_arg_to_TAC(func_name, expr, &arg, &instrs);
      break;
    default:
      break;
  }

  struct Val* value = NULL;
  if (result != NULL && priv->op == TAC_CR_WRITE) {
    // The value to write is complete before the register is read, as an
    // argument is before the call to the routine this replaces. A variable is
    // an operand that the generated code loads where an instruction uses it.
    // For a static `next` in `old = __builtin_crmv_write(3, next)` that would
    // be after the read, and an interrupt between the two could change what
    // gets written. The copy puts the load in front of the read. Copy
    // propagation keeps the copy of everything an interrupt can reach,
    // because the read is a builtin (TAC.h, "Builtins as barriers"). A
    // constant has nothing to load.
    if (priv->value->val_type != CONSTANT) {
      struct Val* complete = make_temp(func_name, tac_builtin_type(UINT_TYPE));
      tac_emit(&instrs, tac_copy_of(TACCOPY, complete, priv->value));
      priv->value = complete;
    }
    value = make_temp(func_name, expr->value_type);
    struct TACInstr* read = tac_instr_create(TACBUILTIN);
    read->instr.tac_builtin.op = TAC_CR_READ;
    read->instr.tac_builtin.dst = value;
    read->instr.tac_builtin.number = priv->number;
    tac_emit(&instrs, read);
  } else if (result != NULL && tac_builtin_has_result(priv->op)) {
    value = make_temp(func_name, expr->value_type);
    priv->dst = value;
  }
  if (!tac_builtin_is_pure_read(priv->op) || priv->dst != NULL) {
    tac_emit(&instrs, instr);
  }

  if (result != NULL) {
    result->type = PLAIN_OPERAND;
    result->val = value;
  }
  return instrs;
}

struct TACInstrList call_to_TAC(struct Slice* func_name, struct Expr* expr, struct ExprResult* result, bool is_tail_call) {
  const struct Builtin* builtin = call_builtin(expr);
  if (builtin != NULL && builtin->kind == BUILTIN_ATOMIC) {
    return atomic_call_to_TAC(func_name, expr, builtin, result);
  }
  if (builtin != NULL && builtin->kind == BUILTIN_PRIVILEGED) {
    return privileged_call_to_TAC(func_name, expr, builtin, result);
  }

  struct Val* args = NULL;
  size_t num_args = 0;
  struct TACInstrList arg_instrs = args_to_TAC(func_name, expr->expr.fun_call_expr.args, &args, &num_args);

  if (builtin != NULL) {
    // AST:
    // __builtin_op(arg0[, arg1])
    // TAC:
    // <arg0>[, <arg1>]
    // Binary <op> dst, arg0, arg1      (one-argument ops: dst, 0, arg0)
    // stmt_to_TAC never asks for a builtin as a tail call, since there is no
    // call to jump to.
    //
    // Typechecking rejects a call with the wrong argument count, and every
    // arithmetic builtin takes one or two arguments, so anything else here is
    // a compiler bug. args is NULL for an empty list, which this check also
    // rules out.
    if (num_args != builtin->num_args || (num_args != 1 && num_args != 2)) {
      tac_error_at(expr->loc,
                   "builtin %s takes %zu argument(s) and lowers one or two, "
                   "but %zu reached TAC lowering",
                   builtin->name, builtin->num_args, num_args);
    }
    struct Val* value = make_temp(func_name, expr->value_type);
    struct Val* src1 = num_args == 2 ? &args[0] : tac_make_const(0, args[0].type);
    struct Val* src2 = num_args == 2 ? &args[1] : &args[0];
    struct TACInstrList instrs = tac_instr_list(NULL);
    concat_TAC_instrs(&instrs, arg_instrs);
    tac_emit(&instrs, tac_binary_of(builtin->alu_op, value, src1, src2));
    if (result != NULL) {
      result->type = PLAIN_OPERAND;
      result->val = value;
    }
    return instrs;
  }

  struct Val* dst = NULL;
  if (expr->value_type->type != VOID_TYPE && !is_tail_call) {
    dst = make_temp(func_name, expr->value_type);
  }

  struct Expr* func_expr = expr->expr.fun_call_expr.func;
  struct Type* func_expr_type = func_expr->value_type;
  bool is_direct_call = false;
  if (func_expr->type == VAR) {
    struct SymbolEntry* entry = symbol_table_get(global_symbol_table,
                                                 func_expr->expr.var_expr.name);
    if (entry != NULL) {
      func_expr_type = entry->type;
      func_expr->value_type = entry->type;
      if (entry->type->type == FUN_TYPE) {
        is_direct_call = true;
      }
    }
  }
  if (is_direct_call) {
    // normal call

    // AST:
    // func(arg0, arg1, ...)
    // TAC:
    // <arg0>, <arg1>, ...
    // Call func -> dst
    struct TACInstr* call_instr = tac_instr_create(is_tail_call ? TACTAIL_CALL : TACCALL);
    call_instr->instr.tac_call.func_name = func_expr->expr.var_expr.name;
    call_instr->instr.tac_call.dst = dst;
    call_instr->instr.tac_call.args = args;
    call_instr->instr.tac_call.num_args = num_args;

    struct TACInstrList instrs = tac_instr_list(NULL);
    concat_TAC_instrs(&instrs, arg_instrs);
    tac_emit(&instrs, call_instr);

    if (result != NULL) {
      result->type = PLAIN_OPERAND;
      result->val = dst;
    }
    return instrs;
  } else {
    // indirect call
    if (func_expr_type == NULL) {
      tac_error_at(expr->loc, "indirect call missing callee type");
      return tac_instr_list(NULL);
    }

    // AST:
    // func(arg0, arg1, ...)
    // TAC:
    // tmp <- <func>
    // <arg0>, <arg1>, ...
    // Call tmp -> dst
    struct Val* tmp = make_temp(func_name, func_expr_type);
    struct TACInstrList func_instrs = expr_to_TAC_convert(func_name, func_expr, tmp);

    struct TACInstr* call_instr = tac_instr_create(is_tail_call ? TACTAIL_CALL_INDIRECT : TACCALL_INDIRECT);
    call_instr->instr.tac_call_indirect.func = tmp;
    call_instr->instr.tac_call_indirect.dst = dst;
    call_instr->instr.tac_call_indirect.args = args;
    call_instr->instr.tac_call_indirect.num_args = num_args;

    struct TACInstrList instrs = tac_instr_list(NULL);
    concat_TAC_instrs(&instrs, func_instrs);
    concat_TAC_instrs(&instrs, arg_instrs);
    tac_emit(&instrs, call_instr);

    if (result != NULL) {
      result->type = PLAIN_OPERAND;
      result->val = dst;
    }
    return instrs;
  }
}

// Load a scalar lvalue represented by a pointer or an aggregate subobject.
// Precondition: location has type DEREFERENCED_POINTER or SUB_OBJECT. The
// caller has already emitted the code that computes its base exactly once.
static struct TACInstrList load_indirect_lvalue(struct ExprResult* location,
                                                struct Type* object_type,
                                                struct Val* dst) {
  bool is_volatile = type_is_volatile(object_type);
  if (location->type == DEREFERENCED_POINTER) {
    struct TACInstr* load_instr = tac_instr_create(
        is_volatile ? TACVOLATILE_LOAD : TACLOAD);
    load_instr->instr.tac_load.dst = dst;
    load_instr->instr.tac_load.src_ptr = location->val;
    load_instr->instr.tac_load.offset = location->offset;
    return tac_instr_list(load_instr);
  }

  struct TACInstr* copy_instr = tac_instr_create(
      is_volatile ? TACVOLATILE_COPY_FROM_OFFSET : TACCOPY_FROM_OFFSET);
  copy_instr->instr.tac_copy_from_offset.dst = dst;
  copy_instr->instr.tac_copy_from_offset.src = location->base;
  copy_instr->instr.tac_copy_from_offset.offset = location->offset;
  return tac_instr_list(copy_instr);
}

// Store a scalar value into a pointer or aggregate subobject lvalue.
// Precondition: location has type DEREFERENCED_POINTER or SUB_OBJECT.
static struct TACInstrList store_indirect_lvalue(struct ExprResult* location,
                                                 struct Type* object_type,
                                                 struct Val* src) {
  bool is_volatile = type_is_volatile(object_type);
  if (location->type == DEREFERENCED_POINTER) {
    struct TACInstr* store_instr = tac_instr_create(
        is_volatile ? TACVOLATILE_STORE : TACSTORE);
    store_instr->instr.tac_store.dst_ptr = location->val;
    store_instr->instr.tac_store.src = src;
    store_instr->instr.tac_store.offset = location->offset;
    store_instr->instr.tac_store.dst_type = object_type;
    return tac_instr_list(store_instr);
  }

  struct TACInstr* copy_instr = tac_instr_create(
      is_volatile ? TACVOLATILE_COPY_TO_OFFSET : TACCOPY_TO_OFFSET);
  copy_instr->instr.tac_copy_to_offset.dst = location->base;
  copy_instr->instr.tac_copy_to_offset.offset = location->offset;
  copy_instr->instr.tac_copy_to_offset.src = src;
  copy_instr->instr.tac_copy_to_offset.dst_type = object_type;
  return tac_instr_list(copy_instr);
}

// Scale an integer offset by the size of ptr_type's referent for pointer
// arithmetic: emits `Binary Mul scaled, offset, sizeof(*ptr)` and returns
// scaled, a fresh temp of offset_type.
static struct Val* emit_pointer_scale(struct Slice* func_name, struct TACInstrList* instrs,
                                      struct Val* offset, struct Type* offset_type,
                                      struct Type* ptr_type) {
  struct Type* ref_type = ptr_type->type_data.pointer_type.referenced_type;
  int scale = (int)get_type_size(ref_type);
  struct Val* scaled = make_temp(func_name, offset_type);
  tac_emit(instrs, tac_binary_of(binop_to_aluop(MUL_OP, offset_type), scaled, offset,
                                 tac_make_const((uint64_t)scale, offset_type)));
  return scaled;
}

// Lower an expression and ensure the result is a plain operand.
// Returns TAC instructions; out_val receives the computed value if provided.
struct TACInstrList expr_to_TAC_convert(struct Slice* func_name, struct Expr* expr, struct Val* dst) {
  struct ExprResult raw_result;
  struct TACInstrList instrs = expr_to_TAC(func_name, expr, &raw_result);

  switch (raw_result.type) {
    case PLAIN_OPERAND: {
      // AST:
      // expression used as value
      // TAC:
      // VolatileRead tmp, var    when var is volatile
      // (no-op)                  otherwise
      if (val_is_volatile_var(raw_result.val)) {
        struct Type* value_type = unqualify_type(raw_result.val->type);
        struct Val* tmp = make_temp(func_name, value_type);
        struct TACInstr* read_instr = tac_copy_of(TACVOLATILE_READ, tmp, raw_result.val);
        tac_emit(&instrs, read_instr);
        tac_copy_val(dst, tmp);
        return instrs;
      }
      if (dst != NULL) {
        tac_copy_val(dst, raw_result.val);
      }
      return instrs;
    }
    case DEREFERENCED_POINTER:
    case SUB_OBJECT: {
      // AST:
      // *ptr, struct.field, or ptr->field used as a value
      // TAC:
      // Load dst, [ptr + offset]  or  CopyFromOffset dst, base, offset
      // (volatile forms when the object is volatile)
      struct Type* value_type = type_is_volatile(expr->value_type)
                                    ? unqualify_type(expr->value_type)
                                    : expr->value_type;
      struct Val* tmp = make_temp(func_name, value_type);
      tac_copy_val(dst, tmp);
      concat_TAC_instrs(&instrs, load_indirect_lvalue(&raw_result, expr->value_type,
                                                      dst != NULL ? dst : tmp));
      return instrs;
    }
    default:
      tac_error_at(expr ? expr->loc : NULL, "unsupported ExprResult type in expr_to_TAC_convert");
      return tac_instr_list(NULL);
  }
}

// Lower `left, right`. The operator throws left's value away, so left is
// lowered for its effects only and is never asked for a value: a void left
// side, as in `(log_event(), x)`, has none. The result is a copy of right's
// value, and there is none when right is void, which makes the whole
// expression void.
static struct TACInstrList lower_comma_expr(struct Slice* func_name, struct Expr* expr,
                                            struct ExprResult* result) {
  struct BinaryExpr* comma = &expr->expr.bin_expr;
  // AST:
  // left, right
  // TAC:
  // <left>
  // <right>
  // Binary Mov dst, 0, right     (not when right is void)
  struct TACInstrList instrs = discarded_expr_to_TAC(func_name, comma->left);
  result->type = PLAIN_OPERAND;
  if (expr->value_type->type == VOID_TYPE) {
    concat_TAC_instrs(&instrs, discarded_expr_to_TAC(func_name, comma->right));
    result->val = NULL;
    return instrs;
  }

  struct Val* right_val = (struct Val*)arena_alloc(sizeof(struct Val));
  concat_TAC_instrs(&instrs, expr_to_TAC_convert(func_name, comma->right, right_val));
  // Mov ignores its first operand (TAC.h), so a zero stands there. The
  // result is a value in a temporary, so it does not keep the volatile of a
  // volatile right side (see lower_post_assign_expr).
  struct Val* dst = make_temp(func_name, unqualify_type(expr->value_type));
  tac_emit(&instrs, tac_binary_of(binop_to_aluop(COMMA_OP, expr->value_type), dst,
                                  tac_make_const(0, tac_builtin_type(INT_TYPE)), right_val));
  result->val = dst;
  return instrs;
}

// Lower a binary expression: the comma, short-circuit && and ||, comparisons,
// compound assignment, pointer arithmetic, and plain arithmetic.
static struct TACInstrList lower_binary_expr(struct Slice* func_name, struct Expr* expr,
                                             struct ExprResult* result) {
  struct BinaryExpr* bin_expr = &expr->expr.bin_expr;
  enum BinOp op = bin_expr->op;

  if (op == COMMA_OP) {
    return lower_comma_expr(func_name, expr, result);
  }

  if (op == BOOL_AND || op == BOOL_OR) {
    struct Val* left_val = (struct Val*)arena_alloc(sizeof(struct Val));
    struct Val* right_val = (struct Val*)arena_alloc(sizeof(struct Val));
    struct TACInstrList left_instrs = expr_to_TAC_convert(func_name, bin_expr->left, left_val);
    struct TACInstrList right_instrs = expr_to_TAC_convert(func_name, bin_expr->right, right_val);

    struct Val* dst = make_temp(func_name, expr->value_type);
    struct Slice* end_label = tac_make_label(func_name, "end");

    struct TACInstrList instrs = tac_instr_list(NULL);

    // AST:
    // left && right   OR   left || right
    // TAC:
    // Copy dst, <short-circuit default>
    // <left>
    // CondJump <cond> left, 0, end
    // <right>
    // Binary SetNE dst, right, 0
    // Label end
    // Default result matches the short-circuit outcome before evaluating RHS.
    struct TACInstr* init_copy = tac_copy_of(TACCOPY, dst, tac_make_const(op != BOOL_AND, tac_builtin_type(INT_TYPE)));
    tac_emit(&instrs, init_copy);
    concat_TAC_instrs(&instrs, left_instrs);

    // If the left side decides the result, skip RHS evaluation.
    struct TACInstr* jump_left = tac_cond_jump_of((op == BOOL_AND) ? CondE : CondNE, left_val, tac_make_const(0, left_val->type), end_label);

    tac_emit(&instrs, jump_left);
    concat_TAC_instrs(&instrs, right_instrs);

    // Once the left side has not decided it, the result is whether the right
    // side is nonzero, for && and || alike.
    tac_emit(&instrs, tac_binary_of(ALU_SET_NE, dst, right_val, tac_make_const(0, right_val->type)));

    struct TACInstr* end_label_instr = tac_label_at(end_label);
    tac_emit(&instrs, end_label_instr);

    result->type = PLAIN_OPERAND;
    result->val = dst;
    return instrs;
  }

  if (is_relational_op(op)) {
    return relational_to_TAC(func_name, expr, op, bin_expr->left, bin_expr->right, result);
  }

  if (is_compound_op(op)) {
    struct ExprResult lhs_result;
    struct TACInstrList lhs_instrs = expr_to_TAC(func_name, bin_expr->left, &lhs_result);

    struct Val* rhs_val = (struct Val*)arena_alloc(sizeof(struct Val));
    struct TACInstrList rhs_instrs = expr_to_TAC_convert(func_name, bin_expr->right, rhs_val);

    struct TACInstrList instrs = tac_instr_list(NULL);
    concat_TAC_instrs(&instrs, lhs_instrs);
    concat_TAC_instrs(&instrs, rhs_instrs);

    enum BinOp base_op = compound_to_binop(op);
    struct Type* lhs_type = bin_expr->left->value_type;
    struct Type* rhs_type = bin_expr->right->value_type;
    bool pointer_lhs = is_pointer_type(lhs_type);
    struct Type* op_type = lhs_type;
    if (!pointer_lhs && is_arithmetic_type(lhs_type) && is_arithmetic_type(rhs_type)) {
      if (base_op == BIT_SHL || base_op == BIT_SHR) {
        op_type = lhs_type;
      } else {
        op_type = get_common_type(lhs_type, rhs_type);
        if (op_type == NULL) {
          op_type = lhs_type;
        }
      }
    }

    // AST:
    // lhs <op>= rhs
    // TAC:
    // <lhs lvalue>
    // <rhs>
    // [read]     acc = lhs     VolatileRead, Load, or CopyFromOffset; none
    //                          for a non-volatile variable, updated in place
    // [optional] Binary Mul scaled = rhs * sizeof(*lhs)
    // Binary op acc, acc, rhs_or_scaled
    // [write]    lhs = acc     VolatileWrite, Store, or CopyToOffset; none
    //                          when updated in place
    bool in_place = lhs_result.type == PLAIN_OPERAND && !val_is_volatile_var(lhs_result.val);
    struct Val* acc = lhs_result.val;
    if (lhs_result.type == PLAIN_OPERAND) {
      if (!in_place) {
        acc = make_temp(func_name, unqualify_type(lhs_type));
        tac_emit(&instrs, tac_copy_of(TACVOLATILE_READ, acc, lhs_result.val));
      }
    } else if (lhs_result.type == DEREFERENCED_POINTER || lhs_result.type == SUB_OBJECT) {
      // The left side's base was evaluated once above. Read its current
      // value after the right side, then update the same location.
      acc = make_temp(func_name, unqualify_type(expr->value_type));
      concat_TAC_instrs(&instrs, load_indirect_lvalue(&lhs_result, lhs_type, acc));
    } else {
      tac_error_at(expr->loc, "unsupported compound assignment lvalue");
    }

    struct Val* rhs_for_op = rhs_val;
    if (pointer_lhs && (base_op == ADD_OP || base_op == SUB_OP) && is_arithmetic_type(rhs_type)) {
      rhs_for_op = emit_pointer_scale(func_name, &instrs, rhs_val, rhs_type, lhs_type);
    }

    bool needs_unsigned_div = !pointer_lhs &&
        (base_op == DIV_OP || base_op == MOD_OP) &&
        is_signed_type(op_type) &&
        (get_type_size(op_type) > get_type_size(lhs_type)) &&
        !is_signed_type(lhs_type);
    // A right shift, quotient or remainder depends on the sign of its left
    // operand, and a value narrower than int is kept as raw bits with the
    // rest of its register zero. C performs these in int (or unsigned int,
    // when the right side is one), so a signed char or short on the left is
    // sign-extended into a temporary of that type, operated on there, and
    // narrowed back. The other compound operators give the same low bits
    // either way and are done in place.
    struct Type* int_type = tac_builtin_type(INT_TYPE);
    struct Type* wide_type = base_op == BIT_SHR ? int_type : op_type;
    bool widen_signed_lhs = !pointer_lhs &&
        (base_op == BIT_SHR || base_op == DIV_OP || base_op == MOD_OP) &&
        is_arithmetic_type(lhs_type) && is_signed_type(lhs_type) &&
        get_type_size(lhs_type) < get_type_size(int_type) &&
        get_type_size(wide_type) == get_type_size(int_type);
    if (needs_unsigned_div) {
      // Signed division/modulo in a wider type with a narrower unsigned lhs
      // must zero-extend the lhs first; the 32-bit backend emulates it with
      // unsigned operations and a sign fix-up.
      concat_TAC_instrs(&instrs, emit_unsigned_lhs_signed_divmod(func_name, acc, acc, rhs_for_op,
                                                                 rhs_for_op->type,
                                                                 base_op == MOD_OP));
    } else if (widen_signed_lhs) {
      // AST:
      // lhs >>= rhs   (also /= and %=), lhs a signed char or short
      // TAC:
      // Extend wide, acc
      // Binary op wide, wide, rhs
      // Trunc acc, wide
      struct Val* wide = make_temp(func_name, wide_type);
      struct TACInstr* extend_instr = tac_instr_create(TACEXTEND);
      extend_instr->instr.tac_extend.dst = wide;
      extend_instr->instr.tac_extend.src = acc;
      extend_instr->instr.tac_extend.src_size = get_type_size(lhs_type);
      tac_emit(&instrs, extend_instr);
      tac_emit(&instrs, tac_binary_of(binop_to_aluop(base_op, wide_type), wide, wide, rhs_for_op));
      struct TACInstr* trunc_instr = tac_instr_create(TACTRUNC);
      trunc_instr->instr.tac_trunc.dst = acc;
      trunc_instr->instr.tac_trunc.src = wide;
      trunc_instr->instr.tac_trunc.target_size = get_type_size(lhs_type);
      tac_emit(&instrs, trunc_instr);
    } else {
      tac_emit(&instrs, tac_binary_of(binop_to_aluop(base_op, op_type), acc, acc, rhs_for_op));
    }

    if (lhs_result.type != PLAIN_OPERAND) {
      concat_TAC_instrs(&instrs, store_indirect_lvalue(&lhs_result, lhs_type, acc));
    } else if (!in_place) {
      tac_emit(&instrs, tac_copy_of(TACVOLATILE_WRITE, lhs_result.val, acc));
    }
    result->type = PLAIN_OPERAND;
    result->val = acc;
    return instrs;
  }

  if (op == ADD_OP || op == SUB_OP) {
    struct Type* left_type = bin_expr->left->value_type;
    struct Type* right_type = bin_expr->right->value_type;

    bool left_ptr = is_pointer_type(left_type);
    bool right_ptr = is_pointer_type(right_type);

    struct Val* left_val = (struct Val*)arena_alloc(sizeof(struct Val));
    struct Val* right_val = (struct Val*)arena_alloc(sizeof(struct Val));
    struct TACInstrList left_instrs = expr_to_TAC_convert(func_name, bin_expr->left, left_val);
    struct TACInstrList right_instrs = expr_to_TAC_convert(func_name, bin_expr->right, right_val);

    struct TACInstrList instrs = tac_instr_list(NULL);
    concat_TAC_instrs(&instrs, left_instrs);
    concat_TAC_instrs(&instrs, right_instrs);

    if (!left_ptr && !right_ptr) {
      // AST:
      // left +/- right (non-pointer)
      // TAC:
      // <left>
      // <right>
      // Binary op dst, left, right
      struct Val* dst = make_temp(func_name, expr->value_type);
      struct TACInstr* bin_instr = tac_binary_of(binop_to_aluop(op, expr->value_type), dst, left_val, right_val);
      tac_emit(&instrs, bin_instr);
      result->type = PLAIN_OPERAND;
      result->val = dst;
      return instrs;
    }

    if (op == ADD_OP && left_ptr && is_arithmetic_type(right_type)) {
      // AST:
      // ptr + int
      // TAC:
      // <ptr>
      // <int>
      // Binary Mul scaled = int * sizeof(T)
      // Binary Add dst, ptr, scaled
      struct Val* scaled = emit_pointer_scale(func_name, &instrs, right_val, right_type, left_type);

      struct Val* dst = make_temp(func_name, expr->value_type);
      struct TACInstr* add_instr = tac_binary_of(binop_to_aluop(ADD_OP, expr->value_type), dst, left_val, scaled);
      tac_emit(&instrs, add_instr);

      result->type = PLAIN_OPERAND;
      result->val = dst;
      return instrs;
    }

    if (op == ADD_OP && right_ptr && is_arithmetic_type(left_type)) {
      // AST:
      // int + ptr
      // TAC:
      // <int>
      // <ptr>
      // Binary Mul scaled = int * sizeof(T)
      // Binary Add dst, scaled, ptr
      struct Val* scaled = emit_pointer_scale(func_name, &instrs, left_val, left_type, right_type);

      struct Val* dst = make_temp(func_name, expr->value_type);
      struct TACInstr* add_instr = tac_binary_of(binop_to_aluop(ADD_OP, expr->value_type), dst, scaled, right_val);
      tac_emit(&instrs, add_instr);

      result->type = PLAIN_OPERAND;
      result->val = dst;
      return instrs;
    }

    if (op == SUB_OP && left_ptr && is_arithmetic_type(right_type)) {
      // AST:
      // ptr - int
      // TAC:
      // <ptr>
      // <int>
      // Binary Mul scaled = int * sizeof(T)
      // Binary Sub dst, ptr, scaled
      struct Val* scaled = emit_pointer_scale(func_name, &instrs, right_val, right_type, left_type);

      struct Val* dst = make_temp(func_name, expr->value_type);
      struct TACInstr* sub_instr = tac_binary_of(binop_to_aluop(SUB_OP, expr->value_type), dst, left_val, scaled);
      tac_emit(&instrs, sub_instr);

      result->type = PLAIN_OPERAND;
      result->val = dst;
      return instrs;
    }

    tac_error_at(expr->loc, "invalid pointer arithmetic in binary operation");
    return tac_instr_list(NULL);
  }

  {
    struct Val* left_val = (struct Val*)arena_alloc(sizeof(struct Val));
    struct Val* right_val = (struct Val*)arena_alloc(sizeof(struct Val));
    struct TACInstrList left_instrs = expr_to_TAC_convert(func_name, bin_expr->left, left_val);
    struct TACInstrList right_instrs = expr_to_TAC_convert(func_name, bin_expr->right, right_val);

    struct Val* dst = make_temp(func_name, expr->value_type);
    // AST:
    // left <op> right
    // TAC:
    // <left>
    // <right>
    // Binary op dst, left, right
    struct TACInstr* bin_instr = tac_binary_of(binop_to_aluop(op, expr->value_type), dst, left_val, right_val);

    struct TACInstrList instrs = tac_instr_list(NULL);
    concat_TAC_instrs(&instrs, left_instrs);
    concat_TAC_instrs(&instrs, right_instrs);
    tac_emit(&instrs, bin_instr);

    result->type = PLAIN_OPERAND;
    result->val = dst;
    return instrs;
  }
}

// Lower `lhs = rhs`. The result is the stored value.
static struct TACInstrList lower_assign_expr(struct Slice* func_name, struct Expr* expr,
                                             struct ExprResult* result) {
  struct AssignExpr* assign_expr = &expr->expr.assign_expr;
  struct ExprResult lhs_result;
  struct TACInstrList lhs_instrs = expr_to_TAC(func_name, assign_expr->left, &lhs_result);

  struct Val* rhs_val = (struct Val*)arena_alloc(sizeof(struct Val));
  struct TACInstrList rhs_instrs = expr_to_TAC_convert(func_name, assign_expr->right, rhs_val);

  struct TACInstrList instrs = tac_instr_list(NULL);
  concat_TAC_instrs(&instrs, lhs_instrs);
  concat_TAC_instrs(&instrs, rhs_instrs);

  if (lhs_result.type == PLAIN_OPERAND) {
    // AST:
    // lhs = rhs (plain lvalue)
    // TAC:
    // <lhs lvalue>
    // <rhs>
    // Copy lhs, rhs    or VolatileWrite when lhs is volatile
    bool lhs_volatile = val_is_volatile_var(lhs_result.val);
    struct TACInstr* copy_instr = tac_copy_of(lhs_volatile ? TACVOLATILE_WRITE : TACCOPY, lhs_result.val, rhs_val);
    tac_emit(&instrs, copy_instr);

    result->type = PLAIN_OPERAND;
    // A volatile assignment yields the stored value. Re-reading the object
    // would be a second volatile access.
    result->val = lhs_volatile ? rhs_val : lhs_result.val;
    return instrs;
  }

  if (lhs_result.type == DEREFERENCED_POINTER || lhs_result.type == SUB_OBJECT) {
    // AST:
    // *ptr = rhs  OR  struct.field = rhs  OR  ptr->field = rhs
    // TAC:
    // <ptr or base>
    // <rhs>
    // Store [ptr + offset], rhs  or  CopyToOffset base, offset, rhs
    // (volatile forms when the object is volatile)
    concat_TAC_instrs(&instrs, store_indirect_lvalue(&lhs_result, assign_expr->left->value_type,
                                                     rhs_val));
    result->type = PLAIN_OPERAND;
    result->val = rhs_val;
    return instrs;
  }

  tac_error_at(expr->loc, "invalid assignment target");
  return tac_instr_list(NULL);
}

// Lower postfix ++/--: the result is the value before the update.
static struct TACInstrList lower_post_assign_expr(struct Slice* func_name, struct Expr* expr,
                                                  struct ExprResult* result) {
  struct PostAssignExpr* post_assign = &expr->expr.post_assign_expr;
  if (post_assign->expr == NULL) {
    tac_error_at(expr->loc, "post-assignment requires an lvalue");
    return tac_instr_list(NULL);
  }

  struct ExprResult lhs_result;
  struct TACInstrList lhs_instrs = expr_to_TAC(func_name, post_assign->expr, &lhs_result);

  enum BinOp bin_op = (post_assign->op == POST_INC) ? ADD_OP : SUB_OP;
  struct Val* step_val = tac_make_const(1, tac_builtin_type(INT_TYPE));
  if (is_pointer_type(expr->value_type)) {
    struct Type* ref_type = expr->value_type->type_data.pointer_type.referenced_type;
    step_val = tac_make_const((uint64_t)get_type_size(ref_type),
                              tac_builtin_type(INT_TYPE));
  }

  // The old value is held in a temporary, which is no volatile object even
  // when the operand is one. With the qualifier left on, every use of the
  // value would be lowered as one more read of a volatile object
  // (val_is_volatile_var).
  struct Val* old_val = make_temp(func_name, unqualify_type(expr->value_type));
  struct TACInstrList instrs = tac_instr_list(NULL);
  concat_TAC_instrs(&instrs, lhs_instrs);

  if (lhs_result.type == PLAIN_OPERAND) {
    struct Val* src = lhs_result.val;
    bool src_volatile = val_is_volatile_var(src);

    // AST:
    // x++ or x--
    // TAC:
    // Copy old, x          or VolatileRead when x is volatile
    // Binary op new, old, step
    // Copy x, new          or VolatileWrite when x is volatile
    struct TACInstr* copy_instr = tac_copy_of(src_volatile ? TACVOLATILE_READ : TACCOPY, old_val, src);
    tac_emit(&instrs, copy_instr);

    struct Val* updated = src_volatile ? make_temp(func_name, unqualify_type(expr->value_type)) : src;
    struct TACInstr* bin_instr = tac_binary_of(binop_to_aluop(bin_op, expr->value_type), updated, src_volatile ? old_val : src, step_val);
    tac_emit(&instrs, bin_instr);

    if (src_volatile) {
      struct TACInstr* write_instr = tac_copy_of(TACVOLATILE_WRITE, src, updated);
      tac_emit(&instrs, write_instr);
    }

    result->type = PLAIN_OPERAND;
    result->val = old_val;
    return instrs;
  }

  if (lhs_result.type == DEREFERENCED_POINTER || lhs_result.type == SUB_OBJECT) {
    // Preserve the original value as the result of postfix update while
    // writing the incremented/decremented value to the same lvalue.
    concat_TAC_instrs(&instrs,
                      load_indirect_lvalue(&lhs_result, expr->value_type, old_val));

    struct Val* new_val = make_temp(func_name, expr->value_type);
    struct TACInstr* bin_instr = tac_binary_of(binop_to_aluop(bin_op, expr->value_type), new_val, old_val, step_val);
    tac_emit(&instrs, bin_instr);

    concat_TAC_instrs(&instrs,
                      store_indirect_lvalue(&lhs_result, expr->value_type, new_val));

    result->type = PLAIN_OPERAND;
    result->val = old_val;
    return instrs;
  }

  tac_error_at(expr->loc, "post-assignment requires an lvalue");
  return tac_instr_list(NULL);
}

// Lower `cond ? left : right` with branches so only one arm is evaluated.
static struct TACInstrList lower_conditional_expr(struct Slice* func_name, struct Expr* expr,
                                                  struct ExprResult* result) {
  struct ConditionalExpr* cond_expr = &expr->expr.conditional_expr;

  struct TACInstrList instrs = tac_instr_list(NULL);

  struct Val* left_val = (struct Val*)arena_alloc(sizeof(struct Val));
  struct TACInstrList left_instrs = expr_to_TAC_convert(func_name, cond_expr->left, left_val);

  struct Val* right_val = (struct Val*)arena_alloc(sizeof(struct Val));
  struct TACInstrList right_instrs = expr_to_TAC_convert(func_name, cond_expr->right, right_val);

  struct Slice* else_label = tac_make_label(func_name, "else");
  struct Slice* end_label = tac_make_label(func_name, "end");
  struct Val* dst = make_temp(func_name, expr->value_type);

  // AST:
  // cond ? left : right
  // TAC:
  // <cond, jumping to else when it is false>
  // <left>
  // Copy dst, left (if not void)
  // Jump end
  // Label else
  // <right>
  // Copy dst, right (if not void)
  // Label end

  // Branch on the condition directly, as an `if` does, instead of
  // materializing it as 0 or 1 and testing that.
  concat_TAC_instrs(&instrs, cond_to_TAC(func_name, cond_expr->condition, else_label, true));

  concat_TAC_instrs(&instrs, left_instrs);

  if (expr->value_type->type != VOID_TYPE){
    struct TACInstr* copy_left = tac_copy_of(TACCOPY, dst, left_val);
    tac_emit(&instrs, copy_left);
  }

  struct TACInstr* jump_end = tac_jump_to(end_label);
  tac_emit(&instrs, jump_end);

  struct TACInstr* else_label_instr = tac_label_at(else_label);
  tac_emit(&instrs, else_label_instr);

  concat_TAC_instrs(&instrs, right_instrs);

  if (expr->value_type->type != VOID_TYPE){
    struct TACInstr* copy_right = tac_copy_of(TACCOPY, dst, right_val);
    tac_emit(&instrs, copy_right);
  }

  struct TACInstr* end_label_instr = tac_label_at(end_label);
  tac_emit(&instrs, end_label_instr);

  result->type = PLAIN_OPERAND;
  result->val = dst;
  return instrs;
}

// Lower an integer literal to a typed constant.
static struct TACInstrList lower_lit_expr(struct Slice* func_name, struct Expr* expr,
                                          struct ExprResult* result) {
  struct LitExpr* lit = &expr->expr.lit_expr;
  uint64_t const_value = 0;
  switch (lit->type) {
    case INT_CONST:
      const_value = (uint64_t)(int64_t)lit->value.int_val;
      break;
    case UINT_CONST:
      const_value = (uint64_t)lit->value.uint_val;
      break;
    case LONG_CONST:
      const_value = (uint64_t)(int64_t)lit->value.long_val;
      break;
    case ULONG_CONST:
      const_value = (uint64_t)lit->value.ulong_val;
      break;
    default:
      tac_error_at(expr->loc, "unknown literal type in TAC lowering");
      return tac_instr_list(NULL);
  }

  result->type = PLAIN_OPERAND;
  result->val = tac_make_const(const_value, expr->value_type);
  return tac_instr_list(NULL);
}

// Lower a unary operator; `!` becomes a comparison against zero.
static struct TACInstrList lower_unary_expr(struct Slice* func_name, struct Expr* expr,
                                            struct ExprResult* result) {
  struct UnaryExpr* unary_expr = &expr->expr.un_expr;
  if (unary_expr->op == BOOL_NOT) {
    struct Val* src_val = (struct Val*)arena_alloc(sizeof(struct Val));
    struct TACInstrList src_instrs = expr_to_TAC_convert(func_name, unary_expr->expr, src_val);

    struct Val* dst = make_temp(func_name, expr->value_type);

    struct TACInstrList instrs = tac_instr_list(NULL);

    // AST:
    // !expr
    // TAC:
    // <expr>
    // Binary SetE dst, src, 0
    concat_TAC_instrs(&instrs, src_instrs);
    tac_emit(&instrs, tac_binary_of(ALU_SET_E, dst, src_val, tac_make_const(0, src_val->type)));

    result->type = PLAIN_OPERAND;
    result->val = dst;
    return instrs;
  }

  struct Val* src_val = (struct Val*)arena_alloc(sizeof(struct Val));
  struct TACInstrList src_instrs = expr_to_TAC_convert(func_name, unary_expr->expr, src_val);
  struct Val* dst = make_temp(func_name, expr->value_type);

  // AST:
  // op expr
  // TAC:
  // <expr>
  // Unary op dst, src
  struct TACInstr* un_instr = tac_unary_of(unary_expr->op, dst, src_val);

  struct TACInstrList instrs = tac_instr_list(NULL);
  concat_TAC_instrs(&instrs, src_instrs);
  tac_emit(&instrs, un_instr);

  result->type = PLAIN_OPERAND;
  result->val = dst;
  return instrs;
}

// Lower a cast: truncation, sign or zero extension, or a plain copy.
static struct TACInstrList lower_cast_expr(struct Slice* func_name, struct Expr* expr,
                                           struct ExprResult* result) {
  struct CastExpr* cast_expr = &expr->expr.cast_expr;
  if (cast_expr->target->type == VOID_TYPE) {
    // (void)e: e is lowered for its effects, and the cast has no value.
    result->type = PLAIN_OPERAND;
    result->val = NULL;
    return discarded_expr_to_TAC(func_name, cast_expr->expr);
  }

  struct Val* src_val = (struct Val*)arena_alloc(sizeof(struct Val));
  struct TACInstrList src_instrs = expr_to_TAC_convert(func_name, cast_expr->expr, src_val);

  size_t target_size = get_type_size(cast_expr->target);
  size_t src_size = get_type_size(cast_expr->expr->value_type);
  if (target_size == 0 || src_size == 0) {
    tac_error_at(expr->loc, "unsupported cast between sizes %zu and %zu", target_size, src_size);
    return tac_instr_list(NULL);
  }

  struct Type* source_type = cast_expr->expr->value_type;
  if (target_size == src_size &&
      target_size < get_type_size(tac_builtin_type(INT_TYPE)) &&
      is_arithmetic_type(cast_expr->target) && is_arithmetic_type(source_type) &&
      is_signed_type(cast_expr->target) != is_signed_type(source_type)) {
    // A cast between the signed and unsigned type of one width narrower than
    // int keeps the bits but changes how the value widens afterwards:
    // (unsigned char)c zero-extends where c sign-extends. Whether a later
    // widening needs an instruction is decided from the type of the
    // expression (see below), while the constant folder and the TAC
    // interpreter read an operand by the type of its Val. Returning the
    // source Val here left them reading (unsigned char)c as a signed char, so
    // `(unsigned char)c == 255` was folded to false for c == -1. Give the
    // result its own temporary of the target type. In generated code the
    // truncation leaves a register that already holds raw bits unchanged.
    // AST:
    // (T)expr
    // TAC:
    // <expr>
    // Trunc dst, src
    struct Val* dst = make_temp(func_name, cast_expr->target);
    struct TACInstr* trunc_instr = tac_instr_create(TACTRUNC);
    trunc_instr->instr.tac_trunc.dst = dst;
    trunc_instr->instr.tac_trunc.src = src_val;
    trunc_instr->instr.tac_trunc.target_size = target_size;
    tac_emit(&src_instrs, trunc_instr);

    result->type = PLAIN_OPERAND;
    result->val = dst;
    return src_instrs;
  }

  if (target_size == src_size ||
    (target_size > src_size && is_unsigned_type(cast_expr->expr->value_type))) {
    // No-op cast between same-size types, or zero-extend to larger unsigned type.
    // AST:
    // (T)expr
    // TAC:
    // <expr>
    result->type = PLAIN_OPERAND;
    result->val = src_val;
    return src_instrs;
  }

  if (target_size < src_size) {
    // Narrow the value to the destination width before storing it.
    struct Val* dst = make_temp(func_name, cast_expr->target);
    // AST:
    // (T)expr
    // TAC:
    // <expr>
    // Trunc dst, src

    struct TACInstr* trunc_instr = tac_instr_create(TACTRUNC);
    trunc_instr->instr.tac_trunc.dst = dst;
    trunc_instr->instr.tac_trunc.src = src_val;
    trunc_instr->instr.tac_trunc.target_size = target_size;


    tac_emit(&src_instrs, trunc_instr);

    result->type = PLAIN_OPERAND;
    result->val = dst;
    return src_instrs;
  }

  // Only widening a signed source remains (equal sizes and unsigned widening
  // were copies above, narrowing was a truncation), so sign-extend.
  // AST:
  // (T)expr
  // TAC:
  // <expr>
  // Extend dst, src
  struct Val* dst = make_temp(func_name, cast_expr->target);
  struct TACInstr* extend_instr = tac_instr_create(TACEXTEND);
  extend_instr->instr.tac_extend.dst = dst;
  extend_instr->instr.tac_extend.src = src_val;
  extend_instr->instr.tac_extend.src_size = src_size;
  tac_emit(&src_instrs, extend_instr);

  result->type = PLAIN_OPERAND;
  result->val = dst;
  return src_instrs;
}

// Lower `&expr`; for lvalues that are already addresses no code is needed.
static struct TACInstrList lower_addr_of_expr(struct Slice* func_name, struct Expr* expr,
                                              struct ExprResult* result) {
  struct AddrOfExpr* addr_expr = &expr->expr.addr_of_expr;
  struct ExprResult inner_result;
  struct TACInstrList instrs = expr_to_TAC(func_name, addr_expr->expr, &inner_result);

  if (inner_result.type == PLAIN_OPERAND) {
    struct Val* dst = make_temp(func_name, expr->value_type);
    // AST:
    // &lvalue
    // TAC:
    // <lvalue>
    // GetAddress dst, lvalue
    struct TACInstr* addr_instr = tac_instr_create(TACGET_ADDRESS);
    addr_instr->instr.tac_get_address.dst = dst;
    addr_instr->instr.tac_get_address.src = inner_result.val;
    tac_emit(&instrs, addr_instr);

    result->type = PLAIN_OPERAND;
    result->val = dst;
    return instrs;
  }

  if (inner_result.type == DEREFERENCED_POINTER) {
    // &(*p) collapses to p, so reuse the pointer operand directly. A folded
    // member or constant-index offset (&p->field, &p[3]) must be added now,
    // since the address itself is the value.
    if (inner_result.offset != 0) {
      struct Val* adjusted_ptr = make_temp(func_name, expr->value_type);
      struct TACInstr* offset_instr = tac_binary_of(ALU_ADD, adjusted_ptr, inner_result.val,
                                                    tac_make_const((uint64_t)inner_result.offset,
                                                                   tac_builtin_type(UINT_TYPE)));
      tac_emit(&instrs, offset_instr);
      result->val = adjusted_ptr;
    } else {
      result->val = inner_result.val;
    }

    result->type = PLAIN_OPERAND;
    return instrs;
  }

  if (inner_result.type == SUB_OBJECT) {
    struct Val* dst = make_temp(func_name, expr->value_type);
    // AST:
    // &struct.field  OR  &ptr->field
    // TAC:
    // <base_ptr>
    // GetAddress dst, base_ptr
    // Binary Add dst, dst, offset
    struct TACInstr* addr_instr = tac_instr_create(TACGET_ADDRESS);
    addr_instr->instr.tac_get_address.dst = dst;
    addr_instr->instr.tac_get_address.src = tac_make_var(inner_result.base, 
      tac_builtin_type(UINT_TYPE));



    struct TACInstr* offset_instr = tac_binary_of(ALU_ADD, dst, dst, tac_make_const((uint64_t)inner_result.offset, tac_builtin_type(UINT_TYPE)));

    tac_emit(&instrs, addr_instr);
    tac_emit(&instrs, offset_instr);

    result->type = PLAIN_OPERAND;
    result->val = dst;
    return instrs;
  }

  tac_error_at(expr->loc, "invalid address-of operand");
  return tac_instr_list(NULL);
}

// Lower `array[index]` as a dereference of scaled pointer arithmetic.
static struct TACInstrList lower_subscript_expr(struct Slice* func_name, struct Expr* expr,
                                                struct ExprResult* result) {
  struct SubscriptExpr* sub_expr = &expr->expr.subscript_expr;


  struct TACInstrList instrs = tac_instr_list(NULL);

  // A literal index needs no runtime arithmetic: its byte offset is a
  // constant. C literals are never negative, so neither is the offset.
  if (sub_expr->index->type == LIT) {
    if (sub_expr->array->type == ADDR_OF &&
        sub_expr->array->expr.addr_of_expr.expr->type == VAR) {
      // `arr[3]` on a named array (which decays to &arr) is a fixed subobject
      // of that variable, like a struct member: CopyFrom/ToOffset, no pointer.
      result->type = SUB_OBJECT;
      result->base = sub_expr->array->expr.addr_of_expr.expr->expr.var_expr.name;
      result->offset = sub_expr->index->expr.lit_expr.value.uint_val * get_type_size(expr->value_type);
      return instrs;
    } else {
      // `p[3]`: evaluate the pointer and fold the offset into the Load/Store.
      struct Val* base_ptr_val = (struct Val*)arena_alloc(sizeof(struct Val));
      struct TACInstrList base_ptr_instrs = expr_to_TAC_convert(func_name, sub_expr->array, base_ptr_val);
      concat_TAC_instrs(&instrs, base_ptr_instrs);

      result->type = DEREFERENCED_POINTER;
      result->val = base_ptr_val;
      result->offset = sub_expr->index->expr.lit_expr.value.uint_val * get_type_size(expr->value_type);
      return instrs;
    }
  }

  // Variable index: evaluate the pointer and index, scale the index, and add.
  struct Val* base_ptr_val = (struct Val*)arena_alloc(sizeof(struct Val));
  struct TACInstrList base_ptr_instrs = expr_to_TAC_convert(func_name, sub_expr->array, base_ptr_val);
  concat_TAC_instrs(&instrs, base_ptr_instrs);

  struct Val* index_val = (struct Val*)arena_alloc(sizeof(struct Val));
  struct TACInstrList index_instrs = expr_to_TAC_convert(func_name, sub_expr->index, index_val);
  concat_TAC_instrs(&instrs, index_instrs);

  // AST:
  // base_ptr[index]
  // TAC:
  // <base_ptr>
  // <index>
  // Binary Mul offset = index * sizeof(T)   (Binary Shl by log2 when sizeof(T)
  //                                          is a power of two)
  // Binary Add addr = base_ptr + offset
  //
  // The offset is computed in the index expression's type, which typechecking
  // converted to int. The lowered value can still carry a narrower type: a
  // widening cast of an unsigned value is elided because the value is already
  // zero-extended, so index_val->type may be unsigned char or unsigned short.
  // Scaling in that type would truncate the offset.
  struct Type* ref_type = expr->value_type;
  size_t scale = get_type_size(ref_type);
  struct Type* index_type = sub_expr->index->value_type;
  struct Val* offset = make_temp(func_name, index_type);

  if (is_power_of_two(scale)) {
    unsigned log_scale = log2_size(scale);
    struct TACInstr* shl_instr = tac_binary_of(binop_to_aluop(BIT_SHL, index_type), offset, index_val, tac_make_const((uint64_t)log_scale, index_type));
    tac_emit(&instrs, shl_instr);
  } else {
    struct TACInstr* mul_instr = tac_binary_of(binop_to_aluop(MUL_OP, index_type), offset, index_val, tac_make_const((uint64_t)scale, index_type));
    tac_emit(&instrs, mul_instr);
  }

  struct Val* addr = make_temp(func_name, tac_builtin_type(UINT_TYPE));
  struct TACInstr* add_instr = tac_binary_of(binop_to_aluop(ADD_OP, addr->type), addr, base_ptr_val, offset);
  tac_emit(&instrs, add_instr);

  result->type = DEREFERENCED_POINTER;
  result->val = addr;
  result->offset = 0;
  return instrs;
}

// Lower a string literal to its static array (or a pointer to it).
static struct TACInstrList lower_string_expr(struct Slice* func_name, struct Expr* expr,
                                             struct ExprResult* result) {
  struct StringExpr* str_expr = &expr->expr.string_expr;
  struct Val* str_label = make_str_label(str_expr);

  struct IdentAttr* const_attr = arena_alloc(sizeof(struct IdentAttr));
  const_attr->attr_type = CONST_ATTR;
  const_attr->is_defined = true;
  const_attr->storage = STATIC;
  const_attr->init.init_type = INITIAL;
  const_attr->init.init_list = arena_alloc(sizeof(struct InitList));
  const_attr->init.init_list->next = NULL;
  const_attr->init.init_list->value = arena_alloc(sizeof(struct StaticInit));
  const_attr->init.init_list->value->int_type = STRING_INIT;
  const_attr->init.init_list->value->value.string = str_expr->string;
  // Ensure the emitted data includes the null terminator via explicit padding.
  size_t array_size = str_expr->string->len + 1;
  size_t element_size = get_type_size(&kCharType);
  if (str_expr->string->len < array_size) {
    struct InitList* pad_node = arena_alloc(sizeof(struct InitList));
    pad_node->value = arena_alloc(sizeof(struct StaticInit));
    pad_node->value->int_type = ZERO_INIT;
    pad_node->value->value.num = (array_size - str_expr->string->len) * element_size;
    pad_node->next = NULL;
    const_attr->init.init_list->next = pad_node;
  }

  symbol_table_insert(global_symbol_table, str_label->val.var_name, 
    expr->value_type, const_attr);

  result->type = PLAIN_OPERAND;
  result->val = tac_make_var(str_label->val.var_name, expr->value_type);
  return tac_instr_list(NULL);
}

// Lower a GNU statement expression; its value is the last expression statement.
static struct TACInstrList lower_stmt_expr_expr(struct Slice* func_name, struct Expr* expr,
                                                struct ExprResult* result) {
  struct StmtExpr* stmt_expr = &expr->expr.stmt_expr;
  if (stmt_expr->block == NULL) {
    tac_error_at(expr->loc, "empty statement expression in TAC lowering");
    return tac_instr_list(NULL);
  }

  struct Block* last_item = stmt_expr->block;
  while (last_item->next != NULL) {
    last_item = last_item->next;
  }

  struct TACInstrList instrs = tac_instr_list(NULL);
  size_t enclosing_cleanup_count = active_cleanup_count;

  for (struct Block* cur = stmt_expr->block; cur != NULL; cur = cur->next) {
    // loop though each item here instead of doing it recursively,
    // that way we can get the result from the last item easily
    struct TACInstrList item_instrs;
    bool is_last = (cur == last_item);

    switch (cur->item->type) {
      case STMT_ITEM: {
        struct Statement* stmt = cur->item->item.stmt;
        if (is_last && stmt->type == EXPR_STMT) {
          // Last expression statement provides the statement-expression value.
          struct Expr* tail_expr = stmt->statement.expr_stmt.expr;
          if (expr->value_type->type == VOID_TYPE) {
            item_instrs = expr_to_TAC_convert(func_name, tail_expr, NULL);
            result->type = PLAIN_OPERAND;
            result->val = NULL;
          } else {
            struct Val* dst = make_temp(func_name, expr->value_type);
            item_instrs = expr_to_TAC_convert(func_name, tail_expr, dst);
            result->type = PLAIN_OPERAND;
            result->val = dst;
          }
        } else {
          item_instrs = stmt_to_TAC(func_name, stmt);
          if (is_last) {
            result->type = PLAIN_OPERAND;
            result->val = NULL;
          }
        }

        if (debug_info_enabled) {
          struct TACInstr* boundary_before = tac_instr_create(TACBOUNDARY);
          boundary_before->instr.tac_boundary.loc = stmt->loc;
          struct TACInstrList boundary_before_list = tac_instr_list(boundary_before);
          concat_TAC_instrs(&boundary_before_list, item_instrs);
          item_instrs = boundary_before_list;
        }
        break;
      }
      case DCLR_ITEM: {
        item_instrs = local_dclr_to_TAC(func_name, cur->item->item.dclr);
        if (cur->item->item.dclr->type == VAR_DCLR) {
          note_cleanup_declaration(&cur->item->item.dclr->dclr.var_dclr);
        }
        if (debug_info_enabled) {
          const char* loc = declaration_loc(cur->item->item.dclr);
          if (loc != NULL) {
            struct TACInstr* boundary_dclr = tac_instr_create(TACBOUNDARY);
            boundary_dclr->instr.tac_boundary.loc = loc;
            struct TACInstrList boundary_dclr_list = tac_instr_list(boundary_dclr);
            concat_TAC_instrs(&boundary_dclr_list, item_instrs);
            item_instrs = boundary_dclr_list;
          }
        }
        if (is_last) {
          result->type = PLAIN_OPERAND;
          result->val = NULL;
        }
        break;
      }
      default:
        tac_error_at(expr->loc, "invalid block item type in statement expression");
        return tac_instr_list(NULL);
    }

    concat_TAC_instrs(&instrs, item_instrs);
  }

  active_cleanup_count = enclosing_cleanup_count;
  return instrs;
}

// Lower `object.member` to a sub-object of the containing aggregate.
static struct TACInstrList lower_dot_expr_expr(struct Slice* func_name, struct Expr* expr,
                                               struct ExprResult* result) {
  struct DotExpr* dot_expr = &expr->expr.dot_expr;
  struct ExprResult* base_result = (struct ExprResult*)arena_alloc(sizeof(struct ExprResult));
  struct TACInstrList base_instrs = expr_to_TAC(func_name, dot_expr->struct_expr, base_result);

  struct Type* base_type = dot_expr->struct_expr->value_type;
  struct MemberEntry* field_entry = get_struct_member(base_type, dot_expr->member);
  if (field_entry == NULL) {
    tac_error_at(expr->loc, "struct/union has no field named '%.*s'", (int)dot_expr->member->len, dot_expr->member->start);
    return tac_instr_list(NULL);
  }

  size_t field_offset = field_entry->offset;

  struct TACInstrList instrs = base_instrs;

  switch (base_result->type) {
    case PLAIN_OPERAND:
      // AST:
      // base.field
      // TAC:
      // <base>
      // Binary Add addr = base + offset
      if (base_result->val->val_type != VARIABLE) {
        tac_error_at(expr->loc, "invalid base expression for dot operator");
        return tac_instr_list(NULL);
      }
      result->type = SUB_OBJECT;  
      result->base = base_result->val->val.var_name;
      result->offset = field_offset;
      return instrs;
    case DEREFERENCED_POINTER:
      // AST:
      // (*base_ptr).field, or a member of one (p->in.field, q[2].field)
      // TAC:
      // <base_ptr>   (no instruction: the field offset is added to the
      //               offset the base already carries)
      result->type = DEREFERENCED_POINTER;
      result->val = base_result->val;
      result->offset = base_result->offset + field_offset;
      return instrs;
    case SUB_OBJECT:
      // AST:
      // base.sub_object.field
      // TAC:
      // <base.field>
      result->type = SUB_OBJECT;
      result->base = base_result->base;
      result->offset = base_result->offset + field_offset;
      return instrs;
    default:
      tac_error_at(expr->loc, "invalid base expression for dot operator");
      return tac_instr_list(NULL);
  }
}

// Lower `pointer->member` to a sub-object reached through the pointer.
static struct TACInstrList lower_arrow_expr_expr(struct Slice* func_name, struct Expr* expr,
                                                 struct ExprResult* result) {
  // AST:
  // base_ptr->field
  // TAC:
  // <base_ptr>   (no instruction: the result is DEREFERENCED_POINTER at
  //               base_ptr with the field offset, folded into the Load/Store)
  struct ArrowExpr* arrow_expr = &expr->expr.arrow_expr;
  struct Val* base_ptr_val = (struct Val*)arena_alloc(sizeof(struct Val));
  struct TACInstrList ptr_instrs = expr_to_TAC_convert(func_name, arrow_expr->pointer_expr, base_ptr_val);
  struct Type* base_type = arrow_expr->pointer_expr->value_type;
  if (base_type->type != POINTER_TYPE) {
    tac_error_at(expr->loc, "arrow operator requires pointer to struct/union");
    return tac_instr_list(NULL);
  }
  base_type = base_type->type_data.pointer_type.referenced_type;
  struct MemberEntry* field_entry = get_struct_member(base_type, arrow_expr->member);
  if (field_entry == NULL) {
    tac_error_at(expr->loc, "struct/union has no field named '%.*s'", (int)arrow_expr->member->len, arrow_expr->member->start);
    return tac_instr_list(NULL);
  }
  size_t field_offset = field_entry->offset;
  struct TACInstrList instrs = ptr_instrs;

  result->type = DEREFERENCED_POINTER;
  result->val = base_ptr_val;
  result->offset = field_offset;
  return instrs;
}

// Lower an expression into TAC instructions and an ExprResult.
// Returns TAC instruction list; result describes the computed value.
struct TACInstrList expr_to_TAC(struct Slice* func_name, struct Expr* expr, struct ExprResult* result) {
  if (result == NULL) {
    tac_error_at(expr ? expr->loc : NULL, "expr_to_TAC requires a result output");
    return tac_instr_list(NULL);
  }

  switch (expr->type) {
    case BINARY:
      return lower_binary_expr(func_name, expr, result);
    case ASSIGN:
      return lower_assign_expr(func_name, expr, result);
    case POST_ASSIGN:
      return lower_post_assign_expr(func_name, expr, result);
    case CONDITIONAL:
      return lower_conditional_expr(func_name, expr, result);
    case LIT:
      return lower_lit_expr(func_name, expr, result);
    case UNARY:
      return lower_unary_expr(func_name, expr, result);
    case VAR: {
      result->type = PLAIN_OPERAND;
      result->val = tac_make_var(expr->expr.var_expr.name, expr->value_type);
      return tac_instr_list(NULL);
    }
    case FUNCTION_CALL: {
      return call_to_TAC(func_name, expr, result, false);
    }
    case CAST:
      return lower_cast_expr(func_name, expr, result);
    case ADDR_OF:
      return lower_addr_of_expr(func_name, expr, result);
    case DEREFERENCE: {
      struct DereferenceExpr* deref_expr = &expr->expr.deref_expr;
      struct Val* ptr_val = (struct Val*)arena_alloc(sizeof(struct Val));
      struct TACInstrList instrs = expr_to_TAC_convert(func_name, deref_expr->expr, ptr_val);

      result->type = DEREFERENCED_POINTER;
      result->val = ptr_val;
      result->offset = 0;
      return instrs;
    }
    case SUBSCRIPT:
      return lower_subscript_expr(func_name, expr, result);
    case STRING:
      return lower_string_expr(func_name, expr, result);
    case SIZEOF_EXPR: {
      struct SizeOfExpr* sizeof_expr = &expr->expr.sizeof_expr;
      size_t type_size = get_type_size(sizeof_expr->expr->value_type);

      result->type = PLAIN_OPERAND;
      result->val = tac_make_const(type_size, tac_builtin_type(UINT_TYPE));
      return tac_instr_list(NULL);
    }
    case SIZEOF_T_EXPR: {
      struct SizeOfTExpr* sizeof_type_expr = &expr->expr.sizeof_t_expr;
      size_t type_size = get_type_size(sizeof_type_expr->type);

      result->type = PLAIN_OPERAND;
      result->val = tac_make_const(type_size, tac_builtin_type(UINT_TYPE));
      return tac_instr_list(NULL);
    }
    case STMT_EXPR:
      return lower_stmt_expr_expr(func_name, expr, result);
    case DOT_EXPR:
      return lower_dot_expr_expr(func_name, expr, result);
    case ARROW_EXPR:
      return lower_arrow_expr_expr(func_name, expr, result);
    default:
      tac_error_at(expr->loc, "expression type %d not implemented in TAC lowering", expr->type);
      return tac_instr_list(NULL);
  }
}

// Append src onto dst. Empty src is a no-op; empty dst becomes src.
void concat_TAC_instrs(struct TACInstrList* dst, struct TACInstrList src) {
  if (src.head == NULL) {
    return;
  }

  if (dst->head == NULL) {
    *dst = src;
    return;
  }

  dst->last->next = src.head;
  dst->last = src.last;
}

// Compare TAC instruction lists structurally, including operands and control flow.
bool compare_instrs(struct TACInstr* instr1, struct TACInstr* instr2) {
  if (instr1->type != instr2->type) {
    return false;
  }

  switch (instr1->type) {
    case TACRETURN:
      return instr1->instr.tac_return.src == instr2->instr.tac_return.src;
    case TACUNARY:
      return (instr1->instr.tac_unary.op == instr2->instr.tac_unary.op &&
              instr1->instr.tac_unary.dst == instr2->instr.tac_unary.dst &&
              instr1->instr.tac_unary.src == instr2->instr.tac_unary.src);
    case TACBINARY:
      return (instr1->instr.tac_binary.alu_op == instr2->instr.tac_binary.alu_op &&
              instr1->instr.tac_binary.dst == instr2->instr.tac_binary.dst &&
              instr1->instr.tac_binary.src1 == instr2->instr.tac_binary.src1 &&
              instr1->instr.tac_binary.src2 == instr2->instr.tac_binary.src2);
    case TACCOND_JUMP:
      return (instr1->instr.tac_cond_jump.condition == instr2->instr.tac_cond_jump.condition &&
              instr1->instr.tac_cond_jump.src1 == instr2->instr.tac_cond_jump.src1 &&
              instr1->instr.tac_cond_jump.src2 == instr2->instr.tac_cond_jump.src2 &&
              instr1->instr.tac_cond_jump.label == instr2->instr.tac_cond_jump.label);
    case TACJUMP:
      return instr1->instr.tac_jump.label == instr2->instr.tac_jump.label;
    case TACLABEL:
      return instr1->instr.tac_label.label == instr2->instr.tac_label.label;
    case TACCOPY:
    case TACVOLATILE_READ:
    case TACVOLATILE_WRITE:
      return (instr1->instr.tac_copy.dst == instr2->instr.tac_copy.dst &&
              instr1->instr.tac_copy.src == instr2->instr.tac_copy.src);
    case TACCALL:
      return (instr1->instr.tac_call.func_name == instr2->instr.tac_call.func_name &&
              instr1->instr.tac_call.dst == instr2->instr.tac_call.dst &&
              instr1->instr.tac_call.args == instr2->instr.tac_call.args &&
              instr1->instr.tac_call.num_args == instr2->instr.tac_call.num_args);
    case TACCALL_INDIRECT:
      return (instr1->instr.tac_call_indirect.func == instr2->instr.tac_call_indirect.func &&
              instr1->instr.tac_call_indirect.dst == instr2->instr.tac_call_indirect.dst &&
              instr1->instr.tac_call_indirect.args == instr2->instr.tac_call_indirect.args &&
              instr1->instr.tac_call_indirect.num_args == instr2->instr.tac_call_indirect.num_args);
    case TACTAIL_CALL:
      return (instr1->instr.tac_call.func_name == instr2->instr.tac_call.func_name &&
              instr1->instr.tac_call.dst == instr2->instr.tac_call.dst &&
              instr1->instr.tac_call.args == instr2->instr.tac_call.args &&
              instr1->instr.tac_call.num_args == instr2->instr.tac_call.num_args);
    case TACTAIL_CALL_INDIRECT:
      return (instr1->instr.tac_call_indirect.func == instr2->instr.tac_call_indirect.func &&
              instr1->instr.tac_call_indirect.dst == instr2->instr.tac_call_indirect.dst &&
              instr1->instr.tac_call_indirect.args == instr2->instr.tac_call_indirect.args &&
              instr1->instr.tac_call_indirect.num_args == instr2->instr.tac_call_indirect.num_args);
    case TACGET_ADDRESS:
      return (instr1->instr.tac_get_address.dst == instr2->instr.tac_get_address.dst &&
              instr1->instr.tac_get_address.src == instr2->instr.tac_get_address.src);
    case TACLOAD:
    case TACVOLATILE_LOAD:
      return (instr1->instr.tac_load.dst == instr2->instr.tac_load.dst &&
              instr1->instr.tac_load.src_ptr == instr2->instr.tac_load.src_ptr);
    case TACSTORE:
    case TACVOLATILE_STORE:
      return (instr1->instr.tac_store.dst_ptr == instr2->instr.tac_store.dst_ptr &&
              instr1->instr.tac_store.src == instr2->instr.tac_store.src &&
              instr1->instr.tac_store.dst_type == instr2->instr.tac_store.dst_type);
    case TACCOPY_TO_OFFSET:
    case TACVOLATILE_COPY_TO_OFFSET:
      return (instr1->instr.tac_copy_to_offset.dst == instr2->instr.tac_copy_to_offset.dst &&
              instr1->instr.tac_copy_to_offset.src == instr2->instr.tac_copy_to_offset.src &&
              instr1->instr.tac_copy_to_offset.offset == instr2->instr.tac_copy_to_offset.offset &&
              instr1->instr.tac_copy_to_offset.dst_type == instr2->instr.tac_copy_to_offset.dst_type);
    case TACCOPY_FROM_OFFSET:
    case TACVOLATILE_COPY_FROM_OFFSET:
      return (instr1->instr.tac_copy_from_offset.dst == instr2->instr.tac_copy_from_offset.dst &&
              instr1->instr.tac_copy_from_offset.src == instr2->instr.tac_copy_from_offset.src &&
              instr1->instr.tac_copy_from_offset.offset == instr2->instr.tac_copy_from_offset.offset);
    case TACBOUNDARY:
      return instr1->instr.tac_boundary.loc == instr2->instr.tac_boundary.loc;
    case TACTRUNC:
      return (instr1->instr.tac_trunc.dst == instr2->instr.tac_trunc.dst &&
              instr1->instr.tac_trunc.src == instr2->instr.tac_trunc.src &&
              instr1->instr.tac_trunc.target_size == instr2->instr.tac_trunc.target_size);
    case TACEXTEND:
      return (instr1->instr.tac_extend.dst == instr2->instr.tac_extend.dst &&
              instr1->instr.tac_extend.src == instr2->instr.tac_extend.src &&
              instr1->instr.tac_extend.src_size == instr2->instr.tac_extend.src_size);
    case TACBUILTIN:
      return (instr1->instr.tac_builtin.op == instr2->instr.tac_builtin.op &&
              instr1->instr.tac_builtin.dst == instr2->instr.tac_builtin.dst &&
              instr1->instr.tac_builtin.addr == instr2->instr.tac_builtin.addr &&
              instr1->instr.tac_builtin.value == instr2->instr.tac_builtin.value &&
              instr1->instr.tac_builtin.offset == instr2->instr.tac_builtin.offset &&
              instr1->instr.tac_builtin.number == instr2->instr.tac_builtin.number);
  }

  return false;
}

// Compare function bodies structurally for optimization and test equivalence.
bool compare_bodies(struct TACInstr* body1, struct TACInstr* body2) {
  struct TACInstr* cur1 = body1;
  struct TACInstr* cur2 = body2;

  while (cur1 != NULL && cur2 != NULL) {
    if (!compare_instrs(cur1, cur2)) {
      return false;
    }
    cur1 = cur1->next;
    cur2 = cur2->next;
  }

  return (cur1 == NULL && cur2 == NULL);
}

// returns true for signed long, int, char
// returns false for unsigned long, int, char, and pointer types
bool tac_signedness(struct Type* type){
  switch (type->type) {
    case CHAR_TYPE:
    case SCHAR_TYPE:
    case SHORT_TYPE:
    case INT_TYPE:
    case LONG_TYPE:
      return true;
    case UCHAR_TYPE:
    case USHORT_TYPE:
    case UINT_TYPE:
    case ULONG_TYPE:
    case POINTER_TYPE:
      return false;
    default:
      return false;
  }
}

// Copy src into a new list in reverse order.
// Operand pointers are shared with src. Analysis annotations start empty.
struct TACInstrList reverse_instr_list(struct TACInstrList src) {
  struct TACInstrList reversed = {0};
  for (struct TACInstr* curr = src.head; curr != NULL; curr = curr->next) {
    struct TACInstr* node = tac_instr_create(curr->type);
    node->instr = curr->instr;
    node->next = reversed.head;
    reversed.head = node;
    if (reversed.last == NULL) {
      reversed.last = node;
    }
  }
  return reversed;
}

enum TACCondition invert_tac_condition(enum TACCondition condition) {
  switch (condition) {
    case CondE: return CondNE;
    case CondNE: return CondE;
    case CondG: return CondLE;
    case CondGE: return CondL;
    case CondL: return CondGE;
    case CondLE: return CondG;
    case CondA: return CondBE;
    case CondAE: return CondB;
    case CondB: return CondAE;
    case CondBE: return CondA;
    default:
      tac_error_at(NULL, "invalid TAC condition %d while inverting branch", (int)condition);
      return condition;
  }
}

enum TACCondition mirror_tac_condition(enum TACCondition condition) {
  switch (condition) {
    case CondE: return CondE;
    case CondNE: return CondNE;
    case CondG: return CondL;
    case CondGE: return CondLE;
    case CondL: return CondG;
    case CondLE: return CondGE;
    case CondA: return CondB;
    case CondAE: return CondBE;
    case CondB: return CondA;
    case CondBE: return CondAE;
    default:
      tac_error_at(NULL, "invalid TAC condition %d while exchanging compare operands",
                   (int)condition);
      return condition;
  }
}

// Lower a condition into a branch to target when its truth matches invert.
// The expression is evaluated once, with C short-circuit evaluation preserved.
struct TACInstrList cond_to_TAC(struct Slice* func_name, struct Expr* condition,
                                struct Slice* target, bool invert) {
  // optimized lowering of expressions when it is only used as an if/loop condition

  if (condition->type == BINARY) {
    struct BinaryExpr* binary = &condition->expr.bin_expr;
    if (binary->op == BOOL_AND || binary->op == BOOL_OR) {
      // lower short-circuit boolean expressions into conditional jumps
      // rather than evaluating to 0 or 1 and then branching

      struct TACInstrList instrs = tac_instr_list(NULL);
      if ((binary->op == BOOL_AND && invert) ||
          (binary->op == BOOL_OR && !invert)) {
        // Either operand can send control to target; the second runs only if needed.
        concat_TAC_instrs(&instrs, cond_to_TAC(func_name, binary->left, target, invert));
        concat_TAC_instrs(&instrs, cond_to_TAC(func_name, binary->right, target, invert));
      } else {
        // The first operand can decide the result without reaching target.
        struct Slice* skip = tac_make_label(func_name, "short_circuit");
        concat_TAC_instrs(&instrs, cond_to_TAC(func_name, binary->left, skip, !invert));
        concat_TAC_instrs(&instrs, cond_to_TAC(func_name, binary->right, target, invert));
        struct TACInstr* skip_instr = tac_label_at(skip);
        tac_emit(&instrs, skip_instr);
      }
      return instrs;
    }

    if (is_relational_op(binary->op)) {
      // Lower relational binary expressions directly into conditional jumps,
      // rather than evaluating into 0 or 1 and then branching

      // Typechecking has already converted both operands to their common type.
      struct Val* left = (struct Val*)arena_alloc(sizeof(struct Val));
      struct Val* right = (struct Val*)arena_alloc(sizeof(struct Val));
      struct TACInstrList instrs = expr_to_TAC_convert(func_name, binary->left, left);
      concat_TAC_instrs(&instrs, expr_to_TAC_convert(func_name, binary->right, right));

      enum TACCondition op = relation_to_cond(binary->op, binary->left->value_type);
      if (invert) {
        op = invert_tac_condition(op);
      }
      struct TACInstr* jump = tac_cond_jump_of(op, left, right, target);
      tac_emit(&instrs, jump);
      return instrs;
    }
  }

  if (condition->type == UNARY && condition->expr.un_expr.op == BOOL_NOT) {
    // BOOL_NOT simply inverts the condition, so we can recursively lower the inner expression with the inverted flag
    return cond_to_TAC(func_name, condition->expr.un_expr.expr, target, !invert);
  }

  // no optimized lowering available, fall back to general expression evaluation
  // branch depending on if expr is nonzero

  struct Val* value = (struct Val*)arena_alloc(sizeof(struct Val));
  struct TACInstrList instrs = expr_to_TAC_convert(func_name, condition, value);
  struct TACInstr* jump = tac_cond_jump_of(invert ? CondE : CondNE, value, tac_make_const(0, value->type), target);
  tac_emit(&instrs, jump);
  return instrs;
}
