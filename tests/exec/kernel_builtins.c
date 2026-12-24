/*
 * The privileged builtins at work. They need kernel mode, which only the
 * full emulator's harness provides: tests/emu_exec_full_tests.c compiles
 * every fixture with -kernel and defines EMU_EXEC_FULL, and its test kernel
 * (tests/kernel/init.s) runs main on one core with every interrupt masked.
 * The other three runs of this file (host, TAC interpreter, user-mode
 * emulator) have no control registers and no TLB, so there main returns 0
 * right away.
 *
 * Not run here: `mode sleep` needs an interrupt to wake up from, `mode halt`
 * ends the run, and an `ipi` that arrives needs an interrupt handler.
 * tests/assembly/kernel_builtins pins those instructions.
 *
 * Every check returns its own number. Expected: main returns 0.
 */
#ifdef EMU_EXEC_FULL

/* docs/ISA.md, "Control Registers". */
enum ControlRegister { CR_PID = 1, CR_ISR = 2, CR_EPC = 4, CR_KSP = 8, CR_CID = 9 };

/* docs/ISA.md, "Interrupt bits in IMR/ISR". */
#define ISR_IPI 0x20

/*
 * Two pages above the 128 MiB that kernel mode addresses without the TLB.
 * A TLB entry is a page number from bit 12 up and the flags R, W and X in
 * bits 0 to 2 (docs/ISA.md, "TLB Structure").
 */
#define PAGE_A 0x80000000
#define PAGE_B 0x80001000

static unsigned twice(unsigned value) {
  return value + value;
}

/* A value that lives in memory, for a write that also gives the old value. */
static unsigned pid_in_memory = 0x33;

static int control_registers(void) {
  if (__builtin_crmv_read(CR_CID) != 0) return 1;

  /* A write returns what the register held. */
  unsigned old_pid = __builtin_crmv_read(CR_PID);
  if (__builtin_crmv_write(CR_PID, 7) != old_pid) return 2;
  if (__builtin_crmv_read(CR_PID) != 7) return 3;
  if (__builtin_crmv_write(CR_PID, 7 + 2) != 7) return 4;

  /* As a statement it only writes; the value may be any expression. */
  __builtin_crmv_write(CR_PID, twice(21));
  if (__builtin_crmv_read(CR_PID) != 42) return 5;
  __builtin_crmv_write(CR_PID, 0);
  if (__builtin_crmv_read(CR_PID) != 0) return 6;

  /* The register is any integer constant expression. cr4 is EPC, which is
   * plain storage outside a trap. */
  __builtin_crmv_write(2 + 2, 0x12345678);
  if (__builtin_crmv_read(CR_EPC) != 0x12345678) return 7;

  /* The value can be an object in memory where the old value is taken too. */
  __builtin_crmv_write(CR_PID, 0x22);
  if (__builtin_crmv_write(CR_PID, pid_in_memory) != 0x22) return 8;
  if (__builtin_crmv_read(CR_PID) != 0x33) return 9;

  __builtin_crmv_write(CR_PID, old_pid);
  return 0;
}

/*
 * crmv reaches r31 itself. The kernel's own r31 is cr8, so writing the
 * register moves no stack: calls still work and cr8 is what it was.
 */
static int register_31(void) {
  unsigned kernel_sp = __builtin_crmv_read(CR_KSP);
  __builtin_crmv_write_r31(0x12345678);
  if (twice(4) != 8) return 10;
  if (__builtin_crmv_read(CR_KSP) != kernel_sp) return 11;
  if (__builtin_crmv_read_r31() != 0x12345678) return 12;
  __builtin_crmv_write_r31(twice(0x1000));
  if (__builtin_crmv_read_r31() != 0x2000) return 13;
  return 0;
}

static int tlb(void) {
  __builtin_tlbc();
  if (__builtin_tlbr(PAGE_A) != 0) return 20;

  /* The entry comes first, as in `tlbw rA, rB`. Any address in the page
   * finds it. */
  __builtin_tlbw(0x5007, PAGE_A);
  __builtin_tlbw(twice(0x3001) + 1, PAGE_B);
  if (__builtin_tlbr(PAGE_A) != 0x5007) return 21;
  if (__builtin_tlbr(PAGE_B + 0xFFC) != 0x6003) return 22;

  /* An entry belongs to the PID that was in cr1 when it was written: the
   * shape of the kernel's tlb_invalidate_other. */
  unsigned pid = __builtin_crmv_write(CR_PID, 3);
  unsigned seen_by_other = __builtin_tlbr(PAGE_A);
  __builtin_tlbi(PAGE_A);
  __builtin_crmv_write(CR_PID, pid);
  if (seen_by_other != 0) return 23;
  if (__builtin_tlbr(PAGE_A) != 0x5007) return 24;

  __builtin_tlbi(PAGE_A);
  if (__builtin_tlbr(PAGE_A) != 0) return 25;
  if (__builtin_tlbr(PAGE_B) != 0x6003) return 26;

  __builtin_tlbc();
  if (__builtin_tlbr(PAGE_B) != 0) return 27;
  return 0;
}

/*
 * An interrupt to a core this run does not have does nothing. One to this
 * core is pending in ISR from then on, because every interrupt is masked.
 * The two reads of ISR around it are two instructions with two values.
 */
static int interrupts(void) {
  __builtin_ipi(3);
  unsigned before = __builtin_crmv_read(CR_ISR);
  __builtin_ipi(0);
  unsigned after = __builtin_crmv_read(CR_ISR);
  if ((before & ISR_IPI) != 0) return 30;
  if ((after & ISR_IPI) == 0) return 31;
  return 0;
}

/*
 * The kernel's helpers written as functions over the builtins. -opt inlines
 * them, and each builtin must then sit in the caller once per call, with
 * the caller's argument and result.
 */
static unsigned swap_pid(unsigned pid) {
  return __builtin_crmv_write(CR_PID, pid);
}

static unsigned current_pid(void) {
  return __builtin_crmv_read(CR_PID);
}

static void map_page(unsigned vaddr, unsigned entry) {
  __builtin_tlbw(entry, vaddr);
}

/*
 * Inlined builtins in loops. Round i makes i the PID and then maps page i,
 * so every entry is tagged with its own PID: afterwards PID i finds page i
 * and none of the others. A write of cr1 that moved past a tlbw, or that
 * ran once instead of every round, would show here.
 */
static int tagged_pages(void) {
  unsigned old_pid = swap_pid(0);
  unsigned sum = 0;
  for (unsigned i = 1; i <= 4; i++) {
    sum += swap_pid(i); /* the PIDs before: 0, 1, 2, 3 */
    map_page(PAGE_A + (i << 12), (i << 12) | 7);
  }
  if (sum != 0 + 1 + 2 + 3) return 40;
  if (current_pid() != 4) return 41;

  for (unsigned pid = 1; pid <= 4; pid++) {
    swap_pid(pid);
    for (unsigned page = 1; page <= 4; page++) {
      unsigned entry = __builtin_tlbr(PAGE_A + (page << 12));
      if (page == pid && entry != ((page << 12) | 7)) return 42;
      if (page != pid && entry != 0) return 43;
    }
  }

  __builtin_tlbc();
  swap_pid(old_pid);
  return 0;
}

/*
 * Builtins among more live values than the machine has registers. in[0..9]
 * are 1..10, so a0..a9 are 1..10, b0..b9 are 101..110 and c0..c9 are
 * 201..210, and all thirty are live across the builtins. The far_ variables
 * are read first and used once, which makes them the ones register
 * allocation leaves in memory under -opt: they reach their instruction
 * through a scratch register, and the first tlbw takes two of them at once.
 * near_page is used often and keeps a register. The caller has made 5 the
 * PID; the comments give the state after each line.
 */
static unsigned crowded(unsigned* in, unsigned* results) {
  unsigned far_pid_a = in[10];   /* 11 */
  unsigned far_pid_b = in[11];   /* 12 */
  unsigned far_entry_a = in[12]; /* 0x9003 */
  unsigned far_entry_b = in[13]; /* 0x7005 */
  unsigned far_page = in[14];    /* PAGE_B */
  unsigned far_sp = in[15];      /* 0x4000 */
  unsigned near_page = in[16];   /* PAGE_B as well */
  unsigned a0 = in[0], a1 = in[1], a2 = in[2], a3 = in[3], a4 = in[4];
  unsigned a5 = in[5], a6 = in[6], a7 = in[7], a8 = in[8], a9 = in[9];
  unsigned b0 = a0 + 100, b1 = a1 + 100, b2 = a2 + 100, b3 = a3 + 100, b4 = a4 + 100;
  unsigned b5 = a5 + 100, b6 = a6 + 100, b7 = a7 + 100, b8 = a8 + 100, b9 = a9 + 100;
  unsigned c0 = a0 + 200, c1 = a1 + 200, c2 = a2 + 200, c3 = a3 + 200, c4 = a4 + 200;
  unsigned c5 = a5 + 200, c6 = a6 + 200, c7 = a7 + 200, c8 = a8 + 200, c9 = a9 + 200;
  unsigned early = a0 + a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8 + a9;
  early += b0 + b1 + b2 + b3 + b4 + b5 + b6 + b7 + b8 + b9;
  early += c0 + c1 + c2 + c3 + c4 + c5 + c6 + c7 + c8 + c9;

  unsigned r0 = __builtin_crmv_write(CR_PID, far_pid_a); /* PID 5 -> 11 */
  __builtin_tlbw(far_entry_a, far_page);                 /* PID 11 maps PAGE_B */
  unsigned r1 = __builtin_tlbr(near_page);               /* 0x9003 */
  unsigned r2 = __builtin_crmv_write(CR_PID, far_pid_b); /* PID 11 -> 12 */
  unsigned r3 = __builtin_tlbr(near_page);               /* PID 12 maps nothing: 0 */
  __builtin_tlbw(far_entry_b, near_page);                /* PID 12 maps PAGE_B */
  unsigned r4 = __builtin_tlbr(near_page);               /* 0x7005 */
  __builtin_tlbi(near_page);                             /* PID 12 maps nothing */
  unsigned r5 = __builtin_tlbr(near_page);               /* 0 */
  __builtin_crmv_write_r31(far_sp);                      /* r31 = 0x4000 */
  unsigned r6 = __builtin_crmv_read_r31();
  __builtin_crmv_write(CR_PID, r0);                      /* PID 12 -> 5 */

  /* In the opposite order, so that nothing of `early` can be reused. */
  unsigned late = c9 + c8 + c7 + c6 + c5 + c4 + c3 + c2 + c1 + c0;
  late += b9 + b8 + b7 + b6 + b5 + b4 + b3 + b2 + b1 + b0;
  late += a9 + a8 + a7 + a6 + a5 + a4 + a3 + a2 + a1 + a0;
  results[0] = r0;
  results[1] = r1;
  results[2] = r2;
  results[3] = r3;
  results[4] = r4;
  results[5] = r5;
  results[6] = r6;
  return early + late + __builtin_crmv_read(CR_PID);
}

static int register_pressure(void) {
  unsigned in[17];
  unsigned results[7];
  for (unsigned i = 0; i < 10; i++) in[i] = i + 1;
  in[10] = 11;
  in[11] = 12;
  in[12] = 0x9003;
  in[13] = 0x7005;
  in[14] = PAGE_B;
  in[15] = 0x4000;
  in[16] = PAGE_B;

  unsigned old_pid = __builtin_crmv_write(CR_PID, 5);
  if (crowded(in, results) != 2 * (55 + 1055 + 2055) + 5) return 50;
  if (results[0] != 5 || results[1] != 0x9003 || results[2] != 11) return 51;
  if (results[3] != 0 || results[4] != 0x7005 || results[5] != 0) return 52;
  if (results[6] != 0x4000) return 53;
  /* The entry of PID 11 was not the one invalidated. */
  __builtin_crmv_write(CR_PID, 11);
  if (__builtin_tlbr(PAGE_B) != 0x9003) return 54;
  __builtin_tlbc();
  __builtin_crmv_write(CR_PID, old_pid);
  return 0;
}

int main(void) {
  int failed = control_registers();
  if (failed != 0) return failed;
  failed = register_31();
  if (failed != 0) return failed;
  failed = tlb();
  if (failed != 0) return failed;
  failed = tagged_pages();
  if (failed != 0) return failed;
  failed = register_pressure();
  if (failed != 0) return failed;
  return interrupts();
}

#else

int main(void) {
  return 0;
}

#endif
