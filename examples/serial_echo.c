/*
 * Minimal C example consuming libiuh.a (iUSBHost L1 Serial C ABI).
 *
 * Build (cross-compile for iOS arm64 after `make`):
 *   clang -arch arm64 -isysroot $THEOS/sdks/iPhoneOS16.5.sdk \
 *         -miphoneos-version-min=14.0 -Iinclude \
 *         examples/serial_echo.c build/arm64/libiuh.a \
 *         -framework CoreFoundation -framework IOKit -o serial_echo
 */
#include <stdio.h>
#include <string.h>

#include "iuh/serial.h"

int main(void) {
    iuh_libusb_t usb;
    char err[256];
    if (!iuh_libusb_load(&usb, err, sizeof(err))) {
        fprintf(stderr, "Failed to load libusb: %s\n", err);
        return 1;
    }

    libusb_context *ctx = NULL;
    if (usb.init(&ctx) != 0) {
        iuh_libusb_unload(&usb);
        return 1;
    }

    libusb_device **devs = NULL;
    ssize_t cnt = usb.get_device_list(ctx, &devs);
    iuh_serial_t ser;
    bool opened = false;

    for (ssize_t i = 0; i < cnt && !opened; i++) {
        struct libusb_device_descriptor desc;
        if (usb.get_device_descriptor(devs[i], &desc) != 0) continue;
        if (iuh_ser_detect(&usb, devs[i], &desc, NULL, NULL, NULL, NULL, NULL) == IUH_SER_DRV_NONE)
            continue;
        if (iuh_ser_open(&ser, &usb, devs[i], &desc, IUH_SER_DRV_NONE) == 0) {
            opened = true;
        }
    }
    usb.free_device_list(devs, 1);

    if (!opened) {
        fprintf(stderr, "No USB-Serial device found.\n");
        usb.exit(ctx);
        iuh_libusb_unload(&usb);
        return 1;
    }

    iuh_line_cfg_t cfg = {
        .baud = 115200, .data_bits = 8, .parity = IUH_PARITY_NONE, .stop_bits = 1
    };
    iuh_ser_set_line(&ser, &cfg);
    iuh_ser_set_dtr_rts(&ser, true, true);

    printf("Connected %04x:%04x (%s, path=%s) at %u 8N1\n",
           ser.vid, ser.pid, iuh_ser_drv_name(ser.driver), ser.port_path, cfg.baud);

    uint8_t buf[256];
    for (int i = 0; i < 20; i++) {
        int n = iuh_ser_read(&ser, buf, sizeof(buf), 200);
        if (n < 0) {
            fprintf(stderr, "Read error (%s): %s\n",
                    iuh_ser_is_disconnect_err(n) ? "disconnected" : "fatal",
                    usb.strerror(n));
            break;
        }
        if (n > 0) {
            fwrite(buf, 1, (size_t)n, stdout);
            fflush(stdout);
        }
    }

    iuh_ser_close(&ser);
    usb.exit(ctx);
    iuh_libusb_unload(&usb);
    return 0;
}
