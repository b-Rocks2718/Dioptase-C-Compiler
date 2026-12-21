/* Declarations of one function must agree on their parameter types whether
 * or not the parameters are named. */
int length(int);
int length(char*);
int main(void) { return 0; }
