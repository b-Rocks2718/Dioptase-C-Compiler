/*
 * Loop rotation replaces the jump back to a loop's test with a copy of the
 * test that branches to a new label in front of the body. counted shows it
 * for a test that is one conditional jump, four_instructions for the longest
 * test the pass copies. The other two loops keep their jump back: the test of
 * five_instructions is too long, and the first jump of either goes to the
 * body, not out of the loop. What a rotated loop must do when it runs is
 * checked in tests/exec/loop_rotation.c.
 */

int counted(int n) {
  int total = 0;
  for (int i = 0; i < n; i++) total += i;
  return total;
}

int four_instructions(int *a, int stop) {
  int i = 0;
  while (a[i] * 3 != stop) i++;
  return i;
}

int five_instructions(int *a, int stop) {
  int i = 0;
  while (a[i] * 3 + i != stop) i++;
  return i;
}

int either(int low, int high) {
  int i = 0;
  while (i < low || i < high) i++;
  return i;
}
