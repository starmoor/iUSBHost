ARCH     ?= arm64
MIN_IOS  ?= 14.0
THEOS    ?= $(HOME)/theos
SDK      ?= $(THEOS)/sdks/iPhoneOS16.5.sdk

CC       := clang
AR       := ar
BUILD    := build/$(ARCH)

CFLAGS   := -arch $(ARCH) -isysroot $(SDK) -miphoneos-version-min=$(MIN_IOS) \
            -O2 -Wall -Wextra -Iinclude
OBJCFLAGS := $(CFLAGS) -fobjc-arc
LDFLAGS  := -arch $(ARCH) -isysroot $(SDK) -miphoneos-version-min=$(MIN_IOS)

LIBIUH      := $(BUILD)/libiuh.a
USBROLE     := $(BUILD)/usbrole
IUSB_GRANT  := $(BUILD)/iusb-grant
IUSB_LS     := $(BUILD)/iusb-ls
IUSB_RESET  := $(BUILD)/iusb-reset
IUSB_XFER   := $(BUILD)/iusb-xfer
IUSB_WATCH  := $(BUILD)/iusb-watch
IUSB_SERIAL := $(BUILD)/iusb-serial

COMMON_HDRS := include/iuh/usbrole.h include/iuh/jbpath.h include/iuh/libusb_dyn.h include/iuh/serial.h

.PHONY: all clean

all: $(LIBIUH) $(USBROLE) $(IUSB_GRANT) $(IUSB_LS) $(IUSB_RESET) $(IUSB_XFER) $(IUSB_WATCH) $(IUSB_SERIAL)

$(BUILD):
	@mkdir -p $(BUILD)

$(BUILD)/usbrole_lib.o: src/libiuh/usbrole.c include/iuh/usbrole.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/serial_lib.o: src/libiuh/serial.c include/iuh/serial.h include/iuh/libusb_dyn.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(LIBIUH): $(BUILD)/usbrole_lib.o $(BUILD)/serial_lib.o
	$(AR) rcs $@ $^

$(USBROLE): src/usbrole/main.c $(LIBIUH) | $(BUILD)
	$(CC) $(CFLAGS) $< $(LIBIUH) $(LDFLAGS) -framework CoreFoundation -framework IOKit -o $@

$(IUSB_GRANT): src/iusb-grant/main.m $(COMMON_HDRS) | $(BUILD)
	$(CC) $(OBJCFLAGS) $< $(LDFLAGS) -framework Foundation -o $@

$(IUSB_LS): src/iusb-ls/main.c $(COMMON_HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $< $(LDFLAGS) -o $@

$(IUSB_RESET): src/iusb-reset/main.c $(LIBIUH) $(COMMON_HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $< $(LIBIUH) $(LDFLAGS) -framework CoreFoundation -framework IOKit -o $@

$(IUSB_XFER): src/iusb-xfer/main.c $(COMMON_HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $< $(LDFLAGS) -o $@

$(IUSB_WATCH): src/iusb-watch/main.c $(LIBIUH) $(COMMON_HDRS) | $(BUILD)
	$(CC) $(CFLAGS) $< $(LIBIUH) $(LDFLAGS) -framework CoreFoundation -framework IOKit -o $@

$(IUSB_SERIAL): src/iusb-serial/main.c src/iusb-serial/ctl.c src/iusb-serial/ctl.h src/iusb-serial/hub.c src/iusb-serial/hub.h $(LIBIUH) $(COMMON_HDRS) | $(BUILD)
	$(CC) $(CFLAGS) src/iusb-serial/main.c src/iusb-serial/ctl.c src/iusb-serial/hub.c $(LIBIUH) $(LDFLAGS) -framework CoreFoundation -framework IOKit -lpthread -o $@

clean:
	rm -rf build dist
