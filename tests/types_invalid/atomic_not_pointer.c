int main(void) { /* An atomic builtin takes the address of the word, not the word. */
  int word = 0;
  return __atomic_load_n(word);
}
