int main(void) { /* A value is an unsigned int; a pointer needs a cast. */
  int page;
  __builtin_tlbi(&page);
  return 0;
}
