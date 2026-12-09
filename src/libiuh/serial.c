#include "iuh/serial.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static uint64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

const char *iuh_ser_drv_name(iuh_ser_drv_t drv) {
    switch (drv) {
    case IUH_SER_DRV_CDC_ACM: return "cdc-acm";
    case IUH_SER_DRV_FTDI:    return "ftdi";
    case IUH_SER_DRV_CP210X:  return "cp210x";
    case IUH_SER_DRV_CH34X:   return "ch34x";
    case IUH_SER_DRV_PL2303:  return "pl2303";
    default:                  return "none";
    }
}

iuh_ser_drv_t iuh_ser_parse_drv(const char *name) {
    if (!name || strcmp(name, "auto") == 0) return IUH_SER_DRV_NONE;
    if (strcmp(name, "cdc") == 0 || strcmp(name, "cdc-acm") == 0) return IUH_SER_DRV_CDC_ACM;
    if (strcmp(name, "ftdi") == 0) return IUH_SER_DRV_FTDI;
    if (strcmp(name, "cp210x") == 0) return IUH_SER_DRV_CP210X;
    if (strcmp(name, "ch34x") == 0 || strcmp(name, "ch340") == 0 || strcmp(name, "ch341") == 0)
        return IUH_SER_DRV_CH34X;
    if (strcmp(name, "pl2303") == 0) return IUH_SER_DRV_PL2303;
    return IUH_SER_DRV_NONE;
}

bool iuh_ser_parse_format(const char *fmt, iuh_line_cfg_t *cfg) {
    if (!fmt || strlen(fmt) != 3 || !cfg) return false;
    int bits = fmt[0] - '0';
    if (bits < 5 || bits > 8) return false;
    iuh_parity_t par;
    switch (toupper((unsigned char)fmt[1])) {
    case 'N': par = IUH_PARITY_NONE; break;
    case 'O': par = IUH_PARITY_ODD;  break;
    case 'E': par = IUH_PARITY_EVEN; break;
    default: return false;
    }
    int stop = fmt[2] - '0';
    if (stop != 1 && stop != 2) return false;
    cfg->data_bits = (uint8_t)bits;
    cfg->parity = par;
    cfg->stop_bits = (uint8_t)stop;
    return true;
}

void iuh_ser_format_str(const iuh_line_cfg_t *cfg, char out[4]) {
    if (!cfg || !out) return;
    out[0] = (char)('0' + (cfg->data_bits >= 5 && cfg->data_bits <= 8 ? cfg->data_bits : 8));
    out[1] = cfg->parity == IUH_PARITY_EVEN ? 'E' : (cfg->parity == IUH_PARITY_ODD ? 'O' : 'N');
    out[2] = (cfg->stop_bits == 2) ? '2' : '1';
    out[3] = '\0';
}

iuh_reset_preset_t iuh_ser_parse_reset_preset(const char *name) {
    if (!name) return IUH_RESET_NONE;
    if (strcmp(name, "dtr") == 0)        return IUH_RESET_DTR;
    if (strcmp(name, "rts") == 0)        return IUH_RESET_RTS;
    if (strcmp(name, "esp32") == 0)      return IUH_RESET_ESP32;
    if (strcmp(name, "esp32-boot") == 0) return IUH_RESET_ESP32_BOOT;
    if (strcmp(name, "arduino") == 0)    return IUH_RESET_ARDUINO;
    return IUH_RESET_NONE;
}

static bool find_bulk_eps(const struct libusb_interface_descriptor *alt,
                          uint8_t *ep_in, uint8_t *ep_out, uint16_t *maxpkt_in) {
    uint8_t in_ep = 0, out_ep = 0;
    uint16_t in_pkt = 64;
    for (uint8_t e = 0; e < alt->bNumEndpoints; e++) {
        const struct libusb_endpoint_descriptor *ep = &alt->endpoint[e];
        if ((ep->bmAttributes & 0x03) != 2) continue; /* Bulk only */
        if (ep->bEndpointAddress & 0x80) {
            if (!in_ep) {
                in_ep = ep->bEndpointAddress;
                in_pkt = (uint16_t)(ep->wMaxPacketSize & 0x07ff);
                if (in_pkt == 0) in_pkt = 64;
            }
        } else {
            if (!out_ep) out_ep = ep->bEndpointAddress;
        }
    }
    if (in_ep && out_ep) {
        if (ep_in) *ep_in = in_ep;
        if (ep_out) *ep_out = out_ep;
        if (maxpkt_in) *maxpkt_in = in_pkt;
        return true;
    }
    return false;
}

#define IUH_MAX_CUSTOM_VIDPIDS 64

typedef struct {
    uint16_t      vid;
    uint16_t      pid;
    iuh_ser_drv_t drv;
} iuh_vidpid_entry_t;

static iuh_vidpid_entry_t g_custom_vidpids[IUH_MAX_CUSTOM_VIDPIDS];
static size_t g_custom_vidpid_count = 0;
static bool g_env_vidpids_loaded = false;

bool iuh_ser_parse_vidpid_rule(const char *spec, uint16_t *vid, uint16_t *pid,
                               iuh_ser_drv_t *drv) {
    if (!spec || !vid || !pid || !drv) return false;
    const char *eq = strchr(spec, '=');
    const char *colon = strchr(spec, ':');
    if (!eq || !colon || colon > eq) return false;

    char *end1 = NULL, *end2 = NULL;
    unsigned long v = strtoul(spec, &end1, 16);
    unsigned long p = strtoul(colon + 1, &end2, 16);
    if (end1 != colon || end2 != eq || v > 0xffff || p > 0xffff) return false;

    iuh_ser_drv_t d = iuh_ser_parse_drv(eq + 1);
    if (d == IUH_SER_DRV_NONE) return false;

    *vid = (uint16_t)v;
    *pid = (uint16_t)p;
    *drv = d;
    return true;
}

int iuh_ser_register_vidpid(uint16_t vid, uint16_t pid, iuh_ser_drv_t drv) {
    if (drv == IUH_SER_DRV_NONE) return IUH_LIBUSB_ERROR_INVALID_PARAM;
    for (size_t i = 0; i < g_custom_vidpid_count; i++) {
        if (g_custom_vidpids[i].vid == vid && g_custom_vidpids[i].pid == pid) {
            g_custom_vidpids[i].drv = drv;
            return 0;
        }
    }
    if (g_custom_vidpid_count >= IUH_MAX_CUSTOM_VIDPIDS) {
        return IUH_LIBUSB_ERROR_NO_MEM;
    }
    g_custom_vidpids[g_custom_vidpid_count++] = (iuh_vidpid_entry_t){
        .vid = vid, .pid = pid, .drv = drv
    };
    return 0;
}

void iuh_ser_clear_custom_vidpids(void) {
    g_custom_vidpid_count = 0;
    g_env_vidpids_loaded = true;
}

static void maybe_load_env_vidpids(void) {
    if (g_env_vidpids_loaded) return;
    g_env_vidpids_loaded = true;
    const char *env = getenv("IUH_SERIAL_VIDPIDS");
    if (!env || !env[0]) return;

    char buf[512];
    snprintf(buf, sizeof(buf), "%s", env);
    char *save = NULL;
    for (char *tok = strtok_r(buf, ",; ", &save); tok; tok = strtok_r(NULL, ",; ", &save)) {
        uint16_t v = 0, p = 0;
        iuh_ser_drv_t d = IUH_SER_DRV_NONE;
        if (iuh_ser_parse_vidpid_rule(tok, &v, &p, &d)) {
            iuh_ser_register_vidpid(v, p, d);
        }
    }
}

iuh_ser_drv_t iuh_ser_lookup_vidpid(uint16_t vid, uint16_t pid) {
    maybe_load_env_vidpids();
    for (size_t i = 0; i < g_custom_vidpid_count; i++) {
        if (g_custom_vidpids[i].vid == vid && g_custom_vidpids[i].pid == pid) {
            return g_custom_vidpids[i].drv;
        }
    }
    if (vid == 0x0403) {
        /* FTDI FT232R / FT2232 / FT4232 / FT232H / FT230X */
        if (pid == 0x6001 || pid == 0x6010 || pid == 0x6011 ||
            pid == 0x6014 || pid == 0x6015) {
            return IUH_SER_DRV_FTDI;
        }
    }
    if (vid == 0x10c4) {
        /* Silicon Labs CP210x (CP2102 / CP2104 / CP2105 / CP2108 / CP2102N) */
        if (pid == 0xea60 || pid == 0xea63 || pid == 0xea70 ||
            pid == 0xea71 || pid == 0xea7a || pid == 0xea80) {
            return IUH_SER_DRV_CP210X;
        }
    }
    if (vid == 0x1a86) {
        /* WCH CH340 / CH341 */
        if (pid == 0x7523 || pid == 0x5523 || pid == 0x7522 || pid == 0x7584) {
            return IUH_SER_DRV_CH34X;
        }
    }
    if (vid == 0x067b) {
        /* Prolific PL2303 */
        if (pid == 0x2303 || pid == 0x23a3 || pid == 0x23b3 ||
            pid == 0x23c3 || pid == 0x23d3 || pid == 0x23e3 || pid == 0x23f3) {
            return IUH_SER_DRV_PL2303;
        }
    }
    return IUH_SER_DRV_NONE;
}

/* Parse CDC Union Functional Descriptor (0x24, subtype 0x06) to find subordinate data interface. */
static int cdc_union_data_iface(const struct libusb_interface_descriptor *alt) {
    if (!alt->extra || alt->extra_length < 5) return -1;
    const unsigned char *p = alt->extra;
    int rem = alt->extra_length;
    while (rem >= 2) {
        uint8_t len = p[0];
        if (len < 2 || len > rem) break;
        if (len >= 5 && p[1] == 0x24 && p[2] == 0x06) {
            return (int)p[4]; /* bSubordinateInterface0 */
        }
        p += len;
        rem -= len;
    }
    return -1;
}

size_t iuh_ser_detect_ports(const iuh_libusb_t *usb, libusb_device *dev,
                            const struct libusb_device_descriptor *desc,
                            iuh_ser_port_info_t *out_ports, size_t max_ports) {
    if (!usb || !dev || !desc || !out_ports || max_ports == 0) return 0;

    struct libusb_config_descriptor *cfg = NULL;
    if (usb->get_active_config_descriptor(dev, &cfg) != 0 || !cfg) {
        return 0;
    }

    uint8_t bus = usb->get_bus_number(dev);
    uint8_t addr = usb->get_device_address(dev);
    char port_path[32] = {0};
    iuh_usb_format_port_path(usb, dev, port_path, sizeof(port_path));
    iuh_ser_drv_t vid_drv = iuh_ser_lookup_vidpid(desc->idVendor, desc->idProduct);
    size_t found = 0;

    if (vid_drv != IUH_SER_DRV_NONE) {
        /* Vendor-specific serial chips (supports multi-port FT2232/FT4232/CP2105/CP2108) */
        for (uint8_t k = 0; k < cfg->bNumInterfaces && found < max_ports; k++) {
            const struct libusb_interface *itf = &cfg->interface[k];
            if (itf->num_altsetting == 0) continue;
            const struct libusb_interface_descriptor *alt = &itf->altsetting[0];
            uint8_t ep_in = 0, ep_out = 0;
            uint16_t maxpkt = 64;
            if (find_bulk_eps(alt, &ep_in, &ep_out, &maxpkt)) {
                iuh_ser_port_info_t *pi = &out_ports[found];
                memset(pi, 0, sizeof(*pi));
                pi->bus = bus;
                pi->addr = addr;
                pi->vid = desc->idVendor;
                pi->pid = desc->idProduct;
                pi->driver = vid_drv;
                pi->port_index = (uint8_t)found;
                pi->ctrl_iface = alt->bInterfaceNumber;
                pi->data_iface = alt->bInterfaceNumber;
                pi->ep_in = ep_in;
                pi->ep_out = ep_out;
                pi->ep_in_maxpkt = maxpkt;
                snprintf(pi->port_path, sizeof(pi->port_path), "%s", port_path);
                found++;
            }
        }
    } else {
        /* Probe for one or more USB CDC-ACM (02/02) + CDC-Data (0a) interface pairs */
        bool data_used[32] = {0};
        for (uint8_t k = 0; k < cfg->bNumInterfaces && found < max_ports; k++) {
            const struct libusb_interface *itf = &cfg->interface[k];
            if (itf->num_altsetting == 0) continue;
            const struct libusb_interface_descriptor *ctrl_alt = &itf->altsetting[0];
            if (!(ctrl_alt->bInterfaceClass == 0x02 && ctrl_alt->bInterfaceSubClass == 0x02)) {
                continue;
            }

            int preferred_data = cdc_union_data_iface(ctrl_alt);
            int matched_data = -1;
            uint8_t ep_in = 0, ep_out = 0;
            uint16_t maxpkt = 64;

            /* Pass 1: exact match via CDC Union descriptor, or immediately following interface */
            for (int pass = 0; pass < 2 && matched_data < 0; pass++) {
                for (uint8_t j = 0; j < cfg->bNumInterfaces; j++) {
                    if (j < 32 && data_used[j]) continue;
                    const struct libusb_interface *ditf = &cfg->interface[j];
                    if (ditf->num_altsetting == 0) continue;
                    const struct libusb_interface_descriptor *dalt = &ditf->altsetting[0];
                    if (dalt->bInterfaceClass != 0x0a) continue;

                    if (pass == 0) {
                        if (preferred_data >= 0 && dalt->bInterfaceNumber != preferred_data) continue;
                        if (preferred_data < 0 && dalt->bInterfaceNumber != ctrl_alt->bInterfaceNumber + 1) continue;
                    }
                    if (find_bulk_eps(dalt, &ep_in, &ep_out, &maxpkt)) {
                        matched_data = dalt->bInterfaceNumber;
                        if (j < 32) data_used[j] = true;
                        break;
                    }
                }
            }

            /* Single-interface CDC-ACM fallback: control + bulk endpoints on the same interface */
            if (matched_data < 0 && find_bulk_eps(ctrl_alt, &ep_in, &ep_out, &maxpkt)) {
                matched_data = ctrl_alt->bInterfaceNumber;
            }

            if (matched_data >= 0) {
                iuh_ser_port_info_t *pi = &out_ports[found];
                memset(pi, 0, sizeof(*pi));
                pi->bus = bus;
                pi->addr = addr;
                pi->vid = desc->idVendor;
                pi->pid = desc->idProduct;
                pi->driver = IUH_SER_DRV_CDC_ACM;
                pi->port_index = (uint8_t)found;
                pi->ctrl_iface = ctrl_alt->bInterfaceNumber;
                pi->data_iface = matched_data;
                pi->ep_in = ep_in;
                pi->ep_out = ep_out;
                pi->ep_in_maxpkt = maxpkt;
                snprintf(pi->port_path, sizeof(pi->port_path), "%s", port_path);
                found++;
            }
        }

        /* Fallback for custom CDC device class (0x02) with a single combined interface */
        if (found == 0 && desc->bDeviceClass == 0x02 && cfg->bNumInterfaces == 1 &&
            cfg->interface[0].num_altsetting > 0) {
            const struct libusb_interface_descriptor *alt = &cfg->interface[0].altsetting[0];
            uint8_t ep_in = 0, ep_out = 0;
            uint16_t maxpkt = 64;
            if (find_bulk_eps(alt, &ep_in, &ep_out, &maxpkt)) {
                iuh_ser_port_info_t *pi = &out_ports[found];
                memset(pi, 0, sizeof(*pi));
                pi->bus = bus;
                pi->addr = addr;
                pi->vid = desc->idVendor;
                pi->pid = desc->idProduct;
                pi->driver = IUH_SER_DRV_CDC_ACM;
                pi->port_index = 0;
                pi->ctrl_iface = alt->bInterfaceNumber;
                pi->data_iface = alt->bInterfaceNumber;
                pi->ep_in = ep_in;
                pi->ep_out = ep_out;
                pi->ep_in_maxpkt = maxpkt;
                snprintf(pi->port_path, sizeof(pi->port_path), "%s", port_path);
                found++;
            }
        }
    }

    usb->free_config_descriptor(cfg);
    return found;
}

iuh_ser_drv_t iuh_ser_detect(const iuh_libusb_t *usb, libusb_device *dev,
                             const struct libusb_device_descriptor *desc,
                             int *out_ctrl_iface, int *out_data_iface,
                             uint8_t *out_ep_in, uint8_t *out_ep_out,
                             uint16_t *out_ep_in_maxpkt) {
    iuh_ser_port_info_t port;
    if (iuh_ser_detect_ports(usb, dev, desc, &port, 1) == 0) {
        return IUH_SER_DRV_NONE;
    }
    if (out_ctrl_iface)   *out_ctrl_iface = port.ctrl_iface;
    if (out_data_iface)   *out_data_iface = port.data_iface;
    if (out_ep_in)        *out_ep_in = port.ep_in;
    if (out_ep_out)       *out_ep_out = port.ep_out;
    if (out_ep_in_maxpkt) *out_ep_in_maxpkt = port.ep_in_maxpkt;
    return port.driver;
}

int iuh_ser_open_iface(iuh_serial_t *ser, const iuh_libusb_t *usb, libusb_device *dev,
                       const struct libusb_device_descriptor *desc,
                       iuh_ser_drv_t forced_drv, int target_iface) {
    memset(ser, 0, sizeof(*ser));
    ser->usb = usb;
    ser->vid = desc->idVendor;
    ser->pid = desc->idProduct;
    ser->bus = usb->get_bus_number(dev);
    ser->addr = usb->get_device_address(dev);
    iuh_usb_format_port_path(usb, dev, ser->port_path, sizeof(ser->port_path));
    ser->ctrl_iface = -1;
    ser->data_iface = -1;
    ser->line_cfg.baud = 115200;
    ser->line_cfg.data_bits = 8;
    ser->line_cfg.parity = IUH_PARITY_NONE;
    ser->line_cfg.stop_bits = 1;

    iuh_ser_port_info_t ports[8];
    size_t nports = iuh_ser_detect_ports(usb, dev, desc, ports, 8);
    iuh_ser_drv_t drv = IUH_SER_DRV_NONE;

    for (size_t i = 0; i < nports; i++) {
        if (target_iface < 0 ||
            ports[i].ctrl_iface == target_iface ||
            ports[i].data_iface == target_iface ||
            (int)ports[i].port_index == target_iface) {
            drv = ports[i].driver;
            ser->ctrl_iface = ports[i].ctrl_iface;
            ser->data_iface = ports[i].data_iface;
            ser->ep_in = ports[i].ep_in;
            ser->ep_out = ports[i].ep_out;
            ser->ep_in_maxpkt = ports[i].ep_in_maxpkt;
            break;
        }
    }

    if (forced_drv != IUH_SER_DRV_NONE) {
        drv = forced_drv;
        if (ser->data_iface < 0) {
            struct libusb_config_descriptor *cfg = NULL;
            if (usb->get_active_config_descriptor(dev, &cfg) == 0 && cfg) {
                for (uint8_t k = 0; k < cfg->bNumInterfaces; k++) {
                    if (cfg->interface[k].num_altsetting == 0) continue;
                    const struct libusb_interface_descriptor *alt = &cfg->interface[k].altsetting[0];
                    if (target_iface >= 0 && alt->bInterfaceNumber != target_iface) continue;
                    if (find_bulk_eps(alt, &ser->ep_in, &ser->ep_out, &ser->ep_in_maxpkt)) {
                        ser->ctrl_iface = alt->bInterfaceNumber;
                        ser->data_iface = alt->bInterfaceNumber;
                        break;
                    }
                }
                usb->free_config_descriptor(cfg);
            }
        }
    }

    if (drv == IUH_SER_DRV_NONE || ser->data_iface < 0) {
        return IUH_LIBUSB_ERROR_NOT_SUPPORTED;
    }
    ser->driver = drv;

    if (drv == IUH_SER_DRV_FTDI) {
        ser->ftdi_multichan = (ser->pid == 0x6010 || ser->pid == 0x6011);
        /* Only FT2232H (0x0700), FT4232H (0x0800), FT232H (0x0900) support 12MHz hispeed;
         * legacy FT2232D (PID 0x6010, bcdDevice 0x0500) uses 3MHz base clock. */
        ser->ftdi_hispeed   = ((ser->pid == 0x6010 || ser->pid == 0x6011 || ser->pid == 0x6014) &&
                               desc->bcdDevice >= 0x0700);
    }

    int rc = usb->open(dev, &ser->handle);
    if (rc != 0) return rc;

    if (desc->iProduct) {
        usb->get_string_descriptor_ascii(ser->handle, desc->iProduct,
                                         (unsigned char *)ser->product, sizeof(ser->product) - 1);
    }
    if (desc->iSerialNumber) {
        usb->get_string_descriptor_ascii(ser->handle, desc->iSerialNumber,
                                         (unsigned char *)ser->serial, sizeof(ser->serial) - 1);
    }

    if (usb->set_auto_detach_kernel_driver) {
        usb->set_auto_detach_kernel_driver(ser->handle, 1);
    }

    rc = usb->claim_interface(ser->handle, ser->data_iface);
    if (rc != 0) {
        usb->close(ser->handle);
        ser->handle = NULL;
        return rc;
    }
    if (ser->ctrl_iface >= 0 && ser->ctrl_iface != ser->data_iface) {
        usb->claim_interface(ser->handle, ser->ctrl_iface);
    }

    /* Chip-specific initialization */
    if (drv == IUH_SER_DRV_FTDI) {
        uint16_t idx = (uint16_t)(ser->ctrl_iface + 1);
        usb->control_transfer(ser->handle, 0x40, 0x00, 0x0000, idx, NULL, 0, 1000); /* Reset SIO */
        usb->control_transfer(ser->handle, 0x40, 0x02, 0x0000, idx, NULL, 0, 1000); /* No flow ctrl */
        usb->control_transfer(ser->handle, 0x40, 0x09, 0x0002, idx, NULL, 0, 1000); /* Latency timer = 2ms */
    } else if (drv == IUH_SER_DRV_CP210X) {
        usb->control_transfer(ser->handle, 0x41, 0x00, 0x0001, (uint16_t)ser->ctrl_iface,
                              NULL, 0, 1000); /* IFC_ENABLE */
    } else if (drv == IUH_SER_DRV_CH34X) {
        usb->control_transfer(ser->handle, 0x40, 0xA1, 0x0000, 0x0000, NULL, 0, 1000);
    }

    return 0;
}

int iuh_ser_open(iuh_serial_t *ser, const iuh_libusb_t *usb, libusb_device *dev,
                 const struct libusb_device_descriptor *desc, iuh_ser_drv_t forced_drv) {
    return iuh_ser_open_iface(ser, usb, dev, desc, forced_drv, -1);
}

void iuh_ser_close(iuh_serial_t *ser) {
    if (!ser || !ser->handle) return;
    if (ser->driver == IUH_SER_DRV_CP210X) {
        ser->usb->control_transfer(ser->handle, 0x41, 0x00, 0x0000,
                                   (uint16_t)ser->ctrl_iface, NULL, 0, 500);
    }
    if (ser->ctrl_iface >= 0 && ser->ctrl_iface != ser->data_iface) {
        ser->usb->release_interface(ser->handle, ser->ctrl_iface);
    }
    if (ser->data_iface >= 0) {
        ser->usb->release_interface(ser->handle, ser->data_iface);
    }
    ser->usb->close(ser->handle);
    ser->handle = NULL;
}

uint32_t iuh_ftdi_calc_baud(uint32_t baud, bool hispeed, bool multichan, uint8_t chan_idx,
                            uint16_t *out_wval, uint16_t *out_widx) {
    static const uint8_t frac_code[8] = { 0, 3, 2, 4, 1, 5, 6, 7 };
    if (baud == 0) baud = 115200;

    bool use_hs = hispeed && (baud >= 1200);
    uint32_t base_clk = use_hs ? 12000000U : 3000000U;
    uint32_t div8 = (base_clk * 8U + baud / 2U) / baud;
    if (div8 < 8) div8 = 8;

    uint32_t encoded;
    if (div8 == 8) {
        encoded = 0; /* Divisor = 1 */
    } else if (div8 == 12) {
        encoded = 1; /* Divisor = 1.5 */
    } else {
        uint32_t int_part = div8 >> 3;
        if (int_part > 0x3fffU) int_part = 0x3fffU;
        encoded = int_part | ((uint32_t)frac_code[div8 & 7] << 14);
    }

    uint16_t wval = (uint16_t)(encoded & 0xffffU);
    uint16_t widx;
    if (multichan) {
        widx = (uint16_t)((((encoded >> 16) & 0x00ffU) << 8) | (chan_idx & 0x00ffU));
    } else {
        widx = (uint16_t)((encoded >> 16) & 0x00ffU);
    }
    if (use_hs) {
        widx |= 0x0200U; /* HISPEED bit */
    }

    if (out_wval) *out_wval = wval;
    if (out_widx) *out_widx = widx;
    return (base_clk * 8U) / div8;
}

uint32_t iuh_ch34x_calc_baud(uint32_t baud, uint16_t *out_reg_1312, uint16_t *out_reg_0f2c) {
    if (baud < 46) baud = 46;
    if (baud > 3000000) baud = 3000000;

    uint32_t best_err = 0xffffffffU;
    uint32_t best_actual = baud;
    uint16_t best_1312 = 0xcc83U;

    /*
     * CH34x 48MHz clock prescaler search (matching Linux ch341.c):
     *   ps in 0..3, fact in 0..1
     *   clk = 48MHz >> (2 + (1 - fact) + 3 * (3 - ps))
     *   div = round(clk / baud), clamped to [2, 256]
     *   reg 0x12 = 0x80 | (fact << 2) | ps
     *   reg 0x13 = 256 - div
     */
    for (unsigned fact = 0; fact <= 1; fact++) {
        for (unsigned ps = 0; ps <= 3; ps++) {
            unsigned shift = 2U + (1U - fact) + 3U * (3U - ps);
            uint32_t clk = 48000000U >> shift;
            uint32_t div = (clk + baud / 2U) / baud;
            if (div < 2 || div > 256) continue;

            uint32_t actual = clk / div;
            uint32_t err = (actual > baud) ? (actual - baud) : (baud - actual);
            if (err < best_err) {
                best_err = err;
                best_actual = actual;
                uint8_t reg12 = (uint8_t)(0x80U | (fact << 2) | ps);
                uint8_t reg13 = (uint8_t)((256U - div) & 0xffU);
                best_1312 = (uint16_t)(((uint16_t)reg13 << 8) | reg12);
            }
        }
    }

    if (out_reg_1312) *out_reg_1312 = best_1312;
    if (out_reg_0f2c) *out_reg_0f2c = 0x0007U;
    return best_actual;
}

static int ftdi_set_line(iuh_serial_t *ser, const iuh_line_cfg_t *cfg) {
    uint16_t wval = 0, widx = 0;
    iuh_ftdi_calc_baud(cfg->baud, ser->ftdi_hispeed, ser->ftdi_multichan,
                       (uint8_t)(ser->ctrl_iface + 1), &wval, &widx);
    int rc = ser->usb->control_transfer(ser->handle, 0x40, 0x03, wval, widx, NULL, 0, 1000);
    if (rc < 0) return rc;

    uint16_t lcr = cfg->data_bits;
    if (cfg->parity == IUH_PARITY_ODD)  lcr |= (1U << 8);
    if (cfg->parity == IUH_PARITY_EVEN) lcr |= (2U << 8);
    if (cfg->stop_bits == 2)            lcr |= (2U << 11);
    ser->ftdi_lcr = lcr;

    return ser->usb->control_transfer(ser->handle, 0x40, 0x04, lcr,
                                      (uint16_t)(ser->ctrl_iface + 1), NULL, 0, 1000);
}

static int ch34x_set_line(iuh_serial_t *ser, const iuh_line_cfg_t *cfg) {
    uint16_t reg_1312 = 0, reg_0f2c = 0;
    iuh_ch34x_calc_baud(cfg->baud, &reg_1312, &reg_0f2c);

    int rc = ser->usb->control_transfer(ser->handle, 0x40, 0x9A, 0x1312, reg_1312, NULL, 0, 1000);
    if (rc < 0) return rc;
    rc = ser->usb->control_transfer(ser->handle, 0x40, 0x9A, 0x0F2C, reg_0f2c, NULL, 0, 1000);
    if (rc < 0) return rc;

    uint8_t lcr = 0xC0; /* enable RX & TX */
    switch (cfg->data_bits) {
    case 5: lcr |= 0x00; break;
    case 6: lcr |= 0x01; break;
    case 7: lcr |= 0x02; break;
    default: lcr |= 0x03; break;
    }
    if (cfg->stop_bits == 2) lcr |= 0x04;
    if (cfg->parity == IUH_PARITY_ODD)  lcr |= 0x08;
    if (cfg->parity == IUH_PARITY_EVEN) lcr |= 0x18;

    return ser->usb->control_transfer(ser->handle, 0x40, 0x9A, 0x2518, lcr, NULL, 0, 1000);
}

int iuh_ser_set_line(iuh_serial_t *ser, const iuh_line_cfg_t *cfg) {
    if (!ser || !ser->handle || !cfg) return IUH_LIBUSB_ERROR_INVALID_PARAM;
    int rc = IUH_LIBUSB_ERROR_NOT_SUPPORTED;

    if (ser->driver == IUH_SER_DRV_CDC_ACM || ser->driver == IUH_SER_DRV_PL2303) {
        uint8_t coding[7];
        coding[0] = (uint8_t)(cfg->baud & 0xff);
        coding[1] = (uint8_t)((cfg->baud >> 8) & 0xff);
        coding[2] = (uint8_t)((cfg->baud >> 16) & 0xff);
        coding[3] = (uint8_t)((cfg->baud >> 24) & 0xff);
        coding[4] = (cfg->stop_bits == 2) ? 2 : 0;
        coding[5] = (uint8_t)cfg->parity;
        coding[6] = cfg->data_bits;
        rc = ser->usb->control_transfer(ser->handle, 0x21, 0x20, 0,
                                        (uint16_t)ser->ctrl_iface, coding, 7, 1000);
    } else if (ser->driver == IUH_SER_DRV_FTDI) {
        rc = ftdi_set_line(ser, cfg);
    } else if (ser->driver == IUH_SER_DRV_CP210X) {
        uint8_t b[4] = {
            (uint8_t)(cfg->baud & 0xff),
            (uint8_t)((cfg->baud >> 8) & 0xff),
            (uint8_t)((cfg->baud >> 16) & 0xff),
            (uint8_t)((cfg->baud >> 24) & 0xff),
        };
        rc = ser->usb->control_transfer(ser->handle, 0x41, 0x1E, 0,
                                        (uint16_t)ser->ctrl_iface, b, 4, 1000);
        if (rc >= 0) {
            uint16_t lctl = (uint16_t)((cfg->data_bits << 8) | ((uint16_t)cfg->parity << 4) |
                                       (cfg->stop_bits == 2 ? 2 : 0));
            rc = ser->usb->control_transfer(ser->handle, 0x41, 0x03, lctl,
                                            (uint16_t)ser->ctrl_iface, NULL, 0, 1000);
        }
    } else if (ser->driver == IUH_SER_DRV_CH34X) {
        rc = ch34x_set_line(ser, cfg);
    }

    if (rc >= 0) {
        ser->line_cfg = *cfg;
        return 0;
    }
    return rc;
}

int iuh_ser_set_dtr_rts(iuh_serial_t *ser, bool dtr, bool rts) {
    if (!ser || !ser->handle) return IUH_LIBUSB_ERROR_INVALID_PARAM;
    ser->dtr = dtr;
    ser->rts = rts;
    int rc = 0;

    if (ser->driver == IUH_SER_DRV_CDC_ACM || ser->driver == IUH_SER_DRV_PL2303) {
        uint16_t val = (uint16_t)((dtr ? 1U : 0U) | (rts ? 2U : 0U));
        rc = ser->usb->control_transfer(ser->handle, 0x21, 0x22, val,
                                        (uint16_t)ser->ctrl_iface, NULL, 0, 1000);
    } else if (ser->driver == IUH_SER_DRV_FTDI) {
        uint16_t val = (uint16_t)(0x0300U | (dtr ? 0x01U : 0U) | (rts ? 0x02U : 0U));
        rc = ser->usb->control_transfer(ser->handle, 0x40, 0x01, val,
                                        (uint16_t)(ser->ctrl_iface + 1), NULL, 0, 1000);
    } else if (ser->driver == IUH_SER_DRV_CP210X) {
        uint16_t val = (uint16_t)(0x0300U | (dtr ? 0x01U : 0U) | (rts ? 0x02U : 0U));
        rc = ser->usb->control_transfer(ser->handle, 0x41, 0x07, val,
                                        (uint16_t)ser->ctrl_iface, NULL, 0, 1000);
    } else if (ser->driver == IUH_SER_DRV_CH34X) {
        uint16_t val = (uint16_t)(~((dtr ? 0x20U : 0U) | (rts ? 0x40U : 0U)) & 0xffU);
        rc = ser->usb->control_transfer(ser->handle, 0x40, 0xA4, val, 0, NULL, 0, 1000);
    }
    return (rc >= 0) ? 0 : rc;
}

bool iuh_ser_is_disconnect_err(int rc) {
    return rc == IUH_LIBUSB_ERROR_NO_DEVICE ||
           rc == IUH_LIBUSB_ERROR_IO ||
           rc == IUH_LIBUSB_ERROR_PIPE ||
           rc == IUH_LIBUSB_ERROR_NOT_FOUND;
}

int iuh_ser_set_rs485(iuh_serial_t *ser, const iuh_rs485_cfg_t *cfg) {
    if (!ser || !cfg) return IUH_LIBUSB_ERROR_INVALID_PARAM;
    ser->rs485 = *cfg;
    if (ser->rs485.enabled && ser->handle) {
        /* Place transceiver in RX mode (!rts_on_tx) immediately */
        return iuh_ser_set_dtr_rts(ser, ser->dtr, !ser->rs485.rts_on_tx);
    }
    return 0;
}

int iuh_ser_get_modem_status(iuh_serial_t *ser, iuh_modem_status_t *out) {
    if (!ser || !ser->handle || !out) return IUH_LIBUSB_ERROR_INVALID_PARAM;
    memset(out, 0, sizeof(*out));

    if (ser->driver == IUH_SER_DRV_FTDI) {
        uint8_t buf[2] = {0, 0};
        uint16_t idx = (uint16_t)(ser->ctrl_iface + 1);
        int rc = ser->usb->control_transfer(ser->handle, 0xC0, 0x05, 0, idx, buf, 2, 500);
        if (rc < 2) return (rc < 0) ? rc : IUH_LIBUSB_ERROR_IO;
        ser->ftdi_modem_status = buf[0];
        out->cts = (buf[0] & 0x10U) != 0;
        out->dsr = (buf[0] & 0x20U) != 0;
        out->ri  = (buf[0] & 0x40U) != 0;
        out->dcd = (buf[0] & 0x80U) != 0;
        return 0;
    }
    if (ser->driver == IUH_SER_DRV_CP210X) {
        uint8_t val = 0;
        int rc = ser->usb->control_transfer(ser->handle, 0xC1, 0x08, 0,
                                            (uint16_t)ser->ctrl_iface, &val, 1, 500);
        if (rc < 1) return (rc < 0) ? rc : IUH_LIBUSB_ERROR_IO;
        out->cts = (val & 0x10U) != 0;
        out->dsr = (val & 0x20U) != 0;
        out->ri  = (val & 0x40U) != 0;
        out->dcd = (val & 0x80U) != 0;
        return 0;
    }
    if (ser->driver == IUH_SER_DRV_CH34X) {
        uint8_t buf[2] = {0, 0};
        int rc = ser->usb->control_transfer(ser->handle, 0xC0, 0x95, 0x0706, 0, buf, 2, 500);
        if (rc < 1) return (rc < 0) ? rc : IUH_LIBUSB_ERROR_IO;
        /* CH34x status register bits are active-low */
        uint8_t s = (uint8_t)(~buf[0]);
        out->cts = (s & 0x01U) != 0;
        out->dsr = (s & 0x02U) != 0;
        out->ri  = (s & 0x04U) != 0;
        out->dcd = (s & 0x08U) != 0;
        return 0;
    }
    return IUH_LIBUSB_ERROR_NOT_SUPPORTED;
}

int iuh_ser_send_break(iuh_serial_t *ser, unsigned duration_ms) {
    if (!ser || !ser->handle) return IUH_LIBUSB_ERROR_INVALID_PARAM;
    if (duration_ms == 0) duration_ms = 250;

    if (ser->driver == IUH_SER_DRV_CDC_ACM || ser->driver == IUH_SER_DRV_PL2303) {
        int rc = ser->usb->control_transfer(ser->handle, 0x21, 0x23, (uint16_t)duration_ms,
                                            (uint16_t)ser->ctrl_iface, NULL, 0, 1000);
        return (rc >= 0) ? 0 : rc;
    }
    if (ser->driver == IUH_SER_DRV_FTDI) {
        uint16_t idx = (uint16_t)(ser->ctrl_iface + 1);
        uint16_t base = ser->ftdi_lcr ? ser->ftdi_lcr : 8;
        int rc = ser->usb->control_transfer(ser->handle, 0x40, 0x04, (uint16_t)(base | 0x4000U),
                                            idx, NULL, 0, 500);
        if (rc < 0) return rc;
        usleep((useconds_t)duration_ms * 1000U);
        rc = ser->usb->control_transfer(ser->handle, 0x40, 0x04, base, idx, NULL, 0, 500);
        return (rc >= 0) ? 0 : rc;
    }
    if (ser->driver == IUH_SER_DRV_CP210X) {
        ser->usb->control_transfer(ser->handle, 0x41, 0x05, 1, (uint16_t)ser->ctrl_iface, NULL, 0, 500);
        usleep((useconds_t)duration_ms * 1000U);
        ser->usb->control_transfer(ser->handle, 0x41, 0x05, 0, (uint16_t)ser->ctrl_iface, NULL, 0, 500);
        return 0;
    }
    if (ser->driver == IUH_SER_DRV_CH34X) {
        uint8_t brk[2] = { 0x01, 0x40 };
        int rc = ser->usb->control_transfer(ser->handle, 0xC0, 0x95, 0x1805, 0, brk, 2, 500);
        if (rc < 0) return rc;
        uint16_t off_val = (uint16_t)((((uint16_t)brk[1] & ~0x40U) << 8) | (brk[0] & ~0x01U));
        uint16_t on_val  = (uint16_t)((((uint16_t)brk[1] | 0x40U) << 8) | (brk[0] | 0x01U));
        ser->usb->control_transfer(ser->handle, 0x40, 0x9A, 0x1805, off_val, NULL, 0, 500);
        usleep((useconds_t)duration_ms * 1000U);
        rc = ser->usb->control_transfer(ser->handle, 0x40, 0x9A, 0x1805, on_val, NULL, 0, 500);
        return (rc >= 0) ? 0 : rc;
    }
    return IUH_LIBUSB_ERROR_NOT_SUPPORTED;
}

int iuh_ser_purge(iuh_serial_t *ser, bool rx, bool tx) {
    if (!ser || !ser->handle) return IUH_LIBUSB_ERROR_INVALID_PARAM;
    int rc = 0;

    if (ser->driver == IUH_SER_DRV_FTDI) {
        uint16_t idx = (uint16_t)(ser->ctrl_iface + 1);
        if (rx) rc = ser->usb->control_transfer(ser->handle, 0x40, 0x00, 0x0001, idx, NULL, 0, 500);
        if (tx && rc >= 0) rc = ser->usb->control_transfer(ser->handle, 0x40, 0x00, 0x0002, idx, NULL, 0, 500);
    } else if (ser->driver == IUH_SER_DRV_CP210X) {
        uint16_t mask = (uint16_t)((tx ? 0x0005U : 0U) | (rx ? 0x000AU : 0U));
        if (mask) {
            rc = ser->usb->control_transfer(ser->handle, 0x41, 0x12, mask,
                                            (uint16_t)ser->ctrl_iface, NULL, 0, 500);
        }
    }

    /* Drain any queued bulk IN packets so caller sees fresh bytes */
    if (rx) {
        uint8_t drain[512];
        for (int i = 0; i < 8; i++) {
            int n = iuh_ser_read(ser, drain, sizeof(drain), 10);
            if (n <= 0) break;
        }
    }
    return (rc >= 0) ? 0 : rc;
}

int iuh_ser_pulse_reset_ms(iuh_serial_t *ser, iuh_reset_preset_t preset, unsigned pulse_ms) {
    if (!ser || !ser->handle) return IUH_LIBUSB_ERROR_INVALID_PARAM;
    if (pulse_ms == 0) pulse_ms = 100;
    if (pulse_ms > 5000) pulse_ms = 5000;

    bool prev_dtr = ser->dtr;
    bool prev_rts = ser->rts;
    int rc = 0;

    switch (preset) {
    case IUH_RESET_DTR:
    case IUH_RESET_ARDUINO:
        rc = iuh_ser_set_dtr_rts(ser, false, prev_rts);
        usleep((useconds_t)pulse_ms * 1000U);
        if (rc == 0) rc = iuh_ser_set_dtr_rts(ser, true, prev_rts);
        break;
    case IUH_RESET_RTS:
        rc = iuh_ser_set_dtr_rts(ser, prev_dtr, true);
        usleep((useconds_t)pulse_ms * 1000U);
        if (rc == 0) rc = iuh_ser_set_dtr_rts(ser, prev_dtr, false);
        break;
    case IUH_RESET_ESP32:
        /* Standard ESP32 auto-reset circuit: RTS=1 pulls EN low, DTR=0 keeps IO0 high */
        rc = iuh_ser_set_dtr_rts(ser, false, true);
        usleep((useconds_t)pulse_ms * 1000U);
        if (rc == 0) rc = iuh_ser_set_dtr_rts(ser, false, false);
        break;
    case IUH_RESET_ESP32_BOOT: {
        /* Classic esptool sequence: IO0 low (DTR=1,RTS=0), assert EN low (DTR=0,RTS=1), release EN while IO0 low */
        unsigned hold_ms = pulse_ms / 2U;
        if (hold_ms < 20) hold_ms = 20;
        rc = iuh_ser_set_dtr_rts(ser, false, true);
        usleep((useconds_t)pulse_ms * 1000U);
        if (rc == 0) rc = iuh_ser_set_dtr_rts(ser, true, false);
        usleep((useconds_t)hold_ms * 1000U);
        if (rc == 0) rc = iuh_ser_set_dtr_rts(ser, false, false);
        break;
    }
    default:
        return IUH_LIBUSB_ERROR_INVALID_PARAM;
    }
    return rc;
}

int iuh_ser_pulse_reset(iuh_serial_t *ser, iuh_reset_preset_t preset) {
    return iuh_ser_pulse_reset_ms(ser, preset, 100);
}

int iuh_ser_read(iuh_serial_t *ser, uint8_t *buf, size_t cap, unsigned timeout_ms) {
    if (!ser || !ser->handle || !buf || cap == 0) return IUH_LIBUSB_ERROR_INVALID_PARAM;

    if (ser->driver != IUH_SER_DRV_FTDI) {
        int xfer = 0;
        int rc = ser->usb->bulk_transfer(ser->handle, ser->ep_in, buf, (int)cap, &xfer, timeout_ms);
        if (rc == IUH_LIBUSB_ERROR_TIMEOUT) {
            if (xfer <= 0) return 0;
        } else if (rc != 0) {
            return rc;
        }
        if (xfer > 0) ser->rx_bytes += (uint64_t)xfer;
        return xfer;
    }

    /* FTDI emits a 2-byte status-only packet every latency timer (2ms).
     * Loop until payload bytes arrive or the full timeout_ms budget expires. */
    uint64_t deadline = (timeout_ms > 0) ? (monotonic_ms() + (uint64_t)timeout_ms) : 0;
    size_t pkt = ser->ep_in_maxpkt ? ser->ep_in_maxpkt : 64;

    for (;;) {
        unsigned rem_ms = 0;
        if (timeout_ms > 0) {
            uint64_t now = monotonic_ms();
            if (now >= deadline) return 0;
            rem_ms = (unsigned)(deadline - now);
        }

        int xfer = 0;
        int rc = ser->usb->bulk_transfer(ser->handle, ser->ep_in, buf, (int)cap, &xfer, rem_ms);
        if (rc == IUH_LIBUSB_ERROR_TIMEOUT) {
            if (xfer <= 0) return 0;
        } else if (rc != 0) {
            return rc;
        }

        size_t dst = 0;
        for (size_t off = 0; off < (size_t)xfer; off += pkt) {
            size_t chunk = (size_t)xfer - off;
            if (chunk > pkt) chunk = pkt;
            if (chunk >= 2) {
                ser->ftdi_modem_status = buf[off];
                uint8_t lsr = buf[off + 1];
                if (lsr & 0x02U) ser->rx_err.overrun++;
                if (lsr & 0x04U) ser->rx_err.parity++;
                if (lsr & 0x08U) ser->rx_err.framing++;
                if (lsr & 0x10U) ser->rx_err.brk++;
            }
            if (chunk > 2) {
                memmove(buf + dst, buf + off + 2, chunk - 2);
                dst += chunk - 2;
            }
        }

        if (dst > 0) {
            ser->rx_bytes += dst;
            return (int)dst;
        }
        if (rc == IUH_LIBUSB_ERROR_TIMEOUT || timeout_ms == 0) {
            return 0;
        }
    }
}

int iuh_ser_write(iuh_serial_t *ser, const uint8_t *buf, size_t len, unsigned timeout_ms) {
    if (!ser || !ser->handle || !buf) return IUH_LIBUSB_ERROR_INVALID_PARAM;
    if (len == 0) return 0;

    bool rs485 = ser->rs485.enabled;
    if (rs485) {
        int rrc = iuh_ser_set_dtr_rts(ser, ser->dtr, ser->rs485.rts_on_tx);
        if (rrc < 0) return rrc;
        if (ser->rs485.delay_before_us > 0) {
            usleep((useconds_t)ser->rs485.delay_before_us);
        }
    }

    size_t sent = 0;
    int last_rc = 0;
    while (sent < len) {
        int xfer = 0;
        int rc = ser->usb->bulk_transfer(ser->handle, ser->ep_out,
                                         (unsigned char *)(buf + sent),
                                         (int)(len - sent), &xfer, timeout_ms);
        if (rc != 0 && rc != IUH_LIBUSB_ERROR_TIMEOUT) {
            last_rc = rc;
            break;
        }
        if (xfer <= 0) break;
        sent += (size_t)xfer;
    }

    if (rs485) {
        if (sent > 0) {
            uint32_t baud = ser->line_cfg.baud ? ser->line_cfg.baud : 115200;
            uint64_t wire_us = ((uint64_t)sent * 10ULL * 1000000ULL + baud - 1) / baud;
            uint64_t total_us = wire_us + (uint64_t)ser->rs485.delay_after_us;
            if (total_us > 5000000ULL) total_us = 5000000ULL;
            if (total_us > 0) usleep((useconds_t)total_us);
        }
        iuh_ser_set_dtr_rts(ser, ser->dtr, !ser->rs485.rts_on_tx);
    }

    if (last_rc != 0) return last_rc;
    ser->tx_bytes += sent;
    return (int)sent;
}
