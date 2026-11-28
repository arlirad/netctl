#include <astia/api/netlink.h>

#include "common.h"
#include <arpa/inet.h>
#include <sys/socket.h>

#include <errno.h>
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

static int print_link(const astia_nlmsghdr* header, const uint8_t* body) {
    if (header->length - sizeof *header < sizeof(astia_nl_link))
        return -EIO;

    astia_nl_link link = {0};

    memcpy(&link, body, sizeof link);

    char flags[32];

    format_flags(link.flags, flags, sizeof flags);

    printf("%-5u %-10s %-10s %-5u %-18s ", (unsigned) link.index, link.name,
           kind_name(link.kind), (unsigned) link.mtu, flags);

    if (link.address_length == 0) {
        printf("-\n");
    }
    else {
        for (unsigned i = 0; i < link.address_length; ++i) {
            printf("%s%02x", i == 0 ? "" : ":", link.address[i]);
        }

        printf("\n");
    }

    return 0;
}

static int print_address(const astia_nlmsghdr* header, const uint8_t* body) {
    if (header->length - sizeof *header < sizeof(astia_nl_address))
        return -EIO;

    astia_nl_address address = {0};

    memcpy(&address, body, sizeof address);

    char text[INET_ADDRSTRLEN] = "?";

    if (address.family == AF_INET && address.length == 4)
        (void) inet_ntop(AF_INET, address.bytes, text, sizeof text);

    const char* family = address.family == AF_INET ? "inet" : "other";

    printf("%-5u %-10s %-5s %-16s /%u\n", (unsigned) address.index, address.name, family,
           text, (unsigned) address.prefix);

    return 0;
}

static int dump_links(int fd) {
    printf("%-5s %-10s %-10s %-5s %-18s %s\n", "index", "name", "kind", "mtu", "flags",
           "address");

    return nl_dump(fd, ASTIA_NL_GETLINK, print_link);
}

static int dump_addresses(int fd) {
    printf("%-5s %-10s %-5s %-16s %s\n", "index", "name", "family", "address", "prefix");

    return nl_dump(fd, ASTIA_NL_GETADDR, print_address);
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

static int print_usage(void) {
    return su_help("netctl",
                   "show | link [set IF up|down|mtu N] | addr [set|del IF IP[/PREFIX]]",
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
        rc = dump_links(fd);
        if (rc == 0)
            rc = dump_addresses(fd);
    }
    else if (argc == 2 && strcmp(argv[1], "link") == 0) {
        rc = dump_links(fd);
    }
    else if (argc == 2 && strcmp(argv[1], "addr") == 0) {
        rc = dump_addresses(fd);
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
    else if (argc == 5 && strcmp(argv[1], "addr") == 0 &&
             (strcmp(argv[2], "set") == 0 || strcmp(argv[2], "del") == 0)) {
        const uint16_t type =
            strcmp(argv[2], "set") == 0 ? ASTIA_NL_SETADDR : ASTIA_NL_DELADDR;

        rc = address_request(fd, type, argv[3], argv[4]);
    }
    else {
        close(fd);

        return su_usage("netctl", "show | link [set IF up|down|mtu N] | "
                                  "addr [set|del IF IP[/PREFIX]]");
    }

    close(fd);

    if (rc < 0) {
        (void) su_fail("netctl", "request", rc);

        return SU_EXIT_FAILURE;
    }

    return 0;
}
