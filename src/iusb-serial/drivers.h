#ifndef IUH_SERIAL_DRIVERS_H
#define IUH_SERIAL_DRIVERS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "iuh/libusb_dyn.h"

typedef enum {
    IUH_SER_DRV_NONE = 0,
    IUH_SER_DRV_CDC_ACM,
    IUH_SER_DRV_FTDI,
    IUH_SER_DRV_CP210X,
    IUH_SER_DRV_CH34X,
    IUH_SER_DRV_PL2303,
} iuh_ser_drv_t;

typedef enum {
    IUH_PARITY_NONE = 0,
    IUH_PARITY_ODD  = 1,
    IUH_PARITY_EVEN = 2,
} iuh_parity_t;

typedef struct {
    uint32_t     baud;
    uint8_t      data_bits; /* 5, 6, 7, 8 */
    iuh_parity_t parity;
    uint8_t      stop_bits; /* 1 or 2 */
} iuh_line_cfg_t;

typedef struct {
    const iuh_libusb_t   *usb;
    libusb_device_handle *handle;
    iuh_ser_drv_t         driver;
    uint16_t              vid;
    uint16_t              pid;
    uint8_t               bus;
    uint8_t               addr;
    int                   ctrl_iface;
    int                   data_iface;
    uint8_t               ep_in;
    uint8_t               ep_out;
    uint16_t              ep_in_maxpkt;
    bool                  dtr;
    bool                  rts;
} iuh_serial_t;

const char   *iuh_ser_drv_name(iuh_ser_drv_t drv);
iuh_ser_drv_t iuh_ser_parse_drv(const char *name);
iuh_ser_drv_t iuh_ser_detect(const iuh_libusb_t *usb, libusb_device *dev,
                             const struct libusb_device_descriptor *desc,
                             int *out_ctrl_iface, int *out_data_iface,
                             uint8_t *out_ep_in, uint8_t *out_ep_out,
                             uint16_t *out_ep_in_maxpkt);

bool iuh_ser_parse_format(const char *fmt, iuh_line_cfg_t *cfg);

int  iuh_ser_open(iuh_serial_t *ser, const iuh_libusb_t *usb, libusb_device *dev,
                  const struct libusb_device_descriptor *desc, iuh_ser_drv_t forced_drv);
void iuh_ser_close(iuh_serial_t *ser);

int  iuh_ser_set_line(iuh_serial_t *ser, const iuh_line_cfg_t *cfg);
int  iuh_ser_set_dtr_rts(iuh_serial_t *ser, bool dtr, bool rts);
int  iuh_ser_send_break(iuh_serial_t *ser, unsigned duration_ms);

/* Returns >= 0 bytes read (0 on timeout), or < 0 on fatal error */
int  iuh_ser_read(iuh_serial_t *ser, uint8_t *buf, size_t cap, unsigned timeout_ms);
/* Returns >= 0 bytes written, or < 0 on fatal error */
int  iuh_ser_write(iuh_serial_t *ser, const uint8_t *buf, size_t len, unsigned timeout_ms);

#endif /* IUH_SERIAL_DRIVERS_H */
