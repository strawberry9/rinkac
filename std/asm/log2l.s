# long double __math_log2l(long double x);	for 0 < x < infinity
# long double __math_log1pl(long double x);	ln(1 + x), for -1 < x
# long double __math_rootl(long double x);	for x >= 0
#
# fyl2xp1 is made for arguments near 0, below 1 - sqrt(2)/2 in size.

	.section .rodata
	.align 8
near:	.double 0.29

	.text
	.globl __math_log2l
	.type __math_log2l, @function
__math_log2l:
	fld1
	fldt 8(%rsp)
	fld1
	fsubrp %st, %st(1)		# x - 1, exact next to 1
	fldl near(%rip)
	fld %st(1)
	fabs
	fucomip %st(1), %st
	fstp %st(0)
	ja 1f
	fyl2xp1
	ret
1:	fstp %st(0)
	fldt 8(%rsp)
	fyl2x
	ret
	.size __math_log2l, .-__math_log2l

	.globl __math_log1pl
	.type __math_log1pl, @function
__math_log1pl:
	fldln2
	fldt 8(%rsp)
	fldl near(%rip)
	fld %st(1)
	fabs
	fucomip %st(1), %st
	fstp %st(0)
	ja 1f
	fyl2xp1
	ret
1:	fld1
	faddp %st, %st(1)
	fyl2x
	ret
	.size __math_log1pl, .-__math_log1pl

	.globl __math_rootl
	.type __math_rootl, @function
__math_rootl:
	fldt 8(%rsp)
	fsqrt
	ret
	.size __math_rootl, .-__math_rootl

	.section .note.GNU-stack,"",@progbits
