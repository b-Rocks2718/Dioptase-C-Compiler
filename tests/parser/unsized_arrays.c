/* Arrays written without a size are completed from their initializers, and
 * `T a[]` parameters become pointers, before the AST leaves the parser. */
int primes[] = {2, 3, 5};
char greeting[] = "hi";
int grid[][2] = {{1, 2}, {3, 4}, {5, 6}};

int sum(int values[], int rows[][2]);
int (*visit)(int values[], int rows[][2]);

int main(void){ /* A local array and a static one. */
  int local[] = {1};
  static char* names[] = {"a", "b"};
  return local[0];
}
