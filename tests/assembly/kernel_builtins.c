/*
The instructions the privileged builtins become (src/builtins.h), here with
-kernel and without -opt: a value is read from its stack slot into scratch
register r9, the entry of a tlbw into r10, and a result is stored from r9. A
zero is r0. The functions have the names and the bodies of the Dioptase-OS
helpers these builtins replace (kernel/machine.h, kernel/interrupts.h).
kernel_builtins_opt.c compiles the same functions with -opt.

swap_mask writes a value that lives in memory. The value is complete before
the register is read, as an argument is before a call, so the load of
next_mask stands in front of the first crmv.

In unused, the first read is a statement and so never an instruction; the
second is assigned to a variable nobody reads, which only -opt removes.
discarded has builtins in the other places where C throws a value away: a
clause of a `for`, the right side of a comma there, and under a cast to void.
Each write is the write alone and no read is left.
*/

/* docs/ISA.md, "Control Registers". */
enum ControlRegister { CR_PID = 1, CR_IMR = 3, CR_CID = 9 };

unsigned get_core_id(void) {
  return __builtin_crmv_read(CR_CID);
}

unsigned interrupts_disable(void) {
  return __builtin_crmv_write(CR_IMR, 0);
}

void interrupts_restore(unsigned was) {
  __builtin_crmv_write(CR_IMR, was);
}

unsigned set_pid(unsigned pid) {
  return __builtin_crmv_write(CR_PID, pid);
}

/* The mask to take next; an interrupt handler may change it. */
static unsigned next_mask;

unsigned swap_mask(void) {
  return __builtin_crmv_write(CR_IMR, next_mask);
}

unsigned get_user_sp(void) {
  return __builtin_crmv_read_r31();
}

void set_user_sp(unsigned value) {
  __builtin_crmv_write_r31(value);
}

unsigned tlb_read(unsigned vaddr) {
  return __builtin_tlbr(vaddr);
}

void tlb_write(unsigned vaddr, unsigned entry) {
  __builtin_tlbw(entry, vaddr);
}

void tlb_invalidate(unsigned vaddr) {
  __builtin_tlbi(vaddr);
}

void tlb_flush(void) {
  __builtin_tlbc();
}

void wakeup_core_2(void) {
  __builtin_ipi(2);
}

void mode_sleep(void) {
  __builtin_mode_sleep();
}

void shutdown(void) {
  __builtin_mode_halt();
}

void unused(unsigned vaddr) {
  __builtin_tlbr(vaddr);
  unsigned core = __builtin_crmv_read(CR_CID);
}

void discarded(unsigned n) {
  unsigned i;
  for (i = 0; i < n; (i++, __builtin_crmv_write(CR_PID, 5))) {
  }
  for (__builtin_crmv_read(CR_CID); i > 0; (i--, __builtin_tlbr(n))) {
  }
  (void)__builtin_crmv_write(CR_IMR, n);
}
