enum Mode { IDLE, BUSY };

int main(void) { /* An atomic builtin has the type of the object its pointer names; the value is converted to that type. */
  int i = 0;
  unsigned u = 0;
  enum Mode mode = IDLE;
  int *p = &i;
  const int limit = 3;
  volatile int device = 0;
  char c = 3;
  long wide = __atomic_exchange_n(&u, c);
  int old = __atomic_fetch_add(&i, wide);
  enum Mode was = __atomic_exchange_n(&mode, BUSY);
  int *q = __atomic_exchange_n(&p, 0);
  __atomic_store_n(&device, old);
  return __atomic_load_n(&limit) + __atomic_load_n(&device) + (was == IDLE) + (q == p);
}
