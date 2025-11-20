#import <Foundation/Foundation.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "iuh/jbpath.h"
#include "iuh/usbrole.h"

extern char **environ;

static void print_usage(FILE *fp) {
    fprintf(fp,
        "iusb-grant %s (iUSBHost) - Grant USB Host IOKit entitlements to iOS binaries\n"
        "\n"
        "Usage:\n"
        "  iusb-grant [options] <binary> [binary ...]\n"
        "\n"
        "Options:\n"
        "  --libusb       Grant libusb clients (default):\n"
        "                   AppleUSBHostDeviceUserClient, AppleUSBHostInterfaceUserClient\n"
        "  --framework    Also grant IOUSBHost.framework clients:\n"
        "                   AppleUSBHostFrameworkDeviceClient, AppleUSBHostFrameworkInterfaceClient\n"
        "  --hpm          Also grant AppleHPMUserClient + com.apple.USBCEntitlement\n"
        "  --all          Grant all of the above\n"
        "  --no-platform  Do not add platform-application / no-sandbox\n"
        "  --show         Show current entitlements of <binary> and exit\n"
        "  --dry-run      Print merged entitlements XML without modifying <binary>\n"
        "  --help, -h     Show this help\n",
        IUH_VERSION);
}

static NSString *find_ldid_path(void) {
    const char *env_ldid = getenv("LDID");
    if (env_ldid && access(env_ldid, X_OK) == 0) {
        return [NSString stringWithUTF8String:env_ldid];
    }
    char resolved[PATH_MAX];
    if (iuh_resolve_jb_path("/usr/bin/ldid", X_OK, resolved, sizeof(resolved))) {
        return [NSString stringWithUTF8String:resolved];
    }
    const char *extra[] = { "/usr/local/bin/ldid", "/opt/homebrew/bin/ldid", NULL };
    for (int i = 0; extra[i]; i++) {
        if (access(extra[i], X_OK) == 0) {
            return [NSString stringWithUTF8String:extra[i]];
        }
    }
    return nil;
}

static int run_cmd_capture(const char *const argv[], NSData **out_stdout, NSData **out_stderr) {
    int out_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};
    if (pipe(out_pipe) != 0 || pipe(err_pipe) != 0) {
        if (out_pipe[0] >= 0) { close(out_pipe[0]); close(out_pipe[1]); }
        if (err_pipe[0] >= 0) { close(err_pipe[0]); close(err_pipe[1]); }
        return -1;
    }

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, out_pipe[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, err_pipe[1], STDERR_FILENO);
    posix_spawn_file_actions_addclose(&actions, out_pipe[0]);
    posix_spawn_file_actions_addclose(&actions, out_pipe[1]);
    posix_spawn_file_actions_addclose(&actions, err_pipe[0]);
    posix_spawn_file_actions_addclose(&actions, err_pipe[1]);

    pid_t pid = 0;
    int sp = posix_spawn(&pid, argv[0], &actions, NULL, (char *const *)argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(out_pipe[1]);
    close(err_pipe[1]);

    if (sp != 0) {
        close(out_pipe[0]);
        close(err_pipe[0]);
        return -1;
    }

    NSMutableData *outData = [NSMutableData data];
    NSMutableData *errData = [NSMutableData data];
    char buf[4096];
    ssize_t n;
    while ((n = read(out_pipe[0], buf, sizeof(buf))) > 0) {
        [outData appendBytes:buf length:(NSUInteger)n];
    }
    while ((n = read(err_pipe[0], buf, sizeof(buf))) > 0) {
        [errData appendBytes:buf length:(NSUInteger)n];
    }
    close(out_pipe[0]);
    close(err_pipe[0]);

    int status = 0;
    waitpid(pid, &status, 0);
    if (out_stdout) *out_stdout = outData;
    if (out_stderr) *out_stderr = errData;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static int copy_to_fresh_inode(const char *src_path, char *dst_path_out, size_t dst_cap, mode_t *out_mode) {
    struct stat st;
    if (stat(src_path, &st) != 0) {
        fprintf(stderr, "iusb-grant: stat(%s): %s\n", src_path, strerror(errno));
        return -1;
    }
    if (!S_ISREG(st.st_mode)) {
        fprintf(stderr, "iusb-grant: %s is not a regular file\n", src_path);
        return -1;
    }
    *out_mode = st.st_mode & 07777;

    char *src_copy = strdup(src_path);
    char *dir = dirname(src_copy);
    snprintf(dst_path_out, dst_cap, "%s/.iusb-grant.%d.XXXXXX", dir, (int)getpid());
    free(src_copy);

    int dst_fd = mkstemp(dst_path_out);
    if (dst_fd < 0) {
        fprintf(stderr, "iusb-grant: mkstemp(%s): %s\n", dst_path_out, strerror(errno));
        return -1;
    }

    int src_fd = open(src_path, O_RDONLY);
    if (src_fd < 0) {
        fprintf(stderr, "iusb-grant: open(%s): %s\n", src_path, strerror(errno));
        close(dst_fd);
        unlink(dst_path_out);
        return -1;
    }

    char buf[65536];
    ssize_t n;
    int rc = 0;
    while ((n = read(src_fd, buf, sizeof(buf))) > 0) {
        ssize_t off = 0;
        while (off < n) {
            ssize_t w = write(dst_fd, buf + off, (size_t)(n - off));
            if (w < 0) {
                fprintf(stderr, "iusb-grant: write failed: %s\n", strerror(errno));
                rc = -1;
                break;
            }
            off += w;
        }
        if (rc != 0) break;
    }
    if (n < 0) {
        fprintf(stderr, "iusb-grant: read failed: %s\n", strerror(errno));
        rc = -1;
    }

    fchmod(dst_fd, *out_mode);
    close(src_fd);
    close(dst_fd);
    if (rc != 0) {
        unlink(dst_path_out);
    }
    return rc;
}

static int process_binary(const char *ldid_path, const char *raw_target_path,
                          BOOL add_libusb, BOOL add_framework, BOOL add_hpm,
                          BOOL add_platform, BOOL show_only, BOOL dry_run) {
    char resolved_target[PATH_MAX];
    const char *target_path = raw_target_path;
    if (access(target_path, F_OK) != 0 &&
        iuh_resolve_jb_path(raw_target_path, F_OK, resolved_target, sizeof(resolved_target))) {
        target_path = resolved_target;
    }

    NSData *outData = nil;
    NSData *errData = nil;
    const char *dump_argv[] = { ldid_path, "-e", target_path, NULL };
    int rc = run_cmd_capture(dump_argv, &outData, &errData);
    if (rc != 0) {
        NSString *errStr = [[NSString alloc] initWithData:errData encoding:NSUTF8StringEncoding];
        fprintf(stderr, "iusb-grant: ldid -e failed on %s (rc=%d): %s\n",
                target_path, rc, errStr ? errStr.UTF8String : "");
        return 1;
    }

    if (show_only) {
        if (outData.length == 0) {
            printf("(%s has no embedded entitlements)\n", target_path);
        } else {
            fwrite(outData.bytes, 1, outData.length, stdout);
            if (((const char *)outData.bytes)[outData.length - 1] != '\n') {
                putchar('\n');
            }
        }
        return 0;
    }

    NSMutableDictionary *ent = nil;
    if (outData.length > 0) {
        NSError *plistErr = nil;
        id parsed = [NSPropertyListSerialization propertyListWithData:outData
                                                              options:NSPropertyListMutableContainersAndLeaves
                                                               format:NULL
                                                                error:&plistErr];
        if ([parsed isKindOfClass:[NSMutableDictionary class]]) {
            ent = (NSMutableDictionary *)parsed;
        } else if (parsed != nil) {
            fprintf(stderr, "iusb-grant: unexpected entitlement plist root in %s\n", target_path);
            return 1;
        } else {
            fprintf(stderr, "iusb-grant: warning: could not parse existing entitlements in %s (%s), starting fresh\n",
                    target_path, plistErr.localizedDescription.UTF8String);
            ent = [NSMutableDictionary dictionary];
        }
    } else {
        ent = [NSMutableDictionary dictionary];
    }

    if (add_platform) {
        ent[@"platform-application"] = @YES;
        ent[@"com.apple.private.security.no-sandbox"] = @YES;
    }

    NSString *ucKey = @"com.apple.security.iokit-user-client-class";
    NSMutableArray *ucList = nil;
    id existingUC = ent[ucKey];
    if ([existingUC isKindOfClass:[NSArray class]]) {
        ucList = [NSMutableArray arrayWithArray:existingUC];
    } else if ([existingUC isKindOfClass:[NSString class]]) {
        ucList = [NSMutableArray arrayWithObject:existingUC];
    } else {
        ucList = [NSMutableArray array];
    }

    NSMutableArray<NSString *> *wanted = [NSMutableArray array];
    if (add_libusb) {
        [wanted addObject:@"AppleUSBHostDeviceUserClient"];
        [wanted addObject:@"AppleUSBHostInterfaceUserClient"];
    }
    if (add_framework) {
        [wanted addObject:@"AppleUSBHostFrameworkDeviceClient"];
        [wanted addObject:@"AppleUSBHostFrameworkInterfaceClient"];
    }
    if (add_hpm) {
        [wanted addObject:@"AppleHPMUserClient"];
        ent[@"com.apple.USBCEntitlement"] = @YES;
    }

    for (NSString *cls in wanted) {
        if (![ucList containsObject:cls]) {
            [ucList addObject:cls];
        }
    }
    if (ucList.count > 0) {
        ent[ucKey] = ucList;
    }

    NSError *serErr = nil;
    NSData *xmlData = [NSPropertyListSerialization dataWithPropertyList:ent
                                                                 format:NSPropertyListXMLFormat_v1_0
                                                                options:0
                                                                  error:&serErr];
    if (!xmlData) {
        fprintf(stderr, "iusb-grant: failed to serialize plist: %s\n",
                serErr.localizedDescription.UTF8String);
        return 1;
    }

    if (dry_run) {
        fwrite(xmlData.bytes, 1, xmlData.length, stdout);
        return 0;
    }

    char plist_path[PATH_MAX];
    char *tcopy = strdup(target_path);
    snprintf(plist_path, sizeof(plist_path), "%s/.iusb-grant.%d.plist.XXXXXX",
             dirname(tcopy), (int)getpid());
    free(tcopy);
    int pfd = mkstemp(plist_path);
    if (pfd < 0) {
        fprintf(stderr, "iusb-grant: mkstemp(%s): %s\n", plist_path, strerror(errno));
        return 1;
    }
    ssize_t written = write(pfd, xmlData.bytes, xmlData.length);
    close(pfd);
    if (written != (ssize_t)xmlData.length) {
        fprintf(stderr, "iusb-grant: failed to write temp plist\n");
        unlink(plist_path);
        return 1;
    }

    /* Copy to a fresh inode before signing to avoid AMFI vnode csblob cache SIGKILL */
    char tmp_bin[PATH_MAX];
    mode_t mode = 0755;
    if (copy_to_fresh_inode(target_path, tmp_bin, sizeof(tmp_bin), &mode) != 0) {
        unlink(plist_path);
        return 1;
    }

    NSString *sFlag = [NSString stringWithFormat:@"-S%s", plist_path];
    const char *sign_argv[] = { ldid_path, "-Cadhoc", sFlag.UTF8String, tmp_bin, NULL };
    NSData *signOut = nil;
    NSData *signErr = nil;
    rc = run_cmd_capture(sign_argv, &signOut, &signErr);
    unlink(plist_path);

    if (rc != 0) {
        NSString *errStr = [[NSString alloc] initWithData:signErr encoding:NSUTF8StringEncoding];
        fprintf(stderr, "iusb-grant: ldid signing failed on %s (rc=%d): %s\n",
                target_path, rc, errStr ? errStr.UTF8String : "");
        unlink(tmp_bin);
        return 1;
    }

    chmod(tmp_bin, mode);
    if (rename(tmp_bin, target_path) != 0) {
        fprintf(stderr, "iusb-grant: rename(%s -> %s): %s\n", tmp_bin, target_path, strerror(errno));
        unlink(tmp_bin);
        return 1;
    }

    printf("Granted USB Host entitlements -> %s\n", target_path);
    return 0;
}

int main(int argc, char **argv) {
    @autoreleasepool {
        BOOL add_libusb    = NO;
        BOOL add_framework = NO;
        BOOL add_hpm       = NO;
        BOOL add_platform  = YES;
        BOOL show_only     = NO;
        BOOL dry_run       = NO;

        NSMutableArray<NSString *> *targets = [NSMutableArray array];

        for (int i = 1; i < argc; i++) {
            if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
                print_usage(stdout);
                return 0;
            } else if (strcmp(argv[i], "--libusb") == 0) {
                add_libusb = YES;
            } else if (strcmp(argv[i], "--framework") == 0) {
                add_framework = YES;
            } else if (strcmp(argv[i], "--hpm") == 0) {
                add_hpm = YES;
            } else if (strcmp(argv[i], "--all") == 0) {
                add_libusb = YES;
                add_framework = YES;
                add_hpm = YES;
            } else if (strcmp(argv[i], "--no-platform") == 0) {
                add_platform = NO;
            } else if (strcmp(argv[i], "--show") == 0) {
                show_only = YES;
            } else if (strcmp(argv[i], "--dry-run") == 0) {
                dry_run = YES;
            } else if (argv[i][0] == '-') {
                fprintf(stderr, "iusb-grant: unknown option '%s'\n", argv[i]);
                print_usage(stderr);
                return 2;
            } else {
                [targets addObject:[NSString stringWithUTF8String:argv[i]]];
            }
        }

        if (targets.count == 0) {
            print_usage(stderr);
            return 2;
        }

        if (!add_libusb && !add_framework && !add_hpm) {
            add_libusb = YES;
        }

        NSString *ldid = find_ldid_path();
        if (!ldid) {
            fprintf(stderr, "iusb-grant: ldid not found (install ldid from Procursus or set LDID=/path/to/ldid)\n");
            return 1;
        }

        int failures = 0;
        for (NSString *t in targets) {
            failures += process_binary(ldid.UTF8String, t.UTF8String,
                                       add_libusb, add_framework, add_hpm,
                                       add_platform, show_only, dry_run);
        }
        return failures ? 1 : 0;
    }
}
