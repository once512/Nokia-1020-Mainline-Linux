/*
 * arm_deinit.S - Clean ARMv7 (Krait MSM8960) UEFI teardown & Linux zImage handoff
 *
 * Pure ARM32 (.arm) code, register-only after cache disable (zero stack traffic!).
 */
	.syntax unified
	.arch armv7-a
	.arm
	.text
	.align 4

/*
 * void arm_clean_dcache_range(uint32_t start, uint32_t len);
 * Cleans D-cache by MVA to PoC (safe while MMU is on).
 */
	.global arm_clean_dcache_range
	.type arm_clean_dcache_range, %function
arm_clean_dcache_range:
	add	r1, r0, r1		/* r1 = end */
	bic	r0, r0, #63		/* 64-byte cache line align (Krait L1/L2) */
1:
	cmp	r0, r1
	bhs	2f
	mcr	p15, 0, r0, c7, c10, 1	/* DCCMVAC */
	add	r0, r0, #64
	b	1b
2:
	dsb	sy
	bx	lr

/*
 * void arm_deinit_and_boot(uint32_t zimage_phys, uint32_t dtb_phys) __attribute__((noreturn));
 *
 * Sequence follows ARMv7 ARM B2.2.7 + Linux ARM boot protocol:
 *   1. Mask IRQ/FIQ
 *   2. Disable D-cache, I-cache, Branch Prediction (keep MMU on while flushing)
 *   3. Clean & Invalidate ALL Data/Unified caches (L1 + L2) by Set/Way via CLIDR
 *   4. Disable MMU
 *   5. Invalidate I-cache, Branch Predictor, TLBs
 *   6. Jump to zImage with r0=0, r1=0xffffffff, r2=dtb_phys
 */
	.global arm_deinit_and_boot
	.type arm_deinit_and_boot, %function
arm_deinit_and_boot:
	cpsid	if			/* Disable IRQ and FIQ */
	mov	r8, r0			/* Preserve zimage_phys in r8 */
	mov	r9, r1			/* Preserve dtb_phys in r9 */

	/* Step 1: Disable D-cache (C=bit2), Branch Pred (Z=bit11), I-cache (I=bit12) */
	mrc	p15, 0, r0, c1, c0, 0
	bic	r0, r0, #(1 << 2)	/* C */
	bic	r0, r0, #(1 << 11)	/* Z */
	bic	r0, r0, #(1 << 12)	/* I */
	mcr	p15, 0, r0, c1, c0, 0
	dsb	sy
	isb

	/* Step 2: Clean & Invalidate all D/Unified caches by Set/Way (L1..LoC) */
	mrc	p15, 1, r0, c0, c0, 1	/* Read CLIDR */
	ands	r3, r0, #0x07000000
	mov	r3, r3, lsr #23		/* r3 = LoC * 2 */
	beq	cache_done
	mov	r10, #0			/* r10 = current cache level * 2 */
level_loop:
	add	r2, r10, r10, lsr #1	/* r2 = level * 3 */
	mov	r1, r0, lsr r2		/* Ctype for this level */
	and	r1, r1, #7
	cmp	r1, #2			/* 2=D-only, 3=Sep I+D, 4=Unified */
	blt	next_level

	mcr	p15, 2, r10, c0, c0, 0	/* Write CSSELR */
	isb
	mrc	p15, 1, r1, c0, c0, 0	/* Read CCSIDR */
	and	r2, r1, #7
	add	r2, r2, #4		/* r2 = log2(line_size_bytes) */
	movw	r4, #0x3ff
	ands	r4, r4, r1, lsr #3	/* r4 = max way number */
	clz	r5, r4			/* r5 = bit position of way in DCCISW */
	movw	r7, #0x7fff
	ands	r7, r7, r1, lsr #13	/* r7 = max set number */
way_loop:
	mov	r6, r7			/* r6 = working set counter */
set_loop:
	orr	r11, r10, r4, lsl r5	/* level | way */
	orr	r11, r11, r6, lsl r2	/* | set */
	mcr	p15, 0, r11, c7, c14, 2	/* DCCISW */
	subs	r6, r6, #1
	bge	set_loop
	subs	r4, r4, #1
	bge	way_loop
next_level:
	add	r10, r10, #2
	cmp	r3, r10
	bgt	level_loop
cache_done:
	mov	r10, #0
	mcr	p15, 2, r10, c0, c0, 0	/* Restore CSSELR to L1 */
	dsb	sy
	isb

	/* Step 3: Disable MMU (M=bit0) and Alignment check (A=bit1) */
	mrc	p15, 0, r0, c1, c0, 0
	bic	r0, r0, #(1 << 0)	/* M */
	bic	r0, r0, #(1 << 1)	/* A */
	bic	r0, r0, #(1 << 2)	/* C */
	bic	r0, r0, #(1 << 11)	/* Z */
	bic	r0, r0, #(1 << 12)	/* I */
	mcr	p15, 0, r0, c1, c0, 0
	dsb	sy
	isb

	/* Step 4: Invalidate I-cache, Branch Predictors, Unified TLB */
	mov	r0, #0
	mcr	p15, 0, r0, c7, c5, 0	/* ICIALLU */
	mcr	p15, 0, r0, c7, c5, 6	/* BPIALL */
	mcr	p15, 0, r0, c8, c7, 0	/* TLBIALL */
	dsb	sy
	isb

	/* Step 5: Boot Linux ARM32 zImage (r0=0, r1=0xffffffff, r2=dtb_phys) */
	mov	r0, #0
	mvn	r1, #0
	mov	r2, r9
	bx	r8
	b	.
