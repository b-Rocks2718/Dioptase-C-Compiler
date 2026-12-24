/*
 * Atomic builtins in the places where C discards the value of an
 * expression other than an expression statement: the first and third
 * expression of a `for`, the left side of a comma, a cast to void, and the
 * right side of a comma that is itself discarded. There the builtin is
 * lowered without a place for its value (src/TAC.c, discarded_expr_to_TAC);
 * it still has to run, once, and in order.
 *
 * tests/assembly/atomic_discarded.c shows the instructions.
 * Every check returns its own number. Expected: main returns 0.
 */
#ifdef __GNUC__
/* Host build: GCC's builtins of these names take a memory order last. */
#define __atomic_exchange_n(p, v) __atomic_exchange_n((p), (v), __ATOMIC_SEQ_CST)
#define __atomic_fetch_add(p, v) __atomic_fetch_add((p), (v), __ATOMIC_SEQ_CST)
#define __atomic_load_n(p) __atomic_load_n((p), __ATOMIC_SEQ_CST)
#endif

static int word;

int main(void) {
  int i;
  int turns = 0;

  /* first and third expression of a for */
  for (__atomic_exchange_n(&word, 5); word < 8; __atomic_fetch_add(&word, 1)) {
    turns = turns + 1;
  }
  if (turns != 3) return 1;
  if (word != 8) return 2;

  /* both sides of a comma that is a statement */
  __atomic_fetch_add(&word, 1), __atomic_exchange_n(&word, 20);
  if (word != 20) return 3;

  /* on the right of a comma in the update of a for */
  for (i = 0; i < 3; (i = i + 1, __atomic_fetch_add(&word, 10))) {
  }
  if (word != 20 + 3 * 10) return 4;

  /* under a cast to void */
  (void)(__atomic_fetch_add(&word, 2), __atomic_load_n(&word));
  if (word != 52) return 5;

  /* the left side is discarded, the right side is the comma's value */
  if ((__atomic_fetch_add(&word, 3), __atomic_exchange_n(&word, 7)) != 55) return 6;
  if (word != 7) return 7;

  /* a cast to void as the arm of ?:, taken and not taken */
  i = 1;
  i ? (void)__atomic_fetch_add(&word, 4) : (void)0;
  if (word != 11) return 8;
  i = 0;
  i ? (void)__atomic_fetch_add(&word, 4) : (void)0;
  if (word != 11) return 9;

  return 0;
}
