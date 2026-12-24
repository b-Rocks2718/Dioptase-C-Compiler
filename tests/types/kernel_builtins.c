int main(void) { /* The privileged builtins take unsigned int values and give unsigned int or nothing. */
  int small = 3;
  char narrow = 4;
  unsigned char* page = 0;
  unsigned core = __builtin_crmv_read(9);
  unsigned old = __builtin_crmv_write(1, small);
  unsigned user_sp = __builtin_crmv_read_r31();
  unsigned entry = __builtin_tlbr((unsigned)page);
  __builtin_crmv_write_r31(narrow);
  __builtin_tlbw(entry, 4096);
  __builtin_tlbi(small);
  __builtin_tlbc();
  __builtin_ipi(1 + 2);
  __builtin_mode_sleep();
  __builtin_mode_halt();
  return core + old + user_sp;
}
