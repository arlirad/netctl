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
    /* Event: an EAPOL frame from the AP, serialized as astia_wifi_eapol. */
    ASTIA_NL_WIFI_EAPOL = 69,
    /* Request: hand an EAPOL frame to the driver, body astia_wifi_eapol. */
    ASTIA_NL_WIFI_EAPOL_SEND = 70,
    /* Request: install a key, body astia_wifi_key. */
    ASTIA_NL_WIFI_SET_KEY = 71,
    /* Request: start an access point, body astia_wifi_ap. */
    ASTIA_NL_WIFI_START_AP = 72,
    /* Request: stop the access point, body astia_wifi_interface. */
    ASTIA_NL_WIFI_STOP_AP = 73,
    /* Request: add a station to the AP, body astia_wifi_station. */
    ASTIA_NL_WIFI_ADD_STATION = 74,
    /* Request: remove a station, body astia_wifi_station. */
    ASTIA_NL_WIFI_REMOVE_STATION = 75,
    /* Event: a station associated with or left the AP,
     * astia_wifi_station_event. */
    ASTIA_NL_WIFI_STATION = 76,
    /* Event: an EAPOL frame from a station to the AP, astia_wifi_ap_eapol. */
    ASTIA_NL_WIFI_AP_EAPOL = 77,
    /* Request: hand an EAPOL frame from the AP to a station,
     * astia_wifi_ap_eapol. */
    ASTIA_NL_WIFI_AP_EAPOL_SEND = 78,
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

/* Netlink group (nl_groups bit) the EAPOL event is delivered on. */
#define ASTIA_WIFI_EAPOL_GROUP 1

/* Netlink group the AP station events are delivered on. */
#define ASTIA_WIFI_STATION_GROUP 2

/* Largest EAPOL frame carried over the ABI. */
#define ASTIA_WIFI_EAPOL_MAX 248

/* One EAPOL frame, an ASTIA_NL_WIFI_EAPOL event row or the body of
 * ASTIA_NL_WIFI_EAPOL_SEND. */
typedef struct astia_wifi_eapol {
    uint32_t index;
    uint16_t length;
    uint8_t  reserved[2];
    uint8_t  frame[ASTIA_WIFI_EAPOL_MAX];
} astia_wifi_eapol;

/* Key kinds installed after the handshake. */
enum {
    ASTIA_WIFI_KEY_PAIRWISE = 0,
    ASTIA_WIFI_KEY_GROUP    = 1,
};

#define ASTIA_WIFI_KEY_MAX 32

/* Request body of ASTIA_NL_WIFI_SET_KEY. */
typedef struct astia_wifi_key {
    uint32_t index;
    uint8_t  kind;
    uint8_t  length;
    uint8_t  reserved[2];
    uint8_t  key[ASTIA_WIFI_KEY_MAX];
} astia_wifi_key;

/* Request body of ASTIA_NL_WIFI_START_AP.  An empty passphrase starts an
 * open AP. */
typedef struct astia_wifi_ap {
    uint32_t index;
    uint16_t channel;
    uint8_t  ssid_length;
    uint8_t  passphrase_length;
    uint8_t  reserved[2];
    char     ssid[ASTIA_WIFI_SSID_MAX];
    char     passphrase[ASTIA_WIFI_PASSPHRASE_MAX];
} astia_wifi_ap;

/* Request body of ASTIA_NL_WIFI_ADD_STATION / _REMOVE_STATION. */
typedef struct astia_wifi_station {
    uint32_t index;
    uint8_t  address[ASTIA_WIFI_BSSID_MAX];
    uint8_t  aid;
    uint8_t  reserved[3];
} astia_wifi_station;

/* One EAPOL frame in the AP direction, an ASTIA_NL_WIFI_AP_EAPOL event row
 * or the body of ASTIA_NL_WIFI_AP_EAPOL_SEND.  `address` is the station. */
typedef struct astia_wifi_ap_eapol {
    uint32_t index;
    uint16_t length;
    uint8_t  address[ASTIA_WIFI_BSSID_MAX];
    uint8_t  frame[ASTIA_WIFI_EAPOL_MAX];
} astia_wifi_ap_eapol;

/* One station of the AP, an ASTIA_NL_WIFI_STATION event row.  `address` is
 * the station and `bssid` the AP. */
typedef struct astia_wifi_station_event {
    uint32_t index;
    uint8_t  address[ASTIA_WIFI_BSSID_MAX];
    uint8_t  bssid[ASTIA_WIFI_BSSID_MAX];
    uint8_t  aid;
    uint8_t  flags; /* bit 0: associated */
    uint8_t  reserved[2];
} astia_wifi_station_event;

#ifdef __cplusplus
}
#endif
