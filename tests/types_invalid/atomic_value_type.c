int main(void) { /* The value is converted to the object's type as by assignment: an int is not a pointer. */
  int word = 0;
  int *slot = &word;
  __atomic_store_n(&slot, 5);
  return 0;
}
