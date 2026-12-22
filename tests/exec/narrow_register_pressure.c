/*
 * More live char and short values than there are registers for them, so with
 * -opt some sit in registers while others are spilled to one- and two-byte
 * frame slots, and the same code has to work on both.
 *
 * - across_call: twelve values stay live across a call, which only the eight
 *   callee-saved registers survive (docs/abi.md).
 * - params_across_call: the same for eight narrow parameters, which arrive in
 *   r1..r8 and may have to be stored straight into their slots.
 * - crowded: twenty-eight values are live at once, three more than there are
 *   allocatable registers.
 *
 * Every value is then changed in place so that it wraps, and compared with
 * what its type holds.
 * Expected: main returns 0; a failing check returns its number.
 */

static int identity(int value) { return value; }

/* A call through this pointer is never inlined. */
static int (*call_identity)(int);

static int across_call(int seed) {
  unsigned char b0 = seed + 100, b1 = seed + 155, b2 = seed + 156;
  signed char c0 = seed + 27, c1 = seed + 28, c2 = seed - 101;
  unsigned short h0 = seed * 655, h1 = seed + 65435, h2 = seed + 65436;
  short s0 = seed + 32667, s1 = seed + 32668, s2 = seed - 101;
  int ten = call_identity(10);
  b0 += ten; b1 += ten; b2 += ten;
  c0 += ten; c1 += ten; c2 += ten;
  h0 += ten; h1 += ten; h2 += ten;
  s0 += ten; s1 += ten; s2 += ten;
  if (b0 != 210) return 1;
  if (b1 != 9) return 2;
  if (b2 != 10) return 3;
  if (c0 != -119) return 4;
  if (c1 != -118) return 5;
  if (c2 != 9) return 6;
  if (h0 != 65510) return 7;
  if (h1 != 9) return 8;
  if (h2 != 10) return 9;
  if (s0 != -32759) return 10;
  if (s1 != -32758) return 11;
  if (s2 != 9) return 12;
  return 0;
}

static int params_across_call(unsigned char b0, signed char c0, unsigned short h0, short s0,
                              unsigned char b1, signed char c1, unsigned short h1, short s1) {
  unsigned char b2 = b0 + 1;
  signed char c2 = c0 + 1;
  unsigned short h2 = h0 + 1;
  short s2 = s0 + 1;
  int ten = call_identity(10);
  b0 += ten; c0 += ten; h0 += ten; s0 += ten;
  b1 -= ten; c1 -= ten; h1 -= ten; s1 -= ten;
  b2 += ten; c2 += ten; h2 += ten; s2 += ten;
  if (b0 != 4) return 1;
  if (c0 != -126) return 2;
  if (h0 != 4) return 3;
  if (s0 != -32766) return 4;
  if (b1 != 251) return 5;
  if (c1 != 123) return 6;
  if (h1 != 65531) return 7;
  if (s1 != 32763) return 8;
  if (b2 != 5) return 9;
  if (c2 != -125) return 10;
  if (h2 != 5) return 11;
  if (s2 != -32765) return 12;
  return 0;
}

static int crowded(int seed) {
  volatile int one = 1;
  unsigned char b0 = seed + one, b1 = b0 + one, b2 = b1 + one, b3 = b2 + one, b4 = b3 + one, b5 = b4 + one, b6 = b5 + one;
  signed char c0 = b6 + one, c1 = c0 + one, c2 = c1 + one, c3 = c2 + one, c4 = c3 + one, c5 = c4 + one, c6 = c5 + one;
  unsigned short h0 = seed * 257 + one, h1 = h0 + one, h2 = h1 + one, h3 = h2 + one, h4 = h3 + one, h5 = h4 + one, h6 = h5 + one;
  short s0 = h6 + one, s1 = s0 + one, s2 = s1 + one, s3 = s2 + one, s4 = s3 + one, s5 = s4 + one, s6 = s5 + one;
  b0 += 250; b1 += 250; b2 += 250; b3 += 250; b4 += 250; b5 += 250; b6 += 250;
  c0 -= 250; c1 -= 250; c2 -= 250; c3 -= 250; c4 -= 250; c5 -= 250; c6 -= 250;
  h0 += 65000; h1 += 65000; h2 += 65000; h3 += 65000; h4 += 65000; h5 += 65000; h6 += 65000;
  s0 += 2000; s1 += 2000; s2 += 2000; s3 += 2000; s4 += 2000; s5 += 2000; s6 += 2000;
  if (b0 != 115 || b1 != 116 || b2 != 117 || b3 != 118 || b4 != 119 || b5 != 120 || b6 != 121) return 1;
  if (c0 != -122 || c1 != -121 || c2 != -120 || c3 != -119 || c4 != -118 || c5 != -117 || c6 != -116) return 2;
  if (h0 != 30305 || h1 != 30306 || h2 != 30307 || h3 != 30308 || h4 != 30309 || h5 != 30310 || h6 != 30311) return 3;
  if (s0 != -32688 || s1 != -32687 || s2 != -32686 || s3 != -32685 || s4 != -32684 || s5 != -32683 || s6 != -32682) return 4;
  return 0;
}

int main(void) {
  call_identity = identity;
  int failed = across_call(call_identity(100));
  if (failed) return failed;
  failed = params_across_call(call_identity(250), call_identity(120), call_identity(65530), call_identity(32760),
                              call_identity(5), call_identity(-123), call_identity(5), call_identity(-32763));
  if (failed) return 20 + failed;
  failed = crowded(call_identity(120));
  if (failed) return 40 + failed;
  return 0;
}
