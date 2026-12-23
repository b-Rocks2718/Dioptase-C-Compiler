/*
 * A builtin under a condition runs only when the condition holds (src/TAC.h,
 * "Builtins as barriers": it runs once each time control reaches it, where
 * it stands). The conditional-move pass rewrites `if (c) x = y;` so that the
 * move always executes, which is harmless for a register. A builtin writes
 * memory, a control register or the TLB, so it has to stay behind its branch.
 *
 * Each function is called with its condition false and then true, and what
 * the builtin writes is checked after both. The conditions come from two
 * static objects so that they are still unknown after inlining.
 *
 * The privileged half needs kernel mode and runs only in the full emulator's
 * harness, which defines EMU_EXEC_FULL (see kernel_builtins.c).
 * Every check returns its own number. Expected: main returns 0.
 */
#ifdef __GNUC__
/* Host build: GCC's builtins of these names take a memory order last. */
#define __atomic_exchange_n(p, v) __atomic_exchange_n((p), (v), __ATOMIC_SEQ_CST)
#define __atomic_fetch_add(p, v) __atomic_fetch_add((p), (v), __ATOMIC_SEQ_CST)
#define __atomic_load_n(p) __atomic_load_n((p), __ATOMIC_SEQ_CST)
#define __atomic_store_n(p, v) __atomic_store_n((p), (v), __ATOMIC_SEQ_CST)
#endif

static int off;
static int on = 1;
static int word;

/* The builtin is the whole body of the `if`. */
static void add_if(int* p, int c) {
  if (c) __atomic_fetch_add(p, 5);
}

static void swap_if(int* p, int c) {
  if (c) __atomic_exchange_n(p, 9);
}

static void store_if(int* p, int c) {
  if (c) __atomic_store_n(p, 3);
}

static int load_if(int* p, int c) {
  int seen = -1;
  if (c) seen = __atomic_load_n(p);
  return seen;
}

static int swapped_if(int* p, int v, int c) {
  if (c) v = __atomic_exchange_n(p, v);
  return v;
}

/* One builtin in each arm: exactly one of them runs. */
static void add_or_swap(int* p, int c) {
  if (c) __atomic_fetch_add(p, 1);
  else __atomic_exchange_n(p, 100);
}

/* && and ?: evaluate the builtin only when their first operand allows it. */
static int and_swap(int* p, int c) {
  return c && __atomic_exchange_n(p, 6);
}

static int pick_add(int* p, int c) {
  return c ? __atomic_fetch_add(p, 2) : -1;
}

/* In a loop the builtin runs in the rounds whose condition holds. */
static int add_odd(int* p, int n) {
  for (int i = 0; i < n; i++) {
    if (i & 1) __atomic_fetch_add(p, i);
  }
  return __atomic_load_n(p);
}

static int atomics(void) {
  word = 10;
  add_if(&word, off);
  if (word != 10) return 1;
  add_if(&word, on);
  if (word != 15) return 2;

  swap_if(&word, off);
  if (word != 15) return 3;
  swap_if(&word, on);
  if (word != 9) return 4;

  store_if(&word, off);
  if (word != 9) return 5;
  store_if(&word, on);
  if (word != 3) return 6;

  if (load_if(&word, off) != -1) return 7;
  if (load_if(&word, on) != 3) return 8;

  if (swapped_if(&word, 20, off) != 20 || word != 3) return 9;
  if (swapped_if(&word, 20, on) != 3 || word != 20) return 10;

  add_or_swap(&word, on);
  if (word != 21) return 11;
  add_or_swap(&word, off);
  if (word != 100) return 12;

  if (and_swap(&word, off) != 0 || word != 100) return 13;
  if (and_swap(&word, on) != 1 || word != 6) return 14;

  if (pick_add(&word, off) != -1 || word != 6) return 15;
  if (pick_add(&word, on) != 6 || word != 8) return 16;

  word = 0;
  if (add_odd(&word, 8) != 1 + 3 + 5 + 7) return 17;
  return 0;
}

#ifdef EMU_EXEC_FULL

/* docs/ISA.md, "Control Registers". */
enum ControlRegister { CR_PID = 1 };

/*
 * A page above the 128 MiB that kernel mode addresses without the TLB, and
 * an entry for it: a page number from bit 12 up, the flags R and W in bits 0
 * and 1 (docs/ISA.md, "TLB Structure").
 */
#define PAGE 0x80000000
#define ENTRY 0x9003

static void pid_if(unsigned pid, int c) {
  if (c) __builtin_crmv_write(CR_PID, pid);
}

static unsigned old_pid_if(unsigned pid, int c) {
  unsigned old = 99;
  if (c) old = __builtin_crmv_write(CR_PID, pid);
  return old;
}

static void r31_if(unsigned value, int c) {
  if (c) __builtin_crmv_write_r31(value);
}

static void map_if(unsigned entry, unsigned vaddr, int c) {
  if (c) __builtin_tlbw(entry, vaddr);
}

static void unmap_if(unsigned vaddr, int c) {
  if (c) __builtin_tlbi(vaddr);
}

static void clear_if(int c) {
  if (c) __builtin_tlbc();
}

static int privileged(void) {
  unsigned saved_pid = __builtin_crmv_write(CR_PID, 4);
  pid_if(7, off);
  if (__builtin_crmv_read(CR_PID) != 4) return 30;
  pid_if(7, on);
  if (__builtin_crmv_read(CR_PID) != 7) return 31;
  if (old_pid_if(8, off) != 99 || __builtin_crmv_read(CR_PID) != 7) return 32;
  if (old_pid_if(8, on) != 7 || __builtin_crmv_read(CR_PID) != 8) return 33;

  __builtin_crmv_write_r31(0x1000);
  r31_if(0x2000, off);
  if (__builtin_crmv_read_r31() != 0x1000) return 34;
  r31_if(0x2000, on);
  if (__builtin_crmv_read_r31() != 0x2000) return 35;

  __builtin_tlbc();
  map_if(ENTRY, PAGE, off);
  if (__builtin_tlbr(PAGE) != 0) return 36;
  map_if(ENTRY, PAGE, on);
  if (__builtin_tlbr(PAGE) != ENTRY) return 37;
  unmap_if(PAGE, off);
  if (__builtin_tlbr(PAGE) != ENTRY) return 38;
  unmap_if(PAGE, on);
  if (__builtin_tlbr(PAGE) != 0) return 39;
  __builtin_tlbw(ENTRY, PAGE);
  clear_if(off);
  if (__builtin_tlbr(PAGE) != ENTRY) return 40;
  clear_if(on);
  if (__builtin_tlbr(PAGE) != 0) return 41;

  __builtin_crmv_write(CR_PID, saved_pid);
  return 0;
}

#else

static int privileged(void) {
  return 0;
}

#endif

int main(void) {
  int failed = atomics();
  if (failed) return failed;
  return privileged();
}
