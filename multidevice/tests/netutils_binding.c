// SPDX-License-Identifier: GPL-3.0-or-later
// Check the actual kernel addresses of the shared control/media socket helpers.
#include <stdio.h>
#include <stdlib.h>
#include "../../lib/compat.h"
#include "../../lib/netutils.h"

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "Failed at line %d: %s\n", __LINE__, #condition); exit(1); \
} } while (0)

static void check_socket(int control, int udp, const char *expected) {
    unsigned short port = 0;
    int fd = control ? netutils_init_control_socket(&port, 0) : netutils_init_socket(&port, 0, udp);
    CHECK(fd >= 0 && port != 0);
    struct sockaddr_in bound;
    socklen_t size = sizeof(bound);
    struct in_addr address;
    CHECK(inet_pton(AF_INET, expected, &address) == 1);
    CHECK(getsockname(fd, (struct sockaddr *)&bound, &size) == 0);
    CHECK(bound.sin_family == AF_INET && bound.sin_port == htons(port));
    CHECK(bound.sin_addr.s_addr == address.s_addr);
    CLOSESOCKET(fd);
}

int main(int argc, char **argv) {
    const char *address = argc > 1 ? argv[1] : "127.0.0.1";
    CHECK(netutils_init() == 0);
    CHECK(!netutils_ipv4_only());
    check_socket(1, 0, "0.0.0.0");
    CHECK(netutils_set_bind_address(address, 0) == 0);
    CHECK(netutils_ipv4_only());
    check_socket(1, 0, address); // Single receiver's control listener.
    for (int worker = 0; worker <= 1; worker++) {
        CHECK(netutils_set_bind_address(address, worker) == 0);
        check_socket(1, 0, worker ? "127.0.0.1" : address);
        check_socket(0, 0, address); // Mirrored video TCP.
        check_socket(0, 1, address); // Audio and timing UDP.
        unsigned short port = 0;
        CHECK(netutils_init_socket(&port, 1, 0) == -1);
        CHECK(netutils_init_socket(&port, 1, 1) == -1);
        CHECK(netutils_init_control_socket(&port, 1) == -1);
    }
    CHECK(netutils_set_bind_address("invalid", 0) == -1);
    CHECK(netutils_set_bind_address("", 0) == 0);
    CHECK(!netutils_ipv4_only());
    check_socket(1, 0, "0.0.0.0");
    netutils_cleanup();
    printf("PASS control/media TCP/UDP bindings on %s, worker loopback, IPv6 rejection and default reset\n", address);
    return 0;
}
