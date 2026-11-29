/*
 * USBHID activity counters, shared between USBHID.PRG and USBSTAT.TOS.
 *
 * USBHID publishes a struct hid_stats through the 'UHID' cookie. Only
 * short, long and char are used, so the layout is the same whether a
 * program is compiled with 16-bit (-mshort) or 32-bit ints.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See COPYING.GPL for details.
 */

#ifndef _USBSTAT_H
#define _USBSTAT_H

#define HID_STATS_COOKIE	0x55484944L		/* 'UHID' */
#define HID_STATS_MAGIC		0x53544154L		/* 'STAT' */
#define HID_STATS_VERSION	8
#define HID_STATS_SLOTS		4
#define HID_STATS_NAME		32

/*
 * Times are in MFP Timer C counts: 2.4576 MHz / 64 = 38400 per second,
 * about 26 microseconds each; one 5 ms timer tick is 192 counts.
 */
#define HID_COUNTS_PER_SECOND	38400L
#define HID_COUNTS_PER_TICK		192

/* Which polling rate an interface is on */
#define HID_RATE_NORMAL		0
#define HID_RATE_IDLE		1
#define HID_RATE_UNUSED		2

struct hid_stats_slot
{
	short active;
	short is_mouse;
	short is_keyboard;
	short rate_state;			/* HID_RATE_* */
	unsigned short vendor_id;
	unsigned short product_id;
	short interface_number;
	char name[HID_STATS_NAME];
	unsigned long checks;		/* USB transfers made */
	unsigned long reports;		/* transfers that returned data */
	unsigned long errors;		/* transfers that failed */
	unsigned long usb_counts;	/* time spent in USB transfers */
	unsigned long poll_counts;	/* time spent polling, including passing data to TOS */
	unsigned long tos_counts;	/* part of poll_counts spent inside TOS's mouse/keyboard routines */
	unsigned short max_counts;	/* longest single USB transfer */
	unsigned long blocked_counts;	/* part of poll_counts with interrupts blocked */
	unsigned short max_blocked;	/* longest single stretch with interrupts blocked */
};

struct hid_stats
{
	long magic;
	short version;
	short slot_count;
	long reset_time;			/* _hz_200 when the counters were last cleared */
	unsigned long overruns;		/* timer ticks where USBHID ran past the next tick */
	short enabled;				/* STATS = YES: counters and times are kept */
	short allow_interrupts;		/* ALLOW_INTERRUPTS setting */
	unsigned long tick_blocked_counts;	/* ALLOW_INTERRUPTS: blocked time at the start and end of each tick */
	struct hid_stats_slot slots[HID_STATS_SLOTS];
};

#endif /* _USBSTAT_H */
