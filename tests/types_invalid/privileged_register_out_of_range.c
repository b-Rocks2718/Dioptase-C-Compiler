int main(void) { /* docs/ISA.md defines cr0 to cr12. */
  return __builtin_crmv_read(13);
}
