/*
 * Common subexpressions around an atomic builtin (src/TAC.h, "Builtins as
 * barriers"). A builtin clobbers no register and cannot change a local whose
 * address is never taken, so in reused `a + b` is computed once although a
 * builtin stands between its two uses; across the call in around_call it is
 * computed twice. Two builtins with the same operands are two accesses, and
 * both stay in twice.
 */

int callee(int *word);

int reused(int a, int b, int *word) {
  int first = a + b;
  __atomic_fetch_add(word, first);
  int second = a + b;
  return first + second;
}

int around_call(int a, int b, int *word) {
  int first = a + b;
  callee(word);
  int second = a + b;
  return first + second;
}

int twice(int *word) {
  int first = __atomic_fetch_add(word, 1);
  int second = __atomic_fetch_add(word, 1);
  return first + second;
}
