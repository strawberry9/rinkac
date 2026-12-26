# memchr, memcmp and what strchr and strrchr search with: 16 bytes at a time.
	.text
# A block of 16 bytes at a multiple of 16 never reaches into another page, so
# the first one is read from before s, and what it has there is left out.
	.globl	memchr
	.type	memchr, @function
memchr:
	testq	%rdx, %rdx
	je	.Lchr_none
	movd	%esi, %xmm0
	punpcklbw %xmm0, %xmm0
	punpcklwd %xmm0, %xmm0
	pshufd	$0, %xmm0, %xmm0	# c in each byte
	leaq	(%rdi,%rdx), %rsi	# the end, or the last address there is
	cmpq	%rdi, %rsi
	jae	.Lchr_first
	movq	$-1, %rsi
.Lchr_first:
	movq	%rdi, %rax
	andq	$-16, %rax
	movl	%edi, %ecx
	andl	$15, %ecx
	movdqa	(%rax), %xmm1
	pcmpeqb	%xmm0, %xmm1
	pmovmskb %xmm1, %edx
	shrl	%cl, %edx
	shll	%cl, %edx
	testl	%edx, %edx
	jne	.Lchr_found
	.p2align 4
.Lchr_next:
	addq	$16, %rax
	cmpq	%rsi, %rax
	jae	.Lchr_none
	movdqa	(%rax), %xmm1
	pcmpeqb	%xmm0, %xmm1
	pmovmskb %xmm1, %edx
	testl	%edx, %edx
	je	.Lchr_next
.Lchr_found:
	bsfl	%edx, %edx
	addq	%rdx, %rax
	cmpq	%rsi, %rax
	jae	.Lchr_none
	ret
.Lchr_none:
	xorl	%eax, %eax
	ret
	.size	memchr, .-memchr

# const char *__first_or_end(const char *s, int c): where c is first in the
# string s, or else where s ends.
	.globl	__first_or_end
	.type	__first_or_end, @function
__first_or_end:
	movd	%esi, %xmm0
	punpcklbw %xmm0, %xmm0
	punpcklwd %xmm0, %xmm0
	pshufd	$0, %xmm0, %xmm0
	pxor	%xmm2, %xmm2
	movq	%rdi, %rax
	andq	$-16, %rax
	movl	%edi, %ecx
	andl	$15, %ecx
	movdqa	(%rax), %xmm1
	movdqa	%xmm1, %xmm3
	pcmpeqb	%xmm0, %xmm1
	pcmpeqb	%xmm2, %xmm3
	por	%xmm3, %xmm1
	pmovmskb %xmm1, %edx
	shrl	%cl, %edx
	shll	%cl, %edx
	testl	%edx, %edx
	jne	.Lfirst_found
	.p2align 4
.Lfirst_next:
	addq	$16, %rax
	movdqa	(%rax), %xmm1
	movdqa	%xmm1, %xmm3
	pcmpeqb	%xmm0, %xmm1
	pcmpeqb	%xmm2, %xmm3
	por	%xmm3, %xmm1
	pmovmskb %xmm1, %edx
	testl	%edx, %edx
	je	.Lfirst_next
.Lfirst_found:
	bsfl	%edx, %edx
	addq	%rdx, %rax
	ret
	.size	__first_or_end, .-__first_or_end

# Blocks of 16 from the front; the last one ends with the bytes, and looks
# again at some that were the same.  Fewer than 16 go one by one.
	.globl	memcmp
	.type	memcmp, @function
memcmp:
	xorl	%ecx, %ecx
	cmpq	$16, %rdx
	jb	.Lcmp_few
	leaq	-16(%rdx), %r8
	.p2align 4
.Lcmp_next:
	movdqu	(%rdi,%rcx), %xmm0
	movdqu	(%rsi,%rcx), %xmm1
	pcmpeqb	%xmm1, %xmm0
	pmovmskb %xmm0, %eax
	cmpl	$0xffff, %eax
	jne	.Lcmp_differ
	cmpq	%r8, %rcx
	jae	.Lcmp_same
	addq	$16, %rcx
	cmpq	%r8, %rcx
	jbe	.Lcmp_next
	movq	%r8, %rcx
	jmp	.Lcmp_next
.Lcmp_differ:
	notl	%eax
	bsfl	%eax, %eax
	addq	%rcx, %rax
	movzbl	(%rsi,%rax), %ecx
	movzbl	(%rdi,%rax), %eax
	subl	%ecx, %eax
	ret
.Lcmp_few:
	cmpq	%rdx, %rcx
	je	.Lcmp_same
	movzbl	(%rdi,%rcx), %eax
	movzbl	(%rsi,%rcx), %r8d
	addq	$1, %rcx
	subl	%r8d, %eax
	je	.Lcmp_few
	ret
.Lcmp_same:
	xorl	%eax, %eax
	ret
	.size	memcmp, .-memcmp
	.section .note.GNU-stack,"",@progbits
