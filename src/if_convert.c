#include "if_convert.h"

#include "TAC.h"
#include "checked_alloc.h"
#include "interference_graph.h"
#include "slice.h"
#include "slice_index.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

// What the pass knows about the function body it is rewriting.
struct IfConvert {
  // Pseudos that must stay in memory (collect_memory_pseudos); a Cmov may not
  // write one, and reading one is a load rather than a register value.
  struct SliceIndex pinned;
  // Dense ids for the body's labels, indexing label_refs.
  struct SliceIndex labels;
  // label_refs[id]: how many Jump and CondJump instructions target the label.
  uint32_t* label_refs;
};

// First instruction at or after instr that is not a line marker. Markers emit
// no code, so the shapes below are matched as if they were absent.
static struct AsmInstr* skip_markers(struct AsmInstr* instr) {
  while (instr != NULL && instr->type == ASM_BOUNDARY) {
    instr = instr->next;
  }
  return instr;
}

// Count the jumps to every label of body. Labels are only ever reached by
// Jump and CondJump (a switch is lowered to compares), so a count of zero
// means the label is dead.
static void count_label_refs(struct IfConvert* ic, struct AsmInstr* body) {
  size_t num_names = 0;
  for (struct AsmInstr* instr = body; instr != NULL; instr = instr->next) {
    if (instr->type == ASM_LABEL || instr->type == ASM_JUMP || instr->type == ASM_COND_JUMP) {
      num_names++;
    }
  }
  slice_index_init(&ic->labels, num_names);
  ic->label_refs = checked_calloc(num_names + 1, sizeof(uint32_t), "If-conversion",
                                  "counting the jumps to each label");
  for (struct AsmInstr* instr = body; instr != NULL; instr = instr->next) {
    if (instr->type == ASM_JUMP) {
      ic->label_refs[slice_index_add(&ic->labels, instr->instr.asm_jump.label, NULL)]++;
    } else if (instr->type == ASM_COND_JUMP) {
      ic->label_refs[slice_index_add(&ic->labels, instr->instr.asm_cond_jump.label, NULL)]++;
    }
  }
}

// Number of jumps that target label.
static uint32_t label_refs(const struct IfConvert* ic, const struct Slice* label) {
  uint32_t id = slice_index_get(&ic->labels, label);
  return id == SLICE_INDEX_NONE ? 0 : ic->label_refs[id];
}

// Record that one jump to label was removed.
static void drop_label_ref(struct IfConvert* ic, const struct Slice* label) {
  uint32_t id = slice_index_get(&ic->labels, label);
  if (id != SLICE_INDEX_NONE && ic->label_refs[id] > 0) {
    ic->label_refs[id]--;
  }
}

// Return whether instr defines label.
static bool is_label(const struct AsmInstr* instr, const struct Slice* label) {
  return instr != NULL && instr->type == ASM_LABEL &&
         compare_slice_to_slice(instr->instr.asm_label.label, label);
}

// Return whether a and b name the same pseudo.
static bool same_pseudo(const struct Operand* a, const struct Operand* b) {
  return a != NULL && b != NULL && a->type == OPERAND_PSEUDO && b->type == OPERAND_PSEUDO &&
         compare_slice_to_slice(a->op.pseudo.name, b->op.pseudo.name);
}

// Return whether opr can be the source of a Cmov at no extra cost: a value
// that is already in a register once pseudos are allocated, or zero (r0).
static bool is_cmov_src(const struct IfConvert* ic, const struct Operand* opr) {
  if (opr == NULL) {
    return false;
  }
  if (opr->type == OPERAND_LIT) {
    return opr->op.lit.value == 0;
  }
  return opr->type == OPERAND_REG || pseudo_is_allocatable(opr, &ic->pinned);
}

// Rewrite `CondJump cc, L1; Jump L2; Label L1` (what `if (c) break;` and a
// ternary whose first copy was coalesced away look like) into
// `CondJump !cc, L2; Label L1`, and drop L1 if nothing else jumps to it. The
// flags the CondJump tests are untouched, so this is valid wherever it
// matches. Line markers between the two jumps described the removed Jump and
// go with it.
static void merge_jump_over_jump(struct IfConvert* ic, struct AsmInstr* body) {
  for (struct AsmInstr* instr = body; instr != NULL; instr = instr->next) {
    if (instr->type != ASM_COND_JUMP) {
      continue;
    }
    struct AsmInstr* jump = skip_markers(instr->next);
    if (jump == NULL || jump->type != ASM_JUMP) {
      continue;
    }
    struct AsmInstr* label = skip_markers(jump->next);
    struct Slice* skipped = instr->instr.asm_cond_jump.label;
    if (!is_label(label, skipped)) {
      continue;
    }
    instr->instr.asm_cond_jump.cond = invert_tac_condition(instr->instr.asm_cond_jump.cond);
    instr->instr.asm_cond_jump.label = jump->instr.asm_jump.label;
    drop_label_ref(ic, skipped);
    // Keep the markers after the Jump; they belong to what follows the label.
    instr->next = jump->next;
    if (label_refs(ic, skipped) == 0) {
      struct AsmInstr* before = instr;
      while (before->next != label) {
        before = before->next;
      }
      before->next = label->next;
    }
  }
}

// Turn the Cmp at cmp into `if (cmp1 <cond> cmp2) dst = src`, followed
// directly by `after`. The caller has checked the operands.
static void make_cmov(struct AsmInstr* cmp, enum TACCondition cond, struct Operand* dst,
                      struct Operand* src, struct Slice* skip_label, struct AsmInstr* after) {
  struct Operand* cmp1 = cmp->instr.asm_cmp.src1;
  struct Operand* cmp2 = cmp->instr.asm_cmp.src2;
  cmp->type = ASM_CMOV;
  cmp->instr.asm_cmov.cond = cond;
  cmp->instr.asm_cmov.cmp1 = cmp1;
  cmp->instr.asm_cmov.cmp2 = cmp2;
  cmp->instr.asm_cmov.dst = dst;
  cmp->instr.asm_cmov.src = src;
  cmp->instr.asm_cmov.skip_label = skip_label;
  cmp->next = after;
}

// Match, starting at a Cmp,
//   Cmp a, b; CondJump cc, L; Mov d, s; Label L
// and rewrite it to `Cmov !cc a, b; d, s; Label L`. d must be a register
// candidate and s a register value or zero (is_cmov_src). a and b may be
// anything, including d: they are read before d is written. Returns whether
// the rewrite happened.
static bool convert_triangle(struct IfConvert* ic, struct AsmInstr* cmp) {
  struct AsmInstr* jump = skip_markers(cmp->next);
  if (jump == NULL || jump->type != ASM_COND_JUMP) {
    return false;
  }
  struct AsmInstr* mov = skip_markers(jump->next);
  if (mov == NULL || mov->type != ASM_MOV) {
    return false;
  }
  struct AsmInstr* label = skip_markers(mov->next);
  struct Slice* target = jump->instr.asm_cond_jump.label;
  if (!is_label(label, target)) {
    return false;
  }
  struct Operand* dst = mov->instr.asm_mov.dst;
  struct Operand* src = mov->instr.asm_mov.src;
  if (!pseudo_is_allocatable(dst, &ic->pinned) || !is_cmov_src(ic, src)) {
    return false;
  }
  // The label stays: the Cmov names it as skip_label, and other jumps may
  // still target it.
  make_cmov(cmp, invert_tac_condition(jump->instr.asm_cond_jump.cond), dst, src, target, label);
  return true;
}

// Match, starting at a Cmp,
//   Cmp a, b; CondJump cc, Lelse; Mov t, x; Jump Lend; Label Lelse; Mov t, y; Label Lend
// where nothing else jumps to Lelse, and rewrite it to an unconditional copy
// of one value followed by a Cmov of the other:
//   Mov t, x; Cmov cc a, b; t, y; Label Lend       (y a register value)
//   Mov t, y; Cmov !cc a, b; t, x; Label Lend      (otherwise, x a register value)
// The copy now runs before the compare, so t must not be a compare operand,
// and the value moved afterwards must not be t itself. The unconditional copy
// may read anything a Mov can, since a Mov has no side effects. Line markers
// inside the shape are dropped with the branches they described. Returns
// whether the rewrite happened.
static bool convert_diamond(struct IfConvert* ic, struct AsmInstr* cmp) {
  struct AsmInstr* jump = skip_markers(cmp->next);
  if (jump == NULL || jump->type != ASM_COND_JUMP) {
    return false;
  }
  struct AsmInstr* then_mov = skip_markers(jump->next);
  if (then_mov == NULL || then_mov->type != ASM_MOV) {
    return false;
  }
  struct AsmInstr* jump_end = skip_markers(then_mov->next);
  if (jump_end == NULL || jump_end->type != ASM_JUMP) {
    return false;
  }
  struct Slice* else_name = jump->instr.asm_cond_jump.label;
  struct AsmInstr* else_label = skip_markers(jump_end->next);
  if (!is_label(else_label, else_name) || label_refs(ic, else_name) != 1) {
    return false;
  }
  struct AsmInstr* else_mov = skip_markers(else_label->next);
  if (else_mov == NULL || else_mov->type != ASM_MOV) {
    return false;
  }
  struct Slice* end_name = jump_end->instr.asm_jump.label;
  struct AsmInstr* end_label = skip_markers(else_mov->next);
  if (!is_label(end_label, end_name)) {
    return false;
  }

  struct Operand* dst = then_mov->instr.asm_mov.dst;
  struct Operand* then_src = then_mov->instr.asm_mov.src;
  struct Operand* else_src = else_mov->instr.asm_mov.src;
  if (!same_pseudo(dst, else_mov->instr.asm_mov.dst) ||
      !pseudo_is_allocatable(dst, &ic->pinned) ||
      same_pseudo(dst, cmp->instr.asm_cmp.src1) || same_pseudo(dst, cmp->instr.asm_cmp.src2)) {
    return false;
  }

  enum TACCondition cond = jump->instr.asm_cond_jump.cond;
  struct Operand* first;  // copied unconditionally
  struct Operand* second; // moved over it when cond holds
  if (is_cmov_src(ic, else_src) && !same_pseudo(dst, else_src)) {
    first = then_src;
    second = else_src;
  } else if (is_cmov_src(ic, then_src) && !same_pseudo(dst, then_src)) {
    first = else_src;
    second = then_src;
    cond = invert_tac_condition(cond);
  } else {
    return false;
  }

  // Reuse the nodes in place so the instruction before cmp still links here:
  // cmp becomes the Mov, then_mov becomes the Cmov.
  struct AsmInstr* cmov = then_mov;
  cmov->type = ASM_CMP;
  cmov->instr.asm_cmp = cmp->instr.asm_cmp;
  make_cmov(cmov, cond, dst, second, end_name, end_label);

  cmp->type = ASM_MOV;
  cmp->instr.asm_mov.dst = dst;
  cmp->instr.asm_mov.src = first;
  cmp->next = cmov;

  drop_label_ref(ic, else_name);
  drop_label_ref(ic, end_name);
  return true;
}

// Apply every rewrite to one function body.
static void convert_body(struct AsmInstr* body) {
  struct IfConvert ic;
  slice_index_init(&ic.pinned, 16);
  collect_memory_pseudos(body, &ic.pinned);
  count_label_refs(&ic, body);

  // Merging jumps first exposes triangles: a ternary whose first copy was
  // coalesced away is `CondJump; Jump; Label; Mov; Label`.
  merge_jump_over_jump(&ic, body);
  for (struct AsmInstr* instr = body; instr != NULL; instr = instr->next) {
    if (instr->type == ASM_CMP && !convert_triangle(&ic, instr)) {
      convert_diamond(&ic, instr);
    }
  }

  free(ic.label_refs);
  slice_index_free(&ic.labels);
  slice_index_free(&ic.pinned);
}

void convert_ifs_to_cmov(struct AsmProg* prog) {
  for (struct AsmTopLevel* top = prog->head; top != NULL; top = top->next) {
    if (top->type == ASM_FUNC) {
      convert_body(top->top.asm_func.body);
    }
  }
}
