int main(void) { /* CID (cr9) is the read-only core ID. */
  unsigned core = __builtin_crmv_read(9);
  __builtin_crmv_write(9, core + 1);
  return 0;
}
