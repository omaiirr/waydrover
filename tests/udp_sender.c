/* Test sender: sends `count` 74-byte UDP datagrams to ip:port.
 * Used by the integration test to verify waydrover.so fires exactly once,
 * before the first real datagram, and leaves later datagrams alone. */
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s <ip> <port> [count]\n", argv[0]);
        return 2;
    }
    int count = argc > 3 ? atoi(argv[3]) : 1;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        perror("socket");
        return 1;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons((unsigned short)atoi(argv[2]));
    inet_pton(AF_INET, argv[1], &addr.sin_addr);

    char buf[74];
    memset(buf, 'A', sizeof buf);
    for (int i = 0; i < count; i++) {
        ssize_t n = sendto(fd, buf, sizeof buf, 0,
                           (struct sockaddr *)&addr, sizeof addr);
        if (n < 0) {
            perror("sendto");
            return 1;
        }
    }
    close(fd);
    return 0;
}
