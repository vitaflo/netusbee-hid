/*
 * USBHID - combined USB mouse/keyboard class driver for TOS
 *
 * Core: registration with usb.prg, device slots, timer polling and
 * keyboard injection helpers.
 *
 * Based on the FreeMiNT USB mouse/keyboard drivers by Alan Hourihane,
 * Christian Zietz, Roger Burrows and Claude Labelle.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See COPYING.GPL for details.
 */

#include "usbhid.h"

#include <mint/sysvars.h>
#include "libkern/ikbd_poll.h"

#define MSG_BOOT \
	"\r\n\033p USBHID mouse/keyboard driver " USBHID_VERSION " \033q\r\n"

#define DESCRIPTOR_BUFFER_SIZE	1024
#define PROBE_ATTEMPTS			3

/* Results of probe_interface() */
#define PROBE_OK				0
#define PROBE_NOT_OURS			-1		/* not a keyboard or mouse */
#define PROBE_USB_ERROR			-2		/* a transfer failed; worth retrying */
#define PROTOCOL_ATTEMPTS		3
#define MAX_KEYBOARD_READS		4	/* per poll; queued key reports are drained */
#define MAX_MOUSE_READS			1	/* mice add up movement themselves; more reads only cost time */

/*
 * Each poll costs about 1.8 ms, even when the device has nothing new. A
 * device that has been quiet for IDLE_DELAY (nothing held down) is polled
 * at MOUSE_IDLE_POLL / KEYBOARD_IDLE_POLL until it sends data again. A
 * device's main interface also starts at that rate; its extra interfaces
 * start at UNUSED_POLL until they first send data.
 */
#define MS_PER_TICK				(1000 / TIMER_TICKS_PER_SECOND)

#define BOOT_PROTOCOL_KEYBOARD	1
#define BOOT_PROTOCOL_MOUSE		2
#define BOOT_KEYBOARD_REPORT	8
#define USB_VENDOR_MOSART		0x062a

extern unsigned long _PgmSize;
int isHddriverModule (void);	/* in entry.S */

/* in usbhid_int.S */
extern void (*old_timer_c) (void);
extern void interrupt_timer_c (void);

void hid_timer_tick (void);

struct usb_module_api *api;
KBDVEC *kbd_vectors;

static IOREC_T *keyboard_iorec;
static long ikbd_byte_handler;
volatile unsigned char *kbshift;
static struct hid_slot slots[MAX_SLOTS];

/* Activity counters, published through the 'UHID' cookie for USBSTAT.TOS */
static struct hid_stats stats;

/* Read by the Timer C handler in usbhid_int.S */
volatile short hid_active;			/* number of active slots */
volatile short hid_countdown = 1;	/* timer ticks until hid_timer_tick must run */
static short last_countdown = 1;	/* value hid_countdown was last set to */

/*
 * Synthetic key state: how many mappings currently hold each scancode,
 * and whether we sent the make code (a modifier already held on the
 * Atari keyboard is left alone).
 */
static unsigned char key_counts[128];
static unsigned char key_owned[128];

/*
 * Static so probing never calls Malloc(); hot-plug probes can run from
 * interrupt context, where GEMDOS is not safe to call.
 */
static unsigned char descriptor_buffer[DESCRIPTOR_BUFFER_SIZE];

static long hid_probe (struct usb_device *device, unsigned int interface_number);
static long hid_disconnect (struct usb_device *device);
static long hid_ioctl (struct uddif *uif, short command, long argument);

static char long_name[] = "USB HID mouse/keyboard driver\0";

static struct uddif hid_uif = {
	0,                          /* *next */
	USB_API_VERSION,            /* API */
	USB_DEVICE,                 /* class */
	long_name,                  /* lname */
	"usbhid",                   /* name */
	0,                          /* unit */
	0,                          /* flags */
	hid_probe,                  /* probe */
	hid_disconnect,             /* disconnect */
	0,                          /* resrvd1 */
	hid_ioctl,                  /* ioctl */
	0,                          /* resrvd2 */
};


/*
 * --- Keyboard injection ---------------------------------------------------
 *
 * Scancodes are fed to the same routine TOS uses for bytes coming from
 * the IKBD (the long stored just before the KBDVECS structure, TOS 2+),
 * so key repeat, Alt+arrow mouse emulation etc. behave exactly as with
 * the Atari keyboard.
 */

static void
hid_send_scancode (unsigned char scancode)
{
	struct timing_mark mark;

	if (!config.stats)
	{
		hid_open_tos_call ();
		send_data (ikbd_byte_handler, keyboard_iorec, scancode);
		hid_close_tos_call ();
		return;
	}

	timing_start (&mark);
	hid_open_tos_call ();
	send_data (ikbd_byte_handler, keyboard_iorec, scancode);
	hid_close_tos_call ();
	hid_tos_counts += timing_elapsed (&mark);
}


/* Kbshift() bit for a modifier scancode, 0 for other keys */
static unsigned char
modifier_bit (unsigned char scancode)
{
	if (scancode == 0x36)
		return 0x01;	/* right shift */
	if (scancode == SCANCODE_SHIFT)
		return 0x02;
	if (scancode == SCANCODE_CONTROL)
		return 0x04;
	if (scancode == SCANCODE_ALTERNATE)
		return 0x08;

	return 0;
}


/*
 * Reference-counted key press: several mappings (or devices) can hold the
 * same scancode and it's only released when the last one lets go.
 */
static void
hid_key_down (unsigned char scancode)
{
	unsigned char bit;

	scancode &= KEYSPEC_SCANCODE;
	if (scancode == 0 || key_counts[scancode] == 0xff)
		return;

	if (key_counts[scancode]++ > 0)
		return;

	bit = modifier_bit (scancode);
	if (bit && kbshift && (*kbshift & bit))
	{
		key_owned[scancode] = 0;
		return;
	}

	key_owned[scancode] = 1;
	hid_send_scancode (scancode);
}


static void
hid_key_up (unsigned char scancode)
{
	scancode &= KEYSPEC_SCANCODE;
	if (key_counts[scancode] == 0)
		return;

	if (--key_counts[scancode] > 0)
		return;

	if (key_owned[scancode])
		hid_send_scancode (scancode | SCANCODE_RELEASE);
	key_owned[scancode] = 0;
}


void
hid_keyspec_press (unsigned short keyspec)
{
	if (keyspec == KEYSPEC_NONE || keyspec >= ACTION_BASE)
		return;

	if (keyspec & KEYSPEC_CONTROL)
		hid_key_down (SCANCODE_CONTROL);
	if (keyspec & KEYSPEC_SHIFT)
		hid_key_down (SCANCODE_SHIFT);
	if (keyspec & KEYSPEC_ALTERNATE)
		hid_key_down (SCANCODE_ALTERNATE);

	hid_key_down (keyspec & KEYSPEC_SCANCODE);
}


void
hid_keyspec_release (unsigned short keyspec)
{
	if (keyspec == KEYSPEC_NONE || keyspec >= ACTION_BASE)
		return;

	hid_key_up (keyspec & KEYSPEC_SCANCODE);

	if (keyspec & KEYSPEC_ALTERNATE)
		hid_key_up (SCANCODE_ALTERNATE);
	if (keyspec & KEYSPEC_SHIFT)
		hid_key_up (SCANCODE_SHIFT);
	if (keyspec & KEYSPEC_CONTROL)
		hid_key_up (SCANCODE_CONTROL);
}


void
hid_keyspec_tap (unsigned short keyspec)
{
	hid_keyspec_press (keyspec);
	hid_keyspec_release (keyspec);
}


/*
 * --- Descriptor helpers ---------------------------------------------------
 */

/*
 * Find the first interrupt IN endpoint of an interface. Unlike the stock
 * drivers, interfaces with additional (e.g. OUT) endpoints are accepted.
 */
long
hid_find_interrupt_in (struct usb_interface *interface, unsigned char *endpoint)
{
	struct usb_endpoint_descriptor *endpoint_descriptor;
	short index;

	for (index = 0; index < interface->desc.bNumEndpoints && index < USB_MAXENDPOINTS; index++)
	{
		endpoint_descriptor = &interface->ep_desc[index];

		if ((endpoint_descriptor->bmAttributes & USB_ENDPOINT_XFERTYPE_MASK) != USB_ENDPOINT_XFER_INT)
			continue;
		if (!(endpoint_descriptor->bEndpointAddress & USB_DIR_IN))
			continue;

		*endpoint = endpoint_descriptor->bEndpointAddress & USB_ENDPOINT_NUMBER_MASK;
		return 0;
	}

	return -1;
}


/*
 * Fetch the HID report descriptor of an interface into the static
 * descriptor buffer.
 * Returns the descriptor length, 0 if there is none (or it's too big to
 * use), <0 if a USB transfer failed.
 */
long
hid_fetch_report_descriptor (struct usb_device *device, unsigned short interface_number, unsigned char **descriptor)
{
	unsigned char interface_id = device->config.if_desc[interface_number].desc.bInterfaceNumber;
	unsigned short current_interface = 0xffff;
	long config_length = device->config.desc.wTotalLength;
	long report_length = 0;
	long result;
	long index;

	if (config_length > DESCRIPTOR_BUFFER_SIZE)
		config_length = DESCRIPTOR_BUFFER_SIZE;

	result = usb_get_descriptor (device, USB_DT_CONFIG, 0, descriptor_buffer, config_length);
	if (result < 0)
		return -1;

	/* Walk the configuration descriptor looking for this interface's HID descriptor. */
	index = descriptor_buffer[0];
	while (index + 1 < result)
	{
		unsigned char length = descriptor_buffer[index];
		unsigned char type = descriptor_buffer[index + 1];

		if (length == 0)
			break;

		if (type == USB_DT_INTERFACE && index + 2 < result)
			current_interface = descriptor_buffer[index + 2];

		if (type == USB_DT_HID && current_interface == interface_id && index + 8 < result)
		{
			if (descriptor_buffer[index + 6] == USB_DT_REPORT)
			{
				report_length = descriptor_buffer[index + 7] | ((long)descriptor_buffer[index + 8] << 8);
				break;
			}
		}

		index += length;
	}

	if (report_length <= 0 || report_length > DESCRIPTOR_BUFFER_SIZE)
		return 0;

	result = usb_get_class_descriptor (device, interface_id, USB_DT_REPORT, 0, descriptor_buffer, report_length);
	if (result <= 0)
		return -1;

	*descriptor = descriptor_buffer;
	return result;
}


/*
 * The timer tick is entered at IPL 6, which blocks every MFP interrupt.
 * Programs that count MFP timer interrupts, such as MIDI sequencers, lose
 * ticks if that lasts more than one of their periods, and a USB check
 * takes about 1.8 ms. With ALLOW_INTERRUPTS, the whole tick runs at IPL 5
 * instead: the MFP still holds back Timer C and everything ranked below
 * it (Timer C is in service, so USBHID can't be re-entered), but Timer
 * A/B, the serial port, the keyboard/MIDI ACIA and the disk interrupt can
 * run. None of them touch USBHID's data.
 *
 * TOS's keyboard and mouse routines (and programs hooked into them) must
 * not be re-entered, though, and the ACIA that feeds them from the Atari
 * keyboard and mouse is ranked above Timer C. So while USBHID calls into
 * them, the ACIA interrupt is masked in the MFP. A byte arriving meanwhile
 * stays pending and is handled as soon as the call returns. Only the ACIA
 * mask bit is changed, with all interrupts blocked (see below), so other
 * programs' changes to IMRB are never undone.
 */
#define MFP_IMRB				((volatile unsigned char *) 0xfffffa15L)
#define MFP_ACIA_MASK			0x40

static short tick_open;			/* the timer tick is running at IPL 5 */
static short acia_masked;		/* hid_open_tos_call() masked the ACIA */


/*
 * The mask must only change with the CPU's interrupts blocked. If the ACIA
 * raises its interrupt just as it's masked with the CPU at IPL 5, the CPU can
 * start acknowledging an interrupt the MFP has already withdrawn, which
 * ends in a spurious interrupt (24 bombs).
 */
static inline unsigned short
block_interrupts (void)
{
	unsigned short saved_sr;

	__asm__ volatile ("move.w %%sr,%0\n\tori.w #0x0700,%%sr" : "=d" (saved_sr) : : "memory", "cc");
	return saved_sr;
}


static inline void
restore_interrupts (unsigned short saved_sr)
{
	__asm__ volatile ("move.w %0,%%sr" : : "d" (saved_sr) : "memory", "cc");
}


void
hid_open_tos_call (void)
{
	unsigned short saved_sr;

	if (!tick_open)
		return;

	saved_sr = block_interrupts ();
	if (*MFP_IMRB & MFP_ACIA_MASK)
	{
		*MFP_IMRB &= ~MFP_ACIA_MASK;
		acia_masked = 1;
	}
	restore_interrupts (saved_sr);
}


void
hid_close_tos_call (void)
{
	unsigned short saved_sr;

	if (!acia_masked)
		return;

	saved_sr = block_interrupts ();
	*MFP_IMRB |= MFP_ACIA_MASK;
	acia_masked = 0;
	restore_interrupts (saved_sr);
}


/* A short report must not pick up bytes left over from an earlier one */
static void
clear_report_tail (struct hid_slot *slot, long length)
{
	short index;

	for (index = (short) length; index < (short) slot->packet_size; index++)
		slot->report[index] = 0;
}


/*
 * Poll the slot's interrupt endpoint once. Returns the report length,
 * or -1 if there was no new report (NAK) or the transfer failed.
 */
long
hid_read_report (struct hid_slot *slot)
{
	long actual_length = 0;
	long result;

	result = usb_bulk_msg (slot->device, slot->pipe, slot->report, slot->packet_size,
						   &actual_length, USB_CNTL_TIMEOUT * 5, 1);
	if (result != 0)
		return -1;

	if (actual_length > 0)
		clear_report_tail (slot, actual_length);

	return actual_length;
}


/*
 * --- Report bit access ----------------------------------------------------
 *
 * HID reports are little-endian bit streams. Bits beyond the received
 * length read as 0.
 */

unsigned long
hid_get_bits (const unsigned char *data, long length, unsigned short offset, unsigned short size)
{
	unsigned long value = 0;
	unsigned long bit;
	unsigned short index;

	if (size == 0 || size > 32)
		return 0;

	/* Fast path: most values start and end on a byte boundary */
	if ((offset & 7) == 0 && (size & 7) == 0)
	{
		long byte = offset >> 3;
		short shift;

		for (shift = 0; shift < (short) size; shift += 8, byte++)
		{
			if (byte >= length)
				break;
			value |= (unsigned long) data[byte] << shift;
		}

		return value;
	}

	for (index = 0; index < size; index++)
	{
		bit = (unsigned long) offset + index;
		if ((long) (bit >> 3) >= length)
			break;
		if (data[bit >> 3] & (1 << (bit & 7)))
			value |= 1UL << index;
	}

	return value;
}


long
hid_get_field (const unsigned char *data, long length, const struct bit_field *field)
{
	unsigned long value;

	if (!field->present)
		return 0;

	/* Fast paths for the usual byte-aligned 8 and 16-bit values */
	if ((field->offset & 7) == 0)
	{
		long byte = field->offset >> 3;

		if (field->size == 8 && byte < length)
		{
			if (field->is_signed)
				return (signed char) data[byte];
			return data[byte];
		}

		if (field->size == 16 && byte + 1 < length)
		{
			unsigned short word = data[byte] | (data[byte + 1] << 8);

			if (field->is_signed)
				return (short) word;
			return word;
		}
	}

	value = hid_get_bits (data, length, field->offset, field->size);

	if (field->is_signed && field->size < 32 && (value & (1UL << (field->size - 1))))
		value |= ~((1UL << field->size) - 1);

	return (long) value;
}


short
hid_get_bit (const unsigned char *data, long length, unsigned short offset)
{
	if ((long) (offset >> 3) >= length)
		return 0;

	return (data[offset >> 3] >> (offset & 7)) & 1;
}


/*
 * --- USB device interface -------------------------------------------------
 */

static long
hid_ioctl (struct uddif *uif, short command, long argument)
{
	return E_OK;
}


/* Static: far too big for the interrupt-time stacks probes may run on */
static struct hid_report_sizes report_sizes;


static void
layout_callback (const struct hid_field *field, void *context)
{
	struct hid_slot *slot = (struct hid_slot *) context;

	mouse_layout_field (&slot->mouse, field);
	keyboard_layout_field (&slot->keyboard, field);
}


static short
set_protocol (struct usb_device *device, unsigned char interface_id, long protocol)
{
	short attempt;

	for (attempt = 0; attempt < PROTOCOL_ATTEMPTS; attempt++)
	{
		if (usb_set_protocol (device, interface_id, protocol) >= 0)
			return 1;
	}

	return 0;
}


/* Longest input report the descriptor describes, in bytes */
static unsigned short
longest_input_report (void)
{
	unsigned short longest = 0;
	unsigned short bytes;
	short index;

	for (index = 0; index < report_sizes.count; index++)
	{
		bytes = hid_report_bytes (&report_sizes, report_sizes.ids[index], 0);
		if (bytes > longest)
			longest = bytes;
	}

	return longest;
}


/*
 * Work out whether an interface is a keyboard, a mouse or both, from its
 * report descriptor. If the descriptor isn't usable, fall back to the
 * fixed boot protocol formats for boot keyboards and mice. If fetching
 * the descriptor failed, the fallback is only used when allow_fallback is
 * set (the last attempt), so a retry can still find the full layout.
 * Returns a PROBE_* result.
 */
static short
setup_layout (struct hid_slot *slot, struct usb_interface *interface, unsigned short *report_length,
			  short allow_fallback)
{
	struct usb_device *device = slot->device;
	unsigned char subclass = interface->desc.bInterfaceSubClass;
	unsigned char protocol = interface->desc.bInterfaceProtocol;
	unsigned char *descriptor = NULL;
	long descriptor_length;

	descriptor_length = hid_fetch_report_descriptor (device, slot->interface_number, &descriptor);
	if (descriptor_length < 0 && !allow_fallback)
		return PROBE_USB_ERROR;

	if (descriptor_length > 0
		&& hid_parse_descriptor (descriptor, descriptor_length, layout_callback, slot, &report_sizes))
	{
		slot->has_mouse = mouse_layout_valid (&slot->mouse);
		slot->has_keyboard = keyboard_layout_valid (&slot->keyboard);
	}

	if (slot->has_mouse || slot->has_keyboard)
	{
		if (!slot->has_mouse)
			memset (&slot->mouse, 0, sizeof (slot->mouse));
		if (!slot->has_keyboard)
			memset (&slot->keyboard, 0, sizeof (slot->keyboard));

		slot->report_mode = 1;
		slot->uses_report_ids = report_sizes.uses_report_ids;
		*report_length = longest_input_report ();

		/* Devices start in report protocol, but make sure (only boot interfaces support this) */
		if (subclass == USB_SUB_HID_BOOT)
			set_protocol (device, slot->interface_id, 1);

		return PROBE_OK;
	}

	memset (&slot->mouse, 0, sizeof (slot->mouse));
	memset (&slot->keyboard, 0, sizeof (slot->keyboard));

	if (subclass != USB_SUB_HID_BOOT)
		return PROBE_NOT_OURS;

	if (protocol == BOOT_PROTOCOL_KEYBOARD)
	{
		/* Reports are decoded as boot format, so the switch must succeed */
		if (!set_protocol (device, slot->interface_id, 0))
			return PROBE_USB_ERROR;

		keyboard_boot_layout (&slot->keyboard);
		slot->has_keyboard = 1;
		*report_length = BOOT_KEYBOARD_REPORT;
		return PROBE_OK;
	}

	if (protocol == BOOT_PROTOCOL_MOUSE)
	{
		set_protocol (device, slot->interface_id, 0);
		mouse_boot_layout (&slot->mouse);
		slot->has_mouse = 1;
		*report_length = 0;
		return PROBE_OK;
	}

	return PROBE_NOT_OURS;
}


static void
start_stats (struct hid_slot *slot)
{
	struct hid_stats_slot *entry = &stats.slots[slot->index];
	const char *name = slot->device->prod;
	short index;

	memset (entry, 0, sizeof (*entry));
	entry->is_mouse = slot->has_mouse;
	entry->is_keyboard = slot->has_keyboard;
	entry->vendor_id = slot->device->descriptor.idVendor;
	entry->product_id = slot->device->descriptor.idProduct;
	entry->interface_number = slot->interface_number;

	for (index = 0; index < HID_STATS_NAME - 1 && name[index]; index++)
		entry->name[index] = name[index];

	entry->active = 1;
}


static short
probe_interface (struct usb_device *device, unsigned int interface_number, short allow_fallback)
{
	struct usb_interface *interface;
	struct hid_slot *slot = NULL;
	unsigned short report_length = 0;
	unsigned short max_packet;
	unsigned char endpoint;
	short result;
	short index;

	if (device == NULL)
		return PROBE_NOT_OURS;
	if (interface_number >= device->config.no_of_if)
		return PROBE_NOT_OURS;

	interface = &device->config.if_desc[interface_number];
	if (interface->desc.bInterfaceClass != USB_CLASS_HID)
		return PROBE_NOT_OURS;
	if (hid_find_interrupt_in (interface, &endpoint))
		return PROBE_NOT_OURS;

	for (index = 0; index < MAX_SLOTS; index++)
	{
		if (slots[index].type == SLOT_FREE)
		{
			slot = &slots[index];
			break;
		}
	}

	if (slot == NULL)
		return PROBE_NOT_OURS;

	usb_disable_asynch (1);     /* asynch transfer not allowed */

	memset (slot, 0, sizeof (*slot));
	slot->index = index;
	slot->device = device;
	slot->interface_number = interface_number;
	slot->interface_id = interface->desc.bInterfaceNumber;
	slot->pipe = usb_rcvintpipe (device, (long) endpoint);
	slot->poll_countdown = 1;

	max_packet = usb_maxpacket (device, slot->pipe);
	result = PROBE_NOT_OURS;
	if (max_packet != 0)
		result = setup_layout (slot, interface, &report_length, allow_fallback);
	if (result != PROBE_OK)
	{
		slot->device = NULL;
		return result;
	}

	/*
	 * Ask for the whole report. Reports that fit in one packet end with
	 * a short packet, so asking for a full packet is always safe.
	 */
	slot->packet_size = max_packet;
	if (report_length > max_packet)
		slot->packet_size = report_length;
	if (slot->packet_size > REPORT_BUFFER_SIZE)
		slot->packet_size = REPORT_BUFFER_SIZE;

	usb_set_idle (device, slot->interface_id, 0, 0);	/* report only on change */

	if (slot->has_mouse)
	{
		slot->mouse.is_mosart = (device->descriptor.idVendor == USB_VENDOR_MOSART);
		mouse_start (slot);
	}

	if (slot->has_keyboard)
	{
		if (slot->report_mode)
			keyboard_start (slot, &report_sizes);
		else
			keyboard_start (slot, NULL);
	}

	start_stats (slot);

	/* Setting the type last makes the slot visible to the timer */
	slot->type = SLOT_ACTIVE;
	hid_active++;
	hid_countdown = 1;
	return PROBE_OK;
}


/* Called by usb.prg for devices it finds */
static long
hid_probe (struct usb_device *device, unsigned int interface_number)
{
	if (probe_interface (device, interface_number, 1) == PROBE_OK)
		return 0;

	return -1;
}


/*
 * Only flag the slot here. The timer tick does the cleanup (releasing
 * buttons and keys), so all output to TOS comes from a single context
 * and can't race a poll in progress.
 */
static long
hid_disconnect (struct usb_device *device)
{
	short index;

	for (index = 0; index < MAX_SLOTS; index++)
	{
		struct hid_slot *slot = &slots[index];

		if (slot->type == SLOT_FREE || slot->disconnect_pending || slot->device != device)
			continue;

		slot->disconnect_pending = 1;
		hid_countdown = 1;
	}

	return 0;
}


static void
release_slot (struct hid_slot *slot)
{
	if (slot->has_mouse)
		mouse_disconnect (slot);
	if (slot->has_keyboard)
		keyboard_disconnect (slot);

	slot->device = NULL;
	slot->disconnect_pending = 0;
	slot->type = SLOT_FREE;
	stats.slots[slot->index].active = 0;
	hid_active--;
}


/*
 * Poll rates converted to timer ticks (5 ms) once at startup, so the
 * timer tick needs no divisions.
 */
static short keyboard_poll_ticks;
static short mouse_poll_ticks;
static short mouse_idle_ticks;
static short keyboard_idle_ticks;
static short unused_poll_ticks;
static short idle_delay_ticks;


static void
compute_poll_ticks (void)
{
	keyboard_poll_ticks = TIMER_TICKS_PER_SECOND / config.keyboard_poll_rate;
	mouse_poll_ticks = TIMER_TICKS_PER_SECOND / config.mouse_poll_rate;
	mouse_idle_ticks = TIMER_TICKS_PER_SECOND / config.mouse_idle_poll_rate;
	keyboard_idle_ticks = TIMER_TICKS_PER_SECOND / config.keyboard_idle_poll_rate;
	unused_poll_ticks = TIMER_TICKS_PER_SECOND / config.unused_poll_rate;
	idle_delay_ticks = config.idle_delay_ms / MS_PER_TICK;
}


/* Something is held down, so releases must be seen promptly */
static short
slot_busy (struct hid_slot *slot)
{
	if (slot->has_mouse && (slot->mouse.usb_buttons || slot->mouse.double_click_ticks > 0))
		return 1;

	if (slot->has_keyboard && slot->keyboard.any_down)
		return 1;

	return 0;
}


/* Timer ticks between polls; a combined device uses the faster rate. A slow rate never makes polling faster. */
static short
poll_interval (struct hid_slot *slot)
{
	short ticks = keyboard_poll_ticks;
	short idle_ticks = keyboard_idle_ticks;
	short rate_state = HID_RATE_NORMAL;

	if (slot->has_mouse && !(slot->has_keyboard && keyboard_poll_ticks < mouse_poll_ticks))
		ticks = mouse_poll_ticks;
	if (slot->has_mouse && !(slot->has_keyboard && keyboard_idle_ticks < mouse_idle_ticks))
		idle_ticks = mouse_idle_ticks;

	/*
	 * An extra interface that has never sent anything (like the mouse
	 * interface many keyboards have) is checked at the unused rate. A
	 * device's main interface starts at its idle rate, as after any pause.
	 */
	if (!slot->has_sent && slot->is_extra)
	{
		if (unused_poll_ticks > ticks)
		{
			ticks = unused_poll_ticks;
			rate_state = HID_RATE_UNUSED;
		}
	}
	else if ((!slot->has_sent || slot->idle_ticks >= idle_delay_ticks) && idle_ticks > ticks
			 && !slot_busy (slot))
	{
		ticks = idle_ticks;
		rate_state = HID_RATE_IDLE;
	}

	if (config.stats)
		stats.slots[slot->index].rate_state = rate_state;

	return ticks;
}


/*
 * --- Timing ---------------------------------------------------------------
 *
 * Measured with the MFP's Timer C counter, which counts down from 192 to
 * 1 every 5 ms (26 us per count) and keeps running while interrupts are
 * blocked. The Timer C pending bit shows whether the counter wrapped
 * around during a measurement. Only one wrap can be detected, so times
 * over 5 ms are only approximate.
 */

#define MFP_IPRB				((volatile unsigned char *) 0xfffffa0dL)
#define MFP_TCDR				((volatile unsigned char *) 0xfffffa23L)
#define MFP_TIMER_C_PENDING		0x20

unsigned long hid_tos_counts;


void
timing_start (struct timing_mark *mark)
{
	unsigned char pending = *MFP_IPRB & MFP_TIMER_C_PENDING;

	mark->count = *MFP_TCDR;
	mark->pending = *MFP_IPRB & MFP_TIMER_C_PENDING;

	/* The counter wrapped between the two reads: read it again */
	if (mark->pending != pending)
		mark->count = *MFP_TCDR;
}


unsigned short
timing_elapsed (const struct timing_mark *mark)
{
	unsigned char pending = *MFP_IPRB & MFP_TIMER_C_PENDING;
	unsigned char now = *MFP_TCDR;
	unsigned char pending_now = *MFP_IPRB & MFP_TIMER_C_PENDING;
	short counts;

	/* The counter wrapped between the two reads: read it again */
	if (pending_now != pending)
		now = *MFP_TCDR;

	counts = (short) mark->count - (short) now;
	if (!mark->pending && pending_now)
		counts += HID_COUNTS_PER_TICK;
	if (counts < 0)
		counts += HID_COUNTS_PER_TICK;

	return (unsigned short) counts;
}


/* Add one USB transfer to the slot's activity counters */
static void
count_transfer (struct hid_slot *slot, unsigned short counts, long length)
{
	struct hid_stats_slot *entry = &stats.slots[slot->index];

	if (counts > entry->max_counts)
		entry->max_counts = counts;

	entry->checks++;
	if (length > 0)
		entry->reports++;
	else if (length < 0)
		entry->errors++;
}


/* hid_read_report() plus the activity counters, which are only kept with STATS = YES */
static long
counted_read (struct hid_slot *slot)
{
	struct timing_mark mark;
	unsigned short counts;
	long length;

	if (!config.stats)
		return hid_read_report (slot);

	timing_start (&mark);
	length = hid_read_report (slot);
	counts = timing_elapsed (&mark);

	stats.slots[slot->index].usb_counts += counts;
	count_transfer (slot, counts, length);

	return length;
}


/* Pass one report that arrived in slot->report to the decoders */
static void
handle_report (struct hid_slot *slot, long length)
{
	const unsigned char *data = slot->report;
	unsigned char report_id = 0;

	slot->idle_ticks = 0;
	slot->has_sent = 1;

	if (slot->uses_report_ids)
	{
		report_id = data[0];
		data++;
		length--;
	}

	if (slot->has_keyboard)
		keyboard_process (slot, report_id, data, length);
	if (slot->has_mouse)
		mouse_process (slot, report_id, data, length);
}


/*
 * Read the device's reports, then send the combined result. Mice are read
 * once per poll: they accumulate movement between polls, and each USB
 * transfer blocks other interrupts, so extra reads only make the system
 * stutter. Keyboards are drained (up to a limit) so no key change waits.
 */
static void
poll_slot (struct hid_slot *slot)
{
	short max_reads = MAX_KEYBOARD_READS;
	short reads;
	long length;

	if (slot->has_mouse)
		max_reads = MAX_MOUSE_READS;

	if (slot->idle_ticks < idle_delay_ticks)
		slot->idle_ticks += slot->poll_interval;

	if (slot->has_keyboard)
		keyboard_tick (slot);
	if (slot->has_mouse)
		mouse_tick (slot, slot->poll_interval);

	for (reads = 0; reads < max_reads; reads++)
	{
		length = counted_read (slot);

		/* MosArt wireless mice NAK every other transaction; retry once */
		if (length <= 0 && slot->has_mouse && slot->mouse.is_mosart)
			length = counted_read (slot);
		if (length <= 0)
			break;

		handle_report (slot, length);
	}

	if (slot->has_mouse)
		mouse_flush (slot);
}


/* poll_slot() plus the activity counters for the whole poll */
static void
timed_poll_slot (struct hid_slot *slot)
{
	struct hid_stats_slot *entry = &stats.slots[slot->index];
	unsigned long tos_before = hid_tos_counts;
	struct timing_mark mark;
	unsigned short counts;

	timing_start (&mark);
	poll_slot (slot);
	counts = timing_elapsed (&mark);
	entry->poll_counts += counts;

	/* Without ALLOW_INTERRUPTS, the whole poll runs with interrupts blocked */
	if (!tick_open)
	{
		entry->blocked_counts += counts;
		if (counts > entry->max_blocked)
			entry->max_blocked = counts;
	}

	entry->tos_counts += hid_tos_counts - tos_before;
}


/*
 * Called from the Timer C interrupt via interrupt_timer_c in usbhid_int.S
 * when hid_countdown runs out, i.e. only on ticks where a device is due.
 */
void
hid_timer_tick (void)
{
	short elapsed = last_countdown;
	short next = TIMER_TICKS_PER_SECOND;
	unsigned char pending_at_start = 0;
	unsigned short saved_sr = 0;
	struct timing_mark mark;
	short index;

	if (config.stats)
	{
		pending_at_start = *MFP_IPRB & MFP_TIMER_C_PENDING;
		timing_start (&mark);
	}

	/* See hid_open_tos_call(): run the tick with the MFP's higher interrupts let in */
	if (config.allow_interrupts)
	{
		unsigned short open_sr;

		__asm__ volatile ("move.w %%sr,%0" : "=d" (saved_sr));
		open_sr = (saved_sr & 0xf8ff) | 0x0500;
		if ((saved_sr & 0x0700) == 0x0600)
		{
			if (config.stats)
				stats.tick_blocked_counts += timing_elapsed (&mark);
			__asm__ volatile ("move.w %0,%%sr" : : "d" (open_sr) : "memory", "cc");
			tick_open = 1;
		}
	}

	for (index = 0; index < MAX_SLOTS; index++)
	{
		struct hid_slot *slot = &slots[index];

		if (slot->type == SLOT_FREE)
			continue;

		if (slot->disconnect_pending)
		{
			release_slot (slot);
			continue;
		}

		slot->poll_countdown -= elapsed;
		if (slot->poll_countdown <= 0)
		{
			slot->poll_interval = poll_interval (slot);
			slot->poll_countdown = slot->poll_interval;

			if (config.stats)
				timed_poll_slot (slot);
			else
				poll_slot (slot);
		}

		if (slot->poll_countdown < next)
			next = slot->poll_countdown;
	}

	if (tick_open)
	{
		tick_open = 0;
		__asm__ volatile ("move.w %0,%%sr" : : "d" (saved_sr) : "memory", "cc");
		if (config.stats)
			timing_start (&mark);
	}

	last_countdown = next;
	hid_countdown = next;

	/* The next 5 ms tick arrived while we were still busy */
	if (config.stats && !pending_at_start && (*MFP_IPRB & MFP_TIMER_C_PENDING))
		stats.overruns++;

	/* Without ALLOW_INTERRUPTS the ACIA couldn't interrupt us; don't lose Atari keyboard bytes */
	if (ikbd_int_pending ())
		fake_ikbd_int ();

	if (config.stats && config.allow_interrupts)
		stats.tick_blocked_counts += timing_elapsed (&mark);
}


/*
 * udd_register() only probes interface 0 of devices that are already
 * connected, and a probe can fail if a USB transfer fails. Walk every
 * interface of every device so combo receivers and devices plugged in
 * before boot are picked up, retrying only after transfer errors.
 */
static void
attach_existing_devices (void)
{
	struct usb_device *device;
	struct usb_interface *interface;
	long device_index;
	short interface_number;
	short attempt;
	short result;

	for (device_index = 0; device_index < api->max_devices; device_index++)
	{
		device = usb_get_dev_index (device_index);
		if (device == NULL)
			continue;

		for (interface_number = 0; interface_number < device->config.no_of_if; interface_number++)
		{
			interface = &device->config.if_desc[interface_number];
			if (interface->driver)
				continue;
			if (interface->desc.bInterfaceClass != USB_CLASS_HID)
				continue;

			for (attempt = 0; attempt < PROBE_ATTEMPTS; attempt++)
			{
				result = probe_interface (device, interface_number, attempt == PROBE_ATTEMPTS - 1);
				if (result == PROBE_OK)
					interface->driver = &hid_uif;
				if (result != PROBE_USB_ERROR)
					break;
			}
		}
	}
}


/*
 * How likely an interface is to be the device's main one: interfaces
 * declaring themselves a standard (boot protocol) keyboard or mouse come
 * first, then lower interface numbers. Lower is better.
 */
static short
interface_rank (struct hid_slot *slot)
{
	struct usb_interface *interface = &slot->device->config.if_desc[slot->interface_number];
	short rank = slot->interface_number;

	if (interface->desc.bInterfaceSubClass != 1)
		rank += 0x100;

	return rank;
}


/* On a device with several claimed interfaces, all but the main one are extras */
static void
mark_extra_interfaces (void)
{
	short index;
	short other;

	for (index = 0; index < MAX_SLOTS; index++)
	{
		struct hid_slot *slot = &slots[index];

		if (slot->type == SLOT_FREE)
			continue;

		for (other = 0; other < MAX_SLOTS; other++)
		{
			if (other != index && slots[other].type != SLOT_FREE && slots[other].device == slot->device
				&& interface_rank (&slots[other]) < interface_rank (slot))
			{
				slot->is_extra = 1;
				break;
			}
		}
	}
}


static short
count_devices (short mice)
{
	short count = 0;
	short index;

	for (index = 0; index < MAX_SLOTS; index++)
	{
		if (slots[index].type == SLOT_FREE)
			continue;
		if (mice && slots[index].has_mouse)
			count++;
		if (!mice && slots[index].has_keyboard)
			count++;
	}

	return count;
}


static void
install_timer (void)
{
	long old_stack = 0;

	if (Super ((void *)1L) == 0L)
		old_stack = Super (0L);

	/* Timer C (200 Hz) rather than etv_timer (50 Hz), for smoother mouse movement */
	old_timer_c = (void *) *(volatile unsigned long *) 0x114;
	*(volatile unsigned long *) 0x114 = (unsigned long) interrupt_timer_c;

	if (old_stack)
		SuperToUser ((void *)old_stack);
}


static long
init_kbshift (void)
{
	_USB_OSHEADER *osheader = *(_USB_OSHEADER **) 0x4f2;

	kbshift = (volatile unsigned char *) osheader->pkbshift;
	return 0;
}


/*
 * --- Boot-time diagnostics ------------------------------------------------
 *
 * Output goes to the screen and, with DEBUG = YES, also to \USBHID.LOG.
 */

#define LOG_BUFFER_SIZE		16384L
#define LOG_PATH			"\\USBHID.LOG"
#define OLD_LOG_PATH		"\\USBHID.OLD"

static char *log_buffer;
static long log_length;


static long
read_hz200 (void)
{
	return *(volatile long *) 0x4ba;
}


static void
pause_seconds (long seconds)
{
	long end = Supexec (read_hz200) + seconds * TIMER_TICKS_PER_SECOND;

	while (Supexec (read_hz200) < end)
		;
}


static void
wait_for_key (void)
{
	c_conws ("Press any key to continue.\r\n");
	while (Bconstat (2))
		Bconin (2);
	Bconin (2);
}


static void
log_text (const char *text)
{
	if (log_buffer == NULL)
		return;

	while (*text && log_length < LOG_BUFFER_SIZE)
		log_buffer[log_length++] = *text++;
}


/* Text for both the screen and the log */
static void
out (const char *text)
{
	c_conws (text);
	log_text (text);
}


static void
format_hex (char *buffer, unsigned long value, short digits)
{
	static const char HEX_DIGITS[] = "0123456789ABCDEF";

	buffer[digits] = '\0';
	while (digits-- > 0)
	{
		buffer[digits] = HEX_DIGITS[value & 0x0f];
		value >>= 4;
	}
}


static void
out_hex (unsigned long value, short digits)
{
	char buffer[9];

	format_hex (buffer, value, digits);
	out (buffer);
}


static void
out_decimal (long value)
{
	char digits[12];
	char text[13];
	short count = 0;
	short length = 0;

	if (value < 0)
	{
		text[length++] = '-';
		value = -value;
	}

	do
	{
		digits[count++] = '0' + (value % 10);
		value /= 10;
	}
	while (value > 0 && count < 11);

	while (count > 0)
		text[length++] = digits[--count];
	text[length] = '\0';

	out (text);
}


/* Show fatal errors long enough to read before the AUTO folder scrolls on */
static int
fail (const char *message)
{
	c_conws ("USBHID: ");
	c_conws (message);
	c_conws ("\r\n");

	if (config.debug)
		wait_for_key ();
	else
		pause_seconds (5);

	return -1;
}


static struct hid_slot *
find_slot (struct usb_device *device, short interface_number)
{
	short index;

	for (index = 0; index < MAX_SLOTS; index++)
	{
		if (slots[index].type != SLOT_FREE && slots[index].device == device
			&& slots[index].interface_number == interface_number)
			return &slots[index];
	}

	return NULL;
}


static void
out_field (const char *name, const struct bit_field *field)
{
	if (!field->present)
		return;

	out (" ");
	out (name);
	out ("@");
	out_decimal (field->offset);
	out ("/");
	out_decimal (field->size);
}


/* One line per claimed function: where each value sits in the report */
static void
debug_layout (struct hid_slot *slot)
{
	short index;

	if (slot->has_mouse)
	{
		out ("    mouse:");
		if (slot->mouse.has_buttons)
		{
			out (" btn@");
			out_decimal (slot->mouse.buttons.offset);
			out ("x");
			out_decimal (slot->mouse.buttons.count);
			if (slot->uses_report_ids)
			{
				out (" id");
				out_decimal (slot->mouse.buttons.report_id);
			}
		}
		out_field ("X", &slot->mouse.x);
		out_field ("Y", &slot->mouse.y);
		out_field ("W", &slot->mouse.wheel);
		out_field ("P", &slot->mouse.pan);
		if (slot->uses_report_ids)
		{
			out (" id");
			out_decimal (slot->mouse.x.report_id);
		}
		out ("\r\n");
	}

	if (slot->has_keyboard)
	{
		out ("    keys:");
		for (index = 0; index < slot->keyboard.array_count; index++)
		{
			out (" list@");
			out_decimal (slot->keyboard.arrays[index].offset);
			out ("x");
			out_decimal (slot->keyboard.arrays[index].count);
			if (slot->uses_report_ids)
			{
				out (" id");
				out_decimal (slot->keyboard.arrays[index].report_id);
			}
		}
		for (index = 0; index < slot->keyboard.range_count; index++)
		{
			out (" bits@");
			out_decimal (slot->keyboard.ranges[index].offset);
			out ("x");
			out_decimal (slot->keyboard.ranges[index].count);
			out (" from ");
			out_hex (slot->keyboard.ranges[index].first_usage, 2);
			if (slot->uses_report_ids)
			{
				out (" id");
				out_decimal (slot->keyboard.ranges[index].report_id);
			}
		}
		if (slot->keyboard.has_led)
			out (" led");
		out ("\r\n");
	}
}


/* Raw report descriptor as hex, log file only */
static void
log_descriptor (struct usb_device *device, short interface_number)
{
	unsigned char *descriptor = NULL;
	char hex[3];
	long length;
	long index;

	length = hid_fetch_report_descriptor (device, interface_number, &descriptor);

	log_text ("    report descriptor (");
	if (length <= 0)
	{
		log_text ("unavailable)\r\n");
		return;
	}

	format_hex (hex, (unsigned long) length >> 8, 2);
	log_text (hex);
	format_hex (hex, (unsigned long) length & 0xff, 2);
	log_text (hex);
	log_text (" bytes):");

	for (index = 0; index < length; index++)
	{
		if ((index & 15) == 0)
			log_text ("\r\n     ");
		format_hex (hex, descriptor[index], 2);
		log_text (" ");
		log_text (hex);
	}
	log_text ("\r\n");
}


static void
debug_list_devices (void)
{
	struct usb_device *device;
	struct usb_interface *interface;
	struct hid_slot *slot;
	long device_index;
	short interface_number;

	out ("USB devices:\r\n");

	for (device_index = 0; device_index < api->max_devices; device_index++)
	{
		device = usb_get_dev_index (device_index);
		if (device == NULL)
			continue;

		out (" ");
		out_hex (device->descriptor.idVendor, 4);
		out (":");
		out_hex (device->descriptor.idProduct, 4);
		out (" ");
		out (device->prod);
		out (" (interfaces: ");
		out_decimal (device->config.no_of_if);
		out (")\r\n");

		for (interface_number = 0; interface_number < device->config.no_of_if; interface_number++)
		{
			interface = &device->config.if_desc[interface_number];

			out ("  if");
			out_decimal (interface_number);
			out (" class ");
			out_hex (interface->desc.bInterfaceClass, 2);
			out (" sub ");
			out_hex (interface->desc.bInterfaceSubClass, 2);
			out (" proto ");
			out_hex (interface->desc.bInterfaceProtocol, 2);
			out (": ");

			slot = find_slot (device, interface_number);
			if (slot)
			{
				if (slot->has_keyboard)
					out ("KEYBOARD ");
				if (slot->has_mouse)
					out ("MOUSE ");
				if (slot->report_mode)
					out ("report");
				else
					out ("boot");
				out (" pkt ");
				out_decimal (slot->packet_size);
				out (" #");
				out_decimal (slot->index);
			}
			else if (interface->driver)
			{
				out ("other driver: ");
				out (interface->driver->name);
			}
			else
			{
				out ("not claimed");
			}
			out ("\r\n");

			if (slot)
				debug_layout (slot);
			if (interface->desc.bInterfaceClass == USB_CLASS_HID)
				log_descriptor (device, interface_number);
		}
	}
}


/* Print raw reports for a few seconds to test the USB side on its own */
static void
debug_live_test (void)
{
	long end;
	long length;
	long reports = 0;
	long errors = 0;
	short index;
	short byte;

	if (count_devices (1) + count_devices (0) == 0)
		return;

	out ("Live test: move the mouse / press USB keys (5 s)...\r\n");

	end = Supexec (read_hz200) + 5 * TIMER_TICKS_PER_SECOND;
	while (Supexec (read_hz200) < end)
	{
		for (index = 0; index < MAX_SLOTS; index++)
		{
			struct hid_slot *slot = &slots[index];

			if (slot->type == SLOT_FREE)
				continue;

			length = hid_read_report (slot);
			if (length < 0)
			{
				errors++;
				continue;
			}
			if (length == 0)
				continue;

			reports++;

			/* Everything goes to the log; only the first lines to the screen */
			if (reports <= 12)
			{
				out (" ");
				out_decimal (index);
				out (": ");
			}
			else
			{
				log_text (" ");
			}

			for (byte = 0; byte < length && byte < 24; byte++)
			{
				char hex[3];

				format_hex (hex, slot->report[byte], 2);
				if (reports <= 12)
				{
					out (hex);
					out (" ");
				}
				else
				{
					log_text (hex);
					log_text (" ");
				}
			}

			if (reports <= 12)
				out ("\r\n");
			else
				log_text ("\r\n");
		}
	}

	out ("Reports: ");
	out_decimal (reports);
	out (", errors: ");
	out_decimal (errors);
	out ("\r\n");
}


static void
write_log (void)
{
	long handle;

	if (log_buffer == NULL)
		return;

	/* Keep the previous log, e.g. from the boot before a crash */
	Fdelete (OLD_LOG_PATH);
	Frename (0, LOG_PATH, OLD_LOG_PATH);

	handle = Fcreate (LOG_PATH, 0);
	if (handle < 0)
	{
		c_conws ("USBHID: could not create " LOG_PATH "\r\n");
		return;
	}

	Fwrite ((short) handle, log_length, log_buffer);
	Fclose ((short) handle);
	c_conws ("Diagnostics saved to " LOG_PATH "\r\n");
}


int init (void);
int
init (void)
{
	unsigned short tos_version;

	config_set_defaults ();
	config_load ();
	compute_poll_ticks ();

	if (!config.quiet || config.debug)
		c_conws (MSG_BOOT);

	tos_version = get_tos_version () & 0x7fff;
	if (tos_version < 0x0200)
		return fail ("TOS 2.00 or newer is required.");

	if (!getcookie (_USB, (long *)&api))
		return fail ("no _USB cookie, USB.PRG must run before USBHID.PRG.");

	if (api->api_version != USB_API_VERSION)
	{
		c_conws ("USBHID: USB.PRG API version is ");
		out_decimal (api->api_version);
		c_conws (", USBHID needs ");
		out_decimal (USB_API_VERSION);
		c_conws (".\r\n");
		return fail ("Your USB.PRG is too old or too new for this build.");
	}

	kbd_vectors = (KBDVEC *) b_kbdvbase ();
	ikbd_byte_handler = ((long *) kbd_vectors)[-1];
	keyboard_iorec = (IOREC_T *) b_uiorec (1);
	Supexec (init_kbshift);

	if (udd_register (&hid_uif))
		return fail ("registration failed. Remove MOUSE.PRG and KEYBOARD.PRG from AUTO.");

	attach_existing_devices ();
	mark_extra_interfaces ();

	if (config.debug)
	{
		log_buffer = (char *) Malloc (LOG_BUFFER_SIZE);
		if ((long) log_buffer <= 0)
			log_buffer = NULL;
		log_length = 0;
		log_text ("USBHID " USBHID_VERSION " diagnostics\r\n");

		debug_list_devices ();
		debug_live_test ();
		write_log ();

		if (log_buffer != NULL)
			Mfree (log_buffer);
		log_buffer = NULL;
	}

	stats.magic = HID_STATS_MAGIC;
	stats.version = HID_STATS_VERSION;
	stats.slot_count = HID_STATS_SLOTS;
	stats.enabled = config.stats;
	stats.allow_interrupts = config.allow_interrupts;
	stats.reset_time = Supexec (read_hz200);
	if (!setcookie (HID_STATS_COOKIE, (long) &stats) && config.debug)
		c_conws ("USBHID: cookie jar full, USBSTAT.TOS won't work.\r\n");

	install_timer ();

	if (!config.quiet || config.debug)
	{
		c_conws ("USBHID: installed, mice: ");
		c_conout ('0' + count_devices (1));
		c_conws (", keyboards: ");
		c_conout ('0' + count_devices (0));
		c_conws ("\r\n");
	}

	if (config.debug)
		wait_for_key ();

	/* terminate and stay resident */
	if (isHddriverModule ())
		return 0;

	Ptermres (_PgmSize, 0);
	return 0;
}
