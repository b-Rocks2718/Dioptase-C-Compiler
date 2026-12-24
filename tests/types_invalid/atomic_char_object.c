int main(void) { /* The machine has no atomic instruction for a byte. */
  char flag = 0;
  return __atomic_exchange_n(&flag, 1);
}
