#pragma once

/*
 * astia/api/wifi.h - userspace ABI for the Wi-Fi control messages carried
 * over the Astia netlink socket.
 *
 * Like astia/api/netlink.h this is not a Linux wire-compatibility promise:
 * the framing is netlink-shaped, the message set is Astia-specific.  The
 * header is shared verbatim by the kernel, libc and the tools so both sides
 * agree on layout.
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ASTIA_WIFI_NAME_MAX 32
#define ASTIA_WIFI_SSID_MAX 32
#define ASTIA_WIFI_BSSID_MAX 6
#define ASTIA_WIFI_PASSPHRASE_MAX 64

/* Message types.  The kernel dispatches this range to the wifi module. */
enum {
    ASTIA_NL_WIFI_GET_DEVICES = 64,
    ASTIA_NL_WIFI_SCAN        = 65,
    ASTIA_NL_WIFI_GET_SCAN    = 66,
    ASTIA_NL_WIFI_CONNECT     = 67,
    ASTIA_NL_WIFI_DISCONNECT  = 68,
};

/* Cipher reported for a BSS. */
enum {
    ASTIA_WIFI_CIPHER_OPEN     = 0,
    ASTIA_WIFI_CIPHER_WPA2_PSK = 1,
};

/* One radio interface, a dump row of ASTIA_NL_WIFI_GET_DEVICES. */
typedef struct astia_wifi_device {
    uint32_t index;     /* select this device in the request structs */
    uint32_t connected; /* 1 when associated */
    uint8_t  name_length;
    uint8_t  reserved[3];
    char     name[ASTIA_WIFI_NAME_MAX];
} astia_wifi_device;

/* One access point, a dump row of ASTIA_NL_WIFI_GET_SCAN. */
typedef struct astia_wifi_bss {
    uint8_t  bssid[ASTIA_WIFI_BSSID_MAX];
    uint8_t  cipher;
    uint8_t  ssid_length;
    uint16_t channel;
    int16_t  signal; /* dBm */
    uint8_t  reserved[2];
    uint8_t  ssid[ASTIA_WIFI_SSID_MAX];
} astia_wifi_bss;

/* Request body of ASTIA_NL_WIFI_SCAN and ASTIA_NL_WIFI_DISCONNECT. */
typedef struct astia_wifi_interface {
    uint32_t index;
} astia_wifi_interface;

/* Request body of ASTIA_NL_WIFI_CONNECT. */
typedef struct astia_wifi_connect {
    uint32_t index;
    uint8_t  ssid_length;
    uint8_t  passphrase_length;
    uint8_t  reserved[2];
    char     ssid[ASTIA_WIFI_SSID_MAX];
    char     passphrase[ASTIA_WIFI_PASSPHRASE_MAX];
} astia_wifi_connect;

#ifdef __cplusplus
}
#endif
