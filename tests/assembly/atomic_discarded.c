/*
An atomic builtin whose value is thrown away is lowered without a place for
it, also without -opt: the instruction names scratch r9 as its destination
and nothing stores a result or copies one.

That holds wherever C discards the value of an expression (src/TAC.c,
discarded_expr_to_TAC), not only in an expression statement: in the first and
third expression of a `for`, on the left of a comma, under a cast to void, and
on the right of a comma that is itself discarded. value_used is the contrast:
the right side of its comma is the value returned, so that one result is
stored.
*/

void in_for(int *word) {
  for (__atomic_exchange_n(word, 5); *word < 8; __atomic_fetch_add(word, 1)) {
  }
}

void in_comma(int *word) {
  __atomic_fetch_add(word, 1), __atomic_exchange_n(word, 9);
}

void under_cast(int *word) {
  (void)(__atomic_fetch_add(word, 2), __atomic_exchange_n(word, 3));
}

void in_arm(int *word, int c) {
  c ? (void)__atomic_fetch_add(word, 1) : (void)0;
}

int value_used(int *word) {
  return (__atomic_fetch_add(word, 4), __atomic_exchange_n(word, 6));
}
