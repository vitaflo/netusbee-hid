#
# USBHID - combined USB mouse/keyboard driver for TOS
#
# Builds USBHID.PRG against the pinned FreeMiNT checkout in ./freemint.
# Requires the m68k-atari-mint cross tools (gcc, binutils, mintbin, mintlib)
# in PATH, e.g. /opt/cross-mint/bin.
#

FREEMINT   ?= freemint
CROSS      ?= m68k-atari-mint-
CC          = $(CROSS)gcc
HOSTCC     ?= cc

USB_SRC     = $(FREEMINT)/sys/usb/src.km
TOS_COMMON  = $(USB_SRC)/tos-common
LIBKERN_DIR = $(FREEMINT)/sys/libkern
LIBKERN     = $(LIBKERN_DIR)/libkern000.a

BUILD       = build
TARGET      = $(BUILD)/USBHID.PRG
STAT_TARGET = $(BUILD)/USBSTAT.TOS
STRIPEX     = $(BUILD)/stripex

# Everything that goes on the Atari ends up in dist/
DIST        = dist
VERSION     = $(shell sed -n 's/^\#define USBHID_VERSION[^"]*"\(.*\)"/\1/p' src/usbhid.h)
ZIP         = $(DIST)/usbhid-$(VERSION).zip
DIST_AUTO   = $(DIST)/AUTO
DIST_FILES  = $(DIST_AUTO)/USB.PRG $(DIST_AUTO)/NETUS000.PRG $(DIST_AUTO)/USBHID.PRG \
              $(DIST_AUTO)/USBHID.INF $(DIST)/USBSTAT.TOS

# The official USB.PRG and NETUS000.PRG (68000 NetUSBee driver) are taken
# from the usb4tos snapshot built from the same FreeMiNT commit as the
# submodule, so the USB API versions always match.
USB4TOS_NAME = usb4tos-1-19-2afc6cd6
USB4TOS_URL  = https://atari.joska.no/snapshots/freemint/usb4tos/$(USB4TOS_NAME).zip
USB4TOS_ZIP  = $(BUILD)/$(USB4TOS_NAME).zip

MODEL       = -m68000 -mshort
DEFINES     = -D__KERNEL_MODULE__ -DMODULE_NAME=usbhid -DTOSONLY -DSTACKSIZE=8192
INCLUDES    = -I$(USB_SRC) -I$(FREEMINT)/sys
CFLAGS      = $(MODEL) -O2 -fomit-frame-pointer -fno-strict-aliasing -fno-builtin \
              -fgnu89-inline -Wall $(DEFINES) $(INCLUDES)
LDFLAGS     = $(MODEL) -nostdlib -s -Wl,--fatal-warnings -Wl,--entry,__start

# entry.S must be linked first so the driver also works as an HDDRIVER module
OBJECTS     = $(BUILD)/entry.o \
              $(BUILD)/setstack.o \
              $(BUILD)/crtinit.o \
              $(BUILD)/usbhid.o \
              $(BUILD)/mouse.o \
              $(BUILD)/keyboard.o \
              $(BUILD)/config.o \
              $(BUILD)/hiddesc.o \
              $(BUILD)/usbhid_int.o

HEADERS     = src/usbhid.h src/usbstat.h

vpath %.c src $(TOS_COMMON)
vpath %.S src $(TOS_COMMON)

.PHONY: all zip clean

all: $(DIST_FILES)

$(DIST_AUTO)/USBHID.PRG: $(TARGET) | $(DIST_AUTO)
	cp $< $@

$(DIST_AUTO)/USBHID.INF: src/USBHID.INF | $(DIST_AUTO)
	cp $< $@

$(DIST)/USBSTAT.TOS: $(STAT_TARGET) | $(DIST_AUTO)
	cp $< $@

$(DIST_AUTO)/USB.PRG: $(USB4TOS_ZIP) | $(DIST_AUTO)
	unzip -p $< '*/usb.prg' > $@

$(DIST_AUTO)/NETUS000.PRG: $(USB4TOS_ZIP) | $(DIST_AUTO)
	unzip -p $< '*/netus000.prg' > $@

$(USB4TOS_ZIP): | $(BUILD)
	curl -fsSL -o $@.part $(USB4TOS_URL)
	mv $@.part $@

$(DIST_AUTO):
	mkdir -p $(DIST_AUTO)

# Release archive with the same layout as dist/, named after USBHID_VERSION in src/usbhid.h
zip: $(DIST_FILES)
	rm -f $(ZIP)
	cd $(DIST) && zip -q -X usbhid-$(VERSION).zip AUTO/USB.PRG AUTO/NETUS000.PRG AUTO/USBHID.PRG AUTO/USBHID.INF USBSTAT.TOS

$(TARGET): $(OBJECTS) $(LIBKERN) $(STRIPEX)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) -L$(LIBKERN_DIR) -lkern000 -lgcc
	$(STRIPEX) $@

# USBSTAT is an ordinary TOS program built against mintlib
$(STAT_TARGET): src/usbstat.c src/usbstat.h | $(BUILD)
	$(CC) -m68000 -O2 -Wall -s -o $@ src/usbstat.c

$(BUILD)/%.o: %.c $(HEADERS) | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: %.S | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(LIBKERN):
	$(MAKE) -C $(LIBKERN_DIR) libkern000.a

$(STRIPEX): $(TOS_COMMON)/stripex.c | $(BUILD)
	$(HOSTCC) $< -o $@

$(BUILD):
	mkdir -p $(BUILD)

clean:
	rm -rf $(BUILD) $(DIST)
