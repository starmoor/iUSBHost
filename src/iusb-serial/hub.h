#ifndef IUH_SERIAL_HUB_H
#define IUH_SERIAL_HUB_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define IUH_HUB_MAX_CLIENTS 16

typedef struct {
    int  fd;
    bool nonblock_drop; /* true for network/unix clients so slow peers never stall RX */
    bool owned;         /* true if hub should close(fd) on remove/destroy */
    char label[64];
} iuh_hub_client_t;

typedef struct {
    pthread_mutex_t  lock;
    iuh_hub_client_t clients[IUH_HUB_MAX_CLIENTS];
    size_t           count;
} iuh_hub_t;

void   iuh_hub_init(iuh_hub_t *hub);
void   iuh_hub_destroy(iuh_hub_t *hub);

/* Returns 0 on success, -1 if hub is full. */
int    iuh_hub_add(iuh_hub_t *hub, int fd, bool nonblock_drop, bool owned, const char *label);
void   iuh_hub_remove(iuh_hub_t *hub, int fd);
size_t iuh_hub_count(iuh_hub_t *hub);

/* Copy currently active client fds (with owned==true, i.e. network/unix peers) into out_fds. */
size_t iuh_hub_snapshot_peers(iuh_hub_t *hub, int *out_fds, size_t max_fds);

/* Fan out RX bytes to all registered clients without stalling on slow network peers. */
void   iuh_hub_broadcast(iuh_hub_t *hub, const uint8_t *buf, size_t len);

/* Helper socket listeners for --tcp and --unix data planes. */
int    iuh_listen_tcp(const char *bind_spec, char *bound_out, size_t bound_cap);
int    iuh_listen_unix(const char *sock_path);

#endif /* IUH_SERIAL_HUB_H */
