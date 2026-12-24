/*
 * Arguments passed on the stack (the ninth and later) whose value is a char
 * or a short. Each takes a whole 4-byte slot (docs/abi.md), and the caller
 * used to write only the value's own bytes into it:
 * - an unsigned char or short passed for an int parameter left the rest of
 *   the slot as it was, and the callee read that as the value's high bytes;
 * - a constant char or short argument could not be compiled with -opt at all
 *   ("unsupported operand type 0 for offset").
 * The calls go through pointers so that -opt cannot inline them, and the
 * first one fills the slots with ones so that stale bytes show.
 * Expected: main returns 0; a failing check returns its number.
 */

static int last_two(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j) {
  return i + j;
}

static int last_three(int a, int b, int c, int d, int e, int f, int g, int h,
                      signed char i, short j, unsigned char k) {
  return i + j + k;
}

static int (*call_last_two)(int, int, int, int, int, int, int, int, int, int);
static int (*call_last_three)(int, int, int, int, int, int, int, int, signed char, short, unsigned char);

unsigned char small = 209;
unsigned short medium = 40000;

int main(void) {
  call_last_two = last_two;
  call_last_three = last_three;
  if (call_last_three(0, 0, 0, 0, 0, 0, 0, 0, -1, -1, 255) != -1 + -1 + 255) return 1;
  if (call_last_two(0, 0, 0, 0, 0, 0, 0, 0, small, medium) != 209 + 40000) return 2;
  if (call_last_three(0, 0, 0, 0, 0, 0, 0, 0, -2, -300, 200) != -2 + -300 + 200) return 3;
  signed char below = small - 212;
  short far_below = medium - 40300;
  if (call_last_three(0, 0, 0, 0, 0, 0, 0, 0, below, far_below, small) != -3 + -300 + 209) return 4;
  return 0;
}
