#if !defined(_POSIX_C_SOURCE) && !defined(_GNU_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "iso/xdvdfs.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static const char *fuzz_tmp_dir(void)
{
    const char *d = getenv("TMPDIR");
    if (!d || !d[0]) {
        d = getenv("TMP");
    }
    if (!d || !d[0]) {
        d = getenv("TEMP");
    }
    if (!d || !d[0]) {
        d = "/tmp";
    }
    return d;
}

static int write_all(int fd, const uint8_t *data, size_t size)
{
    size_t off = 0;
    while (off < size) {
        ssize_t n = write(fd, data + off, size - off);
        if (n <= 0) {
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

static int visit_limit(const char *path, const SfXdvdfsEnt *ent, void *user)
{
    int *count = (int *)user;
    (void)path;
    (void)ent;
    if (++(*count) >= 4096) {
        return 1;
    }
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *Data, size_t Size)
{
    char path[4096];
    char err[256];
    int fd;
    SfXdvdfs *img;
    SfXdvdfsEnt ent;
    int visited = 0;
    int n;

    n = snprintf(path, sizeof path, "%s/sf_fuzz_xdvdfs_XXXXXX", fuzz_tmp_dir());
    if (n < 0 || (size_t)n >= sizeof path) {
        return 0;
    }
    fd = mkstemp(path);
    if (fd < 0) {
        return 0;
    }
    if (write_all(fd, Data, Size) != 0) {
        close(fd);
        unlink(path);
        return 0;
    }
    close(fd);

    img = sf_xdvdfs_open(path, err, sizeof err);
    if (img) {
        sf_xdvdfs_find(img, "sf33rd.xbe", &ent, err, sizeof err);
        sf_xdvdfs_find(img, "XB_HostPC/SF33RDXB.AFS", &ent, err, sizeof err);
        sf_xdvdfs_walk(img, "", visit_limit, &visited, err, sizeof err);
        sf_xdvdfs_close(img);
    }

    unlink(path);
    return 0;
}
