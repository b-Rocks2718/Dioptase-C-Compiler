/*
 * Loop rotation runs before the other passes, so that they see both copies
 * of a loop's test. The first trip of this loop always runs: copy propagation
 * puts i = 0 into the test at the top, constant folding decides it and
 * dead-code elimination removes it. What is left is the test at the bottom,
 * once per trip.
 */

int first_four(int *a) {
  int total = 0;
  for (int i = 0; i < 4; i++) total += a[i];
  return total;
}
