/*
 * A program that declares a function with the name of a builtin gets its own
 * function (src/builtins.h). Dioptase-OS relied on that while its atomics
 * were assembly routines behind prototypes with these names. Each function
 * here does something the builtin of its name does not, so the results tell
 * which of the two ran.
 * Expected: main returns 0.
 */
#ifdef __GNUC__
/* Host build: GCC does not let a program define the names of its builtins. */
#define __atomic_fetch_add own_fetch_add
#define __atomic_load_n own_load_n
#define __builtin_popcount own_popcount
#define __builtin_tlbc own_tlbc
#endif

/* Subtracts, and returns the new value. */
int __atomic_fetch_add(int* word, int amount) {
  *word = *word - amount;
  return *word;
}

/* Only declared before its use, as in a header. */
int __atomic_load_n(int* word);

int __builtin_popcount(unsigned value) {
  return 77;
}

/* The name of a privileged builtin, in a program that is not a kernel. */
static int flushes;
void __builtin_tlbc(void) {
  flushes = flushes + 1;
}

int main(void) {
  int word = 10;
  if (__atomic_fetch_add(&word, 3) != 7 || word != 7) return 1;
  if (__atomic_load_n(&word) != 7 + 1000) return 2;
  if (__builtin_popcount(0xFF) != 77) return 3;
  __builtin_tlbc();
  __builtin_tlbc();
  if (flushes != 2) return 4;
  return 0;
}

int __atomic_load_n(int* word) {
  return *word + 1000;
}
