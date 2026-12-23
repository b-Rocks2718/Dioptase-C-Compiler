int main(void) { /* A long is two words, which no single instruction exchanges. */
  long total = 0;
  __atomic_store_n(&total, 1);
  return 0;
}
