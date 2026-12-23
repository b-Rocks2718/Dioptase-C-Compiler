int main(void) { /* Whether adding to a pointer would scale by the element size is left open; it is rejected. */
  int words[2];
  int *cursor = words;
  __atomic_fetch_add(&cursor, 1);
  return 0;
}
