#include "ctl.h"

#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

void iuh_json_escape(const char *src, char *dst, size_t dst_cap) {
    if (!dst || dst_cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t w = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p && w + 2 < dst_cap; p++) {
        if (*p == '"' || *p == '\\') {
            if (w + 3 >= dst_cap) break;
            dst[w++] = '\\';
            dst[w++] = (char)*p;
        } else if (*p == '\n') {
            if (w + 3 >= dst_cap) break;
            dst[w++] = '\\';
            dst[w++] = 'n';
        } else if (*p == '\r') {
            if (w + 3 >= dst_cap) break;
            dst[w++] = '\\';
            dst[w++] = 'r';
        } else if (*p == '\t') {
            if (w + 3 >= dst_cap) break;
            dst[w++] = '\\';
            dst[w++] = 't';
        } else if (*p < 0x20) {
            continue;
        } else {
            dst[w++] = (char)*p;
        }
    }
    dst[w] = '\0';
}

/* Minimal flat-JSON field extractors (zero external dependencies). */
static const char *find_json_value(const char *json, const char *key) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return NULL;
    p += strlen(pat);
    while (*p && (isspace((unsigned char)*p) || *p == ':')) p++;
    return *p ? p : NULL;
}

static bool json_get_str(const char *json, const char *key, char *out, size_t cap) {
    const char *p = find_json_value(json, key);
    if (!p || *p != '"') return false;
    p++;
    size_t w = 0;
    while (*p && *p != '"' && w + 1 < cap) {
        if (*p == '\\' && p[1]) p++;
        out[w++] = *p++;
    }
    out[w] = '\0';
    return true;
}

static bool json_get_int(const char *json, const char *key, long *out) {
    const char *p = find_json_value(json, key);
    if (!p) return false;
    if (*p == 't') { *out = 1; return true; }
    if (*p == 'f') { *out = 0; return true; }
    char *end = NULL;
    long v = strtol(p, &end, 10);
    if (end == p) return false;
    *out = v;
    return true;
}

void iuh_ctl_handle_line(iuh_session_t *sess, const char *line, char *resp, size_t resp_cap) {
    char cmd[32] = {0};
    if (!json_get_str(line, "cmd", cmd, sizeof(cmd))) {
        snprintf(resp, resp_cap, "{\"ok\":false,\"error\":\"missing cmd\"}\n");
        return;
    }

    pthread_mutex_lock(&sess->ser_lock);

    if (strcmp(cmd, "status") == 0) {
        char fmt[4];
        iuh_ser_format_str(&sess->desired_cfg, fmt);
        char prod_esc[256], ser_esc[256], path_esc[64];
        iuh_json_escape(sess->ser.product, prod_esc, sizeof(prod_esc));
        iuh_json_escape(sess->ser.serial, ser_esc, sizeof(ser_esc));
        iuh_json_escape(sess->ser.port_path, path_esc, sizeof(path_esc));

        char dtr_s[8], rts_s[8];
        if (sess->desired_dtr < 0) snprintf(dtr_s, sizeof(dtr_s), "null");
        else snprintf(dtr_s, sizeof(dtr_s), "%d", sess->desired_dtr ? 1 : 0);
        if (sess->desired_rts < 0) snprintf(rts_s, sizeof(rts_s), "null");
        else snprintf(rts_s, sizeof(rts_s), "%d", sess->desired_rts ? 1 : 0);

        char modem_s[96] = "null";
        if (sess->connected) {
            iuh_modem_status_t ms;
            if (iuh_ser_get_modem_status(&sess->ser, &ms) == 0) {
                snprintf(modem_s, sizeof(modem_s),
                         "{\"cts\":%d,\"dsr\":%d,\"dcd\":%d,\"ri\":%d}",
                         ms.cts ? 1 : 0, ms.dsr ? 1 : 0, ms.dcd ? 1 : 0, ms.ri ? 1 : 0);
            }
        }

        size_t nclients = sess->hub ? iuh_hub_count(sess->hub) : (sess->out_fd >= 0 ? 1 : 0);

        snprintf(resp, resp_cap,
                 "{\"ok\":true,\"connected\":%s,\"vid\":\"%04x\",\"pid\":\"%04x\","
                 "\"driver\":\"%s\",\"iface\":%d,\"port_path\":\"%s\",\"baud\":%u,\"format\":\"%s\","
                 "\"dtr\":%s,\"rts\":%s,\"rs485\":%s,\"clients\":%zu,\"modem\":%s,"
                 "\"rx_bytes\":%llu,\"tx_bytes\":%llu,"
                 "\"rx_err\":{\"overrun\":%llu,\"parity\":%llu,\"framing\":%llu,\"break\":%llu},"
                 "\"product\":\"%s\",\"serial\":\"%s\"}\n",
                 sess->connected ? "true" : "false",
                 sess->connected ? sess->ser.vid : sess->match_vid,
                 sess->connected ? sess->ser.pid : sess->match_pid,
                 iuh_ser_drv_name(sess->ser.driver),
                 sess->ser.data_iface,
                 path_esc,
                 sess->desired_cfg.baud,
                 fmt,
                 dtr_s, rts_s,
                 sess->desired_rs485.enabled ? "true" : "false",
                 nclients,
                 modem_s,
                 (unsigned long long)sess->ser.rx_bytes,
                 (unsigned long long)sess->ser.tx_bytes,
                 (unsigned long long)sess->ser.rx_err.overrun,
                 (unsigned long long)sess->ser.rx_err.parity,
                 (unsigned long long)sess->ser.rx_err.framing,
                 (unsigned long long)sess->ser.rx_err.brk,
                 prod_esc, ser_esc);
    } else if (strcmp(cmd, "set_line") == 0) {
        iuh_line_cfg_t cfg = sess->desired_cfg;
        long baud_v = 0;
        if (json_get_int(line, "baud", &baud_v) && baud_v > 0) {
            cfg.baud = (uint32_t)baud_v;
        }
        char fmt_in[16] = {0};
        if (json_get_str(line, "format", fmt_in, sizeof(fmt_in))) {
            if (!iuh_ser_parse_format(fmt_in, &cfg)) {
                pthread_mutex_unlock(&sess->ser_lock);
                snprintf(resp, resp_cap, "{\"ok\":false,\"error\":\"invalid format\"}\n");
                return;
            }
        }
        sess->desired_cfg = cfg;
        int rc = sess->connected ? iuh_ser_set_line(&sess->ser, &cfg) : 0;
        char fmt_out[4];
        iuh_ser_format_str(&cfg, fmt_out);
        if (rc == 0) {
            snprintf(resp, resp_cap, "{\"ok\":true,\"baud\":%u,\"format\":\"%s\",\"applied\":%s}\n",
                     cfg.baud, fmt_out, sess->connected ? "true" : "false");
        } else {
            snprintf(resp, resp_cap, "{\"ok\":false,\"error\":\"%s\"}\n",
                     sess->usb ? sess->usb->strerror(rc) : "io error");
        }
    } else if (strcmp(cmd, "set_dtr_rts") == 0) {
        long d = (sess->desired_dtr >= 0) ? (sess->desired_dtr ? 1 : 0) : (sess->ser.dtr ? 1 : 0);
        long r = (sess->desired_rts >= 0) ? (sess->desired_rts ? 1 : 0) : (sess->ser.rts ? 1 : 0);
        json_get_int(line, "dtr", &d);
        json_get_int(line, "rts", &r);
        sess->desired_dtr = (d != 0) ? 1 : 0;
        sess->desired_rts = (r != 0) ? 1 : 0;
        int rc = sess->connected ? iuh_ser_set_dtr_rts(&sess->ser, sess->desired_dtr != 0, sess->desired_rts != 0) : 0;
        if (rc == 0) {
            snprintf(resp, resp_cap, "{\"ok\":true,\"dtr\":%d,\"rts\":%d}\n",
                     sess->desired_dtr, sess->desired_rts);
        } else {
            snprintf(resp, resp_cap, "{\"ok\":false,\"error\":\"%s\"}\n",
                     sess->usb ? sess->usb->strerror(rc) : "io error");
        }
    } else if (strcmp(cmd, "break") == 0) {
        long ms = 250;
        json_get_int(line, "ms", &ms);
        if (ms <= 0 || ms > 5000) ms = 250;
        if (!sess->connected) {
            snprintf(resp, resp_cap, "{\"ok\":false,\"error\":\"disconnected\"}\n");
        } else {
            int rc = iuh_ser_send_break(&sess->ser, (unsigned)ms);
            if (rc == 0) snprintf(resp, resp_cap, "{\"ok\":true,\"ms\":%ld}\n", ms);
            else snprintf(resp, resp_cap, "{\"ok\":false,\"error\":\"%s\"}\n",
                          sess->usb ? sess->usb->strerror(rc) : "not supported");
        }
    } else if (strcmp(cmd, "reset") == 0) {
        char preset_str[32] = "esp32";
        json_get_str(line, "preset", preset_str, sizeof(preset_str));
        long ms = sess->reset_pulse_ms ? (long)sess->reset_pulse_ms : 100;
        json_get_int(line, "ms", &ms);
        if (ms <= 0 || ms > 5000) ms = 100;
        iuh_reset_preset_t preset = iuh_ser_parse_reset_preset(preset_str);
        if (preset == IUH_RESET_NONE) {
            snprintf(resp, resp_cap, "{\"ok\":false,\"error\":\"unknown preset\"}\n");
        } else if (!sess->connected) {
            snprintf(resp, resp_cap, "{\"ok\":false,\"error\":\"disconnected\"}\n");
        } else {
            int rc = iuh_ser_pulse_reset_ms(&sess->ser, preset, (unsigned)ms);
            if (rc == 0) snprintf(resp, resp_cap, "{\"ok\":true,\"preset\":\"%s\",\"ms\":%ld}\n", preset_str, ms);
            else snprintf(resp, resp_cap, "{\"ok\":false,\"error\":\"%s\"}\n",
                          sess->usb ? sess->usb->strerror(rc) : "io error");
        }
    } else if (strcmp(cmd, "set_rs485") == 0) {
        long en = sess->desired_rs485.enabled ? 1 : 0;
        long rts_tx = sess->desired_rs485.rts_on_tx ? 1 : 0;
        long before_us = (long)sess->desired_rs485.delay_before_us;
        long after_us = (long)sess->desired_rs485.delay_after_us;
        json_get_int(line, "enabled", &en);
        json_get_int(line, "rts_on_tx", &rts_tx);
        json_get_int(line, "before_us", &before_us);
        json_get_int(line, "after_us", &after_us);
        if (before_us < 0) before_us = 0;
        if (after_us < 0) after_us = 0;
        sess->desired_rs485.enabled = (en != 0);
        sess->desired_rs485.rts_on_tx = (rts_tx != 0);
        sess->desired_rs485.delay_before_us = (unsigned)before_us;
        sess->desired_rs485.delay_after_us = (unsigned)after_us;
        int rc = sess->connected ? iuh_ser_set_rs485(&sess->ser, &sess->desired_rs485) : 0;
        if (rc == 0) {
            snprintf(resp, resp_cap,
                     "{\"ok\":true,\"enabled\":%s,\"rts_on_tx\":%d,\"before_us\":%u,\"after_us\":%u}\n",
                     sess->desired_rs485.enabled ? "true" : "false",
                     sess->desired_rs485.rts_on_tx ? 1 : 0,
                     sess->desired_rs485.delay_before_us,
                     sess->desired_rs485.delay_after_us);
        } else {
            snprintf(resp, resp_cap, "{\"ok\":false,\"error\":\"%s\"}\n",
                     sess->usb ? sess->usb->strerror(rc) : "io error");
        }
    } else if (strcmp(cmd, "purge") == 0) {
        long rx = 1, tx = 1;
        json_get_int(line, "rx", &rx);
        json_get_int(line, "tx", &tx);
        if (!sess->connected) {
            snprintf(resp, resp_cap, "{\"ok\":false,\"error\":\"disconnected\"}\n");
        } else {
            int rc = iuh_ser_purge(&sess->ser, rx != 0, tx != 0);
            if (rc == 0) snprintf(resp, resp_cap, "{\"ok\":true}\n");
            else snprintf(resp, resp_cap, "{\"ok\":false,\"error\":\"%s\"}\n",
                          sess->usb ? sess->usb->strerror(rc) : "io error");
        }
    } else {
        snprintf(resp, resp_cap, "{\"ok\":false,\"error\":\"unknown cmd\"}\n");
    }

    pthread_mutex_unlock(&sess->ser_lock);
}

static void *ctl_thread_fn(void *arg) {
    iuh_ctl_srv_t *srv = (iuh_ctl_srv_t *)arg;

    while (!*(srv->sess->stop_flag)) {
        struct pollfd pfd = { .fd = srv->listen_fd, .events = POLLIN };
        if (poll(&pfd, 1, 200) <= 0) continue;

        int cli = accept(srv->listen_fd, NULL, NULL);
        if (cli < 0) continue;

        char inbuf[1024];
        size_t used = 0;
        while (!*(srv->sess->stop_flag)) {
            struct pollfd cpfd = { .fd = cli, .events = POLLIN };
            int prc = poll(&cpfd, 1, 500);
            if (prc <= 0) break;
            ssize_t r = read(cli, inbuf + used, sizeof(inbuf) - 1 - used);
            if (r <= 0) break;
            used += (size_t)r;
            inbuf[used] = '\0';

            char *nl;
            while ((nl = strchr(inbuf, '\n')) != NULL) {
                *nl = '\0';
                char resp[1024];
                iuh_ctl_handle_line(srv->sess, inbuf, resp, sizeof(resp));
                ssize_t w = write(cli, resp, strlen(resp));
                (void)w;
                size_t rem = used - (size_t)(nl - inbuf) - 1;
                memmove(inbuf, nl + 1, rem);
                used = rem;
                inbuf[used] = '\0';
            }
            if (used >= sizeof(inbuf) - 1) used = 0;
        }
        close(cli);
    }
    return NULL;
}

int iuh_ctl_start(iuh_ctl_srv_t *srv, iuh_session_t *sess, const char *sock_path) {
    memset(srv, 0, sizeof(*srv));
    srv->listen_fd = -1;
    srv->sess = sess;
    snprintf(srv->sock_path, sizeof(srv->sock_path), "%s", sock_path);

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(sock_path) >= sizeof(addr.sun_path)) {
        close(fd);
        errno = ENAMETOOLONG;
        return -1;
    }
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock_path);
    unlink(sock_path);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 4) != 0) {
        close(fd);
        return -1;
    }

    srv->listen_fd = fd;
    srv->running = true;
    pthread_create(&srv->tid, NULL, ctl_thread_fn, srv);
    return 0;
}

void iuh_ctl_stop(iuh_ctl_srv_t *srv) {
    if (!srv || !srv->running) return;
    pthread_join(srv->tid, NULL);
    if (srv->listen_fd >= 0) close(srv->listen_fd);
    if (srv->sock_path[0]) unlink(srv->sock_path);
    srv->running = false;
    srv->listen_fd = -1;
}
