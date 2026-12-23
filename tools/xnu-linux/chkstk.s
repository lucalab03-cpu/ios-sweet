// ___chkstk_darwin after compiler-rt's lib/builtins/aarch64/chkstk.S (Apache-2.0 with LLVM exceptions); on the Mac it comes
// from Xcode's libcc_kext.a. x9: the bytes a function is about to take from the stack; each page is touched on the way.
	.text
	.globl	___chkstk_darwin
	.p2align 2
___chkstk_darwin:
	stp	x9, x10, [sp, #-16]!
	cmp	x9, #4096
	add	x10, sp, #16
	b.lo	2f
1:	sub	x10, x10, #4096
	ldr	xzr, [x10]
	sub	x9, x9, #4096
	cmp	x9, #4096
	b.hi	1b
2:	sub	x10, x10, x9
	ldr	xzr, [x10]
	ldp	x9, x10, [sp], #16
	ret
