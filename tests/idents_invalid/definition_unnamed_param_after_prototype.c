/* The same when a prototype came first: the prototype may leave the name
 * out, the definition may not. */
int twice(int);
int twice(int) {
  return 2;
}
int main(void) { return twice(1); }
