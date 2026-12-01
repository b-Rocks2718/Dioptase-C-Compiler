/* An array's elements must have a complete type, also in a parameter with a
 * size inside a function pointer's type, where the parameter is listed as a
 * pointer from the start. */
int each(int (*visit)(void items[4]));
int main(void) { return 0; }
