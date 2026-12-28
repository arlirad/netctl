#include <astia/api/netlink.h>

#include "common.h"
#include "wifi_abi.h"
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define NETCTL_SEQ 1u

static int nl_open(void) {
    const int fd = socket(AF_NETLINK, SOCK_DGRAM, 0);
    if (fd < 0)
        return -errno;

    return fd;
}

static int nl_send(int fd, uint16_t type, const void* body, uint32_t length) {
    uint8_t buffer[512];

    if (sizeof(astia_nlmsghdr) + length > sizeof buffer)
        return -EINVAL;

    astia_nlmsghdr header = {0};

    header.length = (uint32_t) (sizeof header + length);
    header.type   = type;
    header.seq    = NETCTL_SEQ;

    memcpy(buffer, &header, sizeof header);

    if (length != 0)
        memcpy(buffer + sizeof header, body, length);

    astia_sockaddr_nl destination = {0};

    destination.nl_family = AF_NETLINK;

    const long sent = sendto(fd, buffer, header.length, 0,
                             (const struct sockaddr*) &destination, sizeof destination);

    if (sent < 0)
        return -errno;

    if ((uint32_t) sent != header.length)
        return -EIO;

    return 0;
}

static int nl_receive(int fd, uint8_t* buffer, size_t capacity, astia_nlmsghdr* header) {
    const long received = recvfrom(fd, buffer, capacity, 0, NULL, NULL);
    if (received < 0)
        return -errno;

    if ((size_t) received < sizeof *header)
        return -EIO;

    memcpy(header, buffer, sizeof *header);

    if (header->length < sizeof *header || header->length > (uint32_t) received)
        return -EIO;

    return 0;
}

static int nl_expect_ack(int fd) {
    uint8_t        buffer[256];
    astia_nlmsghdr header = {0};

    const int rc = nl_receive(fd, buffer, sizeof buffer, &header);

    if (rc < 0)
        return rc;

    if (header.type != ASTIA_NLMSG_ERROR || header.length < sizeof header)
        return -EIO;

    astia_nlmsgerr error = {0};

    if (header.length - sizeof header < sizeof error)
        return -EIO;

    memcpy(&error, buffer + sizeof header, sizeof error);

    return error.error;
}

typedef int (*dump_callback)(const astia_nlmsghdr* header, const uint8_t* body);

static int nl_dump(int fd, uint16_t type, dump_callback callback) {
    int rc = nl_send(fd, type, NULL, 0);
    if (rc < 0)
        return rc;

    for (;;) {
        uint8_t        buffer[1024];
        astia_nlmsghdr header = {0};

        rc = nl_receive(fd, buffer, sizeof buffer, &header);
        if (rc < 0)
            return rc;

        if (header.type == ASTIA_NLMSG_DONE)
            return 0;

        if (header.type == ASTIA_NLMSG_ERROR) {
            astia_nlmsgerr error = {0};

            if (header.length - sizeof header >= sizeof error)
                memcpy(&error, buffer + sizeof header, sizeof error);

            return error.error != 0 ? error.error : -EIO;
        }

        rc = callback(&header, buffer + sizeof header);
        if (rc < 0)
            return rc;
    }
}

static const char* kind_name(uint8_t kind) {
    switch (kind) {
    case ASTIA_NL_KIND_ETHERNET:
        return "ethernet";
    case ASTIA_NL_KIND_LOOPBACK:
        return "loopback";
    case ASTIA_NL_KIND_POINT_TO_POINT:
        return "ppp";
    case ASTIA_NL_KIND_TUNNEL:
        return "tunnel";
    default:
        return "unknown";
    }
}

static void format_flags(uint32_t flags, char* output, size_t capacity) {
    const char* up    = (flags & ASTIA_NL_LINK_UP) != 0 ? "up" : "down";
    const char* admin = (flags & ASTIA_NL_LINK_ADMIN_UP) != 0 ? "admin-up" : "admin-down";

    snprintf(output, capacity, "%s,%s", admin, up);
}

#define NETCTL_MAX_LINKS 64
#define NETCTL_MAX_ADDRESSES 64

struct link_record {
    astia_nl_link link;
};

struct address_record {
    astia_nl_address address;
};

static struct link_record    links[NETCTL_MAX_LINKS];
static unsigned              link_count;
static struct address_record addresses[NETCTL_MAX_ADDRESSES];
static unsigned              address_count;

static int collect_link(const astia_nlmsghdr* header, const uint8_t* body) {
    if (header->length - sizeof *header < sizeof(astia_nl_link))
        return -EIO;

    if (link_count >= NETCTL_MAX_LINKS)
        return -ENOSPC;

    memcpy(&links[link_count++].link, body, sizeof(astia_nl_link));

    return 0;
}

static int collect_address(const astia_nlmsghdr* header, const uint8_t* body) {
    if (header->length - sizeof *header < sizeof(astia_nl_address))
        return -EIO;

    if (address_count >= NETCTL_MAX_ADDRESSES)
        return -ENOSPC;

    memcpy(&addresses[address_count++].address, body, sizeof(astia_nl_address));

    return 0;
}

static void print_hardware_address(const astia_nl_link* entry) {
    if (entry->address_length == 0 || entry->kind == ASTIA_NL_KIND_LOOPBACK) {
        printf("-\n");

        return;
    }

    for (unsigned i = 0; i < entry->address_length; ++i) {
        printf("%s%02x", i == 0 ? "" : ":", entry->address[i]);
    }

    printf("\n");
}

static void print_address_line(const astia_nl_address* entry) {
    char text[INET_ADDRSTRLEN] = "?";

    if (entry->family == AF_INET && entry->length == 4)
        (void) inet_ntop(AF_INET, entry->bytes, text, sizeof text);

    const char* family = entry->family == AF_INET ? "inet" : "other";

    printf("\t%s:\t%s/%u", family, text, (unsigned) entry->prefix);

    if (entry->family == AF_INET && entry->gateway_length == 4) {
        char gateway[INET_ADDRSTRLEN] = "?";

        if (inet_ntop(AF_INET, entry->gateway, gateway, sizeof gateway) != NULL)
            printf(" via %s", gateway);
    }

    printf("\n");
}

static int print_route(const astia_nlmsghdr* header, const uint8_t* body) {
    if (header->length - sizeof *header < sizeof(astia_nl_route))
        return -EIO;

    astia_nl_route value = {0};

    memcpy(&value, body, sizeof value);

    if (value.destination_length == 0) {
        printf("default");
    }
    else {
        char text[INET_ADDRSTRLEN] = "?";

        if (value.family == AF_INET && value.address_length == 4)
            (void) inet_ntop(AF_INET, value.destination, text, sizeof text);

        printf("%s/%u", text, (unsigned) value.destination_length);
    }

    if (value.gateway_length == 4) {
        char gateway[INET_ADDRSTRLEN] = "?";

        if (inet_ntop(AF_INET, value.gateway, gateway, sizeof gateway) != NULL)
            printf(" via %s", gateway);
    }

    printf(" dev %s metric %u", value.name, (unsigned) value.metric);

    if ((value.flags & ASTIA_NL_ROUTE_ONLINK) != 0)
        printf(" onlink");

    if ((value.flags & ASTIA_NL_ROUTE_REJECT) != 0)
        printf(" reject");

    if ((value.flags & ASTIA_NL_ROUTE_BLACKHOLE) != 0)
        printf(" blackhole");

    printf("\n");

    return 0;
}

static int dump_routes(int fd) {
    return nl_dump(fd, ASTIA_NL_GETROUTE, print_route);
}

/// Interfaces as a tree: one header line per link and its addresses indented
/// underneath, the shape `ip addr` users expect.  The dumps arrive as two
/// streams, so both are collected before anything is printed.
static int dump_tree(int fd, int with_addresses) {
    link_count    = 0;
    address_count = 0;

    int rc = nl_dump(fd, ASTIA_NL_GETLINK, collect_link);
    if (rc < 0)
        return rc;

    if (with_addresses) {
        rc = nl_dump(fd, ASTIA_NL_GETADDR, collect_address);
        if (rc < 0)
            return rc;
    }

    for (unsigned i = 0; i < link_count; ++i) {
        const astia_nl_link* entry = &links[i].link;

        char flags[32];

        format_flags(entry->flags, flags, sizeof flags);

        char line[128];

        const int length =
            snprintf(line, sizeof line, "%u:\t%s\t%s\t%u\t%s\t", (unsigned) entry->index,
                     entry->name, kind_name(entry->kind), (unsigned) entry->mtu, flags);

        if (length > 0) {
            const size_t written =
                (size_t) length < sizeof line ? (size_t) length : sizeof line - 1;

            (void) fwrite(line, 1, written, stdout);
        }

        print_hardware_address(entry);

        if (!with_addresses)
            continue;

        for (unsigned a = 0; a < address_count; ++a) {
            if (addresses[a].address.index == entry->index)
                print_address_line(&addresses[a].address);
        }
    }

    return 0;
}

static int parse_address(const char* text, uint8_t bytes[4], uint8_t* prefix) {
    char copy[64];

    if (strlen(text) >= sizeof copy)
        return 0;

    strcpy(copy, text);

    *prefix = 32;

    char* slash = strchr(copy, '/');

    if (slash != NULL) {
        char* end = NULL;

        *slash = '\0';

        errno = 0;

        const long value = strtol(slash + 1, &end, 10);

        if (errno != 0 || end == slash + 1 || *end != '\0' || value < 0 || value > 32)
            return 0;

        *prefix = (uint8_t) value;
    }

    return inet_pton(AF_INET, copy, bytes) == 1;
}

static int parse_u32(const char* text, const char* name, uint32_t* output) {
    const char* first = text;

    while (*first == ' ' || (*first >= '\t' && *first <= '\r')) {
        ++first;
    }

    char* end = NULL;

    errno = 0;

    const unsigned long value = strtoul(text, &end, 10);

    if (*first == '-' || errno == ERANGE || value > UINT32_MAX) {
        fprintf(stderr, "netctl: %s: '%s' is out of range 0..%u\n", name, text,
                (unsigned) UINT32_MAX);

        return 0;
    }

    if (end == text || *end != '\0')
        return 0;

    *output = (uint32_t) value;

    return 1;
}

/// Parse `add|del DST[/PREFIX] [via GW] dev IF [metric N]` into a request.
static int route_change(int fd, uint16_t type, int argc, char** argv) {
    astia_nl_route request = {0};
    uint8_t        prefix  = 0;

    bool has_dev = false;

    request.family         = AF_INET;
    request.address_length = 4;
    request.table          = ASTIA_NL_TABLE_MAIN;

    for (int i = 3; i < argc; ++i) {
        if (strcmp(argv[i], "via") == 0 && i + 1 < argc) {
            if (!parse_address(argv[++i], request.gateway, &prefix) || prefix != 32)
                return -EINVAL;

            request.gateway_length = 4;
        }
        else if (strcmp(argv[i], "dev") == 0 && i + 1 < argc) {
            if (strlen(argv[++i]) >= sizeof request.name)
                return -EINVAL;

            strcpy(request.name, argv[i]);

            has_dev = true;
        }
        else if (strcmp(argv[i], "metric") == 0 && i + 1 < argc) {
            if (!parse_u32(argv[++i], "metric", &request.metric))
                return -EINVAL;
        }
        else if (i == 3) {
            if (strcmp(argv[i], "default") == 0)
                request.destination_length = 0;
            else if (!parse_address(argv[i], request.destination, &prefix))
                return -EINVAL;
            else
                request.destination_length = prefix;
        }
        else {
            return -EINVAL;
        }
    }

    if (!has_dev || (type == ASTIA_NL_SETROUTE && request.gateway_length == 0))
        request.flags |= ASTIA_NL_ROUTE_ONLINK;

    if (!has_dev)
        return -EINVAL;

    const int rc = nl_send(fd, type, &request, sizeof request);
    if (rc < 0)
        return rc;

    return nl_expect_ack(fd);
}

static int gateway_request(int fd, uint16_t type, const char* name, const char* text) {
    astia_nl_address request = {0};

    if (strlen(name) >= sizeof request.name)
        return -EINVAL;

    strcpy(request.name, name);

    request.family = AF_INET;
    request.length = 4;

    if (type == ASTIA_NL_SETGATEWAY) {
        uint8_t prefix = 32;

        if (!parse_address(text, request.bytes, &prefix))
            return -EINVAL;
    }

    const int rc = nl_send(fd, type, &request, sizeof request);
    if (rc < 0)
        return rc;

    return nl_expect_ack(fd);
}

static int address_request(int fd, uint16_t type, const char* name, const char* text) {
    astia_nl_address request = {0};

    if (strlen(name) >= sizeof request.name)
        return -EINVAL;

    strcpy(request.name, name);

    request.family = AF_INET;

    if (!parse_address(text, request.bytes, &request.prefix))
        return -EINVAL;

    request.length = 4;

    const int rc = nl_send(fd, type, &request, sizeof request);
    if (rc < 0)
        return rc;

    return nl_expect_ack(fd);
}

static const char* wifi_cipher_name(uint8_t cipher) {
    switch (cipher) {
    case ASTIA_WIFI_CIPHER_OPEN:
        return "open";
    case ASTIA_WIFI_CIPHER_WPA2_PSK:
        return "wpa2";
    default:
        return "unknown";
    }
}

static int print_wifi_device(const astia_nlmsghdr* header, const uint8_t* body) {
    if (header->length - sizeof *header < sizeof(astia_wifi_device))
        return -EIO;

    astia_wifi_device row = {0};

    memcpy(&row, body, sizeof row);

    char         name[ASTIA_WIFI_NAME_MAX + 1] = {0};
    const size_t length =
        row.name_length < ASTIA_WIFI_NAME_MAX ? row.name_length : ASTIA_WIFI_NAME_MAX;

    memcpy(name, row.name, length);

    printf("%-3u %-16s %s\n", row.index, name,
           row.connected ? "connected" : "disconnected");

    return 0;
}

static int print_wifi_bss(const astia_nlmsghdr* header, const uint8_t* body) {
    if (header->length - sizeof *header < sizeof(astia_wifi_bss))
        return -EIO;

    astia_wifi_bss row = {0};

    memcpy(&row, body, sizeof row);

    char         ssid[ASTIA_WIFI_SSID_MAX + 1] = {0};
    const size_t length =
        row.ssid_length < ASTIA_WIFI_SSID_MAX ? row.ssid_length : ASTIA_WIFI_SSID_MAX;

    memcpy(ssid, row.ssid, length);

    printf("%02x:%02x:%02x:%02x:%02x:%02x %-32s ch%-3u %4d dBm %s\n", row.bssid[0],
           row.bssid[1], row.bssid[2], row.bssid[3], row.bssid[4], row.bssid[5], ssid,
           row.channel, row.signal, wifi_cipher_name(row.cipher));

    return 0;
}

static int wifi_index(const char* text, uint32_t* index) {
    char* end = NULL;

    errno = 0;

    const unsigned long value = strtoul(text, &end, 10);

    if (errno != 0 || end == text || *end != '\0' || value > 0xfffffffful)
        return -EINVAL;

    *index = (uint32_t) value;

    return 0;
}

static int wifi_mutation(int fd, uint16_t type, const void* body, uint32_t length) {
    const int rc = nl_send(fd, type, body, length);

    return rc < 0 ? rc : nl_expect_ack(fd);
}

// One request to a running wpad daemon.  Negative when it is unreachable.
static int wpad_request(const char* line) {
    const int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;

    struct sockaddr_un local  = {0};
    struct sockaddr_un server = {0};

    char local_path[64];

    snprintf(local_path, sizeof local_path, "/tmp/netctl-%d", (int) getpid());
    unlink(local_path);

    local.sun_family = AF_UNIX;

    strncpy(local.sun_path, local_path, sizeof local.sun_path - 1);

    if (bind(fd, (struct sockaddr*) &local, sizeof local) != 0) {
        close(fd);

        return -1;
    }

    server.sun_family = AF_UNIX;

    strncpy(server.sun_path, "/run/wpad.sock", sizeof server.sun_path - 1);

    if (sendto(fd, line, strlen(line), 0, (struct sockaddr*) &server, sizeof server) <
        0) {
        close(fd);
        unlink(local_path);

        return -1;
    }

    char          reply[64] = {0};
    const ssize_t length    = recvfrom(fd, reply, sizeof reply - 1, 0, NULL, NULL);

    close(fd);
    unlink(local_path);

    if (length <= 0)
        return -1;

    int rc = 1;

    return sscanf(reply, "rc=%d", &rc) == 1 ? rc : -1;
}

static int wifi_command(int fd, int argc, char** argv) {
    if (argc == 3 && strcmp(argv[2], "list") == 0)
        return nl_dump(fd, ASTIA_NL_WIFI_GET_DEVICES, print_wifi_device);

    if (argc == 3 && strcmp(argv[2], "results") == 0)
        return nl_dump(fd, ASTIA_NL_WIFI_GET_SCAN, print_wifi_bss);

    if (argc == 4 &&
        (strcmp(argv[2], "scan") == 0 || strcmp(argv[2], "disconnect") == 0)) {
        astia_wifi_interface request = {0};

        const int rc = wifi_index(argv[3], &request.index);
        if (rc < 0)
            return rc;

        return wifi_mutation(fd,
                             strcmp(argv[2], "scan") == 0 ? ASTIA_NL_WIFI_SCAN
                                                          : ASTIA_NL_WIFI_DISCONNECT,
                             &request, sizeof request);
    }

    if ((argc == 5 || argc == 6) && strcmp(argv[2], "connect") == 0) {
        astia_wifi_connect request = {0};

        const int rc = wifi_index(argv[3], &request.index);
        if (rc < 0)
            return rc;

        const size_t ssid_length = strlen(argv[4]);

        if (ssid_length == 0 || ssid_length >= sizeof request.ssid)
            return -EINVAL;

        request.ssid_length = (uint8_t) ssid_length;

        memcpy(request.ssid, argv[4], ssid_length);

        // WPA2 belongs to the supplicant: hand a secured connect to wpad,
        // which runs the four-way handshake and installs the keys.  Prefer a
        // running daemon and fall back to a one-shot supplicant run.
        if (argc == 6 && argv[5][0] != '\0') {
            char line[160];

            snprintf(line, sizeof line, "connect %u %s %s", request.index, argv[4],
                     argv[5]);

            const int daemon_rc = wpad_request(line);
            if (daemon_rc >= 0)
                return daemon_rc;

            char index_text[16];

            snprintf(index_text, sizeof index_text, "%u", request.index);

            const pid_t pid = fork();
            if (pid < 0)
                return -errno;

            if (pid == 0) {
                char* const args[] = {"wpad",  "handshake", index_text,
                                      argv[4], argv[5],     NULL};

                execvp("wpad", args);
                _exit(127);
            }

            int status = 0;

            if (waitpid(pid, &status, 0) < 0)
                return -errno;

            return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
        }

        if (argc == 6) {
            const size_t passphrase_length = strlen(argv[5]);

            if (passphrase_length >= sizeof request.passphrase)
                return -EINVAL;

            request.passphrase_length = (uint8_t) passphrase_length;

            memcpy(request.passphrase, argv[5], passphrase_length);
        }

        return wifi_mutation(fd, ASTIA_NL_WIFI_CONNECT, &request, sizeof request);
    }

    if ((argc == 5 || argc == 6 || argc == 7) && strcmp(argv[2], "ap") == 0) {
        unsigned index = 0;

        const int rc = wifi_index(argv[3], &index);
        if (rc < 0)
            return rc;

        char index_text[16];

        snprintf(index_text, sizeof index_text, "%u", index);

        char* args[8];

        int count = 0;

        args[count++] = "wpad";
        args[count++] = "ap";
        args[count++] = index_text;
        args[count++] = argv[4];

        if (argc >= 6)
            args[count++] = argv[5];

        if (argc >= 7)
            args[count++] = argv[6];

        args[count] = NULL;

        const pid_t pid = fork();
        if (pid < 0)
            return -errno;

        if (pid == 0) {
            execvp("wpad", args);
            _exit(127);
        }

        int status = 0;

        if (waitpid(pid, &status, 0) < 0)
            return -errno;

        return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    }

    if (argc == 4 && strcmp(argv[2], "ap-stop") == 0) {
        astia_wifi_interface request = {0};

        const int rc = wifi_index(argv[3], &request.index);
        if (rc < 0)
            return rc;

        return wifi_mutation(fd, ASTIA_NL_WIFI_STOP_AP, &request, sizeof request);
    }

    return -EINVAL;
}

static int print_usage(void) {
    return su_help("netctl",
                   "show | link [set IF up|down|mtu N] | "
                   "addr [set|del IF IP[/PREFIX]] | addr gateway [set IF GW|del IF] | "
                   "route [show | add|del DST[/PREFIX] [via GW] dev IF [metric N]] | "
                   "wifi [list | results | scan IF | connect IF SSID [PSK] | "
                   "disconnect IF]",
                   "Show and configure network interfaces through the Astia netlink\n"
                   "control socket.  Mutations require effective UID zero.");
}

int main(int argc, char** argv) {
    if (argc == 2 && strcmp(argv[1], "--help") == 0)
        return print_usage();

    if (argc == 2 && strcmp(argv[1], "--version") == 0)
        return su_version("netctl");

    const int fd = nl_open();
    if (fd < 0) {
        (void) su_fail("netctl", "socket", fd);

        return SU_EXIT_FAILURE;
    }

    int rc = 0;

    if (argc == 1 || (argc == 2 && strcmp(argv[1], "show") == 0)) {
        rc = dump_tree(fd, 1);
    }
    else if (argc == 2 && strcmp(argv[1], "link") == 0) {
        rc = dump_tree(fd, 0);
    }
    else if (argc == 2 && strcmp(argv[1], "addr") == 0) {
        rc = dump_tree(fd, 1);
    }
    else if (argc == 2 && strcmp(argv[1], "route") == 0) {
        rc = dump_routes(fd);
    }
    else if (argc == 3 && strcmp(argv[1], "route") == 0 && strcmp(argv[2], "show") == 0) {
        rc = dump_routes(fd);
    }
    else if (argc >= 4 && strcmp(argv[1], "route") == 0 &&
             (strcmp(argv[2], "add") == 0 || strcmp(argv[2], "del") == 0)) {
        rc = route_change(
            fd, strcmp(argv[2], "add") == 0 ? ASTIA_NL_SETROUTE : ASTIA_NL_DELROUTE, argc,
            argv);
    }
    else if (argc >= 5 && strcmp(argv[1], "link") == 0 && strcmp(argv[2], "set") == 0) {
        astia_nl_link request = {0};

        if (strlen(argv[3]) >= sizeof request.name) {
            close(fd);

            return su_usage("netctl", "link set IF up|down|mtu N");
        }

        strcpy(request.name, argv[3]);

        const char* value = argc >= 6 ? argv[5] : NULL;

        if (strcmp(argv[4], "up") == 0 || strcmp(argv[4], "down") == 0) {
            request.change = ASTIA_NL_LINK_CHANGE_ADMIN;

            if (strcmp(argv[4], "up") == 0)
                request.flags = ASTIA_NL_LINK_ADMIN_UP;
        }
        else if (strcmp(argv[4], "mtu") == 0 && value != NULL) {
            char* end = NULL;

            errno = 0;

            const unsigned long mtu = strtoul(value, &end, 10);

            if (errno != 0 || end == value || *end != '\0' || mtu < 576 || mtu > 65535) {
                close(fd);

                return su_usage("netctl", "link set IF mtu N");
            }

            request.change = ASTIA_NL_LINK_CHANGE_MTU;
            request.mtu    = (uint16_t) mtu;
        }
        else {
            close(fd);

            return su_usage("netctl", "link set IF up|down|mtu N");
        }

        rc = nl_send(fd, ASTIA_NL_SETLINK, &request, sizeof request);
        if (rc == 0)
            rc = nl_expect_ack(fd);
    }
    else if (argc == 6 && strcmp(argv[1], "addr") == 0 &&
             strcmp(argv[2], "gateway") == 0 && strcmp(argv[3], "set") == 0) {
        rc = gateway_request(fd, ASTIA_NL_SETGATEWAY, argv[4], argv[5]);
    }
    else if (argc == 5 && strcmp(argv[1], "addr") == 0 &&
             strcmp(argv[2], "gateway") == 0 && strcmp(argv[3], "del") == 0) {
        rc = gateway_request(fd, ASTIA_NL_DELGATEWAY, argv[4], NULL);
    }
    else if (argc == 5 && strcmp(argv[1], "addr") == 0 &&
             (strcmp(argv[2], "set") == 0 || strcmp(argv[2], "del") == 0)) {
        const uint16_t type =
            strcmp(argv[2], "set") == 0 ? ASTIA_NL_SETADDR : ASTIA_NL_DELADDR;

        rc = address_request(fd, type, argv[3], argv[4]);
    }
    else if (argc >= 3 && strcmp(argv[1], "wifi") == 0) {
        rc = wifi_command(fd, argc, argv);
    }
    else {
        close(fd);

        return su_usage("netctl", "show | link [set IF up|down|mtu N] | "
                                  "addr [set|del IF IP[/PREFIX]] | "
                                  "addr gateway [set IF GW|del IF] | "
                                  "route [show | add|del DST[/PREFIX] "
                                  "[via GW] dev IF [metric N]]");
    }

    close(fd);

    if (rc < 0) {
        (void) su_fail("netctl", "request", rc);

        return SU_EXIT_FAILURE;
    }

    return 0;
}
