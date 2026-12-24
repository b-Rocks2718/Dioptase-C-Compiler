/*
 * Loop rotation with an atomic builtin in the loop's test (src/TAC.h,
 * "Builtins as barriers"). The test is copied to the bottom of the loop
 * together with its builtin. Each evaluation of the test still runs the
 * builtin once: the first at the top, every later one at the bottom.
 */

void spin(int *lock) {
  while (__atomic_exchange_n(lock, 1) != 0) {
  }
}

int drain(int *word) {
  int total = 0;
  while (__atomic_fetch_add(word, -1) > 0) total++;
  return total;
}
