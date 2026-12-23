struct Pair {
  int first;
  int second;
};

int main(void) { /* An atomic builtin accesses one word, not an aggregate that holds one. */
  struct Pair pair;
  return __atomic_load_n(&pair);
}
