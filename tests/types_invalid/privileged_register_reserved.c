int main(void) { /* cr10 and cr11 are reserved; crmv with one raises an exception. */
  return __builtin_crmv_read(10);
}
