#ifndef IUH_JBPATH_H
#define IUH_JBPATH_H

#include <dirent.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/*
 * Resolve a jailbreak-relative path (e.g. "/usr/bin/ldid" or
 * "/usr/lib/libusb-1.0.0.dylib") across rootful, rootless (/var/jb),
 * and roothide (/var/containers/Bundle/Application/.jbroot-*).
 */
static inline bool iuh_resolve_jb_path(const char *rel_path, int access_mode,
                                       char *out_buf, size_t out_cap) {
    if (!rel_path || rel_path[0] != '/' || !out_buf || out_cap == 0) {
        return false;
    }

    /* 1. Direct (rootful or roothide-redirected process) */
    if (access(rel_path, access_mode) == 0) {
        snprintf(out_buf, out_cap, "%s", rel_path);
        return true;
    }

    /* 2. Derive jbroot prefix from our own executable path (works even without opendir) */
    char exe_buf[PATH_MAX];
    uint32_t exe_sz = (uint32_t)sizeof(exe_buf);
    if (_NSGetExecutablePath(exe_buf, &exe_sz) == 0) {
        const char *marker = strstr(exe_buf, "/usr/");
        if (marker && marker > exe_buf) {
            size_t prefix_len = (size_t)(marker - exe_buf);
            if (prefix_len + strlen(rel_path) + 1 < out_cap) {
                memcpy(out_buf, exe_buf, prefix_len);
                snprintf(out_buf + prefix_len, out_cap - prefix_len, "%s", rel_path);
                if (access(out_buf, access_mode) == 0) {
                    return true;
                }
            }
        }
    }

    /* 3. Rootless (/var/jb) */
    snprintf(out_buf, out_cap, "/var/jb%s", rel_path);
    if (access(out_buf, access_mode) == 0) {
        return true;
    }

    /* 4. Roothide (/var/containers/Bundle/Application/.jbroot-*) */
    const char *apps_dir = "/var/containers/Bundle/Application";
    DIR *d = opendir(apps_dir);
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (strncmp(ent->d_name, ".jbroot-", 8) == 0) {
                snprintf(out_buf, out_cap, "%s/%s%s", apps_dir, ent->d_name, rel_path);
                if (access(out_buf, access_mode) == 0) {
                    closedir(d);
                    return true;
                }
            }
        }
        closedir(d);
    }

    out_buf[0] = '\0';
    return false;
}

#endif /* IUH_JBPATH_H */
