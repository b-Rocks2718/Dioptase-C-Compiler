int main(void) { /* The atomic builtins take no memory order, GCC's last argument. */
  int word = 0;
  return __atomic_load_n(&word, 5);
}
