void wake(int core) { /* `ipi n` encodes the core; a variable needs a switch. */
  __builtin_ipi(core);
}
