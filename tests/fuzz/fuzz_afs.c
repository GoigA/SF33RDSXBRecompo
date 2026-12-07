#if !defined(_POSIX_C_SOURCE) && !defined(_GNU_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "iso/afs.h"

#include <dirent.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define FUZZ_AFS_MAX_OUT (4u * 1024u * 1024u)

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

static uint32_t ru32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int afs_output_bounded(const uint8_t *data, size_t size)
{
    uint32_t count;
    uint32_t i;
    uint64_t total = 0;

    if (size < 16 || memcmp(data, "AFS", 3) != 0 || data[3] != 0) {
        return 1;
    }
    count = ru32(data + 4);
    if (count == 0 || count > 8192 || (uint64_t)8 + (uint64_t)count * 8 + 8 > size) {
        return 1;
    }
    for (i = 0; i < count; i++) {
        uint32_t off = ru32(data + 8 + (size_t)i * 8);
        uint32_t len = ru32(data + 8 + (size_t)i * 8 + 4);
        if ((uint64_t)off + len <= size) {
            total += len;
            if (total > FUZZ_AFS_MAX_OUT) {
                return 0;
            }
        }
    }
    return 1;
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

static void cleanup_dir(const char *dir)
{
    DIR *dp = opendir(dir);
    struct dirent *de;
    if (dp) {
        while ((de = readdir(dp)) != NULL) {
            char child[4096];
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
                continue;
            }
            int n = snprintf(child, sizeof child, "%s/%s", dir, de->d_name);
            if (n > 0 && (size_t)n < sizeof child) {
                unlink(child);
            }
        }
        closedir(dp);
    }
    rmdir(dir);
}

int LLVMFuzzerTestOneInput(const uint8_t *Data, size_t Size)
{
    char afs_path[4096];
    char out_dir[4096];
    char index_path[4096];
    char err[256];
    int fd;
    int written = 0;
    int n;
    const char *tmp = fuzz_tmp_dir();

    if (!afs_output_bounded(Data, Size)) {
        return 0;
    }
    n = snprintf(afs_path, sizeof afs_path, "%s/sf_fuzz_afs_XXXXXX", tmp);
    if (n < 0 || (size_t)n >= sizeof afs_path) {
        return 0;
    }
    fd = mkstemp(afs_path);
    if (fd < 0) {
        return 0;
    }
    if (write_all(fd, Data, Size) != 0) {
        close(fd);
        unlink(afs_path);
        return 0;
    }
    close(fd);

    n = snprintf(out_dir, sizeof out_dir, "%s/sf_fuzz_afs_dir_XXXXXX", tmp);
    if (n < 0 || (size_t)n >= sizeof out_dir || !mkdtemp(out_dir)) {
        unlink(afs_path);
        return 0;
    }
    n = snprintf(index_path, sizeof index_path, "%s.idx", afs_path);
    if (n < 0 || (size_t)n >= sizeof index_path) {
        cleanup_dir(out_dir);
        unlink(afs_path);
        return 0;
    }

    sf_afs_unpack(afs_path, out_dir, index_path, NULL, NULL, &written, err, sizeof err);

    unlink(index_path);
    cleanup_dir(out_dir);
    unlink(afs_path);
    return 0;
}
