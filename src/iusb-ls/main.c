#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iuh/libusb_dyn.h"
#include "iuh/usbrole.h"

static const char *ep_type_str(uint8_t bmAttributes) {
    switch (bmAttributes & 0x03) {
    case 0: return "Control";
    case 1: return "Isochronous";
    case 2: return "Bulk";
    case 3: return "Interrupt";
    default: return "?";
    }
}

static void print_json_str(const char *s) {
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)s; p && *p; p++) {
        if (*p == '"' || *p == '\\') {
            putchar('\\');
            putchar(*p);
        } else if (*p >= 0x20 && *p <= 0x7e) {
            putchar(*p);
        }
    }
    putchar('"');
}

static void print_usage(FILE *fp) {
    fprintf(fp,
        "iusb-ls %s (iUSBHost) - List USB devices via Procursus libusb-1.0\n"
        "\n"
        "Usage:\n"
        "  iusb-ls [-v | -vv] [-d VID:PID | BUS/ADDR] [--json]\n"
        "  iusb-ls --help\n"
        "\n"
        "Options:\n"
        "  -v, --verbose      Show interfaces, serial number, speed, and power\n"
        "  -vv                Also show all alt-settings and endpoint descriptors\n"
        "  -d <target>        Filter by VID:PID (hex) or BUS/ADDR (dec)\n"
        "  --json             Output device list as JSON\n",
        IUH_VERSION);
}

int main(int argc, char **argv) {
    int verbosity = 0;
    bool json = false;
    bool has_filter = false;
    iuh_usb_target_t filter;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--verbose") == 0) {
            verbosity = verbosity < 1 ? 1 : verbosity + 1;
        } else if (strcmp(argv[i], "-vv") == 0) {
            verbosity = 2;
        } else if (strcmp(argv[i], "--json") == 0) {
            json = true;
        } else if ((strcmp(argv[i], "-d") == 0 || strcmp(argv[i], "--device") == 0) && i + 1 < argc) {
            if (!iuh_usb_parse_target(argv[++i], &filter)) {
                fprintf(stderr, "iusb-ls: invalid target '%s' (expected VID:PID or BUS/ADDR)\n", argv[i]);
                return 2;
            }
            has_filter = true;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(stdout);
            return 0;
        } else if (strcmp(argv[i], "-V") == 0 || strcmp(argv[i], "--version") == 0) {
            printf("iusb-ls %s\n", IUH_VERSION);
            return 0;
        } else {
            fprintf(stderr, "iusb-ls: unknown option '%s'\n", argv[i]);
            return 2;
        }
    }

    iuh_libusb_t usb;
    char err_buf[256];
    if (!iuh_libusb_load(&usb, err_buf, sizeof(err_buf))) {
        fprintf(stderr, "iusb-ls: failed to load libusb-1.0.0.dylib (%s)\n", err_buf);
        fprintf(stderr, "Hint: install libusb-1.0-0 from Procursus (apt install libusb-1.0-0)\n");
        return 1;
    }

    libusb_context *ctx = NULL;
    int rc = usb.init(&ctx);
    if (rc != 0) {
        fprintf(stderr, "iusb-ls: libusb_init failed: %s\n", usb.strerror(rc));
        iuh_libusb_unload(&usb);
        return 1;
    }

    libusb_device **list = NULL;
    ssize_t cnt = usb.get_device_list(ctx, &list);
    if (cnt < 0) {
        fprintf(stderr, "iusb-ls: libusb_get_device_list failed: %s\n", usb.strerror((int)cnt));
        usb.exit(ctx);
        iuh_libusb_unload(&usb);
        return 1;
    }

    if (json) {
        printf("[\n");
    }

    ssize_t matched = 0;
    for (ssize_t i = 0; i < cnt; i++) {
        libusb_device *dev = list[i];
        struct libusb_device_descriptor desc;
        if (usb.get_device_descriptor(dev, &desc) != 0) {
            continue;
        }
        if (has_filter && !iuh_usb_match_target(&usb, dev, &desc, &filter)) {
            continue;
        }

        uint8_t bus  = usb.get_bus_number(dev);
        uint8_t addr = usb.get_device_address(dev);
        uint8_t port = usb.get_port_number ? usb.get_port_number(dev) : 0;
        int speed    = usb.get_device_speed ? usb.get_device_speed(dev) : IUH_LIBUSB_SPEED_UNKNOWN;

        unsigned char mfg[128] = {0};
        unsigned char prod[128] = {0};
        unsigned char ser[128] = {0};

        libusb_device_handle *h = NULL;
        if (usb.open(dev, &h) == 0 && h) {
            if (desc.iManufacturer) {
                usb.get_string_descriptor_ascii(h, desc.iManufacturer, mfg, sizeof(mfg) - 1);
            }
            if (desc.iProduct) {
                usb.get_string_descriptor_ascii(h, desc.iProduct, prod, sizeof(prod) - 1);
            }
            if (desc.iSerialNumber) {
                usb.get_string_descriptor_ascii(h, desc.iSerialNumber, ser, sizeof(ser) - 1);
            }
            usb.close(h);
        }

        if (json) {
            if (matched > 0) printf(",\n");
            printf("  {\"bus\":%u,\"addr\":%u,\"port\":%u,\"vid\":\"%04x\",\"pid\":\"%04x\","
                   "\"speed\":", bus, addr, port, desc.idVendor, desc.idProduct);
            print_json_str(iuh_usb_speed_str(speed));
            printf(",\"manufacturer\":");
            print_json_str((const char *)mfg);
            printf(",\"product\":");
            print_json_str((const char *)prod);
            printf(",\"serial\":");
            print_json_str((const char *)ser);
            printf(",\"interfaces\":[");
            struct libusb_config_descriptor *cfg = NULL;
            if (usb.get_active_config_descriptor(dev, &cfg) == 0 && cfg) {
                for (uint8_t k = 0; k < cfg->bNumInterfaces; k++) {
                    const struct libusb_interface *itf = &cfg->interface[k];
                    if (itf->num_altsetting > 0) {
                        const struct libusb_interface_descriptor *alt = &itf->altsetting[0];
                        if (k > 0) printf(",");
                        printf("{\"num\":%u,\"class\":\"%02x\",\"subclass\":\"%02x\",\"proto\":\"%02x\",\"endpoints\":%u,\"hint\":",
                               alt->bInterfaceNumber, alt->bInterfaceClass,
                               alt->bInterfaceSubClass, alt->bInterfaceProtocol,
                               alt->bNumEndpoints);
                        print_json_str(iuh_usb_iface_hint(alt->bInterfaceClass,
                                                          alt->bInterfaceSubClass,
                                                          alt->bInterfaceProtocol));
                        printf("}");
                    }
                }
                usb.free_config_descriptor(cfg);
            }
            printf("]}");
            matched++;
            continue;
        }

        const char *vhint = iuh_usb_vendor_hint(desc.idVendor);
        printf("Bus %03u Device %03u: ID %04x:%04x", bus, addr, desc.idVendor, desc.idProduct);
        if (mfg[0])        printf(" %s", mfg);
        else if (vhint[0]) printf(" [%s]", vhint);
        if (prod[0])       printf(" %s", prod);
        printf("\n");

        if (verbosity >= 1) {
            struct libusb_config_descriptor *cfg = NULL;
            int cfg_rc = usb.get_active_config_descriptor(dev, &cfg);
            unsigned max_ma = (cfg_rc == 0 && cfg) ? (unsigned)cfg->MaxPower * 2U : 0U;

            printf("  USB %x.%02x  Speed=%s  Port=%u  MaxPower=%umA  Class=%02x/%02x/%02x  Serial=%s\n",
                   desc.bcdUSB >> 8, desc.bcdUSB & 0xff,
                   iuh_usb_speed_str(speed),
                   port,
                   max_ma,
                   desc.bDeviceClass, desc.bDeviceSubClass, desc.bDeviceProtocol,
                   ser[0] ? (char *)ser : "(unavailable)");

            if (cfg_rc == 0 && cfg) {
                for (uint8_t k = 0; k < cfg->bNumInterfaces; k++) {
                    const struct libusb_interface *itf = &cfg->interface[k];
                    int alt_limit = (verbosity >= 2) ? itf->num_altsetting : (itf->num_altsetting > 0 ? 1 : 0);
                    for (int a = 0; a < alt_limit; a++) {
                        const struct libusb_interface_descriptor *alt = &itf->altsetting[a];
                        const char *hint = iuh_usb_iface_hint(alt->bInterfaceClass,
                                                              alt->bInterfaceSubClass,
                                                              alt->bInterfaceProtocol);
                        if (verbosity >= 2 && itf->num_altsetting > 1) {
                            printf("  Interface %u (alt %u): %02x/%02x/%02x  EPs=%u%s%s\n",
                                   alt->bInterfaceNumber, alt->bAlternateSetting,
                                   alt->bInterfaceClass, alt->bInterfaceSubClass, alt->bInterfaceProtocol,
                                   alt->bNumEndpoints, hint[0] ? "  " : "", hint);
                        } else {
                            printf("  Interface %u: %02x/%02x/%02x  EPs=%u%s%s\n",
                                   alt->bInterfaceNumber,
                                   alt->bInterfaceClass, alt->bInterfaceSubClass, alt->bInterfaceProtocol,
                                   alt->bNumEndpoints, hint[0] ? "  " : "", hint);
                        }
                        if (verbosity >= 2) {
                            for (uint8_t e = 0; e < alt->bNumEndpoints; e++) {
                                const struct libusb_endpoint_descriptor *ep = &alt->endpoint[e];
                                bool is_in = (ep->bEndpointAddress & 0x80) != 0;
                                printf("    EP 0x%02x  %-3s  %-11s  MaxPacket=%-4u  Interval=%u\n",
                                       ep->bEndpointAddress,
                                       is_in ? "IN" : "OUT",
                                       ep_type_str(ep->bmAttributes),
                                       (unsigned)(ep->wMaxPacketSize & 0x07ff),
                                       ep->bInterval);
                            }
                        }
                    }
                }
                usb.free_config_descriptor(cfg);
            }
        }
        matched++;
    }

    if (json) {
        printf("\n]\n");
    } else if (matched == 0) {
        if (has_filter) {
            printf("No matching USB device found.\n");
        } else {
            printf("No USB devices found.\n");
            printf("Hint: try 'usbrole host --source' (bus-powered peripherals) or 'usbrole host --sink' (self-powered peers).\n");
        }
    }

    usb.free_device_list(list, 1);
    usb.exit(ctx);
    iuh_libusb_unload(&usb);
    return 0;
}
