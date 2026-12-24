/*
 * Reuse of a value computed earlier on the same straight-line path (local
 * common-subexpression elimination, on with -opt). The first group repeats
 * an expression where the earlier result may be reused. The second group
 * repeats one where it may not, because something changed in between or the
 * earlier result was only computed on one of the paths that meet:
 *   - an operand was assigned in between
 *   - an operand changed through a pointer, or is a static
 *   - `i++`, after which i is not i + 1
 *   - operands exchanged under an operator that does not commute
 *   - the same operation at a different width
 *   - a branch not taken, a loop that comes round again
 *
 * Inputs pass through a volatile read, so nothing is folded.
 *
 * Expected: main returns 0; a failing check returns its number.
 */

volatile int zero = 0;

int runtime(int value) { /* The volatile read keeps `value` out of the folder. */
  return value + zero;
}

struct Point {
  int x;
  int y;
  unsigned char tag;
};

struct Point points[3] = {{1, 2, 3}, {40, 50, 60}, {700, 800, 90}};

int shared = 3;

/* Reusable: the address of points[i] three times, a product twice. */
static int same_element(int i) { return points[i].x + points[i].y + points[i].tag; }
static int same_product(int a, int b) { return a * b + a * b; }
static int commuted_sum(int a, int b) { return (a + b) * (b + a); }
static int after_untaken_exit(int a, int b, int stop) {
  int first = a * b;
  if (stop) return 0;
  return first + a * b;
}

/*
 * Not reusable. `a++` comes first where a parameter is an operand, so that
 * the expression reads the variable itself and not the argument it was
 * copied from.
 */
static int operand_assigned(int a, int b) {
  a++;
  int first = a * b;
  a++;
  return first + a * b;
}

static int operand_assigned_from_static(int a, int b) {
  a++;
  int first = a * b;
  a += shared;
  return first + a * b;
}

static int operand_stored_through(int a, int b) {
  int* alias = &a;
  int first = a * b;
  *alias = 5;
  return first + a * b;
}

static int static_stored_through(int b) {
  int* alias = &shared;
  int first = shared * b;
  *alias = 7;
  return first + shared * b;
}

static int incremented_then_added(int i) {
  int total = 0;
  for (int round = 0; round < 2; round++) {
    i++;
    total += i + 1;
  }
  return total;
}

static int difference_both_ways(int a, int b) { return (a - b) * 100 + (b - a); }

static int byte_and_int_sum(unsigned char byte, int amount) {
  int total = 0;
  for (int round = 0; round < 2; round++) {
    int wide = byte + amount;
    byte += amount;
    total += wide * 1000 + byte;
  }
  return total;
}

static int only_one_path(int a, int b, int take) {
  int result = 0;
  if (take) result = a * b;
  return result + a * b;
}

static int before_and_inside_loop(int a, int b) {
  a++;
  int total = a * b;
  for (int i = 0; i < 3; i++) {
    total += a * b;
    a++;
  }
  return total;
}

int main(void) {
  if (same_element(runtime(0)) != 1 + 2 + 3) return 1;
  if (same_element(runtime(2)) != 700 + 800 + 90) return 2;
  if (same_product(runtime(6), runtime(7)) != 84) return 3;
  if (commuted_sum(runtime(3), runtime(4)) != 49) return 4;
  if (after_untaken_exit(runtime(6), runtime(7), runtime(0)) != 84) return 5;

  if (operand_assigned(runtime(6), runtime(7)) != 49 + 56) return 6;
  if (operand_assigned_from_static(runtime(6), runtime(7)) != 49 + 70) return 7;
  if (operand_stored_through(runtime(6), runtime(7)) != 42 + 35) return 8;
  if (static_stored_through(runtime(10)) != 30 + 70) return 9;
  if (incremented_then_added(runtime(4)) != 6 + 7) return 10;
  if (difference_both_ways(runtime(9), runtime(4)) != 495) return 11;
  /* 250 + 10 is 260 as an int and 4 as a byte; then 4 + 10 is 14 as both. */
  if (byte_and_int_sum((unsigned char)runtime(250), runtime(10)) != 260004 + 14014) return 12;
  if (only_one_path(runtime(6), runtime(7), runtime(0)) != 42) return 13;
  if (only_one_path(runtime(6), runtime(7), runtime(1)) != 84) return 14;
  if (before_and_inside_loop(runtime(6), runtime(7)) != 49 + 49 + 56 + 63) return 15;

  return 0;
}
