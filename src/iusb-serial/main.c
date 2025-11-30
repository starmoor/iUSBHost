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
#include <time.h>
#include <unistd.h>

#include "ctl.h"
#include "iuh/serial.h"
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
        "  iusb-serial list [--json]                  List detected USB-Serial ports\n"
        "  iusb-serial probe [options] [target]       Auto-detect baud rate on a serial port\n"
        "  iusb-serial [options] [VID:PID|BUS/ADDR]   Connect (auto-picks first if omitted)\n"
        "\n"
        "Options:\n"
        "  -b, --baud <rate>     Baud rate (default: 115200)\n"
        "  -f, --format <fmt>    Line format: 8N1, 8E1, 8O1, 7E1, 8N2 (default: 8N1)\n"
        "  --driver <name>       Force driver: auto|cdc|ftdi|cp210x|ch34x|pl2303\n"
        "  --map <VID:PID=drv>   Register custom VID:PID -> driver (repeatable)\n"
        "  --iface <N>           Select USB interface or port index (for multi-port chips)\n"
        "  --serial <SN>         Select device by USB serial number\n"
        "  --port <bus-p1.p2>    Select device by physical USB port topology path\n"
        "  --dtr <0|1|keep>      Initial DTR state (default: 1; 'keep' leaves untouched)\n"
        "  --rts <0|1|keep>      Initial RTS state (default: 1; 'keep' leaves untouched)\n"
        "  --reset <preset>      Pulse board reset on connect: dtr|rts|esp32|esp32-boot|arduino\n"
        "  --pulse-ms <ms>       Reset pulse duration in ms (default: 100)\n"
        "  --auto-host           Auto-swap USB-C to Host (Sink) if currently Device\n"
        "  --reconnect           Keep PTY/TCP/terminal alive and auto-reconnect on USB reset\n"
        "  --ctl <sock>          Unix socket for live JSON control (set_line/dtr/rts/rs485/break/reset/status)\n"
        "  --pty [symlink]       Bridge USB serial to a virtual PTY (/dev/ttysXXX, syncs termios)\n"
        "  --tcp [host:]port     Bridge USB serial to a multi-client TCP server (up to 16 peers)\n"
        "  --unix <sock>         Bridge USB serial to a multi-client Unix data socket (combinable)\n"
        "  --rs485               Enable software RS-485 half-duplex RTS direction control\n"
        "  --rs485-invert        Invert RS-485 RTS polarity (RTS=0 on TX, RTS=1 on RX)\n"
        "  --rs485-delay <b:a>   RS-485 pre/post TX RTS delays in microseconds (default: 0:1000)\n"
        "  --hex                 Display received data as hex dump (terminal mode)\n"
        "  --echo                Enable local echo (terminal mode)\n"
        "  --log <file>          Append raw RX bytes to file\n"
        "  --json                JSON output (for list / probe)\n"
        "  --no-poke             Passive listen during probe (do not send CR/LF)\n"
        "  --window <ms>         Listen window per baud rate during probe (default: 350)\n"
        "\n"
        "Interactive keys: Ctrl-] then q (quit), b (break), h (hex), d (DTR), r (RTS), e (ESP32 reset)\n",
        IUH_VERSION);
}

static void maybe_auto_host(bool quiet) {
    iuh_hpm_t *hpm = NULL;
    if (iuh_hpm_open(&hpm, 0) != IUH_OK) return;

    iuh_status_t st;
    if (iuh_hpm_get_status(hpm, &st) == IUH_OK &&
        st.plug_present && st.data_role == IUH_DATA_ROLE_DEVICE) {
        uint8_t d1 = 0;
        /* Keep Power Role unchanged (Sink) - never implicitly source power */
        iuh_err_t err = iuh_set_roles(hpm, IUH_DATA_ROLE_HOST, -1, false, &d1);
        if (!quiet) {
            fprintf(stderr, "iusb-serial: auto-host swap -> %s\n",
                    err == IUH_OK ? "OK (waiting for USB enum)" : iuh_strerror(err));
        }
        if (err == IUH_OK) {
            usleep(1200000);
        }
    }
    iuh_hpm_close(hpm);
}

static int cmd_list(const iuh_libusb_t *usb, libusb_context *ctx, bool json_mode) {
    libusb_device **list = NULL;
    ssize_t cnt = usb->get_device_list(ctx, &list);
    if (cnt < 0) {
        fprintf(stderr, "iusb-serial: get_device_list failed: %s\n", usb->strerror((int)cnt));
        return 1;
    }

    int found = 0;
    if (json_mode) printf("[\n");

    for (ssize_t i = 0; i < cnt; i++) {
        struct libusb_device_descriptor desc;
        if (usb->get_device_descriptor(list[i], &desc) != 0) continue;

        iuh_ser_port_info_t ports[8];
        size_t nports = iuh_ser_detect_ports(usb, list[i], &desc, ports, 8);
        if (nports == 0) continue;

        unsigned char prod[128] = {0}, ser[128] = {0};
        libusb_device_handle *h = NULL;
        if (usb->open(list[i], &h) == 0 && h) {
            if (desc.iProduct)
                usb->get_string_descriptor_ascii(h, desc.iProduct, prod, sizeof(prod) - 1);
            if (desc.iSerialNumber)
                usb->get_string_descriptor_ascii(h, desc.iSerialNumber, ser, sizeof(ser) - 1);
            usb->close(h);
        }

        for (size_t p = 0; p < nports; p++) {
            const iuh_ser_port_info_t *pi = &ports[p];
            if (json_mode) {
                char prod_esc[256], ser_esc[256], path_esc[64];
                iuh_json_escape((const char *)prod, prod_esc, sizeof(prod_esc));
                iuh_json_escape((const char *)ser, ser_esc, sizeof(ser_esc));
                iuh_json_escape(pi->port_path, path_esc, sizeof(path_esc));
                printf("%s  {\"bus\":%u,\"addr\":%u,\"port_path\":\"%s\",\"vid\":\"%04x\",\"pid\":\"%04x\","
                       "\"driver\":\"%s\",\"port\":%u,\"ctrl_iface\":%d,\"data_iface\":%d,"
                       "\"ep_in\":\"0x%02x\",\"ep_out\":\"0x%02x\",\"product\":\"%s\",\"serial\":\"%s\"}",
                       found > 0 ? ",\n" : "",
                       pi->bus, pi->addr, path_esc, pi->vid, pi->pid,
                       iuh_ser_drv_name(pi->driver), pi->port_index,
                       pi->ctrl_iface, pi->data_iface, pi->ep_in, pi->ep_out,
                       prod_esc, ser_esc);
            } else {
                printf("Bus %03u Device %03u: %04x:%04x  driver=%-7s  port=%u  if=%d/%d  ep=0x%02x/0x%02x",
                       pi->bus, pi->addr, pi->vid, pi->pid,
                       iuh_ser_drv_name(pi->driver), pi->port_index,
                       pi->ctrl_iface, pi->data_iface, pi->ep_in, pi->ep_out);
                if (pi->port_path[0]) printf("  path=%s", pi->port_path);
                if (prod[0]) printf("  %s", prod);
                if (ser[0])  printf("  [SN:%s]", ser);
                printf("\n");
            }
            found++;
        }
    }

    if (json_mode) {
        printf("%s]\n", found > 0 ? "\n" : "");
    } else if (found == 0) {
        printf("No USB-Serial devices detected.\n");
        printf("Supported: CDC-ACM, FTDI, CP210x, CH340/CH341, PL2303.\n");
    }

    usb->free_device_list(list, 1);
    return 0;
}

static bool session_try_open(iuh_session_t *sess, bool is_reconnect) {
    libusb_device **list = NULL;
    ssize_t cnt = sess->usb->get_device_list(sess->usb_ctx, &list);
    if (cnt < 0) return false;

    uint64_t prev_rx = sess->ser.rx_bytes;
    uint64_t prev_tx = sess->ser.tx_bytes;
    iuh_ser_rx_err_t prev_err = sess->ser.rx_err;
    bool opened = false;

    bool strict_sn = (sess->req_serial[0] != '\0');
    /* Pass 0: exact serial match (strict if --serial given, or preferred on reconnect). Pass 1: fallback. */
    int start_pass = (strict_sn || (is_reconnect && sess->match_serial[0])) ? 0 : 1;
    int end_pass   = strict_sn ? 0 : 1;
    for (int pass = start_pass; pass <= end_pass && !opened; pass++) {
        for (ssize_t i = 0; i < cnt; i++) {
            struct libusb_device_descriptor desc;
            if (sess->usb->get_device_descriptor(list[i], &desc) != 0) continue;

            if (sess->req_port_path[0]) {
                char ppath[32] = {0};
                if (!iuh_usb_format_port_path(sess->usb, list[i], ppath, sizeof(ppath)) ||
                    strcmp(ppath, sess->req_port_path) != 0) {
                    continue;
                }
            }

            if (is_reconnect && sess->match_vid != 0) {
                if (desc.idVendor != sess->match_vid || desc.idProduct != sess->match_pid) continue;
            } else if (sess->has_target) {
                if (!iuh_usb_match_target(sess->usb, list[i], &desc, &sess->target)) continue;
            } else {
                if (iuh_ser_detect(sess->usb, list[i], &desc, NULL, NULL, NULL, NULL, NULL) == IUH_SER_DRV_NONE)
                    continue;
            }

            iuh_serial_t tmp;
            int rc = iuh_ser_open_iface(&tmp, sess->usb, list[i], &desc,
                                        sess->forced_drv, sess->target_iface);
            if (rc != 0) continue;

            const char *want_sn = strict_sn ? sess->req_serial : sess->match_serial;
            if (pass == 0 && want_sn[0] && strcmp(tmp.serial, want_sn) != 0) {
                iuh_ser_close(&tmp);
                continue;
            }

            tmp.rx_bytes = prev_rx;
            tmp.tx_bytes = prev_tx;
            tmp.rx_err = prev_err;
            sess->ser = tmp;
            sess->match_vid = tmp.vid;
            sess->match_pid = tmp.pid;
            if (!sess->match_serial[0] && tmp.serial[0]) {
                snprintf(sess->match_serial, sizeof(sess->match_serial), "%s", tmp.serial);
            }
            iuh_ser_set_line(&sess->ser, &sess->desired_cfg);
            if (sess->desired_dtr >= 0 || sess->desired_rts >= 0) {
                bool eff_dtr = (sess->desired_dtr >= 0) ? (sess->desired_dtr != 0) : sess->ser.dtr;
                bool eff_rts = (sess->desired_rts >= 0) ? (sess->desired_rts != 0) : sess->ser.rts;
                iuh_ser_set_dtr_rts(&sess->ser, eff_dtr, eff_rts);
            }
            if (sess->desired_rs485.enabled) {
                iuh_ser_set_rs485(&sess->ser, &sess->desired_rs485);
            }
            sess->connected = true;
            opened = true;
            break;
        }
    }

    sess->usb->free_device_list(list, 1);
    return opened;
}

static int score_baud_sample(const uint8_t *buf, size_t n) {
    if (n == 0) return 0;
    int printable = 0, newlines = 0, bad = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = buf[i];
        if ((c >= 0x20 && c <= 0x7e) || c == '\t') {
            printable++;
        } else if (c == '\r' || c == '\n') {
            newlines++;
        } else if (c == 0x1b) {
            /* ANSI escape is common in embedded consoles */
            printable++;
        } else {
            bad++;
        }
    }
    int good = printable + newlines;
    int ratio = (good * 100) / (int)n;
    int score = ratio + (newlines > 0 ? 15 : 0) + (good >= 8 ? 10 : 0) - (bad * 4);
    return score > 0 ? score : 1;
}

static int cmd_probe(iuh_session_t *sess, bool json_mode, bool poke, unsigned window_ms) {
    static const uint32_t rates[] = {
        115200, 9600, 921600, 1500000, 57600, 38400, 19200, 230400, 460800
    };
    const size_t nrates = sizeof(rates) / sizeof(rates[0]);

    if (!session_try_open(sess, false)) {
        fprintf(stderr, "iusb-serial: no USB-Serial device found to probe\n");
        return 1;
    }

    uint32_t best_baud = 0;
    int best_score = 0;
    size_t best_bytes = 0;

    if (json_mode) {
        printf("{\"vid\":\"%04x\",\"pid\":\"%04x\",\"driver\":\"%s\",\"candidates\":[",
               sess->ser.vid, sess->ser.pid, iuh_ser_drv_name(sess->ser.driver));
    } else {
        fprintf(stderr, "Probing %04x:%04x (%s) across %zu baud rates (window=%ums)...\n",
                sess->ser.vid, sess->ser.pid, iuh_ser_drv_name(sess->ser.driver),
                nrates, window_ms);
    }

    for (size_t i = 0; i < nrates && !g_stop; i++) {
        iuh_line_cfg_t cfg = sess->desired_cfg;
        cfg.baud = rates[i];
        iuh_ser_set_line(&sess->ser, &cfg);
        iuh_ser_purge(&sess->ser, true, true);

        if (poke) {
            const uint8_t crlf[2] = { '\r', '\n' };
            iuh_ser_write(&sess->ser, crlf, 2, 200);
        }

        uint8_t sample[512];
        size_t got = 0;
        unsigned elapsed = 0;
        while (elapsed < window_ms && got < sizeof(sample) && !g_stop) {
            int n = iuh_ser_read(&sess->ser, sample + got, sizeof(sample) - got, 50);
            if (n > 0) got += (size_t)n;
            elapsed += 50;
        }

        int score = score_baud_sample(sample, got);
        if (score > best_score) {
            best_score = score;
            best_baud = rates[i];
            best_bytes = got;
        }

        if (json_mode) {
            printf("%s{\"baud\":%u,\"bytes\":%zu,\"score\":%d}",
                   i > 0 ? "," : "", rates[i], got, score);
        } else {
            printf("  %7u bps : %3zu byte(s)  score=%3d", rates[i], got, score);
            if (got > 0) {
                printf("  preview=\"");
                for (size_t j = 0; j < got && j < 32; j++) {
                    uint8_t c = sample[j];
                    putchar((c >= 0x20 && c <= 0x7e) ? (int)c : '.');
                }
                printf("\"");
            }
            printf("\n");
        }
    }

    if (json_mode) {
        printf("],\"best_baud\":%u,\"best_score\":%d,\"best_bytes\":%zu}\n",
               best_baud, best_score, best_bytes);
    } else if (best_baud > 0) {
        printf("Best guess: %u bps (score=%d, %zu bytes)\n", best_baud, best_score, best_bytes);
    } else {
        printf("No RX data received at any baud rate (try --reset esp32 or trigger board output).\n");
    }

    iuh_ser_close(&sess->ser);
    return best_baud > 0 ? 0 : 1;
}

static int session_write(iuh_session_t *sess, const uint8_t *buf, size_t len) {
    pthread_mutex_lock(&sess->ser_lock);
    if (!sess->connected) {
        pthread_mutex_unlock(&sess->ser_lock);
        return sess->reconnect ? 0 : IUH_LIBUSB_ERROR_NO_DEVICE;
    }
    int rc = iuh_ser_write(&sess->ser, buf, len, 1000);
    if (rc < 0 && sess->reconnect) {
        iuh_ser_close(&sess->ser);
        sess->connected = false;
        fprintf(stderr, "\r\n[iUSBHost: USB disconnected, waiting to reconnect...]\r\n");
        rc = 0;
    }
    pthread_mutex_unlock(&sess->ser_lock);
    return rc;
}

static void *rx_thread_fn(void *arg) {
    iuh_session_t *sess = (iuh_session_t *)arg;
    uint8_t buf[1024];
    time_t last_host_try = 0;

    while (!g_stop) {
        pthread_mutex_lock(&sess->ser_lock);
        if (!sess->connected) {
            if (sess->auto_host && sess->reconnect) {
                time_t now = time(NULL);
                if (now - last_host_try >= 3) {
                    last_host_try = now;
                    pthread_mutex_unlock(&sess->ser_lock);
                    maybe_auto_host(true);
                    pthread_mutex_lock(&sess->ser_lock);
                }
            }
            bool ok = sess->reconnect ? session_try_open(sess, true) : false;
            pthread_mutex_unlock(&sess->ser_lock);
            if (ok) {
                char fmt[4];
                iuh_ser_format_str(&sess->desired_cfg, fmt);
                fprintf(stderr, "\r\n[iUSBHost: reconnected %04x:%04x (%s) at %u %s]\r\n",
                        sess->ser.vid, sess->ser.pid, iuh_ser_drv_name(sess->ser.driver),
                        sess->desired_cfg.baud, fmt);
            } else if (!sess->reconnect) {
                g_stop = 1;
                break;
            } else {
                usleep(300000);
            }
            continue;
        }

        int n = iuh_ser_read(&sess->ser, buf, sizeof(buf), 50);
        if (n < 0) {
            if (sess->reconnect && !g_stop) {
                iuh_ser_close(&sess->ser);
                sess->connected = false;
                pthread_mutex_unlock(&sess->ser_lock);
                fprintf(stderr, "\r\n[iUSBHost: USB disconnected (%s), waiting to reconnect...]\r\n",
                        sess->usb->strerror(n));
                usleep(300000);
                continue;
            }
            pthread_mutex_unlock(&sess->ser_lock);
            if (!g_stop) {
                fprintf(stderr, "\r\niusb-serial: USB read error: %s\r\n", sess->usb->strerror(n));
                g_stop = 1;
            }
            break;
        }
        pthread_mutex_unlock(&sess->ser_lock);

        if (n == 0) continue;

        if (sess->log_fp) {
            fwrite(buf, 1, (size_t)n, sess->log_fp);
            fflush(sess->log_fp);
        }

        if (sess->hub) {
            iuh_hub_broadcast(sess->hub, buf, (size_t)n);
        } else {
            pthread_mutex_lock(&sess->fd_lock);
            int fd = sess->out_fd;
            if (fd >= 0) {
                if (sess->hex_mode && *sess->hex_mode) {
                    iuh_hexdump(stdout, buf, (size_t)n);
                    fflush(stdout);
                } else {
                    ssize_t w = write(fd, buf, (size_t)n);
                    (void)w;
                }
            }
            pthread_mutex_unlock(&sess->fd_lock);
        }
    }
    return NULL;
}

static void sync_pty_termios(iuh_session_t *sess, int slave_fd, iuh_line_cfg_t *last_cfg) {
    struct termios tio;
    if (slave_fd < 0 || tcgetattr(slave_fd, &tio) != 0) return;

    speed_t spd = cfgetospeed(&tio);
    if (spd < 300 || spd > 4000000) return;

    iuh_line_cfg_t cur;
    cur.baud = (uint32_t)spd;
    switch (tio.c_cflag & CSIZE) {
    case CS5: cur.data_bits = 5; break;
    case CS6: cur.data_bits = 6; break;
    case CS7: cur.data_bits = 7; break;
    default:  cur.data_bits = 8; break;
    }
    if (tio.c_cflag & PARENB) {
        cur.parity = (tio.c_cflag & PARODD) ? IUH_PARITY_ODD : IUH_PARITY_EVEN;
    } else {
        cur.parity = IUH_PARITY_NONE;
    }
    cur.stop_bits = (tio.c_cflag & CSTOPB) ? 2 : 1;

    if (cur.baud != last_cfg->baud || cur.data_bits != last_cfg->data_bits ||
        cur.parity != last_cfg->parity || cur.stop_bits != last_cfg->stop_bits) {
        *last_cfg = cur;
        pthread_mutex_lock(&sess->ser_lock);
        sess->desired_cfg = cur;
        if (sess->connected) {
            iuh_ser_set_line(&sess->ser, &cur);
        }
        pthread_mutex_unlock(&sess->ser_lock);
        char fmt[4];
        iuh_ser_format_str(&cur, fmt);
        fprintf(stderr, "[iUSBHost: PTY synced -> %u %s]\n", cur.baud, fmt);
    }
}

static int run_terminal(iuh_session_t *sess, bool *hex_mode, bool local_echo) {
    struct termios orig_tio;
    bool is_tty = isatty(STDIN_FILENO);
    if (is_tty && tcgetattr(STDIN_FILENO, &orig_tio) == 0) {
        struct termios raw = orig_tio;
        cfmakeraw(&raw);
        tcsetattr(STDIN_FILENO, TCSANOW, &raw);
    }

    sess->out_fd = STDOUT_FILENO;
    sess->hex_mode = hex_mode;

    pthread_t rx_tid;
    pthread_create(&rx_tid, NULL, rx_thread_fn, sess);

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
                pthread_mutex_lock(&sess->ser_lock);
                if (sess->connected) iuh_ser_send_break(&sess->ser, 250);
                pthread_mutex_unlock(&sess->ser_lock);
                fprintf(stderr, "\r\n[iUSBHost: BREAK sent]\r\n");
            } else if (ch == 'd' || ch == 'D') {
                pthread_mutex_lock(&sess->ser_lock);
                int cur_d = (sess->desired_dtr >= 0) ? sess->desired_dtr : (sess->ser.dtr ? 1 : 0);
                int cur_r = (sess->desired_rts >= 0) ? sess->desired_rts : (sess->ser.rts ? 1 : 0);
                sess->desired_dtr = cur_d ? 0 : 1;
                sess->desired_rts = cur_r;
                if (sess->connected) iuh_ser_set_dtr_rts(&sess->ser, sess->desired_dtr != 0, sess->desired_rts != 0);
                pthread_mutex_unlock(&sess->ser_lock);
                fprintf(stderr, "\r\n[iUSBHost: DTR=%d RTS=%d]\r\n", sess->desired_dtr, sess->desired_rts);
            } else if (ch == 'r' || ch == 'R') {
                pthread_mutex_lock(&sess->ser_lock);
                int cur_d = (sess->desired_dtr >= 0) ? sess->desired_dtr : (sess->ser.dtr ? 1 : 0);
                int cur_r = (sess->desired_rts >= 0) ? sess->desired_rts : (sess->ser.rts ? 1 : 0);
                sess->desired_dtr = cur_d;
                sess->desired_rts = cur_r ? 0 : 1;
                if (sess->connected) iuh_ser_set_dtr_rts(&sess->ser, sess->desired_dtr != 0, sess->desired_rts != 0);
                pthread_mutex_unlock(&sess->ser_lock);
                fprintf(stderr, "\r\n[iUSBHost: DTR=%d RTS=%d]\r\n", sess->desired_dtr, sess->desired_rts);
            } else if (ch == 'e' || ch == 'E') {
                pthread_mutex_lock(&sess->ser_lock);
                if (sess->connected) iuh_ser_pulse_reset_ms(&sess->ser, IUH_RESET_ESP32, sess->reset_pulse_ms);
                pthread_mutex_unlock(&sess->ser_lock);
                fprintf(stderr, "\r\n[iUSBHost: ESP32 reset pulsed (%ums)]\r\n",
                        sess->reset_pulse_ms ? sess->reset_pulse_ms : 100);
            } else if (ch == 0x1d) {
                session_write(sess, &ch, 1);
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
        if (session_write(sess, &ch, 1) < 0) {
            g_stop = 1;
            break;
        }
    }

    g_stop = 1;
    pthread_join(rx_tid, NULL);

    if (is_tty) {
        tcsetattr(STDIN_FILENO, TCSANOW, &orig_tio);
        fprintf(stderr, "\nDisconnected.\n");
    }
    return 0;
}

static int run_multi_bridge(iuh_session_t *sess, bool pty_mode, const char *pty_link,
                            const char *tcp_bind, const char *unix_path) {
    iuh_hub_t hub;
    iuh_hub_init(&hub);

    int master_fd = -1, slave_fd = -1;
    int tcp_srv = -1, unix_srv = -1;

    if (pty_mode) {
        master_fd = posix_openpt(O_RDWR | O_NOCTTY);
        if (master_fd < 0 || grantpt(master_fd) != 0 || unlockpt(master_fd) != 0) {
            perror("iusb-serial: failed to allocate PTY");
            if (master_fd >= 0) close(master_fd);
            iuh_hub_destroy(&hub);
            return 1;
        }
        const char *slave_name = ptsname(master_fd);
        if (!slave_name) {
            fprintf(stderr, "iusb-serial: ptsname failed\n");
            close(master_fd);
            iuh_hub_destroy(&hub);
            return 1;
        }
        slave_fd = open(slave_name, O_RDWR | O_NOCTTY);
        if (slave_fd >= 0) {
            struct termios tio;
            if (tcgetattr(slave_fd, &tio) == 0) {
                cfmakeraw(&tio);
                cfsetspeed(&tio, (speed_t)sess->desired_cfg.baud);
                tcsetattr(slave_fd, TCSANOW, &tio);
            }
        }
        if (pty_link && pty_link[0]) {
            unlink(pty_link);
            if (symlink(slave_name, pty_link) != 0) {
                fprintf(stderr, "iusb-serial: symlink(%s -> %s) failed: %s\n",
                        pty_link, slave_name, strerror(errno));
            } else {
                printf("PTY symlink: %s -> %s\n", pty_link, slave_name);
            }
        }
        printf("PTY ready: %s\n", slave_name);
        iuh_hub_add(&hub, master_fd, false, false, "pty");
    }

    if (tcp_bind) {
        char bound[96] = {0};
        tcp_srv = iuh_listen_tcp(tcp_bind, bound, sizeof(bound));
        if (tcp_srv < 0) {
            fprintf(stderr, "iusb-serial: failed to listen on TCP '%s': %s\n",
                    tcp_bind, strerror(errno));
            if (slave_fd >= 0) close(slave_fd);
            if (master_fd >= 0) close(master_fd);
            if (pty_link && pty_link[0]) unlink(pty_link);
            iuh_hub_destroy(&hub);
            return 1;
        }
        printf("TCP serial hub listening on %s (multi-client, max %d)\n",
               bound, IUH_HUB_MAX_CLIENTS);
    }

    if (unix_path) {
        unix_srv = iuh_listen_unix(unix_path);
        if (unix_srv < 0) {
            fprintf(stderr, "iusb-serial: failed to listen on Unix '%s': %s\n",
                    unix_path, strerror(errno));
            if (tcp_srv >= 0) close(tcp_srv);
            if (slave_fd >= 0) close(slave_fd);
            if (master_fd >= 0) close(master_fd);
            if (pty_link && pty_link[0]) unlink(pty_link);
            iuh_hub_destroy(&hub);
            return 1;
        }
        printf("Unix data socket listening on %s (multi-client, max %d)\n",
               unix_path, IUH_HUB_MAX_CLIENTS);
    }
    fflush(stdout);

    sess->hub = &hub;
    sess->out_fd = -1;
    sess->hex_mode = NULL;

    pthread_t rx_tid;
    pthread_create(&rx_tid, NULL, rx_thread_fn, sess);

    iuh_line_cfg_t last_pty_cfg = sess->desired_cfg;
    uint8_t buf[1024];
    int tick = 0;

    while (!g_stop) {
        struct pollfd pfds[3 + IUH_HUB_MAX_CLIENTS];
        int pfd_types[3 + IUH_HUB_MAX_CLIENTS]; /* 0=pty, 1=tcp_srv, 2=unix_srv, 3=peer */
        nfds_t nfds = 0;

        if (master_fd >= 0) {
            pfds[nfds] = (struct pollfd){ .fd = master_fd, .events = POLLIN };
            pfd_types[nfds++] = 0;
        }
        if (tcp_srv >= 0) {
            pfds[nfds] = (struct pollfd){ .fd = tcp_srv, .events = POLLIN };
            pfd_types[nfds++] = 1;
        }
        if (unix_srv >= 0) {
            pfds[nfds] = (struct pollfd){ .fd = unix_srv, .events = POLLIN };
            pfd_types[nfds++] = 2;
        }

        int peers[IUH_HUB_MAX_CLIENTS];
        size_t npeers = iuh_hub_snapshot_peers(&hub, peers, IUH_HUB_MAX_CLIENTS);
        for (size_t i = 0; i < npeers; i++) {
            pfds[nfds] = (struct pollfd){ .fd = peers[i], .events = POLLIN };
            pfd_types[nfds++] = 3;
        }

        int prc = poll(pfds, nfds, 100);
        if (pty_mode && ++tick >= 2) {
            tick = 0;
            sync_pty_termios(sess, slave_fd, &last_pty_cfg);
        }
        if (prc <= 0) continue;

        for (nfds_t i = 0; i < nfds && !g_stop; i++) {
            if (!(pfds[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;

            if (pfd_types[i] == 0) {
                ssize_t r = read(master_fd, buf, sizeof(buf));
                if (r > 0 && session_write(sess, buf, (size_t)r) < 0) {
                    g_stop = 1;
                }
            } else if (pfd_types[i] == 1) {
                struct sockaddr_in ca;
                socklen_t cl = sizeof(ca);
                int cli = accept(tcp_srv, (struct sockaddr *)&ca, &cl);
                if (cli >= 0) {
                    char ip[INET_ADDRSTRLEN], lbl[64];
                    inet_ntop(AF_INET, &ca.sin_addr, ip, sizeof(ip));
                    snprintf(lbl, sizeof(lbl), "tcp:%s:%u", ip, ntohs(ca.sin_port));
                    if (iuh_hub_add(&hub, cli, true, true, lbl) == 0) {
                        printf("Client connected: %s (total=%zu)\n", lbl, iuh_hub_count(&hub));
                        fflush(stdout);
                    } else {
                        close(cli);
                    }
                }
            } else if (pfd_types[i] == 2) {
                int cli = accept(unix_srv, NULL, NULL);
                if (cli >= 0) {
                    if (iuh_hub_add(&hub, cli, true, true, "unix") == 0) {
                        printf("Unix client connected (total=%zu)\n", iuh_hub_count(&hub));
                        fflush(stdout);
                    } else {
                        close(cli);
                    }
                }
            } else {
                ssize_t r = read(pfds[i].fd, buf, sizeof(buf));
                if (r > 0) {
                    if (session_write(sess, buf, (size_t)r) < 0) g_stop = 1;
                } else if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                    iuh_hub_remove(&hub, pfds[i].fd);
                    printf("Client disconnected (total=%zu)\n", iuh_hub_count(&hub));
                    fflush(stdout);
                }
            }
        }
    }

    g_stop = 1;
    pthread_join(rx_tid, NULL);
    sess->hub = NULL;
    iuh_hub_destroy(&hub);
    if (tcp_srv >= 0) close(tcp_srv);
    if (unix_srv >= 0) close(unix_srv);
    if (unix_path && unix_path[0]) unlink(unix_path);
    if (slave_fd >= 0) close(slave_fd);
    if (master_fd >= 0) close(master_fd);
    if (pty_link && pty_link[0]) unlink(pty_link);
    return 0;
}

int main(int argc, char **argv) {
    bool list_mode = false;
    bool probe_mode = false;
    bool json_mode = false;
    bool poke = true;
    unsigned probe_window_ms = 350;
    bool pty_mode = false;
    bool tcp_mode = false;
    bool unix_mode = false;
    bool hex_mode = false;
    bool local_echo = false;
    bool auto_host = false;
    bool reconnect = false;
    int dtr = 1, rts = 1; /* -1 = keep */
    int target_iface = -1;
    unsigned reset_pulse_ms = 100;
    iuh_rs485_cfg_t rs485_cfg = { .enabled = false, .rts_on_tx = true, .delay_before_us = 0, .delay_after_us = 1000 };
    iuh_reset_preset_t reset_preset = IUH_RESET_NONE;
    const char *req_serial = NULL;
    const char *req_port_path = NULL;
    const char *pty_link = NULL;
    const char *tcp_bind = NULL;
    const char *unix_path = NULL;
    const char *ctl_sock = NULL;
    const char *log_path = NULL;
    const char *target_str = NULL;
    iuh_ser_drv_t forced_drv = IUH_SER_DRV_NONE;
    iuh_line_cfg_t line_cfg = { .baud = 115200, .data_bits = 8, .parity = IUH_PARITY_NONE, .stop_bits = 1 };

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "list") == 0) {
            list_mode = true;
        } else if (strcmp(argv[i], "probe") == 0) {
            probe_mode = true;
        } else if ((strcmp(argv[i], "-b") == 0 || strcmp(argv[i], "--baud") == 0) && i + 1 < argc) {
            line_cfg.baud = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if ((strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--format") == 0) && i + 1 < argc) {
            if (!iuh_ser_parse_format(argv[++i], &line_cfg)) {
                fprintf(stderr, "iusb-serial: invalid format '%s' (e.g. 8N1, 8E1, 7E1)\n", argv[i]);
                return 2;
            }
        } else if (strcmp(argv[i], "--driver") == 0 && i + 1 < argc) {
            forced_drv = iuh_ser_parse_drv(argv[++i]);
        } else if (strcmp(argv[i], "--map") == 0 && i + 1 < argc) {
            uint16_t mv = 0, mp = 0;
            iuh_ser_drv_t md = IUH_SER_DRV_NONE;
            const char *rule = argv[++i];
            if (!iuh_ser_parse_vidpid_rule(rule, &mv, &mp, &md)) {
                fprintf(stderr, "iusb-serial: invalid --map '%s' (expected VID:PID=driver)\n", rule);
                return 2;
            }
            iuh_ser_register_vidpid(mv, mp, md);
        } else if (strcmp(argv[i], "--iface") == 0 && i + 1 < argc) {
            target_iface = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--serial") == 0 && i + 1 < argc) {
            req_serial = argv[++i];
        } else if ((strcmp(argv[i], "--port") == 0 || strcmp(argv[i], "--path") == 0) && i + 1 < argc) {
            req_port_path = argv[++i];
        } else if (strcmp(argv[i], "--dtr") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            if (strcmp(v, "keep") == 0) dtr = -1;
            else dtr = (atoi(v) != 0) ? 1 : 0;
        } else if (strcmp(argv[i], "--rts") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            if (strcmp(v, "keep") == 0) rts = -1;
            else rts = (atoi(v) != 0) ? 1 : 0;
        } else if (strcmp(argv[i], "--reset") == 0 && i + 1 < argc) {
            reset_preset = iuh_ser_parse_reset_preset(argv[++i]);
            if (reset_preset == IUH_RESET_NONE) {
                fprintf(stderr, "iusb-serial: unknown reset preset '%s'\n", argv[i]);
                return 2;
            }
        } else if (strcmp(argv[i], "--pulse-ms") == 0 && i + 1 < argc) {
            reset_pulse_ms = (unsigned)strtoul(argv[++i], NULL, 10);
            if (reset_pulse_ms == 0 || reset_pulse_ms > 5000) reset_pulse_ms = 100;
        } else if (strcmp(argv[i], "--auto-host") == 0) {
            auto_host = true;
        } else if (strcmp(argv[i], "--reconnect") == 0) {
            reconnect = true;
        } else if (strcmp(argv[i], "--ctl") == 0 && i + 1 < argc) {
            ctl_sock = argv[++i];
        } else if (strcmp(argv[i], "--hex") == 0) {
            hex_mode = true;
        } else if (strcmp(argv[i], "--echo") == 0) {
            local_echo = true;
        } else if (strcmp(argv[i], "--json") == 0) {
            json_mode = true;
        } else if (strcmp(argv[i], "--no-poke") == 0) {
            poke = false;
        } else if (strcmp(argv[i], "--window") == 0 && i + 1 < argc) {
            probe_window_ms = (unsigned)strtoul(argv[++i], NULL, 10);
            if (probe_window_ms < 100) probe_window_ms = 100;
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
        } else if (strcmp(argv[i], "--unix") == 0 && i + 1 < argc) {
            unix_mode = true;
            unix_path = argv[++i];
        } else if (strcmp(argv[i], "--rs485") == 0) {
            rs485_cfg.enabled = true;
        } else if (strcmp(argv[i], "--rs485-invert") == 0) {
            rs485_cfg.enabled = true;
            rs485_cfg.rts_on_tx = false;
        } else if (strcmp(argv[i], "--rs485-delay") == 0 && i + 1 < argc) {
            const char *spec = argv[++i];
            const char *colon = strchr(spec, ':');
            if (!colon) {
                fprintf(stderr, "iusb-serial: invalid --rs485-delay '%s' (expected before_us:after_us)\n", spec);
                return 2;
            }
            rs485_cfg.enabled = true;
            rs485_cfg.delay_before_us = (unsigned)strtoul(spec, NULL, 10);
            rs485_cfg.delay_after_us = (unsigned)strtoul(colon + 1, NULL, 10);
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

    if (auto_host) {
        maybe_auto_host(json_mode);
    }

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
        int lrc = cmd_list(&usb, ctx, json_mode);
        usb.exit(ctx);
        iuh_libusb_unload(&usb);
        return lrc;
    }

    iuh_session_t sess;
    memset(&sess, 0, sizeof(sess));
    sess.usb = &usb;
    sess.usb_ctx = ctx;
    sess.reconnect = reconnect;
    sess.auto_host = auto_host;
    sess.forced_drv = forced_drv;
    sess.target_iface = target_iface;
    sess.desired_cfg = line_cfg;
    sess.desired_dtr = dtr;
    sess.desired_rts = rts;
    sess.reset_pulse_ms = reset_pulse_ms;
    sess.desired_rs485 = rs485_cfg;
    if (req_serial) {
        snprintf(sess.req_serial, sizeof(sess.req_serial), "%s", req_serial);
    }
    if (req_port_path) {
        snprintf(sess.req_port_path, sizeof(sess.req_port_path), "%s", req_port_path);
    }
    sess.out_fd = -1;
    sess.stop_flag = &g_stop;
    pthread_mutex_init(&sess.ser_lock, NULL);
    pthread_mutex_init(&sess.fd_lock, NULL);

    if (target_str) {
        if (!iuh_usb_parse_target(target_str, &sess.target)) {
            fprintf(stderr, "iusb-serial: invalid target '%s' (expected VID:PID or BUS/ADDR)\n", target_str);
            usb.exit(ctx);
            iuh_libusb_unload(&usb);
            return 2;
        }
        sess.has_target = true;
    }

    if (probe_mode) {
        int prc = cmd_probe(&sess, json_mode, poke, probe_window_ms);
        pthread_mutex_destroy(&sess.ser_lock);
        pthread_mutex_destroy(&sess.fd_lock);
        usb.exit(ctx);
        iuh_libusb_unload(&usb);
        return prc;
    }

    if (!session_try_open(&sess, false)) {
        if (!reconnect) {
            fprintf(stderr, "iusb-serial: no USB-Serial device found (run 'iusb-serial list')\n");
            pthread_mutex_destroy(&sess.ser_lock);
            pthread_mutex_destroy(&sess.fd_lock);
            usb.exit(ctx);
            iuh_libusb_unload(&usb);
            return 1;
        }
        fprintf(stderr, "iusb-serial: no device yet; waiting for USB-Serial device (--reconnect)...\n");
    } else {
        if (reset_preset != IUH_RESET_NONE) {
            iuh_ser_pulse_reset_ms(&sess.ser, reset_preset, reset_pulse_ms);
        }
        char fmt[4];
        iuh_ser_format_str(&line_cfg, fmt);
        fprintf(stderr, "Opened %04x:%04x (%s, if=%d%s%s) at %u %s (DTR=%s RTS=%s)%s\n",
                sess.ser.vid, sess.ser.pid, iuh_ser_drv_name(sess.ser.driver),
                sess.ser.data_iface,
                sess.ser.port_path[0] ? ", path=" : "", sess.ser.port_path,
                line_cfg.baud, fmt,
                dtr < 0 ? "keep" : (dtr ? "1" : "0"),
                rts < 0 ? "keep" : (rts ? "1" : "0"),
                reconnect ? " [reconnect]" : "");
    }

    if (log_path) {
        sess.log_fp = fopen(log_path, "ab");
        if (!sess.log_fp) {
            fprintf(stderr, "iusb-serial: warning: cannot open log '%s': %s\n", log_path, strerror(errno));
        }
    }

    iuh_ctl_srv_t ctl_srv;
    memset(&ctl_srv, 0, sizeof(ctl_srv));
    if (ctl_sock) {
        if (iuh_ctl_start(&ctl_srv, &sess, ctl_sock) != 0) {
            fprintf(stderr, "iusb-serial: warning: failed to bind ctl socket '%s': %s\n",
                    ctl_sock, strerror(errno));
        } else {
            fprintf(stderr, "Control socket ready: %s\n", ctl_sock);
        }
    }

    int ret = 0;
    if (pty_mode || tcp_mode || unix_mode) {
        ret = run_multi_bridge(&sess, pty_mode, pty_link, tcp_bind, unix_path);
    } else {
        ret = run_terminal(&sess, &hex_mode, local_echo);
    }

    iuh_ctl_stop(&ctl_srv);
    if (sess.log_fp) fclose(sess.log_fp);
    if (sess.connected) iuh_ser_close(&sess.ser);
    pthread_mutex_destroy(&sess.ser_lock);
    pthread_mutex_destroy(&sess.fd_lock);
    usb.exit(ctx);
    iuh_libusb_unload(&usb);
    return ret;
}
