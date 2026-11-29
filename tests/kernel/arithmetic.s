# Runtime support for kernel-mode execution tests. Multiply, divide, and
# modulo are ISA instructions, so only strcmp is needed here.

	.global strcmp
strcmp:
	# Compare two NUL-terminated byte strings.
	# r1 = s1, r2 = s2, return difference in r1.
strcmp_loop:
	lba r3 [r1]
	lba r4 [r2]
	cmp r3 r4
	bz  strcmp_check_end
	sub r1 r3 r4
	ret
strcmp_check_end:
	cmp r3 r0
	bz  strcmp_equal
	add r1 r1 1
	add r2 r2 1
	jmp strcmp_loop
strcmp_equal:
	mov r1 r0
	ret
