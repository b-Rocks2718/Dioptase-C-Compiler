/*
How a user program calls a function by name: `adpc ra 4` puts the address
behind the next instruction in ra, and that instruction jumps to the function.
Two calls in a row show that each one is such a pair.
*/

void callee(void);

void caller(void) {
  callee();
  callee();
}
