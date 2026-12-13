/* Shim integration receiver.
 *
 * Binds an ephemeral loopback UDP port, writes the port number to the
 * file given in argv[1], then expects exactly:
 *   "MARKER" (drover-packet.bin), 0x00, 0x01, <74 x 'A'>, <74 x 'A'>
 * Exit 0 + prints PASS on exact match, else prints the mismatch and
 * exits 1. A 10s select timeout guards against hangs.
 */
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

static int expect_datagram(int fd, const unsigned char *want, size_t want_len,
                           const char *what)
{
    unsigned char buf[65536];
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);
    struct timeval tv = {10, 0};
    if (select(fd + 1, &rfds, NULL, NULL, &tv) <= 0) {
        printf("FAIL: timeout waiting for %s\n", what);
        return 0;
    }
    ssize_t n = recv(fd, buf, sizeof buf, 0);
    if (n < 0) {
        perror("recv");
        return 0;
    }
    if ((size_t)n != want_len || memcmp(buf, want, want_len) != 0) {
        printf("FAIL: %s: got %zd bytes, want %zu\n", what, n, want_len);
        return 0;
    }
    return 1;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <port-file>\n", argv[0]);
        return 2;
    }
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        perror("socket");
        return 1;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
        perror("bind");
        return 1;
    }
    socklen_t len = sizeof addr;
    getsockname(fd, (struct sockaddr *)&addr, &len);
    FILE *pf = fopen(argv[1], "w");
    if (!pf) {
        perror("port file");
        return 1;
    }
    fprintf(pf, "%d\n", ntohs(addr.sin_port));
    fclose(pf);

    unsigned char payload[74];
    memset(payload, 'A', sizeof payload);
    const unsigned char zero = 0, one = 1;
    int ok = 1;
    /* argv[2] == "plain": gating must be OFF, expect payloads only. */
    const int plain = argc > 2 && strcmp(argv[2], "plain") == 0;
    if (!plain) {
        ok = expect_datagram(fd, (const unsigned char *)"MARKER", 6, "packet") && ok;
        ok = expect_datagram(fd, &zero, 1, "0x00") && ok;
        ok = expect_datagram(fd, &one, 1, "0x01") && ok;
    }
    ok = expect_datagram(fd, payload, sizeof payload, "payload#1") && ok;
    ok = expect_datagram(fd, payload, sizeof payload, "payload#2") && ok;
    printf(ok ? "PASS\n" : "FAIL\n");
    return ok ? 0 : 1;
}
