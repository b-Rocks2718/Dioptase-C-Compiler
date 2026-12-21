/*
 * Branch shapes that if-conversion (-if-convert) turns into conditional
 * moves, checked for both outcomes of each condition: a guarded copy from a
 * variable and from zero, a ternary of two variables, a ternary with a
 * literal arm, a destination that is also a compare operand, and an
 * `if (c) break;` whose two jumps merge. Also covers the cases that must stay
 * branches or keep exact semantics: a static, a volatile, and an
 * address-taken destination, guarded copies in a function with more live
 * values than allocatable registers, and an arm that reads the destination.
 * Functions take their inputs as arguments so nothing is folded.
 * `make test OPT_TEST_FLAGS=-if-convert` runs every shape with all operands
 * in memory, which is the only way to reach the lowering for a spilled
 * conditional move reliably.
 * Expected: main returns 0.
 */
static int max_of(int a, int b) { if (a < b) a = b; return a; }
static unsigned umin_of(unsigned a, unsigned b) { return a < b ? a : b; }
static int floor_zero(int a) { if (a < 0) a = 0; return a; }
static int cap(int a) { if (a > 255) a = 255; return a; }
static int pick(int c, int x, int y) { int r; if (c) r = x; else r = y; return r; }
static int pick_lit(int c, int x) { return c ? 7 : x; }
static int lit_pick(int c, int x) { return c ? x : 7; }
static int self_arm(int c, int x) { int r = 5; r = c ? r : x; return r; }
static int cmp_is_dst(int a, int b) { a = a < b ? b : a; return a; }

static int hits;
static void count_if(int c, int v) { if (c) hits = v; }

static int through_pointer(int c, int v) {
  int slot = 11;
  int* p = &slot;
  if (c) slot = v;
  return *p;
}

static int volatile_dst(int c, int v) {
  volatile int slot = 13;
  if (c) slot = v;
  return slot;
}

static int first_zero(int* p, int n) {
  int i;
  for (i = 0; i < n; i++) {
    if (p[i] == 0) break;
  }
  return i;
}

/* Twenty-four values stay live across the guarded copies, more than there
 * are allocatable registers, so the allocator has to spill some of them. */
static int crowded(int c, int s) {
  volatile int one = 1;
  int v0 = s + one, v1 = v0 + one, v2 = v1 + one, v3 = v2 + one, v4 = v3 + one, v5 = v4 + one;
  int v6 = v5 + one, v7 = v6 + one, v8 = v7 + one, v9 = v8 + one, v10 = v9 + one, v11 = v10 + one;
  int v12 = v11 + one, v13 = v12 + one, v14 = v13 + one, v15 = v14 + one, v16 = v15 + one;
  int v17 = v16 + one, v18 = v17 + one, v19 = v18 + one, v20 = v19 + one, v21 = v20 + one;
  int v22 = v21 + one, v23 = v22 + one;
  if (c < v3) v0 = v23;
  if (c < v5) v22 = v1;
  return v0 + v1 + v2 + v3 + v4 + v5 + v6 + v7 + v8 + v9 + v10 + v11 + v12 + v13 + v14 + v15 +
         v16 + v17 + v18 + v19 + v20 + v21 + v22 + v23;
}

int main(void) {
  if (max_of(3, 9) != 9 || max_of(9, 3) != 9 || max_of(-2, -2) != -2) return 1;
  if (umin_of(0x80000000u, 1u) != 1u || umin_of(1u, 0x80000000u) != 1u) return 2;
  if (floor_zero(-7) != 0 || floor_zero(7) != 7 || floor_zero(0) != 0) return 3;
  if (cap(300) != 255 || cap(255) != 255 || cap(-1) != -1) return 4;
  if (pick(1, 10, 20) != 10 || pick(0, 10, 20) != 20) return 5;
  if (pick_lit(1, 3) != 7 || pick_lit(0, 3) != 3) return 6;
  if (lit_pick(1, 3) != 3 || lit_pick(0, 3) != 7) return 7;
  if (self_arm(1, 9) != 5 || self_arm(0, 9) != 9) return 8;
  if (cmp_is_dst(1, 2) != 2 || cmp_is_dst(2, 1) != 2) return 9;

  count_if(0, 4);
  if (hits != 0) return 10;
  count_if(1, 4);
  if (hits != 4) return 11;
  if (through_pointer(0, 6) != 11 || through_pointer(1, 6) != 6) return 12;
  if (volatile_dst(0, 6) != 13 || volatile_dst(1, 6) != 6) return 13;

  int data[4] = {5, 6, 0, 7};
  if (first_zero(data, 4) != 2 || first_zero(data, 2) != 2 || first_zero(data, 1) != 1) return 14;

  /* s = 0: v_k = k + 1. Sum of 1..24 is 300. */
  if (crowded(100, 0) != 300) return 15;            /* neither copy happens */
  if (crowded(5, 0) != 300 - 23 + 2) return 16;     /* only v22 = v1 */
  if (crowded(0, 0) != 300 - 1 + 24 - 23 + 2) return 17; /* both copies */
  return 0;
}
