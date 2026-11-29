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

    char* gateway_del[] = {(char*) "netctl", (char*) "addr", (char*) "gateway",
                           (char*) "del",    (char*) "eth0", NULL};

    if (run("/bin/netctl", gateway_del) != 0) {
        printf("netctl-smoke: netctl gateway del failed\n");

        return 24;
    }

    printf("NETCTL_SMOKE_OK\n");

    return 0;
}
