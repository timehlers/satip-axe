/* Reused HOST input: P1 with invalidation vs P2, P2 output. */
	.text
	mov.l prr,r1
	mov.l @r1,r0
	tst #128,r0
	bf start
park:
	bra park
	nop
start:
	mova reply,r0
	mov r0,r2
	mov.l r0,@(24,r2)
	mova request,r0
	mov r0,r5
	mov.l @r1,r0
	mov.l r0,@(4,r2)
	mov.l ccr,r1
	mov.l @r1,r0
	mov.l r0,@(20,r2)
	mov.l pascr,r1
	mov.l @r1,r0
	mov.l r0,@(28,r2)
	mov.l magic,r0
	mov.l r0,@r2
	mov #0,r3
	mov #0,r6
	mov.l fast_delay,r14
loop:
	mov.l delay,r4
	mov #3,r7
	cmp/hs r7,r3
	bf wait
	mov r14,r4
wait:
	dt r4
	bf wait
	add #1,r3
	mov.l r3,@(8,r2)
	mov.l @r5,r0
	mov.l r0,@(16,r2)
	cmp/eq r6,r0
	bt loop
	mov r0,r6
	/* 0x005aNNNN: P1 job with sequence NNNN. */
	shlr16 r0
	cmp/eq #90,r0
	bt memory
	mov r6,r0
	cmp/eq #-4,r0
	bt ice_on
	cmp/eq #-5,r0
	bt ice_off
	cmp/eq #-6,r0
	bt data_on
	cmp/eq #-7,r0
	bt set_delay
	cmp/eq #-8,r0
	bt copyback_on
	shll2 r0
	add r6,r0
	add #7,r0
publish:
	mov.l r0,@(12,r2)
	bra loop
	nop
set_delay:
	mov.l @(12,r5),r0
	mov #100,r4
	cmp/hs r4,r0
	bf bad_delay
	mov.l fast_delay,r4
	cmp/hi r4,r0
	bt bad_delay
	mov r0,r14
	bra publish
	nop
bad_delay:
	mov #-1,r0
	bra publish
	nop
memory:
#ifdef AXE_TICKS
	mov.l tcnt2,r1
	mov.l @r1,r8
#endif
	mova resume,r0
	mov r0,r9
	mova body,r0
	mov.l address_mask,r1
	and r1,r0
	mov.l p1,r10
	or r10,r0
	jmp @r0
	nop
	.balign 4
resume:
#ifdef AXE_TICKS
	mov.l ticks,r4
	mov.l r8,@r4
	mov.l tcnt2,r1
	mov.l @r1,r7
	mov.l r7,@(12,r4)
#endif
	xor r6,r0
	bra publish
	nop
	.balign 4
body:
	mova body_pc,r0
	mov.l r0,@(24,r2)
body_pc:
	/* Only the count is variable. Reject before touching either buffer. */
	mov.l @(4,r5),r13
	tst r13,r13
	bt bad_size
	mov.l limit,r4
	cmp/hi r4,r13
	bt bad_size
	mov.l p1_src,r1
	mov r13,r4
	add #7,r4
	shlr2 r4
	shlr r4
1:
	ocbi @r1
	add #32,r1
	dt r4
	bf 1b
	mov.l p1_src,r1
copy:
	/* SH ABI: r9 holds resume across the call. Preserve mailbox state. */
	mov.l stack_top,r15
	mov.l r2,@-r15
	mov.l r3,@-r15
	mov.l r5,@-r15
	mov.l r6,@-r15
	mov.l @(8,r5),r7
	mov r1,r4
	mov.l p2_dst,r5
	mov r13,r6
	mov.l entry_c,r0
	jsr @r0
	nop
	mov.l @r15+,r6
	mov.l @r15+,r5
	mov.l @r15+,r3
	mov.l @r15+,r2
	mov.l stack_top,r1
	cmp/eq r1,r15
	bf bad_size
	/* Publish stack guards even in copy-back mode. Stack contents are private. */
	ocbp @r1
	mov.l low_guard,r1
	ocbp @r1
	jmp @r9
	nop
bad_size:
	mov #-1,r0
	jmp @r9
	nop
copyback_on:
	mov.l copyback,r7
	bra change_ccr
	nop
data_on:
	mov.l cached,r7
	bra change_ccr
	nop
ice_on:
	mov.l enabled,r7
	bra change_ccr
	nop
ice_off:
	mov.l disabled,r7
change_ccr:
	mov.l ccr,r1
	/* In 29-bit mode P2 aliases the same BART window, uncached. */
	mova uncached,r0
	mov.l p2,r4
	or r4,r0
	mov r0,r4
	mova coherent,r0
	mov r0,r8
	jmp @r4
	nop
	.balign 4
uncached:
	mov.l r7,@r1
	.rept 8
	nop
	.endr
	/* ST40 romloader instruction coherence sequence. */
	stc sr,r0
	ldc r0,ssr
	ldc r8,spc
	rte
	nop
	.balign 4
coherent:
	mov.l @r1,r0
	mov.l r0,@(20,r2)
	bra publish
	nop
	.balign 4
prr:	.long 0xff000044
magic:	.long 0x52543430
#ifdef AXE_QUICK_TEST
delay:	.long 10000
#else
delay:	.long 1000000
#endif
fast_delay: .long 10000
ccr:	.long 0xff00001c
limit: .long 32768
	.org 384
reply:
	.space 32
request:
	.space 32
p2: .long 0xa0000000
p1: .long 0x80000000
address_mask: .long 0x1fffffff
pascr: .long 0xff000070
p1_src: .long 0x94040020
p2_dst: .long 0xb4080020
stack_top: .long 0x9401ffe0
entry_c: .long worker
enabled: .long 0x80000900
cached: .long 0x80000909
disabled: .long 0x80000808
copyback: .long 0x8000090d
low_guard: .long 0x94017fe0
#ifdef AXE_TICKS
tcnt2: .long 0xffd80024
ticks: .long 0xb4090000
#endif
	.section .note.GNU-stack,"",@progbits
