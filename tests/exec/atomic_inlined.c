/*
 * Atomic builtins inside small functions that -opt inlines into loops: a
 * spin lock in the shape the kernel uses, a counter, and wrappers whose
 * result the caller uses in one place and throws away in another. After
 * inlining, the builtins stand between the caller's own reads and writes of
 * the data the lock protects, which must keep their order.
 * Expected: main returns 0.
 */
#ifdef __GNUC__
/* Host build: GCC's builtins of these names take a memory order last. */
#define __atomic_exchange_n(p, v) __atomic_exchange_n((p), (v), __ATOMIC_SEQ_CST)
#define __atomic_fetch_add(p, v) __atomic_fetch_add((p), (v), __ATOMIC_SEQ_CST)
#define __atomic_load_n(p) __atomic_load_n((p), __ATOMIC_SEQ_CST)
#define __atomic_store_n(p, v) __atomic_store_n((p), (v), __ATOMIC_SEQ_CST)
#endif

struct SpinLock {
  int the_lock;
  int acquisitions;
};

static struct SpinLock lock;
static int protected_total;
static int next_ticket;

static void spin_lock_acquire(struct SpinLock* l) {
  while (__atomic_exchange_n(&l->the_lock, 1) != 0) {
  }
  l->acquisitions += 1;
}

static void spin_lock_release(struct SpinLock* l) { __atomic_store_n(&l->the_lock, 0); }

static int spin_lock_try(struct SpinLock* l) { return __atomic_exchange_n(&l->the_lock, 1) == 0; }

static int take_ticket(void) { return __atomic_fetch_add(&next_ticket, 1); }

static int peek(int* word) { return __atomic_load_n(word); }

static int swap(int* word, int value) { return __atomic_exchange_n(word, value); }

int main(void) {
  int seen = 0;
  for (int i = 1; i <= 5; i++) {
    spin_lock_acquire(&lock);
    /* Held: a second attempt fails and changes nothing. */
    if (spin_lock_try(&lock)) return 1;
    protected_total += i;
    seen += protected_total;
    spin_lock_release(&lock);
    if (peek(&lock.the_lock) != 0) return 2;
  }
  if (protected_total != 1 + 2 + 3 + 4 + 5 || seen != 1 + 3 + 6 + 10 + 15) return 3;
  if (lock.acquisitions != 5) return 4;

  /* Free: the attempt succeeds and takes the lock. */
  if (!spin_lock_try(&lock) || lock.the_lock != 1) return 5;
  spin_lock_release(&lock);

  int tickets = 0;
  for (int i = 0; i < 4; i++) tickets = tickets * 10 + take_ticket();
  take_ticket();
  if (tickets != 123 || peek(&next_ticket) != 5) return 6;

  int word = 7;
  swap(&word, 8);
  if (swap(&word, 9) != 8 || word != 9) return 7;
  return 0;
}
