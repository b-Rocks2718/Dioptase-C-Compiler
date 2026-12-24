/*
 * A comma with a void expression on either side.
 *
 * The left side of a comma is evaluated for its effects only, so a call to a
 * void function can stand there, and a void right side makes the whole
 * expression void. Lowering used to ask both sides for a value: a void left
 * side crashed the compiler without -opt, and a void right side failed in
 * code generation without -opt and crashed with it.
 *
 * add() appends a digit to total, so each check sees which calls ran and in
 * which order. Every check returns its own number. Expected: main returns 0.
 */

static int total;

static void add(int digit) {
  total = total * 10 + digit;
}

int main(void) {
  int i;

  /* void on the left, a value on the right */
  total = 0;
  if ((add(1), total) != 1) return 1;

  /* void on both sides, as a statement and under a cast */
  total = 0;
  (add(1), add(2));
  if (total != 12) return 2;
  (void)(add(3), add(4));
  if (total != 1234) return 3;

  /* a void call in the middle of a chain */
  total = 0;
  if ((add(1), add(2), total + 5) != 12 + 5) return 4;

  /* a value on the left, void on the right */
  total = 0;
  (total = 7, add(1));
  if (total != 71) return 5;

  /* void on the right in the update of a for loop */
  total = 0;
  for (i = 0; i < 3; (i = i + 1, add(i))) {
  }
  if (total != 123) return 6;

  /* as the condition of an if and of a while */
  total = 0;
  if ((add(4), total) != 4) return 7;
  while ((add(1), total) < 400) {
  }
  if (total != 411) return 8;

  /* void commas as both arms of ?:, each taken once */
  total = 0;
  for (i = 0; i < 2; i = i + 1) {
    i ? (add(3), add(4)) : (add(1), add(2));
  }
  if (total != 1234) return 9;

  return 0;
}
