/* A case label is an integer constant expression, and that has no comma
 * operator in a part that is evaluated (C11 6.6p3). */
int main(void) {
  switch (2) {
    case (1, 2):
      return 0;
  }
  return 1;
}
