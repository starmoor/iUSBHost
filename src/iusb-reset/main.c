#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "iuh/libusb_dyn.h"
#include "iuh/usbrole.h"

static void print_usage(FILE *fp) {
    fprintf(fp,
        "iusb-reset %s (iUSBHost) - Reset a USB device or cycle the USB-C host port\n"
        "\n"
        "Usage:\n"
        "  iusb-reset <VID:PID | BUS/ADDR>   Send USB port reset (libusb_reset_device)\n"
        "  iusb-reset --port [--delay MS]    Cycle USB-C Data Role (Device -> Host)\n"
        "  iusb-reset --help\n"
        "\n"
        "Examples:\n"
        "  iusb-reset 1a86:7523              Soft-reset device by VID:PID\n"
        "  iusb-reset 0/3                    Soft-reset device by Bus/Address\n"
        "  iusb-reset --port --delay 800     Toggle USB-C port role to re-enumerate bus\n",
        IUH_VERSION);
}

static int reset_usb_port(unsigned delay_ms) {
    iuh_hpm_t *hpm = NULL;
    iuh_err_t err = iuh_hpm_open(&hpm, 0);
    if (err != IUH_OK) {
        fprintf(stderr, "iusb-reset: failed to open USB-C HPM: %s\n", iuh_strerror(err));
        return 1;
    }

    iuh_status_t st;
    err = iuh_hpm_get_status(hpm, &st);
    if (err != IUH_OK) {
        fprintf(stderr, "iusb-reset: failed to read port status: %s\n", iuh_strerror(err));
        iuh_hpm_close(hpm);
        return 1;
    }

    int orig_power = (int)st.power_role;
    uint8_t data1 = 0;

    printf("Cycling USB-C Data Role: Device -> wait %ums -> Host (%s)...\n",
           delay_ms, orig_power == IUH_POWER_ROLE_SOURCE ? "Source" : "Sink");

    err = iuh_set_roles(hpm, IUH_DATA_ROLE_DEVICE, -1, true, &data1);
    if (err != IUH_OK) {
        fprintf(stderr, "iusb-reset: swap to Device failed: %s (DATA1=0x%02x)\n",
                iuh_strerror(err), data1);
    }

    usleep((useconds_t)delay_ms * 1000U);

    err = iuh_set_roles(hpm, IUH_DATA_ROLE_HOST, orig_power, true, &data1);
    if (err != IUH_OK) {
        fprintf(stderr, "iusb-reset: swap back to Host failed: %s (DATA1=0x%02x)\n",
                iuh_strerror(err), data1);
        iuh_hpm_close(hpm);
        return 1;
    }

    if (iuh_hpm_get_status(hpm, &st) == IUH_OK) {
        printf("Port ready: Data=%s, Power=%s (raw=0x%08x)\n",
               st.data_role == IUH_DATA_ROLE_HOST ? "Host" : "Device",
               st.power_role == IUH_POWER_ROLE_SOURCE ? "Source" : "Sink",
               st.raw_status);
    }
    iuh_hpm_close(hpm);
    return 0;
}

int main(int argc, char **argv) {
    bool port_reset = false;
    unsigned delay_ms = 600;
    const char *target_str = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0) {
            port_reset = true;
        } else if (strcmp(argv[i], "--delay") == 0 && i + 1 < argc) {
            delay_ms = (unsigned)strtoul(argv[++i], NULL, 10);
            if (delay_ms < 100) delay_ms = 100;
            if (delay_ms > 10000) delay_ms = 10000;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(stdout);
            return 0;
        } else if (strcmp(argv[i], "-V") == 0 || strcmp(argv[i], "--version") == 0) {
            printf("iusb-reset %s\n", IUH_VERSION);
            return 0;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "iusb-reset: unknown option '%s'\n", argv[i]);
            return 2;
        } else {
            target_str = argv[i];
        }
    }

    if (port_reset) {
        return reset_usb_port(delay_ms);
    }

    if (!target_str) {
        print_usage(stderr);
        return 2;
    }

    iuh_usb_target_t target;
    if (!iuh_usb_parse_target(target_str, &target)) {
        fprintf(stderr, "iusb-reset: invalid target '%s' (expected VID:PID or BUS/ADDR)\n", target_str);
        return 2;
    }

    iuh_libusb_t usb;
    char err_buf[256];
    if (!iuh_libusb_load(&usb, err_buf, sizeof(err_buf))) {
        fprintf(stderr, "iusb-reset: failed to load libusb-1.0.0.dylib (%s)\n", err_buf);
        return 1;
    }

    libusb_context *ctx = NULL;
    int rc = usb.init(&ctx);
    if (rc != 0) {
        fprintf(stderr, "iusb-reset: libusb_init failed: %s\n", usb.strerror(rc));
        iuh_libusb_unload(&usb);
        return 1;
    }

    libusb_device **list = NULL;
    ssize_t cnt = usb.get_device_list(ctx, &list);
    if (cnt < 0) {
        fprintf(stderr, "iusb-reset: libusb_get_device_list failed: %s\n", usb.strerror((int)cnt));
        usb.exit(ctx);
        iuh_libusb_unload(&usb);
        return 1;
    }

    int exit_code = 1;
    bool found = false;
    for (ssize_t i = 0; i < cnt; i++) {
        struct libusb_device_descriptor desc;
        if (usb.get_device_descriptor(list[i], &desc) != 0) continue;
        if (!iuh_usb_match_target(&usb, list[i], &desc, &target)) continue;

        found = true;
        uint8_t bus  = usb.get_bus_number(list[i]);
        uint8_t addr = usb.get_device_address(list[i]);
        libusb_device_handle *h = NULL;
        rc = usb.open(list[i], &h);
        if (rc != 0 || !h) {
            fprintf(stderr, "iusb-reset: failed to open Bus %03u Device %03u (%04x:%04x): %s\n",
                    bus, addr, desc.idVendor, desc.idProduct, usb.strerror(rc));
            break;
        }

        rc = usb.reset_device(h);
        usb.close(h);
        if (rc == 0) {
            printf("Reset OK: Bus %03u Device %03u (%04x:%04x)\n",
                   bus, addr, desc.idVendor, desc.idProduct);
            exit_code = 0;
        } else if (rc == IUH_LIBUSB_ERROR_NOT_FOUND) {
            printf("Reset triggered re-enumeration: Bus %03u Device %03u (%04x:%04x)\n",
                   bus, addr, desc.idVendor, desc.idProduct);
            exit_code = 0;
        } else {
            fprintf(stderr, "iusb-reset: libusb_reset_device failed: %s\n", usb.strerror(rc));
        }
        break;
    }

    if (!found) {
        fprintf(stderr, "iusb-reset: device '%s' not found\n", target_str);
    }

    usb.free_device_list(list, 1);
    usb.exit(ctx);
    iuh_libusb_unload(&usb);
    return exit_code;
}
