#ifndef IUH_SERIAL_CTL_H
#define IUH_SERIAL_CTL_H

#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "hub.h"
#include "iuh/serial.h"

typedef struct {
    iuh_serial_t        ser;
    const iuh_libusb_t *usb;
    libusb_context     *usb_ctx;
    pthread_mutex_t     ser_lock;

    bool                connected;
    bool                reconnect;
    bool                auto_host;
    iuh_ser_drv_t       forced_drv;
    int                 target_iface;
    bool                has_target;
    iuh_usb_target_t    target;
    char                req_serial[128];
    char                req_port_path[32];
    char                match_serial[128];
    uint16_t            match_vid;
    uint16_t            match_pid;

    iuh_line_cfg_t      desired_cfg;
    int                 desired_dtr; /* -1 = keep, 0 = low, 1 = high */
    int                 desired_rts; /* -1 = keep, 0 = low, 1 = high */
    unsigned            reset_pulse_ms;
    iuh_rs485_cfg_t     desired_rs485;

    iuh_hub_t          *hub;
    int                 out_fd;
    bool               *hex_mode;
    FILE               *log_fp;
    pthread_mutex_t     fd_lock;
    volatile sig_atomic_t *stop_flag;
} iuh_session_t;

typedef struct {
    int            listen_fd;
    char           sock_path[256];
    pthread_t      tid;
    bool           running;
    iuh_session_t *sess;
} iuh_ctl_srv_t;

/* JSON escaping helper */
void iuh_json_escape(const char *src, char *dst, size_t dst_cap);

/* Start / stop the Unix domain socket JSON control server (--ctl <path>). */
int  iuh_ctl_start(iuh_ctl_srv_t *srv, iuh_session_t *sess, const char *sock_path);
void iuh_ctl_stop(iuh_ctl_srv_t *srv);

/* Handle a single JSON command line (exposed for unit testing). */
void iuh_ctl_handle_line(iuh_session_t *sess, const char *line, char *resp, size_t resp_cap);

#endif /* IUH_SERIAL_CTL_H */
