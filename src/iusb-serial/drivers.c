#include "drivers.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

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

static iuh_ser_drv_t detect_by_vidpid(uint16_t vid, uint16_t pid) {
    if (vid == 0x0403) {
        /* FTDI FT232R / FT232H / FT2232 / FT4232 / FT230X */
        if (pid == 0x6001 || pid == 0x6010 || pid == 0x6011 ||
            pid == 0x6014 || pid == 0x6015) {
            return IUH_SER_DRV_FTDI;
        }
    }
    if (vid == 0x10c4) {
        /* Silicon Labs CP210x */
        if (pid == 0xea60 || pid == 0xea70 || pid == 0xea71 || pid == 0xea80) {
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

iuh_ser_drv_t iuh_ser_detect(const iuh_libusb_t *usb, libusb_device *dev,
                             const struct libusb_device_descriptor *desc,
                             int *out_ctrl_iface, int *out_data_iface,
                             uint8_t *out_ep_in, uint8_t *out_ep_out,
                             uint16_t *out_ep_in_maxpkt) {
    struct libusb_config_descriptor *cfg = NULL;
    if (usb->get_active_config_descriptor(dev, &cfg) != 0 || !cfg) {
        return IUH_SER_DRV_NONE;
    }

    iuh_ser_drv_t drv = detect_by_vidpid(desc->idVendor, desc->idProduct);
    int ctrl_if = -1, data_if = -1;
    uint8_t ep_in = 0, ep_out = 0;
    uint16_t maxpkt = 64;

    if (drv != IUH_SER_DRV_NONE) {
        for (uint8_t k = 0; k < cfg->bNumInterfaces; k++) {
            const struct libusb_interface *itf = &cfg->interface[k];
            if (itf->num_altsetting > 0) {
                const struct libusb_interface_descriptor *alt = &itf->altsetting[0];
                if (find_bulk_eps(alt, &ep_in, &ep_out, &maxpkt)) {
                    ctrl_if = alt->bInterfaceNumber;
                    data_if = alt->bInterfaceNumber;
                    break;
                }
            }
        }
        if (data_if < 0) drv = IUH_SER_DRV_NONE;
    } else {
        /* Probe for USB CDC-ACM (class 0x02/0x02) + CDC-Data (class 0x0a) */
        for (uint8_t k = 0; k < cfg->bNumInterfaces; k++) {
            const struct libusb_interface *itf = &cfg->interface[k];
            if (itf->num_altsetting == 0) continue;
            const struct libusb_interface_descriptor *alt = &itf->altsetting[0];
            if (alt->bInterfaceClass == 0x02 && alt->bInterfaceSubClass == 0x02 && ctrl_if < 0) {
                ctrl_if = alt->bInterfaceNumber;
            }
            if (alt->bInterfaceClass == 0x0a && data_if < 0) {
                if (find_bulk_eps(alt, &ep_in, &ep_out, &maxpkt)) {
                    data_if = alt->bInterfaceNumber;
                }
            }
        }
        if (ctrl_if >= 0 && data_if >= 0) {
            drv = IUH_SER_DRV_CDC_ACM;
        }
    }

    usb->free_config_descriptor(cfg);

    if (drv != IUH_SER_DRV_NONE) {
        if (out_ctrl_iface) *out_ctrl_iface = ctrl_if;
        if (out_data_iface) *out_data_iface = data_if;
        if (out_ep_in) *out_ep_in = ep_in;
        if (out_ep_out) *out_ep_out = ep_out;
        if (out_ep_in_maxpkt) *out_ep_in_maxpkt = maxpkt;
    }
    return drv;
}

int iuh_ser_open(iuh_serial_t *ser, const iuh_libusb_t *usb, libusb_device *dev,
                 const struct libusb_device_descriptor *desc, iuh_ser_drv_t forced_drv) {
    memset(ser, 0, sizeof(*ser));
    ser->usb = usb;
    ser->vid = desc->idVendor;
    ser->pid = desc->idProduct;
    ser->bus = usb->get_bus_number(dev);
    ser->addr = usb->get_device_address(dev);
    ser->ctrl_iface = -1;
    ser->data_iface = -1;

    iuh_ser_drv_t drv = iuh_ser_detect(usb, dev, desc,
                                       &ser->ctrl_iface, &ser->data_iface,
                                       &ser->ep_in, &ser->ep_out, &ser->ep_in_maxpkt);
    if (forced_drv != IUH_SER_DRV_NONE) {
        drv = forced_drv;
        if (ser->data_iface < 0) {
            /* Fall back to first interface with bulk IN/OUT */
            struct libusb_config_descriptor *cfg = NULL;
            if (usb->get_active_config_descriptor(dev, &cfg) == 0 && cfg) {
                for (uint8_t k = 0; k < cfg->bNumInterfaces; k++) {
                    if (cfg->interface[k].num_altsetting > 0) {
                        const struct libusb_interface_descriptor *alt = &cfg->interface[k].altsetting[0];
                        if (find_bulk_eps(alt, &ser->ep_in, &ser->ep_out, &ser->ep_in_maxpkt)) {
                            ser->ctrl_iface = alt->bInterfaceNumber;
                            ser->data_iface = alt->bInterfaceNumber;
                            break;
                        }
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

    int rc = usb->open(dev, &ser->handle);
    if (rc != 0) return rc;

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
        /* Best-effort claim on CDC control interface */
        usb->claim_interface(ser->handle, ser->ctrl_iface);
    }

    /* Chip-specific initialization */
    if (drv == IUH_SER_DRV_FTDI) {
        uint16_t idx = (uint16_t)(ser->ctrl_iface + 1);
        usb->control_transfer(ser->handle, 0x40, 0x00, 0x0000, idx, NULL, 0, 1000); /* Reset */
        usb->control_transfer(ser->handle, 0x40, 0x02, 0x0000, idx, NULL, 0, 1000); /* No flow ctrl */
    } else if (drv == IUH_SER_DRV_CP210X) {
        usb->control_transfer(ser->handle, 0x41, 0x00, 0x0001, (uint16_t)ser->ctrl_iface,
                              NULL, 0, 1000); /* IFC_ENABLE */
    } else if (drv == IUH_SER_DRV_CH34X) {
        usb->control_transfer(ser->handle, 0x40, 0xA1, 0x0000, 0x0000, NULL, 0, 1000);
    }

    return 0;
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

static int ftdi_set_line(iuh_serial_t *ser, const iuh_line_cfg_t *cfg) {
    static const uint8_t frac_code[8] = { 0, 3, 2, 4, 1, 5, 6, 7 };
    uint32_t baud = cfg->baud ? cfg->baud : 115200;
    uint32_t div8 = (3000000U * 8U + baud / 2U) / baud;
    if (div8 < 8) div8 = 8;
    uint32_t encoded = (div8 >> 3) | ((uint32_t)frac_code[div8 & 7] << 14);
    if (encoded == 1) encoded = 0;

    uint16_t wval = (uint16_t)(encoded & 0xffff);
    uint16_t widx = (uint16_t)(((encoded >> 16) & 0x00ff) | ((uint16_t)(ser->ctrl_iface + 1) << 8));
    int rc = ser->usb->control_transfer(ser->handle, 0x40, 0x03, wval, widx, NULL, 0, 1000);
    if (rc < 0) return rc;

    uint16_t lcr = cfg->data_bits;
    if (cfg->parity == IUH_PARITY_ODD)  lcr |= (1U << 8);
    if (cfg->parity == IUH_PARITY_EVEN) lcr |= (2U << 8);
    if (cfg->stop_bits == 2)            lcr |= (2U << 11);
    return ser->usb->control_transfer(ser->handle, 0x40, 0x04, lcr,
                                      (uint16_t)(ser->ctrl_iface + 1), NULL, 0, 1000);
}

static int ch34x_set_line(iuh_serial_t *ser, const iuh_line_cfg_t *cfg) {
    uint32_t baud = cfg->baud ? cfg->baud : 115200;
    uint32_t factor = 1532620800U / baud;
    uint16_t divisor = 3;
    while (factor > 0xfff0U && divisor > 0) {
        factor >>= 3;
        divisor--;
    }
    factor = 0x10000U - factor;
    uint16_t a = (uint16_t)((factor & 0xff00U) | divisor | 0x80U);
    uint16_t b = (uint16_t)(factor & 0x00ffU);

    int rc = ser->usb->control_transfer(ser->handle, 0x40, 0x9A, 0x1312, a, NULL, 0, 1000);
    if (rc < 0) return rc;
    rc = ser->usb->control_transfer(ser->handle, 0x40, 0x9A, 0x0F2C, b, NULL, 0, 1000);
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

    if (ser->driver == IUH_SER_DRV_CDC_ACM || ser->driver == IUH_SER_DRV_PL2303) {
        uint8_t coding[7];
        coding[0] = (uint8_t)(cfg->baud & 0xff);
        coding[1] = (uint8_t)((cfg->baud >> 8) & 0xff);
        coding[2] = (uint8_t)((cfg->baud >> 16) & 0xff);
        coding[3] = (uint8_t)((cfg->baud >> 24) & 0xff);
        coding[4] = (cfg->stop_bits == 2) ? 2 : 0;
        coding[5] = (uint8_t)cfg->parity;
        coding[6] = cfg->data_bits;
        int rc = ser->usb->control_transfer(ser->handle, 0x21, 0x20, 0,
                                            (uint16_t)ser->ctrl_iface, coding, 7, 1000);
        return (rc >= 0) ? 0 : rc;
    }
    if (ser->driver == IUH_SER_DRV_FTDI) {
        int rc = ftdi_set_line(ser, cfg);
        return (rc >= 0) ? 0 : rc;
    }
    if (ser->driver == IUH_SER_DRV_CP210X) {
        uint8_t b[4] = {
            (uint8_t)(cfg->baud & 0xff),
            (uint8_t)((cfg->baud >> 8) & 0xff),
            (uint8_t)((cfg->baud >> 16) & 0xff),
            (uint8_t)((cfg->baud >> 24) & 0xff),
        };
        int rc = ser->usb->control_transfer(ser->handle, 0x41, 0x1E, 0,
                                            (uint16_t)ser->ctrl_iface, b, 4, 1000);
        if (rc < 0) return rc;
        uint16_t lctl = (uint16_t)((cfg->data_bits << 8) | ((uint16_t)cfg->parity << 4) |
                                   (cfg->stop_bits == 2 ? 2 : 0));
        rc = ser->usb->control_transfer(ser->handle, 0x41, 0x03, lctl,
                                        (uint16_t)ser->ctrl_iface, NULL, 0, 1000);
        return (rc >= 0) ? 0 : rc;
    }
    if (ser->driver == IUH_SER_DRV_CH34X) {
        int rc = ch34x_set_line(ser, cfg);
        return (rc >= 0) ? 0 : rc;
    }
    return IUH_LIBUSB_ERROR_NOT_SUPPORTED;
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

int iuh_ser_send_break(iuh_serial_t *ser, unsigned duration_ms) {
    if (!ser || !ser->handle) return IUH_LIBUSB_ERROR_INVALID_PARAM;
    if (duration_ms == 0) duration_ms = 250;

    if (ser->driver == IUH_SER_DRV_CDC_ACM || ser->driver == IUH_SER_DRV_PL2303) {
        int rc = ser->usb->control_transfer(ser->handle, 0x21, 0x23, (uint16_t)duration_ms,
                                            (uint16_t)ser->ctrl_iface, NULL, 0, 1000);
        return (rc >= 0) ? 0 : rc;
    }
    if (ser->driver == IUH_SER_DRV_CP210X) {
        ser->usb->control_transfer(ser->handle, 0x41, 0x05, 1, (uint16_t)ser->ctrl_iface, NULL, 0, 500);
        usleep((useconds_t)duration_ms * 1000U);
        ser->usb->control_transfer(ser->handle, 0x41, 0x05, 0, (uint16_t)ser->ctrl_iface, NULL, 0, 500);
        return 0;
    }
    return IUH_LIBUSB_ERROR_NOT_SUPPORTED;
}

int iuh_ser_read(iuh_serial_t *ser, uint8_t *buf, size_t cap, unsigned timeout_ms) {
    if (!ser || !ser->handle || !buf || cap == 0) return IUH_LIBUSB_ERROR_INVALID_PARAM;

    int xfer = 0;
    int rc = ser->usb->bulk_transfer(ser->handle, ser->ep_in, buf, (int)cap, &xfer, timeout_ms);
    if (rc == IUH_LIBUSB_ERROR_TIMEOUT) {
        if (xfer <= 0) return 0;
    } else if (rc != 0) {
        return rc;
    }

    if (ser->driver == IUH_SER_DRV_FTDI && xfer > 0) {
        /* Strip 2-byte FTDI status header at the start of every max_packet chunk */
        size_t pkt = ser->ep_in_maxpkt ? ser->ep_in_maxpkt : 64;
        size_t dst = 0;
        for (size_t off = 0; off < (size_t)xfer; off += pkt) {
            size_t chunk = (size_t)xfer - off;
            if (chunk > pkt) chunk = pkt;
            if (chunk > 2) {
                memmove(buf + dst, buf + off + 2, chunk - 2);
                dst += chunk - 2;
            }
        }
        return (int)dst;
    }
    return xfer;
}

int iuh_ser_write(iuh_serial_t *ser, const uint8_t *buf, size_t len, unsigned timeout_ms) {
    if (!ser || !ser->handle || !buf) return IUH_LIBUSB_ERROR_INVALID_PARAM;
    size_t sent = 0;
    while (sent < len) {
        int xfer = 0;
        int rc = ser->usb->bulk_transfer(ser->handle, ser->ep_out,
                                         (unsigned char *)(buf + sent),
                                         (int)(len - sent), &xfer, timeout_ms);
        if (rc != 0 && rc != IUH_LIBUSB_ERROR_TIMEOUT) return rc;
        if (xfer <= 0) break;
        sent += (size_t)xfer;
    }
    return (int)sent;
}
