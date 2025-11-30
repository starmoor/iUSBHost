#ifndef IUH_SERIAL_H
#define IUH_SERIAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "iuh/libusb_dyn.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * libiuh Serial C ABI (v1):
 * - Pure C, zero ObjC runtime dependencies, thread-safe when caller serializes
 *   operations on a single iuh_serial_t handle (e.g. via mutex).
 * - Error code contract:
 *     >= 0                          : success (iuh_ser_read() == 0 means timeout)
 *     IUH_LIBUSB_ERROR_NOT_SUPPORTED: operation unsupported by this chip
 *     IUH_LIBUSB_ERROR_INVALID_PARAM: invalid argument
 *     Other < 0 (e.g. NO_DEVICE/IO) : transport failure; use iuh_ser_is_disconnect_err()
 */
#define IUH_SERIAL_ABI_VERSION 1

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

typedef enum {
    IUH_RESET_NONE = 0,
    IUH_RESET_DTR,        /* Pulse DTR low->high */
    IUH_RESET_RTS,        /* Pulse RTS low->high */
    IUH_RESET_ESP32,      /* Standard ESP32 EN reset (RTS pulse, DTR=0) */
    IUH_RESET_ESP32_BOOT, /* ESP32 enter UART bootloader (IO0 low during EN release) */
    IUH_RESET_ARDUINO,    /* Arduino DTR reset pulse */
} iuh_reset_preset_t;

typedef struct {
    uint32_t     baud;
    uint8_t      data_bits; /* 5, 6, 7, 8 */
    iuh_parity_t parity;
    uint8_t      stop_bits; /* 1 or 2 */
} iuh_line_cfg_t;

typedef struct {
    uint64_t overrun;
    uint64_t parity;
    uint64_t framing;
    uint64_t brk;
} iuh_ser_rx_err_t;

typedef struct {
    bool cts;
    bool dsr;
    bool dcd;
    bool ri;
} iuh_modem_status_t;

typedef struct {
    bool     enabled;
    bool     rts_on_tx;       /* true: RTS=1 during TX, 0 during RX; false: inverted */
    unsigned delay_before_us; /* settle delay after asserting RTS before TX */
    unsigned delay_after_us;  /* extra delay after TX wire drain before releasing RTS */
} iuh_rs485_cfg_t;

typedef struct {
    uint8_t       bus;
    uint8_t       addr;
    uint16_t      vid;
    uint16_t      pid;
    iuh_ser_drv_t driver;
    uint8_t       port_index;   /* 0-based serial port index on this device */
    int           ctrl_iface;
    int           data_iface;
    uint8_t       ep_in;
    uint8_t       ep_out;
    uint16_t      ep_in_maxpkt;
    char          port_path[32]; /* USB topology path, e.g. "1-1.2" */
    char          product[128];
    char          serial[128];
} iuh_ser_port_info_t;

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
    iuh_line_cfg_t        line_cfg;
    bool                  dtr;
    bool                  rts;
    bool                  ftdi_hispeed;
    bool                  ftdi_multichan;
    uint16_t              ftdi_lcr;
    uint8_t               ftdi_modem_status;
    uint64_t              rx_bytes;
    uint64_t              tx_bytes;
    iuh_ser_rx_err_t      rx_err;
    iuh_rs485_cfg_t       rs485;
    char                  port_path[32];
    char                  product[128];
    char                  serial[128];
} iuh_serial_t;

const char        *iuh_ser_drv_name(iuh_ser_drv_t drv);
iuh_ser_drv_t      iuh_ser_parse_drv(const char *name);
bool               iuh_ser_parse_format(const char *fmt, iuh_line_cfg_t *cfg);
void               iuh_ser_format_str(const iuh_line_cfg_t *cfg, char out[4]);
iuh_reset_preset_t iuh_ser_parse_reset_preset(const char *name);

/* Custom VID/PID probe table (overrides built-in table; also auto-loads IUH_SERIAL_VIDPIDS env). */
int                iuh_ser_register_vidpid(uint16_t vid, uint16_t pid, iuh_ser_drv_t drv);
void               iuh_ser_clear_custom_vidpids(void);
bool               iuh_ser_parse_vidpid_rule(const char *spec, uint16_t *vid, uint16_t *pid,
                                             iuh_ser_drv_t *drv);
iuh_ser_drv_t      iuh_ser_lookup_vidpid(uint16_t vid, uint16_t pid);

/* Enumerate all serial ports exposed by a single USB device (supports multi-port chips). */
size_t iuh_ser_detect_ports(const iuh_libusb_t *usb, libusb_device *dev,
                            const struct libusb_device_descriptor *desc,
                            iuh_ser_port_info_t *out_ports, size_t max_ports);

/* Convenience: detect the first serial port on a USB device. */
iuh_ser_drv_t iuh_ser_detect(const iuh_libusb_t *usb, libusb_device *dev,
                             const struct libusb_device_descriptor *desc,
                             int *out_ctrl_iface, int *out_data_iface,
                             uint8_t *out_ep_in, uint8_t *out_ep_out,
                             uint16_t *out_ep_in_maxpkt);

/* Open a serial port on dev. Pass target_iface = -1 to open the first detected port. */
int  iuh_ser_open_iface(iuh_serial_t *ser, const iuh_libusb_t *usb, libusb_device *dev,
                        const struct libusb_device_descriptor *desc,
                        iuh_ser_drv_t forced_drv, int target_iface);
int  iuh_ser_open(iuh_serial_t *ser, const iuh_libusb_t *usb, libusb_device *dev,
                  const struct libusb_device_descriptor *desc, iuh_ser_drv_t forced_drv);
void iuh_ser_close(iuh_serial_t *ser);

int  iuh_ser_set_line(iuh_serial_t *ser, const iuh_line_cfg_t *cfg);
int  iuh_ser_set_dtr_rts(iuh_serial_t *ser, bool dtr, bool rts);
int  iuh_ser_set_rs485(iuh_serial_t *ser, const iuh_rs485_cfg_t *cfg);
int  iuh_ser_get_modem_status(iuh_serial_t *ser, iuh_modem_status_t *out);
int  iuh_ser_send_break(iuh_serial_t *ser, unsigned duration_ms);
int  iuh_ser_purge(iuh_serial_t *ser, bool rx, bool tx);
int  iuh_ser_pulse_reset(iuh_serial_t *ser, iuh_reset_preset_t preset);
int  iuh_ser_pulse_reset_ms(iuh_serial_t *ser, iuh_reset_preset_t preset, unsigned pulse_ms);

/* Classify fatal disconnect/transport errors vs recoverable/unsupported errors. */
bool iuh_ser_is_disconnect_err(int rc);

/* Returns >= 0 bytes read (0 on timeout), or < 0 on fatal error */
int  iuh_ser_read(iuh_serial_t *ser, uint8_t *buf, size_t cap, unsigned timeout_ms);
/* Returns >= 0 bytes written, or < 0 on fatal error */
int  iuh_ser_write(iuh_serial_t *ser, const uint8_t *buf, size_t len, unsigned timeout_ms);

/* Pure baud-rate calculation helpers (exposed for verification and testing). */
uint32_t iuh_ch34x_calc_baud(uint32_t baud, uint16_t *out_reg_1312, uint16_t *out_reg_0f2c);
uint32_t iuh_ftdi_calc_baud(uint32_t baud, bool hispeed, bool multichan, uint8_t chan_idx,
                            uint16_t *out_wval, uint16_t *out_widx);

#ifdef __cplusplus
}
#endif

#endif /* IUH_SERIAL_H */
