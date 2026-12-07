#include "host/compat.h"
#include "iso/archive.h"
#include "iso/xdvdfs.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void sf_xdvdfs_set_progress(SfXdvdfs *img, void (*progress)(const char *label, void *user), void *user);

static int g_fail;

static void expect(int cond, const char *msg)
{
    if (!cond) {
        fprintf(stderr, "FAIL %s\n", msg);
        g_fail++;
    } else {
        printf("ok %s\n", msg);
    }
}

static void wu16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void wu32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void put_ent(uint8_t *dir, uint32_t off, uint16_t left, uint16_t right,
                    uint32_t sector, uint32_t size, uint8_t attr, const char *name)
{
    uint8_t *p = dir + off;
    uint8_t nlen = (uint8_t)strlen(name);
    wu16(p, left);
    wu16(p + 2, right);
    wu32(p + 4, sector);
    wu32(p + 8, size);
    p[12] = attr;
    p[13] = nlen;
    memcpy(p + 14, name, nlen);
}

static const char *get_tmp_root(void)
{
    const char *t = NULL;
#ifdef _WIN32
    t = getenv("TEMP");
    if (!t || !t[0]) {
        t = getenv("TMP");
    }
#else
    t = getenv("TMPDIR");
    if (!t || !t[0]) {
        t = "/tmp";
    }
#endif
    return (t && t[0]) ? t : ".";
}

static int path_join_sep(char *out, size_t n, const char *a, const char *b, char sep)
{
    size_t alen = strlen(a);
    size_t blen = strlen(b);
    int has_sep = alen > 0 && (a[alen - 1] == '/' || a[alen - 1] == '\\');
    size_t need = alen + (has_sep ? 0u : 1u) + blen + 1u;
    if (need > n) {
        return -1;
    }
    memcpy(out, a, alen);
    if (!has_sep) {
        out[alen++] = sep;
    }
    memcpy(out + alen, b, blen + 1u);
    return 0;
}

static int path_join(char *out, size_t n, const char *a, const char *b)
{
    return path_join_sep(out, n, a, b, '/');
}

static int write_bytes(const char *path, const void *data, size_t n)
{
    FILE *fp = fopen(path, "wb");
    if (!fp) {
        return -1;
    }
    if (n > 0 && fwrite(data, 1, n, fp) != n) {
        fclose(fp);
        return -1;
    }
    return fclose(fp) == 0 ? 0 : -1;
}

static int read_exact(const char *path, void *dst, size_t n)
{
    FILE *fp = fopen(path, "rb");
    size_t got;
    if (!fp) {
        return -1;
    }
    got = fread(dst, 1, n, fp);
    fclose(fp);
    return got == n ? 0 : -1;
}

static uint8_t *build_iso(size_t *out_n)
{
    const uint32_t base = 4096;
    const uint32_t sectors = 44;
    size_t n = base + (size_t)sectors * 2048u;
    uint8_t *img = calloc(1, n);
    uint8_t *vol;
    uint8_t *root;
    uint8_t *host;
    uint8_t *media;
    uint8_t *shaders;
    if (!img) {
        return NULL;
    }
    memset(img, 0x11, base);
    vol = img + base + 32u * 2048u;
    memcpy(vol, "MICROSOFT*XBOX*MEDIA", 20);
    memcpy(vol + 0x7EC, "MICROSOFT*XBOX*MEDIA", 20);
    wu32(vol + 0x14, 34);
    wu32(vol + 0x18, 2048);

    root = img + base + 34u * 2048u;
    put_ent(root, 0, 6, 11, 35, 2048, 0x10, "XB_HostPC");
    put_ent(root, 24, 0, 0, 36, 2048, 0x10, "media");
    put_ent(root, 44, 0, 0, 42, 3, 0x80, "zz.txt");

    host = img + base + 35u * 2048u;
    put_ent(host, 0, 0, 7, 39, 4, 0x80, "SF33RDXB.AFS");
    put_ent(host, 28, 0, 0, 41, 4, 0x80, "ST3_3_OP.aix");

    media = img + base + 36u * 2048u;
    put_ent(media, 0, 0, 0, 37, 2048, 0x10, "Shaders");

    shaders = img + base + 37u * 2048u;
    put_ent(shaders, 0, 0, 0, 40, 4, 0x80, "dummy.xvu");

    memcpy(img + base + 39u * 2048u, "AFS!", 4);
    memcpy(img + base + 40u * 2048u, "XVU!", 4);
    memcpy(img + base + 41u * 2048u, "AIX!", 4);
    memcpy(img + base + 42u * 2048u, "ZZ!", 3);
    *out_n = n;
    return img;
}

static int count_walk(const char *path, const SfXdvdfsEnt *ent, void *user)
{
    int *count = user;
    (void)path;
    (void)ent;
    (*count)++;
    return 0;
}

struct ProgressLog {
    int hits;
    char last[320];
};

static void record_progress(const char *label, void *user)
{
    struct ProgressLog *log = user;
    log->hits++;
    snprintf(log->last, sizeof log->last, "%s", label ? label : "");
}

static void test_compat_io(const char *base_dir)
{
    char path[4096];
    const size_t total = 70000u;
    uint8_t *data = malloc(total);
    uint8_t buf[32];
    int fd;
    size_t i;

    expect(data != NULL, "alloc io test buffer");
    if (!data) {
        return;
    }
    for (i = 0; i < total; i++) {
        data[i] = (uint8_t)((i * 131u + 17u) & 0xFFu);
    }
    expect(path_join(path, sizeof path, base_dir, "io_test.bin") == 0, "join io test path");
    expect(write_bytes(path, data, total) == 0, "write io test file");

    expect(sf_file_size(-1) < 0, "sf_file_size rejects invalid fd");
    expect(sf_pread64(-1, buf, 4, 0) < 0, "sf_pread64 rejects invalid fd");

    fd = sf_open_source(path);
    expect(fd >= 0, "sf_open_source opens test file");
    if (fd >= 0) {
        expect(sf_file_size(fd) == (int64_t)total, "sf_file_size returns exact byte count");
        expect(sf_pread64(fd, buf, 16, 0) == 16 && memcmp(buf, data, 16) == 0, "sf_pread64 reads offset 0");
        expect(sf_pread64(fd, buf, 16, 4096) == 16 && memcmp(buf, data + 4096, 16) == 0, "sf_pread64 reads mid offset");
        expect(sf_pread64(fd, buf, 32, total - 10) == 10 && memcmp(buf, data + total - 10, 10) == 0,
               "sf_pread64 clamps partial read at EOF");
        expect(sf_pread64(fd, buf, 16, total) == 0, "sf_pread64 returns 0 at exact EOF");
        expect(sf_pread64(fd, buf, 16, total + 100) == 0, "sf_pread64 returns 0 past EOF");
        expect(sf_pread64(fd, buf, 16, 0x80000000ULL) == 0, "sf_pread64 handles 2 GiB offset without overflow");
        expect(sf_pread64(fd, buf, 16, 0x100000000ULL) == 0, "sf_pread64 handles 4 GiB offset without wrapping");
        expect(sf_pread64(fd, buf, 16, UINT64_MAX) < 0, "sf_pread64 rejects offset above INT64_MAX");
        close(fd);
    }
    unlink(path);
    free(data);
}

static void test_xdvdfs(const char *base_dir)
{
    size_t iso_n = 0;
    uint8_t *iso = build_iso(&iso_n);
    uint8_t *copy;
    char iso_path[4096];
    char out_path[4096];
    char err[256];
    SfXdvdfs *img;
    SfXdvdfsEnt ent;
    int walked = 0;

    expect(iso != NULL, "build synthetic xbox iso");
    if (!iso) {
        return;
    }
    expect(path_join(iso_path, sizeof iso_path, base_dir, "aligned.iso") == 0, "join aligned iso path");
    expect(write_bytes(iso_path, iso, iso_n) == 0, "write aligned iso");

    img = sf_xdvdfs_open(iso_path, err, sizeof err);
    expect(img != NULL, "open aligned xdvdfs");
    if (img) {
        char got[8];
        expect(sf_xdvdfs_find(img, "xb_hostpc/sf33rdxb.afs", &ent, err, sizeof err) == 0 && ent.size == 4,
               "find afs case-insensitively");
        expect(sf_xdvdfs_find(img, "media/Shaders/dummy.xvu", &ent, err, sizeof err) == 0 && ent.size == 4,
               "find shader in aligned iso");
        expect(sf_xdvdfs_find(img, "zz.txt", &ent, err, sizeof err) == 0 && ent.size == 3, "find right child");
        expect(sf_xdvdfs_find(img, "media", &ent, err, sizeof err) == 0 && ent.is_dir, "find dir entry");
        expect(sf_xdvdfs_find(img, "missing.bin", &ent, err, sizeof err) == 1, "report missing entry");
        expect(sf_xdvdfs_walk(img, "", count_walk, &walked, err, sizeof err) == 0 && walked == 7,
               "walk entire aligned tree");
        expect(path_join(out_path, sizeof out_path, base_dir, "saved_afs.bin") == 0, "join saved file path");
        expect(sf_xdvdfs_find(img, "XB_HostPC/SF33RDXB.AFS", &ent, err, sizeof err) == 0 &&
                   sf_xdvdfs_save(img, &ent, out_path, err, sizeof err) == 0,
               "save file from aligned iso");
        expect(read_exact(out_path, got, 4) == 0 && memcmp(got, "AFS!", 4) == 0, "verify saved file bytes");
        unlink(out_path);
        sf_xdvdfs_close(img);
    }

    copy = malloc(iso_n);
    expect(copy != NULL, "alloc iso copy");
    if (copy) {
        /* 88-byte root and 56-byte subdir directory sizes. */
        memcpy(copy, iso, iso_n);
        wu32(copy + 4096u + 32u * 2048u + 0x18u, 88);
        wu32(copy + 4096u + 34u * 2048u + 8u, 56);
        expect(path_join(iso_path, sizeof iso_path, base_dir, "unaligned_88_56.iso") == 0, "join 88/56 iso path");
        expect(write_bytes(iso_path, copy, iso_n) == 0, "write 88/56 unaligned iso");
        img = sf_xdvdfs_open(iso_path, err, sizeof err);
        expect(img != NULL, "open 88/56 unaligned xdvdfs");
        if (img) {
            expect(sf_xdvdfs_find(img, "XB_HostPC/SF33RDXB.AFS", &ent, err, sizeof err) == 0 && ent.size == 4,
                   "find afs in 88/56 iso");
            expect(sf_xdvdfs_find(img, "media/Shaders/dummy.xvu", &ent, err, sizeof err) == 0 && ent.size == 4,
                   "find shader in 88/56 iso");
            sf_xdvdfs_close(img);
        }
        unlink(iso_path);

        /* 292-byte root directory table size. */
        memcpy(copy, iso, iso_n);
        wu32(copy + 4096u + 32u * 2048u + 0x18u, 292);
        expect(path_join(iso_path, sizeof iso_path, base_dir, "unaligned_292.iso") == 0, "join 292-byte iso path");
        expect(write_bytes(iso_path, copy, iso_n) == 0, "write 292-byte unaligned iso");
        img = sf_xdvdfs_open(iso_path, err, sizeof err);
        expect(img != NULL, "open 292-byte unaligned xdvdfs");
        if (img) {
            walked = 0;
            expect(sf_xdvdfs_find(img, "XB_HostPC/SF33RDXB.AFS", &ent, err, sizeof err) == 0 && ent.size == 4,
                   "find afs in 292-byte iso");
            expect(sf_xdvdfs_find(img, "zz.txt", &ent, err, sizeof err) == 0 && ent.size == 3,
                   "find zz.txt in 292-byte iso");
            expect(sf_xdvdfs_walk(img, "", count_walk, &walked, err, sizeof err) == 0 && walked == 7,
                   "walk 292-byte iso");
            sf_xdvdfs_close(img);
        }
        unlink(iso_path);

        /* Reject invalid root directory sizes: 0, 14, DIR_MAX + 1. */
        memcpy(copy, iso, iso_n);
        wu32(copy + 4096u + 32u * 2048u + 0x18u, 0);
        expect(path_join(iso_path, sizeof iso_path, base_dir, "bad_0.iso") == 0, "join size-0 iso path");
        expect(write_bytes(iso_path, copy, iso_n) == 0, "write size-0 iso");
        expect(sf_xdvdfs_open(iso_path, err, sizeof err) == NULL, "reject 0-byte root directory");
        unlink(iso_path);

        wu32(copy + 4096u + 32u * 2048u + 0x18u, 14);
        expect(path_join(iso_path, sizeof iso_path, base_dir, "bad_14.iso") == 0, "join size-14 iso path");
        expect(write_bytes(iso_path, copy, iso_n) == 0, "write size-14 iso");
        expect(sf_xdvdfs_open(iso_path, err, sizeof err) == NULL, "reject 14-byte root directory");
        unlink(iso_path);

        wu32(copy + 4096u + 32u * 2048u + 0x18u, (1u << 20) + 1u);
        expect(path_join(iso_path, sizeof iso_path, base_dir, "bad_max.iso") == 0, "join DIR_MAX+1 iso path");
        expect(write_bytes(iso_path, copy, iso_n) == 0, "write DIR_MAX+1 iso");
        expect(sf_xdvdfs_open(iso_path, err, sizeof err) == NULL, "reject DIR_MAX+1 root directory");
        unlink(iso_path);

        free(copy);
    }

    /* Large (>16 MiB) file save emits progress updates every ~16 MiB. */
    {
        const uint32_t file_size = 17u << 20;
        const size_t big_n = (size_t)36u * 2048u + file_size;
        uint8_t *big = calloc(1, big_n);
        expect(big != NULL, "alloc 17 MiB xdvdfs image");
        if (big) {
            uint8_t *vol = big + 32u * 2048u;
            uint8_t *root = big + 34u * 2048u;
            struct ProgressLog log;
            memcpy(vol, "MICROSOFT*XBOX*MEDIA", 20);
            memcpy(vol + 0x7EC, "MICROSOFT*XBOX*MEDIA", 20);
            wu32(vol + 0x14, 34);
            wu32(vol + 0x18, 2048);
            put_ent(root, 0, 0, 0, 36, file_size, 0x80, "BIGFILE.BIN");
            expect(path_join(iso_path, sizeof iso_path, base_dir, "big.iso") == 0, "join 17 MiB iso path");
            expect(write_bytes(iso_path, big, big_n) == 0, "write 17 MiB iso");
            free(big);

            img = sf_xdvdfs_open(iso_path, err, sizeof err);
            expect(img != NULL, "open 17 MiB xdvdfs");
            if (img) {
                memset(&log, 0, sizeof log);
                sf_xdvdfs_set_progress(img, record_progress, &log);
                expect(path_join(out_path, sizeof out_path, base_dir, "big_out.bin") == 0, "join 17 MiB out path");
                expect(sf_xdvdfs_find(img, "BIGFILE.BIN", &ent, err, sizeof err) == 0 &&
                           sf_xdvdfs_save(img, &ent, out_path, err, sizeof err) == 0,
                       "save 17 MiB file");
                expect(log.hits == 1 && strcmp(log.last, "BIGFILE.BIN (16 / 17 MB)") == 0,
                       "emit 16 MiB progress label on large copy");
                unlink(out_path);
                sf_xdvdfs_close(img);
            }
            unlink(iso_path);
        }
    }

    expect(path_join(iso_path, sizeof iso_path, base_dir, "aligned.iso") == 0, "join cleanup iso path");
    unlink(iso_path);
    free(iso);
}

static void test_mkdir_and_rm_rf(const char *base_dir)
{
    char err[256];
    char nested[4096];
    char file_path[4096];
    char import_tmp[4096];
    char safe_child[4096];
    struct stat st;

    expect(sf_mkdir_p(NULL, err, sizeof err) != 0, "sf_mkdir_p rejects NULL");
    expect(sf_mkdir_p("", err, sizeof err) != 0, "sf_mkdir_p rejects empty string");

    expect(path_join(nested, sizeof nested, base_dir, "nested/a/b/c") == 0, "join nested slash path");
    expect(sf_mkdir_p(nested, err, sizeof err) == 0, "sf_mkdir_p creates nested forward-slash dirs");
    expect(stat(nested, &st) == 0 && S_ISDIR(st.st_mode), "nested slash directory exists");
    expect(sf_mkdir_p(nested, err, sizeof err) == 0, "sf_mkdir_p succeeds when dir exists");

#ifdef _WIN32
    {
        char back[4096];
        expect(path_join_sep(back, sizeof back, base_dir, "win_nested\\x\\y\\z", '\\') == 0,
               "join nested backslash path");
        expect(sf_mkdir_p(back, err, sizeof err) == 0, "sf_mkdir_p creates nested backslash dirs");
        expect(stat(back, &st) == 0 && S_ISDIR(st.st_mode), "nested backslash directory exists");

        expect(path_join_sep(back, sizeof back, base_dir, "win_mixed/p\\q", '\\') == 0,
               "join mixed separator path");
        expect(sf_mkdir_p(back, err, sizeof err) == 0, "sf_mkdir_p handles mixed separators");
        expect(stat(back, &st) == 0 && S_ISDIR(st.st_mode), "mixed separator directory exists");
    }
#endif

    /* Test sf_rm_rf removing .import-tmp directory with nested contents. */
    expect(path_join(import_tmp, sizeof import_tmp, base_dir, "work/data/.import-tmp") == 0, "join .import-tmp path");
    expect(path_join(nested, sizeof nested, import_tmp, "sub") == 0, "join .import-tmp subdir");
    expect(sf_mkdir_p(nested, err, sizeof err) == 0, "create .import-tmp subdir");
    expect(path_join(file_path, sizeof file_path, nested, "temp.bin") == 0, "join .import-tmp file");
    expect(write_bytes(file_path, "TMP!", 4) == 0, "write .import-tmp file");
    expect(sf_rm_rf(import_tmp) == 0, "sf_rm_rf removes .import-tmp folder");
    expect(stat(import_tmp, &st) != 0, ".import-tmp folder is gone");

#ifdef _WIN32
    {
        char win_tmp[4096];
        char win_sub[4096];
        expect(path_join_sep(win_tmp, sizeof win_tmp, base_dir, "win_work\\data\\.import-tmp", '\\') == 0,
               "join backslash .import-tmp path");
        expect(path_join_sep(win_sub, sizeof win_sub, win_tmp, "sub", '\\') == 0,
               "join backslash .import-tmp subdir");
        expect(sf_mkdir_p(win_sub, err, sizeof err) == 0, "create backslash .import-tmp subdir");
        expect(path_join_sep(file_path, sizeof file_path, win_sub, "disc.iso", '\\') == 0,
               "join backslash .import-tmp file");
        expect(write_bytes(file_path, "ISO!", 4) == 0, "write backslash .import-tmp file");
        expect(sf_rm_rf(win_tmp) == 0, "sf_rm_rf removes backslash .import-tmp folder");
        expect(stat(win_tmp, &st) != 0, "backslash .import-tmp folder is gone");
    }
#endif

    /* Test sf_rm_rf on a child folder inside the safe temp dir. */
    expect(path_join(safe_child, sizeof safe_child, base_dir, "safe_child/inner") == 0, "join safe temp child");
    expect(sf_mkdir_p(safe_child, err, sizeof err) == 0, "create safe temp child");
    expect(path_join(safe_child, sizeof safe_child, base_dir, "safe_child") == 0, "join safe temp parent");
    expect(sf_rm_rf(safe_child) == 0, "sf_rm_rf removes child inside temp root");
    expect(stat(safe_child, &st) != 0, "safe temp child is gone");

    /* Reject unsafe paths. */
    expect(sf_rm_rf(NULL) != 0, "sf_rm_rf rejects NULL");
    expect(sf_rm_rf("") != 0, "sf_rm_rf rejects empty string");
    expect(sf_rm_rf("relative/.import-tmp") != 0, "sf_rm_rf rejects relative path");
    expect(sf_rm_rf("/") != 0, "sf_rm_rf rejects root");
    expect(sf_rm_rf("/tmp") != 0, "sf_rm_rf rejects bare /tmp");
#ifdef _WIN32
    expect(sf_rm_rf("C:\\") != 0, "sf_rm_rf rejects drive root backslash");
    expect(sf_rm_rf("C:/") != 0, "sf_rm_rf rejects drive root slash");
    expect(sf_rm_rf("C:\\Users") != 0, "sf_rm_rf rejects C:\\Users");
    expect(sf_rm_rf("C:\\Windows") != 0, "sf_rm_rf rejects C:\\Windows");
    if (getenv("TEMP") && getenv("TEMP")[0]) {
        expect(sf_rm_rf(getenv("TEMP")) != 0, "sf_rm_rf rejects bare TEMP dir");
    }
#else
    expect(sf_rm_rf("/usr") != 0, "sf_rm_rf rejects /usr");
    expect(sf_rm_rf("/etc") != 0, "sf_rm_rf rejects /etc");
#endif
}

int main(void)
{
    char base_dir[4096];
    char err[256];
    const char *tmp = get_tmp_root();

    if (snprintf(base_dir, sizeof base_dir, "%s/sf33rd-iso-portable-%lu",
                 tmp, (unsigned long)getpid()) >= (int)sizeof base_dir) {
        fprintf(stderr, "FAIL temp path too long\n");
        return 1;
    }
    expect(sf_mkdir_p(base_dir, err, sizeof err) == 0, "create portable test root");

    test_compat_io(base_dir);
    test_xdvdfs(base_dir);
    test_mkdir_and_rm_rf(base_dir);

    expect(sf_rm_rf(base_dir) == 0, "cleanup portable test root");
    return g_fail ? 1 : 0;
}
