/*
 * USBSTAT - shows how often USBHID checked each USB interface, and how
 * many of those checks returned data, since the last time it was run
 * (or since boot). Then clears the counters.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See COPYING.GPL for details.
 */

#include <stdio.h>
#include <string.h>
#include <osbind.h>

#include "usbstat.h"

#define COOKIE_JAR		0x5a0L
#define HZ_200			0x4baL
#define TICKS_PER_SECOND	200L

static struct hid_stats *stats_pointer;
static struct hid_stats snapshot;
static long now;


static long
find_cookie (void)
{
	long *jar = *(long **) COOKIE_JAR;

	if (jar == NULL)
		return 0;

	for (; jar[0] != 0; jar += 2)
	{
		if (jar[0] == HID_STATS_COOKIE)
			stats_pointer = (struct hid_stats *) jar[1];
	}

	return stats_pointer != NULL;
}


/* Copy and clear the counters with interrupts off, so the timer can't change them halfway */
static long
take_snapshot (void)
{
	unsigned short saved_sr;
	short index;

	__asm__ volatile ("move.w %%sr,%0\n\tori.w #0x0700,%%sr" : "=d" (saved_sr) : : "cc");

	now = *(volatile long *) HZ_200;
	memcpy (&snapshot, stats_pointer, sizeof (snapshot));

	for (index = 0; index < HID_STATS_SLOTS; index++)
	{
		stats_pointer->slots[index].checks = 0;
		stats_pointer->slots[index].reports = 0;
		stats_pointer->slots[index].errors = 0;
		stats_pointer->slots[index].usb_counts = 0;
		stats_pointer->slots[index].poll_counts = 0;
		stats_pointer->slots[index].tos_counts = 0;
		stats_pointer->slots[index].max_counts = 0;
		stats_pointer->slots[index].blocked_counts = 0;
		stats_pointer->slots[index].max_blocked = 0;
	}
	stats_pointer->tick_blocked_counts = 0;
	stats_pointer->overruns = 0;

	stats_pointer->reset_time = now;

	__asm__ volatile ("move.w %0,%%sr" : : "d" (saved_sr) : "cc");

	return 0;
}


static const char *
rate_name (short state)
{
	if (state == HID_RATE_IDLE)
		return "idle";
	if (state == HID_RATE_UNUSED)
		return "unused";

	return "normal";
}


static const char *
type_name (const struct hid_stats_slot *slot)
{
	if (slot->is_mouse && slot->is_keyboard)
		return "both";
	if (slot->is_mouse)
		return "mouse";

	return "keybd";
}


static void
wait_for_key (void)
{
	printf ("\r\nPress any key.\r\n");
	fflush (stdout);
	Cnecin ();
}


/* Percentage of the elapsed time, as a double */
static double
percent_of (unsigned long counts, long elapsed)
{
	if (elapsed <= 0)
		return 0.0;

	return 100.0 * (double) counts / ((double) elapsed * HID_COUNTS_PER_TICK);
}


static double
counts_to_ms (double counts)
{
	return counts * 1000.0 / HID_COUNTS_PER_SECOND;
}


int
main (void)
{
	unsigned long total_checks = 0;
	unsigned long total_usb = 0;
	unsigned long total_poll = 0;
	unsigned long total_tos = 0;
	unsigned long total_errors = 0;
	unsigned long own;
	double seconds;
	double average;
	long elapsed;
	short index;
	short shown = 0;

	if (!Supexec (find_cookie))
	{
		printf ("USBSTAT: USBHID is not running (no 'UHID' cookie).\r\n");
		wait_for_key ();
		return 1;
	}

	if (stats_pointer->magic != HID_STATS_MAGIC || stats_pointer->version != HID_STATS_VERSION)
	{
		printf ("USBSTAT: this USBHID.PRG is a different version.\r\n");
		wait_for_key ();
		return 1;
	}

	if (!stats_pointer->enabled)
	{
		printf ("USBSTAT: USBHID is running, but its statistics are off.\r\n");
		printf ("Add STATS = YES to USBHID.INF and reboot to collect them.\r\n");
		wait_for_key ();
		return 0;
	}

	Supexec (take_snapshot);
	elapsed = now - snapshot.reset_time;
	seconds = (double) elapsed / TICKS_PER_SECOND;
	if (seconds <= 0.0)
		seconds = 0.005;

	printf ("USBHID activity over the last %.1f s (since boot or last run)\r\n\r\n", seconds);
	printf ("# Type  Device       If Rate   Chk/s Data/s Avg ms Max ms USB%% TOS%% Own%% All%%\r\n");

	for (index = 0; index < HID_STATS_SLOTS; index++)
	{
		struct hid_stats_slot *slot = &snapshot.slots[index];
		char name[13];

		if (!slot->active)
			continue;

		strncpy (name, slot->name, sizeof (name) - 1);
		name[sizeof (name) - 1] = '\0';
		if (name[0] == '\0')
			sprintf (name, "%04X:%04X", slot->vendor_id, slot->product_id);

		average = 0.0;
		if (slot->checks > 0)
			average = counts_to_ms ((double) slot->usb_counts / slot->checks);

		/* USBHID's own processing: all work minus USB transfers and TOS */
		own = 0;
		if (slot->poll_counts > slot->usb_counts + slot->tos_counts)
			own = slot->poll_counts - slot->usb_counts - slot->tos_counts;

		printf ("%-1d %-5s %-12s %-2d %-6s %5.1f %6.1f %6.2f %6.2f %4.1f %4.1f %4.1f %4.1f\r\n",
				index, type_name (slot), name, slot->interface_number,
				rate_name (slot->rate_state),
				slot->checks / seconds, slot->reports / seconds,
				average, counts_to_ms (slot->max_counts),
				percent_of (slot->usb_counts, elapsed), percent_of (slot->tos_counts, elapsed),
				percent_of (own, elapsed), percent_of (slot->poll_counts, elapsed));

		total_checks += slot->checks;
		total_usb += slot->usb_counts;
		total_poll += slot->poll_counts;
		total_tos += slot->tos_counts;
		total_errors += slot->errors;
		shown++;
	}

	if (shown == 0)
		printf ("(no USB mice or keyboards attached)\r\n");

	own = 0;
	if (total_poll > total_usb + total_tos)
		own = total_poll - total_usb - total_tos;

	printf ("\r\nTotal: %.1f checks/s, %lu errors. Share of the ST's time:\r\n", total_checks / seconds, total_errors);
	printf ("  USB transfers %.1f%%, TOS mouse/keyboard routines %.1f%%,\r\n",
			percent_of (total_usb, elapsed), percent_of (total_tos, elapsed));
	printf ("  USBHID's own processing %.1f%%, all together %.1f%%.\r\n",
			percent_of (own, elapsed), percent_of (total_poll, elapsed));
	printf ("Ticks where USBHID was still busy when the next one was due: %lu\r\n", snapshot.overruns);

	/*
	 * Time with all interrupts blocked: what other programs' timers can
	 * lose. With ALLOW_INTERRUPTS, only the start and end of each timer
	 * tick are blocked; short blocked moments inside NETUSBEE.PRG and TOS
	 * aren't included.
	 */
	printf ("\r\nInterrupts blocked (ALLOW_INTERRUPTS = %s):\r\n", snapshot.allow_interrupts ? "YES" : "NO");
	for (index = 0; index < HID_STATS_SLOTS; index++)
	{
		struct hid_stats_slot *slot = &snapshot.slots[index];

		if (!slot->active)
			continue;

		printf ("  #%d %4.1f%% of the time, longest %.2f ms\r\n", index,
				percent_of (slot->blocked_counts, elapsed), counts_to_ms (slot->max_blocked));
	}
	if (snapshot.allow_interrupts)
		printf ("  start and end of USBHID's timer ticks: %.1f%% of the time\r\n",
				percent_of (snapshot.tick_blocked_counts, elapsed));
	printf ("Counters cleared.\r\n");

	wait_for_key ();
	return 0;
}
