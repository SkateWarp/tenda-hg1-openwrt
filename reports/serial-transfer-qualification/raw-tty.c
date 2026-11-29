#define _DEFAULT_SOURCE
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

enum { block_size = 1024, block_count = 64 };

static void fill(uint8_t *buf, unsigned block)
{
    const uint8_t edge[] = { 0, 13, 10, 255, 255, 17, 19, 26, 4, 24 };
    for (unsigned i = 0; i < block_size; i++)
        buf[i] = i % 2 ? (uint8_t)((i / 2 + block) & 255) : 0xa5;
    memcpy(buf + block_size - sizeof(edge), edge, sizeof(edge));
}

static int transfer(int fd, uint8_t *buf, size_t len, int sending)
{
    struct pollfd p = { .fd = fd, .events = sending ? POLLOUT : POLLIN };
    while (len) {
        int ready = poll(&p, 1, 8000);
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready <= 0 || (p.revents & (POLLHUP | POLLERR | POLLNVAL)))
            return -1;
        ssize_t n = sending ? write(fd, buf, len) : read(fd, buf, len);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1;
        buf += n;
        len -= n;
    }
    return 0;
}

int main(void)
{
    struct termios saved, raw;
    uint8_t out[block_size], in[block_size];
    uint8_t hello[] = "WIRE-READY\n";
    unsigned block = 0;
    int result = 1;
    if (!isatty(0) || !isatty(1) || tcgetattr(0, &saved))
        return 2;
    raw = saved;
    cfmakeraw(&raw);
    if (tcsetattr(0, TCSAFLUSH, &raw))
        return 2;
    if (!transfer(1, hello, sizeof(hello)-1, 1)) {
        for (; block < block_count; block++) {
            fill(out, block);
            if (transfer(1, out, sizeof(out), 1) ||
                transfer(0, in, sizeof(in), 0) ||
                memcmp(in, out, sizeof(in)))
                break;
        }
        result = block != block_count;
    }
    if (tcsetattr(0, TCSAFLUSH, &saved))
        return 2;
    printf("\nWIRE-RESULT %u/%d\n", block, block_count);
    return result;
}
