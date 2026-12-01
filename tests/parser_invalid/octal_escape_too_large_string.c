/* An octal escape in a string must fit in a byte, as a \x escape must. */
const char* str = "abc\400";
int main(void) { return 0; }
