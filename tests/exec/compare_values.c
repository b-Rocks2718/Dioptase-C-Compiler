/*
 * Comparison results used as values rather than as branch conditions.
 * Every relational operator is checked on signed operands and on unsigned
 * operands whose order differs between the two readings (0x80000000 against
 * 1), with variable, literal, and zero right operands. Also covers `!`, a
 * comparison stored through a pointer, a destination that is also an operand,
 * and `&&` / `||` values, which must not evaluate a skipped operand.
 * Operands are volatile so nothing is folded at compile time.
 * Expected: main returns 0.
 */
int main(void) {
  volatile int neg = -5, pos = 3, zero = 0;
  volatile unsigned big = 0x80000000u, small = 1u;
  int a = neg, b = pos;
  unsigned u = big, v = small;

  // Signed: -5 against 3.
  if ((a < b) != 1 || (a <= b) != 1 || (a > b) != 0 || (a >= b) != 0) return 1;
  if ((a == b) != 0 || (a != b) != 1) return 2;
  if ((b < a) != 0 || (b <= a) != 0 || (b > a) != 1 || (b >= a) != 1) return 3;
  if ((a <= a) != 1 || (a >= a) != 1 || (a < a) != 0 || (a == a) != 1) return 4;

  // Unsigned: 0x80000000 is the larger value here but negative when signed.
  if ((u < v) != 0 || (u <= v) != 0 || (u > v) != 1 || (u >= v) != 1) return 5;
  if ((v < u) != 1 || (v <= u) != 1 || (v > u) != 0 || (v >= u) != 0) return 6;
  if (((int)u < (int)v) != 1 || ((int)u > (int)v) != 0) return 7;

  // Literal right operands, including zero and a value past the immediate range.
  if ((a < 0) != 1 || (b < 0) != 0 || (a > -6) != 1 || (b >= 3) != 1) return 8;
  if ((b == 3) != 1 || (b != 3) != 0 || (a < 100000) != 1 || (u > 100000u) != 1) return 9;
  if ((0 < b) != 1 || (5 <= b) != 0) return 10;

  // Logical not, and not of a comparison.
  int z = zero;
  if (!z != 1 || !b != 0 || !!a != 1 || !(a < b) != 0) return 11;

  // The result is an ordinary int: arithmetic on it, and a destination that
  // is also an operand.
  int count = (a < b) + (b < a) + (a != b) + (u > v);
  if (count != 3) return 12;
  a = a < b;
  if (a != 1) return 13;

  // Stored through a pointer and into an array element.
  int cell = 7;
  int* p = &cell;
  *p = b > 2;
  if (cell != 1) return 14;
  int flags[2] = {9, 9};
  flags[zero] = b < 2;
  flags[zero + 1] = b == pos;
  if (flags[0] != 0 || flags[1] != 1) return 15;

  // && and || as values normalize to 0 or 1 and short-circuit.
  int calls = 0;
  int both = b && 8;
  int either = z || 8;
  int neither = z || zero;
  if (both != 1 || either != 1 || neither != 0) return 16;
  int skipped_and = z && ++calls;
  int skipped_or = b || ++calls;
  if (skipped_and != 0 || skipped_or != 1 || calls != 0) return 17;
  int ran_and = b && ++calls;
  int ran_or = z || ++calls;
  if (ran_and != 1 || ran_or != 1 || calls != 2) return 18;

  return 0;
}
