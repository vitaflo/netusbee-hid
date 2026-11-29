|
| USBHID - Timer C hook and TOS callback trampolines
|
| Based on mouse_int.S from the FreeMiNT USB mouse driver.
|
| This file is distributed under the GPL, version 2 or at your
| option any later version.  See COPYING.GPL for details.
|

#include "mint/asmdefs.h"
#include "mint/xbra.h"

	.globl	SYM(old_timer_c)
	.globl	SYM(interrupt_timer_c)
	.globl	SYM(send_packet)
	.globl	SYM(send_data)
	.extern	SYM(hid_timer_tick)
	.extern	SYM(hid_active)
	.extern	SYM(hid_countdown)

	.text

| Timer C interrupt handler (vector $114, 200 Hz).
|
| Kept as cheap as possible, since it runs 200 times a second: with no
| devices, or when no device is due for a poll, it only decrements a
| counter and chains on. Otherwise hid_timer_tick runs on a private stack,
| still at the interrupt's IPL 6 (TOS's mouse and keyboard routines must
| not be interrupted while we call them; Atari keyboard bytes are
| serviced by polling the ACIA instead), and then TOS's own handler runs
| as usual.
	dc.l	XBRA_MAGIC
	dc.l	0x55484944		| 'UHID'
SYM(old_timer_c):
	ds.l	1
SYM(interrupt_timer_c):
	tst.w	SYM(hid_active)		| any devices?
	beq.b	chain
	subq.w	#1,SYM(hid_countdown)	| anything due this tick?
	bgt.b	chain
	tas	lock
	bne.b	chain
	movem.l	a0-a7/d0-d7,registersave
	lea	ourSP,a7
	bsr	SYM(hid_timer_tick)
	movem.l	registersave,a0-a7/d0-d7
	clr.w	lock
chain:
	move.l	SYM(old_timer_c)(pc),-(sp)
	rts

| void send_packet(long function, char *buffer, char *buffer_end)
| Calls a KBDVECS packet handler (e.g. mousevec) with a0 = buffer, a1 = end.
SYM(send_packet):
	lea	-60(sp),sp
	movem.l	d0-a6,(sp)
	move.l	64(sp),a2
	move.l	68(sp),a0
	move.l	72(sp),a1
	jsr	(a2)
	movem.l	(sp),d0-a6
	lea	60(sp),sp
	rts

| void send_data(long function, IOREC_T *iorec, long data)
| Calls the TOS IKBD byte handler with a0 = iorec, d0 = scancode.
SYM(send_data):
	lea	-60(sp),sp
	movem.l	d0-a6,(sp)
	move.l	64(sp),a2
	move.l	68(sp),a0
	move.l	72(sp),d0
	jsr	(a2)
	movem.l	(sp),d0-a6
	lea	60(sp),sp
	rts

	.bss
lock:	ds.w	1
	.balign	4
	ds.l	2048			| 8 KB: interrupts let in during USB transfers also run on it
ourSP:
registersave:
	ds.l	16
	.end
