# long __clone(long flags, void *stack, int *tid, void *thread)
#
# The new thread calls __thread_begins(thread) on its own stack.
	.text
	.globl	__clone
	.type	__clone, @function
__clone:
	movq	%rdx, %r8
	movq	%rcx, %r9
	movl	$56, %eax
	movq	%r8, %rdx		# where its number goes, and 0 at its end
	movq	%r8, %r10
	movq	%r9, %r8		# its %fs
	syscall
	testq	%rax, %rax
	jnz	1f
	xorl	%ebp, %ebp
	movq	%r9, %rdi
	call	__thread_begins
	hlt
1:	ret
	.size	__clone, .-__clone

# void __unmap_and_exit(void *stack, unsigned long size)
#
# The end of a thread that nobody waits for: it has no stack after munmap.
	.globl	__unmap_and_exit
	.type	__unmap_and_exit, @function
__unmap_and_exit:
	movl	$11, %eax
	syscall
	xorl	%edi, %edi
	movl	$60, %eax
	syscall
	hlt
	.size	__unmap_and_exit, .-__unmap_and_exit
	.section .note.GNU-stack,"",@progbits
