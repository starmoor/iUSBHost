#include "iuh/usbrole.h"

#include <CoreFoundation/CFPlugInCOM.h>
#include <IOKit/IOKitLib.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/*
 * IOKit/IOCFPlugIn.h is omitted from Theos iPhoneOS SDKs.
 * Inline the minimal COM plugin declarations needed for AppleHPMLib.plugin.
 */
#define kIOCFPlugInInterfaceID                                                 \
    CFUUIDGetConstantUUIDWithBytes(                                            \
        NULL, 0xC2, 0x44, 0xE8, 0x58, 0x10, 0x9C, 0x11, 0xD4, 0x91, 0xD4,      \
        0x00, 0x50, 0xE4, 0xC6, 0x42, 0x6F)

typedef struct IOCFPlugInInterfaceStruct {
    IUNKNOWN_C_GUTS;
    UInt16 version;
    UInt16 revision;
    IOReturn (*Probe)(void *thisPointer, CFDictionaryRef propertyTable,
                      io_service_t service, SInt32 *order);
    IOReturn (*Start)(void *thisPointer, CFDictionaryRef propertyTable,
                      io_service_t service);
    IOReturn (*Stop)(void *thisPointer);
} IOCFPlugInInterface;

extern kern_return_t IOCreatePlugInInterfaceForService(
    io_service_t service, CFUUIDRef pluginType, CFUUIDRef interfaceType,
    IOCFPlugInInterface ***theInterface, SInt32 *theScore);
extern kern_return_t IODestroyPlugInInterface(IOCFPlugInInterface **interface);

/* AppleHPMLib.plugin UUIDs & vtable (reverse-engineered by Asahi Linux macvdmtool) */
#define kAppleHPMLibType                                                       \
    CFUUIDGetConstantUUIDWithBytes(                                            \
        kCFAllocatorDefault, 0x12, 0xA1, 0xDC, 0xCF, 0xCF, 0x7A, 0x47, 0x75,   \
        0xBE, 0xE5, 0x9C, 0x43, 0x19, 0xF4, 0xCD, 0x2B)

#define kAppleHPMLibInterface                                                  \
    CFUUIDGetConstantUUIDWithBytes(                                            \
        kCFAllocatorDefault, 0xC1, 0x3A, 0xCD, 0xD9, 0x20, 0x9E, 0x4B, 0x01,   \
        0xB7, 0xBE, 0xE0, 0x5C, 0xD8, 0x83, 0xC7, 0xB1)

typedef struct {
    IUNKNOWN_C_GUTS;
    uint16_t field_20;
    uint16_t field_22;
    IOReturn (*Read)(void *, uint64_t chipAddr, uint8_t dataAddr, void *buffer,
                     uint64_t maxLen, uint32_t flags, uint64_t *readLen);
    IOReturn (*Write)(void *, uint64_t chipAddr, uint8_t dataAddr,
                      const void *buffer, uint64_t len, uint32_t flags);
    IOReturn (*Command)(void *, uint64_t chipAddr, uint32_t cmd,
                        uint32_t flags);
} AppleHPMLib;

enum {
    HPM_REG_MODE   = 0x03,
    HPM_REG_DATA1  = 0x09,
    HPM_REG_STATUS = 0x1a,
};

struct iuh_hpm {
    io_service_t          service;
    IOCFPlugInInterface **plugin;
    AppleHPMLib         **iface;
    uint64_t              chip_addr;
};

static iuh_err_t iuh_send_verified_4cc(iuh_hpm_t *hpm, uint32_t fourcc,
                                       uint8_t *out_data1) {
    if (!hpm || !hpm->iface) {
        return IUH_ERR_INVALID_ARG;
    }

    IOReturn ret = (*hpm->iface)->Command(hpm->iface, hpm->chip_addr, fourcc, 0);
    if (ret == kIOReturnNotPermitted) {
        return IUH_ERR_PERMISSION;
    }
    if (ret != kIOReturnSuccess) {
        return IUH_ERR_IO;
    }

    uint8_t data1[64];
    memset(data1, 0, sizeof(data1));
    uint64_t rlen = 0;
    ret = (*hpm->iface)->Read(hpm->iface, hpm->chip_addr, HPM_REG_DATA1,
                              data1, sizeof(data1), 0, &rlen);
    if (ret != kIOReturnSuccess) {
        return IUH_ERR_IO;
    }

    if (out_data1) {
        *out_data1 = data1[0];
    }
    return (data1[0] == 0x00) ? IUH_OK : IUH_ERR_REJECTED;
}

iuh_err_t iuh_hpm_open(iuh_hpm_t **out_hpm, uint64_t chip_addr) {
    if (!out_hpm) {
        return IUH_ERR_INVALID_ARG;
    }
    *out_hpm = NULL;

    io_service_t svc = IOServiceGetMatchingService(
        0, IOServiceMatching("AppleHPMARMSPMI"));
    if (!svc) {
        return IUH_ERR_NO_SERVICE;
    }

    IOCFPlugInInterface **plugin = NULL;
    SInt32 score = 0;
    IOReturn ret = IOCreatePlugInInterfaceForService(
        svc, kAppleHPMLibType, kIOCFPlugInInterfaceID, &plugin, &score);
    if (ret != kIOReturnSuccess || !plugin) {
        IOObjectRelease(svc);
        return (ret == kIOReturnNotPermitted) ? IUH_ERR_PERMISSION
                                              : IUH_ERR_PLUGIN;
    }

    AppleHPMLib **iface = NULL;
    HRESULT hr = (*plugin)->QueryInterface(
        plugin, CFUUIDGetUUIDBytes(kAppleHPMLibInterface), (LPVOID *)&iface);
    if (hr != S_OK || !iface) {
        IODestroyPlugInInterface(plugin);
        IOObjectRelease(svc);
        return IUH_ERR_PLUGIN;
    }

    iuh_hpm_t *hpm = (iuh_hpm_t *)calloc(1, sizeof(*hpm));
    if (!hpm) {
        (*iface)->Release(iface);
        IODestroyPlugInInterface(plugin);
        IOObjectRelease(svc);
        return IUH_ERR_IO;
    }

    hpm->service   = svc;
    hpm->plugin    = plugin;
    hpm->iface     = iface;
    hpm->chip_addr = chip_addr;
    *out_hpm = hpm;
    return IUH_OK;
}

void iuh_hpm_close(iuh_hpm_t *hpm) {
    if (!hpm) {
        return;
    }
    if (hpm->iface) {
        (*hpm->iface)->Release(hpm->iface);
    }
    if (hpm->plugin) {
        IODestroyPlugInInterface(hpm->plugin);
    }
    if (hpm->service) {
        IOObjectRelease(hpm->service);
    }
    free(hpm);
}

iuh_err_t iuh_hpm_get_status(iuh_hpm_t *hpm, iuh_status_t *out_status) {
    if (!hpm || !hpm->iface || !out_status) {
        return IUH_ERR_INVALID_ARG;
    }
    memset(out_status, 0, sizeof(*out_status));

    uint8_t buf[64];
    uint64_t rlen = 0;

    memset(buf, 0, sizeof(buf));
    IOReturn ret = (*hpm->iface)->Read(hpm->iface, hpm->chip_addr, HPM_REG_MODE,
                                       buf, sizeof(buf), 0, &rlen);
    if (ret == kIOReturnNotPermitted) {
        return IUH_ERR_PERMISSION;
    }
    if (ret != kIOReturnSuccess) {
        return IUH_ERR_IO;
    }
    memcpy(out_status->mode, buf, 4);
    out_status->mode[4] = '\0';

    memset(buf, 0, sizeof(buf));
    rlen = 0;
    ret = (*hpm->iface)->Read(hpm->iface, hpm->chip_addr, HPM_REG_STATUS,
                              buf, sizeof(buf), 0, &rlen);
    if (ret != kIOReturnSuccess || rlen < 4) {
        return IUH_ERR_IO;
    }

    uint32_t raw = 0;
    memcpy(&raw, buf, sizeof(raw));
    out_status->raw_status       = raw;
    out_status->plug_present     = (raw & 0x01u) != 0;
    out_status->plug_orientation = (uint8_t)((raw >> 4) & 0x01u);
    out_status->power_role       = ((raw >> 5) & 0x01u) ? IUH_POWER_ROLE_SOURCE
                                                        : IUH_POWER_ROLE_SINK;
    out_status->data_role        = ((raw >> 6) & 0x01u) ? IUH_DATA_ROLE_HOST
                                                        : IUH_DATA_ROLE_DEVICE;
    return IUH_OK;
}

iuh_err_t iuh_swap_to_host(iuh_hpm_t *hpm, uint8_t *out_data1) {
    return iuh_send_verified_4cc(hpm, 'SWDF', out_data1);
}

iuh_err_t iuh_swap_to_device(iuh_hpm_t *hpm, uint8_t *out_data1) {
    return iuh_send_verified_4cc(hpm, 'SWUF', out_data1);
}

iuh_err_t iuh_swap_to_source(iuh_hpm_t *hpm, uint8_t *out_data1) {
    return iuh_send_verified_4cc(hpm, 'SWSr', out_data1);
}

iuh_err_t iuh_swap_to_sink(iuh_hpm_t *hpm, uint8_t *out_data1) {
    return iuh_send_verified_4cc(hpm, 'SWSk', out_data1);
}

static void iuh_wait_role_settle(iuh_hpm_t *hpm, bool check_data, int expected) {
    iuh_status_t st;
    for (int i = 0; i < 10; i++) {
        usleep(100000); /* 100ms */
        if (iuh_hpm_get_status(hpm, &st) == IUH_OK) {
            int cur = check_data ? (int)st.data_role : (int)st.power_role;
            if (cur == expected) {
                return;
            }
        }
    }
}

iuh_err_t iuh_set_roles(iuh_hpm_t *hpm, int data_role, int power_role,
                        bool force, uint8_t *out_data1) {
    if (!hpm) {
        return IUH_ERR_INVALID_ARG;
    }
    if ((data_role != -1 && data_role != IUH_DATA_ROLE_DEVICE && data_role != IUH_DATA_ROLE_HOST) ||
        (power_role != -1 && power_role != IUH_POWER_ROLE_SINK && power_role != IUH_POWER_ROLE_SOURCE)) {
        return IUH_ERR_INVALID_ARG;
    }

    iuh_status_t st;
    iuh_err_t err = iuh_hpm_get_status(hpm, &st);
    if (err != IUH_OK) {
        return err;
    }

    if (data_role != -1 && (force || (int)st.data_role != data_role)) {
        err = (data_role == IUH_DATA_ROLE_HOST)
                  ? iuh_swap_to_host(hpm, out_data1)
                  : iuh_swap_to_device(hpm, out_data1);
        if (err != IUH_OK) {
            return err;
        }
        iuh_wait_role_settle(hpm, true, data_role);
        /* Re-read status in case peer changed power role during DR_SWAP */
        if (power_role != -1) {
            usleep(150000);
            iuh_hpm_get_status(hpm, &st);
        }
    }

    if (power_role != -1 && (force || (int)st.power_role != power_role)) {
        err = (power_role == IUH_POWER_ROLE_SOURCE)
                  ? iuh_swap_to_source(hpm, out_data1)
                  : iuh_swap_to_sink(hpm, out_data1);
        if (err != IUH_OK) {
            return err;
        }
        iuh_wait_role_settle(hpm, false, power_role);
    }

    return IUH_OK;
}

const char *iuh_strerror(iuh_err_t err) {
    switch (err) {
    case IUH_OK:              return "ok";
    case IUH_ERR_NO_SERVICE:  return "AppleHPMARMSPMI service not found (USB-C HPM unavailable)";
    case IUH_ERR_PERMISSION:  return "permission denied (requires AppleHPMUserClient entitlement / root)";
    case IUH_ERR_PLUGIN:      return "failed to load AppleHPMLib.plugin interface";
    case IUH_ERR_IO:          return "HPM I/O command failed";
    case IUH_ERR_REJECTED:    return "USB-PD role swap rejected by peer or port controller";
    case IUH_ERR_INVALID_ARG: return "invalid argument";
    default:                  return "unknown error";
    }
}
