int main(void) { /* A builtin is not an object: it has no address. */
  int (*f)(unsigned) = __builtin_popcount;
  return f(3);
}
