/*
 * The old value of `ticks++` and the value of `(a, ticks)` are held in
 * temporaries, and a temporary is no volatile object. Using such a value must
 * not be compiled as one more volatile read: each function reads `ticks` once,
 * the two that count write it once, and none needs a stack slot for the value.
 */

volatile int ticks;

void count(void) {
  ticks++;
}

int count_and_tell(void) {
  return ticks++;
}

int after(int a) {
  return (a, ticks);
}
