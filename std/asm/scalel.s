# math_scalel.s
# long double __math_scalel(long double x, int n);	x * 2^n
#
# For x in the range of double, the result is exact unless it is far outside
# that range, so converting it to double rounds only once.

	.text
	.globl __math_scalel
	.type __math_scalel, @function
__math_scalel:
	leaq -16(%rsp), %rsp
	movl %edi, 12(%rsp)
	fildl 12(%rsp)
	leaq 16(%rsp), %rsp
	fldt 8(%rsp)
	fscale
	fstp %st(1)
	ret
	.size __math_scalel, .-__math_scalel

	.section .note.GNU-stack,"",@progbits
