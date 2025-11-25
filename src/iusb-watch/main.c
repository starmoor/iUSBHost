#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

#include "iuh/libusb_dyn.h"
#include "iuh/usbrole.h"

#define MAX_DEVICES 128

typedef struct {
    uint8_t  bus;
    uint8_t  addr;
    uint16_t vid;
    uint16_t pid;
    char     label[192];
} dev_entry_t;

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static void fmt_time(char *buf, size_t cap) {
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    strftime(buf, cap, "%H:%M:%S", &tmv);
}

static void print_usage(FILE *fp) {
    fprintf(fp,
        "iusb-watch %s (iUSBHost) - Monitor USB hotplug events and USB-C PD role\n"
        "\n"
        "Usage:\n"
        "  iusb-watch [options]\n"
        "\n"
        "Options:\n"
        "  --interval <ms>     Poll interval in ms (default: 500, min: 100)\n"
        "  --auto-host         Auto-swap to Host (DFP) when a peer connects as Device\n"
        "  --source            With --auto-host, also request Power Source\n"
        "  --filter <VID:PID>  Only report/trigger hooks for matching VID:PID\n"
        "  --on-attach <cmd>   Run shell command on attach (sets IUH_VID/PID/BUS/ADDR/PRODUCT)\n"
        "  --on-detach <cmd>   Run shell command on detach\n"
        "  --duration <sec>    Exit automatically after N seconds (0 = forever)\n"
        "  --quiet-init        Do not print already-attached devices on startup\n",
        IUH_VERSION);
}

static size_t snapshot_devices(const iuh_libusb_t *usb, libusb_context *ctx,
                               dev_entry_t *out, size_t max_out,
                               bool has_filter, const iuh_usb_target_t *filter) {
    libusb_device **list = NULL;
    ssize_t cnt = usb->get_device_list(ctx, &list);
    if (cnt < 0) return 0;

    size_t n = 0;
    for (ssize_t i = 0; i < cnt && n < max_out; i++) {
        struct libusb_device_descriptor desc;
        if (usb->get_device_descriptor(list[i], &desc) != 0) continue;
        if (has_filter && !iuh_usb_match_target(usb, list[i], &desc, filter)) continue;

        dev_entry_t *e = &out[n++];
        memset(e, 0, sizeof(*e));
        e->bus  = usb->get_bus_number(list[i]);
        e->addr = usb->get_device_address(list[i]);
        e->vid  = desc.idVendor;
        e->pid  = desc.idProduct;

        unsigned char mfg[64] = {0}, prod[96] = {0};
        libusb_device_handle *h = NULL;
        if (usb->open(list[i], &h) == 0 && h) {
            if (desc.iManufacturer)
                usb->get_string_descriptor_ascii(h, desc.iManufacturer, mfg, sizeof(mfg) - 1);
            if (desc.iProduct)
                usb->get_string_descriptor_ascii(h, desc.iProduct, prod, sizeof(prod) - 1);
            usb->close(h);
        }

        const char *vhint = iuh_usb_vendor_hint(desc.idVendor);
        if (mfg[0] && prod[0]) {
            snprintf(e->label, sizeof(e->label), "%s %s", mfg, prod);
        } else if (prod[0]) {
            snprintf(e->label, sizeof(e->label), "%s", prod);
        } else if (mfg[0]) {
            snprintf(e->label, sizeof(e->label), "%s", mfg);
        } else if (vhint[0]) {
            snprintf(e->label, sizeof(e->label), "[%s]", vhint);
        }
    }
    usb->free_device_list(list, 1);
    return n;
}

static bool dev_in_list(const dev_entry_t *e, const dev_entry_t *arr, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (arr[i].bus == e->bus && arr[i].addr == e->addr &&
            arr[i].vid == e->vid && arr[i].pid == e->pid) {
            return true;
        }
    }
    return false;
}

static void run_hook(const char *cmd, const dev_entry_t *e) {
    if (!cmd || !cmd[0]) return;
    char vbuf[8], pbuf[8], bbuf[8], abuf[8];
    snprintf(vbuf, sizeof(vbuf), "%04x", e->vid);
    snprintf(pbuf, sizeof(pbuf), "%04x", e->pid);
    snprintf(bbuf, sizeof(bbuf), "%u", e->bus);
    snprintf(abuf, sizeof(abuf), "%u", e->addr);
    setenv("IUH_VID", vbuf, 1);
    setenv("IUH_PID", pbuf, 1);
    setenv("IUH_BUS", bbuf, 1);
    setenv("IUH_ADDR", abuf, 1);
    setenv("IUH_PRODUCT", e->label, 1);
    char sh_path[PATH_MAX];
    if (!iuh_resolve_jb_path("/bin/sh", X_OK, sh_path, sizeof(sh_path))) {
        snprintf(sh_path, sizeof(sh_path), "/bin/sh");
    }
    char *const argv_sh[] = { sh_path, "-c", (char *)cmd, NULL };
    pid_t pid = 0;
    if (posix_spawn(&pid, sh_path, NULL, NULL, argv_sh, environ) == 0) {
        int status = 0;
        waitpid(pid, &status, 0);
    }
}

int main(int argc, char **argv) {
    unsigned interval_ms = 500;
    unsigned duration_sec = 0;
    bool auto_host = false;
    bool want_source = false;
    bool quiet_init = false;
    bool has_filter = false;
    iuh_usb_target_t filter;
    const char *on_attach = NULL;
    const char *on_detach = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--interval") == 0 && i + 1 < argc) {
            interval_ms = (unsigned)strtoul(argv[++i], NULL, 10);
            if (interval_ms < 100) interval_ms = 100;
        } else if (strcmp(argv[i], "--duration") == 0 && i + 1 < argc) {
            duration_sec = (unsigned)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--auto-host") == 0) {
            auto_host = true;
        } else if (strcmp(argv[i], "--source") == 0) {
            want_source = true;
        } else if (strcmp(argv[i], "--quiet-init") == 0) {
            quiet_init = true;
        } else if (strcmp(argv[i], "--filter") == 0 && i + 1 < argc) {
            if (!iuh_usb_parse_target(argv[++i], &filter)) {
                fprintf(stderr, "iusb-watch: invalid filter '%s'\n", argv[i]);
                return 2;
            }
            has_filter = true;
        } else if (strcmp(argv[i], "--on-attach") == 0 && i + 1 < argc) {
            on_attach = argv[++i];
        } else if (strcmp(argv[i], "--on-detach") == 0 && i + 1 < argc) {
            on_detach = argv[++i];
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(stdout);
            return 0;
        } else if (strcmp(argv[i], "-V") == 0 || strcmp(argv[i], "--version") == 0) {
            printf("iusb-watch %s\n", IUH_VERSION);
            return 0;
        } else {
            fprintf(stderr, "iusb-watch: unknown option '%s'\n", argv[i]);
            return 2;
        }
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    iuh_libusb_t usb;
    char err_buf[256];
    if (!iuh_libusb_load(&usb, err_buf, sizeof(err_buf))) {
        fprintf(stderr, "iusb-watch: failed to load libusb-1.0.0.dylib (%s)\n", err_buf);
        return 1;
    }

    libusb_context *ctx = NULL;
    int rc = usb.init(&ctx);
    if (rc != 0) {
        fprintf(stderr, "iusb-watch: libusb_init failed: %s\n", usb.strerror(rc));
        iuh_libusb_unload(&usb);
        return 1;
    }

    iuh_hpm_t *hpm = NULL;
    bool has_hpm = (iuh_hpm_open(&hpm, 0) == IUH_OK);
    iuh_status_t prev_st;
    bool has_prev_st = false;
    time_t last_swap_try = 0;

    dev_entry_t prev_devs[MAX_DEVICES];
    dev_entry_t curr_devs[MAX_DEVICES];
    size_t prev_n = snapshot_devices(&usb, ctx, prev_devs, MAX_DEVICES, has_filter, &filter);

    char ts[16];
    fmt_time(ts, sizeof(ts));

    if (has_hpm && iuh_hpm_get_status(hpm, &prev_st) == IUH_OK) {
        has_prev_st = true;
        printf("[%s] [*] ROLE   Plug=%s(%s) Data=%s Power=%s (0x%08x)\n",
               ts,
               prev_st.plug_present ? "connected" : "none",
               prev_st.plug_orientation ? "CC2" : "CC1",
               prev_st.data_role == IUH_DATA_ROLE_HOST ? "Host" : "Device",
               prev_st.power_role == IUH_POWER_ROLE_SOURCE ? "Source" : "Sink",
               prev_st.raw_status);
    }

    if (!quiet_init) {
        for (size_t i = 0; i < prev_n; i++) {
            printf("[%s] [=] INIT   Bus %03u Device %03u: %04x:%04x%s%s\n",
                   ts, prev_devs[i].bus, prev_devs[i].addr,
                   prev_devs[i].vid, prev_devs[i].pid,
                   prev_devs[i].label[0] ? " " : "", prev_devs[i].label);
        }
    }
    fflush(stdout);

    time_t start_time = time(NULL);
    while (!g_stop) {
        if (duration_sec > 0 && (unsigned)(time(NULL) - start_time) >= duration_sec) {
            break;
        }
        usleep((useconds_t)interval_ms * 1000U);
        if (g_stop) break;

        fmt_time(ts, sizeof(ts));

        if (has_hpm) {
            iuh_status_t st;
            if (iuh_hpm_get_status(hpm, &st) == IUH_OK) {
                if (!has_prev_st ||
                    st.plug_present != prev_st.plug_present ||
                    st.data_role != prev_st.data_role ||
                    st.power_role != prev_st.power_role) {
                    printf("[%s] [*] ROLE   Plug=%s(%s) Data=%s Power=%s (0x%08x)\n",
                           ts,
                           st.plug_present ? "connected" : "none",
                           st.plug_orientation ? "CC2" : "CC1",
                           st.data_role == IUH_DATA_ROLE_HOST ? "Host" : "Device",
                           st.power_role == IUH_POWER_ROLE_SOURCE ? "Source" : "Sink",
                           st.raw_status);
                    fflush(stdout);
                    prev_st = st;
                    has_prev_st = true;
                }

                if (auto_host && st.plug_present && st.data_role == IUH_DATA_ROLE_DEVICE) {
                    time_t now = time(NULL);
                    if (now - last_swap_try >= 3) {
                        last_swap_try = now;
                        uint8_t d1 = 0;
                        iuh_err_t err = iuh_set_roles(hpm, IUH_DATA_ROLE_HOST,
                                                      want_source ? IUH_POWER_ROLE_SOURCE : -1,
                                                      false, &d1);
                        printf("[%s] [!] AUTO   swap -> Host%s: %s\n",
                               ts, want_source ? "+Source" : "",
                               err == IUH_OK ? "OK" : iuh_strerror(err));
                        fflush(stdout);
                    }
                }
            }
        }

        size_t curr_n = snapshot_devices(&usb, ctx, curr_devs, MAX_DEVICES, has_filter, &filter);

        for (size_t i = 0; i < curr_n; i++) {
            if (!dev_in_list(&curr_devs[i], prev_devs, prev_n)) {
                printf("[%s] [+] ATTACH Bus %03u Device %03u: %04x:%04x%s%s\n",
                       ts, curr_devs[i].bus, curr_devs[i].addr,
                       curr_devs[i].vid, curr_devs[i].pid,
                       curr_devs[i].label[0] ? " " : "", curr_devs[i].label);
                fflush(stdout);
                run_hook(on_attach, &curr_devs[i]);
            }
        }
        for (size_t i = 0; i < prev_n; i++) {
            if (!dev_in_list(&prev_devs[i], curr_devs, curr_n)) {
                printf("[%s] [-] DETACH Bus %03u Device %03u: %04x:%04x%s%s\n",
                       ts, prev_devs[i].bus, prev_devs[i].addr,
                       prev_devs[i].vid, prev_devs[i].pid,
                       prev_devs[i].label[0] ? " " : "", prev_devs[i].label);
                fflush(stdout);
                run_hook(on_detach, &prev_devs[i]);
            }
        }

        memcpy(prev_devs, curr_devs, curr_n * sizeof(dev_entry_t));
        prev_n = curr_n;
    }

    if (hpm) iuh_hpm_close(hpm);
    usb.exit(ctx);
    iuh_libusb_unload(&usb);
    return 0;
}
