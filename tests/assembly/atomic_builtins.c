/*
The instructions the atomic builtins become (src/builtins.h), here without
-opt: every operand is read from its stack slot into scratch register r9 or
r10, and a result is stored from r9. The offset of a member is the
displacement of the instruction, `[r9, 4]`. A load is lwa and a store is swa,
the word forms. atomic_builtins_opt.c compiles the same functions with -opt.
*/

struct Lock {
  int the_lock;
  int count;
  void *owner;
};

int exchange(struct Lock *lock, int value) {
  return __atomic_exchange_n(&lock->count, value);
}

void *set_owner(struct Lock *lock, void *me) {
  return __atomic_exchange_n(&lock->owner, me);
}

int add(struct Lock *lock, int amount) {
  return __atomic_fetch_add(&lock->count, amount);
}

int load(struct Lock *lock) {
  return __atomic_load_n(&lock->count);
}

void store(struct Lock *lock, int value) {
  __atomic_store_n(&lock->count, value);
}

void unused(struct Lock *lock) {
  __atomic_exchange_n(&lock->the_lock, 0);
  __atomic_fetch_add(&lock->count, 1);
}

void acquire(struct Lock *lock) {
  while (__atomic_exchange_n(&lock->the_lock, 1) != 0) {
  }
}
