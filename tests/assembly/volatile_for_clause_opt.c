/*
 * A `for` clause that only names a volatile object reads it, as the statement
 * `status;` does. C evaluates the first and the third expression of a `for`
 * as void expressions, and reading a volatile object is a side effect. Here
 * the first clause names a variable and the third an object behind a pointer.
 * With -opt, to show that both reads are still there in the end.
 */

volatile int status;

int poll(volatile int *port, int rounds) {
  int n = 0;
  for (status; n < rounds; *port) {
    n = n + 1;
  }
  return n;
}
