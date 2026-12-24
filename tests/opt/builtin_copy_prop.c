/*
 * Copy propagation across an atomic builtin (src/TAC.h, "Builtins as
 * barriers"). A builtin may change any static or address-taken variable, as
 * the call it replaces could, so what was copied into such a variable before
 * the builtin is not known after it: under_lock still reads `shared` after
 * it has the lock, and escaped still reads `local`. A local whose address is
 * never taken is beyond a builtin's reach, and its copy is used across one:
 * kept returns `a`.
 */

static int lock;
static int shared;

int under_lock(void) {
  shared = 1;
  while (__atomic_exchange_n(&lock, 1) != 0) {
  }
  int seen = shared;
  __atomic_store_n(&lock, 0);
  return seen;
}

int escaped(int *word) {
  int local = 2;
  int *p = &local;
  __atomic_fetch_add(word, 1);
  return local + *p;
}

int kept(int a, int *word) {
  int copy = a;
  __atomic_fetch_add(word, 1);
  return copy;
}
