/*
 * Loop rotation (on with -opt) replaces the jump back to a loop's test with
 * a copy of the test. Each loop here goes wrong in its own way if the copy
 * does not behave like the original:
 *   - loops that run no trip, one trip and several
 *   - a test with a call or an assignment in it, which must run once per trip
 *   - a test that reads what the body changed, directly or through a call
 *   - `continue`, which still has to reach the test, and `break`
 *   - `&&` and `||` tests, a nested loop, an empty body
 *   - narrow and unsigned counters
 *   - a loop with constant bounds, whose first test can be folded away
 *   - loops the pass leaves alone: a test too long to copy, a do-while, and
 *     loops written with goto, one of them with its test at the bottom
 *
 * Bounds pass through a volatile read so that the tests are not folded.
 *
 * Expected: main returns 0; a failing check returns its number.
 */

volatile int zero = 0;

int runtime(int value) { /* The volatile read keeps `value` out of the folder. */
  return value + zero;
}

int values[6] = {3, 1, 4, 1, 5, 0};

int calls;
int remaining;

static int next(void) {
  calls++;
  return calls;
}

static void take(void) { remaining -= 2; }

static int count_up(int n) {
  int total = 100;
  for (int i = 0; i < n; i++) total += i;
  return total;
}

/* The test calls next() once more than there are trips. */
static int call_in_test(int limit) {
  int trips = 0;
  calls = 0;
  while (next() < limit) trips++;
  return trips * 10 + calls;
}

static int empty_body(int limit) {
  calls = 0;
  while (next() < limit)
    ;
  return calls;
}

static int increment_in_test(int n) {
  int i = 0;
  int total = 0;
  while (i++ < n) total += i;
  return total * 10 + i;
}

/* The value assigned in the test is used after the loop as well. */
static int assignment_in_test(int *a, int limit) {
  int i = 0;
  int v;
  while ((v = a[i]) < limit) i++;
  return v * 10 + i;
}

static int element_in_test(int *a) {
  int i = 0;
  int total = 0;
  while (a[i] != 0) {
    total += a[i];
    i++;
  }
  return total;
}

static int static_in_test(int start) {
  int trips = 0;
  remaining = start;
  while (remaining > 0) {
    take();
    trips++;
  }
  return trips * 10 - remaining;
}

static int continue_in_while(int n) {
  int i = 0;
  int total = 0;
  while (i < n) {
    i++;
    if (i & 1) continue;
    total += i;
  }
  return total;
}

static int continue_in_for(int n) {
  int total = 0;
  for (int i = 0; i < n; i++) {
    if (i == 2) continue;
    total += i;
  }
  return total;
}

static int break_in_for(int *a, int n, int stop) {
  int total = 0;
  for (int i = 0; i < n; i++) {
    if (a[i] == stop) break;
    total += a[i];
  }
  return total;
}

static int and_test(int *a, int n, int stop) {
  int i = 0;
  while (i < n && a[i] != stop) i++;
  return i;
}

static int or_test(int low, int high) {
  int i = 0;
  while (i < low || i < high) i++;
  return i;
}

/* The inner loop runs 0, 1, 2 and 3 trips. */
static int nested(int n) {
  int total = 0;
  for (int y = 0; y < n; y++) {
    for (int x = 0; x < y; x++) total += y * 10 + x;
  }
  return total;
}

static int unsigned_down(unsigned n) {
  unsigned total = 0;
  for (unsigned i = n; i > 0; i--) total += i;
  return (int)total;
}

/* The counter passes 255 and comes round to 4. */
static int byte_wraps(unsigned char start) {
  int trips = 0;
  for (unsigned char c = start; c != 4; c++) trips++;
  return trips;
}

static int signed_byte(int first, int end) {
  int total = 0;
  for (signed char c = (signed char)first; c < end; c++) total += c;
  return total;
}

static int constant_bounds(int *a) {
  int total = 0;
  for (int i = 0; i < 5; i++) total += a[i];
  for (int i = 5; i < 5; i++) total += 1000;
  return total;
}

static int forever_with_break(int *a) {
  int i = 0;
  while (1) {
    if (a[i] == 0) break;
    i++;
  }
  return i;
}

static int long_test(int *a, int stop) {
  int i = 0;
  while (a[i] * 100 + a[i + 1] * 10 + a[i + 2] != stop) i++;
  return i;
}

/* A do-while runs its body before the first test. */
static int do_while(int n) {
  int trips = 0;
  do {
    trips++;
    n--;
  } while (n > 0);
  return trips;
}

static int test_at_bottom(int n) {
  int i = 0;
  int total = 0;
  goto test;
body:
  total += i;
  i++;
test:
  if (i < n) goto body;
  return total;
}

static int goto_back(int n) {
  int i = 0;
  int total = 0;
again:
  if (i >= n) goto done;
  total += i;
  i++;
  goto again;
done:
  return total;
}

int main(void) {
  if (count_up(runtime(0)) != 100) return 1;
  if (count_up(runtime(-3)) != 100) return 2;
  if (count_up(runtime(1)) != 100 + 0) return 3;
  if (count_up(runtime(5)) != 100 + 0 + 1 + 2 + 3 + 4) return 4;

  if (call_in_test(runtime(1)) != 0 * 10 + 1) return 5;
  if (call_in_test(runtime(4)) != 3 * 10 + 4) return 6;
  if (empty_body(runtime(5)) != 5) return 7;
  if (increment_in_test(runtime(0)) != 0 * 10 + 1) return 8;
  if (increment_in_test(runtime(3)) != (1 + 2 + 3) * 10 + 4) return 9;
  if (assignment_in_test(values, runtime(5)) != 5 * 10 + 4) return 10;
  if (assignment_in_test(values, runtime(2)) != 3 * 10 + 0) return 11;
  if (element_in_test(values) != 3 + 1 + 4 + 1 + 5) return 12;
  if (element_in_test(values + 5) != 0) return 13;
  if (static_in_test(runtime(7)) != 4 * 10 + 1) return 14;
  if (static_in_test(runtime(0)) != 0) return 15;

  if (continue_in_while(runtime(6)) != 2 + 4 + 6) return 16;
  if (continue_in_for(runtime(5)) != 0 + 1 + 3 + 4) return 17;
  if (break_in_for(values, runtime(6), runtime(4)) != 3 + 1) return 18;
  if (break_in_for(values, runtime(3), runtime(9)) != 3 + 1 + 4) return 19;
  if (and_test(values, runtime(6), runtime(4)) != 2) return 20;
  if (and_test(values, runtime(4), runtime(5)) != 4) return 21;
  if (and_test(values, runtime(0), runtime(3)) != 0) return 22;
  if (or_test(runtime(2), runtime(5)) != 5) return 23;
  if (or_test(runtime(4), runtime(1)) != 4) return 24;
  if (or_test(runtime(0), runtime(0)) != 0) return 25;
  if (nested(runtime(4)) != 10 + 20 + 21 + 30 + 31 + 32) return 26;
  if (nested(runtime(1)) != 0) return 27;

  if (unsigned_down((unsigned)runtime(4)) != 4 + 3 + 2 + 1) return 28;
  if (unsigned_down((unsigned)runtime(0)) != 0) return 29;
  if (byte_wraps((unsigned char)runtime(250)) != 10) return 30;
  if (byte_wraps((unsigned char)runtime(4)) != 0) return 31;
  if (signed_byte(runtime(-3), runtime(2)) != -3 - 2 - 1 + 0 + 1) return 32;
  if (signed_byte(runtime(2), runtime(2)) != 0) return 33;

  if (constant_bounds(values) != 3 + 1 + 4 + 1 + 5) return 34;
  if (forever_with_break(values) != 5) return 35;
  if (forever_with_break(values + 5) != 0) return 36;
  if (long_test(values, runtime(415)) != 2) return 37;
  if (long_test(values, runtime(314)) != 0) return 38;
  if (do_while(runtime(3)) != 3) return 39;
  if (do_while(runtime(0)) != 1) return 40;
  if (test_at_bottom(runtime(4)) != 0 + 1 + 2 + 3) return 41;
  if (test_at_bottom(runtime(0)) != 0) return 42;
  if (goto_back(runtime(4)) != 0 + 1 + 2 + 3) return 43;
  if (goto_back(runtime(0)) != 0) return 44;

  return 0;
}
