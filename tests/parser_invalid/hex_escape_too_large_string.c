/* A \x escape in a string must fit in a byte. The lexer leaves string escapes
 * to the parser, so this error is reported there, and the compiler must still
 * exit through its normal cleanup path (the Memcheck suite checks that). */
const char* str = "abc\x100";
int main(void) { return 0; }
