/*
 * netctl QEMU smoke init.
 *
 * The boot initrd stages eth.km, rtl8139.km, and ip.km under mod/, so the
 * kernel runs them before this program.  This checks the original driver name
 * was replaced by eth0, exercises the SIOCSIF* compatibility ioctls through an
 * AF_UNIX socket, and drives the same state through netctl/netlink.
 */

#include <arpa/inet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/wait.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int run(const char* path, char* const argv[]) {
    const int pid = spawnve(path, argv, (char* const[]){"PATH=/bin", NULL});
    if (pid < 0)
        return -1;

    int status = 0;

    if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status))
        return -1;

    return WEXITSTATUS(status);
}

static int set_address(int fd, unsigned long request, const char* text) {
    struct ifreq        value;
    struct sockaddr_in* address = (struct sockaddr_in*) &value.ifr_addr;

    memset(&value, 0, sizeof value);
    strncpy(value.ifr_name, "eth0", IFNAMSIZ - 1);

    address->sin_family = AF_INET;

    if (inet_pton(AF_INET, text, &address->sin_addr) != 1)
        return -1;

    return (int) ioctl(fd, request, &value);
}

int main(void) {
    char* show[] = {(char*) "netctl", (char*) "show", NULL};

    if (run("/bin/netctl", show) != 0) {
        printf("netctl-smoke: initial netctl show failed\n");

        return 10;
    }

    /* The unix socketer is registered in the generic table now; this also
     * gives the ioctl path a descriptor without depending on the UDP module. */
    const int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd < 0) {
        printf("netctl-smoke: AF_UNIX socketer missing errno=%d\n", errno);

        return 11;
    }

    struct ifreq flags;

    memset(&flags, 0, sizeof flags);
    strncpy(flags.ifr_name, "eth0", IFNAMSIZ - 1);

    if (ioctl(fd, SIOCGIFFLAGS, &flags) < 0) {
        printf("netctl-smoke: SIOCGIFFLAGS failed errno=%d\n", errno);

        return 12;
    }

    printf("netctl-smoke: flags=0x%x\n", (unsigned) flags.ifr_flags);

    if (set_address(fd, SIOCSIFADDR, "10.0.2.16") < 0 ||
        set_address(fd, SIOCSIFNETMASK, "255.255.255.0") < 0) {
        printf("netctl-smoke: address ioctl failed errno=%d\n", errno);

        return 13;
    }

    flags.ifr_flags = (short) (flags.ifr_flags | IFF_UP | IFF_RUNNING);

    if (ioctl(fd, SIOCSIFFLAGS, &flags) < 0) {
        printf("netctl-smoke: SIOCSIFFLAGS failed errno=%d\n", errno);

        return 14;
    }

    memset(&flags, 0, sizeof flags);
    strncpy(flags.ifr_name, "eth0", IFNAMSIZ - 1);

    if (ioctl(fd, SIOCGIFADDR, &flags) < 0) {
        printf("netctl-smoke: SIOCGIFADDR failed errno=%d\n", errno);

        return 15;
    }

    char text[INET_ADDRSTRLEN] = {0};

    struct sockaddr_in* address = (struct sockaddr_in*) &flags.ifr_addr;

    if (inet_ntop(AF_INET, &address->sin_addr, text, sizeof text) == NULL ||
        strcmp(text, "10.0.2.16") != 0) {
        printf("netctl-smoke: address readback mismatch '%s'\n", text);

        return 16;
    }

    char* set[] = {(char*) "netctl", (char*) "addr",           (char*) "set",
                   (char*) "eth0",   (char*) "192.168.1.5/24", NULL};

    if (run("/bin/netctl", set) != 0) {
        printf("netctl-smoke: netctl addr set failed\n");

        return 17;
    }

    char* down[] = {(char*) "netctl", (char*) "link", (char*) "set",
                    (char*) "eth0",   (char*) "down", NULL};

    if (run("/bin/netctl", down) != 0) {
        printf("netctl-smoke: netctl link down failed\n");

        return 18;
    }

    if (seteuid(1) != 0) {
        printf("netctl-smoke: seteuid failed\n");

        return 19;
    }

    char* denied[] = {(char*) "netctl", (char*) "addr",         (char*) "set",
                      (char*) "eth0",   (char*) "10.0.2.15/24", NULL};

    if (run("/bin/netctl", denied) != 1) {
        printf("netctl-smoke: non-root mutation was not denied\n");

        return 20;
    }

    if (seteuid(0) != 0) {
        printf("netctl-smoke: seteuid restore failed\n");

        return 21;
    }

    char* gateway_set[] = {(char*) "netctl",
                           (char*) "addr",
                           (char*) "gateway",
                           (char*) "set",
                           (char*) "eth0",
                           (char*) "192.168.1.1",
                           NULL};

    if (run("/bin/netctl", gateway_set) != 0) {
        printf("netctl-smoke: netctl gateway set failed\n");

        return 22;
    }

    if (run("/bin/netctl", show) != 0) {
        printf("netctl-smoke: final netctl show failed\n");

        return 23;
    }

    char* route_set[] = {(char*) "netctl",       (char*) "route", (char*) "add",
                         (char*) "10.10.0.0/16", (char*) "via",   (char*) "192.168.1.254",
                         (char*) "dev",          (char*) "eth0",  NULL};

    if (run("/bin/netctl", route_set) != 0) {
        printf("netctl-smoke: route add failed\n");

        return 24;
    }

    char* route_show[] = {(char*) "netctl", (char*) "route", NULL};

    if (run("/bin/netctl", route_show) != 0) {
        printf("netctl-smoke: route show failed\n");

        return 25;
    }

    char* default_route[] = {
        (char*) "netctl",    (char*) "route", (char*) "add",
        (char*) "0.0.0.0/0", (char*) "via",   (char*) "192.168.1.253",
        (char*) "dev",       (char*) "eth0",  NULL};

    if (run("/bin/netctl", default_route) != 0) {
        printf("netctl-smoke: default route add failed\n");

        return 28;
    }

    if (run("/bin/netctl", route_show) != 0) {
        printf("netctl-smoke: route show after default failed\n");

        return 29;
    }

    char* default_del[] = {(char*) "netctl",    (char*) "route", (char*) "del",
                           (char*) "0.0.0.0/0", (char*) "via",   (char*) "192.168.1.253",
                           (char*) "dev",       (char*) "eth0",  NULL};

    if (run("/bin/netctl", default_del) != 0) {
        printf("netctl-smoke: default route del failed\n");

        return 30;
    }

    char* route_del[] = {(char*) "netctl",       (char*) "route", (char*) "del",
                         (char*) "10.10.0.0/16", (char*) "via",   (char*) "192.168.1.254",
                         (char*) "dev",          (char*) "eth0",  NULL};

    if (run("/bin/netctl", route_del) != 0) {
        printf("netctl-smoke: route del failed\n");

        return 26;
    }

    char* bad_prefix[] = {
        (char*) "netctl", (char*) "route", (char*) "add", (char*) "10.0.0.0/33",
        (char*) "dev",    (char*) "eth0",  NULL};

    if (run("/bin/netctl", bad_prefix) == 0) {
        printf("netctl-smoke: route with a bad prefix was accepted\n");

        return 31;
    }

    char* bad_gateway[] = {(char*) "netctl",     (char*) "route", (char*) "add",
                           (char*) "10.0.0.0/8", (char*) "via",   (char*) "not-an-ip",
                           (char*) "dev",        (char*) "eth0",  NULL};

    if (run("/bin/netctl", bad_gateway) == 0) {
        printf("netctl-smoke: route with a bad gateway was accepted\n");

        return 32;
    }

    char* bad_device[] = {
        (char*) "netctl", (char*) "route",   (char*) "add", (char*) "default",
        (char*) "dev",    (char*) "missing", NULL};

    if (run("/bin/netctl", bad_device) == 0) {
        printf("netctl-smoke: route for a missing device was accepted\n");

        return 33;
    }

    char* missing_route[] = {
        (char*) "netctl", (char*) "route", (char*) "del", (char*) "10.99.0.0/16",
        (char*) "dev",    (char*) "eth0",  NULL};

    if (run("/bin/netctl", missing_route) == 0) {
        printf("netctl-smoke: deleting a missing route succeeded\n");

        return 34;
    }

    char* metric_route[] = {(char*) "netctl",       (char*) "route", (char*) "add",
                            (char*) "10.11.0.0/16", (char*) "dev",   (char*) "eth0",
                            (char*) "metric",       (char*) "100",   NULL};

    if (run("/bin/netctl", metric_route) != 0) {
        printf("netctl-smoke: route add with a metric failed\n");

        return 36;
    }

    char* metric_max[] = {(char*) "netctl",       (char*) "route",      (char*) "add",
                          (char*) "10.12.0.0/16", (char*) "dev",        (char*) "eth0",
                          (char*) "metric",       (char*) "4294967295", NULL};

    if (run("/bin/netctl", metric_max) != 0) {
        printf("netctl-smoke: route add with metric 4294967295 failed\n");

        return 37;
    }

    if (run("/bin/netctl", route_show) != 0) {
        printf("netctl-smoke: route show after metric routes failed\n");

        return 38;
    }

    char* metric_over[] = {(char*) "netctl",       (char*) "route",      (char*) "add",
                           (char*) "10.13.0.0/16", (char*) "dev",        (char*) "eth0",
                           (char*) "metric",       (char*) "4294967296", NULL};

    if (run("/bin/netctl", metric_over) == 0) {
        printf("netctl-smoke: route with metric 4294967296 was accepted\n");

        return 39;
    }

    char* metric_huge[] = {(char*) "netctl",
                           (char*) "route",
                           (char*) "add",
                           (char*) "10.13.0.0/16",
                           (char*) "dev",
                           (char*) "eth0",
                           (char*) "metric",
                           (char*) "999999999999999999999999999999",
                           NULL};

    if (run("/bin/netctl", metric_huge) == 0) {
        printf("netctl-smoke: route with an oversized metric was accepted\n");

        return 40;
    }

    char* metric_negative[] = {(char*) "netctl",       (char*) "route", (char*) "add",
                               (char*) "10.13.0.0/16", (char*) "dev",   (char*) "eth0",
                               (char*) "metric",       (char*) "-1",    NULL};

    if (run("/bin/netctl", metric_negative) == 0) {
        printf("netctl-smoke: route with a negative metric was accepted\n");

        return 41;
    }

    char* metric_del[] = {(char*) "netctl",       (char*) "route", (char*) "del",
                          (char*) "10.11.0.0/16", (char*) "dev",   (char*) "eth0",
                          (char*) "metric",       (char*) "100",   NULL};

    if (run("/bin/netctl", metric_del) != 0) {
        printf("netctl-smoke: route del with a metric failed\n");

        return 42;
    }

    char* metric_max_del[] = {
        (char*) "netctl",       (char*) "route",      (char*) "del",
        (char*) "10.12.0.0/16", (char*) "dev",        (char*) "eth0",
        (char*) "metric",       (char*) "4294967295", NULL};

    if (run("/bin/netctl", metric_max_del) != 0) {
        printf("netctl-smoke: route del with metric 4294967295 failed\n");

        return 43;
    }

    char* no_device[] = {(char*) "netctl", (char*) "route", (char*) "add",
                         (char*) "10.0.0.0/8", NULL};

    if (run("/bin/netctl", no_device) == 0) {
        printf("netctl-smoke: route without a device was accepted\n");

        return 35;
    }

    char* gateway_del[] = {(char*) "netctl", (char*) "addr", (char*) "gateway",
                           (char*) "del",    (char*) "eth0", NULL};

    if (run("/bin/netctl", gateway_del) != 0) {
        printf("netctl-smoke: netctl gateway del failed\n");

        return 27;
    }

    printf("NETCTL_SMOKE_OK\n");

    return 0;
}
