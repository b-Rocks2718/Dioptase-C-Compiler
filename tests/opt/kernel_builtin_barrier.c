/*
 * All passes and the privileged builtins together (src/TAC.h, "Builtins as
 * barriers"), in the shapes the kernel uses them. Only an interrupt or
 * another core could tell if a pass moved an access across one of them, so
 * the listing is the test.
 *
 * guarded turns the interrupts off around an update. In source order:
 * - `shared` is read before the interrupts go off and read again after,
 *   although nothing in between assigns it;
 * - going off is a read and a write of IMR, because the old value is used;
 * - the new value of `shared` is stored before the interrupts come back on,
 *   although `shared` is overwritten right after;
 * - coming back on is the write alone.
 *
 * sampled returns what `shared` held before the interrupts went off: its
 * read stays in front of the write of IMR and is not repeated after it.
 *
 * same_core reads the core ID twice. The thread may have moved to another
 * core between the reads, so they stay two instructions.
 *
 * probe shows the one thing a pass may remove: a read whose result nothing
 * uses. Of its five builtins the write of PID and the last TLB read are
 * left.
 */

/* docs/ISA.md, "Control Registers". */
enum ControlRegister { CR_PID = 1, CR_IMR = 3, CR_CID = 9 };

static int shared;

int guarded(int amount) {
  int unguarded = shared;
  unsigned was = __builtin_crmv_write(CR_IMR, 0);
  int guarded = shared;
  shared = guarded + amount;
  __builtin_crmv_write(CR_IMR, was);
  shared = 0;
  return unguarded + guarded;
}

int sampled(void) {
  int before = shared;
  __builtin_crmv_write(CR_IMR, 0);
  return before;
}

int same_core(void) {
  unsigned first = __builtin_crmv_read(CR_CID);
  unsigned second = __builtin_crmv_read(CR_CID);
  return first == second;
}

unsigned probe(unsigned vaddr) {
  unsigned core = __builtin_crmv_read(CR_CID);
  unsigned user_sp = __builtin_crmv_read_r31();
  unsigned entry = __builtin_tlbr(vaddr);
  unsigned old_pid = __builtin_crmv_write(CR_PID, 5);
  return __builtin_tlbr(vaddr + 4096);
}
