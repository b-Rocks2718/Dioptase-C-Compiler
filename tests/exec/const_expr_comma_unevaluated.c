/*
 * A comma operator in a part of a constant expression that is not evaluated.
 *
 * C11 6.6p3 keeps the comma out of constant expressions "except when they are
 * contained within a subexpression that is not evaluated". An evaluated one
 * is an error (tests/types_invalid/case_label_comma.c, static_init_comma.c).
 * These are the forms that stay constant expressions: the arm of ?: that is
 * not chosen, the right side of && and || when the left side decides, and
 * the operand of sizeof.
 * Every check returns its own number. Expected: main returns 0.
 */

static int skipped_arm = 1 ? 2 : (3, 4);
static int skipped_and = 0 && (5, 6);
static int skipped_or = 1 || (7, 8);
static int size_of_comma = sizeof((9, 10));

static int pick(int v) {
  switch (v) {
    case 0 ? (11, 12) : 5:
      return 50;
    case 1 || (13, 14):
      return 10;
  }
  return 0;
}

int main(void) {
  if (skipped_arm != 2) return 1;
  if (skipped_and != 0) return 2;
  if (skipped_or != 1) return 3;
  if (size_of_comma != sizeof(int)) return 4;
  if (pick(5) != 50) return 5;
  if (pick(1) != 10) return 6;
  if (pick(2) != 0) return 7;
  return 0;
}
