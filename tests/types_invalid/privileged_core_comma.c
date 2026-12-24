void wake(void) { /* A constant expression has no comma that is evaluated. */
  __builtin_ipi((1, 2));
}
