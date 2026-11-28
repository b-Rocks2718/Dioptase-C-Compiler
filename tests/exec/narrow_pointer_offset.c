/*
The integer operand of pointer arithmetic is promoted before it is scaled by
the pointee size, so a char or short offset reaches elements whose byte offset
does not fit the offset's own type. Subscripts and `p + c` with an unsigned
char or unsigned short index used to scale in the index's type and wrap, and
`p + c` with a signed char scaled in signed char.
*/
int arr[400];
unsigned table[4][300];

int subscript_uchar(unsigned char c, int* p) { return p[c]; }
int subscript_schar(signed char c, int* p) { return p[c]; }
int subscript_ushort(unsigned short s) { return table[s][1]; }
int subscript_row_uchar(unsigned char row, int col) { return table[row][col]; }
int* add_uchar(int* p, unsigned char c) { return p + c; }
int* add_uchar_left(unsigned char c, int* p) { return c + p; }
int* add_schar(int* p, signed char c) { return p + c; }
int* sub_uchar(int* p, unsigned char c) { return p - c; }
int* add_assign_uchar(int* p, unsigned char c) { p += c; return p; }
int* sub_assign_schar(int* p, signed char c) { p -= c; return p; }

int main(void) {
  for (int i = 0; i < 400; ++i) arr[i] = i * 3;
  table[3][1] = 5;
  table[3][7] = 9;

  int bad = 0;
  if (subscript_uchar(200, arr) != 600) bad |= 1;
  if (subscript_schar(-2, arr + 10) != 24) bad |= 2;
  if (subscript_ushort(3) != 5) bad |= 4;
  if (subscript_row_uchar(3, 7) != 9) bad |= 8;
  if (add_uchar(arr, 200) != &arr[200]) bad |= 16;
  if (add_uchar_left(200, arr) != &arr[200]) bad |= 32;
  if (add_schar(arr, 100) != &arr[100]) bad |= 64;
  if (sub_uchar(arr + 300, 200) != &arr[100]) bad |= 128;
  if (add_assign_uchar(arr, 200) != &arr[200]) bad |= 256;
  if (sub_assign_schar(arr + 100, -100) != &arr[200]) bad |= 512;
  return bad;
}
