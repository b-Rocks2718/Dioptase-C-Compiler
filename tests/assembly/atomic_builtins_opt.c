/*
The same builtins with -opt. Every function is a leaf and its operands are in
registers, so each body is the builtin's own instruction and the return: no
frame, no saved register, the result in r1 where the caller expects it. A
result nothing uses goes to scratch register r9, never to r0, and a zero is
read from r0. The loop in acquire tests the lock once at the top and from then
on at the bottom.
*/

#include "atomic_builtins.c"
