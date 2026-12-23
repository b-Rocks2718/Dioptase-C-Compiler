int main(void) { /* An atomic builtin is generic and has no type of its own to point to. */
  int (*load)(int *) = __atomic_load_n;
  int word = 0;
  return load(&word);
}
