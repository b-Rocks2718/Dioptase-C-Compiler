#include "loop_rotation.h"

#include "slice.h"

// The longest test, in instructions before its conditional jump, that is
// copied to the bottom of a loop. Every trip saves one jump whatever the
// length, while each copied instruction makes the program larger, so only
// short tests are worth it. A loop test is rarely longer than this.
enum { kMaxTestInstrs = 4 };

// Return whether instr always passes control to the instruction after it and
// is only ever reached from the one before it, so a run of such instructions
// can be copied to another place as a unit.
static bool is_straight_line(const struct TACInstr* instr) {
  switch (instr->type) {
    case TACLABEL:
    case TACJUMP:
    case TACCOND_JUMP:
    case TACRETURN:
    case TACTAIL_CALL:
    case TACTAIL_CALL_INDIRECT:
      return false;
    case TACBUILTIN:
      // Like a call, a builtin may be part of a copied loop test (TAC.h,
      // "Builtins as barriers"): the copy at the bottom of the loop runs in
      // place of the original at the top, so each evaluation of the test
      // still runs the builtin once. `while (__atomic_exchange_n(&l, 1));`
      // tries the lock once per trip either way.
      return true;
    default:
      return true;
  }
}

// Return the instruction that defines label between head and end (end not
// included), or NULL when the label is not defined in that range.
static struct TACInstr* find_label(struct TACInstr* head, const struct TACInstr* end,
                                   const struct Slice* label) {
  for (struct TACInstr* instr = head; instr != end; instr = instr->next) {
    if (instr->type == TACLABEL &&
        compare_slice_to_slice(instr->instr.tac_label.label, label)) {
      return instr;
    }
  }
  return NULL;
}

// Return the conditional jump to exit_label that ends the test starting after
// the label top, or NULL when the code after top is not a short straight-line
// test ending in such a jump. Debug line markers do not count towards the
// length because they produce no code.
static struct TACInstr* find_exit_test(struct TACInstr* top, const struct Slice* exit_label) {
  unsigned length = 0;
  struct TACInstr* instr = top->next;
  while (instr != NULL && is_straight_line(instr)) {
    if (instr->type != TACBOUNDARY) {
      length++;
    }
    instr = instr->next;
  }
  if (instr == NULL || instr->type != TACCOND_JUMP || length > kMaxTestInstrs ||
      !compare_slice_to_slice(instr->instr.tac_cond_jump.label, exit_label)) {
    return NULL;
  }
  return instr;
}

void rotate_loops(struct TACInstr* body, struct Slice* func_name) {
  for (struct TACInstr* jump = body; jump != NULL; jump = jump->next) {
    // The jump back must be followed directly by the loop's exit, so that the
    // copied test can fall through to it. find_label only searches before the
    // jump, so a jump forward is never taken for a loop.
    if (jump->type != TACJUMP || jump->next == NULL || jump->next->type != TACLABEL) {
      continue;
    }
    struct TACInstr* top = find_label(body, jump, jump->instr.tac_jump.label);
    if (top == NULL) {
      continue;
    }
    struct TACInstr* test = find_exit_test(top, jump->next->instr.tac_label.label);
    if (test == NULL) {
      continue;
    }

    // The copied test stays in the loop by branching to a new label placed
    // after the original test.
    struct TACInstr* body_label = tac_instr_create(TACLABEL);
    body_label->instr.tac_label.label = tac_make_label(func_name, "rotated");
    body_label->next = test->next;
    test->next = body_label;

    struct TACInstrList bottom = tac_instr_list(NULL);
    for (const struct TACInstr* instr = top->next; instr != test; instr = instr->next) {
      concat_TAC_instrs(&bottom, tac_instr_list(copy_instr(instr)));
    }
    struct TACInstr* stay = copy_instr(test);
    stay->instr.tac_cond_jump.condition =
        invert_tac_condition(test->instr.tac_cond_jump.condition);
    stay->instr.tac_cond_jump.label = body_label->instr.tac_label.label;
    concat_TAC_instrs(&bottom, tac_instr_list(stay));

    // The list is singly linked, so the jump cannot be unlinked from here.
    // Overwrite it with the first instruction of its replacement instead; the
    // scan then goes on through the copies, none of which is a jump.
    bottom.last->next = jump->next;
    *jump = *bottom.head;
  }
}
