/* The initializer of a static object is a constant expression, and that has
 * no comma operator in a part that is evaluated (C11 6.6p3). */
static int limit = (1, 2);

int main(void) {
  return limit;
}
