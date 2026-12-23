unsigned read(int cr) { /* The control register is part of the instruction. */
  return __builtin_crmv_read(cr);
}
