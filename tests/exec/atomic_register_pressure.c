/*
 * Atomic builtins in the middle of more live values than the machine has
 * registers. A builtin clobbers no register, so under -opt every value that
 * has a register keeps it across the builtin, and a value that has none
 * reaches the instruction through a scratch register. The far_ variables
 * are read first and used once, which makes them the ones register
 * allocation leaves in memory; the near_ ones are used often and keep a
 * register. The builtins below mix the two as pointer, value and result.
 * Expected: main returns 0.
 */
#ifdef __GNUC__
/* Host build: GCC's builtins of these names take a memory order last. */
#define __atomic_exchange_n(p, v) __atomic_exchange_n((p), (v), __ATOMIC_SEQ_CST)
#define __atomic_fetch_add(p, v) __atomic_fetch_add((p), (v), __ATOMIC_SEQ_CST)
#define __atomic_load_n(p) __atomic_load_n((p), __ATOMIC_SEQ_CST)
#define __atomic_store_n(p, v) __atomic_store_n((p), (v), __ATOMIC_SEQ_CST)
#endif

static int words[4];

/*
 * in[0..9] are 1..10, so a0..a9 are 1..10, b0..b9 are 101..110 and c0..c9
 * are 201..210; all thirty are live across the builtins. in[10..13] are
 * 301..304 and ptrs[i] is &words[i]. The comments give the word's value
 * after each line.
 */
static int crowded(int* in, int** ptrs, int* results) {
  int* far_p0 = ptrs[0];
  int* far_p1 = ptrs[1];
  int* far_p2 = ptrs[2];
  int far_v0 = in[10];
  int far_v1 = in[11];
  int far_v2 = in[12];
  int* near_p = ptrs[3];
  int near_v = in[13];
  int a0 = in[0], a1 = in[1], a2 = in[2], a3 = in[3], a4 = in[4];
  int a5 = in[5], a6 = in[6], a7 = in[7], a8 = in[8], a9 = in[9];
  int b0 = a0 + 100, b1 = a1 + 100, b2 = a2 + 100, b3 = a3 + 100, b4 = a4 + 100;
  int b5 = a5 + 100, b6 = a6 + 100, b7 = a7 + 100, b8 = a8 + 100, b9 = a9 + 100;
  int c0 = a0 + 200, c1 = a1 + 200, c2 = a2 + 200, c3 = a3 + 200, c4 = a4 + 200;
  int c5 = a5 + 200, c6 = a6 + 200, c7 = a7 + 200, c8 = a8 + 200, c9 = a9 + 200;
  int early = a0 + a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8 + a9;
  early += b0 + b1 + b2 + b3 + b4 + b5 + b6 + b7 + b8 + b9;
  early += c0 + c1 + c2 + c3 + c4 + c5 + c6 + c7 + c8 + c9;

  int r0 = __atomic_exchange_n(far_p0, near_v); /* words[0] = 304 */
  int r1 = __atomic_fetch_add(near_p, far_v0);  /* words[3] = 4000 + 301 */
  int r2 = __atomic_exchange_n(far_p1, far_v1); /* words[1] = 302 */
  __atomic_store_n(far_p2, near_v);             /* words[2] = 304 */
  int r3 = __atomic_load_n(near_p);
  int r4 = __atomic_fetch_add(near_p, near_v);  /* words[3] = 4301 + 304 */
  __atomic_fetch_add(near_p, far_v2);           /* words[3] = 4605 + 303 */
  near_v = __atomic_exchange_n(near_p, near_v); /* words[3] = 304 */

  /* In the opposite order, so that nothing of `early` can be reused. */
  int late = c9 + c8 + c7 + c6 + c5 + c4 + c3 + c2 + c1 + c0;
  late += b9 + b8 + b7 + b6 + b5 + b4 + b3 + b2 + b1 + b0;
  late += a9 + a8 + a7 + a6 + a5 + a4 + a3 + a2 + a1 + a0;
  results[0] = r0;
  results[1] = r1;
  results[2] = r2;
  results[3] = r3;
  results[4] = r4;
  results[5] = near_v;
  return early + late + *near_p;
}

int main(void) {
  int in[14];
  int* ptrs[4];
  int results[6];
  for (int i = 0; i < 10; i++) in[i] = i + 1;
  for (int i = 0; i < 4; i++) {
    in[10 + i] = 301 + i;
    ptrs[i] = &words[i];
    words[i] = 1000 * (i + 1);
  }

  if (crowded(in, ptrs, results) != 2 * (55 + 1055 + 2055) + 304) return 1;
  if (results[0] != 1000 || results[1] != 4000 || results[2] != 2000) return 2;
  if (results[3] != 4301 || results[4] != 4301 || results[5] != 4908) return 3;
  if (words[0] != 304 || words[1] != 302 || words[2] != 304 || words[3] != 304) return 4;
  return 0;
}
