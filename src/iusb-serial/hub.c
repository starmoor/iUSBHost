#include "hub.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

void iuh_hub_init(iuh_hub_t *hub) {
    memset(hub, 0, sizeof(*hub));
    pthread_mutex_init(&hub->lock, NULL);
    for (size_t i = 0; i < IUH_HUB_MAX_CLIENTS; i++) {
        hub->clients[i].fd = -1;
    }
}

void iuh_hub_destroy(iuh_hub_t *hub) {
    pthread_mutex_lock(&hub->lock);
    for (size_t i = 0; i < IUH_HUB_MAX_CLIENTS; i++) {
        if (hub->clients[i].fd >= 0) {
            if (hub->clients[i].owned) close(hub->clients[i].fd);
            hub->clients[i].fd = -1;
        }
    }
    hub->count = 0;
    pthread_mutex_unlock(&hub->lock);
    pthread_mutex_destroy(&hub->lock);
}

int iuh_hub_add(iuh_hub_t *hub, int fd, bool nonblock_drop, bool owned, const char *label) {
    if (!hub || fd < 0) return -1;
    if (nonblock_drop) {
        int flags = fcntl(fd, F_GETFL, 0);
        if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }

    pthread_mutex_lock(&hub->lock);
    for (size_t i = 0; i < IUH_HUB_MAX_CLIENTS; i++) {
        if (hub->clients[i].fd < 0) {
            hub->clients[i].fd = fd;
            hub->clients[i].nonblock_drop = nonblock_drop;
            hub->clients[i].owned = owned;
            snprintf(hub->clients[i].label, sizeof(hub->clients[i].label), "%s",
                     label ? label : "");
            hub->count++;
            pthread_mutex_unlock(&hub->lock);
            return 0;
        }
    }
    pthread_mutex_unlock(&hub->lock);
    return -1;
}

void iuh_hub_remove(iuh_hub_t *hub, int fd) {
    if (!hub || fd < 0) return;
    pthread_mutex_lock(&hub->lock);
    for (size_t i = 0; i < IUH_HUB_MAX_CLIENTS; i++) {
        if (hub->clients[i].fd == fd) {
            if (hub->clients[i].owned) close(hub->clients[i].fd);
            hub->clients[i].fd = -1;
            if (hub->count > 0) hub->count--;
            break;
        }
    }
    pthread_mutex_unlock(&hub->lock);
}

size_t iuh_hub_count(iuh_hub_t *hub) {
    if (!hub) return 0;
    pthread_mutex_lock(&hub->lock);
    size_t c = hub->count;
    pthread_mutex_unlock(&hub->lock);
    return c;
}

size_t iuh_hub_snapshot_peers(iuh_hub_t *hub, int *out_fds, size_t max_fds) {
    if (!hub || !out_fds || max_fds == 0) return 0;
    size_t n = 0;
    pthread_mutex_lock(&hub->lock);
    for (size_t i = 0; i < IUH_HUB_MAX_CLIENTS && n < max_fds; i++) {
        if (hub->clients[i].fd >= 0 && hub->clients[i].owned) {
            out_fds[n++] = hub->clients[i].fd;
        }
    }
    pthread_mutex_unlock(&hub->lock);
    return n;
}

void iuh_hub_broadcast(iuh_hub_t *hub, const uint8_t *buf, size_t len) {
    if (!hub || !buf || len == 0) return;
    pthread_mutex_lock(&hub->lock);
    for (size_t i = 0; i < IUH_HUB_MAX_CLIENTS; i++) {
        int fd = hub->clients[i].fd;
        if (fd < 0) continue;

        size_t off = 0;
        bool drop_client = false;
        while (off < len) {
            ssize_t w = write(fd, buf + off, len - off);
            if (w > 0) {
                off += (size_t)w;
                continue;
            }
            if (w < 0 && errno == EINTR) continue;
            if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                /* Slow peer: drop this chunk instead of blocking USB RX */
                break;
            }
            /* Broken pipe / reset on owned network peer */
            if (hub->clients[i].owned) drop_client = true;
            break;
        }

        if (drop_client) {
            close(hub->clients[i].fd);
            hub->clients[i].fd = -1;
            if (hub->count > 0) hub->count--;
        }
    }
    pthread_mutex_unlock(&hub->lock);
}

int iuh_listen_tcp(const char *bind_spec, char *bound_out, size_t bound_cap) {
    if (!bind_spec) return -1;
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
        errno = EINVAL;
        return -1;
    }

    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) return -1;

    int yes = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
        close(srv);
        errno = EINVAL;
        return -1;
    }
    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(srv, 16) != 0) {
        close(srv);
        return -1;
    }

    if (bound_out && bound_cap > 0) {
        snprintf(bound_out, bound_cap, "%s:%d", host, port);
    }
    return srv;
}

int iuh_listen_unix(const char *sock_path) {
    if (!sock_path || !sock_path[0]) {
        errno = EINVAL;
        return -1;
    }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(sock_path) >= sizeof(addr.sun_path)) {
        errno = ENAMETOOLONG;
        return -1;
    }

    int srv = socket(AF_UNIX, SOCK_STREAM, 0);
    if (srv < 0) return -1;

    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock_path);
    unlink(sock_path);
    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(srv, 16) != 0) {
        close(srv);
        return -1;
    }
    return srv;
}
