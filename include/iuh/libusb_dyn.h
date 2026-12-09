#ifndef IUH_LIBUSB_DYN_H
#define IUH_LIBUSB_DYN_H

#include <dlfcn.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iuh/jbpath.h"

/* Minimal libusb-1.0 ABI declarations (loaded dynamically via dlopen) */
typedef struct libusb_context libusb_context;
typedef struct libusb_device libusb_device;
typedef struct libusb_device_handle libusb_device_handle;

enum {
    IUH_LIBUSB_SUCCESS = 0,
    IUH_LIBUSB_ERROR_IO = -1,
    IUH_LIBUSB_ERROR_INVALID_PARAM = -2,
    IUH_LIBUSB_ERROR_ACCESS = -3,
    IUH_LIBUSB_ERROR_NO_DEVICE = -4,
    IUH_LIBUSB_ERROR_NOT_FOUND = -5,
    IUH_LIBUSB_ERROR_BUSY = -6,
    IUH_LIBUSB_ERROR_TIMEOUT = -7,
    IUH_LIBUSB_ERROR_OVERFLOW = -8,
    IUH_LIBUSB_ERROR_PIPE = -9,
    IUH_LIBUSB_ERROR_INTERRUPTED = -10,
    IUH_LIBUSB_ERROR_NO_MEM = -11,
    IUH_LIBUSB_ERROR_NOT_SUPPORTED = -12,
};

enum {
    IUH_LIBUSB_SPEED_UNKNOWN = 0,
    IUH_LIBUSB_SPEED_LOW = 1,
    IUH_LIBUSB_SPEED_FULL = 2,
    IUH_LIBUSB_SPEED_HIGH = 3,
    IUH_LIBUSB_SPEED_SUPER = 4,
    IUH_LIBUSB_SPEED_SUPER_PLUS = 5,
};

struct libusb_device_descriptor {
    uint8_t  bLength;
    uint8_t  bDescriptorType;
    uint16_t bcdUSB;
    uint8_t  bDeviceClass;
    uint8_t  bDeviceSubClass;
    uint8_t  bDeviceProtocol;
    uint8_t  bMaxPacketSize0;
    uint16_t idVendor;
    uint16_t idProduct;
    uint16_t bcdDevice;
    uint8_t  iManufacturer;
    uint8_t  iProduct;
    uint8_t  iSerialNumber;
    uint8_t  bNumConfigurations;
};

struct libusb_endpoint_descriptor {
    uint8_t  bLength;
    uint8_t  bDescriptorType;
    uint8_t  bEndpointAddress;
    uint8_t  bmAttributes;
    uint16_t wMaxPacketSize;
    uint8_t  bInterval;
    uint8_t  bRefresh;
    uint8_t  bSynchAddress;
    const unsigned char *extra;
    int extra_length;
};

struct libusb_interface_descriptor {
    uint8_t  bLength;
    uint8_t  bDescriptorType;
    uint8_t  bInterfaceNumber;
    uint8_t  bAlternateSetting;
    uint8_t  bNumEndpoints;
    uint8_t  bInterfaceClass;
    uint8_t  bInterfaceSubClass;
    uint8_t  bInterfaceProtocol;
    uint8_t  iInterface;
    const struct libusb_endpoint_descriptor *endpoint;
    const unsigned char *extra;
    int extra_length;
};

struct libusb_interface {
    const struct libusb_interface_descriptor *altsetting;
    int num_altsetting;
};

struct libusb_config_descriptor {
    uint8_t  bLength;
    uint8_t  bDescriptorType;
    uint16_t wTotalLength;
    uint8_t  bNumInterfaces;
    uint8_t  bConfigurationValue;
    uint8_t  iConfiguration;
    uint8_t  bmAttributes;
    uint8_t  MaxPower;
    const struct libusb_interface *interface;
    const unsigned char *extra;
    int extra_length;
};

typedef struct {
    void *dl_handle;
    int     (*init)(libusb_context **);
    void    (*exit)(libusb_context *);
    ssize_t (*get_device_list)(libusb_context *, libusb_device ***);
    void    (*free_device_list)(libusb_device **, int);
    uint8_t (*get_bus_number)(libusb_device *);
    uint8_t (*get_device_address)(libusb_device *);
    uint8_t (*get_port_number)(libusb_device *);
    int     (*get_port_numbers)(libusb_device *, uint8_t *, int);
    int     (*get_device_speed)(libusb_device *);
    int     (*get_device_descriptor)(libusb_device *, struct libusb_device_descriptor *);
    int     (*get_active_config_descriptor)(libusb_device *, struct libusb_config_descriptor **);
    void    (*free_config_descriptor)(struct libusb_config_descriptor *);
    int     (*open)(libusb_device *, libusb_device_handle **);
    void    (*close)(libusb_device_handle *);
    int     (*get_string_descriptor_ascii)(libusb_device_handle *, uint8_t, unsigned char *, int);
    int     (*claim_interface)(libusb_device_handle *, int);
    int     (*release_interface)(libusb_device_handle *, int);
    int     (*set_auto_detach_kernel_driver)(libusb_device_handle *, int);
    int     (*kernel_driver_active)(libusb_device_handle *, int);
    int     (*detach_kernel_driver)(libusb_device_handle *, int);
    int     (*reset_device)(libusb_device_handle *);
    int     (*clear_halt)(libusb_device_handle *, unsigned char);
    int     (*control_transfer)(libusb_device_handle *, uint8_t, uint8_t, uint16_t,
                                uint16_t, unsigned char *, uint16_t, unsigned int);
    int     (*bulk_transfer)(libusb_device_handle *, unsigned char, unsigned char *,
                             int, int *, unsigned int);
    int     (*interrupt_transfer)(libusb_device_handle *, unsigned char, unsigned char *,
                                  int, int *, unsigned int);
    const char *(*strerror)(int);
} iuh_libusb_t;

static inline bool iuh_libusb_load(iuh_libusb_t *api, char *err_buf, size_t err_cap) {
    memset(api, 0, sizeof(*api));
    void *h = NULL;
    char resolved[PATH_MAX];
    const char *first_err = NULL;

    if (iuh_resolve_jb_path("/usr/lib/libusb-1.0.0.dylib", R_OK, resolved, sizeof(resolved))) {
        h = dlopen(resolved, RTLD_NOW);
        if (!h) first_err = dlerror();
    }
    if (!h) {
        const char *candidates[] = { "libusb-1.0.0.dylib", "libusb-1.0.dylib", NULL };
        for (int i = 0; candidates[i] && !h; i++) {
            h = dlopen(candidates[i], RTLD_NOW);
        }
    }
    if (!h) {
        if (err_buf && err_cap) {
            snprintf(err_buf, err_cap, "%s", first_err ? first_err : (dlerror() ? dlerror() : "dlopen failed"));
        }
        return false;
    }
    api->dl_handle = h;

#define IUH_LOAD_REQ(sym)                                                      \
    do {                                                                       \
        *(void **)(&api->sym) = dlsym(h, "libusb_" #sym);                      \
        if (!api->sym) {                                                       \
            if (err_buf && err_cap)                                            \
                snprintf(err_buf, err_cap, "missing symbol libusb_" #sym);     \
            dlclose(h);                                                        \
            memset(api, 0, sizeof(*api));                                      \
            return false;                                                      \
        }                                                                      \
    } while (0)

#define IUH_LOAD_OPT(sym)                                                      \
    do {                                                                       \
        *(void **)(&api->sym) = dlsym(h, "libusb_" #sym);                      \
    } while (0)

    IUH_LOAD_REQ(init);
    IUH_LOAD_REQ(exit);
    IUH_LOAD_REQ(get_device_list);
    IUH_LOAD_REQ(free_device_list);
    IUH_LOAD_REQ(get_bus_number);
    IUH_LOAD_REQ(get_device_address);
    IUH_LOAD_REQ(get_device_descriptor);
    IUH_LOAD_REQ(get_active_config_descriptor);
    IUH_LOAD_REQ(free_config_descriptor);
    IUH_LOAD_REQ(open);
    IUH_LOAD_REQ(close);
    IUH_LOAD_REQ(get_string_descriptor_ascii);
    IUH_LOAD_REQ(claim_interface);
    IUH_LOAD_REQ(release_interface);
    IUH_LOAD_REQ(reset_device);
    IUH_LOAD_REQ(clear_halt);
    IUH_LOAD_REQ(control_transfer);
    IUH_LOAD_REQ(bulk_transfer);
    IUH_LOAD_REQ(interrupt_transfer);
    IUH_LOAD_REQ(strerror);

    IUH_LOAD_OPT(get_port_number);
    IUH_LOAD_OPT(get_port_numbers);
    IUH_LOAD_OPT(get_device_speed);
    IUH_LOAD_OPT(set_auto_detach_kernel_driver);
    IUH_LOAD_OPT(kernel_driver_active);
    IUH_LOAD_OPT(detach_kernel_driver);

#undef IUH_LOAD_REQ
#undef IUH_LOAD_OPT
    return true;
}

static inline void iuh_libusb_unload(iuh_libusb_t *api) {
    if (api && api->dl_handle) {
        dlclose(api->dl_handle);
        memset(api, 0, sizeof(*api));
    }
}

static inline const char *iuh_usb_speed_str(int speed) {
    switch (speed) {
    case IUH_LIBUSB_SPEED_LOW:        return "1.5M (Low)";
    case IUH_LIBUSB_SPEED_FULL:       return "12M (Full)";
    case IUH_LIBUSB_SPEED_HIGH:       return "480M (High)";
    case IUH_LIBUSB_SPEED_SUPER:      return "5G (Super)";
    case IUH_LIBUSB_SPEED_SUPER_PLUS: return "10G (Super+)";
    default:                          return "unknown";
    }
}

static inline const char *iuh_usb_vendor_hint(uint16_t vid) {
    switch (vid) {
    case 0x0403: return "FTDI";
    case 0x0483: return "STMicroelectronics";
    case 0x067b: return "Prolific";
    case 0x10c4: return "SiliconLabs";
    case 0x1366: return "SEGGER";
    case 0x1a86: return "WCH/CH34x";
    case 0x2341: return "Arduino";
    case 0x2e8a: return "RaspberryPi";
    case 0x303a: return "Espressif";
    default:     return "";
    }
}

static inline const char *iuh_usb_iface_hint(uint8_t cls, uint8_t sub, uint8_t proto) {
    if (cls == 0xff && sub == 0x42 && proto == 0x01) return "ADB";
    if (cls == 0xff && sub == 0x42 && proto == 0x03) return "Fastboot";
    if (cls == 0x06 && sub == 0x01 && proto == 0x01) return "MTP/PTP";
    if (cls == 0x02 && sub == 0x02) return "CDC-ACM/Serial";
    if (cls == 0x02) return "CDC";
    if (cls == 0x03 && sub == 0x01 && proto == 0x01) return "HID-Keyboard";
    if (cls == 0x03 && sub == 0x01 && proto == 0x02) return "HID-Mouse";
    if (cls == 0x03) return "HID";
    if (cls == 0x08) return "MassStorage";
    if (cls == 0x09) return "Hub";
    if (cls == 0x0a) return "CDC-Data";
    if (cls == 0x0b) return "SmartCard";
    if (cls == 0x11) return "Billboard";
    if (cls == 0xfe && sub == 0x01) return "DFU";
    if (cls == 0xff) return "Vendor";
    return "";
}

/*
 * Parse a target specifier:
 *   "VID:PID" (hex, e.g. "0781:5588" or "0x0781:0x5588") -> by_bus_addr = false
 *   "bus/addr" (decimal, e.g. "0/3" or "000/003")        -> by_bus_addr = true
 */
typedef struct {
    bool     by_bus_addr;
    uint16_t vid;
    uint16_t pid;
    uint8_t  bus;
    uint8_t  addr;
} iuh_usb_target_t;

static inline bool iuh_usb_parse_target(const char *spec, iuh_usb_target_t *out) {
    if (!spec || !out) return false;
    memset(out, 0, sizeof(*out));
    const char *colon = strchr(spec, ':');
    const char *slash = strchr(spec, '/');
    if (colon) {
        char *end1 = NULL, *end2 = NULL;
        unsigned long v = strtoul(spec, &end1, 16);
        unsigned long p = strtoul(colon + 1, &end2, 16);
        if (end1 != colon || !end2 || *end2 != '\0' || v > 0xffff || p > 0xffff) {
            return false;
        }
        out->by_bus_addr = false;
        out->vid = (uint16_t)v;
        out->pid = (uint16_t)p;
        return true;
    }
    if (slash) {
        char *end1 = NULL, *end2 = NULL;
        unsigned long b = strtoul(spec, &end1, 10);
        unsigned long a = strtoul(slash + 1, &end2, 10);
        if (end1 != slash || !end2 || *end2 != '\0' || b > 255 || a > 255) {
            return false;
        }
        out->by_bus_addr = true;
        out->bus = (uint8_t)b;
        out->addr = (uint8_t)a;
        return true;
    }
    return false;
}

static inline bool iuh_usb_match_target(const iuh_libusb_t *api, libusb_device *dev,
                                        const struct libusb_device_descriptor *desc,
                                        const iuh_usb_target_t *t) {
    if (t->by_bus_addr) {
        return api->get_bus_number(dev) == t->bus &&
               api->get_device_address(dev) == t->addr;
    }
    return desc->idVendor == t->vid && desc->idProduct == t->pid;
}

static inline bool iuh_usb_format_port_path(const iuh_libusb_t *api, libusb_device *dev,
                                            char *out, size_t cap) {
    if (!out || cap == 0) return false;
    out[0] = '\0';
    if (!api || !dev) return false;

    uint8_t bus = api->get_bus_number(dev);
    uint8_t ports[8];
    int n = 0;
    if (api->get_port_numbers) {
        n = api->get_port_numbers(dev, ports, (int)sizeof(ports));
    }
    if (n <= 0 && api->get_port_number) {
        uint8_t p = api->get_port_number(dev);
        if (p > 0) {
            ports[0] = p;
            n = 1;
        }
    }
    if (n <= 0) return false;

    int w = snprintf(out, cap, "%u-", bus);
    if (w < 0 || (size_t)w >= cap) return false;
    for (int i = 0; i < n; i++) {
        int r = snprintf(out + w, cap - (size_t)w, "%s%u", i > 0 ? "." : "", ports[i]);
        if (r < 0 || (size_t)(w + r) >= cap) break;
        w += r;
    }
    return true;
}

static inline void iuh_hexdump(FILE *fp, const uint8_t *buf, size_t len) {
    for (size_t i = 0; i < len; i += 16) {
        fprintf(fp, "%04zx  ", i);
        for (size_t j = 0; j < 16; j++) {
            if (i + j < len) fprintf(fp, "%02x ", buf[i + j]);
            else             fprintf(fp, "   ");
            if (j == 7) fprintf(fp, " ");
        }
        fprintf(fp, " |");
        for (size_t j = 0; j < 16 && i + j < len; j++) {
            uint8_t c = buf[i + j];
            fputc((c >= 0x20 && c <= 0x7e) ? (int)c : '.', fp);
        }
        fprintf(fp, "|\n");
    }
}

#endif /* IUH_LIBUSB_DYN_H */
