/*
 * Arrays declared without a size, `T a[] = ...`, take it from the
 * initializer: one element per item of a brace-enclosed list, or a string
 * literal's characters and its terminating zero. Only the outermost
 * dimension may be left out. A parameter written `T a[]` is a pointer.
 *
 * Covers file-scope, static, and automatic arrays, lists whose items are not
 * constants, arrays of pointers, structs, and arrays, and sizeof, which only
 * works if the completed size reaches every later pass; and `T a[]` in the
 * parameter lists of functions, function pointers, and casts.
 *
 * Expected: main returns 0. Each check returns its own number on failure.
 */

struct Point { int x; int y; };

int primes[] = {2, 3, 5, 7, 11};
char greeting[] = "hello";
char* names[] = {"ab", "cde", "f"};
int grid[][3] = {{1, 2, 3}, {4, 5}};
struct Point corners[] = {{1, 2}, {3, 4}, {5, 6}};
unsigned char bytes[] = {255, 1};

int sum(int values[], int count) { /* The parameter is an int pointer. */
  int total = 0;
  for (int i = 0; i < count; i++) total += values[i];
  return total;
}

int first_of_row(int rows[][3], int row) { /* A pointer to rows of three ints. */
  return rows[row][0];
}

/* `int v[]` is a pointer in a function pointer's parameter list too. */
int apply(int (*fn)(int v[], int n), int values[], int count) {
  return fn(values, count);
}

/* A prototype and its definition may spell the same parameter either way. */
int head(int values[]);
int head(int* values) { return values[0]; }

static int evens[] = {2, 4}, odds[] = {1, 3, 5};
char joined[] = "a\0b" "c";
char rows[][4] = {"ab", "cde"};
extern int table[3];
int table[] = {7, 8, 9};

int main(void) { /* Check sizes and contents at every storage duration. */
  if (sizeof(primes) != 5 * sizeof(int)) return 1;
  if (sum(primes, sizeof(primes) / sizeof(primes[0])) != 2 + 3 + 5 + 7 + 11) return 2;

  if (sizeof(greeting) != 6) return 3;
  if (greeting[4] != 'o' || greeting[5] != 0) return 4;

  if (sizeof(names) != 3 * sizeof(char*)) return 5;
  if (names[1][2] != 'e' || names[2][0] != 'f') return 6;

  /* The short second row is padded with a zero. */
  if (sizeof(grid) != 2 * 3 * sizeof(int)) return 7;
  if (grid[1][1] != 5 || grid[1][2] != 0) return 8;
  if (first_of_row(grid, 1) != 4) return 9;

  if (sizeof(corners) / sizeof(corners[0]) != 3) return 10;
  if (corners[2].x + corners[2].y != 5 + 6) return 11;

  if (sizeof(bytes) != 2 || bytes[0] != 255) return 12;

  static int squares[] = {1, 4, 9, 16};
  if (sizeof(squares) / sizeof(squares[0]) != 4) return 13;
  squares[3] += 1;
  if (sum(squares, 4) != 1 + 4 + 9 + 17) return 14;

  int a = 6;
  int b = 7;
  int products[] = {a * b, a + b, a - b};
  if (sizeof(products) != 3 * sizeof(int)) return 15;
  if (products[0] != 42 || products[2] != -1) return 16;

  char word[] = "hi";
  word[0] = 'H';
  if (sizeof(word) != 3 || word[0] != 'H' || word[2] != 0) return 17;

  char empty[] = "";
  if (sizeof(empty) != 1 || empty[0] != 0) return 18;

  int one[] = {9};
  if (sizeof(one) != sizeof(int) || one[0] != 9) return 19;

  int (*adder)(int[], int) = sum;
  if (adder(primes, 2) != 2 + 3) return 20;
  if (apply(sum, primes, 3) != 2 + 3 + 5) return 21;
  if (((int (*)(int[], int))adder)(primes, 1) != 2) return 22;
  if (head(primes) != 2) return 23;

  /* Two arrays in one declaration, each with its own size. */
  if (sizeof(evens) != 2 * sizeof(int) || sizeof(odds) != 3 * sizeof(int)) return 24;
  /* Adjacent literals are one string; the zero inside it counts. */
  if (sizeof(joined) != 5 || joined[2] != 'b' || joined[3] != 'c') return 25;
  if (sizeof(rows) != 2 * 4 || rows[0][2] != 0 || rows[1][2] != 'e') return 26;
  /* A sized declaration and the definition without a size are one object. */
  if (sizeof(table) != 3 * sizeof(int) || table[2] != 9) return 27;

  int total = 0;
  for (int steps[] = {1, 2, 3}, i = 0; i < 3; i++) total += steps[i];
  if (total != 1 + 2 + 3) return 28;

  return 0;
}
