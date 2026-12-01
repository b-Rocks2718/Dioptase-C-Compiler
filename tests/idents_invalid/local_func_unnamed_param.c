/* A prototype inside a function whose parameter has no name. Unnamed
 * parameters are not supported; this used to crash the compiler, because
 * only declarations at file scope were checked for them. */
int main(void) {
  int twice(int);
  return twice(2);
}
