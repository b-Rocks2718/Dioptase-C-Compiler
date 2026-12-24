int main(void) { /* ISR (cr2) can be read with crmv but only eoi changes it. */
  unsigned active = __builtin_crmv_read(2);
  __builtin_crmv_write(2, 0);
  return 0;
}
