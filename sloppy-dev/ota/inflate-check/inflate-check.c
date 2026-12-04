/* inflate-check: unpack one raw deflate stream the way the player's updater does.
 *
 *   inflate-check FILE OFFSET LENGTH > out
 *
 * Built by make-update.py from firmware/common/inflate.c, the same inflate the
 * player runs. The reader hands inflate exactly LENGTH bytes from OFFSET and then
 * nothing more, as zrd_cb in apps/sloppy/sloppy_ota.c does with a zip entry's
 * compressed size. Some streams make inflate look for bits past their end and
 * fail there (-33); the player then calls the update damaged. Writes what came
 * out to stdout. Exit 0: inflate returned 0; 1: inflate failed (its code on
 * stderr); 2: bad arguments or a read or write error. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "inflate.h"

/* the checksum helpers inflate.c links to: a raw stream never calls them */
uint32_t adler_32(const void *src, uint32_t len, uint32_t adler32)
{
    (void)src; (void)len; (void)adler32;
    abort();
}
uint32_t crc_32r(const void *src, uint32_t len, uint32_t crc32)
{
    (void)src; (void)len; (void)crc32;
    abort();
}

struct rd { int fd; unsigned long long at, left; int err; };
struct wr { unsigned long long n; int err; };

static uint32_t rd_cb(void *block, uint32_t size, void *ctx)
{
    struct rd *r = ctx;
    if (!r->left) return 0;
    uint32_t n = r->left < size ? (uint32_t)r->left : size;
    ssize_t g = pread(r->fd, block, n, (off_t)r->at);
    if (g <= 0) { r->err = 1; return 0; }
    r->at += (unsigned long long)g; r->left -= (unsigned long long)g;
    return (uint32_t)g;
}

static uint32_t wr_cb(const void *block, uint32_t size, void *ctx)
{
    struct wr *w = ctx;
    if (fwrite(block, 1, size, stdout) != size) { w->err = 1; return 0; }
    w->n += size;
    return size;
}

int main(int argc, char **argv)
{
    if (argc != 4) { fprintf(stderr, "usage: %s FILE OFFSET LENGTH\n", argv[0]); return 2; }
    char *e1, *e2;
    errno = 0;
    unsigned long long off = strtoull(argv[2], &e1, 10), len = strtoull(argv[3], &e2, 10);
    if (errno || *e1 || *e2 || !*argv[2] || !*argv[3]) { fprintf(stderr, "bad offset or length\n"); return 2; }
    int fd = open(argv[1], O_RDONLY);
    if (fd < 0) { perror(argv[1]); return 2; }
    void *it = aligned_alloc(inflate_align < sizeof(void *) ? sizeof(void *) : inflate_align,
                             (inflate_size + 63) / 64 * 64);
    if (!it) { fprintf(stderr, "out of memory\n"); return 2; }
    struct rd r = { fd, off, len, 0 };
    struct wr w = { 0, 0 };
    int rc = inflate(it, INFLATE_RAW, rd_cb, &r, wr_cb, &w);
    if (fflush(stdout)) w.err = 1;
    if (r.err || w.err) { fprintf(stderr, "read or write error\n"); return 2; }
    if (rc) { fprintf(stderr, "inflate %d, %llu bytes out, %llu of the stream unread\n", rc, w.n, r.left); return 1; }
    return 0;
}
