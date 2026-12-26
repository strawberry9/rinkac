# Program entry: the kernel leaves argc, argv and the environment on the
# stack.  The thread-local objects of the first thread go below them.  The
# register fs has the address of what follows them, as in every thread: 128
# bytes that begin with a pointer to themselves and are for std::posix::threads.
	.text
	.globl	_start
	.type	_start, @function
_start:
	xorl	%ebp, %ebp
	movq	%rsp, %rbx
	subq	$128, %rsp
	movl	$__tls_align, %eax
	negq	%rax
	andq	%rax, %rsp
	movq	%rsp, %r12
	movq	%rsp, %rdi
	movl	$16, %ecx
	xorl	%eax, %eax
	rep stosq
	movq	%r12, (%r12)
	subq	$__tls_size, %rsp
	movq	%rsp, %rdi
	movq	$__tls_image, %rsi
	movq	$__tls_image_size, %rcx
	rep movsb
	movq	%r12, %rcx
	subq	%rdi, %rcx
	rep stosb
	movl	$158, %eax		# arch_prctl(ARCH_SET_FS, %r12)
	movl	$0x1002, %edi
	movq	%r12, %rsi
	syscall
	movq	(%rbx), %rdi
	leaq	8(%rbx), %rsi
	leaq	8(%rsi,%rdi,8), %rdx
	movq	%rdx, __environ(%rip)
	call	__watch_faults
	movq	(%rbx), %rdi
	leaq	8(%rbx), %rsi
	leaq	8(%rsi,%rdi,8), %rdx
	call	main
	movl	%eax, %edi
	call	exit
	hlt
	.size	_start, .-_start
	.section .note.GNU-stack,"",@progbits
