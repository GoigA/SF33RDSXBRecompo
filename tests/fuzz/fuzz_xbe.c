#if !defined(_POSIX_C_SOURCE) && !defined(_GNU_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "iso/xbe.h"

#include <dirent.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define FUZZ_XBE_MAX_IMAGE (4u * 1024u * 1024u)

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

static int xbe_image_bounded(const uint8_t *data, size_t size)
{
    uint32_t base;
    uint32_t nsec;
    uint32_t hdr;
    uint32_t i;
    uint64_t total = 0;

    if (size < 0x1000 || memcmp(data, "XBEH", 4) != 0) {
        return 1;
    }
    base = ru32(data + 0x104);
    nsec = ru32(data + 0x11C);
    hdr = ru32(data + 0x120) - base;
    if (nsec == 0 || nsec > 64 || hdr > size || (uint64_t)hdr + (uint64_t)nsec * 0x38 > size) {
        return 1;
    }
    for (i = 0; i < nsec; i++) {
        uint32_t vsize = ru32(data + hdr + (size_t)i * 0x38 + 8);
        total += vsize;
        if (total > FUZZ_XBE_MAX_IMAGE) {
            return 0;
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
    char xbe_path[4096];
    char bank_dir[4096];
    char img_path[4096];
    char err[256];
    int fd;
    int n;
    const char *tmp = fuzz_tmp_dir();

    n = snprintf(xbe_path, sizeof xbe_path, "%s/sf_fuzz_xbe_XXXXXX", tmp);
    if (n < 0 || (size_t)n >= sizeof xbe_path) {
        return 0;
    }
    fd = mkstemp(xbe_path);
    if (fd < 0) {
        return 0;
    }
    if (write_all(fd, Data, Size) != 0) {
        close(fd);
        unlink(xbe_path);
        return 0;
    }
    close(fd);

    n = snprintf(bank_dir, sizeof bank_dir, "%s/sf_fuzz_xbe_dir_XXXXXX", tmp);
    if (n < 0 || (size_t)n >= sizeof bank_dir || !mkdtemp(bank_dir)) {
        unlink(xbe_path);
        return 0;
    }
    sf_xbe_sound_banks(xbe_path, bank_dir, err, sizeof err);
    cleanup_dir(bank_dir);

    if (xbe_image_bounded(Data, Size)) {
        n = snprintf(img_path, sizeof img_path, "%s.img", xbe_path);
        if (n > 0 && (size_t)n < sizeof img_path) {
            sf_xbe_image(xbe_path, img_path, err, sizeof err);
            unlink(img_path);
        }
    }

    unlink(xbe_path);
    return 0;
}
