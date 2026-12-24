/*
 * Dead-store elimination around an atomic builtin (src/TAC.h, "Builtins as
 * barriers"). A builtin may read any static or address-taken variable, so a
 * store before it stays even when the variable is overwritten right after:
 * in release the next holder of the lock reads `shared`, and in local_store
 * `word` may point at `local`. A builtin itself is never removed. One whose
 * result nothing reads loses its destination, `void` in the listing, and
 * nothing else.
 */

static int lock;
static int shared;

void release(void) {
  shared = 1;
  __atomic_store_n(&lock, 0);
  shared = 2;
}

int local_store(int *word) {
  int local = 1;
  int *p = &local;
  int old = __atomic_exchange_n(word, 5);
  local = 2;
  return old + *p;
}

void unused_results(int *word) {
  int a = __atomic_exchange_n(word, 1);
  int b = __atomic_fetch_add(word, 2);
  int c = __atomic_load_n(word);
}
