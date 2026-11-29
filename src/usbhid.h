/*
 * USBHID - combined USB mouse/keyboard class driver for TOS
 *
 * Builds against the FreeMiNT USB stack (usb.prg + netusbee.prg).
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See COPYING.GPL for details.
 */

#ifndef _USBHID_H
#define _USBHID_H

#include "global.h"
#include "usb.h"
#include "usb_api.h"

#include <mint/struct_iorec.h>
#include <mint/struct_kbdvbase.h>

#include "usbstat.h"

#define USBHID_VERSION		"0.16"

#define MAX_SLOTS			HID_STATS_SLOTS
#define REPORT_BUFFER_SIZE	64

/*
 * Key specs (config values for buttons, wheel and key mappings) are
 * packed into an unsigned short:
 *   bits 0-6   Atari scancode (0 = nothing)
 *   bit  8     hold Shift while sending
 *   bit  9     hold Control while sending
 *   bit  10    hold Alternate while sending
 * Values >= ACTION_BASE are mouse actions instead of keys.
 */
#define KEYSPEC_NONE		0x0000
#define KEYSPEC_SCANCODE	0x007f
#define KEYSPEC_SHIFT		0x0100
#define KEYSPEC_CONTROL		0x0200
#define KEYSPEC_ALTERNATE	0x0400

#define ACTION_BASE			0xf000
#define ACTION_LEFT			0xf001
#define ACTION_RIGHT		0xf002
#define ACTION_DOUBLE_CLICK	0xf003

#define SCANCODE_CONTROL	0x1d
#define SCANCODE_SHIFT		0x2a
#define SCANCODE_ALTERNATE	0x38
#define SCANCODE_RELEASE	0x80

#define MAX_EXTRA_BUTTONS	3	/* USB buttons 3, 4 and 5 */

#define TIMER_TICKS_PER_SECOND	200		/* Timer C rate; the driver runs on every tick */
#define KEYMAP_SIZE			256	/* HID keyboard usages 0x00-0xff */

struct hid_config
{
	short mouse_speed_x;		/* percent */
	short mouse_speed_y;		/* percent */
	short accel_threshold;		/* raw counts per poll, 0 = off */
	short accel_percent;		/* multiplier above threshold */
	short invert_x;
	short invert_y;
	short swap_buttons;
	unsigned short button_action[MAX_EXTRA_BUTTONS];
	unsigned short wheel_up;
	unsigned short wheel_down;
	unsigned short wheel_left;
	unsigned short wheel_right;
	short wheel_lines;
	short mouse_poll_rate;		/* polls per second */
	short keyboard_poll_rate;	/* polls per second */
	short idle_delay_ms;		/* quiet time before a device is polled less often */
	short mouse_idle_poll_rate;	/* polls per second for a quiet mouse */
	short keyboard_idle_poll_rate;	/* polls per second for a quiet keyboard */
	short unused_poll_rate;		/* polls per second for interfaces that never sent data */
	unsigned short key_map[KEYMAP_SIZE];	/* HID usage -> key spec */
	short stats;				/* keep the statistics USBSTAT.TOS shows */
	short allow_interrupts;		/* let higher MFP interrupts in during USB transfers */
	short quiet;
	short debug;
};

/* HID usage pages and usages used by the drivers */
#define PAGE_DESKTOP		0x01
#define PAGE_KEYBOARD		0x07
#define PAGE_LED			0x08
#define PAGE_BUTTON			0x09
#define PAGE_CONSUMER		0x0c

#define USAGE_POINTER		0x01
#define USAGE_MOUSE			0x02
#define USAGE_KEYBOARD		0x06
#define USAGE_KEYPAD		0x07
#define USAGE_X				0x30
#define USAGE_Y				0x31
#define USAGE_WHEEL			0x38
#define USAGE_AC_PAN		0x238
#define USAGE_LED_CAPS_LOCK	0x02

/*
 * --- Report descriptor parser (hiddesc.c) ---------------------------------
 */

#define HID_FIELD_CONSTANT	0x01
#define HID_FIELD_VARIABLE	0x02
#define HID_FIELD_RELATIVE	0x04

#define HID_MAX_USAGES		16
#define HID_MAX_REPORT_IDS	16

enum hid_field_kind
{
	HID_FIELD_INPUT = 0,
	HID_FIELD_OUTPUT
};

/* One Input or Output main item, with the state in effect when it was found */
struct hid_field
{
	short kind;
	unsigned char report_id;		/* 0 = device doesn't use report IDs */
	unsigned short offset;			/* in bits, after the report ID byte */
	unsigned short size;			/* bits per element */
	unsigned short count;			/* number of elements */
	unsigned short flags;
	long logical_min;
	long logical_max;
	unsigned short usage_pages[HID_MAX_USAGES];
	unsigned short usages[HID_MAX_USAGES];
	short usage_count;				/* explicit Usage items */
	short has_range;				/* Usage Minimum/Maximum given */
	unsigned short range_page;
	unsigned short usage_min;
	unsigned short usage_max;
	unsigned short app_page;		/* enclosing application collection */
	unsigned short app_usage;
};

struct hid_report_sizes
{
	short uses_report_ids;
	short count;
	unsigned char ids[HID_MAX_REPORT_IDS];
	unsigned short input_bits[HID_MAX_REPORT_IDS];
	unsigned short output_bits[HID_MAX_REPORT_IDS];
};

typedef void (*hid_field_callback) (const struct hid_field *field, void *context);

/*
 * --- Decoded layouts ------------------------------------------------------
 */

/* A single value somewhere in a report */
struct bit_field
{
	short present;
	unsigned char report_id;
	unsigned char is_signed;
	unsigned short offset;
	unsigned short size;
};

/* A run of 1-bit fields, one per consecutive usage (buttons, key bitmaps) */
struct bit_range
{
	unsigned char report_id;
	unsigned short offset;
	unsigned short count;
	unsigned short first_usage;
};

/* An array of usage indexes (the classic "up to 6 keys" list) */
struct key_array
{
	unsigned char report_id;
	unsigned short offset;
	unsigned short size;
	unsigned short count;
	long logical_min;
	long logical_max;
	unsigned short usage_min;
};

#define MAX_KEY_RANGES		4
#define MAX_KEY_ARRAYS		2
#define KEY_BITMAP_BYTES	32		/* one bit per HID keyboard usage */

struct mouse_state
{
	short is_mosart;			/* MosArt wireless chipset, needs a retry */
	short has_buttons;
	struct bit_range buttons;
	struct bit_field x;
	struct bit_field y;
	struct bit_field wheel;
	struct bit_field pan;
	long remainder_x;			/* sub-pixel accumulators for speed scaling */
	long remainder_y;
	long pending_x;				/* scaled movement not yet sent to TOS */
	long pending_y;
	long pending_wheel;
	long pending_pan;
	unsigned char usb_buttons;	/* last raw USB button state */
	short double_click_ticks;	/* time left in a generated double click */
};

struct keyboard_state
{
	unsigned char interface_id;
	short range_count;
	short array_count;
	struct bit_range ranges[MAX_KEY_RANGES];
	struct key_array arrays[MAX_KEY_ARRAYS];
	unsigned char down[KEY_BITMAP_BYTES];	/* usages currently held */
	short any_down;				/* something in down[] is set */
	short has_led;
	struct bit_field caps_led;
	unsigned short led_report_length;	/* bytes, including report ID */
	short led_state;			/* Caps Lock LED, -1 = unknown */
	short led_countdown;
};

enum slot_type
{
	SLOT_FREE = 0,
	SLOT_ACTIVE
};

struct hid_slot
{
	volatile short type;
	volatile short disconnect_pending;	/* cleanup is done by the timer tick */
	short index;
	short has_mouse;
	short has_keyboard;
	short report_mode;			/* 1 = decoded from the report descriptor, 0 = boot protocol */
	short uses_report_ids;
	struct usb_device *device;
	unsigned short interface_number;
	unsigned char interface_id;
	unsigned long pipe;
	unsigned short packet_size;	/* bytes requested per read */
	short poll_countdown;		/* timer ticks until the next poll */
	short poll_interval;		/* timer ticks between polls */
	short idle_ticks;			/* timer ticks since the device last sent data */
	short has_sent;				/* the device has sent data since it was attached */
	short is_extra;				/* not the device's first claimed interface */
	unsigned char report[REPORT_BUFFER_SIZE];
	struct mouse_state mouse;
	struct keyboard_state keyboard;
};

extern struct usb_module_api *api;
extern struct hid_config config;
extern KBDVEC *kbd_vectors;
extern volatile unsigned char *kbshift;

/* Time measurement with the MFP Timer C counter (usbhid.c) */
struct timing_mark
{
	unsigned char count;
	unsigned char pending;
};

extern unsigned long hid_tos_counts;	/* time spent in TOS callbacks */

/* usbhid.c */
void timing_start (struct timing_mark *mark);
unsigned short timing_elapsed (const struct timing_mark *mark);
unsigned short hid_open_interrupts (void);
void hid_close_interrupts (unsigned short saved_sr);
void hid_keyspec_press (unsigned short keyspec);
void hid_keyspec_release (unsigned short keyspec);
void hid_keyspec_tap (unsigned short keyspec);
long hid_fetch_report_descriptor (struct usb_device *device, unsigned short interface_number, unsigned char **descriptor);
long hid_find_interrupt_in (struct usb_interface *interface, unsigned char *endpoint);
long hid_read_report (struct hid_slot *slot);

unsigned long hid_get_bits (const unsigned char *data, long length, unsigned short offset, unsigned short size);
long hid_get_field (const unsigned char *data, long length, const struct bit_field *field);
short hid_get_bit (const unsigned char *data, long length, unsigned short offset);

/* hiddesc.c */
short hid_parse_descriptor (const unsigned char *descriptor, long length, hid_field_callback callback,
							void *context, struct hid_report_sizes *sizes);
unsigned short hid_field_usage (const struct hid_field *field, short element, unsigned short *page);
unsigned short hid_report_bytes (const struct hid_report_sizes *sizes, unsigned char report_id, short output);

/* config.c */
void config_set_defaults (void);
void config_load (void);

/* mouse.c */
void mouse_layout_field (struct mouse_state *mouse, const struct hid_field *field);
short mouse_layout_valid (struct mouse_state *mouse);
void mouse_boot_layout (struct mouse_state *mouse);
void mouse_start (struct hid_slot *slot);
void mouse_tick (struct hid_slot *slot, short elapsed_ticks);
void mouse_process (struct hid_slot *slot, unsigned char report_id, const unsigned char *data, long length);
void mouse_flush (struct hid_slot *slot);
void mouse_disconnect (struct hid_slot *slot);

/* keyboard.c */
void keyboard_default_map (unsigned short *key_map);
void keyboard_layout_field (struct keyboard_state *keyboard, const struct hid_field *field);
short keyboard_layout_valid (struct keyboard_state *keyboard);
void keyboard_boot_layout (struct keyboard_state *keyboard);
void keyboard_start (struct hid_slot *slot, const struct hid_report_sizes *sizes);
void keyboard_tick (struct hid_slot *slot);
void keyboard_process (struct hid_slot *slot, unsigned char report_id, const unsigned char *data, long length);
void keyboard_disconnect (struct hid_slot *slot);

/* usbhid_int.S */
void _cdecl send_packet (long function, char *buffer, char *buffer_end);
void _cdecl send_data (long function, IOREC_T *iorec, long data);

#endif /* _USBHID_H */
