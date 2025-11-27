#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <termios.h>
#include <unistd.h>

#include "drivers.h"
#include "iuh/usbrole.h"

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static void print_usage(FILE *fp) {
    fprintf(fp,
        "iusb-serial %s (iUSBHost) - User-space USB-to-Serial terminal & PTY/TCP bridge\n"
        "\n"
        "Supported chips: CDC-ACM, FTDI, CP210x, CH340/CH341, PL2303\n"
        "\n"
        "Usage:\n"
        "  iusb-serial list                         List detected USB-Serial adapters\n"
        "  iusb-serial [options] [VID:PID|BUS/ADDR] Connect (auto-picks first if omitted)\n"
        "\n"
        "Options:\n"
        "  -b, --baud <rate>     Baud rate (default: 115200)\n"
        "  -f, --format <fmt>    Line format: 8N1, 8E1, 8O1, 7E1, 8N2 (default: 8N1)\n"
        "  --driver <name>       Force driver: auto|cdc|ftdi|cp210x|ch34x|pl2303\n"
        "  --dtr <0|1>           Initial DTR state (default: 1)\n"
        "  --rts <0|1>           Initial RTS state (default: 1)\n"
        "  --hex                 Display received data as hex dump (terminal mode)\n"
        "  --echo                Enable local echo (terminal mode)\n"
        "  --log <file>          Append raw RX bytes to file\n"
        "  --pty [symlink]       Bridge USB serial to a virtual PTY (/dev/ttysXXX)\n"
        "  --tcp [host:]port     Bridge USB serial to a TCP server socket\n"
        "\n"
        "Interactive keys: Ctrl-] then q (quit), b (break), h (hex), d (DTR), r (RTS)\n",
        IUH_VERSION);
}

static int cmd_list(const iuh_libusb_t *usb, libusb_context *ctx) {
    libusb_device **list = NULL;
    ssize_t cnt = usb->get_device_list(ctx, &list);
    if (cnt < 0) {
        fprintf(stderr, "iusb-serial: get_device_list failed: %s\n", usb->strerror((int)cnt));
        return 1;
    }

    int found = 0;
    for (ssize_t i = 0; i < cnt; i++) {
        struct libusb_device_descriptor desc;
        if (usb->get_device_descriptor(list[i], &desc) != 0) continue;

        int ctrl_if = -1, data_if = -1;
        uint8_t ep_in = 0, ep_out = 0;
        iuh_ser_drv_t drv = iuh_ser_detect(usb, list[i], &desc,
                                           &ctrl_if, &data_if, &ep_in, &ep_out, NULL);
        if (drv == IUH_SER_DRV_NONE) continue;

        unsigned char prod[128] = {0}, ser[128] = {0};
        libusb_device_handle *h = NULL;
        if (usb->open(list[i], &h) == 0 && h) {
            if (desc.iProduct)
                usb->get_string_descriptor_ascii(h, desc.iProduct, prod, sizeof(prod) - 1);
            if (desc.iSerialNumber)
                usb->get_string_descriptor_ascii(h, desc.iSerialNumber, ser, sizeof(ser) - 1);
            usb->close(h);
        }

        printf("Bus %03u Device %03u: %04x:%04x  driver=%-7s  if=%d/%d  ep=0x%02x/0x%02x",
               usb->get_bus_number(list[i]), usb->get_device_address(list[i]),
               desc.idVendor, desc.idProduct, iuh_ser_drv_name(drv),
               ctrl_if, data_if, ep_in, ep_out);
        if (prod[0]) printf("  %s", prod);
        if (ser[0])  printf("  [SN:%s]", ser);
        printf("\n");
        found++;
    }

    if (found == 0) {
        printf("No USB-Serial devices detected.\n");
        printf("Supported: CDC-ACM, FTDI, CP210x, CH340/CH341, PL2303.\n");
    }

    usb->free_device_list(list, 1);
    return 0;
}

typedef struct {
    iuh_serial_t *ser;
    int           out_fd;       /* stdout, pty master, or active tcp client (-1 if none) */
    bool         *hex_mode;
    FILE         *log_fp;
    pthread_mutex_t fd_lock;
} rx_ctx_t;

static void *rx_thread_fn(void *arg) {
    rx_ctx_t *rcx = (rx_ctx_t *)arg;
    uint8_t buf[1024];

    while (!g_stop) {
        int n = iuh_ser_read(rcx->ser, buf, sizeof(buf), 100);
        if (n < 0) {
            if (!g_stop) {
                fprintf(stderr, "\r\niusb-serial: USB read error: %s\r\n",
                        rcx->ser->usb->strerror(n));
                g_stop = 1;
            }
            break;
        }
        if (n == 0) continue;

        if (rcx->log_fp) {
            fwrite(buf, 1, (size_t)n, rcx->log_fp);
            fflush(rcx->log_fp);
        }

        pthread_mutex_lock(&rcx->fd_lock);
        int fd = rcx->out_fd;
        if (fd >= 0) {
            if (rcx->hex_mode && *rcx->hex_mode) {
                iuh_hexdump(stdout, buf, (size_t)n);
                fflush(stdout);
            } else {
                ssize_t w = write(fd, buf, (size_t)n);
                (void)w;
            }
        }
        pthread_mutex_unlock(&rcx->fd_lock);
    }
    return NULL;
}

static int run_terminal(iuh_serial_t *ser, bool *hex_mode, bool local_echo, FILE *log_fp) {
    struct termios orig_tio;
    bool is_tty = isatty(STDIN_FILENO);
    if (is_tty && tcgetattr(STDIN_FILENO, &orig_tio) == 0) {
        struct termios raw = orig_tio;
        cfmakeraw(&raw);
        tcsetattr(STDIN_FILENO, TCSANOW, &raw);
    }

    rx_ctx_t rcx = {
        .ser = ser,
        .out_fd = STDOUT_FILENO,
        .hex_mode = hex_mode,
        .log_fp = log_fp,
    };
    pthread_mutex_init(&rcx.fd_lock, NULL);

    pthread_t rx_tid;
    pthread_create(&rx_tid, NULL, rx_thread_fn, &rcx);

    bool esc = false;
    while (!g_stop) {
        struct pollfd pfd = { .fd = STDIN_FILENO, .events = POLLIN };
        int prc = poll(&pfd, 1, 100);
        if (prc <= 0) continue;

        uint8_t ch;
        ssize_t r = read(STDIN_FILENO, &ch, 1);
        if (r <= 0) break;

        if (esc) {
            esc = false;
            if (ch == 'q' || ch == 'Q') {
                g_stop = 1;
                break;
            } else if (ch == 'h' || ch == 'H') {
                *hex_mode = !(*hex_mode);
                fprintf(stderr, "\r\n[iUSBHost: hex=%s]\r\n", *hex_mode ? "on" : "off");
            } else if (ch == 'b' || ch == 'B') {
                iuh_ser_send_break(ser, 250);
                fprintf(stderr, "\r\n[iUSBHost: BREAK sent]\r\n");
            } else if (ch == 'd' || ch == 'D') {
                iuh_ser_set_dtr_rts(ser, !ser->dtr, ser->rts);
                fprintf(stderr, "\r\n[iUSBHost: DTR=%d RTS=%d]\r\n", ser->dtr, ser->rts);
            } else if (ch == 'r' || ch == 'R') {
                iuh_ser_set_dtr_rts(ser, ser->dtr, !ser->rts);
                fprintf(stderr, "\r\n[iUSBHost: DTR=%d RTS=%d]\r\n", ser->dtr, ser->rts);
            } else if (ch == 0x1d) {
                iuh_ser_write(ser, &ch, 1, 1000);
            }
            continue;
        }
        if (ch == 0x1d) { /* Ctrl-] */
            esc = true;
            continue;
        }
        if (local_echo) {
            ssize_t w = write(STDOUT_FILENO, &ch, 1);
            (void)w;
        }
        if (iuh_ser_write(ser, &ch, 1, 1000) < 0) {
            g_stop = 1;
            break;
        }
    }

    g_stop = 1;
    pthread_join(rx_tid, NULL);
    pthread_mutex_destroy(&rcx.fd_lock);

    if (is_tty) {
        tcsetattr(STDIN_FILENO, TCSANOW, &orig_tio);
        fprintf(stderr, "\nDisconnected.\n");
    }
    return 0;
}

static int run_pty_bridge(iuh_serial_t *ser, const char *symlink_path, FILE *log_fp) {
    int master_fd = posix_openpt(O_RDWR | O_NOCTTY);
    if (master_fd < 0 || grantpt(master_fd) != 0 || unlockpt(master_fd) != 0) {
        perror("iusb-serial: failed to allocate PTY");
        if (master_fd >= 0) close(master_fd);
        return 1;
    }

    const char *slave_name = ptsname(master_fd);
    if (!slave_name) {
        fprintf(stderr, "iusb-serial: ptsname failed\n");
        close(master_fd);
        return 1;
    }

    int slave_fd = open(slave_name, O_RDWR | O_NOCTTY);
    if (slave_fd >= 0) {
        struct termios tio;
        if (tcgetattr(slave_fd, &tio) == 0) {
            cfmakeraw(&tio);
            tcsetattr(slave_fd, TCSANOW, &tio);
        }
        close(slave_fd);
    }

    if (symlink_path && symlink_path[0]) {
        unlink(symlink_path);
        if (symlink(slave_name, symlink_path) != 0) {
            fprintf(stderr, "iusb-serial: symlink(%s -> %s) failed: %s\n",
                    symlink_path, slave_name, strerror(errno));
        } else {
            printf("PTY symlink: %s -> %s\n", symlink_path, slave_name);
        }
    }
    printf("PTY ready: %s (Ctrl-C to stop)\n", slave_name);
    fflush(stdout);

    rx_ctx_t rcx = { .ser = ser, .out_fd = master_fd, .hex_mode = NULL, .log_fp = log_fp };
    pthread_mutex_init(&rcx.fd_lock, NULL);

    pthread_t rx_tid;
    pthread_create(&rx_tid, NULL, rx_thread_fn, &rcx);

    uint8_t buf[1024];
    while (!g_stop) {
        struct pollfd pfd = { .fd = master_fd, .events = POLLIN };
        int prc = poll(&pfd, 1, 100);
        if (prc <= 0) continue;
        ssize_t r = read(master_fd, buf, sizeof(buf));
        if (r <= 0) {
            if (r < 0 && errno == EINTR) continue;
            usleep(20000);
            continue;
        }
        if (iuh_ser_write(ser, buf, (size_t)r, 1000) < 0) {
            g_stop = 1;
            break;
        }
    }

    g_stop = 1;
    pthread_join(rx_tid, NULL);
    pthread_mutex_destroy(&rcx.fd_lock);
    close(master_fd);
    if (symlink_path && symlink_path[0]) unlink(symlink_path);
    return 0;
}

static int run_tcp_bridge(iuh_serial_t *ser, const char *bind_spec, FILE *log_fp) {
    char host[64] = "0.0.0.0";
    int port = 0;
    const char *colon = strrchr(bind_spec, ':');
    if (colon) {
        size_t hlen = (size_t)(colon - bind_spec);
        if (hlen > 0 && hlen < sizeof(host)) {
            memcpy(host, bind_spec, hlen);
            host[hlen] = '\0';
        }
        port = atoi(colon + 1);
    } else {
        port = atoi(bind_spec);
    }
    if (port <= 0 || port > 65535) {
        fprintf(stderr, "iusb-serial: invalid TCP port '%s'\n", bind_spec);
        return 2;
    }

    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) {
        perror("socket");
        return 1;
    }
    int yes = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
        fprintf(stderr, "iusb-serial: invalid bind address '%s'\n", host);
        close(srv);
        return 2;
    }
    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(srv, 1) != 0) {
        perror("bind/listen");
        close(srv);
        return 1;
    }

    printf("TCP serial server listening on %s:%d (Ctrl-C to stop)\n", host, port);
    fflush(stdout);

    rx_ctx_t rcx = { .ser = ser, .out_fd = -1, .hex_mode = NULL, .log_fp = log_fp };
    pthread_mutex_init(&rcx.fd_lock, NULL);

    pthread_t rx_tid;
    pthread_create(&rx_tid, NULL, rx_thread_fn, &rcx);

    while (!g_stop) {
        struct pollfd pfd = { .fd = srv, .events = POLLIN };
        if (poll(&pfd, 1, 200) <= 0) continue;

        struct sockaddr_in cli_addr;
        socklen_t cli_len = sizeof(cli_addr);
        int cli = accept(srv, (struct sockaddr *)&cli_addr, &cli_len);
        if (cli < 0) continue;

        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &cli_addr.sin_addr, ip, sizeof(ip));
        printf("Client connected: %s:%u\n", ip, ntohs(cli_addr.sin_port));
        fflush(stdout);

        pthread_mutex_lock(&rcx.fd_lock);
        rcx.out_fd = cli;
        pthread_mutex_unlock(&rcx.fd_lock);

        uint8_t buf[1024];
        while (!g_stop) {
            struct pollfd cpfd = { .fd = cli, .events = POLLIN };
            int prc = poll(&cpfd, 1, 100);
            if (prc <= 0) continue;
            ssize_t r = read(cli, buf, sizeof(buf));
            if (r <= 0) break;
            if (iuh_ser_write(ser, buf, (size_t)r, 1000) < 0) {
                g_stop = 1;
                break;
            }
        }

        pthread_mutex_lock(&rcx.fd_lock);
        rcx.out_fd = -1;
        pthread_mutex_unlock(&rcx.fd_lock);
        close(cli);
        printf("Client disconnected: %s\n", ip);
        fflush(stdout);
    }

    g_stop = 1;
    pthread_join(rx_tid, NULL);
    pthread_mutex_destroy(&rcx.fd_lock);
    close(srv);
    return 0;
}

int main(int argc, char **argv) {
    bool list_mode = false;
    bool pty_mode = false;
    bool tcp_mode = false;
    bool hex_mode = false;
    bool local_echo = false;
    bool dtr = true, rts = true;
    const char *pty_link = NULL;
    const char *tcp_bind = NULL;
    const char *log_path = NULL;
    const char *target_str = NULL;
    iuh_ser_drv_t forced_drv = IUH_SER_DRV_NONE;
    iuh_line_cfg_t line_cfg = { .baud = 115200, .data_bits = 8, .parity = IUH_PARITY_NONE, .stop_bits = 1 };

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "list") == 0) {
            list_mode = true;
        } else if ((strcmp(argv[i], "-b") == 0 || strcmp(argv[i], "--baud") == 0) && i + 1 < argc) {
            line_cfg.baud = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if ((strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--format") == 0) && i + 1 < argc) {
            if (!iuh_ser_parse_format(argv[++i], &line_cfg)) {
                fprintf(stderr, "iusb-serial: invalid format '%s' (e.g. 8N1, 8E1, 7E1)\n", argv[i]);
                return 2;
            }
        } else if (strcmp(argv[i], "--driver") == 0 && i + 1 < argc) {
            forced_drv = iuh_ser_parse_drv(argv[++i]);
        } else if (strcmp(argv[i], "--dtr") == 0 && i + 1 < argc) {
            dtr = atoi(argv[++i]) != 0;
        } else if (strcmp(argv[i], "--rts") == 0 && i + 1 < argc) {
            rts = atoi(argv[++i]) != 0;
        } else if (strcmp(argv[i], "--hex") == 0) {
            hex_mode = true;
        } else if (strcmp(argv[i], "--echo") == 0) {
            local_echo = true;
        } else if (strcmp(argv[i], "--log") == 0 && i + 1 < argc) {
            log_path = argv[++i];
        } else if (strcmp(argv[i], "--pty") == 0) {
            pty_mode = true;
            if (i + 1 < argc && argv[i + 1][0] != '-' && strchr(argv[i + 1], ':') == NULL) {
                pty_link = argv[++i];
            }
        } else if (strcmp(argv[i], "--tcp") == 0 && i + 1 < argc) {
            tcp_mode = true;
            tcp_bind = argv[++i];
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(stdout);
            return 0;
        } else if (strcmp(argv[i], "-V") == 0 || strcmp(argv[i], "--version") == 0) {
            printf("iusb-serial %s\n", IUH_VERSION);
            return 0;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "iusb-serial: unknown option '%s'\n", argv[i]);
            return 2;
        } else {
            target_str = argv[i];
        }
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    iuh_libusb_t usb;
    char err_buf[256];
    if (!iuh_libusb_load(&usb, err_buf, sizeof(err_buf))) {
        fprintf(stderr, "iusb-serial: failed to load libusb-1.0.0.dylib (%s)\n", err_buf);
        return 1;
    }

    libusb_context *ctx = NULL;
    int rc = usb.init(&ctx);
    if (rc != 0) {
        fprintf(stderr, "iusb-serial: libusb_init failed: %s\n", usb.strerror(rc));
        iuh_libusb_unload(&usb);
        return 1;
    }

    if (list_mode) {
        int lrc = cmd_list(&usb, ctx);
        usb.exit(ctx);
        iuh_libusb_unload(&usb);
        return lrc;
    }

    iuh_usb_target_t target;
    bool has_target = false;
    if (target_str) {
        if (!iuh_usb_parse_target(target_str, &target)) {
            fprintf(stderr, "iusb-serial: invalid target '%s' (expected VID:PID or BUS/ADDR)\n", target_str);
            usb.exit(ctx);
            iuh_libusb_unload(&usb);
            return 2;
        }
        has_target = true;
    }

    libusb_device **list = NULL;
    ssize_t cnt = usb.get_device_list(ctx, &list);
    if (cnt < 0) {
        fprintf(stderr, "iusb-serial: get_device_list failed: %s\n", usb.strerror((int)cnt));
        usb.exit(ctx);
        iuh_libusb_unload(&usb);
        return 1;
    }

    iuh_serial_t ser;
    bool opened = false;
    for (ssize_t i = 0; i < cnt; i++) {
        struct libusb_device_descriptor desc;
        if (usb.get_device_descriptor(list[i], &desc) != 0) continue;
        if (has_target) {
            if (!iuh_usb_match_target(&usb, list[i], &desc, &target)) continue;
        } else {
            if (iuh_ser_detect(&usb, list[i], &desc, NULL, NULL, NULL, NULL, NULL) == IUH_SER_DRV_NONE)
                continue;
        }
        rc = iuh_ser_open(&ser, &usb, list[i], &desc, forced_drv);
        if (rc == 0) {
            opened = true;
        } else {
            fprintf(stderr, "iusb-serial: failed to open %04x:%04x: %s\n",
                    desc.idVendor, desc.idProduct, usb.strerror(rc));
        }
        break;
    }
    usb.free_device_list(list, 1);

    if (!opened) {
        if (!has_target) {
            fprintf(stderr, "iusb-serial: no USB-Serial device found (run 'iusb-serial list')\n");
        }
        usb.exit(ctx);
        iuh_libusb_unload(&usb);
        return 1;
    }

    if ((rc = iuh_ser_set_line(&ser, &line_cfg)) != 0) {
        fprintf(stderr, "iusb-serial: warning: set_line failed (%s)\n", usb.strerror(rc));
    }
    iuh_ser_set_dtr_rts(&ser, dtr, rts);

    FILE *log_fp = NULL;
    if (log_path) {
        log_fp = fopen(log_path, "ab");
        if (!log_fp) {
            fprintf(stderr, "iusb-serial: warning: cannot open log '%s': %s\n", log_path, strerror(errno));
        }
    }

    fprintf(stderr, "Opened %04x:%04x (%s) at %u %u%c%u (DTR=%d RTS=%d)\n",
            ser.vid, ser.pid, iuh_ser_drv_name(ser.driver),
            line_cfg.baud, line_cfg.data_bits,
            line_cfg.parity == IUH_PARITY_EVEN ? 'E' : (line_cfg.parity == IUH_PARITY_ODD ? 'O' : 'N'),
            line_cfg.stop_bits, dtr, rts);

    int ret = 0;
    if (pty_mode) {
        ret = run_pty_bridge(&ser, pty_link, log_fp);
    } else if (tcp_mode) {
        ret = run_tcp_bridge(&ser, tcp_bind, log_fp);
    } else {
        ret = run_terminal(&ser, &hex_mode, local_echo, log_fp);
    }

    if (log_fp) fclose(log_fp);
    iuh_ser_close(&ser);
    usb.exit(ctx);
    iuh_libusb_unload(&usb);
    return ret;
}
