/*
 * The TAC interpreter has no control registers, no TLB and no other cores.
 * A program compiled for it (-interp) therefore may not call a privileged
 * builtin, even with -kernel. The compiler says so at the call, so that the
 * interpreter never has to stop in the middle of a run.
 */

int main(void) {
  return (int)__builtin_crmv_read(9);
}
