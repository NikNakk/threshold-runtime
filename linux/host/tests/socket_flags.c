// SPDX-License-Identifier: BSL-1.0
// Copyright 2026, Nick Kennedy
// Real Linux socket shim and loopback TCP; no game, Steam or OpenXR required.
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "klepton.h"

enum { L_CLOEXEC = 0x80000, L_NONBLOCK = 0x800 };

int main(void) {
    int (*guest_socket)(int, int, int) = kl_shim_lookup("socket");
    int (*guest_bind)(int, const void *, socklen_t) = kl_shim_lookup("bind");
    assert(guest_socket && guest_bind);
    const int flags[] = {0, L_CLOEXEC, L_NONBLOCK, L_CLOEXEC | L_NONBLOCK};
    for (unsigned i = 0; i < sizeof flags / sizeof flags[0]; ++i) {
        for (int type = SOCK_STREAM; type <= SOCK_DGRAM; ++type) {
            int fd = guest_socket(2, type | flags[i], type == SOCK_STREAM ? 6 : 17);
            assert(fd >= 0);
            assert(!!(fcntl(fd, F_GETFD) & FD_CLOEXEC) == !!(flags[i] & L_CLOEXEC));
            assert(!!(fcntl(fd, F_GETFL) & O_NONBLOCK) == !!(flags[i] & L_NONBLOCK));
            close(fd);
        }
    }
    int fd6 = guest_socket(10, SOCK_STREAM | L_CLOEXEC | L_NONBLOCK, 6);
    assert(fd6 >= 0 && (fcntl(fd6, F_GETFD) & FD_CLOEXEC) && (fcntl(fd6, F_GETFL) & O_NONBLOCK));
    close(fd6);
    int netlink = guest_socket(16, SOCK_DGRAM | L_CLOEXEC | L_NONBLOCK, 0);
    assert(netlink >= 0 && (fcntl(netlink, F_GETFD) & FD_CLOEXEC) && (fcntl(netlink, F_GETFL) & O_NONBLOCK));
    close(netlink);
    assert(guest_socket(2, SOCK_STREAM | 0x40000000, 6) == -1); // unknown flags must not be silently stripped
    assert(guest_socket(-1, SOCK_STREAM | L_CLOEXEC, 6) == -1);
    assert(errno == EAFNOSUPPORT);

    // Same flagged TCP creation as Alyx, then a real Linux-layout bind/listen.
    int listener = guest_socket(2, SOCK_STREAM | L_CLOEXEC, 6);
    assert(listener >= 0);
    unsigned char linux_address[16] = {2, 0};
    uint32_t loopback = htonl(INADDR_LOOPBACK);
    memcpy(linux_address + 4, &loopback, sizeof loopback);
    assert(!guest_bind(listener, linux_address, sizeof linux_address));
    assert(!listen(listener, 1));
    struct sockaddr_in address;
    socklen_t size = sizeof address;
    assert(!getsockname(listener, (struct sockaddr *)&address, &size));
    int client = socket(AF_INET, SOCK_STREAM, 0);
    assert(client >= 0 && !connect(client, (struct sockaddr *)&address, size));
    int accepted = accept(listener, NULL, NULL);
    assert(accepted >= 0);
    assert(send(client, "echo", 4, 0) == 4);
    char data[4];
    assert(recv(accepted, data, sizeof data, MSG_WAITALL) == 4 && !memcmp(data, "echo", 4));
    close(accepted); close(client); close(listener);
    puts("PASS: Linux socket flags, IPv6, invalid requests and loopback TCP bind/listen/data");
    return 0;
}
