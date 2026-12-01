/*
 * A parameter declared as an array is a pointer in the function's type
 * wherever that type is written: in a function pointer's declaration, in a
 * function pointer parameter, in a cast, and for arrays of arrays, where it
 * is a pointer to the row type. bcc used to adjust only the parameters of
 * function declarations, so `int (*fp)(int[4]) = take;` did not typecheck.
 *
 * Expected: main returns 0. Each check returns its own number on failure.
 */

int take(int a[4]) { /* Declared with a size; the type is int (int *). */
  return a[0] + a[3];
}

int last_of_row(int m[2][3], int row) { /* m is a pointer to rows of three ints. */
  return m[row][2];
}

/* A function pointer parameter whose own parameter is written as an array. */
int apply(int (*fn)(int[4]), int* values) {
  return fn(values);
}

/* The same function type spelled with the pointer. */
int apply_pointer(int (*fn)(int*), int values[4]) {
  return fn(values);
}

int main(void) {
  int values[4] = {7, 0, 0, 5};
  int grid[2][3] = {{1, 2, 3}, {4, 5, 6}};

  int (*fp)(int[4]) = take;
  if (fp(values) != 7 + 5) return 1;

  int (*fq)(int*) = fp; /* Both are int (*)(int *). */
  if (fq(values) != 7 + 5) return 2;

  if (apply(take, values) != 7 + 5) return 3;
  if (apply(fq, values) != 7 + 5) return 4;
  if (apply_pointer(fp, values) != 7 + 5) return 5;

  int (*rows)(int[2][3], int) = last_of_row;
  int (*rows_pointer)(int (*)[3], int) = rows;
  if (rows(grid, 1) != 6) return 6;
  if (rows_pointer(grid, 0) != 3) return 7;

  if (((int (*)(int[4]))take)(values) != 7 + 5) return 8;

  /* An array of function pointers, each taking an array parameter. */
  int (*table[2])(int[4]) = {take, fp};
  if (table[1](values) != 7 + 5) return 9;

  /* A pointer to function has one size however its parameter is spelled. */
  if (sizeof(int (*)(int[4])) != sizeof(int (*)(int*))) return 10;

  return 0;
}
