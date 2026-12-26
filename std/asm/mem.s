# memcpy, memmove, memset and strlen: the functions worth writing by hand.
	.text
# memcpy is memmove.  Up to 128 bytes are all read before one is written,
# which is right however the two overlap.  More go 64 at a time to aligned
# places: from the front, or from the end if the target begins inside the
# source.
	.globl	memcpy
	.type	memcpy, @function
	.globl	memmove
	.type	memmove, @function
memcpy:
memmove:
	movq	%rdi, %rax
	cmpq	$16, %rdx
	jb	.Lunder16
	cmpq	$32, %rdx
	ja	.Lover32
	movups	(%rsi), %xmm0
	movups	-16(%rsi,%rdx), %xmm1
	movups	%xmm0, (%rdi)
	movups	%xmm1, -16(%rdi,%rdx)
	ret
.Lover32:
	cmpq	$128, %rdx
	ja	.Lover128
	movups	(%rsi), %xmm0
	movups	16(%rsi), %xmm1
	movups	-16(%rsi,%rdx), %xmm2
	movups	-32(%rsi,%rdx), %xmm3
	cmpq	$64, %rdx
	jbe	.Lto64
	movups	32(%rsi), %xmm4
	movups	48(%rsi), %xmm5
	movups	-48(%rsi,%rdx), %xmm6
	movups	-64(%rsi,%rdx), %xmm7
	movups	%xmm4, 32(%rdi)
	movups	%xmm5, 48(%rdi)
	movups	%xmm6, -48(%rdi,%rdx)
	movups	%xmm7, -64(%rdi,%rdx)
.Lto64:	movups	%xmm0, (%rdi)
	movups	%xmm1, 16(%rdi)
	movups	%xmm2, -16(%rdi,%rdx)
	movups	%xmm3, -32(%rdi,%rdx)
	ret
.Lover128:
	movq	%rdi, %rcx
	subq	%rsi, %rcx
	cmpq	%rdx, %rcx		# target - source < n, without a sign:
	jb	.Lback			# the target begins inside the source
	cmpq	$65536, %rdx
	jb	.Lfront
	negq	%rcx
	cmpq	%rdx, %rcx		# source - target < n: they overlap
	jb	.Lfront
	# rep movsb is the fastest for much that is not in the cache, and
	# many times slower than the loop if target and source are at
	# nearly the same place of their pages, less than 64 bytes off.
	negq	%rcx
	addq	$64, %rcx
	andq	$4095, %rcx
	cmpq	$128, %rcx
	jbe	.Lfront
	movups	(%rsi), %xmm0
	movups	%xmm0, (%rdi)
	movq	%rdi, %rcx
	andq	$15, %rcx
	subq	$16, %rcx		# -(1..16): to an aligned target
	subq	%rcx, %rsi
	subq	%rcx, %rdi
	addq	%rdx, %rcx
	rep movsb
	ret
.Lfront:
	movups	-16(%rsi,%rdx), %xmm4	# the last 64, before they change
	movups	-32(%rsi,%rdx), %xmm5
	movups	-48(%rsi,%rdx), %xmm6
	movups	-64(%rsi,%rdx), %xmm7
	movups	(%rsi), %xmm8		# and the first 16
	leaq	-64(%rdi,%rdx), %r8	# where the last 64 go
	movq	%rdi, %r9
	movq	%rdi, %rcx
	andq	$15, %rcx
	subq	$16, %rcx		# -(1..16): to an aligned target
	subq	%rcx, %rsi
	subq	%rcx, %rdi
.Lf64:	movups	(%rsi), %xmm0
	movups	16(%rsi), %xmm1
	movups	32(%rsi), %xmm2
	movups	48(%rsi), %xmm3
	movaps	%xmm0, (%rdi)
	movaps	%xmm1, 16(%rdi)
	movaps	%xmm2, 32(%rdi)
	movaps	%xmm3, 48(%rdi)
	addq	$64, %rsi
	addq	$64, %rdi
	cmpq	%r8, %rdi
	jb	.Lf64
	movups	%xmm8, (%r9)
	movups	%xmm7, (%r8)
	movups	%xmm6, 16(%r8)
	movups	%xmm5, 32(%r8)
	movups	%xmm4, 48(%r8)
	ret
.Lback:	movups	(%rsi), %xmm4		# the first 64, before they change
	movups	16(%rsi), %xmm5
	movups	32(%rsi), %xmm6
	movups	48(%rsi), %xmm7
	movups	-16(%rsi,%rdx), %xmm8	# and the last 16
	leaq	64(%rdi), %r8		# where the first 64 end
	leaq	-16(%rdi,%rdx), %r9
	leaq	(%rdi,%rdx), %rcx	# the end of the target,
	andq	$15, %rcx		# 0..15 past an aligned place
	subq	%rcx, %rdx
	addq	%rdx, %rsi		# the ends of what the loop moves
	leaq	(%rdi,%rdx), %rcx
.Lb64:	movups	-16(%rsi), %xmm0
	movups	-32(%rsi), %xmm1
	movups	-48(%rsi), %xmm2
	movups	-64(%rsi), %xmm3
	movaps	%xmm0, -16(%rcx)
	movaps	%xmm1, -32(%rcx)
	movaps	%xmm2, -48(%rcx)
	movaps	%xmm3, -64(%rcx)
	subq	$64, %rsi
	subq	$64, %rcx
	cmpq	%r8, %rcx
	ja	.Lb64
	movups	%xmm8, (%r9)
	movups	%xmm4, (%rdi)
	movups	%xmm5, 16(%rdi)
	movups	%xmm6, 32(%rdi)
	movups	%xmm7, 48(%rdi)
	ret
.Lunder16:
	cmpq	$8, %rdx
	jb	.Lunder8
	movq	(%rsi), %rcx
	movq	-8(%rsi,%rdx), %r8
	movq	%rcx, (%rdi)
	movq	%r8, -8(%rdi,%rdx)
	ret
.Lunder8:
	cmpq	$4, %rdx
	jb	.Lunder4
	movl	(%rsi), %ecx
	movl	-4(%rsi,%rdx), %r8d
	movl	%ecx, (%rdi)
	movl	%r8d, -4(%rdi,%rdx)
	ret
.Lunder4:
	testq	%rdx, %rdx
	je	.Ldone
	movzbl	(%rsi), %ecx		# 1 to 3: the first, the last,
	movzbl	-1(%rsi,%rdx), %r8d
	cmpq	$2, %rdx
	jbe	.Ltwo
	movzbl	1(%rsi), %r9d		# and the one between them
	movb	%r9b, 1(%rdi)
.Ltwo:	movb	%cl, (%rdi)
	movb	%r8b, -1(%rdi,%rdx)
.Ldone:	ret
	.size	memcpy, .-memcpy
	.size	memmove, .-memmove

# The first and the last bytes are set at any place, and may be set twice;
# of more than 128, those between are set 64 at a time at aligned places.
	.globl	memset
	.type	memset, @function
memset:
	movzbl	%sil, %eax
	movabsq	$0x0101010101010101, %rcx
	imulq	%rcx, %rax
	cmpq	$16, %rdx
	jb	.Lset_under16
	movq	%rax, %xmm0
	punpcklqdq %xmm0, %xmm0
	movq	%rdi, %rax
	cmpq	$32, %rdx
	ja	.Lset_over32
	movups	%xmm0, (%rdi)
	movups	%xmm0, -16(%rdi,%rdx)
	ret
.Lset_over32:
	movups	%xmm0, (%rdi)
	movups	%xmm0, 16(%rdi)
	movups	%xmm0, -16(%rdi,%rdx)
	movups	%xmm0, -32(%rdi,%rdx)
	cmpq	$64, %rdx
	jbe	.Lset_done
	movups	%xmm0, 32(%rdi)
	movups	%xmm0, 48(%rdi)
	movups	%xmm0, -48(%rdi,%rdx)
	movups	%xmm0, -64(%rdi,%rdx)
	cmpq	$128, %rdx
	jbe	.Lset_done
	leaq	(%rdi,%rdx), %rcx	# the end
	leaq	64(%rdi), %r8
	andq	$-64, %r8		# the aligned 64s between
	cmpq	$4096, %rdx
	jae	.Lset_rep
	andq	$-64, %rcx
	cmpq	%rcx, %r8
	jae	.Lset_done
.Lset64:
	movaps	%xmm0, (%r8)
	movaps	%xmm0, 16(%r8)
	movaps	%xmm0, 32(%r8)
	movaps	%xmm0, 48(%r8)
	addq	$64, %r8
	cmpq	%rcx, %r8
	jb	.Lset64
.Lset_done:
	ret
.Lset_rep:				# much: the processor's own way
	movq	%rdi, %rdx
	movq	%r8, %rdi
	subq	%r8, %rcx
	movq	%xmm0, %rax
	rep stosb
	movq	%rdx, %rax
	ret
.Lset_under16:
	movq	%rdi, %r8
	cmpq	$8, %rdx
	jb	.Lset_under8
	movq	%rax, (%rdi)
	movq	%rax, -8(%rdi,%rdx)
	movq	%r8, %rax
	ret
.Lset_under8:
	cmpq	$4, %rdx
	jb	.Lset_under4
	movl	%eax, (%rdi)
	movl	%eax, -4(%rdi,%rdx)
	movq	%r8, %rax
	ret
.Lset_under4:
	testq	%rdx, %rdx
	je	.Lset_end
	movb	%al, (%rdi)
	movb	%al, -1(%rdi,%rdx)
	cmpq	$2, %rdx
	jbe	.Lset_end
	movb	%al, 1(%rdi)
.Lset_end:
	movq	%r8, %rax
	ret
	.size	memset, .-memset

	.globl	strlen
	.type	strlen, @function
strlen:
	movq	%rdi, %rax
	pxor	%xmm0, %xmm0
	andq	$-16, %rax		# aligned loads never cross a page
	movdqa	(%rax), %xmm1
	pcmpeqb	%xmm0, %xmm1
	pmovmskb %xmm1, %edx
	movl	%edi, %ecx
	andl	$15, %ecx
	shrl	%cl, %edx
	testl	%edx, %edx
	je	.Lnext
	bsfl	%edx, %eax
	ret
.Lnext:	addq	$16, %rax
	testl	$63, %eax
	je	.Llen_64
	movdqa	(%rax), %xmm1
	pcmpeqb	%xmm0, %xmm1
	pmovmskb %xmm1, %edx
	testl	%edx, %edx
	je	.Lnext
.Llen_found:
	bsfl	%edx, %edx
	addq	%rdx, %rax
	subq	%rdi, %rax
	ret
# 64 at a time from here, which is as safe at a multiple of 64: the least of
# each four bytes is 0 where one of them is
	.p2align 4
.Llen_64:
	movdqa	(%rax), %xmm1
	pminub	16(%rax), %xmm1
	movdqa	32(%rax), %xmm2
	pminub	48(%rax), %xmm2
	pminub	%xmm2, %xmm1
	pcmpeqb	%xmm0, %xmm1
	pmovmskb %xmm1, %edx
	addq	$64, %rax
	testl	%edx, %edx
	je	.Llen_64
	subq	$64, %rax
.Llen_which:
	movdqa	(%rax), %xmm1
	pcmpeqb	%xmm0, %xmm1
	pmovmskb %xmm1, %edx
	testl	%edx, %edx
	jne	.Llen_found
	addq	$16, %rax
	jmp	.Llen_which
	.size	strlen, .-strlen
	.section .note.GNU-stack,"",@progbits
