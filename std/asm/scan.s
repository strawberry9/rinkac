# scanf and its relatives, for objects that call them by these names: the
# compiler gives them those of glibc's headers, see label_of_header in parse.c
	.text
	.globl	scanf
	.type	scanf, @function
scanf:
	jmp	__isoc99_scanf
	.size	scanf, .-scanf
	.globl	vscanf
	.type	vscanf, @function
vscanf:
	jmp	__isoc99_vscanf
	.size	vscanf, .-vscanf
	.globl	fscanf
	.type	fscanf, @function
fscanf:
	jmp	__isoc99_fscanf
	.size	fscanf, .-fscanf
	.globl	vfscanf
	.type	vfscanf, @function
vfscanf:
	jmp	__isoc99_vfscanf
	.size	vfscanf, .-vfscanf
	.globl	sscanf
	.type	sscanf, @function
sscanf:
	jmp	__isoc99_sscanf
	.size	sscanf, .-sscanf
	.globl	vsscanf
	.type	vsscanf, @function
vsscanf:
	jmp	__isoc99_vsscanf
	.size	vsscanf, .-vsscanf
	.section .note.GNU-stack,"",@progbits
