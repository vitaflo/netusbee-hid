/*
 * USBHID - combined USB mouse/keyboard class driver for TOS
 *
 * Mouse handling: layout from the report descriptor (or boot protocol),
 * speed scaling with sub-pixel precision, acceleration, button
 * remapping and wheel translation.
 *
 * Based on the FreeMiNT USB mouse driver by Alan Hourihane, Christian
 * Zietz and Claude Labelle.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See COPYING.GPL for details.
 */

#include "usbhid.h"

#define MAX_RAW_DELTA			2047L
#define MAX_PACKET_DELTA		127L
#define PERCENT_SQUARED			10000L

/*
 * Speed scaling uses fixed point: a factor of 4096 means 100%. With the
 * factor and the movement both fitting in 16 bits, the 68000 can use its
 * fast 16 x 16 bit multiply instead of a slow 32-bit library routine.
 */
#define SCALE_SHIFT				12
#define SCALE_ONE				(1L << SCALE_SHIFT)

/* 16 x 16 -> 32 bit signed multiply in one 68000 instruction */
static inline long
multiply_16 (short a, short b)
{
	long result = a;

	__asm__ ("muls.w %1,%0" : "+d" (result) : "dm" (b) : "cc");
	return result;
}


static long factor_x;			/* MOUSE_SPEED_X, without acceleration */
static long factor_y;
static long factor_accel_x;		/* with MOUSE_ACCEL applied */
static long factor_accel_y;
#define MAX_WHEEL_TAPS			12
#define MAX_BUTTONS				8
#define MAX_FIELD_BITS			32

#define IKBD_MOUSE_HEADER		0xf8
#define IKBD_LEFT_BUTTON		0x02
#define IKBD_RIGHT_BUTTON		0x01

#define USB_LEFT_BUTTON			0x01
#define USB_RIGHT_BUTTON		0x02
#define USB_EXTRA_BUTTON		0x04	/* button 3; 4 and 5 follow */

/* All times in 200 Hz timer ticks (5 ms) */
#define CLICK_TICKS				8		/* each half of a generated double click: 40 ms */
#define DOUBLE_CLICK_TICKS		(3 * CLICK_TICKS)

/* TOS reads the packet during the mousevec call; keep it off the stack anyway */
static char mouse_packet[3];

/*
 * Buttons held by each mouse. The header sent to TOS is the combination,
 * so one mouse moving can't release a button held on another.
 */
static unsigned char button_contributions[MAX_SLOTS];
static unsigned char sent_header = IKBD_MOUSE_HEADER;


/*
 * --- Layout ---------------------------------------------------------------
 */

static void
set_field (struct bit_field *bits, const struct hid_field *field, short element)
{
	if (bits->present || field->size > MAX_FIELD_BITS)
		return;

	bits->present = 1;
	bits->report_id = field->report_id;
	bits->is_signed = field->logical_min < 0;
	bits->offset = field->offset + element * field->size;
	bits->size = field->size;
}


/* Called by the descriptor parser for every input field */
void
mouse_layout_field (struct mouse_state *mouse, const struct hid_field *field)
{
	unsigned short page;
	unsigned short usage;
	short element;

	if (field->kind != HID_FIELD_INPUT)
		return;
	if (field->app_page != PAGE_DESKTOP)
		return;
	if (field->app_usage != USAGE_MOUSE && field->app_usage != USAGE_POINTER)
		return;
	if (!(field->flags & HID_FIELD_VARIABLE))
		return;

	usage = hid_field_usage (field, 0, &page);

	/* Buttons: a run of 1-bit fields, one per button number */
	if (page == PAGE_BUTTON && field->size == 1 && !mouse->has_buttons)
	{
		mouse->has_buttons = 1;
		mouse->buttons.report_id = field->report_id;
		mouse->buttons.offset = field->offset;
		mouse->buttons.count = field->count;
		mouse->buttons.first_usage = usage;
		return;
	}

	/* Absolute X/Y means a tablet or touchscreen, not a mouse */
	if (!(field->flags & HID_FIELD_RELATIVE))
		return;

	for (element = 0; element < field->count && element < HID_MAX_USAGES; element++)
	{
		usage = hid_field_usage (field, element, &page);

		if (page == PAGE_DESKTOP && usage == USAGE_X)
			set_field (&mouse->x, field, element);
		else if (page == PAGE_DESKTOP && usage == USAGE_Y)
			set_field (&mouse->y, field, element);
		else if (page == PAGE_DESKTOP && usage == USAGE_WHEEL)
			set_field (&mouse->wheel, field, element);
		else if (page == PAGE_CONSUMER && usage == USAGE_AC_PAN)
			set_field (&mouse->pan, field, element);
	}
}


short
mouse_layout_valid (struct mouse_state *mouse)
{
	return mouse->x.present && mouse->y.present;
}


/* Boot protocol: buttons, X, Y as bytes; many mice add a wheel byte */
void
mouse_boot_layout (struct mouse_state *mouse)
{
	static const struct bit_field BOOT_X = { 1, 0, 1, 8, 8 };
	static const struct bit_field BOOT_Y = { 1, 0, 1, 16, 8 };
	static const struct bit_field BOOT_WHEEL = { 1, 0, 1, 24, 8 };

	memset (&mouse->pan, 0, sizeof (mouse->pan));

	mouse->has_buttons = 1;
	mouse->buttons.report_id = 0;
	mouse->buttons.offset = 0;
	mouse->buttons.count = 5;
	mouse->buttons.first_usage = 1;
	mouse->x = BOOT_X;
	mouse->y = BOOT_Y;
	mouse->wheel = BOOT_WHEEL;
}


static long
make_factor (short speed, short accel)
{
	return ((long) speed * accel * SCALE_ONE + PERCENT_SQUARED / 2) / PERCENT_SQUARED;
}


void
mouse_start (struct hid_slot *slot)
{
	struct mouse_state *mouse = &slot->mouse;

	factor_x = make_factor (config.mouse_speed_x, 100);
	factor_y = make_factor (config.mouse_speed_y, 100);
	factor_accel_x = make_factor (config.mouse_speed_x, config.accel_percent);
	factor_accel_y = make_factor (config.mouse_speed_y, config.accel_percent);

	mouse->remainder_x = 0;
	mouse->remainder_y = 0;
	mouse->pending_x = 0;
	mouse->pending_y = 0;
	mouse->pending_wheel = 0;
	mouse->pending_pan = 0;
	mouse->usb_buttons = 0;
	mouse->double_click_ticks = 0;
	button_contributions[slot->index] = 0;
}


/*
 * --- Output to TOS --------------------------------------------------------
 */

static void
send_mouse_packet (unsigned char header, long delta_x, long delta_y)
{
	struct timing_mark mark;
	long chunk_x;
	long chunk_y;

	/* Split large movements into several packets rather than clipping them */
	do
	{
		chunk_x = delta_x;
		if (chunk_x > MAX_PACKET_DELTA)
			chunk_x = MAX_PACKET_DELTA;
		else if (chunk_x < -MAX_PACKET_DELTA)
			chunk_x = -MAX_PACKET_DELTA;

		chunk_y = delta_y;
		if (chunk_y > MAX_PACKET_DELTA)
			chunk_y = MAX_PACKET_DELTA;
		else if (chunk_y < -MAX_PACKET_DELTA)
			chunk_y = -MAX_PACKET_DELTA;

		mouse_packet[0] = header;
		mouse_packet[1] = (char) chunk_x;
		mouse_packet[2] = (char) chunk_y;

		if (config.stats)
		{
			timing_start (&mark);
			send_packet (kbd_vectors->mousevec, mouse_packet, mouse_packet + 3);
			hid_tos_counts += timing_elapsed (&mark);
		}
		else
		{
			send_packet (kbd_vectors->mousevec, mouse_packet, mouse_packet + 3);
		}

		delta_x -= chunk_x;
		delta_y -= chunk_y;
	}
	while (delta_x != 0 || delta_y != 0);
}


/* IKBD button bits this mouse is holding (without the header) */
static unsigned char
compute_own_buttons (struct mouse_state *mouse)
{
	unsigned char usb_buttons = mouse->usb_buttons;
	unsigned char buttons = 0;
	unsigned char left = 0;
	unsigned char right = 0;
	short index;

	if (usb_buttons & USB_LEFT_BUTTON)
		left = 1;
	if (usb_buttons & USB_RIGHT_BUTTON)
		right = 1;

	if (config.swap_buttons)
	{
		unsigned char swap = left;

		left = right;
		right = swap;
	}

	for (index = 0; index < MAX_EXTRA_BUTTONS; index++)
	{
		if (!(usb_buttons & (USB_EXTRA_BUTTON << index)))
			continue;

		if (config.button_action[index] == ACTION_LEFT)
			left = 1;
		else if (config.button_action[index] == ACTION_RIGHT)
			right = 1;
	}

	/* Double click: down, up, down for CLICK_TICKS each, then up */
	if (mouse->double_click_ticks > 2 * CLICK_TICKS
		|| (mouse->double_click_ticks > 0 && mouse->double_click_ticks <= CLICK_TICKS))
		left = 1;

	if (left)
		buttons |= IKBD_LEFT_BUTTON;
	if (right)
		buttons |= IKBD_RIGHT_BUTTON;

	return buttons;
}


/*
 * Record this mouse's buttons and send a packet if the combined button
 * state of all mice changed or there is movement.
 */
static void
update_mouse (struct hid_slot *slot, long delta_x, long delta_y)
{
	unsigned char header = IKBD_MOUSE_HEADER;
	short index;

	button_contributions[slot->index] = compute_own_buttons (&slot->mouse);

	for (index = 0; index < MAX_SLOTS; index++)
		header |= button_contributions[index];

	if (header != sent_header || delta_x != 0 || delta_y != 0)
	{
		send_mouse_packet (header, delta_x, delta_y);
		sent_header = header;
	}
}


/* Fire key presses/releases and double clicks for buttons 3-5 */
static void
handle_extra_button_edges (struct mouse_state *mouse, unsigned char new_buttons)
{
	unsigned char changed = new_buttons ^ mouse->usb_buttons;
	unsigned char mask;
	unsigned short action;
	short index;

	for (index = 0; index < MAX_EXTRA_BUTTONS; index++)
	{
		mask = USB_EXTRA_BUTTON << index;
		if (!(changed & mask))
			continue;

		action = config.button_action[index];

		if (action == ACTION_DOUBLE_CLICK)
		{
			if (new_buttons & mask)
				mouse->double_click_ticks = DOUBLE_CLICK_TICKS;
		}
		else if (action < ACTION_BASE)
		{
			if (new_buttons & mask)
				hid_keyspec_press (action);
			else
				hid_keyspec_release (action);
		}
	}
}


/*
 * Scale a raw delta by a fixed-point factor (see SCALE_SHIFT), keeping
 * the fractional part so slow movements still add up to whole pixels.
 */
static long
scale_axis (long delta, long *remainder, long factor)
{
	long sum = *remainder;
	long scaled;

	if (delta > MAX_RAW_DELTA)
		delta = MAX_RAW_DELTA;
	else if (delta < -MAX_RAW_DELTA)
		delta = -MAX_RAW_DELTA;

	/* Drop leftover fraction when the direction reverses, so it feels crisp */
	if ((delta < 0 && sum > 0) || (delta > 0 && sum < 0))
		sum = 0;

	if (factor <= 0x7fff)
		sum += multiply_16 ((short) delta, (short) factor);
	else
		sum += delta * factor;

	/* Whole pixels, rounding towards zero like a division would */
	if (sum >= 0)
		scaled = sum >> SCALE_SHIFT;
	else
		scaled = -((-sum) >> SCALE_SHIFT);

	*remainder = sum - (scaled << SCALE_SHIFT);
	return scaled;
}


static long
absolute_value (long value)
{
	if (value < 0)
		return -value;

	return value;
}


static void
send_wheel (long amount, unsigned short positive_key, unsigned short negative_key)
{
	unsigned short key = positive_key;
	long taps = amount;

	if (amount == 0)
		return;

	if (amount < 0)
	{
		key = negative_key;
		taps = -amount;
	}

	if (key == KEYSPEC_NONE)
		return;

	if (taps > MAX_WHEEL_TAPS)
		taps = MAX_WHEEL_TAPS;
	taps = multiply_16 ((short) taps, config.wheel_lines);
	if (taps > MAX_WHEEL_TAPS)
		taps = MAX_WHEEL_TAPS;

	while (taps-- > 0)
		hid_keyspec_tap (key);
}


/*
 * --- Reports --------------------------------------------------------------
 */

static unsigned char
read_buttons (struct mouse_state *mouse, const unsigned char *data, long length)
{
	unsigned char buttons = 0;
	unsigned short button;
	short index;

	/* Usual layout: buttons 1-8 start on a byte boundary */
	if ((mouse->buttons.offset & 7) == 0 && mouse->buttons.first_usage == 1 && mouse->buttons.count <= 8)
	{
		long byte = mouse->buttons.offset >> 3;

		if (byte >= length)
			return 0;
		if (mouse->buttons.count == 8)
			return data[byte];
		return data[byte] & ((1 << mouse->buttons.count) - 1);
	}

	for (index = 0; index < mouse->buttons.count; index++)
	{
		button = mouse->buttons.first_usage + index;
		if (button < 1 || button > MAX_BUTTONS)
			continue;

		if (hid_get_bit (data, length, mouse->buttons.offset + index))
			buttons |= 1 << (button - 1);
	}

	return buttons;
}


/* Send movement collected so far, so a button change lands in the right place */
static void
flush_movement (struct hid_slot *slot)
{
	struct mouse_state *mouse = &slot->mouse;

	update_mouse (slot, mouse->pending_x, mouse->pending_y);
	mouse->pending_x = 0;
	mouse->pending_y = 0;
}


/* Decode one report; movement is collected and sent by mouse_flush() */
void
mouse_process (struct hid_slot *slot, unsigned char report_id, const unsigned char *data, long length)
{
	struct mouse_state *mouse = &slot->mouse;
	unsigned char buttons;
	short accelerated = 0;
	long delta_x = 0;
	long delta_y = 0;

	if (mouse->has_buttons && mouse->buttons.report_id == report_id)
	{
		buttons = read_buttons (mouse, data, length);
		if (buttons != mouse->usb_buttons)
		{
			flush_movement (slot);
			handle_extra_button_edges (mouse, buttons);
			mouse->usb_buttons = buttons;
			update_mouse (slot, 0, 0);
		}
	}

	if (mouse->x.report_id == report_id)
		delta_x = hid_get_field (data, length, &mouse->x);
	if (mouse->y.report_id == report_id)
		delta_y = hid_get_field (data, length, &mouse->y);
	if (mouse->wheel.present && mouse->wheel.report_id == report_id)
		mouse->pending_wheel += hid_get_field (data, length, &mouse->wheel);
	if (mouse->pan.present && mouse->pan.report_id == report_id)
		mouse->pending_pan += hid_get_field (data, length, &mouse->pan);

	if (delta_x == 0 && delta_y == 0)
		return;

	if (config.invert_x)
		delta_x = -delta_x;
	if (config.invert_y)
		delta_y = -delta_y;

	if (config.accel_threshold > 0)
	{
		long magnitude = absolute_value (delta_x);

		if (absolute_value (delta_y) > magnitude)
			magnitude = absolute_value (delta_y);

		if (magnitude > config.accel_threshold)
			accelerated = 1;
	}

	if (accelerated)
	{
		mouse->pending_x += scale_axis (delta_x, &mouse->remainder_x, factor_accel_x);
		mouse->pending_y += scale_axis (delta_y, &mouse->remainder_y, factor_accel_y);
	}
	else
	{
		mouse->pending_x += scale_axis (delta_x, &mouse->remainder_x, factor_x);
		mouse->pending_y += scale_axis (delta_y, &mouse->remainder_y, factor_y);
	}
}


/* Called once per poll, after the report was processed */
void
mouse_flush (struct hid_slot *slot)
{
	struct mouse_state *mouse = &slot->mouse;
	long wheel = mouse->pending_wheel;
	long pan = mouse->pending_pan;

	/* Button changes were sent straight away; only movement can be waiting */
	if (mouse->pending_x != 0 || mouse->pending_y != 0)
		flush_movement (slot);

	if (wheel != 0)
	{
		mouse->pending_wheel = 0;
		send_wheel (wheel, config.wheel_up, config.wheel_down);
	}
	if (pan != 0)
	{
		mouse->pending_pan = 0;
		send_wheel (pan, config.wheel_right, config.wheel_left);
	}
}


/* Called once per poll before reading: advances a generated double click */
void
mouse_tick (struct hid_slot *slot, short elapsed_ticks)
{
	struct mouse_state *mouse = &slot->mouse;

	if (mouse->double_click_ticks <= 0)
		return;

	mouse->double_click_ticks -= elapsed_ticks;
	if (mouse->double_click_ticks < 0)
		mouse->double_click_ticks = 0;
	update_mouse (slot, 0, 0);
}


/* Release everything this mouse was holding so nothing gets stuck */
void
mouse_disconnect (struct hid_slot *slot)
{
	struct mouse_state *mouse = &slot->mouse;
	short index;

	for (index = 0; index < MAX_EXTRA_BUTTONS; index++)
	{
		if (mouse->usb_buttons & (USB_EXTRA_BUTTON << index))
			hid_keyspec_release (config.button_action[index]);
	}

	mouse->usb_buttons = 0;
	mouse->double_click_ticks = 0;
	mouse->pending_x = 0;
	mouse->pending_y = 0;

	update_mouse (slot, 0, 0);
}
