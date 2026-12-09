#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iuh/libusb_dyn.h"
#include "iuh/usbrole.h"

static void print_usage(FILE *fp) {
    fprintf(fp,
        "iusb-xfer %s (iUSBHost) - Send raw USB control, bulk, or interrupt transfers\n"
        "\n"
        "Usage:\n"
        "  iusb-xfer [opts] ctrl <target> <bmReqType> <bReq> <wVal> <wIdx> <len | hex>\n"
        "  iusb-xfer [opts] bulk-in  <target> <iface> <ep> <len>\n"
        "  iusb-xfer [opts] bulk-out <target> <iface> <ep> <hex>\n"
        "  iusb-xfer [opts] intr-in  <target> <iface> <ep> <len> [--count N]\n"
        "\n"
        "Options:\n"
        "  --timeout <ms>    Transfer timeout in ms (default: 2000)\n"
        "  --raw             Output received bytes directly to stdout (no hexdump)\n"
        "  --count <N>       Number of packets to read for intr-in (default: 1)\n"
        "\n"
        "Target:\n"
        "  VID:PID (hex, e.g. 1a86:7523) or BUS/ADDR (dec, e.g. 0/3)\n"
        "\n"
        "Examples:\n"
        "  iusb-xfer ctrl 1a86:7523 0x80 0x06 0x0100 0x0000 18   # Read device descriptor\n"
        "  iusb-xfer ctrl 0403:6001 0x81 0x06 0x2200 0x0000 64   # Read interface descriptor\n",
        IUH_VERSION);
}

static int parse_hex_bytes(const char *hex, uint8_t *out, size_t max_len) {
    size_t n = 0;
    const char *p = hex;
    while (*p) {
        while (*p == ' ' || *p == ':' || *p == ',' || *p == '-') p++;
        if (!*p) break;
        if (!isxdigit((unsigned char)p[0]) || !isxdigit((unsigned char)p[1])) {
            return -1;
        }
        if (n >= max_len) return -1;
        char pair[3] = { p[0], p[1], '\0' };
        out[n++] = (uint8_t)strtoul(pair, NULL, 16);
        p += 2;
    }
    return (int)n;
}

static libusb_device_handle *open_target(const iuh_libusb_t *usb, libusb_context *ctx,
                                         const char *target_str) {
    iuh_usb_target_t t;
    if (!iuh_usb_parse_target(target_str, &t)) {
        fprintf(stderr, "iusb-xfer: invalid target '%s'\n", target_str);
        return NULL;
    }

    libusb_device **list = NULL;
    ssize_t cnt = usb->get_device_list(ctx, &list);
    if (cnt < 0) {
        fprintf(stderr, "iusb-xfer: get_device_list failed: %s\n", usb->strerror((int)cnt));
        return NULL;
    }

    libusb_device_handle *h = NULL;
    for (ssize_t i = 0; i < cnt; i++) {
        struct libusb_device_descriptor desc;
        if (usb->get_device_descriptor(list[i], &desc) != 0) continue;
        if (!iuh_usb_match_target(usb, list[i], &desc, &t)) continue;
        int rc = usb->open(list[i], &h);
        if (rc != 0) {
            fprintf(stderr, "iusb-xfer: libusb_open failed: %s\n", usb->strerror(rc));
            h = NULL;
        }
        break;
    }
    usb->free_device_list(list, 1);
    if (!h) {
        fprintf(stderr, "iusb-xfer: device '%s' not found or could not be opened\n", target_str);
    }
    return h;
}

int main(int argc, char **argv) {
    unsigned timeout_ms = 2000;
    bool raw_out = false;
    int count = 1;

    int argi = 1;
    while (argi < argc && argv[argi][0] == '-') {
        if (strcmp(argv[argi], "--timeout") == 0 && argi + 1 < argc) {
            timeout_ms = (unsigned)strtoul(argv[++argi], NULL, 10);
        } else if (strcmp(argv[argi], "--raw") == 0) {
            raw_out = true;
        } else if (strcmp(argv[argi], "--count") == 0 && argi + 1 < argc) {
            count = atoi(argv[++argi]);
            if (count < 1) count = 1;
        } else if (strcmp(argv[argi], "-h") == 0 || strcmp(argv[argi], "--help") == 0) {
            print_usage(stdout);
            return 0;
        } else if (strcmp(argv[argi], "-V") == 0 || strcmp(argv[argi], "--version") == 0) {
            printf("iusb-xfer %s\n", IUH_VERSION);
            return 0;
        } else {
            fprintf(stderr, "iusb-xfer: unknown option '%s'\n", argv[argi]);
            return 2;
        }
        argi++;
    }

    if (argi >= argc) {
        print_usage(stderr);
        return 2;
    }
    const char *mode = argv[argi++];

    iuh_libusb_t usb;
    char err_buf[256];
    if (!iuh_libusb_load(&usb, err_buf, sizeof(err_buf))) {
        fprintf(stderr, "iusb-xfer: failed to load libusb-1.0.0.dylib (%s)\n", err_buf);
        return 1;
    }

    libusb_context *ctx = NULL;
    int rc = usb.init(&ctx);
    if (rc != 0) {
        fprintf(stderr, "iusb-xfer: libusb_init failed: %s\n", usb.strerror(rc));
        iuh_libusb_unload(&usb);
        return 1;
    }

    int exit_code = 1;
    uint8_t buf[65536];

    if (strcmp(mode, "ctrl") == 0) {
        if (argc - argi < 5) {
            fprintf(stderr, "Usage: iusb-xfer ctrl <target> <bmReqType> <bReq> <wVal> <wIdx> [len|hex]\n");
            goto done;
        }
        const char *target = argv[argi++];
        uint8_t  bmReqType = (uint8_t)strtoul(argv[argi++], NULL, 0);
        uint8_t  bRequest  = (uint8_t)strtoul(argv[argi++], NULL, 0);
        uint16_t wValue    = (uint16_t)strtoul(argv[argi++], NULL, 0);
        uint16_t wIndex    = (uint16_t)strtoul(argv[argi++], NULL, 0);
        bool is_in = (bmReqType & 0x80) != 0;
        uint16_t wLength = 0;

        if (argi < argc) {
            if (is_in) {
                unsigned long l = strtoul(argv[argi++], NULL, 0);
                if (l > sizeof(buf)) l = sizeof(buf);
                wLength = (uint16_t)l;
            } else {
                int n = parse_hex_bytes(argv[argi++], buf, sizeof(buf));
                if (n < 0) {
                    fprintf(stderr, "iusb-xfer: invalid hex payload\n");
                    goto done;
                }
                wLength = (uint16_t)n;
            }
        }

        libusb_device_handle *h = open_target(&usb, ctx, target);
        if (!h) goto done;

        rc = usb.control_transfer(h, bmReqType, bRequest, wValue, wIndex, buf, wLength, timeout_ms);
        usb.close(h);
        if (rc < 0) {
            fprintf(stderr, "iusb-xfer: control_transfer failed: %s\n", usb.strerror(rc));
            goto done;
        }
        if (is_in) {
            if (raw_out) {
                fwrite(buf, 1, (size_t)rc, stdout);
            } else {
                printf("Control IN: %d byte(s)\n", rc);
                iuh_hexdump(stdout, buf, (size_t)rc);
            }
        } else {
            printf("Control OUT: %d byte(s) sent\n", rc);
        }
        exit_code = 0;
    } else if (strcmp(mode, "bulk-in") == 0 || strcmp(mode, "bulk-out") == 0 || strcmp(mode, "intr-in") == 0) {
        if (argc - argi < 4) {
            fprintf(stderr, "Usage: iusb-xfer %s <target> <iface> <ep> <len|hex>\n", mode);
            goto done;
        }
        const char *target = argv[argi++];
        int iface          = (int)strtol(argv[argi++], NULL, 0);
        uint8_t ep         = (uint8_t)strtoul(argv[argi++], NULL, 0);
        const char *arg4   = argv[argi++];

        while (argi < argc) {
            if (strcmp(argv[argi], "--count") == 0 && argi + 1 < argc) {
                count = atoi(argv[++argi]);
            }
            argi++;
        }

        libusb_device_handle *h = open_target(&usb, ctx, target);
        if (!h) goto done;

        if (usb.set_auto_detach_kernel_driver) {
            usb.set_auto_detach_kernel_driver(h, 1);
        }
        rc = usb.claim_interface(h, iface);
        if (rc != 0) {
            fprintf(stderr, "iusb-xfer: claim_interface(%d) failed: %s\n", iface, usb.strerror(rc));
            usb.close(h);
            goto done;
        }

        if (strcmp(mode, "bulk-out") == 0) {
            int n = parse_hex_bytes(arg4, buf, sizeof(buf));
            if (n < 0) {
                fprintf(stderr, "iusb-xfer: invalid hex payload\n");
                usb.release_interface(h, iface);
                usb.close(h);
                goto done;
            }
            int xfer = 0;
            rc = usb.bulk_transfer(h, ep, buf, n, &xfer, timeout_ms);
            if (rc != 0) {
                fprintf(stderr, "iusb-xfer: bulk_transfer OUT failed: %s\n", usb.strerror(rc));
            } else {
                printf("Bulk OUT (ep 0x%02x): %d byte(s) sent\n", ep, xfer);
                exit_code = 0;
            }
        } else {
            int req_len = (int)strtol(arg4, NULL, 0);
            if (req_len < 1) req_len = 1;
            if ((size_t)req_len > sizeof(buf)) req_len = (int)sizeof(buf);
            bool is_intr = (strcmp(mode, "intr-in") == 0);
            int ok_cnt = 0;
            for (int c = 0; c < count; c++) {
                int xfer = 0;
                rc = is_intr
                    ? usb.interrupt_transfer(h, ep, buf, req_len, &xfer, timeout_ms)
                    : usb.bulk_transfer(h, ep, buf, req_len, &xfer, timeout_ms);
                if (rc != 0) {
                    fprintf(stderr, "iusb-xfer: %s IN failed: %s\n",
                            is_intr ? "interrupt_transfer" : "bulk_transfer", usb.strerror(rc));
                    break;
                }
                ok_cnt++;
                if (raw_out) {
                    fwrite(buf, 1, (size_t)xfer, stdout);
                    fflush(stdout);
                } else {
                    printf("%s IN (ep 0x%02x, #%d): %d byte(s)\n",
                           is_intr ? "Intr" : "Bulk", ep, c + 1, xfer);
                    iuh_hexdump(stdout, buf, (size_t)xfer);
                }
            }
            if (ok_cnt > 0) exit_code = 0;
        }

        usb.release_interface(h, iface);
        usb.close(h);
    } else {
        fprintf(stderr, "iusb-xfer: unknown subcommand '%s'\n", mode);
    }

done:
    usb.exit(ctx);
    iuh_libusb_unload(&usb);
    return exit_code;
}
