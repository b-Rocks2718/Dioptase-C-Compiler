/*
The same builtins with -opt. Every function is a leaf and its operands are in
registers, so each body is the builtin's own instruction and the return.
interrupts_disable and set_pid read the register before they write it, as the
assembly routines did; interrupts_restore, whose value nobody takes, is the
write alone. swap_mask loads next_mask before it reads the register. Nothing
is left of unused, and of discarded only its two writes and the loops.
*/

#include "kernel_builtins.c"
