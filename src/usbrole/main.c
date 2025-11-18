#include "iuh/usbrole.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void print_usage(FILE *fp) {
    fprintf(fp,
        "usbrole %s (iUSBHost) - USB-C PD host & charging controller for jailbroken iOS\n"
        "\n"
        "Usage:\n"
        "  usbrole [status] [--json]               Show current data & charging role\n"
        "  usbrole host   [--sink|--source] [-f]   Switch to USB Host (DFP), optional power role\n"
        "  usbrole device [--sink|--source] [-f]   Switch to USB Device (UFP), optional power role\n"
        "  usbrole sink   [-f]                     Charge iPhone from peer (Power Sink)\n"
        "  usbrole source [-f]                     Supply power to peer (Power Source)\n"
        "  usbrole charge <in|out> [-f]            Alias for sink (in) / source (out)\n"
        "  usbrole set <host|device> <sink|source> Set both data & power roles in one command\n"
        "  usbrole menu | -i                       Interactive role & charging selector\n"
        "  usbrole --version | --help              Show version or help\n",
        IUH_VERSION);
}

static void print_status(const iuh_status_t *st, bool json) {
    const char *data_str  = (st->data_role == IUH_DATA_ROLE_HOST) ? "host" : "device";
    const char *power_str = (st->power_role == IUH_POWER_ROLE_SOURCE) ? "source" : "sink";

    if (json) {
        printf("{\"mode\":\"%s\",\"plug_present\":%s,\"orientation\":\"CC%u\","
               "\"data_role\":\"%s\",\"power_role\":\"%s\",\"raw_status\":\"0x%08x\"}\n",
               st->mode,
               st->plug_present ? "true" : "false",
               (unsigned)(st->plug_orientation + 1),
               data_str,
               power_str,
               st->raw_status);
        return;
    }

    printf("Mode:        %.4s\n", st->mode);
    printf("Plug:        %s (CC%u)\n",
           st->plug_present ? "connected" : "disconnected",
           (unsigned)(st->plug_orientation + 1));
    printf("Data Role:   %s\n",
           (st->data_role == IUH_DATA_ROLE_HOST) ? "Host (DFP)" : "Device (UFP)");
    printf("Power Role:  %s\n",
           (st->power_role == IUH_POWER_ROLE_SOURCE) ? "Source (Charging peer)" : "Sink (Charging iPhone)");
    printf("Raw Status:  0x%08x\n", st->raw_status);
}

static int apply_roles(iuh_hpm_t *hpm, int want_data, int want_power, bool force, bool json) {
    uint8_t data1 = 0;
    iuh_err_t err = iuh_set_roles(hpm, want_data, want_power, force, &data1);
    if (err != IUH_OK) {
        fprintf(stderr, "usbrole: role change failed (DATA1=0x%02x): %s\n",
                data1, iuh_strerror(err));
        return 1;
    }

    iuh_status_t st;
    if (iuh_hpm_get_status(hpm, &st) == IUH_OK) {
        print_status(&st, json);
    }
    return 0;
}

static int run_menu(iuh_hpm_t *hpm) {
    while (true) {
        iuh_status_t st;
        if (iuh_hpm_get_status(hpm, &st) != IUH_OK) {
            fprintf(stderr, "usbrole: failed to read status\n");
            return 1;
        }
        printf("\nCurrent: Data=%s, Power=%s (Plug=%s)\n",
               st.data_role == IUH_DATA_ROLE_HOST ? "Host (DFP)" : "Device (UFP)",
               st.power_role == IUH_POWER_ROLE_SOURCE ? "Source (Charging peer)" : "Sink (Charging iPhone)",
               st.plug_present ? "connected" : "disconnected");
        printf("  [1] Host   + Charge iPhone (Sink)\n");
        printf("  [2] Host   + Power peer    (Source)\n");
        printf("  [3] Device + Charge iPhone (Sink)\n");
        printf("  [4] Device + Power peer    (Source)\n");
        printf("  [r] Refresh status\n");
        printf("  [q] Quit\n");
        printf("Select> ");
        fflush(stdout);

        char line[32];
        if (!fgets(line, sizeof(line), stdin)) {
            return 0;
        }
        switch (line[0]) {
        case '1':
            apply_roles(hpm, IUH_DATA_ROLE_HOST, IUH_POWER_ROLE_SINK, false, false);
            break;
        case '2':
            apply_roles(hpm, IUH_DATA_ROLE_HOST, IUH_POWER_ROLE_SOURCE, false, false);
            break;
        case '3':
            apply_roles(hpm, IUH_DATA_ROLE_DEVICE, IUH_POWER_ROLE_SINK, false, false);
            break;
        case '4':
            apply_roles(hpm, IUH_DATA_ROLE_DEVICE, IUH_POWER_ROLE_SOURCE, false, false);
            break;
        case 'r':
        case 'R':
            break;
        case 'q':
        case 'Q':
            return 0;
        default:
            printf("Invalid choice.\n");
            break;
        }
    }
}

static int parse_data_arg(const char *s) {
    if (strcmp(s, "host") == 0 || strcmp(s, "dfp") == 0) return IUH_DATA_ROLE_HOST;
    if (strcmp(s, "device") == 0 || strcmp(s, "ufp") == 0) return IUH_DATA_ROLE_DEVICE;
    return -1;
}

static int parse_power_arg(const char *s) {
    if (strcmp(s, "sink") == 0 || strcmp(s, "in") == 0) return IUH_POWER_ROLE_SINK;
    if (strcmp(s, "source") == 0 || strcmp(s, "out") == 0) return IUH_POWER_ROLE_SOURCE;
    return -1;
}

int main(int argc, char **argv) {
    const char *pos[4] = {0};
    int npos = 0;
    bool json = false;
    bool force = false;
    bool interactive = false;
    int opt_power = -1;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(stdout);
            return 0;
        } else if (strcmp(argv[i], "-V") == 0 || strcmp(argv[i], "--version") == 0) {
            printf("usbrole %s\n", IUH_VERSION);
            return 0;
        } else if (strcmp(argv[i], "--json") == 0) {
            json = true;
        } else if (strcmp(argv[i], "--force") == 0 || strcmp(argv[i], "-f") == 0) {
            force = true;
        } else if (strcmp(argv[i], "-i") == 0 || strcmp(argv[i], "--interactive") == 0) {
            interactive = true;
        } else if (strcmp(argv[i], "--sink") == 0 || strcmp(argv[i], "--charge-in") == 0) {
            opt_power = IUH_POWER_ROLE_SINK;
        } else if (strcmp(argv[i], "--source") == 0 || strcmp(argv[i], "--charge-out") == 0) {
            opt_power = IUH_POWER_ROLE_SOURCE;
        } else if (argv[i][0] != '-') {
            if (npos < 4) pos[npos++] = argv[i];
        } else {
            fprintf(stderr, "usbrole: unknown option '%s'\n", argv[i]);
            print_usage(stderr);
            return 2;
        }
    }

    const char *cmd = (npos > 0) ? pos[0] : (interactive ? "menu" : "status");

    iuh_hpm_t *hpm = NULL;
    iuh_err_t err = iuh_hpm_open(&hpm, 0);
    if (err != IUH_OK) {
        fprintf(stderr, "usbrole: %s\n", iuh_strerror(err));
        return 1;
    }

    int rc = 0;
    if (strcmp(cmd, "status") == 0) {
        iuh_status_t st;
        err = iuh_hpm_get_status(hpm, &st);
        if (err != IUH_OK) {
            fprintf(stderr, "usbrole: failed to read status: %s\n", iuh_strerror(err));
            rc = 1;
        } else {
            print_status(&st, json);
        }
    } else if (strcmp(cmd, "menu") == 0) {
        rc = run_menu(hpm);
    } else if (strcmp(cmd, "host") == 0) {
        rc = apply_roles(hpm, IUH_DATA_ROLE_HOST, opt_power, force, json);
    } else if (strcmp(cmd, "device") == 0) {
        rc = apply_roles(hpm, IUH_DATA_ROLE_DEVICE, opt_power, force, json);
    } else if (strcmp(cmd, "source") == 0) {
        rc = apply_roles(hpm, -1, IUH_POWER_ROLE_SOURCE, force, json);
    } else if (strcmp(cmd, "sink") == 0) {
        rc = apply_roles(hpm, -1, IUH_POWER_ROLE_SINK, force, json);
    } else if (strcmp(cmd, "charge") == 0) {
        int p = (npos >= 2) ? parse_power_arg(pos[1]) : -1;
        if (p == -1) {
            fprintf(stderr, "usbrole: usage: usbrole charge <in|out>\n");
            rc = 2;
        } else {
            rc = apply_roles(hpm, -1, p, force, json);
        }
    } else if (strcmp(cmd, "set") == 0) {
        int d = (npos >= 2) ? parse_data_arg(pos[1]) : -1;
        int p = (npos >= 3) ? parse_power_arg(pos[2]) : -1;
        if (d == -1 || p == -1) {
            fprintf(stderr, "usbrole: usage: usbrole set <host|device> <sink|source>\n");
            rc = 2;
        } else {
            rc = apply_roles(hpm, d, p, force, json);
        }
    } else {
        fprintf(stderr, "usbrole: unknown command '%s'\n", cmd);
        print_usage(stderr);
        rc = 2;
    }

    iuh_hpm_close(hpm);
    return rc;
}
