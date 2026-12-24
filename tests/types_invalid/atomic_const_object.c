int main(void) { /* A const object can be loaded atomically but not written. */
  const int limit = 3;
  int seen = __atomic_load_n(&limit);
  return __atomic_exchange_n(&limit, seen);
}
