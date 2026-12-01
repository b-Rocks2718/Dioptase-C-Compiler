/*
 * Operations on integers narrower than int whose result depends on how the
 * narrow value is widened.
 *
 * Two parts of bcc disagreed about that. Generated code keeps a narrow value
 * as its raw bits, zero-extended in its register, and only an Extend
 * instruction sign-extends it; the constant folder reads a narrow signed
 * operand as its signed value. So:
 * - `>>=`, `/=` and `%=` on a negative signed char or short were computed on
 *   the zero-extended bits whenever the value was not known at compile time;
 * - a signed char or short seen through a cast to its unsigned type, and a
 *   comparison between two unsigned chars, were folded with sign extension
 *   whenever the value was known at compile time (-opt).
 *
 * Each check runs twice: on literals, which -opt folds, and on values that
 * pass through a volatile read, which nothing can fold.
 *
 * Expected: main returns 0. A check on literals returns its number; the same
 * check on runtime values returns 100 more.
 */

volatile int zero = 0;

int runtime(int value) { /* The volatile read keeps `value` out of the folder. */
  return value + zero;
}

int widen(unsigned char value) { /* An unsigned char argument arrives as 0..255. */
  return value;
}

#define LITERAL(x) (x)

#define NARROW_CHECKS(V, base) \
  do { \
    signed char shifted = (signed char)V(-2); \
    shifted >>= 1; \
    if (shifted != -1) return base + 1; \
    signed char shifted_far = (signed char)V(-100); \
    shifted_far >>= 3; \
    if (shifted_far != -13) return base + 2; \
    signed char divided = (signed char)V(-7); \
    divided /= 2; \
    if (divided != -3) return base + 3; \
    signed char remainder = (signed char)V(-7); \
    remainder %= 4; \
    if (remainder != -3) return base + 4; \
    short short_shifted = (short)V(-300); \
    short_shifted >>= 2; \
    if (short_shifted != -75) return base + 5; \
    short short_divided = (short)V(-300); \
    short_divided /= 7; \
    if (short_divided != -42) return base + 6; \
    short short_remainder = (short)V(-300); \
    short_remainder %= 7; \
    if (short_remainder != -6) return base + 7; \
    int by_negative = V(100); \
    signed char negative_three = (signed char)V(-3); \
    by_negative /= negative_three; \
    if (by_negative != -33) return base + 8; \
    unsigned char big = (unsigned char)V(200); \
    unsigned char small = (unsigned char)V(100); \
    if (big < small) return base + 9; \
    if (!(big > small)) return base + 10; \
    if (big <= small) return base + 11; \
    unsigned char halved = (unsigned char)V(250); \
    halved >>= 1; \
    if (halved != 125) return base + 12; \
    unsigned char thirds = (unsigned char)V(250); \
    thirds /= 3; \
    if (thirds != 83) return base + 13; \
    char all_ones = (char)V(255); \
    if ((unsigned char)all_ones != 255) return base + 14; \
    if ((unsigned char)all_ones + 1 != 256) return base + 15; \
    if (widen((unsigned char)all_ones) != 255) return base + 16; \
    unsigned char as_unsigned = all_ones; \
    if (as_unsigned != 255) return base + 17; \
    short minus_one = (short)V(-1); \
    if ((unsigned short)minus_one != 65535) return base + 18; \
    if ((signed char)big != -56) return base + 19; \
    unsigned short forty_thousand = (unsigned short)V(40000); \
    if ((short)forty_thousand != -25536) return base + 20; \
    signed char low = (signed char)V(-1); \
    signed char high = (signed char)V(1); \
    if ((unsigned char)low < (unsigned char)high) return base + 21; \
    if (!(low < high)) return base + 22; \
    switch ((unsigned char)all_ones) { \
      case 255: break; \
      default: return base + 23; \
    } \
  } while (0)

int main(void) {
  NARROW_CHECKS(LITERAL, 0);
  NARROW_CHECKS(runtime, 100);
  return 0;
}
