/*
 * USBHID - combined USB mouse/keyboard class driver for TOS
 *
 * HID report descriptor parser. Walks the descriptor and reports every
 * Input and Output item, with bit offsets per report ID, to a callback.
 * Written for this driver: 16-bit offsets, usage ranges, report IDs and
 * Push/Pop are supported, and all reads are bounds-checked.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See COPYING.GPL for details.
 */

#include "usbhid.h"

#define ITEM_TYPE_MAIN		0
#define ITEM_TYPE_GLOBAL	1
#define ITEM_TYPE_LOCAL		2
#define ITEM_LONG			0xfe

#define MAIN_INPUT			0x8
#define MAIN_OUTPUT			0x9
#define MAIN_COLLECTION		0xa
#define MAIN_FEATURE		0xb
#define MAIN_END_COLLECTION	0xc

#define GLOBAL_USAGE_PAGE	0x0
#define GLOBAL_LOGICAL_MIN	0x1
#define GLOBAL_LOGICAL_MAX	0x2
#define GLOBAL_REPORT_SIZE	0x7
#define GLOBAL_REPORT_ID	0x8
#define GLOBAL_REPORT_COUNT	0x9
#define GLOBAL_PUSH			0xa
#define GLOBAL_POP			0xb

#define LOCAL_USAGE			0x0
#define LOCAL_USAGE_MIN		0x1
#define LOCAL_USAGE_MAX		0x2

#define COLLECTION_APPLICATION	0x01

#define MAX_GLOBAL_STACK	4
#define MAX_REPORT_BITS		0xffffUL

struct hid_globals
{
	unsigned short usage_page;
	long logical_min;
	long logical_max;
	unsigned short report_size;
	unsigned short report_count;
	unsigned char report_id;
};

/* Kept static: probing may run on a small interrupt stack */
static struct hid_globals global_stack[MAX_GLOBAL_STACK];
static struct hid_field field;


static short
find_report (struct hid_report_sizes *sizes, unsigned char report_id)
{
	short index;

	for (index = 0; index < sizes->count; index++)
	{
		if (sizes->ids[index] == report_id)
			return index;
	}

	if (sizes->count >= HID_MAX_REPORT_IDS)
		return -1;

	index = sizes->count++;
	sizes->ids[index] = report_id;
	sizes->input_bits[index] = 0;
	sizes->output_bits[index] = 0;
	return index;
}


static void
clear_locals (void)
{
	field.usage_count = 0;
	field.has_range = 0;
	field.usage_min = 0;
	field.usage_max = 0;
	field.range_page = 0;
}


/*
 * Returns 1 if the descriptor was parsed without structural errors.
 * Fields found before an error have already been passed to the callback.
 */
short
hid_parse_descriptor (const unsigned char *descriptor, long length, hid_field_callback callback,
					  void *context, struct hid_report_sizes *sizes)
{
	struct hid_globals globals;
	short stack_depth = 0;
	short collection_depth = 0;
	long position = 0;

	memset (&globals, 0, sizeof (globals));
	memset (&field, 0, sizeof (field));
	memset (sizes, 0, sizeof (*sizes));

	while (position < length)
	{
		unsigned char prefix = descriptor[position++];
		unsigned short data_size;
		unsigned long unsigned_value = 0;
		long signed_value = 0;
		unsigned char type;
		unsigned char tag;
		short report_index;
		unsigned long end_bits;
		unsigned short *offset_table;

		if (prefix == ITEM_LONG)
		{
			if (position + 1 >= length)
				return 0;
			position += 2 + descriptor[position];
			continue;
		}

		data_size = prefix & 0x03;
		if (data_size == 3)
			data_size = 4;
		if (position + data_size > length)
			return 0;

		/* Little-endian item data */
		if (data_size >= 1)
			unsigned_value = descriptor[position];
		if (data_size >= 2)
			unsigned_value |= (unsigned long) descriptor[position + 1] << 8;
		if (data_size == 4)
			unsigned_value |= ((unsigned long) descriptor[position + 2] << 16) | ((unsigned long) descriptor[position + 3] << 24);
		position += data_size;

		signed_value = (long) unsigned_value;
		if (data_size == 1)
			signed_value = (signed char) unsigned_value;
		else if (data_size == 2)
			signed_value = (short) unsigned_value;

		type = (prefix >> 2) & 0x03;
		tag = prefix >> 4;

		if (type == ITEM_TYPE_GLOBAL)
		{
			switch (tag)
			{
				case GLOBAL_USAGE_PAGE:
					globals.usage_page = (unsigned short) unsigned_value;
					break;
				case GLOBAL_LOGICAL_MIN:
					globals.logical_min = signed_value;
					break;
				case GLOBAL_LOGICAL_MAX:
					globals.logical_max = signed_value;
					/* Many devices write e.g. 0xFF meaning 255, not -1 */
					if (globals.logical_min >= 0 && globals.logical_max < globals.logical_min)
						globals.logical_max = (long) unsigned_value;
					break;
				case GLOBAL_REPORT_SIZE:
					globals.report_size = (unsigned short) unsigned_value;
					break;
				case GLOBAL_REPORT_ID:
					globals.report_id = (unsigned char) unsigned_value;
					sizes->uses_report_ids = 1;
					break;
				case GLOBAL_REPORT_COUNT:
					globals.report_count = (unsigned short) unsigned_value;
					break;
				case GLOBAL_PUSH:
					if (stack_depth >= MAX_GLOBAL_STACK)
						return 0;
					global_stack[stack_depth++] = globals;
					break;
				case GLOBAL_POP:
					if (stack_depth == 0)
						return 0;
					globals = global_stack[--stack_depth];
					break;
			}
			continue;
		}

		if (type == ITEM_TYPE_LOCAL)
		{
			unsigned short page = globals.usage_page;
			unsigned short usage = (unsigned short) unsigned_value;

			/* 4-byte usages carry their own usage page */
			if (data_size == 4)
				page = (unsigned short) (unsigned_value >> 16);

			switch (tag)
			{
				case LOCAL_USAGE:
					if (field.usage_count < HID_MAX_USAGES)
					{
						field.usage_pages[field.usage_count] = page;
						field.usages[field.usage_count] = usage;
						field.usage_count++;
					}
					break;
				case LOCAL_USAGE_MIN:
					field.has_range = 1;
					field.range_page = page;
					field.usage_min = usage;
					break;
				case LOCAL_USAGE_MAX:
					field.has_range = 1;
					field.range_page = page;
					field.usage_max = usage;
					break;
			}
			continue;
		}

		if (type != ITEM_TYPE_MAIN)
			continue;

		switch (tag)
		{
			case MAIN_COLLECTION:
				collection_depth++;
				if (collection_depth == 1 && unsigned_value == COLLECTION_APPLICATION)
				{
					field.app_page = 0;
					field.app_usage = 0;
					if (field.usage_count > 0)
					{
						field.app_page = field.usage_pages[0];
						field.app_usage = field.usages[0];
					}
				}
				break;

			case MAIN_END_COLLECTION:
				if (collection_depth > 0)
					collection_depth--;
				if (collection_depth == 0)
				{
					field.app_page = 0;
					field.app_usage = 0;
				}
				break;

			case MAIN_INPUT:
			case MAIN_OUTPUT:
				report_index = find_report (sizes, globals.report_id);
				if (report_index < 0)
					return 0;

				offset_table = sizes->input_bits;
				field.kind = HID_FIELD_INPUT;
				if (tag == MAIN_OUTPUT)
				{
					offset_table = sizes->output_bits;
					field.kind = HID_FIELD_OUTPUT;
				}

				end_bits = offset_table[report_index] + (unsigned long) globals.report_size * globals.report_count;
				if (end_bits > MAX_REPORT_BITS)
					return 0;

				field.report_id = globals.report_id;
				field.offset = offset_table[report_index];
				field.size = globals.report_size;
				field.count = globals.report_count;
				field.flags = (unsigned short) unsigned_value;
				field.logical_min = globals.logical_min;
				field.logical_max = globals.logical_max;

				if (!(field.flags & HID_FIELD_CONSTANT) && field.size > 0 && field.count > 0)
					callback (&field, context);

				offset_table[report_index] = (unsigned short) end_bits;
				break;

			case MAIN_FEATURE:
				break;
		}

		/* Local items only apply to the next main item */
		clear_locals ();
	}

	return 1;
}


/*
 * Usage of one element of a variable field. Explicit Usage items are
 * used in order (the last one repeats); otherwise the Usage Minimum/
 * Maximum range is walked. Returns 0 if the element has no usage.
 */
unsigned short
hid_field_usage (const struct hid_field *hid_field, short element, unsigned short *page)
{
	unsigned short usage;

	if (hid_field->usage_count > 0)
	{
		if (element >= hid_field->usage_count)
			element = hid_field->usage_count - 1;
		*page = hid_field->usage_pages[element];
		return hid_field->usages[element];
	}

	if (hid_field->has_range)
	{
		*page = hid_field->range_page;
		usage = hid_field->usage_min + element;
		if (usage > hid_field->usage_max)
			return 0;
		return usage;
	}

	*page = 0;
	return 0;
}


/* Length in bytes of an input or output report, including the report ID byte */
unsigned short
hid_report_bytes (const struct hid_report_sizes *sizes, unsigned char report_id, short output)
{
	unsigned short bits = 0;
	short index;

	for (index = 0; index < sizes->count; index++)
	{
		if (sizes->ids[index] != report_id)
			continue;

		bits = sizes->input_bits[index];
		if (output)
			bits = sizes->output_bits[index];
		break;
	}

	if (sizes->uses_report_ids)
		return (bits + 7) / 8 + 1;

	return (bits + 7) / 8;
}
