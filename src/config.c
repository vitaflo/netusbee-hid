/*
 * USBHID - combined USB mouse/keyboard class driver for TOS
 *
 * Configuration: defaults and USBHID.INF parser.
 *
 * File format: one "NAME = VALUE" per line, ';' or '#' start a comment.
 * Names and values are case-insensitive.
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See COPYING.GPL for details.
 */

#include "usbhid.h"

#define MAX_CONFIG_SIZE		8192L

struct hid_config config;

static const char *CONFIG_PATHS[] = {
	"\\AUTO\\USBHID.INF",
	"\\USBHID.INF",
	NULL
};

struct named_key
{
	const char *name;
	unsigned short keyspec;
};

static const struct named_key NAMED_KEYS[] = {
	{ "NONE",       KEYSPEC_NONE },
	{ "OFF",        KEYSPEC_NONE },
	{ "LEFT",       ACTION_LEFT },
	{ "RIGHT",      ACTION_RIGHT },
	{ "DCLICK",     ACTION_DOUBLE_CLICK },
	{ "UP",         0x48 },
	{ "DOWN",       0x50 },
	{ "ARROWLEFT",  0x4b },
	{ "ARROWRIGHT", 0x4d },
	{ "HELP",       0x62 },
	{ "UNDO",       0x61 },
	{ "RETURN",     0x1c },
	{ "ENTER",      0x72 },
	{ "ESC",        0x01 },
	{ "SPACE",      0x39 },
	{ "TAB",        0x0f },
	{ "BACKSPACE",  0x0e },
	{ "DELETE",     0x53 },
	{ "INSERT",     0x52 },
	{ "HOME",       0x47 },
	{ NULL,         0 }
};


void
config_set_defaults (void)
{
	config.mouse_speed_x = 100;
	config.mouse_speed_y = 100;
	config.accel_threshold = 0;
	config.accel_percent = 100;
	config.invert_x = 0;
	config.invert_y = 0;
	config.swap_buttons = 0;
	config.button_action[0] = ACTION_DOUBLE_CLICK;			/* middle */
	config.button_action[1] = KEYSPEC_SHIFT | 0x50;			/* back: page down */
	config.button_action[2] = KEYSPEC_SHIFT | 0x48;			/* forward: page up */
	config.wheel_up = 0x48;
	config.wheel_down = 0x50;
	config.wheel_left = 0x4b;
	config.wheel_right = 0x4d;
	config.wheel_lines = 3;
	config.mouse_poll_rate = 50;
	config.keyboard_poll_rate = 25;
	config.idle_delay_ms = 150;
	config.mouse_idle_poll_rate = 25;
	config.keyboard_idle_poll_rate = 25;
	config.unused_poll_rate = 2;
	config.allow_interrupts = 1;
	keyboard_default_map (config.key_map);
	config.stats = 0;
	config.quiet = 0;
	config.debug = 0;
}


/*
 * --- String helpers (no libc in a TSR) ------------------------------------
 */

static char
to_upper (char character)
{
	if (character >= 'a' && character <= 'z')
		return character - 'a' + 'A';

	return character;
}


static short
is_space (char character)
{
	return character == ' ' || character == '\t' || character == '\r';
}


static short
equals (const char *first, const char *second)
{
	while (*first && *second)
	{
		if (to_upper (*first) != to_upper (*second))
			return 0;
		first++;
		second++;
	}

	return *first == *second;
}


static char *
trim (char *text)
{
	char *end;

	while (is_space (*text))
		text++;

	end = text;
	while (*end)
		end++;
	while (end > text && is_space (end[-1]))
		end--;
	*end = '\0';

	return text;
}


static void
warn (const char *message, const char *detail)
{
	c_conws ("USBHID.INF: ");
	c_conws (message);
	c_conws (detail);
	c_conws ("\r\n");
}


/*
 * --- Value parsers --------------------------------------------------------
 */

static short
parse_decimal (const char *text, long *value)
{
	long result = 0;
	short negative = 0;

	if (*text == '-')
	{
		negative = 1;
		text++;
	}

	if (*text == '\0')
		return 0;

	while (*text)
	{
		if (*text < '0' || *text > '9')
			return 0;
		result = result * 10 + (*text - '0');
		if (result > 100000L)
			return 0;
		text++;
	}

	if (negative)
		result = -result;

	*value = result;
	return 1;
}


static short
parse_hex (const char *text, long *value)
{
	long result = 0;
	char character;

	if (text[0] == '$')
		text++;
	else if (text[0] == '0' && to_upper (text[1]) == 'X')
		text += 2;

	if (*text == '\0')
		return 0;

	while (*text)
	{
		character = to_upper (*text);

		if (character >= '0' && character <= '9')
			result = result * 16 + (character - '0');
		else if (character >= 'A' && character <= 'F')
			result = result * 16 + (character - 'A' + 10);
		else
			return 0;

		if (result > 0xffffL)
			return 0;
		text++;
	}

	*value = result;
	return 1;
}


static short
parse_boolean (const char *text, short *value)
{
	if (equals (text, "1") || equals (text, "YES") || equals (text, "ON") || equals (text, "TRUE"))
	{
		*value = 1;
		return 1;
	}

	if (equals (text, "0") || equals (text, "NO") || equals (text, "OFF") || equals (text, "FALSE"))
	{
		*value = 0;
		return 1;
	}

	return 0;
}


static short
parse_range (const char *text, long minimum, long maximum, short *value)
{
	long number;

	if (!parse_decimal (text, &number))
		return 0;
	if (number < minimum || number > maximum)
		return 0;

	*value = (short) number;
	return 1;
}


static short
lookup_named_key (const char *text, unsigned short *keyspec)
{
	short index;

	for (index = 0; NAMED_KEYS[index].name != NULL; index++)
	{
		if (equals (text, NAMED_KEYS[index].name))
		{
			*keyspec = NAMED_KEYS[index].keyspec;
			return 1;
		}
	}

	return 0;
}


/*
 * Key spec: [S+][C+][A+]<scancode in hex or key name>, or NONE/LEFT/RIGHT/DCLICK.
 * Examples: 48, S+50, C+A+1E, HELP, DCLICK
 */
static short
parse_keyspec (char *text, unsigned short *keyspec)
{
	unsigned short modifiers = 0;
	unsigned short named;
	long scancode;

	while (text[0] != '\0' && text[1] == '+')
	{
		switch (to_upper (text[0]))
		{
			case 'S':
				modifiers |= KEYSPEC_SHIFT;
				break;
			case 'C':
				modifiers |= KEYSPEC_CONTROL;
				break;
			case 'A':
				modifiers |= KEYSPEC_ALTERNATE;
				break;
			default:
				return 0;
		}
		text += 2;
	}

	if (lookup_named_key (text, &named))
	{
		if (named >= ACTION_BASE || named == KEYSPEC_NONE)
		{
			if (modifiers)
				return 0;
			*keyspec = named;
			return 1;
		}

		*keyspec = named | modifiers;
		return 1;
	}

	if (!parse_hex (text, &scancode))
		return 0;
	if (scancode < 1 || scancode > KEYSPEC_SCANCODE)
		return 0;

	*keyspec = (unsigned short) scancode | modifiers;
	return 1;
}


static short
parse_key_only (char *text, unsigned short *keyspec)
{
	if (!parse_keyspec (text, keyspec))
		return 0;

	/* wheel directions and keys can only send keys, not mouse actions */
	if (*keyspec >= ACTION_BASE)
		return 0;

	return 1;
}


/* KEY = <USB usage in hex>, <key spec> */
static short
parse_key_mapping (char *text)
{
	unsigned short keyspec;
	char *separator = text;
	long usage;

	while (*separator && *separator != ',')
		separator++;

	if (*separator != ',')
		return 0;

	*separator = '\0';

	if (!parse_hex (trim (text), &usage))
		return 0;
	if (usage < 1 || usage >= KEYMAP_SIZE)
		return 0;
	if (!parse_key_only (trim (separator + 1), &keyspec))
		return 0;

	config.key_map[usage] = keyspec;
	return 1;
}


/*
 * --- Settings -------------------------------------------------------------
 */

static void
apply_setting (const char *name, char *value)
{
	short valid = 0;
	short number;

	if (equals (name, "MOUSE_SPEED"))
	{
		valid = parse_range (value, 1, 800, &number);
		if (valid)
		{
			config.mouse_speed_x = number;
			config.mouse_speed_y = number;
		}
	}
	else if (equals (name, "MOUSE_SPEED_X"))
		valid = parse_range (value, 1, 800, &config.mouse_speed_x);
	else if (equals (name, "MOUSE_SPEED_Y"))
		valid = parse_range (value, 1, 800, &config.mouse_speed_y);
	else if (equals (name, "MOUSE_ACCEL"))
		valid = parse_range (value, 100, 800, &config.accel_percent);
	else if (equals (name, "MOUSE_ACCEL_THRESHOLD"))
		valid = parse_range (value, 0, 127, &config.accel_threshold);
	else if (equals (name, "MOUSE_INVERT_X"))
		valid = parse_boolean (value, &config.invert_x);
	else if (equals (name, "MOUSE_INVERT_Y"))
		valid = parse_boolean (value, &config.invert_y);
	else if (equals (name, "MOUSE_SWAP_BUTTONS"))
		valid = parse_boolean (value, &config.swap_buttons);
	else if (equals (name, "MOUSE_BUTTON3"))
		valid = parse_keyspec (value, &config.button_action[0]);
	else if (equals (name, "MOUSE_BUTTON4"))
		valid = parse_keyspec (value, &config.button_action[1]);
	else if (equals (name, "MOUSE_BUTTON5"))
		valid = parse_keyspec (value, &config.button_action[2]);
	else if (equals (name, "MOUSE_POLL"))
		valid = parse_range (value, 10, 200, &config.mouse_poll_rate);
	else if (equals (name, "WHEEL_UP"))
		valid = parse_key_only (value, &config.wheel_up);
	else if (equals (name, "WHEEL_DOWN"))
		valid = parse_key_only (value, &config.wheel_down);
	else if (equals (name, "WHEEL_LEFT"))
		valid = parse_key_only (value, &config.wheel_left);
	else if (equals (name, "WHEEL_RIGHT"))
		valid = parse_key_only (value, &config.wheel_right);
	else if (equals (name, "WHEEL_LINES"))
		valid = parse_range (value, 1, 10, &config.wheel_lines);
	else if (equals (name, "KEYBOARD_POLL"))
		valid = parse_range (value, 10, 200, &config.keyboard_poll_rate);
	else if (equals (name, "IDLE_DELAY"))
		valid = parse_range (value, 0, 5000, &config.idle_delay_ms);
	else if (equals (name, "MOUSE_IDLE_POLL"))
		valid = parse_range (value, 1, 200, &config.mouse_idle_poll_rate);
	else if (equals (name, "KEYBOARD_IDLE_POLL"))
		valid = parse_range (value, 1, 200, &config.keyboard_idle_poll_rate);
	else if (equals (name, "UNUSED_POLL"))
		valid = parse_range (value, 1, 200, &config.unused_poll_rate);
	else if (equals (name, "KEY"))
		valid = parse_key_mapping (value);
	else if (equals (name, "ALLOW_INTERRUPTS"))
		valid = parse_boolean (value, &config.allow_interrupts);
	else if (equals (name, "STATS"))
		valid = parse_boolean (value, &config.stats);
	else if (equals (name, "QUIET"))
		valid = parse_boolean (value, &config.quiet);
	else if (equals (name, "DEBUG"))
		valid = parse_boolean (value, &config.debug);
	else
	{
		warn ("unknown setting ", name);
		return;
	}

	if (!valid)
		warn ("invalid value for ", name);
}


static void
parse_line (char *line)
{
	char *separator;
	char *name;
	char *value;
	char *cursor;

	for (cursor = line; *cursor; cursor++)
	{
		if (*cursor == ';' || *cursor == '#')
		{
			*cursor = '\0';
			break;
		}
	}

	line = trim (line);
	if (*line == '\0')
		return;

	separator = line;
	while (*separator && *separator != '=')
		separator++;

	if (*separator != '=')
	{
		warn ("missing '=' in line: ", line);
		return;
	}

	*separator = '\0';
	name = trim (line);
	value = trim (separator + 1);

	apply_setting (name, value);
}


static void
parse_buffer (char *text, long length)
{
	char *line = text;
	long index;

	text[length] = '\0';

	for (index = 0; index <= length; index++)
	{
		if (text[index] == '\n' || text[index] == '\0')
		{
			text[index] = '\0';
			parse_line (line);
			line = &text[index + 1];
		}
	}
}


void
config_load (void)
{
	char *buffer;
	long handle = -1;
	long length;
	short index;

	for (index = 0; CONFIG_PATHS[index] != NULL; index++)
	{
		handle = Fopen (CONFIG_PATHS[index], 0);
		if (handle >= 0)
			break;
	}

	if (handle < 0)
		return;

	buffer = (char *) Malloc (MAX_CONFIG_SIZE + 1);
	if ((long) buffer <= 0)
	{
		Fclose ((short) handle);
		return;
	}

	length = Fread ((short) handle, MAX_CONFIG_SIZE, buffer);
	Fclose ((short) handle);

	if (length > 0)
		parse_buffer (buffer, length);

	Mfree (buffer);
}
