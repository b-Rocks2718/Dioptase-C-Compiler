/* The same for a union: an error reported at the end of the file must still
 * fail the compile. */
int main(void) { return 0; }
union Value { int number;
