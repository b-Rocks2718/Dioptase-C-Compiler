/*
 * Compiler builtins (src/builtins.h): high multiplies, bit counts, and
 * population count, with variable and constant arguments, in expressions, as
 * a returned value (never a tail call), and with arguments that need
 * conversion. A zero argument to clz/ctz is defined as 32 by bcc but
 * undefined in GCC, so those checks, and the two multiply builtins GCC does
 * not have, are arranged for the host build below.
 * Expected: main returns 0.
 */
#ifdef __GNUC__
/* Host build: GCC provides clz/ctz/popcount; define the Dioptase-only ones. */
static int __builtin_mulh(int a, int b) { return (int)(((long long)a * (long long)b) >> 32); }
static unsigned __builtin_mulhu(unsigned a, unsigned b) {
  return (unsigned)(((unsigned long long)a * (unsigned long long)b) >> 32);
}
#define CLZ_OF_ZERO 32
#define CTZ_OF_ZERO 32
#else
#define CLZ_OF_ZERO __builtin_clz(zero)
#define CTZ_OF_ZERO __builtin_ctz(zero)
#endif

/* 16.16 fixed-point multiply: bits 47..16 of the signed 64-bit product. */
static int fixmul(int a, int b) {
  return (__builtin_mulh(a, b) << 16) | (int)((unsigned)(a * b) >> 16);
}

static int ones(unsigned x) { return __builtin_popcount(x); }

int main(void) {
  volatile int big = 100000, neg = -100000, minus_one = -1;
  volatile unsigned all = 0xFFFFFFFFu, zero = 0, bit16 = 0x00010000u, pattern = 0xF0F00001u;
  int a = big, n = neg, m = minus_one;
  unsigned u = all, b16 = bit16, pat = pattern;

  /* 100000 * 100000 = 0x2_540BE400; negated, the high half is -3. */
  if (__builtin_mulh(a, a) != 2 || __builtin_mulh(n, a) != -3) return 1;
  if (__builtin_mulh(m, m) != 0 || __builtin_mulh(m, a) != -1) return 2;
  if (__builtin_mulhu(u, u) != 0xFFFFFFFEu || __builtin_mulhu((unsigned)a, (unsigned)a) != 2u) return 3;
  /* The same bits read as unsigned give a different high half. */
  if (__builtin_mulhu((unsigned)m, (unsigned)a) != 99999u) return 4;

  if (fixmul(3 << 16, 5 << 16) != 15 << 16) return 5;
  if (fixmul(-(3 << 16), 5 << 15) != -(15 << 15)) return 6;
  if (fixmul(a, 1 << 15) != 50000) return 7;

  if (__builtin_clz(b16) != 15 || __builtin_ctz(b16) != 16 || __builtin_popcount(b16) != 1) return 8;
  if (__builtin_clz(u) != 0 || __builtin_ctz(u) != 0 || __builtin_popcount(u) != 32) return 9;
  if (__builtin_popcount(pat) != 9 || __builtin_clz(pat) != 0 || __builtin_ctz(pat) != 0) return 10;
  if (__builtin_clz(1u) != 31 || __builtin_ctz(0x80000000u) != 31) return 11;
  if (CLZ_OF_ZERO != 32 || CTZ_OF_ZERO != 32 || __builtin_popcount(zero) != 0) return 12;

  /* Arguments are converted like parameters: a char widens, an int becomes unsigned. */
  char c = 6;
  if (__builtin_popcount(c) != 2 || __builtin_popcount(m) != 32) return 13;

  /* In larger expressions, as a loop bound, and returned from a function. */
  int total = 0;
  for (int i = 0; i < __builtin_popcount(pat); i++) total += __builtin_ctz(b16 << i);
  if (total != 16 * 9 + 36) return 14;
  if (ones(pat) + ones(b16) != 10) return 15;

  /* floor(log2(x)) for x > 0 is 31 - clz(x). */
  if (31 - __builtin_clz((unsigned)a) != 16) return 16;
  return 0;
}
