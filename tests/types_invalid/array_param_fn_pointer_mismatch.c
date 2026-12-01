/* `int[4]` is `int *` in a function type and nothing else: it does not match
 * a function whose parameter is a pointer to something other than int. */
int take(char* text) { return text[0]; }
int main(void) {
  int (*fp)(int[4]) = take;
  return fp(0);
}
