/*
 * What the optimizer may not do across an atomic builtin (src/TAC.h,
 * "Builtins as barriers"). In each function the builtin itself reads or
 * writes the object the code around it works on, so a pass that looked
 * through the builtin would compute a wrong value here even with one thread:
 *
 * - reread_*: a value read from an object before the builtin is not the
 *   object's value after it (copy propagation, common subexpressions);
 * - stored_*: a store before the builtin is read by it and is not dead, even
 *   when the object is overwritten right after (dead-store elimination);
 * - twice_*: two builtins with the same operands are two accesses;
 * - added_until, widening_steps: a builtin in a loop test runs again each time
 *   round. Loop rotation leaves two copies of it that write the same
 *   temporary, so neither an expression over its result nor a copy of its
 *   result survives either of them.
 *
 * tests/opt/builtin_barrier.c shows the same rule for the cases only another
 * thread could observe.
 * Expected: main returns 0.
 */
#ifdef __GNUC__
/* Host build: GCC's builtins of these names take a memory order last. */
#define __atomic_exchange_n(p, v) __atomic_exchange_n((p), (v), __ATOMIC_SEQ_CST)
#define __atomic_fetch_add(p, v) __atomic_fetch_add((p), (v), __ATOMIC_SEQ_CST)
#define __atomic_load_n(p) __atomic_load_n((p), __ATOMIC_SEQ_CST)
#define __atomic_store_n(p, v) __atomic_store_n((p), (v), __ATOMIC_SEQ_CST)
#endif

static int word;

static int reread_global_after_store(void) {
  word = 4;
  int before = word;
  __atomic_store_n(&word, before + 1);
  return before * 100 + word;
}

static int reread_global_after_exchange(int* p) {
  word = 6;
  int before = word;
  int old = __atomic_exchange_n(p, 9);
  return before * 100 + old * 10 + word;
}

static int reread_local_after_fetch_add(void) {
  int local = 4;
  int* p = &local;
  int before = local;
  __atomic_fetch_add(p, 3);
  return before * 100 + local;
}

static int reread_sum(int* p) {
  word = 10;
  int first = word + 1;
  __atomic_fetch_add(p, 5);
  int second = word + 1;
  return first * 100 + second;
}

static int stored_then_loaded(void) {
  word = 11;
  int seen = __atomic_load_n(&word);
  word = 22;
  return seen;
}

static int stored_then_exchanged(void) {
  int local = 5;
  int* p = &local;
  local = 6;
  int old = __atomic_exchange_n(p, 7);
  local = 8;
  return old * 10 + local;
}

static int stored_then_added(int* p) {
  word = 30;
  int old = __atomic_fetch_add(p, 1);
  word = 40;
  return old;
}

static int twice_added(int* p) {
  word = 0;
  int first = __atomic_fetch_add(p, 2);
  int second = __atomic_fetch_add(p, 2);
  return first * 100 + second * 10 + word;
}

static int twice_exchanged(int* p) {
  word = 1;
  int first = __atomic_exchange_n(p, 5);
  int second = __atomic_exchange_n(p, 5);
  return first * 10 + second;
}

static int added_until(int* p, int step, int limit) {
  int sum = 0;
  int old;
  while ((old = __atomic_fetch_add(p, step)) + step < limit) {
    sum += old + step;
  }
  return sum * 100 + old;
}

static int widening_steps(int* p, int step) {
  int prev = 0;
  int cur;
  int rounds = 0;
  while ((cur = __atomic_fetch_add(p, step)) - prev < 4) {
    if (rounds == 5) break; /* ends the loop if the test is miscompiled */
    prev = cur;
    step = step + 1;
    rounds = rounds + 1;
  }
  return rounds * 100 + cur;
}

int main(void) {
  if (reread_global_after_store() != 4 * 100 + 5) return 1;
  if (reread_global_after_exchange(&word) != 6 * 100 + 6 * 10 + 9) return 2;
  if (reread_local_after_fetch_add() != 4 * 100 + 7) return 3;
  if (reread_sum(&word) != 11 * 100 + 16) return 4;
  if (stored_then_loaded() != 11 || word != 22) return 5;
  if (stored_then_exchanged() != 6 * 10 + 8) return 6;
  if (stored_then_added(&word) != 30 || word != 40) return 7;
  if (twice_added(&word) != 0 * 100 + 2 * 10 + 4) return 8;
  if (twice_exchanged(&word) != 1 * 10 + 5) return 9;
  word = 0;
  if (added_until(&word, 3, 10) != (3 + 6 + 9) * 100 + 9 || word != 12) return 10;
  word = 0;
  if (widening_steps(&word, 3) != 2 * 100 + 7 || word != 3 + 4 + 5) return 11;
  return 0;
}
