
	.text
# String and heap routines for user programs built against this CRT.
# Multiply, divide, and modulo are ISA instructions (docs/ISA.md), so the
# software arithmetic helpers that used to live here are gone.

# ---- Constants for CRT memory helpers ----
# HEAP_ALIGN_BYTES: Heap allocations are rounded up to 4 bytes for word alignment.
# HEAP_ALIGN_MASK: Mask for alignment (HEAP_ALIGN_BYTES - 1).
# HEAP_ALIGN_NEG_MASK: Bitwise mask for clearing low alignment bits.
# HEAP_SIZE_BYTES: Size of the CRT bump-allocator heap in bytes.
# BYTE_STRIDE: Per-byte increment used for byte-wise loops.
# DEC_ONE: Decrement constant for loop counters.
# BYTE_MASK: Mask to zero-extend byte loads for memcmp.
	.define HEAP_ALIGN_BYTES 4
	.define HEAP_ALIGN_MASK 3
	.define HEAP_ALIGN_NEG_MASK -4
	.define HEAP_SIZE_BYTES 65536
	.define BYTE_STRIDE 1
	.define DEC_ONE -1
	.define BYTE_MASK 0xFF

	.global strcmp
strcmp:
	# Purpose: Compare two NUL-terminated byte strings lexicographically.
	# Inputs: r1 = s1 (pointer to first string), r2 = s2 (pointer to second string).
	# Outputs: r1 < 0 if s1 < s2, r1 == 0 if s1 == s2, r1 > 0 if s1 > s2.
strcmp_loop:
	# Load current bytes (zero-extended) from each string.
	lba r3 [r1]
	lba r4 [r2]
	# If bytes differ, return their signed difference.
	cmp r3 r4
	bz  strcmp_check_end
	sub r1 r3 r4
	ret
strcmp_check_end:
	# If both bytes are NUL, strings match.
	cmp r3 r0
	bz  strcmp_equal
	# Advance to next byte and continue.
	add r1 r1 1
	add r2 r2 1
	jmp strcmp_loop
strcmp_equal:
	mov r1 r0
	ret

	.global malloc
malloc:
	# Purpose: Simple bump allocator for the CRT heap.
	# Inputs: r1 = size in bytes (low 32 bits used).
	# Outputs: r1 = pointer to allocated block, or 0 on failure/size==0.
	cmp r1 r0
	bz  malloc_return_zero

	# Align size: size = (size + HEAP_ALIGN_MASK) & HEAP_ALIGN_NEG_MASK
	mov r2 r1
	add r2 r2 HEAP_ALIGN_MASK
	movi r3 HEAP_ALIGN_NEG_MASK
	and r2 r2 r3

	# Load __heap_ptr into r3.
	movi r4 __heap_ptr
	br r5 r0
	add r4 r4 r5
	lwa r3 [r4, 0]

	# Initialize heap pointer on first use.
	cmp r3 r0
	bnz malloc_have_ptr
	movi r6 __heap_base
	br r5 r0
	add r6 r6 r5
	mov r3 r6
	swa r3 [r4, 0]
malloc_have_ptr:
	# Compute new_ptr = heap_ptr + aligned_size.
	add r6 r3 r2

	# Load heap end address.
	movi r7 __heap_end
	br r5 r0
	add r7 r7 r5

	# Fail if new_ptr > __heap_end (unsigned compare).
	cmp r6 r7
	ba  malloc_fail

	# Commit allocation and return old heap pointer.
	swa r6 [r4, 0]
	mov r1 r3
	ret
malloc_fail:
	mov r1 r0
	ret
malloc_return_zero:
	mov r1 r0
	ret

	.global calloc
calloc:
	# Allocate and zero-initialize nmemb * size bytes.
	# Inputs: r1 = nmemb, r2 = size (low 32 bits used).
	# Outputs: r1 = pointer to zeroed block, or 0 on failure/zero size.
	push ra
	cmp r1 r0
	bz  calloc_return_zero
	cmp r2 r0
	bz  calloc_return_zero

	# total = nmemb * size (low 32 bits)
	mul r1 r1 r2
	cmp r1 r0
	bz  calloc_return_zero

	# Preserve total across malloc using a caller-saved register to avoid stack.
	mov r8 r1
	call malloc
	mov r2 r8
	cmp r1 r0
	bz  calloc_return

	# Zero-fill the allocation.
	mov r3 r1
	mov r4 r2
calloc_zero_loop:
	cmp r4 r0
	bz  calloc_done
	sba r0 [r3, 0]
	add r3 r3 BYTE_STRIDE
	add r4 r4 DEC_ONE
	jmp calloc_zero_loop
calloc_done:
	jmp calloc_return
calloc_return_zero:
	mov r1 r0
calloc_return:
	pop ra
	ret

	.global memcmp
memcmp:
	# Purpose: Compare two byte arrays lexicographically.
	# Inputs: r1 = s1 pointer, r2 = s2 pointer, r3 = length in bytes.
	# Outputs: r1 = 0 if equal, <0 if s1<s2, >0 if s1>s2.
	cmp r3 r0
	bz  memcmp_equal
	movi r6 BYTE_MASK
memcmp_loop:
	lba r4 [r1, 0]
	lba r5 [r2, 0]
	and r4 r4 r6
	and r5 r5 r6
	cmp r4 r5
	bz  memcmp_next
	sub r1 r4 r5
	ret
memcmp_next:
	add r1 r1 BYTE_STRIDE
	add r2 r2 BYTE_STRIDE
	add r3 r3 DEC_ONE
	bnz memcmp_loop
memcmp_equal:
	mov r1 r0
	ret

	.data
	.align HEAP_ALIGN_BYTES
# Heap storage for malloc/calloc bump allocator.
# Address range: __heap_base .. __heap_end (exclusive).
# Side effects: malloc/calloc update __heap_ptr; no reuse or free support.
# Timing/ordering: Allocations must be serialized; no concurrent mutation.
__heap_ptr:
	.fill 0
__heap_base:
	.space HEAP_SIZE_BYTES
__heap_end:
