/*
 * surf_asm.S: hand-tuned 68000 / 68020 assembly routines for nugsurf.
 *
 * Conventions:
 * - %a5 (-msep-data) is never touched.
 * - Branches use local labels only (uClinux flat loader relocation rule).
 */
	.text

/* =========================================================================
 * void surf_dither_atkinson_asm(short *work, unsigned char *bits,
 *                               long dw, long dh, long stride)
 *
 * Classic Macintosh Atkinson 1-bit error diffusion (6/8 error distributed):
 *   work   : dw * dh array of signed 16-bit grayscale samples
 *   bits   : dh * stride 1-bit output bitmap (1 = black, MSB leftmost)
 *   dw, dh : image dimensions (>= 1)
 *   stride : output row stride in bytes
 * ========================================================================= */
	.even
	.globl	surf_dither_atkinson_asm
	.type	surf_dither_atkinson_asm, @function
surf_dither_atkinson_asm:
	/* Save d2-d7/a2-a4/a6 (10 regs = 40 bytes; args at 44(%sp)..60(%sp)) */
	movem.l	%d2-%d7/%a2-%a4/%a6,-(%sp)
	move.l	44(%sp),%a0		/* work row 0 */
	move.l	48(%sp),%a1		/* bits row 0 */
	move.l	52(%sp),%d6		/* dw */
	move.l	56(%sp),%d7		/* dh */
	move.l	60(%sp),%a6		/* stride (output bytes) */
	tst.l	%d6
	jle	.Ld_done
	tst.l	%d7
	jle	.Ld_done

	/* row_bytes = dw * 2 */
	move.l	%d6,%d0
	add.l	%d0,%d0
	move.l	%d0,%a4			/* a4 = dw * 2 (work row stride in bytes) */

	/* a2 = row + 1, a3 = row + 2 */
	lea	(%a0,%a4.l),%a2
	lea	(%a2,%a4.l),%a3

	/* Stack slot: 0(%sp) = bits row base (long) */
	move.l	%a1,-(%sp)

	/* d7 counts remaining rows from dh down to 1:
	 *   y + 1 < dh  <=>  d7 > 1
	 *   y + 2 < dh  <=>  d7 > 2 */
.Ld_row:
	move.l	(%sp),%a1		/* dst byte ptr for this row */
	moveq	#0,%d4			/* outbyte accumulator */
	moveq	#8,%d5			/* bits remaining in outbyte */
	move.w	%d6,%d2			/* rem_x = dw (counts down to 1) */
	moveq	#0,%d3			/* x = 0 (for x > 0 check) */

.Ld_col:
	move.w	(%a0)+,%d0		/* old = work[y, x] */
	add.b	%d4,%d4			/* outbyte <<= 1 */
	cmp.w	#128,%d0
	jge	.Ld_white
	/* Black pixel (nw = 0): set bit 0, err = old >> 3 */
	addq.b	#1,%d4
	asr.w	#3,%d0
	jra	.Ld_err
.Ld_white:
	/* White pixel (nw = 255): err = (old - 255) >> 3 */
	sub.w	#255,%d0
	asr.w	#3,%d0

.Ld_err:
	jeq	.Ld_noerr
	/* Note: a0 already points to work[y, x + 1], a2 to work[y+1, x], a3 to work[y+2, x] */
	cmp.w	#1,%d2
	jle	.Ld_err_y1		/* x + 1 >= dw */
	add.w	%d0,(%a0)		/* work[y, x + 1] += e */
	cmp.w	#2,%d2
	jle	.Ld_err_y1		/* x + 2 >= dw */
	add.w	%d0,2(%a0)		/* work[y, x + 2] += e */

.Ld_err_y1:
	cmp.l	#1,%d7
	jle	.Ld_noerr		/* y + 1 >= dh */
	tst.w	%d3
	jeq	.Ld_err_y1c		/* x == 0 */
	add.w	%d0,-2(%a2)		/* work[y + 1, x - 1] += e */
.Ld_err_y1c:
	add.w	%d0,(%a2)		/* work[y + 1, x] += e */
	cmp.w	#1,%d2
	jle	.Ld_err_y2		/* x + 1 >= dw */
	add.w	%d0,2(%a2)		/* work[y + 1, x + 1] += e */

.Ld_err_y2:
	cmp.l	#2,%d7
	jle	.Ld_noerr		/* y + 2 >= dh */
	add.w	%d0,(%a3)		/* work[y + 2, x] += e */

.Ld_noerr:
	addq.l	#2,%a2
	addq.l	#2,%a3
	subq.w	#1,%d5
	jne	.Ld_next_col
	move.b	%d4,(%a1)+
	moveq	#0,%d4
	moveq	#8,%d5

.Ld_next_col:
	addq.w	#1,%d3
	subq.w	#1,%d2
	jne	.Ld_col

	/* Flush partial last byte if any */
	cmp.w	#8,%d5
	jeq	.Ld_next_row
	lsl.b	%d5,%d4
	move.b	%d4,(%a1)

.Ld_next_row:
	/* a0, a2, a3 have already advanced by dw*2 bytes to the next row! */
	move.l	%a6,%d0
	add.l	%d0,(%sp)		/* bits row base += stride */
	subq.l	#1,%d7
	jne	.Ld_row

	addq.w	#4,%sp			/* pop bits row base */
.Ld_done:
	movem.l	(%sp)+,%d2-%d7/%a2-%a4/%a6
	rts
	.size	surf_dither_atkinson_asm, . - surf_dither_atkinson_asm

	.section .note.GNU-stack,"",@progbits
