/*
Functions and objects whose names are registers to the assembler. A call, a
direct tail call and every way to reach an object must go to its label and not
to what the register holds. r32 and r4294967296 are no registers, but look like
one until their number is read.
Returns the number of checks that produced the expected value.
*/

int ra(int x) { return x + 1; }
int sp(int x) { return x + 2; }
int bp(int x) { return x + 3; }
int r1(int x) { return x + 4; }
int r31(int x) { return x + 5; }
int r32(int x) { return x + 6; }
int r4294967296(int x) { return x + 7; }

int tail_ra(int x) { return ra(x * 2); }
int tail_sp(int x) { return sp(x * 2); }
int tail_bp(int x) { return bp(x * 2); }
int tail_r1(int x) { return r1(x * 2); }
int tail_r31(int x) { return r31(x * 2); }
int tail_r32(int x) { return r32(x * 2); }
int tail_long(int x) { return r4294967296(x * 2); }

int r2 = 3;
static int r3;
int r4[4];
char r5 = 9;
short r6[2] = {-7, 8};
int r33 = 11;

int main(void) {
  int passed = 0;
  passed += ra(40) == 41;
  passed += sp(40) == 42;
  passed += bp(40) == 43;
  passed += r1(40) == 44;
  passed += r31(40) == 45;
  passed += r32(40) == 46;
  passed += r4294967296(40) == 47;
  passed += tail_ra(10) == 21;
  passed += tail_sp(10) == 22;
  passed += tail_bp(10) == 23;
  passed += tail_r1(10) == 24;
  passed += tail_r31(10) == 25;
  passed += tail_r32(10) == 26;
  passed += tail_long(10) == 27;

  int (*call)(int) = r1;
  passed += call(40) == 44;

  int* where = &r2;
  r3 = r2 + 2;
  *where = 4;
  passed += r2 == 4;
  passed += r3 == 5;
  r4[2] = 7;
  r4[r2 - 1] = 8;
  passed += r4[2] == 7;
  passed += r4[r3 - 2] == 8;
  passed += r5 == 9;
  r5 = r5 + r33;
  passed += r5 == 20;
  passed += r6[0] == -7;
  passed += r6[r2 - 3] == 8;
  return passed;
}
