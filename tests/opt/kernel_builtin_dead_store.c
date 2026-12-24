/*
 * Dead-store elimination and the privileged builtins (src/TAC.h, "Builtins
 * as barriers"). One that changes machine state is never removed, and a
 * store before it stays even when the variable is overwritten right after:
 * in sleep the interrupt handler that wakes the core reads `pending`, and in
 * map another core may look at `mapped` as soon as the entry is in the TLB.
 *
 * A builtin that only reads is removed when nothing uses what it read, and
 * then it holds no store back either. reads keeps its stores to `seen`,
 * which stand between reads that are used. unused_reads is left with the
 * last store and with the write of EPC, whose own read is gone as well.
 */

/* docs/ISA.md, "Control Registers". */
enum ControlRegister { CR_EPC = 4, CR_CID = 9 };

static int pending;
static int mapped;
static unsigned seen;

void sleep(void) {
  pending = 1;
  __builtin_mode_sleep();
  pending = 0;
}

void map(unsigned entry, unsigned vaddr) {
  mapped = 1;
  __builtin_tlbw(entry, vaddr);
  mapped = 2;
  __builtin_tlbi(vaddr);
  mapped = 3;
  __builtin_tlbc();
  mapped = 4;
  __builtin_ipi(1);
  mapped = 5;
  __builtin_crmv_write_r31(vaddr);
  mapped = 6;
}

unsigned reads(unsigned vaddr) {
  seen = 1;
  unsigned core = __builtin_crmv_read(CR_CID);
  seen = 2;
  unsigned user_sp = __builtin_crmv_read_r31();
  seen = 3;
  unsigned entry = __builtin_tlbr(vaddr);
  seen = 4;
  return core + user_sp + entry;
}

void unused_reads(unsigned vaddr) {
  seen = 1;
  unsigned core = __builtin_crmv_read(CR_CID);
  seen = 2;
  unsigned user_sp = __builtin_crmv_read_r31();
  seen = 3;
  unsigned entry = __builtin_tlbr(vaddr);
  seen = 4;
  unsigned epc = __builtin_crmv_write(CR_EPC, 0);
}
