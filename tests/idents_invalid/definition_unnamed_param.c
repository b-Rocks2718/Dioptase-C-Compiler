/* Only a declaration without a body may leave a parameter's name out. A
 * definition must name every parameter (C11 6.9.1p5). */
int twice(int, int count) {
  return count * 2;
}
int main(void) { return twice(0, 2); }
