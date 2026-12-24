/*
A builtin under a condition keeps its branch with -opt. The conditional-move
pass turns `if (c) x = y;` into a move that always executes; a builtin writes
memory, a control register or the TLB, or reads what may only be read under
the condition, so every function below still branches over its builtin.
tests/exec/builtin_conditional.c runs the same shapes.
*/

void add_if(int* p, int c) {
  if (c) __atomic_fetch_add(p, 1);
}

int swap_if(int* p, int v, int c) {
  if (c) v = __atomic_exchange_n(p, v);
  return v;
}

int load_if(int* p, int c) {
  int seen = 0;
  if (c) seen = __atomic_load_n(p);
  return seen;
}

void store_if(int* p, int c) {
  if (c) __atomic_store_n(p, 0);
}

void mask_if(int c) {
  if (c) __builtin_crmv_write(3, 0);
}

unsigned pid_if(int c) {
  unsigned pid = 0;
  if (c) pid = __builtin_crmv_read(1);
  return pid;
}

void unmap_if(unsigned vaddr, int c) {
  if (c) __builtin_tlbi(vaddr);
}

void sleep_if(int c) {
  if (c) __builtin_mode_sleep();
}
