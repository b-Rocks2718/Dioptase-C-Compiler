/*
 * Local common-subexpression elimination turns a Binary that recomputes a
 * value an earlier result still holds into a Copy from that result: repeated
 * reuses the product, commuted matches a + b with b + a, and inside_if
 * reuses it in a block that can only be entered by falling through from the
 * one that computed it. across_call computes the product again, because a
 * value kept across a call would need a callee-saved register. The cases
 * where reuse would be wrong are in tests/exec/common_subexpr.c.
 */

int callee(void) {
  return 1;
}

int repeated(int a, int b) {
  return a * b + a * b;
}

int commuted(int a, int b) {
  return (a + b) * (b + a);
}

int inside_if(int a, int b, int skip) {
  int first = a * b;
  if (!skip) first = first + a * b;
  return first;
}

int across_call(int a, int b) {
  int first = a * b;
  callee();
  return first + a * b;
}
