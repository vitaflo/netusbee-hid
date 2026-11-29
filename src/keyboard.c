/*
 * USBHID - combined USB mouse/keyboard class driver for TOS
 *
 * Keyboard handling: layout from the report descriptor (key arrays and
 * N-key rollover bitmaps) or boot protocol, US key map with config
 * overrides, Caps Lock LED sync.
 *
 * Based on the FreeMiNT USB keyboard driver by Christian Zietz.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See COPYING.GPL for details.
 */

#include "usbhid.h"

#define USAGE_ERROR_FIRST		0x01	/* 0x01-0x03 are HID error codes, not keys */
#define USAGE_ERROR_LAST		0x03
#define USAGE_FIRST_MODIFIER	0xe0	/* left control; 8 modifiers follow */
#define MAX_USAGE				0xff
#define MAX_ARRAY_ELEMENT_BITS	16
#define MAX_LED_REPORT			8

#define KBSHIFT_CAPS_LOCK		0x10
/* Counted in keyboard polls, not timer ticks: at 50 polls a second, 5 is 100 ms */
#define LED_CHECK_TICKS			5		/* polls between Caps Lock state checks */
#define LED_RETRY_TICKS			50		/* polls to wait after a failed LED write */

#define KEY_IS_DOWN(map, usage)		((map)[(usage) >> 3] & (1 << ((usage) & 7)))
#define KEY_SET(map, usage)			((map)[(usage) >> 3] |= (1 << ((usage) & 7)))
#define KEY_CLEAR(map, usage)		((map)[(usage) >> 3] &= ~(1 << ((usage) & 7)))

struct key_mapping
{
	unsigned char usage;
	unsigned short keyspec;
};

/*
 * Default US layout: HID usage -> Atari scancode (plus held modifiers).
 * Keys missing from the Atari keyboard map to their closest equivalent.
 */
static const struct key_mapping DEFAULT_KEY_MAP[] = {
	{ 0x04, 0x1e },	/* A */
	{ 0x05, 0x30 },	/* B */
	{ 0x06, 0x2e },	/* C */
	{ 0x07, 0x20 },	/* D */
	{ 0x08, 0x12 },	/* E */
	{ 0x09, 0x21 },	/* F */
	{ 0x0a, 0x22 },	/* G */
	{ 0x0b, 0x23 },	/* H */
	{ 0x0c, 0x17 },	/* I */
	{ 0x0d, 0x24 },	/* J */
	{ 0x0e, 0x25 },	/* K */
	{ 0x0f, 0x26 },	/* L */
	{ 0x10, 0x32 },	/* M */
	{ 0x11, 0x31 },	/* N */
	{ 0x12, 0x18 },	/* O */
	{ 0x13, 0x19 },	/* P */
	{ 0x14, 0x10 },	/* Q */
	{ 0x15, 0x13 },	/* R */
	{ 0x16, 0x1f },	/* S */
	{ 0x17, 0x14 },	/* T */
	{ 0x18, 0x16 },	/* U */
	{ 0x19, 0x2f },	/* V */
	{ 0x1a, 0x11 },	/* W */
	{ 0x1b, 0x2d },	/* X */
	{ 0x1c, 0x15 },	/* Y */
	{ 0x1d, 0x2c },	/* Z */
	{ 0x1e, 0x02 },	/* 1 */
	{ 0x1f, 0x03 },	/* 2 */
	{ 0x20, 0x04 },	/* 3 */
	{ 0x21, 0x05 },	/* 4 */
	{ 0x22, 0x06 },	/* 5 */
	{ 0x23, 0x07 },	/* 6 */
	{ 0x24, 0x08 },	/* 7 */
	{ 0x25, 0x09 },	/* 8 */
	{ 0x26, 0x0a },	/* 9 */
	{ 0x27, 0x0b },	/* 0 */
	{ 0x28, 0x1c },	/* Return */
	{ 0x29, 0x01 },	/* Esc */
	{ 0x2a, 0x0e },	/* Backspace */
	{ 0x2b, 0x0f },	/* Tab */
	{ 0x2c, 0x39 },	/* Space */
	{ 0x2d, 0x0c },	/* - _ */
	{ 0x2e, 0x0d },	/* = + */
	{ 0x2f, 0x1a },	/* [ { */
	{ 0x30, 0x1b },	/* ] } */
	{ 0x31, 0x2b },	/* \ | */
	{ 0x32, 0x2b },	/* non-US # ~ */
	{ 0x33, 0x27 },	/* ; : */
	{ 0x34, 0x28 },	/* ' " */
	{ 0x35, 0x29 },	/* ` ~ */
	{ 0x36, 0x33 },	/* , < */
	{ 0x37, 0x34 },	/* . > */
	{ 0x38, 0x35 },	/* / ? */
	{ 0x39, 0x3a },	/* Caps Lock */
	{ 0x3a, 0x3b },	/* F1 */
	{ 0x3b, 0x3c },	/* F2 */
	{ 0x3c, 0x3d },	/* F3 */
	{ 0x3d, 0x3e },	/* F4 */
	{ 0x3e, 0x3f },	/* F5 */
	{ 0x3f, 0x40 },	/* F6 */
	{ 0x40, 0x41 },	/* F7 */
	{ 0x41, 0x42 },	/* F8 */
	{ 0x42, 0x43 },	/* F9 */
	{ 0x43, 0x44 },	/* F10 */
	{ 0x44, 0x62 },	/* F11 -> Help */
	{ 0x45, 0x61 },	/* F12 -> Undo */
	{ 0x46, KEYSPEC_ALTERNATE | 0x62 },	/* Print Screen -> Alt+Help (hardcopy) */
	{ 0x47, 0x63 },	/* Scroll Lock -> keypad ( */
	{ 0x48, 0x64 },	/* Pause -> keypad ) */
	{ 0x49, 0x52 },	/* Insert */
	{ 0x4a, 0x47 },	/* Home -> Clr Home */
	{ 0x4b, KEYSPEC_SHIFT | 0x48 },	/* Page Up -> Shift+Up */
	{ 0x4c, 0x53 },	/* Delete */
	{ 0x4d, KEYSPEC_SHIFT | 0x47 },	/* End -> Shift+Clr Home */
	{ 0x4e, KEYSPEC_SHIFT | 0x50 },	/* Page Down -> Shift+Down */
	{ 0x4f, 0x4d },	/* Right */
	{ 0x50, 0x4b },	/* Left */
	{ 0x51, 0x50 },	/* Down */
	{ 0x52, 0x48 },	/* Up */
	{ 0x54, 0x65 },	/* keypad / */
	{ 0x55, 0x66 },	/* keypad * */
	{ 0x56, 0x4a },	/* keypad - */
	{ 0x57, 0x4e },	/* keypad + */
	{ 0x58, 0x72 },	/* keypad Enter */
	{ 0x59, 0x6d },	/* keypad 1 */
	{ 0x5a, 0x6e },	/* keypad 2 */
	{ 0x5b, 0x6f },	/* keypad 3 */
	{ 0x5c, 0x6a },	/* keypad 4 */
	{ 0x5d, 0x6b },	/* keypad 5 */
	{ 0x5e, 0x6c },	/* keypad 6 */
	{ 0x5f, 0x67 },	/* keypad 7 */
	{ 0x60, 0x68 },	/* keypad 8 */
	{ 0x61, 0x69 },	/* keypad 9 */
	{ 0x62, 0x70 },	/* keypad 0 */
	{ 0x63, 0x71 },	/* keypad . */
	{ 0x64, 0x60 },	/* non-US \ | (ISO key left of Z) */
	{ 0xe0, 0x1d },	/* left Control */
	{ 0xe1, 0x2a },	/* left Shift */
	{ 0xe2, 0x38 },	/* left Alt */
	{ 0xe4, 0x1d },	/* right Control */
	{ 0xe5, 0x36 },	/* right Shift */
	{ 0xe6, 0x38 },	/* right Alt */
	{ 0x00, 0 }
};


void
keyboard_default_map (unsigned short *key_map)
{
	short index;

	memset (key_map, 0, KEYMAP_SIZE * sizeof (unsigned short));

	for (index = 0; DEFAULT_KEY_MAP[index].usage != 0; index++)
		key_map[DEFAULT_KEY_MAP[index].usage] = DEFAULT_KEY_MAP[index].keyspec;
}



/* New key state while decoding a report; only used from the timer tick */
static unsigned char new_down[KEY_BITMAP_BYTES];


/*
 * --- Layout ---------------------------------------------------------------
 */

static void
add_led_field (struct keyboard_state *keyboard, const struct hid_field *field)
{
	unsigned short page;
	unsigned short usage;
	short element;

	if (keyboard->has_led || !(field->flags & HID_FIELD_VARIABLE))
		return;

	for (element = 0; element < field->count && element < 32; element++)
	{
		usage = hid_field_usage (field, element, &page);
		if (page != PAGE_LED || usage != USAGE_LED_CAPS_LOCK)
			continue;

		keyboard->has_led = 1;
		keyboard->caps_led.present = 1;
		keyboard->caps_led.report_id = field->report_id;
		keyboard->caps_led.is_signed = 0;
		keyboard->caps_led.offset = field->offset + element * field->size;
		keyboard->caps_led.size = field->size;
		return;
	}
}


/* Called by the descriptor parser for every input and output field */
void
keyboard_layout_field (struct keyboard_state *keyboard, const struct hid_field *field)
{
	unsigned short page;
	unsigned short usage;
	unsigned short count;

	if (field->app_page != PAGE_DESKTOP)
		return;
	if (field->app_usage != USAGE_KEYBOARD && field->app_usage != USAGE_KEYPAD)
		return;

	if (field->kind == HID_FIELD_OUTPUT)
	{
		add_led_field (keyboard, field);
		return;
	}

	usage = hid_field_usage (field, 0, &page);
	if (page != PAGE_KEYBOARD)
		return;

	if (field->flags & HID_FIELD_VARIABLE)
	{
		/* One bit per key: the modifier byte, or a whole N-key rollover bitmap */
		struct bit_range *range;

		if (field->size != 1 || keyboard->range_count >= MAX_KEY_RANGES)
			return;

		count = field->count;
		if ((unsigned long) usage + count > MAX_USAGE + 1)
			count = MAX_USAGE + 1 - usage;

		range = &keyboard->ranges[keyboard->range_count++];
		range->report_id = field->report_id;
		range->offset = field->offset;
		range->count = count;
		range->first_usage = usage;
	}
	else
	{
		/* Array: each element holds the index of a pressed key */
		struct key_array *array;

		if (field->size > MAX_ARRAY_ELEMENT_BITS || keyboard->array_count >= MAX_KEY_ARRAYS)
			return;

		array = &keyboard->arrays[keyboard->array_count++];
		array->report_id = field->report_id;
		array->offset = field->offset;
		array->size = field->size;
		array->count = field->count;
		array->logical_min = field->logical_min;
		array->logical_max = field->logical_max;
		array->usage_min = usage;
	}
}


/* Usable if there is a key array or a bitmap covering more than the modifiers */
short
keyboard_layout_valid (struct keyboard_state *keyboard)
{
	short index;

	if (keyboard->array_count > 0)
		return 1;

	for (index = 0; index < keyboard->range_count; index++)
	{
		if (keyboard->ranges[index].first_usage < USAGE_FIRST_MODIFIER)
			return 1;
	}

	return 0;
}


/* Boot protocol: modifier byte, reserved byte, six key indexes, 5 LED bits out */
void
keyboard_boot_layout (struct keyboard_state *keyboard)
{
	keyboard->range_count = 1;
	keyboard->ranges[0].report_id = 0;
	keyboard->ranges[0].offset = 0;
	keyboard->ranges[0].count = 8;
	keyboard->ranges[0].first_usage = USAGE_FIRST_MODIFIER;

	keyboard->array_count = 1;
	keyboard->arrays[0].report_id = 0;
	keyboard->arrays[0].offset = 16;
	keyboard->arrays[0].size = 8;
	keyboard->arrays[0].count = 6;
	keyboard->arrays[0].logical_min = 0;
	keyboard->arrays[0].logical_max = MAX_USAGE;
	keyboard->arrays[0].usage_min = 0;

	keyboard->has_led = 1;
	keyboard->caps_led.present = 1;
	keyboard->caps_led.report_id = 0;
	keyboard->caps_led.is_signed = 0;
	keyboard->caps_led.offset = 1;
	keyboard->caps_led.size = 1;
}


/* sizes is NULL for boot protocol */
void
keyboard_start (struct hid_slot *slot, const struct hid_report_sizes *sizes)
{
	struct keyboard_state *keyboard = &slot->keyboard;

	memset (keyboard->down, 0, sizeof (keyboard->down));
	keyboard->any_down = 0;
	keyboard->interface_id = slot->interface_id;
	keyboard->led_state = -1;
	keyboard->led_countdown = 1;
	keyboard->led_report_length = 1;

	if (keyboard->has_led && sizes != NULL)
	{
		keyboard->led_report_length = hid_report_bytes (sizes, keyboard->caps_led.report_id, 1);
		if (keyboard->led_report_length == 0 || keyboard->led_report_length > MAX_LED_REPORT)
			keyboard->has_led = 0;
	}
}


/*
 * --- Caps Lock LED --------------------------------------------------------
 */

static void
set_caps_led (struct hid_slot *slot, short on)
{
	struct keyboard_state *keyboard = &slot->keyboard;
	static unsigned char led_report[MAX_LED_REPORT];
	unsigned char *bits = led_report;
	unsigned short offset = keyboard->caps_led.offset;
	unsigned short saved_sr;
	long result;

	memset (led_report, 0, sizeof (led_report));

	if (slot->uses_report_ids)
	{
		led_report[0] = keyboard->caps_led.report_id;
		bits++;
	}

	if (on)
		bits[offset >> 3] |= 1 << (offset & 7);

	saved_sr = hid_open_interrupts ();
	result = usb_control_msg (slot->device, usb_sndctrlpipe (slot->device, 0),
							  USB_REQ_SET_REPORT, USB_TYPE_CLASS | USB_RECIP_INTERFACE,
							  0x0200 | keyboard->caps_led.report_id, keyboard->interface_id,
							  led_report, keyboard->led_report_length, USB_CNTL_TIMEOUT * 5);
	hid_close_interrupts (saved_sr);

	if (result < 0)
	{
		/* Retry later; keyboards without LEDs then cost one attempt every 50 polls */
		keyboard->led_countdown = LED_RETRY_TICKS;
		return;
	}

	keyboard->led_state = on;
}


/* Called once per poll: keep the Caps Lock LED in step with TOS */
void
keyboard_tick (struct hid_slot *slot)
{
	struct keyboard_state *keyboard = &slot->keyboard;
	short caps_on = 0;

	if (!keyboard->has_led || kbshift == NULL)
		return;

	if (--keyboard->led_countdown > 0)
		return;
	keyboard->led_countdown = LED_CHECK_TICKS;

	if (*kbshift & KBSHIFT_CAPS_LOCK)
		caps_on = 1;

	if (caps_on != keyboard->led_state)
		set_caps_led (slot, caps_on);
}


/*
 * --- Reports --------------------------------------------------------------
 */

static unsigned short
array_usage (const struct key_array *array, unsigned long value)
{
	long index = (long) value;
	unsigned long usage;

	if (index < array->logical_min || index > array->logical_max)
		return 0;

	usage = array->usage_min + (index - array->logical_min);
	if (usage > MAX_USAGE)
		return 0;

	return (unsigned short) usage;
}


static void
apply_array (const struct key_array *array, const unsigned char *data, long length)
{
	unsigned long last;
	unsigned short usage;
	unsigned short element;

	/* Every key this array can report is up unless listed */
	last = array->usage_min + (array->logical_max - array->logical_min);
	if (last > MAX_USAGE)
		last = MAX_USAGE;
	usage = array->usage_min;
	for (; usage <= last && (usage & 7) != 0; usage++)
		KEY_CLEAR (new_down, usage);
	for (; usage + 7 <= last; usage += 8)
		new_down[usage >> 3] = 0;
	for (; usage <= last; usage++)
		KEY_CLEAR (new_down, usage);

	for (element = 0; element < array->count; element++)
	{
		usage = array_usage (array, hid_get_bits (data, length, array->offset + element * array->size, array->size));
		if (usage > USAGE_ERROR_LAST)
			KEY_SET (new_down, usage);
	}
}


static short
array_has_error (const struct key_array *array, const unsigned char *data, long length)
{
	unsigned short usage;
	unsigned short element;

	for (element = 0; element < array->count; element++)
	{
		usage = array_usage (array, hid_get_bits (data, length, array->offset + element * array->size, array->size));
		if (usage >= USAGE_ERROR_FIRST && usage <= USAGE_ERROR_LAST)
			return 1;
	}

	return 0;
}


static void
apply_range (const struct bit_range *range, const unsigned char *data, long length)
{
	unsigned short index;
	unsigned short usage;

	for (index = 0; index < range->count; index++)
	{
		usage = range->first_usage + index;
		if (hid_get_bit (data, length, range->offset + index))
			KEY_SET (new_down, usage);
		else
			KEY_CLEAR (new_down, usage);
	}
}


#define MODIFIER_BYTE	(USAGE_FIRST_MODIFIER >> 3)	/* usages E0-E7 share one byte */


/* Press or release the keys whose bits are set in mask, for one byte of the key map */
static void
send_byte_changes (short byte, unsigned char mask, short press)
{
	unsigned short usage = byte << 3;

	for (; mask != 0; mask >>= 1, usage++)
	{
		if (!(mask & 1) || usage <= USAGE_ERROR_LAST)
			continue;

		if (press)
			hid_keyspec_press (config.key_map[usage]);
		else
			hid_keyspec_release (config.key_map[usage]);
	}
}


/*
 * Send the differences between two key states: releases before presses,
 * modifiers pressed before and released after the other keys, so
 * Shift+key in a single report comes out right. Only bytes that changed
 * are looked at, usually one or two per report.
 */
static void
send_changes (const unsigned char *old_down, const unsigned char *now_down)
{
	unsigned char released;
	unsigned char pressed;
	short byte;

	for (byte = 0; byte < KEY_BITMAP_BYTES; byte++)
	{
		released = old_down[byte] & ~now_down[byte];
		if (released && byte != MODIFIER_BYTE)
			send_byte_changes (byte, released, 0);
	}

	released = old_down[MODIFIER_BYTE] & ~now_down[MODIFIER_BYTE];
	if (released)
		send_byte_changes (MODIFIER_BYTE, released, 0);

	pressed = now_down[MODIFIER_BYTE] & ~old_down[MODIFIER_BYTE];
	if (pressed)
		send_byte_changes (MODIFIER_BYTE, pressed, 1);

	for (byte = 0; byte < KEY_BITMAP_BYTES; byte++)
	{
		pressed = now_down[byte] & ~old_down[byte];
		if (pressed && byte != MODIFIER_BYTE)
			send_byte_changes (byte, pressed, 1);
	}
}


/*
 * Decode one report. Only keys covered by fields of this report ID are
 * updated, so keyboards that split keys over several reports work.
 */
void
keyboard_process (struct hid_slot *slot, unsigned char report_id, const unsigned char *data, long length)
{
	struct keyboard_state *keyboard = &slot->keyboard;
	short relevant = 0;
	short rollover = 0;
	short index;

	for (index = 0; index < keyboard->array_count; index++)
	{
		if (keyboard->arrays[index].report_id == report_id)
		{
			relevant = 1;
			if (array_has_error (&keyboard->arrays[index], data, length))
				rollover = 1;
		}
	}
	for (index = 0; index < keyboard->range_count; index++)
	{
		if (keyboard->ranges[index].report_id == report_id)
			relevant = 1;
	}

	if (!relevant)
		return;

	memcpy (new_down, keyboard->down, KEY_BITMAP_BYTES);

	/* Too many keys held: the key list is invalid, keep the old keys */
	if (!rollover)
	{
		for (index = 0; index < keyboard->array_count; index++)
		{
			if (keyboard->arrays[index].report_id == report_id)
				apply_array (&keyboard->arrays[index], data, length);
		}
	}

	/* Bitmaps last, so the modifier byte is authoritative for modifiers */
	for (index = 0; index < keyboard->range_count; index++)
	{
		if (keyboard->ranges[index].report_id == report_id)
			apply_range (&keyboard->ranges[index], data, length);
	}

	send_changes (keyboard->down, new_down);
	memcpy (keyboard->down, new_down, KEY_BITMAP_BYTES);

	keyboard->any_down = 0;
	for (index = 0; index < KEY_BITMAP_BYTES; index++)
	{
		if (new_down[index])
		{
			keyboard->any_down = 1;
			break;
		}
	}
}


/* Release every key this keyboard was holding so nothing gets stuck */
void
keyboard_disconnect (struct hid_slot *slot)
{
	struct keyboard_state *keyboard = &slot->keyboard;

	memset (new_down, 0, KEY_BITMAP_BYTES);
	send_changes (keyboard->down, new_down);
	memset (keyboard->down, 0, KEY_BITMAP_BYTES);
	keyboard->any_down = 0;
}
