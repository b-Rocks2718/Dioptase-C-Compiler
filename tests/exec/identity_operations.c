/*
 * Operations that leave their left operand as it is: adding, subtracting,
 * or-ing and xor-ing 0, shifting by 0, multiplying and dividing by 1. The
 * compiler selects a plain copy for them. Indexing an array of one-byte
 * elements and reaching a struct member at offset 0 produce such operations
 * without the source saying so.
 *
 * The near misses next to them must still compute: x & 0, x * 0, x % 1, and
 * the same constants on the left of an operator that does not commute.
 *
 * Inputs pass through a volatile read, so nothing is folded.
 *
 * Expected: main returns 0; a failing check returns its number.
 */

volatile int zero = 0;

int runtime(int value) { /* The volatile read keeps `value` out of the folder. */
  return value + zero;
}

struct Pair {
  int first;
  int second;
};

int main(void) {
  int x = runtime(-37);
  unsigned u = (unsigned)runtime(-37);

  if (x + 0 != -37) return 1;
  if (x - 0 != -37) return 2;
  if ((x | 0) != -37) return 3;
  if ((x ^ 0) != -37) return 4;
  if (x << 0 != -37) return 5;
  if (x >> 0 != -37) return 6;
  if (u >> 0 != 4294967259u) return 7;
  if (x * 1 != -37) return 8;
  if (1 * x != -37) return 9;
  if (x / 1 != -37) return 10;
  if (u / 1 != 4294967259u) return 11;
  if (0 + x != -37) return 12;

  /* Near misses. */
  if ((x & 0) != 0) return 13;
  if (x * 0 != 0) return 14;
  if (x % 1 != 0) return 15;
  if (u % 1 != 0) return 16;
  if (0 - x != 37) return 17;
  if (1 / x != 0) return 18;
  if (0 >> runtime(3) != 0) return 19;
  if (1 << runtime(5) != 32) return 20;
  if (x + 1 != -36) return 21;
  if (x * 2 != -74) return 22;

  /* One-byte elements: the index is scaled by 1. */
  unsigned char bytes[8] = {10, 11, 12, 13, 14, 15, 16, 17};
  int i = runtime(5);
  if (bytes[i] != 15) return 23;
  bytes[i] = 99;
  if (bytes[5] != 99) return 24;
  unsigned char* p = bytes;
  if (*(p + i) != 99) return 25;
  p += i;
  if (*p != 99) return 26;
  p -= runtime(2);
  if (*p != 13) return 27;

  /* A member at offset 0. */
  struct Pair pairs[3] = {{1, 2}, {3, 4}, {5, 6}};
  if (pairs[i - 3].first != 5) return 28;
  int* first = &pairs[runtime(1)].first;
  if (*first != 3) return 29;
  if (first[1] != 4) return 30;

  /* In place on a narrow variable. */
  unsigned char c = (unsigned char)runtime(200);
  c += 0;
  c <<= 0;
  c *= 1;
  if (c != 200) return 31;
  signed char sc = (signed char)runtime(-5);
  sc -= 0;
  sc /= 1;
  if (sc != -5) return 32;

  return 0;
}
