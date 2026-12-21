/*
 * `>>=`, `/=` and `%=` on a signed char or short reached through each kind
 * of lvalue: a struct member, a pointer, an array element, and a variable
 * whose updated value is used as the expression's result. The left side has
 * to be sign-extended before the operation in every case (see
 * narrow_integer_ops.c); these were all computed on zero-extended bits.
 *
 * The values pass through a volatile read so that nothing is folded.
 *
 * Expected: main returns 0. Each check returns its own number on failure.
 */

volatile int zero = 0;

int runtime(int value) {
  return value + zero;
}

struct Cell {
  signed char value;
  unsigned char count;
  short level;
};

int main(void) {
  struct Cell cell;
  cell.value = (signed char)runtime(-9);
  cell.count = (unsigned char)runtime(250);
  cell.level = (short)runtime(-1000);

  cell.value >>= 1;
  if (cell.value != -5) return 1;
  cell.level /= 3;
  if (cell.level != -333) return 2;
  cell.count >>= 1; /* An unsigned member still shifts in zeros. */
  if (cell.count != 125) return 3;

  signed char table[2];
  table[0] = (signed char)runtime(-128);
  table[1] = (signed char)runtime(127);
  signed char* first = table;
  *first >>= 7;
  if (table[0] != -1) return 4;
  first[1] %= 5;
  if (table[1] != 2) return 5;

  signed char kept = (signed char)runtime(-64);
  int shown = (kept >>= 2);
  if (shown != -16 || kept != -16) return 6;

  /* With an unsigned int on the right the division is done in unsigned int:
   * 0xFFFFFFF8 / 3 is 0x55555552, and its low byte is stored. */
  unsigned int three = (unsigned int)runtime(3);
  signed char minus_eight = (signed char)runtime(-8);
  minus_eight /= three;
  if (minus_eight != 0x52) return 7;

  short lowest = (short)runtime(-32768);
  lowest >>= 15;
  if (lowest != -1) return 8;

  char plain = (char)runtime(-2); /* char is signed in Dioptase C. */
  plain >>= 1;
  if (plain != -1) return 9;

  return 0;
}
