/* An array without a size has one element per item of its list. The rows of
 * an array of arrays must therefore be braced: without brace elision, three
 * ints are not rows of two, and the size must not be taken from them as if
 * they were. There is no expected-output file: the test is that this is
 * rejected, whatever the typechecker says about the initializer. */
int grid[][2] = {1, 2, 3};
int main(void) { return 0; }
