#ifndef IUH_USBROLE_H
#define IUH_USBROLE_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IUH_VERSION "0.3.0"

typedef struct iuh_hpm iuh_hpm_t;

typedef enum {
    IUH_OK = 0,
    IUH_ERR_NO_SERVICE = -1,
    IUH_ERR_PERMISSION = -2,
    IUH_ERR_PLUGIN = -3,
    IUH_ERR_IO = -4,
    IUH_ERR_REJECTED = -5,
    IUH_ERR_INVALID_ARG = -6,
} iuh_err_t;

typedef enum {
    IUH_DATA_ROLE_DEVICE = 0, /* UFP */
    IUH_DATA_ROLE_HOST   = 1, /* DFP */
} iuh_data_role_t;

typedef enum {
    IUH_POWER_ROLE_SINK   = 0,
    IUH_POWER_ROLE_SOURCE = 1,
} iuh_power_role_t;

typedef struct {
    char             mode[5];          /* Reg 0x03 ASCII, e.g. "APP " */
    uint32_t         raw_status;       /* Reg 0x1a raw 32-bit value */
    bool             plug_present;     /* STATUS bit 0 */
    uint8_t          plug_orientation; /* STATUS bit 4 (0=CC1, 1=CC2) */
    iuh_power_role_t power_role;       /* STATUS bit 5 (0=Sink, 1=Source) */
    iuh_data_role_t  data_role;        /* STATUS bit 6 (0=Device/UFP, 1=Host/DFP) */
} iuh_status_t;

/* Open AppleHPMARMSPMI via AppleHPMLib.plugin. Pass chip_addr=0 for primary port. */
iuh_err_t iuh_hpm_open(iuh_hpm_t **out_hpm, uint64_t chip_addr);
void      iuh_hpm_close(iuh_hpm_t *hpm);

/* Read MODE (0x03) and STATUS (0x1a) registers. */
iuh_err_t iuh_hpm_get_status(iuh_hpm_t *hpm, iuh_status_t *out_status);

/* Verified USB-PD role swap commands (keeps Power Role independent of Data Role). */
iuh_err_t iuh_swap_to_host(iuh_hpm_t *hpm, uint8_t *out_data1);
iuh_err_t iuh_swap_to_device(iuh_hpm_t *hpm, uint8_t *out_data1);
iuh_err_t iuh_swap_to_source(iuh_hpm_t *hpm, uint8_t *out_data1);
iuh_err_t iuh_swap_to_sink(iuh_hpm_t *hpm, uint8_t *out_data1);

/*
 * Set Data Role and/or Power Role in one call.
 * Pass -1 for data_role or power_role to leave that axis unchanged.
 */
iuh_err_t iuh_set_roles(iuh_hpm_t *hpm, int data_role, int power_role,
                        bool force, uint8_t *out_data1);

const char *iuh_strerror(iuh_err_t err);

#ifdef __cplusplus
}
#endif

#endif /* IUH_USBROLE_H */
