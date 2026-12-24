int main(void) { /* A privileged instruction traps in user mode, so it needs -kernel. */
  __builtin_tlbc();
  return 0;
}
