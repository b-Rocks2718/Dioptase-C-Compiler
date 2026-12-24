/*
 * All passes and the atomic builtins together (src/TAC.h, "Builtins as
 * barriers"), in the shape the kernel uses them: a spin lock whose acquire
 * and release are inlined around the data the lock protects. Only another
 * thread could tell if a pass moved an access across the lock, so the
 * listing is the test. In update, in source order:
 *
 * - `shared` is read before the lock is taken and read again after, although
 *   nothing in between assigns it;
 * - the owner is stored after the exchange that takes the lock and cleared
 *   before the store that releases it;
 * - the new value of `shared` is stored before the release, although
 *   `shared` is overwritten right after it.
 *
 * count shows what a builtin still allows: its constant operand is folded,
 * and the result nobody reads has no destination.
 */

struct SpinLock {
  int the_lock;
  int owner;
};

static struct SpinLock lock;
static int shared;
static int counter;

static void spin_lock_acquire(struct SpinLock *l, int me) {
  while (__atomic_exchange_n(&l->the_lock, 1) != 0) {
  }
  l->owner = me;
}

static void spin_lock_release(struct SpinLock *l) {
  l->owner = 0;
  __atomic_store_n(&l->the_lock, 0);
}

int update(int amount, int me) {
  int unlocked = shared;
  spin_lock_acquire(&lock, me);
  int locked = shared;
  shared = locked + amount;
  spin_lock_release(&lock);
  shared = 0;
  return unlocked + locked;
}

int count(void) {
  int before = __atomic_fetch_add(&counter, 2 + 3);
  return __atomic_load_n(&counter);
}
