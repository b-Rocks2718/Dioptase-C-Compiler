#include "common_subexpr.h"

#include "AST.h"
#include "TAC.h"
#include "cfg.h"
#include "slice_index.h"

#include <string.h>

// The pass walks each basic block once and keeps a list of *available*
// expressions: `holder = src1 <op> src2` where none of the three operands
// has been assigned since the Binary ran, so holder still equals the
// expression. A later Binary with the same op and operands becomes
// `Copy dst, holder`.
//
// Only variables that nothing but their own assignments can change take part:
// automatic variables whose address is never taken. A store through a
// pointer or a call cannot touch them, so the only instructions that end an
// expression's availability for correctness are the ones that name one of
// its variables as a destination. (Calls end it too, but to keep values out
// of the few callee-saved registers; see common_subexpr_elim.) Volatile
// objects never appear as operands of a Binary: VolatileRead reads them into
// a temporary first.
//
// Operands are matched by name, not by value number. Copy propagation runs in
// the same fixed-point loop and rewrites the uses of a Copy made here, which
// is what lets the next round see that `a + t4` is `a + t1` once t4 has
// become a copy of t1.

// How many expressions are remembered at a time; a new one pushes out the
// oldest. Reuse is almost always within a few instructions (the operands of
// one source expression), so a small window finds it, and the fixed size
// keeps the pass linear in the length of a block.
enum { kAvailableWindow = 32 };

// One available expression: holder still equals src1 <op> src2.
struct AvailableExpr {
  enum ALUOp op;
  struct Val* src1;
  struct Val* src2;
  struct Val* holder;
};

// The expressions available at the current point of the walk, oldest first.
struct AvailableSet {
  struct AvailableExpr exprs[kAvailableWindow];
  size_t count;
};

// Whether op computes its result from both operands and nothing else. The
// remaining ops ignore their first operand (ALU_MOV and the bit counts, see
// TAC.h).
static bool is_two_operand_op(enum ALUOp op) {
  switch (op) {
    case ALU_MOV:
    case ALU_CLZ:
    case ALU_CTZ:
    case ALU_POPCOUNT:
      return false;
    default:
      return true;
  }
}

// Whether exchanging the operands of op leaves its result unchanged.
static bool is_commutative_op(enum ALUOp op) {
  switch (op) {
    case ALU_ADD:
    case ALU_SMUL:
    case ALU_UMUL:
    case ALU_AND:
    case ALU_OR:
    case ALU_XOR:
    case ALU_SET_E:
    case ALU_SET_NE:
      return true;
    default:
      return false;
  }
}

// Whether val is the variable called name.
static bool is_variable_named(const struct Val* val, const struct Slice* name) {
  return val->val_type == VARIABLE && compare_slice_to_slice(val->val.var_name, name);
}

// Whether a and b read the same value: the same variable or the same
// constant, as the same type. The type of a Val says how wide it is read and
// how a constant's bits are meant, so two Vals that differ in it are kept
// apart.
static bool same_operand(const struct Val* a, const struct Val* b) {
  if (a->val_type != b->val_type || !compare_types(a->type, b->type)) {
    return false;
  }
  if (a->val_type == CONSTANT) {
    return a->val.const_value == b->val.const_value;
  }
  return compare_slice_to_slice(a->val.var_name, b->val.var_name);
}

// Whether val can take part in an available expression: a constant, or a
// variable that only its own assignments change.
static bool is_stable_operand(const struct Val* val, const struct SliceIndex* aliased) {
  if (val == NULL || val->type == NULL) {
    return false;
  }
  return val->val_type == CONSTANT ||
         slice_index_get(aliased, val->val.var_name) == SLICE_INDEX_NONE;
}

// Return the available expression that binary recomputes into a variable of
// the same type, or NULL.
static struct AvailableExpr* find_available(struct AvailableSet* set,
                                            const struct TACBinary* binary) {
  for (size_t i = 0; i < set->count; i++) {
    struct AvailableExpr* expr = &set->exprs[i];
    if (expr->op != binary->alu_op || !compare_types(expr->holder->type, binary->dst->type)) {
      continue;
    }
    if (same_operand(expr->src1, binary->src1) && same_operand(expr->src2, binary->src2)) {
      return expr;
    }
    if (is_commutative_op(expr->op) && same_operand(expr->src1, binary->src2) &&
        same_operand(expr->src2, binary->src1)) {
      return expr;
    }
  }
  return NULL;
}

// Forget every expression that mentions the variable called name, which is
// being assigned.
static void forget_variable(struct AvailableSet* set, const struct Slice* name) {
  size_t kept = 0;
  for (size_t i = 0; i < set->count; i++) {
    const struct AvailableExpr* expr = &set->exprs[i];
    if (is_variable_named(expr->holder, name) || is_variable_named(expr->src1, name) ||
        is_variable_named(expr->src2, name)) {
      continue;
    }
    set->exprs[kept++] = *expr;
  }
  set->count = kept;
}

// Forget the expressions that instr ends by assigning one of their variables.
static void forget_assigned(struct AvailableSet* set, struct TACInstr* instr) {
  struct TACOperands ops = tac_instr_operands(instr);
  for (size_t i = 0; i < ops.count; i++) {
    const struct TACOperand* op = &ops.op[i];
    if (op->role != TAC_DEF && op->role != TAC_PARTIAL_DEF) {
      continue;
    }
    if (op->kind == TAC_OPERAND_NAME && *op->name != NULL) {
      forget_variable(set, *op->name);
    } else if (op->kind == TAC_OPERAND_VAL && *op->val != NULL &&
               (*op->val)->val_type == VARIABLE) {
      forget_variable(set, (*op->val)->val.var_name);
    }
  }
}

// Record that holder now equals src1 <op> src2.
static void remember(struct AvailableSet* set, const struct TACBinary* binary) {
  if (set->count == kAvailableWindow) {
    memmove(&set->exprs[0], &set->exprs[1], (kAvailableWindow - 1) * sizeof(set->exprs[0]));
    set->count--;
  }
  struct AvailableExpr* expr = &set->exprs[set->count++];
  expr->op = binary->alu_op;
  expr->src1 = binary->src1;
  expr->src2 = binary->src2;
  expr->holder = binary->dst;
}

// Whether binary is an operation this pass can match: every variable it
// names is one that only its own assignments change.
static bool is_candidate(const struct TACBinary* binary, const struct SliceIndex* aliased) {
  return is_two_operand_op(binary->alu_op) && is_stable_operand(binary->dst, aliased) &&
         binary->dst->val_type == VARIABLE && is_stable_operand(binary->src1, aliased) &&
         is_stable_operand(binary->src2, aliased);
}

// Whether prev is a basic block and the only way into node, so that what is
// available at the end of prev is available at the start of node.
static bool continues_from(const struct CFGNode* node, const struct CFGNode* prev) {
  return prev != NULL && prev->type == CFG_BASIC_BLOCK && node->predecessors.head != NULL &&
         node->predecessors.head->node == prev && node->predecessors.head->next == NULL;
}

struct CFG* common_subexpr_elim(struct CFG* cfg, struct SliceList aliased_vars) {
  size_t num_aliased = 0;
  for (struct SliceListNode* node = aliased_vars.head; node != NULL; node = node->next) {
    num_aliased++;
  }
  struct SliceIndex aliased;
  slice_index_init(&aliased, num_aliased);
  for (struct SliceListNode* node = aliased_vars.head; node != NULL; node = node->next) {
    bool added;
    slice_index_add(&aliased, node->slice, &added);
  }

  struct AvailableSet set = { .count = 0 };
  const struct CFGNode* prev = NULL;
  for (unsigned n = 0; n < cfg->num_nodes; n++) {
    struct CFGNode* node = cfg->nodes[n];
    if (node->type != CFG_BASIC_BLOCK) {
      continue;
    }
    // A block that can only be entered from the block before it (the
    // fall-through of a conditional jump) starts with what that block left
    // available. Any other block starts with nothing.
    if (!continues_from(node, prev)) {
      set.count = 0;
    }
    prev = node;

    for (struct TACInstr* instr = node->body.head; instr != NULL; instr = instr->next) {
      if (instr->type == TACCALL || instr->type == TACCALL_INDIRECT) {
        // No call can change these variables, but a value kept across one
        // has to sit in a callee-saved register, and docs/abi.md has eight of
        // those. When they run out the value is spilled, and a store and a
        // load cost more than computing it again. So nothing is reused
        // across a call.
        set.count = 0;
        continue;
      }
      if (instr->type != TACBINARY || !is_candidate(&instr->instr.tac_binary, &aliased)) {
        // A builtin (TAC.h, "Builtins as barriers") is handled here too. It
        // is never an expression to reuse, so two of them are never merged,
        // and since it clobbers no register the expressions that do not name
        // its destination stay available across it. That is safe for the
        // same reason as across a call: none of their variables is aliased.
        forget_assigned(&set, instr);
        continue;
      }
      // Copied, because the instruction may be rewritten below.
      struct TACBinary binary = instr->instr.tac_binary;
      const struct AvailableExpr* found = find_available(&set, &binary);
      if (found != NULL) {
        instr->type = TACCOPY;
        instr->instr.tac_copy.dst = binary.dst;
        instr->instr.tac_copy.src = found->holder;
      }
      forget_assigned(&set, instr);
      // `i = i + 1` leaves nothing to reuse: afterwards i is not i + 1.
      const struct Slice* dst_name = binary.dst->val.var_name;
      if (found == NULL && !is_variable_named(binary.src1, dst_name) &&
          !is_variable_named(binary.src2, dst_name)) {
        remember(&set, &binary);
      }
    }
  }

  slice_index_free(&aliased);
  return cfg;
}
