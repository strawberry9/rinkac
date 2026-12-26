# math_atanl.s
# double __math_slow_atan(double x);

	.text
	.globl __math_slow_atan
	.type __math_slow_atan, @function
__math_slow_atan:
	leaq -16(%rsp), %rsp
	movsd %xmm0, 8(%rsp)
	fldl 8(%rsp)
	leaq 16(%rsp), %rsp
	fld1
	fpatan
	leaq -16(%rsp), %rsp
	fstpl 8(%rsp)
	movsd 8(%rsp), %xmm0
	leaq 16(%rsp), %rsp
	ret
	.size __math_slow_atan, .-__math_slow_atan

	.section .note.GNU-stack,"",@progbits
