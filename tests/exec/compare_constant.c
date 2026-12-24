/*
 * Comparisons against constants. The machine compares a register with an
 * immediate as `cmp rA, imm`, which sets the flags for imm - rA: the operands
 * of the comparison exchanged. The compiler therefore tests `x < 100` as
 * `100 > x`. A condition mirrored wrongly, or not at all, gives the right
 * answer on one side of the constant and the wrong one on the other, so each
 * condition is tried just below, at, and just above its constant.
 *
 * Constants: both signs, the limits of the 12-bit immediate (2047 and -2048)
 * and the first values past them, which need a register again. Unsigned
 * comparisons use constants whose top bit is set, where a signed reading
 * would give the opposite answer. The comparison is used as a branch, as a
 * selected value, and as a 0 or 1 value.
 *
 * Inputs pass through a volatile read, so nothing is folded.
 *
 * Expected: main returns 0; a failing check returns its number.
 */

volatile int zero = 0;

int runtime(int value) { /* The volatile read keeps `value` out of the folder. */
  return value + zero;
}

unsigned runtime_unsigned(unsigned value) {
  return value + (unsigned)zero;
}

/*
 * Each *_against_* function reports which of the six comparisons hold:
 * 1 for ==, 2 for !=, 4 for <, 8 for <=, 16 for >, 32 for >=.
 * Below the constant that is 2 + 4 + 8 = 14, at it 1 + 8 + 32 = 41, and above
 * it 2 + 16 + 32 = 50.
 */
static int signed_against_100(int x) {
  int holds = 0;
  if (x == 100) holds += 1;
  if (x != 100) holds += 2;
  if (x < 100) holds += 4;
  if (x <= 100) holds += 8;
  if (x > 100) holds += 16;
  if (x >= 100) holds += 32;
  return holds;
}

static int signed_against_minus_100(int x) {
  int holds = 0;
  if (x == -100) holds += 1;
  if (x != -100) holds += 2;
  if (x < -100) holds += 4;
  if (x <= -100) holds += 8;
  if (x > -100) holds += 16;
  if (x >= -100) holds += 32;
  return holds;
}

static int signed_against_2047(int x) {
  int holds = 0;
  if (x == 2047) holds += 1;
  if (x != 2047) holds += 2;
  if (x < 2047) holds += 4;
  if (x <= 2047) holds += 8;
  if (x > 2047) holds += 16;
  if (x >= 2047) holds += 32;
  return holds;
}

static int signed_against_2048(int x) {
  int holds = 0;
  if (x == 2048) holds += 1;
  if (x != 2048) holds += 2;
  if (x < 2048) holds += 4;
  if (x <= 2048) holds += 8;
  if (x > 2048) holds += 16;
  if (x >= 2048) holds += 32;
  return holds;
}

static int signed_against_minus_2048(int x) {
  int holds = 0;
  if (x == -2048) holds += 1;
  if (x != -2048) holds += 2;
  if (x < -2048) holds += 4;
  if (x <= -2048) holds += 8;
  if (x > -2048) holds += 16;
  if (x >= -2048) holds += 32;
  return holds;
}

static int signed_against_minus_2049(int x) {
  int holds = 0;
  if (x == -2049) holds += 1;
  if (x != -2049) holds += 2;
  if (x < -2049) holds += 4;
  if (x <= -2049) holds += 8;
  if (x > -2049) holds += 16;
  if (x >= -2049) holds += 32;
  return holds;
}

static int unsigned_against_100(unsigned x) {
  int holds = 0;
  if (x == 100u) holds += 1;
  if (x != 100u) holds += 2;
  if (x < 100u) holds += 4;
  if (x <= 100u) holds += 8;
  if (x > 100u) holds += 16;
  if (x >= 100u) holds += 32;
  return holds;
}

/* 4294965248 is 0xFFFFF800: as an immediate it is -2048, sign-extended. */
static int unsigned_against_4294965248(unsigned x) {
  int holds = 0;
  if (x == 4294965248u) holds += 1;
  if (x != 4294965248u) holds += 2;
  if (x < 4294965248u) holds += 4;
  if (x <= 4294965248u) holds += 8;
  if (x > 4294965248u) holds += 16;
  if (x >= 4294965248u) holds += 32;
  return holds;
}

/* The same six comparisons with the constant written first. */
static int signed_with_100_on_the_left(int x) {
  int holds = 0;
  if (100 == x) holds += 1;
  if (100 != x) holds += 2;
  if (100 < x) holds += 4;
  if (100 <= x) holds += 8;
  if (100 > x) holds += 16;
  if (100 >= x) holds += 32;
  return holds;
}

/*
 * A two-way select between two variables on each comparison (a conditional
 * move with -opt). The digits of the result are, from the lowest: x < 100,
 * x >= 100, x == 100, x > 100.
 */
static int select_against_100(int x, int yes, int no) {
  int below = x < 100 ? yes : no;
  int at_least = x >= 100 ? yes : no;
  int equal = x == 100 ? yes : no;
  int above = x > 100 ? yes : no;
  return below + 10 * at_least + 100 * equal + 1000 * above;
}

/* The digits are x < 100 and x > 100. */
static int select_unsigned_against_100(unsigned x, int yes, int no) {
  int below = x < 100u ? yes : no;
  int above = x > 100u ? yes : no;
  return below + 10 * above;
}

/* Each comparison as a 0 or 1 value. */
static int values_against_100(int x) {
  return (x < 100) + 2 * (x <= 100) + 4 * (x > 100) + 8 * (x >= 100) + 16 * (x == 100) +
         32 * (x != 100);
}

int main(void) {
  if (signed_against_100(runtime(99)) != 14) return 1;
  if (signed_against_100(runtime(100)) != 41) return 2;
  if (signed_against_100(runtime(101)) != 50) return 3;
  if (signed_against_100(runtime(-100)) != 14) return 4;

  if (signed_against_minus_100(runtime(-101)) != 14) return 5;
  if (signed_against_minus_100(runtime(-100)) != 41) return 6;
  if (signed_against_minus_100(runtime(-99)) != 50) return 7;
  if (signed_against_minus_100(runtime(100)) != 50) return 8;

  if (signed_against_2047(runtime(2046)) != 14) return 9;
  if (signed_against_2047(runtime(2047)) != 41) return 10;
  if (signed_against_2047(runtime(2048)) != 50) return 11;

  if (signed_against_2048(runtime(2047)) != 14) return 12;
  if (signed_against_2048(runtime(2048)) != 41) return 13;
  if (signed_against_2048(runtime(2049)) != 50) return 14;

  if (signed_against_minus_2048(runtime(-2049)) != 14) return 15;
  if (signed_against_minus_2048(runtime(-2048)) != 41) return 16;
  if (signed_against_minus_2048(runtime(-2047)) != 50) return 17;

  if (signed_against_minus_2049(runtime(-2050)) != 14) return 18;
  if (signed_against_minus_2049(runtime(-2049)) != 41) return 19;
  if (signed_against_minus_2049(runtime(-2048)) != 50) return 20;

  if (unsigned_against_100(runtime_unsigned(99u)) != 14) return 21;
  if (unsigned_against_100(runtime_unsigned(100u)) != 41) return 22;
  if (unsigned_against_100(runtime_unsigned(101u)) != 50) return 23;
  /* Negative as an int, far above 100 as an unsigned. */
  if (unsigned_against_100(runtime_unsigned(4294967295u)) != 50) return 24;

  if (unsigned_against_4294965248(runtime_unsigned(4294965247u)) != 14) return 25;
  if (unsigned_against_4294965248(runtime_unsigned(4294965248u)) != 41) return 26;
  if (unsigned_against_4294965248(runtime_unsigned(4294965249u)) != 50) return 27;
  /* Positive as an int, far below the constant as an unsigned. */
  if (unsigned_against_4294965248(runtime_unsigned(5u)) != 14) return 28;

  /* 100 against x: x below 100 means 100 is above it. */
  if (signed_with_100_on_the_left(runtime(99)) != 50) return 29;
  if (signed_with_100_on_the_left(runtime(100)) != 41) return 30;
  if (signed_with_100_on_the_left(runtime(101)) != 14) return 31;

  if (select_against_100(runtime(99), runtime(1), runtime(2)) != 2221) return 32;
  if (select_against_100(runtime(100), runtime(1), runtime(2)) != 2112) return 33;
  if (select_against_100(runtime(101), runtime(1), runtime(2)) != 1212) return 34;
  if (select_unsigned_against_100(runtime_unsigned(99u), runtime(1), runtime(2)) != 21) return 35;
  if (select_unsigned_against_100(runtime_unsigned(4294967295u), runtime(1), runtime(2)) != 12) return 36;

  if (values_against_100(runtime(99)) != 1 + 2 + 32) return 37;
  if (values_against_100(runtime(100)) != 2 + 8 + 16) return 38;
  if (values_against_100(runtime(101)) != 4 + 8 + 32) return 39;

  /* char and short against a constant. */
  unsigned char byte = (unsigned char)runtime(199);
  if (!(byte < 200)) return 40;
  byte = (unsigned char)runtime(200);
  if (byte < 200) return 41;
  signed char small = (signed char)runtime(-6);
  if (!(small < -5)) return 42;
  small = (signed char)runtime(-5);
  if (small < -5) return 43;
  unsigned short wide = (unsigned short)runtime(40000);
  if (!(wide > 2000)) return 44;
  short negative = (short)runtime(40000);
  if (negative > 2000) return 45;

  /* Loop bounds. */
  int total = 0;
  for (int i = runtime(0); i < 10; i++) total += i;
  if (total != 0 + 1 + 2 + 3 + 4 + 5 + 6 + 7 + 8 + 9) return 46;
  int steps = 0;
  for (int i = runtime(10); i > 3; i--) steps++;
  if (steps != 7) return 47;
  steps = 0;
  for (unsigned u = runtime_unsigned(4294967290u); u >= 4294967290u; u++) steps++;
  if (steps != 6) return 48;

  return 0;
}
