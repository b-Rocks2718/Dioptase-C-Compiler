/*
 * A function declaration that is not a definition may leave its parameters'
 * names out (C11 6.7.6.3p6): `int add(int, int);`. bcc used to reject the
 * first such declaration of a function and crash on a later one.
 *
 * Covers file-scope and block-scope prototypes, no names and some names,
 * pointers, arrays (which are pointers), structs by value and by pointer,
 * function pointers whose own parameters have no names, and repeating a
 * declaration with and without names before and after the definition.
 *
 * Expected: main returns 0. Each check returns its own number on failure.
 */

struct Pair { int first; int second; };

int add(int, int);
int scale(int value, int);
int first_char(const char*);
int sum(int [], int);
int last_of_row(int [][3], int);
int pair_total(struct Pair);
int pair_first(struct Pair*);
int apply(int (*)(int, int), int, int);
void set_to(int*, int);

int add(int, int);       /* The same declaration again. */
int add(int left, int);  /* And with one name. */

int add(int a, int b) {
  return a + b;
}

int add(int, int);       /* A prototype after the definition. */

int scale(int value, int factor) {
  return value * factor;
}

int first_char(const char* text) {
  return text[0];
}

int sum(int values[], int count) {
  int total = 0;
  for (int i = 0; i < count; i++) total += values[i];
  return total;
}

int last_of_row(int rows[][3], int row) {
  return rows[row][2];
}

int pair_total(struct Pair pair) {
  return pair.first + pair.second;
}

int pair_first(struct Pair* pair) {
  return pair->first;
}

int apply(int (*fn)(int, int), int a, int b) {
  return fn(a, b);
}

void set_to(int* target, int value) {
  *target = value;
}

int main(void) {
  /* Block-scope prototypes, one of a function defined after main. */
  int scale(int, int);
  int later(int, char);
  extern int first_char(const char*);

  int values[4] = {1, 2, 3, 4};
  int grid[2][3] = {{1, 2, 3}, {4, 5, 6}};
  struct Pair pair = {20, 3};
  int target = 0;

  if (add(2, 3) != 5) return 1;
  if (scale(6, 7) != 42) return 2;
  if (first_char("xyz") != 'x') return 3;
  if (sum(values, 4) != 1 + 2 + 3 + 4) return 4;
  if (last_of_row(grid, 1) != 6) return 5;
  if (pair_total(pair) != 23) return 6;
  if (pair_first(&pair) != 20) return 7;
  if (apply(add, 30, 12) != 42) return 8;
  if (apply(scale, 5, 9) != 45) return 9;
  set_to(&target, 17);
  if (target != 17) return 10;
  if (later(40, 2) != 42) return 11;
  return 0;
}

int later(int base, char extra) {
  return base + extra;
}
